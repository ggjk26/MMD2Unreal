#include "Import/MMDPmxFactory.h"
#include "UObject/Package.h"

#include "Animation/Skeleton.h"
#include "Engine/SkeletalMesh.h"
#include "Import/MMDImportConflict.h"
#include "Import/MMDImportData.h"
#include "Import/MMDImportDialog.h"
#include "Import/MMDLocalization.h"
#include "Import/MMDPmxAssetImporter.h"
#include "Import/MMDPmxCoreReimport.h"
#include "Import/MMDPmxFinalizeProgress.h"
#include "Import/MMDPmxMaterialReimport.h"
#include "Import/MMDPmxMeshFinalization.h"
#include "Import/MMDPmxPostProcessRepair.h"
#include "Import/MMDPmxSdefBuilder.h"
#include "Materials/MaterialInterface.h"
#include "MMD2UnrealCoreModule.h"
#include "Misc/App.h"
#include "Misc/FeedbackContext.h"
#include "Misc/PackageName.h"
#include "Misc/Paths.h"
#include "Model/MMDModelData.h"
#include "Model/MMDTextAsset.h"
#include "RenderingThread.h"
#include "SkinnedAssetCompiler.h"
#include "UObject/StrongObjectPtr.h"
#include "UObject/UObjectGlobals.h"

namespace
{
struct FPmxReimportSelection
{
    bool bSkeletalMesh = true;
    bool bMaterials = false;
    bool bPhysicsAsset = false;
    bool bPostProcessAnimBlueprint = false;
    bool bIKRig = false;
    bool bControlRigs = false;
    bool bAllowWorldCollision = false;

    bool HasAnySelection() const
    {
        return bSkeletalMesh || bMaterials || bPhysicsAsset ||
            bPostProcessAnimBlueprint || bIKRig || bControlRigs;
    }
};

thread_local const FPmxReimportSelection* GActivePmxReimportSelection = nullptr;

class FScopedPmxReimportSelection
{
public:
    explicit FScopedPmxReimportSelection(const FPmxReimportSelection& InSelection)
        : Previous(GActivePmxReimportSelection)
    {
        GActivePmxReimportSelection = &InSelection;
    }

    ~FScopedPmxReimportSelection()
    {
        GActivePmxReimportSelection = Previous;
    }

private:
    const FPmxReimportSelection* Previous = nullptr;
};

bool IsEligiblePmxReimportTarget(const UObject& InParent, FName InName)
{
    const FString ObjectPath =
        InParent.GetOutermost()->GetName() + TEXT(".") + InName.ToString();
    const USkeletalMesh* ExistingMesh =
        LoadObject<USkeletalMesh>(nullptr, *ObjectPath, nullptr, LOAD_NoWarn);
    return ExistingMesh &&
        Cast<UMMDPmxImportData>(ExistingMesh->GetAssetImportData());
}

USkeletalMesh* FindExistingPmxMesh(UObject& InParent, FName InName)
{
    const FString ObjectPath =
        InParent.GetOutermost()->GetName() + TEXT(".") + InName.ToString();
    return LoadObject<USkeletalMesh>(nullptr, *ObjectPath, nullptr, LOAD_NoWarn);
}

void ConfigureRunOptionsForReimport(
    const FPmxReimportSelection& Selection,
    UMMDPmxImportOptions& Options)
{
    Options.bImportTextures = Selection.bMaterials;
    Options.bCreateMaterials = Selection.bMaterials;
    Options.bEnablePhysics =
        Selection.bPhysicsAsset || Selection.bPostProcessAnimBlueprint;
    Options.bCreateIKAsset = Selection.bIKRig;
    Options.bCreateRigBinding = Selection.bControlRigs;
    Options.bAllowWorldCollision =
        Selection.bPostProcessAnimBlueprint && Selection.bAllowWorldCollision;
}

void FinalizeFreshImportRenderState(
    USkeletalMesh& Mesh,
    TArray<FString>& Warnings)
{
    // Never drain the process-wide asset compiler here. The old Reimport path
    // used FinishAllCompilation(), which completed unrelated AnimSequence and
    // Blueprint work and expanded a one-asset operation into a project-wide
    // write. Only the imported mesh and its directly bound materials are ours.
    FSkinnedAssetCompilingManager::Get().FinishCompilation({ &Mesh });

    const bool bHasMorphTargets = !Mesh.GetMorphTargets().IsEmpty();
    TSet<UMaterialInterface*> SeenMaterials;
    for (const FSkeletalMaterial& SkeletalMaterial : Mesh.GetMaterials())
    {
        UMaterialInterface* Material = SkeletalMaterial.MaterialInterface;
        if (!Material || SeenMaterials.Contains(Material))
        {
            continue;
        }
        SeenMaterials.Add(Material);
        Material->CheckMaterialUsage(MATUSAGE_SkeletalMesh);
        if (bHasMorphTargets)
        {
            Material->CheckMaterialUsage(MATUSAGE_MorphTargets);
        }
        Material->EnsureIsComplete();

        if (!Material->GetUsageByFlag(MATUSAGE_SkeletalMesh) ||
            (bHasMorphTargets && !Material->GetUsageByFlag(MATUSAGE_MorphTargets)))
        {
            Warnings.Add(FString::Printf(
                TEXT("Material '%s' is missing PMX render usages after targeted finalization"),
                *Material->GetPathName()));
        }
    }
    FlushRenderingCommands();
}
}

UMMDPmxFactory::UMMDPmxFactory()
{
    SupportedClass = USkeletalMesh::StaticClass();
    Formats.Add(TEXT("pmx;MikuMikuDance PMX model"));
    bCreateNew = false;
    bEditorImport = true;
}

bool UMMDPmxFactory::FactoryCanImport(const FString& Filename)
{
    return FPaths::GetExtension(Filename).Equals(
        TEXT("pmx"), ESearchCase::IgnoreCase);
}

bool UMMDPmxFactory::IsAutomatedImport() const
{
    return UFactory::IsAutomatedImport() || IsAutomatedReimport();
}

bool UMMDPmxFactory::GetActiveReimportAssetSelection(
    bool& OutOverwritePhysicsAsset,
    bool& OutOverwritePostProcessAnimBlueprint)
{
    if (!GActivePmxReimportSelection)
    {
        OutOverwritePhysicsAsset = true;
        OutOverwritePostProcessAnimBlueprint = true;
        return false;
    }

    OutOverwritePhysicsAsset = GActivePmxReimportSelection->bPhysicsAsset;
    OutOverwritePostProcessAnimBlueprint =
        GActivePmxReimportSelection->bPostProcessAnimBlueprint;
    return true;
}

bool UMMDPmxFactory::GetActiveReimportControlRigSelection(
    bool& OutOverwriteControlRigs)
{
    if (!GActivePmxReimportSelection)
    {
        OutOverwriteControlRigs = true;
        return false;
    }

    OutOverwriteControlRigs = GActivePmxReimportSelection->bControlRigs;
    return true;
}

bool UMMDPmxFactory::CanReimport(UObject* Obj, TArray<FString>& OutFilenames)
{
    const USkeletalMesh* Mesh = Cast<USkeletalMesh>(Obj);
    const UMMDPmxImportData* ImportData = Mesh
        ? Cast<UMMDPmxImportData>(Mesh->GetAssetImportData())
        : nullptr;
    if (!ImportData)
    {
        return false;
    }

    const FString SourceFilename = ImportData->GetFirstFilename();
    if (SourceFilename.IsEmpty() || !FactoryCanImport(SourceFilename))
    {
        return false;
    }
    OutFilenames.Add(SourceFilename);
    return true;
}

void UMMDPmxFactory::SetReimportPaths(
    UObject* Obj,
    const TArray<FString>& NewReimportPaths)
{
    USkeletalMesh* Mesh = Cast<USkeletalMesh>(Obj);
    UMMDPmxImportData* ImportData = Mesh
        ? Cast<UMMDPmxImportData>(Mesh->GetAssetImportData())
        : nullptr;
    if (!ImportData || NewReimportPaths.Num() != 1 ||
        NewReimportPaths[0].IsEmpty())
    {
        return;
    }

    ImportData->Modify();
    ImportData->UpdateFilenameOnly(
        FPaths::ConvertRelativePathToFull(NewReimportPaths[0]));
    Obj->MarkPackageDirty();
}

EReimportResult::Type UMMDPmxFactory::Reimport(UObject* Obj)
{
    USkeletalMesh* Mesh = Cast<USkeletalMesh>(Obj);
    const UMMDPmxImportData* ImportData = Mesh
        ? Cast<UMMDPmxImportData>(Mesh->GetAssetImportData())
        : nullptr;
    if (!Mesh || !ImportData)
    {
        return EReimportResult::Failed;
    }

    const FString SourceFilename = PreferredReimportPath.IsEmpty()
        ? ImportData->GetFirstFilename()
        : PreferredReimportPath;
    PreferredReimportPath.Reset();
    if (SourceFilename.IsEmpty() || !FactoryCanImport(SourceFilename))
    {
        return EReimportResult::Failed;
    }

    if (!ImportOptions)
    {
        ImportOptions = NewObject<UMMDPmxImportOptions>(this);
    }

    const bool bInteractive =
        !GIsAutomationTesting &&
        !IsRunningCommandlet() &&
        !FApp::IsUnattended();
    if (bInteractive)
    {
        FMMDPmxReimportOptions Options;
        if (!ShowMmdPmxReimportOptionsDialog(Options))
        {
            return EReimportResult::Cancelled;
        }
        // The dialog keeps this legacy field name for source compatibility.
        // V3 interprets it strictly as permission to write USkeletalMesh.
        bReimportOverwriteSkeletalMesh = Options.bOverwriteMeshAndSkeleton;
        bReimportOverwriteMaterials = Options.bOverwriteMaterials;
        bReimportOverwritePhysicsAsset = Options.bOverwritePhysicsAsset;
        bReimportOverwritePostProcessAnimBlueprint =
            Options.bOverwritePostProcessAnimBlueprint;
        bReimportOverwriteIKRig = Options.bOverwriteIKRig;
        bReimportOverwriteControlRigs = Options.bOverwriteControlRigs;
        bReimportAllowWorldCollision =
            Options.bOverwritePostProcessAnimBlueprint &&
            Options.bAllowWorldCollision;
        ImportOptions->bEnableArmAntiClipping = Options.bEnableArmAntiClipping;
    }
    else
    {
        bReimportOverwriteSkeletalMesh = true;
        bReimportOverwriteMaterials = true;
        bReimportOverwritePhysicsAsset = true;
        bReimportOverwritePostProcessAnimBlueprint = true;
        bReimportOverwriteIKRig = true;
        bReimportOverwriteControlRigs = true;
        bReimportAllowWorldCollision = ImportOptions->bAllowWorldCollision;
    }

    const FPmxReimportSelection Selection{
        bReimportOverwriteSkeletalMesh,
        bReimportOverwriteMaterials,
        bReimportOverwritePhysicsAsset,
        bReimportOverwritePostProcessAnimBlueprint,
        bReimportOverwriteIKRig,
        bReimportOverwriteControlRigs,
        bReimportAllowWorldCollision
    };

    const bool bPreviousReimportState = bReimportInProgress;
    const bool bPreviousShowImportOptions = bShowImportOptions;
    bReimportInProgress = true;
    bShowImportOptions = false;
    bool bCanceled = false;
    UObject* Result = nullptr;
    {
        // Keep the explicit policy alive for the complete UFactory call so any
        // synchronous import delegates see exactly the owning transaction.
        FScopedPmxReimportSelection ActiveSelection(Selection);
        Result = ImportObject(
            Mesh->GetClass(),
            Mesh->GetOutermost(),
            Mesh->GetFName(),
            RF_Public | RF_Standalone,
            SourceFilename,
            nullptr,
            bCanceled);
    }
    bReimportInProgress = bPreviousReimportState;
    bShowImportOptions = bPreviousShowImportOptions;

    bReimportOverwriteSkeletalMesh = true;
    bReimportOverwriteMaterials = true;
    bReimportOverwritePhysicsAsset = true;
    bReimportOverwritePostProcessAnimBlueprint = true;
    bReimportOverwriteIKRig = true;
    bReimportOverwriteControlRigs = true;
    bReimportAllowWorldCollision = true;

    if (Result)
    {
        return EReimportResult::Succeeded;
    }
    return bCanceled ? EReimportResult::Cancelled : EReimportResult::Failed;
}

int32 UMMDPmxFactory::GetPriority() const
{
    return ImportPriority + 100;
}

bool UMMDPmxFactory::ConfigureProperties()
{
    ImportOptions = NewObject<UMMDPmxImportOptions>(this);
    bShowImportOptions = true;
    return true;
}

UObject* UMMDPmxFactory::ImportObject(
    UClass* InClass,
    UObject* InOuter,
    FName InName,
    EObjectFlags Flags,
    const FString& Filename,
    const TCHAR* Parms,
    bool& OutCanceled)
{
    const TStrongObjectPtr<UMMDPmxFactory> FactoryGuard(this);

    OutCanceled = false;
    AdditionalImportedObjects.Empty();
    CurrentFilename = Filename;
    UObject* Result = FactoryCreateFile(
        InClass, InOuter, InName, Flags, Filename, Parms, GWarn, OutCanceled);

    if (Result && (!bReimportInProgress || bReimportOverwriteSkeletalMesh))
    {
        Result->MarkPackageDirty();
    }
    CurrentFilename.Reset();
    return Result;
}

UObject* UMMDPmxFactory::FactoryCreateFile(
    UClass* InClass,
    UObject* InParent,
    FName InName,
    EObjectFlags Flags,
    const FString& Filename,
    const TCHAR* Parms,
    FFeedbackContext* Warn,
    bool& bOutOperationCanceled)
{
    bOutOperationCanceled = false;
    if (!ImportOptions)
    {
        ImportOptions = NewObject<UMMDPmxImportOptions>(this);
    }

    if (IsValid(InParent) &&
        MMDImportConflict::DestinationExists(*InParent, InName) &&
        !bReimportInProgress)
    {
        if (IsAutomatedImport())
        {
            const FString Message = MMDLoc::String(TEXT("PmxConflictMessage"));
            UE_LOG(LogMMD2Unreal, Error, TEXT("%s"), *Message);
            if (Warn)
            {
                Warn->Logf(ELogVerbosity::Error, TEXT("%s"), *Message);
            }
            bOutOperationCanceled = true;
            return nullptr;
        }

        const EMMDImportConflictMode ConflictMode =
            IsEligiblePmxReimportTarget(*InParent, InName)
                ? EMMDImportConflictMode::Pmx
                : EMMDImportConflictMode::PmxBlocked;
        if (ShowMmdImportConflictDialog(ConflictMode) !=
            EMMDImportConflictResponse::ReimportPmx)
        {
            bOutOperationCanceled = true;
            return nullptr;
        }

        USkeletalMesh* ExistingMesh = FindExistingPmxMesh(*InParent, InName);
        if (!ExistingMesh)
        {
            if (Warn)
            {
                Warn->Logf(
                    ELogVerbosity::Error,
                    TEXT("PMX reimport target disappeared before Reimport V3 could start"));
            }
            return nullptr;
        }

        bShowImportOptions = false;
        PreferredReimportPath = Filename;
        const EReimportResult::Type ReimportResult = Reimport(ExistingMesh);
        if (ReimportResult == EReimportResult::Cancelled)
        {
            bOutOperationCanceled = true;
            return nullptr;
        }
        return ReimportResult == EReimportResult::Succeeded
            ? FindExistingPmxMesh(*InParent, InName)
            : nullptr;
    }

    if (bShowImportOptions && !IsAutomatedImport())
    {
        bShowImportOptions = false;
        if (!ShowMmdImportOptionsDialog(
            *ImportOptions, MMDLoc::Text(TEXT("PmxImportTitle"))))
        {
            bOutOperationCanceled = true;
            return nullptr;
        }
    }

    FText Error;
    TArray<FString> Warnings;

    if (bReimportInProgress)
    {
        USkeletalMesh* Mesh = FindExistingPmxMesh(*InParent, InName);
        if (!Mesh)
        {
            Error = FText::FromString(
                TEXT("Reimport V3 could not find the existing PMX SkeletalMesh"));
        }
        else
        {
            const FPmxReimportSelection Selection{
                bReimportOverwriteSkeletalMesh,
                bReimportOverwriteMaterials,
                bReimportOverwritePhysicsAsset,
                bReimportOverwritePostProcessAnimBlueprint,
                bReimportOverwriteIKRig,
                bReimportOverwriteControlRigs,
                bReimportAllowWorldCollision
            };

            if (!Selection.HasAnySelection())
            {
                UE_LOG(LogMMD2Unreal, Display,
                    TEXT("[ReimportV3] No assets selected for '%s'; transaction is a no-op"),
                    *Mesh->GetPathName());
                return Mesh;
            }

            UMMDPmxImportOptions* RunOptions =
                DuplicateObject<UMMDPmxImportOptions>(ImportOptions, this);
            if (!RunOptions)
            {
                Error = FText::FromString(
                    TEXT("Reimport V3 could not allocate transaction options"));
            }
            else
            {
                ConfigureRunOptionsForReimport(Selection, *RunOptions);

                if (!Selection.bPostProcessAnimBlueprint)
                {
                    FMMDPmxPostProcessRepair::SuppressNextReimportRepair(*Mesh);
                }
                if (!Selection.bControlRigs)
                {
                    FMMDPmxFinalizeProgress::SuppressNextReimportFinalization(*Mesh);
                }

                USkeleton* const CanonicalSkeleton = Mesh->GetSkeleton();
                const FString CanonicalSkeletonPath = CanonicalSkeleton
                    ? CanonicalSkeleton->GetPathName()
                    : FString(TEXT("<null>"));

                UE_LOG(LogMMD2Unreal, Display,
                    TEXT("[ReimportV3] Begin '%s': Mesh=%d Materials=%d Physics=%d Post=%d IKR=%d CR=%d Skeleton='%s'"),
                    *Mesh->GetPathName(),
                    Selection.bSkeletalMesh,
                    Selection.bMaterials,
                    Selection.bPhysicsAsset,
                    Selection.bPostProcessAnimBlueprint,
                    Selection.bIKRig,
                    Selection.bControlRigs,
                    *CanonicalSkeletonPath);

                bool bSucceeded = true;

                if (Selection.bSkeletalMesh)
                {
                    FString SkeletonCompatibilityReason;
                    bSucceeded =
                        FMMDPmxCoreReimport::Reimport(
                            Filename,
                            *Mesh,
                            *RunOptions,
                            Error,
                            Warnings,
                            &SkeletonCompatibilityReason) != nullptr;

                    if (!bSucceeded &&
                        !SkeletonCompatibilityReason.IsEmpty() &&
                        !GIsAutomationTesting &&
                        !IsRunningCommandlet() &&
                        !FApp::IsUnattended())
                    {
                        ShowMmdPmxSkeletonCompatibilityBlockedDialog(
                            SkeletonCompatibilityReason);
                    }

                    if (bSucceeded &&
                        !FMMDPmxMeshFinalization::RefreshAfterReimport(*Mesh))
                    {
                        Warnings.Add(TEXT(
                            "Native skinning bone-contract finalization was incomplete after Skeletal Mesh Reimport"));
                    }
                }

                if (bSucceeded && Selection.bMaterials)
                {
                    bSucceeded = FMMDPmxMaterialReimport::Reimport(
                        Filename, *Mesh, Error, Warnings);
                }

                const bool bHasSelectedCompanion =
                    Selection.bPhysicsAsset ||
                    Selection.bPostProcessAnimBlueprint ||
                    Selection.bIKRig ||
                    Selection.bControlRigs;
                if (bSucceeded && bHasSelectedCompanion)
                {
                    bSucceeded =
                        FMMDPmxAssetImporter::ReimportSelectedCompanionAssets(
                            Filename,
                            *Mesh,
                            *RunOptions,
                            Selection.bPhysicsAsset,
                            Selection.bPostProcessAnimBlueprint,
                            Selection.bIKRig,
                            Selection.bControlRigs,
                            Error,
                            Warnings) != nullptr;
                }

                if (bSucceeded &&
                    Selection.bSkeletalMesh &&
                    Selection.bPostProcessAnimBlueprint)
                {
                    if (!MMDPmxSdefBuilder::FinalizeNative(
                        *Mesh,
                        Warnings))
                    {
                        MMDPmxSdefBuilder::DiscardStagedNative(
                            *Mesh,
                            Warnings);
                        Error = FText::FromString(TEXT(
                            "Reimport V3 could not finalize the staged native SDEF representation after rebuilding the Post Process AnimBP"));
                        bSucceeded = false;
                    }
                    else if (!FMMDPmxMeshFinalization::RefreshAfterReimport(*Mesh))
                    {
                        Warnings.Add(TEXT(
                            "Native SDEF finalization succeeded, but the final bone-contract and live-component refresh pass was incomplete"));
                    }
                }

                if (!bSucceeded && Selection.bSkeletalMesh)
                {
                    MMDPmxSdefBuilder::DiscardStagedNative(
                        *Mesh,
                        Warnings);
                }

                if (bSucceeded && Selection.bPostProcessAnimBlueprint)
                {
                    FMMDPmxPostProcessRepair::ClearReimportRepairSuppression(
                        Mesh->GetPathName());
                }

                const bool bSkeletonIdentityStable =
                    Mesh->GetSkeleton() == CanonicalSkeleton &&
                    (!CanonicalSkeleton ||
                        CanonicalSkeleton->GetPathName() == CanonicalSkeletonPath);
                if (!bSkeletonIdentityStable)
                {
                    Error = FText::FromString(
                        TEXT("Reimport V3 invariant violation: canonical Skeleton identity/path changed"));
                    bSucceeded = false;
                }

                if (bSucceeded)
                {
                    UE_LOG(LogMMD2Unreal, Display,
                        TEXT("[ReimportV3] End '%s': canonical Skeleton identity/path unchanged"),
                        *Mesh->GetPathName());
                    for (const FString& Message : Warnings)
                    {
                        UE_LOG(LogMMD2Unreal, Warning, TEXT("%s"), *Message);
                    }
                    return Mesh;
                }
            }
        }

        for (const FString& Message : Warnings)
        {
            UE_LOG(LogMMD2Unreal, Warning, TEXT("%s"), *Message);
        }
        UE_LOG(LogMMD2Unreal, Error, TEXT("%s"), *Error.ToString());
        if (Warn)
        {
            Warn->Logf(ELogVerbosity::Error, TEXT("%s"), *Error.ToString());
        }
        return nullptr;
    }

    USkeletalMesh* ImportedMesh = FMMDPmxAssetImporter::Import(
        Filename, InParent, InName, Flags, *ImportOptions, Error, Warnings);
    if (!ImportedMesh)
    {
        for (const FString& Message : Warnings)
        {
            UE_LOG(LogMMD2Unreal, Warning, TEXT("%s"), *Message);
        }
        UE_LOG(LogMMD2Unreal, Error, TEXT("%s"), *Error.ToString());
        if (Warn)
        {
            Warn->Logf(ELogVerbosity::Error, TEXT("%s"), *Error.ToString());
        }
        return nullptr;
    }

    FinalizeFreshImportRenderState(*ImportedMesh, Warnings);

    if (UMMDModelData* ModelData =
        FMMDModelDataUtils::SyncFromPmxFile(*ImportedMesh, Filename, Warnings))
    {
        AdditionalImportedObjects.Add(ModelData);
    }
    else
    {
        Warnings.Add(
            TEXT("PMX import succeeded, but MMD Model Data could not be generated."));
    }

    const FString CommentAssetName = TEXT("RM_") + ImportedMesh->GetName();
    const FString CommentAssetPath =
        FPackageName::GetLongPackagePath(ImportedMesh->GetOutermost()->GetName()) /
        CommentAssetName + TEXT(".") + CommentAssetName;
    if (UMMDTextAsset* CommentAsset = LoadObject<UMMDTextAsset>(
        nullptr, *CommentAssetPath, nullptr, LOAD_NoWarn))
    {
        AdditionalImportedObjects.Add(CommentAsset);
    }

    for (const FString& Message : Warnings)
    {
        UE_LOG(LogMMD2Unreal, Warning, TEXT("%s"), *Message);
    }
    return ImportedMesh;
}
