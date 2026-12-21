#include "Import/MMDPmxPostProcessRepair.h"

#include "Animation/AnimBlueprint.h"
#include "Animation/AnimInstance.h"
#include "Animation/AnimBlueprintGeneratedClass.h"
#include "AnimationGraphSchema.h"
#include "AnimGraphNode_Root.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "AssetRegistry/IAssetRegistry.h"
#include "Async/Async.h"
#include "Containers/Ticker.h"
#include "EdGraph/EdGraph.h"
#include "EdGraph/EdGraphNode.h"
#include "Editor.h"
#include "Misc/CoreDelegates.h"
#include "Subsystems/ImportSubsystem.h"
#include "Editor/EditorEngine.h"
#include "Engine/SkeletalMesh.h"
#include "Factories/Factory.h"
#include "FileHelpers.h"
#include "Import/MMDImportData.h"
#include "Import/MMDPmxFactory.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "MMD2UnrealCoreModule.h"
#include "Misc/PackageName.h"
#include "UObject/Package.h"
#include "UObject/SoftObjectPath.h"
#include "UObject/UObjectGlobals.h"

namespace
{
FDelegateHandle GPostProcessImportInitHandle;
TWeakObjectPtr<UImportSubsystem> GPostProcessImportSubsystem;
FDelegateHandle GPostProcessAssetPostImportHandle;
FDelegateHandle GPostProcessAssetLoadedHandle;
FDelegateHandle GPostProcessBlueprintPreCompileHandle;
FTSTicker::FDelegateHandle GPostProcessRepairTickerHandle;
TArray<TWeakObjectPtr<USkeletalMesh>> GPendingPostProcessMeshes;
TSet<FString> GSuppressedReimportMeshPaths;
TSet<FString> GSuppressedPostProcessBlueprintPaths;

bool IsMmdMesh(const USkeletalMesh* Mesh)
{
    return Mesh &&
        Cast<UMMDPmxImportData>(Mesh->GetAssetImportData()) != nullptr;
}

FString MakePostProcessObjectPath(const USkeletalMesh& Mesh)
{
    const FString BasePath =
        FPackageName::GetLongPackagePath(Mesh.GetOutermost()->GetName());
    const FString AssetName = TEXT("ABP_Post_") + Mesh.GetName();
    return BasePath / TEXT("Rig") / AssetName + TEXT(".") + AssetName;
}

bool IsMeshRepairSuppressed(const USkeletalMesh* Mesh)
{
    return Mesh && GSuppressedReimportMeshPaths.Contains(Mesh->GetPathName());
}

bool IsPostProcessRepairSuppressed(const UAnimBlueprint* Blueprint)
{
    return Blueprint &&
        GSuppressedPostProcessBlueprintPaths.Contains(Blueprint->GetPathName());
}

bool IsPostProcessOverwriteDisabledForActiveReimport()
{
    bool bOverwritePhysicsAsset = true;
    bool bOverwritePostProcessAnimBlueprint = true;
    return UMMDPmxFactory::GetActiveReimportAssetSelection(
        bOverwritePhysicsAsset, bOverwritePostProcessAnimBlueprint) &&
        !bOverwritePostProcessAnimBlueprint;
}

bool IsNamedMainAnimGraph(const UEdGraph* Graph)
{
    return Graph &&
        Graph->GetFName() == TEXT("AnimGraph") &&
        Graph->GetSchema() &&
        Graph->GetSchema()->IsA<UAnimationGraphSchema>();
}

bool HasGeneratedPostProcessMarker(const UAnimBlueprint& Blueprint)
{
    TArray<UEdGraph*> Graphs;
    Blueprint.GetAllGraphs(Graphs);
    for (const UEdGraph* Graph : Graphs)
    {
        if (!Graph)
        {
            continue;
        }
        for (const UEdGraphNode* Node : Graph->Nodes)
        {
            if (Node && Node->GetClass()->GetFName() == TEXT("MMDPmxConstraintAnimGraphNode"))
            {
                return true;
            }
        }
    }
    return false;
}

bool IsGeneratedMmdPostProcessBlueprint(const UAnimBlueprint* Blueprint)
{
    return Blueprint &&
        Blueprint->GetName().StartsWith(TEXT("ABP_Post_")) &&
        Blueprint->GetPathName().Contains(TEXT("/Rig/")) &&
        HasGeneratedPostProcessMarker(*Blueprint);
}

int32 ScoreGeneratedPostProcessGraph(const UEdGraph* Graph)
{
    if (!Graph)
    {
        return MIN_int32;
    }

    int32 Score = Graph->GetOuter() && Graph->GetOuter()->IsA<UAnimBlueprint>() ? 10 : 0;
    for (const UEdGraphNode* Node : Graph->Nodes)
    {
        if (!Node)
        {
            continue;
        }

        if (Node->IsA<UAnimGraphNode_Root>())
        {
            Score += 100;
        }

        const FName ClassName = Node->GetClass()->GetFName();
        if (ClassName == TEXT("MMDPmxConstraintAnimGraphNode"))
        {
            Score += 1000;
        }
        else if (ClassName == TEXT("AnimGraphNode_KawaiiPhysics"))
        {
            Score += 100;
        }
    }
    return Score;
}

void LogAnimGraphInventory(const UAnimBlueprint& Blueprint, const TCHAR* Phase)
{
    int32 FunctionAnimGraphRefs = 0;
    TSet<const UEdGraph*> UniqueFunctionAnimGraphs;
    for (const TObjectPtr<UEdGraph>& GraphPtr : Blueprint.FunctionGraphs)
    {
        const UEdGraph* Graph = GraphPtr.Get();
        if (IsNamedMainAnimGraph(Graph))
        {
            ++FunctionAnimGraphRefs;
            UniqueFunctionAnimGraphs.Add(Graph);
        }
    }

    TArray<UEdGraph*> AllGraphs;
    Blueprint.GetAllGraphs(AllGraphs);
    int32 AllAnimGraphOccurrences = 0;
    TSet<const UEdGraph*> UniqueAllAnimGraphs;
    for (const UEdGraph* Graph : AllGraphs)
    {
        if (IsNamedMainAnimGraph(Graph))
        {
            ++AllAnimGraphOccurrences;
            UniqueAllAnimGraphs.Add(Graph);
        }
    }

    UE_LOG(
        LogMMD2Unreal,
        Display,
        TEXT("[PostProcess] %s '%s': status=%d functionGraphs=%d AnimGraphRefs=%d uniqueAnimGraphs=%d allAnimGraphOccurrences=%d uniqueAllAnimGraphs=%d"),
        Phase,
        *Blueprint.GetPathName(),
        static_cast<int32>(Blueprint.Status),
        Blueprint.FunctionGraphs.Num(),
        FunctionAnimGraphRefs,
        UniqueFunctionAnimGraphs.Num(),
        AllAnimGraphOccurrences,
        UniqueAllAnimGraphs.Num());
}

bool NormalizeFunctionGraphReferences(UAnimBlueprint& Blueprint)
{
    TArray<TObjectPtr<UEdGraph>> NormalizedGraphs;
    NormalizedGraphs.Reserve(Blueprint.FunctionGraphs.Num());
    TSet<UEdGraph*> SeenGraphs;

    for (const TObjectPtr<UEdGraph>& GraphPtr : Blueprint.FunctionGraphs)
    {
        UEdGraph* Graph = GraphPtr.Get();
        if (Graph && !SeenGraphs.Contains(Graph))
        {
            SeenGraphs.Add(Graph);
            NormalizedGraphs.Add(Graph);
        }
    }

    TArray<UEdGraph*> MainAnimGraphs;
    for (const TObjectPtr<UEdGraph>& GraphPtr : NormalizedGraphs)
    {
        UEdGraph* Graph = GraphPtr.Get();
        if (IsNamedMainAnimGraph(Graph))
        {
            MainAnimGraphs.Add(Graph);
        }
    }

    UEdGraph* CanonicalAnimGraph = nullptr;
    if (!MainAnimGraphs.IsEmpty())
    {
        CanonicalAnimGraph = MainAnimGraphs[0];
        int32 CanonicalScore = ScoreGeneratedPostProcessGraph(CanonicalAnimGraph);
        for (int32 Index = 1; Index < MainAnimGraphs.Num(); ++Index)
        {
            UEdGraph* Candidate = MainAnimGraphs[Index];
            const int32 CandidateScore = ScoreGeneratedPostProcessGraph(Candidate);
            if (CandidateScore > CanonicalScore)
            {
                CanonicalAnimGraph = Candidate;
                CanonicalScore = CandidateScore;
            }
        }
    }

    if (CanonicalAnimGraph && MainAnimGraphs.Num() > 1)
    {
        NormalizedGraphs.RemoveAll(
            [CanonicalAnimGraph](const TObjectPtr<UEdGraph>& GraphPtr)
            {
                UEdGraph* Graph = GraphPtr.Get();
                return IsNamedMainAnimGraph(Graph) && Graph != CanonicalAnimGraph;
            });
    }

    bool bChanged = NormalizedGraphs.Num() != Blueprint.FunctionGraphs.Num();
    if (!bChanged)
    {
        for (int32 Index = 0; Index < NormalizedGraphs.Num(); ++Index)
        {
            if (NormalizedGraphs[Index].Get() != Blueprint.FunctionGraphs[Index].Get())
            {
                bChanged = true;
                break;
            }
        }
    }

    if (!bChanged)
    {
        return false;
    }

    Blueprint.Modify();
    Blueprint.FunctionGraphs = MoveTemp(NormalizedGraphs);
    Blueprint.MarkPackageDirty();
    return true;
}

bool ValidateSingleCompiledAnimGraph(
    const UAnimBlueprint& Blueprint,
    TArray<FString>& Warnings)
{
    int32 MainAnimGraphCount = 0;
    for (const TObjectPtr<UEdGraph>& GraphPtr : Blueprint.FunctionGraphs)
    {
        if (IsNamedMainAnimGraph(GraphPtr.Get()))
        {
            ++MainAnimGraphCount;
        }
    }

    if (MainAnimGraphCount == 1)
    {
        return true;
    }

    Warnings.Add(FString::Printf(
        TEXT("Generated post-process AnimBlueprint '%s' has %d top-level AnimGraph functions; expected exactly one"),
        *Blueprint.GetPathName(), MainAnimGraphCount));
    return false;
}

bool RepairGeneratedPostProcess(USkeletalMesh& Mesh, TArray<FString>& Warnings)
{
    // Reimport asset checkboxes are a hard write boundary. A repair may have
    // been queued before the reimport dialog opened, so re-check the active
    // selection at the final mutation entry point before even loading ABP_Post.
    if (IsMeshRepairSuppressed(&Mesh) ||
        IsPostProcessOverwriteDisabledForActiveReimport())
    {
        return true;
    }

    const FString ObjectPath = MakePostProcessObjectPath(Mesh);
    UAnimBlueprint* Blueprint = LoadObject<UAnimBlueprint>(
        nullptr, *ObjectPath, nullptr, LOAD_NoWarn);
    if (!Blueprint)
    {
        return true;
    }

    UClass* PreviouslyBoundClass = Mesh.GetPostProcessAnimBlueprint().Get();
    if (PreviouslyBoundClass &&
        PreviouslyBoundClass->GetOutermost() != Blueprint->GetOutermost())
    {
        // A user replaced the generated post-process class with another asset.
        // Do not override that choice during cold-load self-healing.
        return true;
    }

    LogAnimGraphInventory(*Blueprint, TEXT("before repair"));

    const bool bWasBroken =
        Blueprint->Status == BS_Error || !Blueprint->GeneratedClass;
    const bool bStructureChanged = NormalizeFunctionGraphReferences(*Blueprint);
    FBlueprintEditorUtils::PurgeNullGraphs(Blueprint);

    if (!ValidateSingleCompiledAnimGraph(*Blueprint, Warnings))
    {
        LogAnimGraphInventory(*Blueprint, TEXT("failed structural repair"));
        return false;
    }

    if (!bStructureChanged && !bWasBroken)
    {
        return true;
    }

    if (bStructureChanged)
    {
        FBlueprintEditorUtils::MarkBlueprintAsStructurallyModified(Blueprint);
    }

    FKismetEditorUtilities::CompileBlueprint(
        Blueprint,
        EBlueprintCompileOptions::SkipGarbageCollection,
        nullptr);

    UAnimBlueprintGeneratedClass* GeneratedClass =
        Cast<UAnimBlueprintGeneratedClass>(Blueprint->GeneratedClass);
    if (Blueprint->Status == BS_Error || !GeneratedClass)
    {
        Warnings.Add(FString::Printf(
            TEXT("Generated post-process AnimBlueprint '%s' still fails compilation after AnimGraph normalization"),
            *Blueprint->GetPathName()));
        LogAnimGraphInventory(*Blueprint, TEXT("compile failed"));
        return false;
    }

    Blueprint->MarkPackageDirty();
    TArray<UPackage*> PackagesToSave;
    PackagesToSave.AddUnique(Blueprint->GetOutermost());

    if (Mesh.GetPostProcessAnimBlueprint().Get() != GeneratedClass)
    {
        Mesh.SetPostProcessAnimBlueprint(GeneratedClass);
        Mesh.MarkPackageDirty();
        PackagesToSave.AddUnique(Mesh.GetOutermost());
    }

    if (!UEditorLoadingAndSavingUtils::SavePackages(PackagesToSave, true))
    {
        Warnings.Add(FString::Printf(
            TEXT("Generated post-process AnimBlueprint '%s' compiled successfully but its repaired package could not be saved"),
            *Blueprint->GetPathName()));
        return false;
    }

    if (IAssetRegistry* AssetRegistry = IAssetRegistry::Get())
    {
        TArray<FString> FilesToRescan;
        for (UPackage* PackageToRescan : PackagesToSave)
        {
            if (PackageToRescan)
            {
                FilesToRescan.Add(FPackageName::LongPackageNameToFilename(
                    PackageToRescan->GetName(), FPackageName::GetAssetPackageExtension()));
            }
        }
        if (!FilesToRescan.IsEmpty())
        {
            AssetRegistry->ScanFilesSynchronous(FilesToRescan, true);
        }
    }

    UE_LOG(
        LogMMD2Unreal,
        Display,
        TEXT("[PostProcess] Repaired, compiled, rebound and saved '%s' for mesh '%s'"),
        *Blueprint->GetPathName(), *Mesh.GetPathName());
    LogAnimGraphInventory(*Blueprint, TEXT("after repair"));
    return true;
}

void LogWarnings(const TArray<FString>& Warnings)
{
    for (const FString& Warning : Warnings)
    {
        UE_LOG(LogMMD2Unreal, Warning, TEXT("[PostProcess] %s"), *Warning);
    }
}

bool TickPostProcessRepair(float /*DeltaTime*/)
{
    GPostProcessRepairTickerHandle.Reset();

    TArray<TWeakObjectPtr<USkeletalMesh>> Pending =
        MoveTemp(GPendingPostProcessMeshes);
    GPendingPostProcessMeshes.Reset();

    for (const TWeakObjectPtr<USkeletalMesh>& WeakMesh : Pending)
    {
        USkeletalMesh* Mesh = WeakMesh.Get();
        if (!IsMmdMesh(Mesh) ||
            IsMeshRepairSuppressed(Mesh) ||
            IsPostProcessOverwriteDisabledForActiveReimport())
        {
            continue;
        }

        TArray<FString> Warnings;
        if (!RepairGeneratedPostProcess(*Mesh, Warnings))
        {
            UE_LOG(
                LogMMD2Unreal,
                Error,
                TEXT("[PostProcess] Deferred generated AnimBlueprint repair failed for '%s'"),
                *Mesh->GetPathName());
        }
        LogWarnings(Warnings);
    }
    return false;
}

void EnsureTicker()
{
    if (!GPostProcessRepairTickerHandle.IsValid())
    {
        GPostProcessRepairTickerHandle = FTSTicker::GetCoreTicker().AddTicker(
            FTickerDelegate::CreateStatic(&TickPostProcessRepair),
            0.0f);
    }
}

void ScheduleMesh(USkeletalMesh* Mesh)
{
    if (!IsMmdMesh(Mesh) ||
        IsMeshRepairSuppressed(Mesh) ||
        IsPostProcessOverwriteDisabledForActiveReimport())
    {
        return;
    }

    for (const TWeakObjectPtr<USkeletalMesh>& Existing : GPendingPostProcessMeshes)
    {
        if (Existing.Get() == Mesh)
        {
            return;
        }
    }

    GPendingPostProcessMeshes.Add(Mesh);
    EnsureTicker();
}

void OnAssetPostImport(UFactory* Factory, UObject* CreatedObject)
{
    USkeletalMesh* Mesh = Cast<USkeletalMesh>(CreatedObject);
    if (Cast<UMMDPmxFactory>(Factory))
    {
        if (Mesh)
        {
            bool bOverwritePhysicsAsset = true;
            bool bOverwritePostProcessAnimBlueprint = true;
            const bool bSelectiveReimport = UMMDPmxFactory::GetActiveReimportAssetSelection(
                bOverwritePhysicsAsset, bOverwritePostProcessAnimBlueprint);
            if (!bSelectiveReimport || bOverwritePostProcessAnimBlueprint)
            {
                FMMDPmxPostProcessRepair::ClearReimportRepairSuppression(Mesh->GetPathName());
            }
        }
        return;
    }
    ScheduleMesh(Mesh);
}

void OnAssetLoaded(UObject* LoadedObject)
{
    USkeletalMesh* Mesh = Cast<USkeletalMesh>(LoadedObject);
    if (!Mesh)
    {
        return;
    }

    if (IsInGameThread())
    {
        ScheduleMesh(Mesh);
        return;
    }

    // UE5.8 may complete package loads off the game thread. Do not mutate the
    // editor queue there; carry only the stable object path back to the game
    // thread and resolve the mesh after the load callback has returned.
    const FSoftObjectPath MeshPath(Mesh);
    AsyncTask(ENamedThreads::GameThread, [MeshPath]()
    {
        ScheduleMesh(Cast<USkeletalMesh>(MeshPath.ResolveObject()));
    });
}

void OnBlueprintPreCompile(UBlueprint* Blueprint)
{
    // Compilation can be triggered transitively by a Skeleton rebuild even when
    // the user did not select Post Process AnimBP. Do not normalize or mutate a
    // generated graph from a global pre-compile hook.
    (void)Blueprint;
}

void BindPostProcessImportDelegates()
{
    UImportSubsystem* Subsystem = GEditor ? GEditor->GetEditorSubsystem<UImportSubsystem>() : nullptr;
    if (!Subsystem) return;
    GPostProcessImportSubsystem = Subsystem;
    if (!GPostProcessAssetPostImportHandle.IsValid())
    {
        GPostProcessAssetPostImportHandle =
            Subsystem->OnAssetPostImport.AddStatic(&OnAssetPostImport);
    }
}
}

void FMMDPmxPostProcessRepair::Startup()
{
    // Default-phase editor modules can load before the editor subsystems.
    BindPostProcessImportDelegates();
    if (!GPostProcessImportSubsystem.IsValid() && !GPostProcessImportInitHandle.IsValid())
    {
        GPostProcessImportInitHandle = FCoreDelegates::OnPostEngineInit.AddStatic(&BindPostProcessImportDelegates);
    }
    if (!GPostProcessAssetLoadedHandle.IsValid())
    {
        GPostProcessAssetLoadedHandle =
            FCoreUObjectDelegates::OnAssetLoaded.AddStatic(&OnAssetLoaded);
    }
    // Intentionally do not bind OnBlueprintPreCompile. Skeleton/core rebuilds
    // may cause UE to compile dependent AnimBPs; that must never authorize M2U
    // to rewrite the preserved graph.
}

void FMMDPmxPostProcessRepair::Shutdown()
{
    if (GPostProcessImportInitHandle.IsValid())
    {
        FCoreDelegates::OnPostEngineInit.Remove(GPostProcessImportInitHandle);
        GPostProcessImportInitHandle.Reset();
    }
    if (UImportSubsystem* Subsystem = GPostProcessImportSubsystem.Get())
    {
        Subsystem->OnAssetPostImport.Remove(GPostProcessAssetPostImportHandle);
    }
    GPostProcessImportSubsystem.Reset();
    GPostProcessAssetPostImportHandle.Reset();
    if (GPostProcessAssetLoadedHandle.IsValid())
    {
        FCoreUObjectDelegates::OnAssetLoaded.Remove(GPostProcessAssetLoadedHandle);
        GPostProcessAssetLoadedHandle.Reset();
    }
    if (GEditor && GPostProcessBlueprintPreCompileHandle.IsValid())
    {
        GEditor->OnBlueprintPreCompile().Remove(GPostProcessBlueprintPreCompileHandle);
        GPostProcessBlueprintPreCompileHandle.Reset();
    }
    if (GPostProcessRepairTickerHandle.IsValid())
    {
        FTSTicker::GetCoreTicker().RemoveTicker(GPostProcessRepairTickerHandle);
        GPostProcessRepairTickerHandle.Reset();
    }
    GPendingPostProcessMeshes.Reset();
    GSuppressedReimportMeshPaths.Reset();
    GSuppressedPostProcessBlueprintPaths.Reset();
}

void FMMDPmxPostProcessRepair::SuppressNextReimportRepair(USkeletalMesh& Mesh)
{
    const FString MeshPath = Mesh.GetPathName();
    const FString PostProcessPath = MakePostProcessObjectPath(Mesh);
    GSuppressedReimportMeshPaths.Add(MeshPath);
    GSuppressedPostProcessBlueprintPaths.Add(PostProcessPath);
    GPendingPostProcessMeshes.RemoveAll(
        [&MeshPath](const TWeakObjectPtr<USkeletalMesh>& Pending)
        {
            const USkeletalMesh* PendingMesh = Pending.Get();
            return PendingMesh && PendingMesh->GetPathName() == MeshPath;
        });

    // Unlike the old one-tick guard, this marker intentionally survives after
    // Reimport returns. Unchecked Post Process means the generated ABP is
    // read-only to M2U until a later Reimport explicitly regenerates it.
}

bool FMMDPmxPostProcessRepair::IsReimportRepairSuppressed(const FString& MeshObjectPath)
{
    return !MeshObjectPath.IsEmpty() &&
        GSuppressedReimportMeshPaths.Contains(MeshObjectPath);
}

void FMMDPmxPostProcessRepair::ClearReimportRepairSuppression(const FString& MeshObjectPath)
{
    if (MeshObjectPath.IsEmpty())
    {
        return;
    }

    GSuppressedReimportMeshPaths.Remove(MeshObjectPath);

    FString PackageName;
    FString MeshName;
    if (MeshObjectPath.Split(TEXT("."), &PackageName, &MeshName,
        ESearchCase::CaseSensitive, ESearchDir::FromEnd))
    {
        const FString BasePath = FPackageName::GetLongPackagePath(PackageName);
        const FString AssetName = TEXT("ABP_Post_") + MeshName;
        GSuppressedPostProcessBlueprintPaths.Remove(
            BasePath / TEXT("Rig") / AssetName + TEXT(".") + AssetName);
    }
}
