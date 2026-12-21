#include "Import/MMDControlRigFaceLayout.h"

#include "AssetRegistry/IAssetRegistry.h"
#include "ControlRigBlueprintGeneratedClass.h"
#include "ControlRigBlueprintLegacy.h"
#include "Engine/SkeletalMesh.h"
#include "FileHelpers.h"
#include "IControlRigEditorModule.h"
#include "Import/MMDImportData.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "MMD2UnrealCoreModule.h"
#include "Misc/PackageName.h"
#include "PMX/MMDPmxTypes.h"
#include "RigVMModel/RigVMGraph.h"
#include "RigVMModel/Nodes/RigVMUnitNode.h"
#include "Rigs/RigHierarchy.h"
#include "Rigs/RigHierarchyController.h"
#include "Units/Execution/RigUnit_InverseExecution.h"
#include "UObject/Package.h"
#include "UObject/UObjectGlobals.h"

namespace
{
struct FFaceGridPlacement
{
    int32 Column = 0;
    int32 Row = 0;
};

struct FControlRigDiscoveryMetadata
{
    bool bSupportsControls = false;
    bool bExposesAnimatableControls = false;
    bool bSupportsInversion = false;
};

TArray<FFaceGridPlacement> BuildFaceGridPlacements(const UMMDPmxImportData& Data)
{
    constexpr int32 DefaultColumns = 8;
    constexpr int32 MaxRowsPerGroup = 4;
    const uint8 Panels[] = {1, 2, 3, 4, 0};

    TArray<FFaceGridPlacement> Result;
    Result.Reserve(Data.Morphs.Num());
    int32 BaseRow = 0;

    for (const uint8 RequestedPanel : Panels)
    {
        int32 GroupCount = 0;
        for (const FMMDImportedMorph& Morph : Data.Morphs)
        {
            if (Morph.SourceType != static_cast<uint8>(MMD::EPmxMorphType::Vertex))
            {
                continue;
            }
            const uint8 Panel = Morph.Panel <= 4 ? Morph.Panel : 0;
            if (Panel == RequestedPanel)
            {
                ++GroupCount;
            }
        }

        // Preserve the existing eight-column appearance until a panel would
        // exceed four rows. Larger panels expand horizontally just enough to
        // keep their row count capped at four.
        const int32 Columns = FMath::Max(
            DefaultColumns,
            FMath::DivideAndRoundUp(GroupCount, MaxRowsPerGroup));
        const int32 RowsUsed = GroupCount > 0
            ? FMath::DivideAndRoundUp(GroupCount, Columns)
            : 0;

        int32 LocalIndex = 0;
        for (const FMMDImportedMorph& Morph : Data.Morphs)
        {
            if (Morph.SourceType != static_cast<uint8>(MMD::EPmxMorphType::Vertex))
            {
                continue;
            }
            const uint8 Panel = Morph.Panel <= 4 ? Morph.Panel : 0;
            if (Panel != RequestedPanel)
            {
                continue;
            }

            Result.Add({LocalIndex % Columns, BaseRow + LocalIndex / Columns});
            ++LocalIndex;
        }
        BaseRow += RowsUsed;
    }

    return Result;
}

FString GetGeneratedRigObjectPath(const USkeletalMesh& Mesh, const TCHAR* Prefix)
{
    const FString BasePath = FPackageName::GetLongPackagePath(Mesh.GetOutermost()->GetName());
    const FString RigPath = BasePath / TEXT("Rig");
    const FString AssetName = FString(Prefix) + Mesh.GetName();
    return RigPath / AssetName + TEXT(".") + AssetName;
}

UControlRigBlueprint* LoadGeneratedRig(const USkeletalMesh& Mesh, const TCHAR* Prefix)
{
    const FString ObjectPath = GetGeneratedRigObjectPath(Mesh, Prefix);
    return LoadObject<UControlRigBlueprint>(nullptr, *ObjectPath, nullptr, LOAD_NoWarn);
}

bool ReflowRig(UControlRigBlueprint& Blueprint, TConstArrayView<FFaceGridPlacement> Placements,
    TArray<FString>& Warnings)
{
    URigHierarchy* Hierarchy = Blueprint.GetHierarchy();
    URigHierarchyController* HierarchyController = Blueprint.GetHierarchyController();
    if (!Hierarchy || !HierarchyController)
    {
        Warnings.Add(FString::Printf(
            TEXT("Control Rig '%s' could not reflow its PMX expression panel because its hierarchy is unavailable"),
            *Blueprint.GetPathName()));
        return false;
    }

    constexpr float FaceColumnSpacingCm = 3.6f * 1.15f;
    constexpr float FaceRowSpacingCm = 8.0f;
    constexpr float FaceLabelHeightCm = 2.7f;
    constexpr float FaceLabelEvenColumnBackgroundYOffsetCm = -0.25f;
    constexpr float FaceLabelOddColumnBackgroundYOffsetCm = -0.33f;

    int32 UpdatedControls = 0;
    const bool bNotificationsWereSuspended = HierarchyController->GetSuspendNotificationsFlag();
    {
        TGuardValue<bool> NotificationGuard(
            HierarchyController->GetSuspendNotificationsFlag(), true);

        for (int32 SpecIndex = 0; SpecIndex < Placements.Num(); ++SpecIndex)
        {
            const FFaceGridPlacement& Placement = Placements[SpecIndex];
            const FVector SliderLocation(
                static_cast<float>(Placement.Column) * FaceColumnSpacingCm,
                0.0f,
                -static_cast<float>(Placement.Row) * FaceRowSpacingCm);

            const FRigElementKey SliderKey(
                FName(*FString::Printf(TEXT("NULL_FaceSlider_%02d"), SpecIndex)),
                ERigElementType::Null);
            const FRigElementKey LabelKey(
                FName(*FString::Printf(TEXT("CTRL_FaceLabel_%02d"), SpecIndex)),
                ERigElementType::Control);

            if (Hierarchy->Contains(SliderKey))
            {
                FTransform Initial = Hierarchy->GetLocalTransform(SliderKey, true);
                Initial.SetTranslation(SliderLocation);
                Hierarchy->SetLocalTransform(SliderKey, Initial, true, true, false, false);

                FTransform Current = Hierarchy->GetLocalTransform(SliderKey, false);
                Current.SetTranslation(SliderLocation);
                Hierarchy->SetLocalTransform(SliderKey, Current, false, true, false, false);
                ++UpdatedControls;
            }

            if (Hierarchy->Contains(LabelKey))
            {
                const float BackgroundYOffset = (Placement.Column % 2) == 0
                    ? FaceLabelEvenColumnBackgroundYOffsetCm
                    : FaceLabelOddColumnBackgroundYOffsetCm;
                const FVector LabelLocation = SliderLocation +
                    FVector(0.0f, BackgroundYOffset, -FaceLabelHeightCm);

                // Labels are EulerTransform VisualCue controls. Their authored
                // panel position lives in the control offset supplied to
                // AddControl, not in the control value itself. Preserve that
                // semantic so save/reload and generated-class propagation keep
                // the widened layout stable.
                FTransform LabelOffset = FTransform::Identity;
                LabelOffset.SetTranslation(LabelLocation);
                Hierarchy->SetControlOffsetTransform(
                    LabelKey, LabelOffset, true, true, false, false);
                Hierarchy->SetControlOffsetTransform(
                    LabelKey, LabelOffset, false, true, false, false);
                Hierarchy->SetInt32Metadata(LabelKey, TEXT("PMXColumn"), Placement.Column);
                ++UpdatedControls;
            }
        }
    }

    if (!bNotificationsWereSuspended)
    {
        Hierarchy->Notify(ERigHierarchyNotification::HierarchyReset, {});
    }
    Blueprint.RequestRigVMInit();
    Blueprint.MarkPackageDirty();

    return UpdatedControls > 0;
}

FControlRigDiscoveryMetadata GatherDiscoveryMetadata(UControlRigBlueprint& Blueprint)
{
    FControlRigDiscoveryMetadata Metadata;

    if (const URigHierarchy* Hierarchy = Blueprint.GetHierarchy())
    {
        const TArray<FRigElementKey> ControlKeys =
            Hierarchy->GetAllKeys(true, ERigElementType::Control);
        Metadata.bSupportsControls = !ControlKeys.IsEmpty();
        for (const FRigElementKey& ControlKey : ControlKeys)
        {
            const FRigControlElement* Control = Hierarchy->Find<FRigControlElement>(ControlKey);
            if (Control &&
                Hierarchy->MakeControlSettings(Control).AnimationType == ERigControlAnimationType::AnimationControl)
            {
                Metadata.bExposesAnimatableControls = true;
                break;
            }
        }
    }

    if (const URigVMGraph* Model = Blueprint.GetDefaultModel())
    {
        for (URigVMNode* Node : Model->GetNodes())
        {
            const URigVMUnitNode* UnitNode = Cast<URigVMUnitNode>(Node);
            if (UnitNode && UnitNode->GetScriptStruct() == FRigUnit_InverseExecution::StaticStruct())
            {
                Metadata.bSupportsInversion = true;
                break;
            }
        }
    }

    return Metadata;
}

void PublishDiscoveryMetadata(UControlRigBlueprint& Blueprint,
    const FControlRigDiscoveryMetadata& Metadata)
{
    // FControlRigClassFilter resolves unloaded rigs entirely from Asset Registry
    // searchable fields. Keep both the editor asset and its generated runtime
    // class in lockstep so Sequencer can discover the rig without first opening
    // the Control Rig editor and pressing Compile.
    Blueprint.SetSupportsControls(Metadata.bSupportsControls);
    Blueprint.SetExposesAnimatableControls(Metadata.bExposesAnimatableControls);
    Blueprint.SetSupportsInversion(Metadata.bSupportsInversion);

    if (UControlRigBlueprintGeneratedClass* GeneratedClass =
        Cast<UControlRigBlueprintGeneratedClass>(Blueprint.GeneratedClass.Get()))
    {
        GeneratedClass->SetSupportsControls(Metadata.bSupportsControls);
        GeneratedClass->SetExposesAnimatableControls(Metadata.bExposesAnimatableControls);
        GeneratedClass->SetSupportsInversion(Metadata.bSupportsInversion);
        // UE 5.9 returns a mutable soft-object reference here, unlike the bool discovery getters.
        GeneratedClass->GetSourceHierarchyImport() = Blueprint.GetSourceHierarchyImport();
        GeneratedClass->SetPreviewSkeletalMesh(Blueprint.GetPreviewSkeletalMesh());
    }
}

bool CompileAndWarmRig(UControlRigBlueprint& Blueprint, TArray<FString>& Warnings,
    TArray<UPackage*>& PackagesToSave)
{
    // RecompileVM only refreshes RigVM bytecode. A generated Control Rig also
    // needs the normal Blueprint compile path after its hierarchy has reached
    // the final authored state so GeneratedClass/CDO data is serialized in the
    // same state as a Control Rig compiled from the editor toolbar.
    FKismetEditorUtilities::CompileBlueprint(&Blueprint,
        EBlueprintCompileOptions::SkipGarbageCollection, nullptr);
    // Class compilation may replace the CDO. Compile the VM against the final
    // class, not the CDO that existed before Kismet reinstancing.
    Blueprint.RecompileVM();
    Blueprint.PropagateHierarchyFromBPToInstances();
    Blueprint.PropagateDrawInstructionsFromBPToInstances();

    Blueprint.RequestRigVMInit();
    UObject* DefaultObject = Blueprint.GeneratedClass
        ? Blueprint.GeneratedClass->GetDefaultObject()
        : nullptr;

    if (Blueprint.Status == BS_Error || !Blueprint.GeneratedClass || !DefaultObject)
    {
        Warnings.Add(FString::Printf(
            TEXT("Control Rig '%s' failed its final Blueprint compile and may not be usable in Sequencer"),
            *Blueprint.GetPathName()));
        return false;
    }

    const FControlRigDiscoveryMetadata Metadata = GatherDiscoveryMetadata(Blueprint);
    PublishDiscoveryMetadata(Blueprint, Metadata);
    if (!Metadata.bSupportsControls || !Metadata.bExposesAnimatableControls)
    {
        Warnings.Add(FString::Printf(
            TEXT("Control Rig '%s' compiled but does not advertise animatable controls to the Asset Registry"),
            *Blueprint.GetPathName()));
    }
    if (!Metadata.bSupportsInversion)
    {
        Warnings.Add(FString::Printf(
            TEXT("Control Rig '%s' compiled without an inversion event; Layered Control Rig discovery will reject it"),
            *Blueprint.GetPathName()));
    }

    Blueprint.MarkPackageDirty();
    PackagesToSave.AddUnique(Blueprint.GetOutermost());
    return true;
}
}

bool MMDFaceControlLayout::ReflowGeneratedRigs(USkeletalMesh& Mesh, TArray<FString>& Warnings)
{
    TArray<FFaceGridPlacement> Placements;
    if (const UMMDPmxImportData* ImportData = Cast<UMMDPmxImportData>(Mesh.GetAssetImportData()))
    {
        if (!ImportData->Morphs.IsEmpty())
        {
            Placements = BuildFaceGridPlacements(*ImportData);
        }
    }

    bool bFinalizedAny = false;
    bool bAllFinalized = true;
    int32 FoundRigCount = 0;
    TArray<UPackage*> PackagesToSave;

    for (const TCHAR* Prefix : {TEXT("CR_"), TEXT("CRMMD_")})
    {
        UControlRigBlueprint* Blueprint = LoadGeneratedRig(Mesh, Prefix);
        if (!Blueprint)
        {
            continue;
        }

        ++FoundRigCount;
        if (!Placements.IsEmpty())
        {
            ReflowRig(*Blueprint, Placements, Warnings);
        }

        const bool bCompiled = CompileAndWarmRig(*Blueprint, Warnings, PackagesToSave);
        bAllFinalized &= bCompiled;
        bFinalizedAny |= bCompiled;
    }

    // No generated rigs is a valid configuration when Create Rig Binding was
    // disabled. If one of the normal CR_/CRMMD_ pair is missing, surface it as
    // a warning instead of silently claiming that finalization completed.
    if (FoundRigCount == 0)
    {
        return false;
    }
    if (FoundRigCount != 2)
    {
        Warnings.Add(FString::Printf(
            TEXT("Expected two generated Control Rigs for '%s', but found %d"),
            *Mesh.GetName(), FoundRigCount));
        bAllFinalized = false;
    }

    if (!PackagesToSave.IsEmpty() &&
        !UEditorLoadingAndSavingUtils::SavePackages(PackagesToSave, true))
    {
        Warnings.Add(FString::Printf(
            TEXT("Generated Control Rig packages for '%s' could not be saved after final compilation"),
            *Mesh.GetName()));
        bAllFinalized = false;
    }

    TArray<FString> SavedRigFiles;
    SavedRigFiles.Reserve(PackagesToSave.Num());
    for (UPackage* Package : PackagesToSave)
    {
        if (!Package)
        {
            continue;
        }
        SavedRigFiles.Add(FPackageName::LongPackageNameToFilename(
            Package->GetName(), FPackageName::GetAssetPackageExtension()));
    }

    if (!SavedRigFiles.IsEmpty())
    {
        if (IAssetRegistry* AssetRegistry = IAssetRegistry::Get())
        {
            AssetRegistry->ScanFilesSynchronous(SavedRigFiles, true);

            FControlRigClassFilter StandardSequencerFilter(
                true, true, false, Mesh.GetSkeleton());
            FControlRigClassFilter LayeredSequencerFilter(
                true, true, true, Mesh.GetSkeleton());
            for (const TCHAR* Prefix : {TEXT("CR_"), TEXT("CRMMD_")})
            {
                const FString ObjectPath = GetGeneratedRigObjectPath(Mesh, Prefix);
                const FAssetData DiskAssetData = AssetRegistry->GetAssetByObjectPath(
                    FSoftObjectPath(ObjectPath), true, false);
                if (!DiskAssetData.IsValid())
                {
                    Warnings.Add(FString::Printf(
                        TEXT("Control Rig '%s' was saved but has no disk Asset Registry entry after refresh"),
                        *ObjectPath));
                    bAllFinalized = false;
                    continue;
                }

                const bool bStandardDiscoverable = StandardSequencerFilter.MatchesFilter(DiskAssetData);
                const bool bLayeredDiscoverable = LayeredSequencerFilter.MatchesFilter(DiskAssetData);
                if (!bStandardDiscoverable || !bLayeredDiscoverable)
                {
                    Warnings.Add(FString::Printf(
                        TEXT("Control Rig '%s' failed cold Sequencer discovery after save (standard=%s layered=%s)"),
                        *ObjectPath,
                        bStandardDiscoverable ? TEXT("true") : TEXT("false"),
                        bLayeredDiscoverable ? TEXT("true") : TEXT("false")));
                    bAllFinalized = false;
                }
            }
        }
        else
        {
            Warnings.Add(FString::Printf(
                TEXT("Generated Control Rig packages for '%s' were saved but the Asset Registry was unavailable for refresh"),
                *Mesh.GetName()));
            bAllFinalized = false;
        }
    }

    if (bAllFinalized)
    {
        UE_LOG(LogMMD2Unreal, Display,
            TEXT("[ControlRig] CR_%s and CRMMD_%s completed full Blueprint compile, searchable metadata save, forced registry refresh, and cold Sequencer discovery validation"),
            *Mesh.GetName(), *Mesh.GetName());
    }

    return bFinalizedAny && bAllFinalized;
}
