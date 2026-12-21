#include "Import/MMDPmxFinalizeProgress.h"

#include "AssetRegistry/IAssetRegistry.h"
#include "Containers/Ticker.h"
#include "ControlRig.h"
#include "ControlRigBlueprintLegacy.h"
#include "ControlRigGizmoLibrary.h"
#include "EditMode/ControlRigEditMode.h"
#include "Editor.h"
#include "Editor/EditorEngine.h"
#include "Misc/CoreDelegates.h"
#include "Subsystems/ImportSubsystem.h"
#include "EditorModeManager.h"
#include "Engine/SkeletalMesh.h"
#include "Factories/Factory.h"
#include "FileHelpers.h"
#include "Import/MMDImportData.h"
#include "Import/MMDPmxFactory.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "MMD2UnrealCoreModule.h"
#include "Misc/PackageName.h"
#include "Rigs/RigHierarchy.h"
#include "Units/Execution/RigUnit_BeginExecution.h"
#include "Units/Execution/RigUnit_InverseExecution.h"
#include "UObject/Package.h"
#include "UObject/StrongObjectPtr.h"
#include "UObject/UObjectGlobals.h"
#include "UObject/UnrealType.h"

namespace
{
FDelegateHandle GFinalizeImportInitHandle;
TWeakObjectPtr<UImportSubsystem> GFinalizeImportSubsystem;
FDelegateHandle GAssetPostImportHandle;
FDelegateHandle GAssetReimportHandle;
FDelegateHandle GAssetLoadedHandle;
FTSTicker::FDelegateHandle GDeferredFinalizeTickerHandle;
TArray<TWeakObjectPtr<USkeletalMesh>> GPendingMeshes;
TArray<TWeakObjectPtr<UControlRigBlueprint>> GPendingLoadedRigs;
TSet<TWeakObjectPtr<USkeletalMesh>> GSuppressedReimportMeshes;

bool IsMmdMesh(const USkeletalMesh* Mesh)
{
    return Mesh &&
        Cast<UMMDPmxImportData>(Mesh->GetAssetImportData()) != nullptr;
}

bool IsPotentialGeneratedMmdRig(const UControlRigBlueprint* Blueprint)
{
    if (!Blueprint)
    {
        return false;
    }

    const FString Name = Blueprint->GetName();
    if (!Name.StartsWith(TEXT("CR_")) && !Name.StartsWith(TEXT("CRMMD_")))
    {
        return false;
    }

    return Blueprint->GetPathName().Contains(TEXT("/Rig/"));
}

USkeletalMesh* ResolveSourceMmdMesh(UControlRigBlueprint& Blueprint)
{
    UObject* SourceObject = Blueprint.GetSourceHierarchyImport().LoadSynchronous();
    USkeletalMesh* Mesh = Cast<USkeletalMesh>(SourceObject);
    if (!Mesh)
    {
        Mesh = Blueprint.GetPreviewSkeletalMesh().LoadSynchronous();
    }
    return IsMmdMesh(Mesh) ? Mesh : nullptr;
}

FString MakeRigObjectPath(const USkeletalMesh& Mesh, const TCHAR* Prefix)
{
    const FString BasePath =
        FPackageName::GetLongPackagePath(Mesh.GetOutermost()->GetName());
    const FString AssetName = FString(Prefix) + Mesh.GetName();
    return BasePath / TEXT("Rig") / AssetName + TEXT(".") + AssetName;
}

UControlRigBlueprint* LoadGeneratedRig(USkeletalMesh& Mesh, const TCHAR* Prefix)
{
    const FString ObjectPath = MakeRigObjectPath(Mesh, Prefix);
    return LoadObject<UControlRigBlueprint>(
        nullptr, *ObjectPath, nullptr, LOAD_NoWarn);
}

int32 ControlCount(const URigHierarchy* Hierarchy)
{
    return Hierarchy
        ? Hierarchy->GetAllKeys(true, ERigElementType::Control).Num()
        : 0;
}

int32 BoneCount(const URigHierarchy* Hierarchy)
{
    return Hierarchy
        ? Hierarchy->GetAllKeys(true, ERigElementType::Bone).Num()
        : 0;
}

UControlRig* GetDefaultControlRig(UControlRigBlueprint& Blueprint)
{
    UClass* GeneratedClass = Blueprint.GeneratedClass.Get();
    return GeneratedClass
        ? Cast<UControlRig>(GeneratedClass->GetDefaultObject())
        : nullptr;
}

bool SynchronizeRigShapeLibraries(UControlRigBlueprint& Blueprint)
{
    UControlRig* DefaultRig = GetDefaultControlRig(Blueprint);
    if (!DefaultRig) return false;

    // ShapeLibraries on the editor Blueprint and on the runtime CDO are
    // separate serialized properties. Hierarchy/VM propagation does not copy
    // this editor-authored state. Persist it on the CDO so a fresh instance
    // restores the same libraries without opening the Control Rig editor.
    const FArrayProperty* Property = FindFProperty<FArrayProperty>(
        UControlRig::StaticClass(), TEXT("ShapeLibraries"));
    if (!ensure(Property)) return false;
    const auto& Libraries = Blueprint.GetShapeLibraries();
    const bool bDefaultChanged = DefaultRig->GetShapeLibraries() != Libraries;
    auto CopyLibraries = [&](UControlRig* Rig)
    {
        if (Rig && Rig->GetShapeLibraries() != Libraries)
        {
            Property->CopyCompleteValue(Property->ContainerPtrToValuePtr<void>(Rig), &Libraries);
        }
    };
    CopyLibraries(DefaultRig);

    // A Sequencer section can already own an instance when deferred import /
    // load finalization runs. Repair that instance as well as future ones.
    TArray<UObject*> Instances;
    DefaultRig->GetArchetypeInstances(Instances);
    for (UObject* Instance : Instances)
    {
        if (Instance && Instance->GetClass() == Blueprint.GeneratedClass)
            CopyLibraries(Cast<UControlRig>(Instance));
    }
    return bDefaultChanged;
}

void NotifySequencerRigPackageReady(UControlRigBlueprint& Blueprint)
{
    // UE5.8 exposes this specifically so Sequencer can refresh RigVMHost
    // instances after a package has fully finished loading. Programmatically
    // generated rigs do not pass through the normal Control Rig editor open /
    // compile lifecycle, so publish the same end-load notification ourselves
    // from the deferred editor tick.
    if (UControlRig* DefaultRig = GetDefaultControlRig(Blueprint))
    {
        // Shape libraries are soft references. VM readiness alone does not
        // mean the editor has their shape proxies available for visualization.
        for (const TSoftObjectPtr<UControlRigShapeLibrary>& Library : DefaultRig->GetShapeLibraries())
        {
            Library.LoadSynchronous();
        }
        DefaultRig->BroadCastEndLoadPackage();
    }

    // Track end-load notification refreshes the runtime host, but does not
    // guarantee that an already active edit mode rebuilds its viewport shapes.
    // Request the same deferred shape reconstruction that editor compilation
    // normally triggers, without recompiling healthy rigs or changing visibility.
    if (GEditor)
    {
        if (FControlRigEditMode* Mode = static_cast<FControlRigEditMode*>(
            GLevelEditorModeTools().GetActiveMode(FControlRigEditMode::ModeName.Resolve())))
        {
            for (const TWeakObjectPtr<UControlRig>& WeakRig : Mode->GetControlRigs())
            {
                if (UControlRig* Rig = WeakRig.Get(); Rig && Rig->GetClass() == Blueprint.GeneratedClass)
                    Mode->RequestToRecreateControlShapeActors(Rig);
            }
        }
    }
}

bool ValidateRuntimeRig(UControlRigBlueprint& Blueprint, FString& OutReason)
{
    if (Blueprint.Status == BS_Error)
    {
        OutReason = TEXT("Blueprint status is BS_Error");
        return false;
    }

    URigHierarchy* BlueprintHierarchy = Blueprint.GetHierarchy();
    if (!BlueprintHierarchy)
    {
        OutReason = TEXT("Blueprint hierarchy is null");
        return false;
    }

    const int32 BlueprintControls = ControlCount(BlueprintHierarchy);
    const int32 BlueprintBones = BoneCount(BlueprintHierarchy);
    if (BlueprintControls <= 0 || BlueprintBones <= 0)
    {
        OutReason = FString::Printf(
            TEXT("Blueprint hierarchy is incomplete (controls=%d bones=%d)"),
            BlueprintControls, BlueprintBones);
        return false;
    }

    UControlRig* DefaultRig = GetDefaultControlRig(Blueprint);
    if (!DefaultRig)
    {
        OutReason = TEXT("GeneratedClass CDO is not a UControlRig");
        return false;
    }

    URigHierarchy* DefaultHierarchy = DefaultRig->GetHierarchy();
    const int32 DefaultControls = ControlCount(DefaultHierarchy);
    const int32 DefaultBones = BoneCount(DefaultHierarchy);
    if (!DefaultHierarchy ||
        DefaultControls != BlueprintControls ||
        DefaultBones != BlueprintBones)
    {
        OutReason = FString::Printf(
            TEXT("CDO hierarchy does not match Blueprint (BP controls=%d bones=%d, CDO controls=%d bones=%d)"),
            BlueprintControls, BlueprintBones, DefaultControls, DefaultBones);
        return false;
    }

    TStrongObjectPtr<UControlRig> Probe(NewObject<UControlRig>(GetTransientPackage(), Blueprint.GeneratedClass));
    if (!Probe.Get())
    {
        OutReason = TEXT("CreateControlRig returned null");
        return false;
    }

    Probe->Initialize(true);

    if (Blueprint.GetShapeLibraries().IsEmpty() ||
        DefaultRig->GetShapeLibraries() != Blueprint.GetShapeLibraries() ||
        Probe->GetShapeLibraries() != Blueprint.GetShapeLibraries())
    {
        OutReason = TEXT("runtime shape libraries do not match the authored Blueprint");
        return false;
    }

    URigHierarchy* ProbeHierarchy = Probe->GetHierarchy();
    const int32 ProbeControls = ControlCount(ProbeHierarchy);
    const int32 ProbeBones = BoneCount(ProbeHierarchy);
    if (!ProbeHierarchy ||
        ProbeControls != BlueprintControls ||
        ProbeBones != BlueprintBones)
    {
        OutReason = FString::Printf(
            TEXT("fresh runtime hierarchy does not match Blueprint (BP controls=%d bones=%d, runtime controls=%d bones=%d)"),
            BlueprintControls, BlueprintBones, ProbeControls, ProbeBones);
        return false;
    }

    const FName ForwardsSolveEvent = FRigUnit_BeginExecution::EventName.Resolve();
    const FName BackwardsSolveEvent = FRigUnit_InverseExecution::EventName.Resolve();
    if (!Probe->SupportsEvent(ForwardsSolveEvent))
    {
        OutReason = TEXT("fresh runtime instance does not support Forwards Solve");
        return false;
    }
    if (!Probe->SupportsEvent(BackwardsSolveEvent))
    {
        OutReason = TEXT("fresh runtime instance does not support Backwards Solve");
        return false;
    }

    if (!Probe->InitializeVMs(ForwardsSolveEvent))
    {
        OutReason = TEXT("fresh runtime instance failed to initialize the Forwards Solve VM");
        return false;
    }

    if (!Probe->Execute(ForwardsSolveEvent))
    {
        OutReason = TEXT("fresh runtime instance failed to execute Forwards Solve");
        return false;
    }

    return true;
}

bool RebuildGeneratedRigRuntime(
    UControlRigBlueprint& Blueprint,
    TArray<FString>& Warnings,
    TArray<UPackage*>& PackagesToSave,
    bool bForceStructuralCompile)
{
    if (SynchronizeRigShapeLibraries(Blueprint))
    {
        Blueprint.MarkPackageDirty();
        PackagesToSave.AddUnique(Blueprint.GetOutermost());
    }
    FString InitialValidationReason;
    if (!bForceStructuralCompile &&
        ValidateRuntimeRig(Blueprint, InitialValidationReason))
    {
        // A healthy CDO / fresh runtime instance can still leave a Sequencer
        // track holding an instance created before package end-load. UE5.8's
        // explicit end-load broadcast exists to refresh exactly those hosts.
        NotifySequencerRigPackageReady(Blueprint);
        return true;
    }

    if (!bForceStructuralCompile)
    {
        UE_LOG(
            LogMMD2Unreal,
            Display,
            TEXT("[ControlRig] Repairing cold-loaded rig '%s': %s"),
            *Blueprint.GetPathName(),
            *InitialValidationReason);
    }

    // The importer replaces both the Rig Hierarchy and the RigVM graph. That is
    // a structural Blueprint edit, not merely a bytecode change. Explicitly
    // invalidate the skeleton/generated-class pipeline before the final compile
    // so the Control Rig compiler rebuilds the class/CDO just as the editor's
    // Compile button does after hierarchy/graph authoring.
    FBlueprintEditorUtils::MarkBlueprintAsStructurallyModified(&Blueprint);

    FKismetEditorUtilities::CompileBlueprint(&Blueprint,
        EBlueprintCompileOptions::SkipGarbageCollection, nullptr);
    Blueprint.RecompileVM();

    if (Blueprint.Status == BS_Error || !Blueprint.GeneratedClass)
    {
        Warnings.Add(FString::Printf(
            TEXT("Control Rig '%s' failed structural Blueprint compilation"),
            *Blueprint.GetPathName()));
        return false;
    }

    // Programmatic hierarchy edits deliberately suppress the interactive
    // per-element notifications while building. Publish the finished Blueprint
    // hierarchy/pose/draw state to the regenerated CDO and any live Sequencer
    // instances in one pass.
    Blueprint.PropagateHierarchyFromBPToInstances();
    Blueprint.PropagateDrawInstructionsFromBPToInstances();
    Blueprint.PropagatePoseFromBPToInstances();
    Blueprint.RequestRigVMInit();

    if (UControlRig* DefaultRig = GetDefaultControlRig(Blueprint))
    {
        DefaultRig->RequestInit();
        DefaultRig->Initialize(true);
    }

    // Compilation / CDO initialization can replace the default object.
    SynchronizeRigShapeLibraries(Blueprint);

    FString ValidationReason;
    if (!ValidateRuntimeRig(Blueprint, ValidationReason))
    {
        Warnings.Add(FString::Printf(
            TEXT("Control Rig '%s' is still not runtime-ready after structural compilation: %s"),
            *Blueprint.GetPathName(), *ValidationReason));
        return false;
    }

    NotifySequencerRigPackageReady(Blueprint);
    Blueprint.MarkPackageDirty();
    PackagesToSave.AddUnique(Blueprint.GetOutermost());

    UE_LOG(
        LogMMD2Unreal,
        Display,
        TEXT("[ControlRig] Runtime-ready structural compile completed for '%s'"),
        *Blueprint.GetPathName());
    return true;
}

void LogWarnings(const TArray<FString>& Warnings)
{
    for (const FString& Warning : Warnings)
    {
        UE_LOG(LogMMD2Unreal, Warning, TEXT("[ControlRig] %s"), *Warning);
    }
}

bool TickDeferredFinalization(float /*DeltaTime*/)
{
    GDeferredFinalizeTickerHandle.Reset();

    TArray<TWeakObjectPtr<USkeletalMesh>> Pending = MoveTemp(GPendingMeshes);
    GPendingMeshes.Reset();
    TArray<TWeakObjectPtr<UControlRigBlueprint>> PendingRigs =
        MoveTemp(GPendingLoadedRigs);
    GPendingLoadedRigs.Reset();

    for (const TWeakObjectPtr<USkeletalMesh>& WeakMesh : Pending)
    {
        USkeletalMesh* Mesh = WeakMesh.Get();
        if (!IsMmdMesh(Mesh))
        {
            continue;
        }

        TArray<FString> Warnings;
        const bool bReady =
            FMMDPmxFinalizeProgress::FinalizeGeneratedRigsNow(*Mesh, Warnings);
        LogWarnings(Warnings);

        if (!bReady)
        {
            UE_LOG(
                LogMMD2Unreal,
                Error,
                TEXT("[ControlRig] Deferred post-import runtime finalization failed for '%s'"),
                *Mesh->GetPathName());
        }
    }

    for (const TWeakObjectPtr<UControlRigBlueprint>& WeakBlueprint : PendingRigs)
    {
        UControlRigBlueprint* Blueprint = WeakBlueprint.Get();
        if (!IsPotentialGeneratedMmdRig(Blueprint) ||
            !ResolveSourceMmdMesh(*Blueprint))
        {
            continue;
        }

        TArray<FString> Warnings;
        TArray<UPackage*> PackagesToSave;
        const bool bReady =
            RebuildGeneratedRigRuntime(*Blueprint, Warnings, PackagesToSave, false);

        if (bReady && !PackagesToSave.IsEmpty())
        {
            if (!UEditorLoadingAndSavingUtils::SavePackages(PackagesToSave, true))
            {
                Warnings.Add(FString::Printf(
                    TEXT("Cold-loaded Control Rig '%s' could not be saved after runtime repair"),
                    *Blueprint->GetPathName()));
            }
            else if (IAssetRegistry* AssetRegistry = IAssetRegistry::Get())
            {
                TArray<FString> RigFiles;
                for (UPackage* Package : PackagesToSave)
                {
                    if (Package)
                    {
                        RigFiles.Add(FPackageName::LongPackageNameToFilename(
                            Package->GetName(),
                            FPackageName::GetAssetPackageExtension()));
                    }
                }
                if (!RigFiles.IsEmpty())
                {
                    AssetRegistry->ScanFilesSynchronous(RigFiles, true);
                }
            }
        }

        LogWarnings(Warnings);
    }

    return false;
}

void EnsureDeferredTicker()
{
    if (!GDeferredFinalizeTickerHandle.IsValid())
    {
        GDeferredFinalizeTickerHandle = FTSTicker::GetCoreTicker().AddTicker(
            FTickerDelegate::CreateStatic(&TickDeferredFinalization),
            0.0f);
    }
}

void ScheduleMesh(USkeletalMesh* Mesh)
{
    if (!IsMmdMesh(Mesh))
    {
        return;
    }

    if (GSuppressedReimportMeshes.Contains(
            TWeakObjectPtr<USkeletalMesh>(Mesh)))
    {
        return;
    }

    for (const TWeakObjectPtr<USkeletalMesh>& Existing : GPendingMeshes)
    {
        if (Existing.Get() == Mesh)
        {
            return;
        }
    }

    GPendingMeshes.Add(Mesh);
    EnsureDeferredTicker();
}

void OnAssetPostImport(UFactory* Factory, UObject* CreatedObject)
{
    if (Cast<UMMDPmxFactory>(Factory))
    {
        bool bOverwriteControlRigs = true;
        if (UMMDPmxFactory::GetActiveReimportControlRigSelection(
                bOverwriteControlRigs) &&
            !bOverwriteControlRigs)
        {
            return;
        }
    }
    ScheduleMesh(Cast<USkeletalMesh>(CreatedObject));
}

void OnAssetReimport(UObject* ReimportedObject)
{
    USkeletalMesh* Mesh = Cast<USkeletalMesh>(ReimportedObject);
    if (Mesh && GSuppressedReimportMeshes.Contains(
            TWeakObjectPtr<USkeletalMesh>(Mesh)))
    {
        return;
    }
    ScheduleMesh(Mesh);
}

void ScheduleLoadedRig(UControlRigBlueprint* Blueprint)
{
    if (!IsPotentialGeneratedMmdRig(Blueprint))
    {
        return;
    }
    bool bOverwriteControlRigs = true;
    if (UMMDPmxFactory::GetActiveReimportControlRigSelection(
            bOverwriteControlRigs) &&
        !bOverwriteControlRigs)
    {
        return;
    }

    if (USkeletalMesh* SourceMesh = ResolveSourceMmdMesh(*Blueprint);
        SourceMesh && GSuppressedReimportMeshes.Contains(
            TWeakObjectPtr<USkeletalMesh>(SourceMesh)))
    {
        return;
    }

    for (const TWeakObjectPtr<UControlRigBlueprint>& Existing : GPendingLoadedRigs)
    {
        if (Existing.Get() == Blueprint)
        {
            return;
        }
    }

    GPendingLoadedRigs.Add(Blueprint);
    EnsureDeferredTicker();
}

void OnAssetLoaded(UObject* LoadedObject)
{
    // Asset loading may be driven by async loading. Never mutate the editor
    // queue from a non-game thread; synchronous Sequencer/Content Browser loads
    // arrive on the game thread and are the path this self-heal targets.
    if (!IsInGameThread())
    {
        return;
    }
    ScheduleLoadedRig(Cast<UControlRigBlueprint>(LoadedObject));
}

void BindFinalizeImportDelegates()
{
    UImportSubsystem* Subsystem = GEditor ? GEditor->GetEditorSubsystem<UImportSubsystem>() : nullptr;
    if (!Subsystem) return;
    GFinalizeImportSubsystem = Subsystem;
    if (!GAssetPostImportHandle.IsValid())
    {
        GAssetPostImportHandle =
            Subsystem->OnAssetPostImport.AddStatic(&OnAssetPostImport);
    }
    if (!GAssetReimportHandle.IsValid())
    {
        GAssetReimportHandle =
            Subsystem->OnAssetReimport.AddStatic(&OnAssetReimport);
    }
}
}

void FMMDPmxFinalizeProgress::Startup()
{
    // Default-phase editor modules can load before the editor subsystems.
    BindFinalizeImportDelegates();
    if (!GFinalizeImportSubsystem.IsValid() && !GFinalizeImportInitHandle.IsValid())
    {
        GFinalizeImportInitHandle = FCoreDelegates::OnPostEngineInit.AddStatic(&BindFinalizeImportDelegates);
    }
    if (!GAssetLoadedHandle.IsValid())
    {
        GAssetLoadedHandle =
            FCoreUObjectDelegates::OnAssetLoaded.AddStatic(&OnAssetLoaded);
    }
}

void FMMDPmxFinalizeProgress::Shutdown()
{
    if (GFinalizeImportInitHandle.IsValid())
    {
        FCoreDelegates::OnPostEngineInit.Remove(GFinalizeImportInitHandle);
        GFinalizeImportInitHandle.Reset();
    }
    if (UImportSubsystem* Subsystem = GFinalizeImportSubsystem.Get())
    {
        Subsystem->OnAssetPostImport.Remove(GAssetPostImportHandle);
        Subsystem->OnAssetReimport.Remove(GAssetReimportHandle);
    }
    GFinalizeImportSubsystem.Reset();
    GAssetPostImportHandle.Reset();
    GAssetReimportHandle.Reset();
    if (GAssetLoadedHandle.IsValid())
    {
        FCoreUObjectDelegates::OnAssetLoaded.Remove(GAssetLoadedHandle);
        GAssetLoadedHandle.Reset();
    }
    if (GDeferredFinalizeTickerHandle.IsValid())
    {
        FTSTicker::GetCoreTicker().RemoveTicker(GDeferredFinalizeTickerHandle);
        GDeferredFinalizeTickerHandle.Reset();
    }
    GPendingMeshes.Reset();
    GPendingLoadedRigs.Reset();
    GSuppressedReimportMeshes.Reset();
}

void FMMDPmxFinalizeProgress::SuppressNextReimportFinalization(
    USkeletalMesh& Mesh)
{
    const TWeakObjectPtr<USkeletalMesh> WeakMesh(&Mesh);
    GSuppressedReimportMeshes.Add(WeakMesh);
    GPendingMeshes.RemoveAll(
        [&Mesh](const TWeakObjectPtr<USkeletalMesh>& Pending)
        {
            return Pending.Get() == &Mesh;
        });
    GPendingLoadedRigs.RemoveAll(
        [&Mesh](const TWeakObjectPtr<UControlRigBlueprint>& Pending)
        {
            UControlRigBlueprint* Blueprint = Pending.Get();
            return Blueprint && ResolveSourceMmdMesh(*Blueprint) == &Mesh;
        });

    AsyncTask(ENamedThreads::GameThread, [WeakMesh]()
    {
        GSuppressedReimportMeshes.Remove(WeakMesh);
    });
}

bool FMMDPmxFinalizeProgress::FinalizeGeneratedRigsNow(
    USkeletalMesh& Mesh,
    TArray<FString>& Warnings)
{
    if (!IsMmdMesh(&Mesh))
    {
        return false;
    }

    TArray<UPackage*> PackagesToSave;
    bool bAllReady = true;
    int32 FoundRigCount = 0;

    for (const TCHAR* Prefix : {TEXT("CR_"), TEXT("CRMMD_")})
    {
        UControlRigBlueprint* Blueprint = LoadGeneratedRig(Mesh, Prefix);
        if (!Blueprint)
        {
            Warnings.Add(FString::Printf(
                TEXT("Generated Control Rig '%s' could not be loaded for deferred finalization"),
                *MakeRigObjectPath(Mesh, Prefix)));
            bAllReady = false;
            continue;
        }

        ++FoundRigCount;
        bAllReady &=
            RebuildGeneratedRigRuntime(*Blueprint, Warnings, PackagesToSave, false);
    }

    if (FoundRigCount != 2)
    {
        Warnings.Add(FString::Printf(
            TEXT("Expected two generated Control Rigs for '%s', but found %d"),
            *Mesh.GetName(), FoundRigCount));
        bAllReady = false;
    }

    if (bAllReady &&
        !PackagesToSave.IsEmpty() &&
        !UEditorLoadingAndSavingUtils::SavePackages(PackagesToSave, true))
    {
        Warnings.Add(FString::Printf(
            TEXT("Generated Control Rig packages for '%s' could not be saved after deferred structural compilation"),
            *Mesh.GetName()));
        bAllReady = false;
    }

    if (!PackagesToSave.IsEmpty())
    {
        if (IAssetRegistry* AssetRegistry = IAssetRegistry::Get())
        {
            TArray<FString> RigFiles;
            RigFiles.Reserve(PackagesToSave.Num());
            for (UPackage* Package : PackagesToSave)
            {
                if (Package)
                {
                    RigFiles.Add(FPackageName::LongPackageNameToFilename(
                        Package->GetName(),
                        FPackageName::GetAssetPackageExtension()));
                }
            }
            if (!RigFiles.IsEmpty())
            {
                AssetRegistry->ScanFilesSynchronous(RigFiles, true);
            }
        }
    }

    if (bAllReady)
    {
        UE_LOG(
            LogMMD2Unreal,
            Display,
            TEXT("[ControlRig] CR_%s and CRMMD_%s are runtime-ready after deferred validation/repair, Sequencer end-load notification, and save"),
            *Mesh.GetName(),
            *Mesh.GetName());
    }

    return bAllReady;
}
