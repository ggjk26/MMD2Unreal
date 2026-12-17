#if WITH_DEV_AUTOMATION_TESTS

#include "Misc/AutomationTest.h"
#include "UObject/Package.h"
#include "Misc/CommandLine.h"
#include "Misc/PackageName.h"
#include "Misc/Parse.h"
#include "Engine/SkeletalMesh.h"
#include "Import/MMDImportData.h"
#include "Import/MMDPmxIKRigFixup.h"
#include "RetargetEditor/IKRetargeterController.h"
#include "Retargeter/IKRetargeter.h"
#include "Rig/IKRigDefinition.h"
#include "Retargeter/RetargetOps/FKChainsOp.h"
#include "Retargeter/RetargetOps/PelvisMotionOp.h"
#include "PMX/MMDPmxVirtualWaistOp.h"
#include "PMX/MMDPmxAuthoringIkTargetsOp.h"
#include "Retargeter/RetargetOps/RootMotionGeneratorOp.h"
#include "UObject/UObjectGlobals.h"

namespace
{
FName FindExactRole(const UMMDPmxImportData& ImportData,
    EMMDBoneSemantic Semantic, EMMDSide Side, EMMDBoneRole Role)
{
    for (const FMMDImportedBone& Bone : ImportData.Bones)
    {
        const FMMDBoneSemanticInfo& Info = Bone.SemanticMapping.Semantic;
        if (Info.Semantic == Semantic && Info.Side == Side && Info.Role == Role)
        {
            return Bone.AssetName;
        }
    }
    return NAME_None;
}

bool IsDescendantOrSelf(const FReferenceSkeleton& Skeleton, FName Ancestor, FName Descendant)
{
    const int32 AncestorIndex = Skeleton.FindBoneIndex(Ancestor);
    int32 CurrentIndex = Skeleton.FindBoneIndex(Descendant);
    while (AncestorIndex != INDEX_NONE && CurrentIndex != INDEX_NONE)
    {
        if (CurrentIndex == AncestorIndex)
        {
            return true;
        }
        CurrentIndex = Skeleton.GetParentIndex(CurrentIndex);
    }
    return false;
}

bool HasExactThreeBoneArm(const FReferenceSkeleton& Skeleton,
    FName UpperArm, FName LowerArm, FName Hand)
{
    const int32 UpperArmIndex = Skeleton.FindBoneIndex(UpperArm);
    const int32 LowerArmIndex = Skeleton.FindBoneIndex(LowerArm);
    const int32 HandIndex = Skeleton.FindBoneIndex(Hand);
    return UpperArmIndex != INDEX_NONE && LowerArmIndex != INDEX_NONE && HandIndex != INDEX_NONE &&
        Skeleton.GetParentIndex(HandIndex) == LowerArmIndex &&
        Skeleton.GetParentIndex(LowerArmIndex) == UpperArmIndex;
}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMMDUnifiedBodyRetargetTest,
    "MMD2Unreal.V2.UnifiedBodyRetarget",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FMMDUnifiedBodyRetargetTest::RunTest(const FString&)
{
    FString MeshPath;
    if (!FParse::Value(FCommandLine::Get(), TEXT("MMDRetargetMesh="), MeshPath))
    {
        AddWarning(TEXT("Requires -MMDRetargetMesh=/Game/... for unified-body RTG validation."));
        return true;
    }

    USkeletalMesh* Mesh = LoadObject<USkeletalMesh>(nullptr, *MeshPath);
    if (!TestNotNull(TEXT("Unified-body PMX mesh"), Mesh))
    {
        return false;
    }

    const UMMDPmxImportData* ImportData =
        Cast<UMMDPmxImportData>(Mesh->GetAssetImportData());
    if (!TestNotNull(TEXT("PMX semantic import data"), ImportData))
    {
        return false;
    }

    const int32 OriginalBoneCount = Mesh->GetRefSkeleton().GetNum();
    TArray<FName> OriginalNames;
    TArray<int32> OriginalParents;
    const TArray<FTransform> OriginalReferencePose = Mesh->GetRefSkeleton().GetRefBonePose();
    for (int32 Bone = 0; Bone < OriginalBoneCount; ++Bone)
    {
        OriginalNames.Add(Mesh->GetRefSkeleton().GetBoneName(Bone));
        OriginalParents.Add(Mesh->GetRefSkeleton().GetParentIndex(Bone));
    }
    const TArray<FMMDImportedBone> OriginalMetadata = ImportData->Bones;

    TArray<FString> Warnings;
    if (!TestTrue(TEXT("Rebuild generated retarget assets"),
        MMDPmxIKRigFixup::RebuildGeneratedRetargetAssets(*Mesh, Warnings)))
    {
        return false;
    }

    if (!TestEqual(TEXT("Virtual waist generation adds no mesh bone"),
        Mesh->GetRefSkeleton().GetNum(), OriginalBoneCount)) return false;
    for (int32 Bone = 0; Bone < OriginalBoneCount; ++Bone)
    {
        TestEqual(TEXT("Original bone name is preserved"), Mesh->GetRefSkeleton().GetBoneName(Bone), OriginalNames[Bone]);
        TestEqual(TEXT("Original bone parent is preserved"), Mesh->GetRefSkeleton().GetParentIndex(Bone), OriginalParents[Bone]);
        TestTrue(TEXT("Original reference pose is preserved"),
            Mesh->GetRefSkeleton().GetRefBonePose()[Bone].Equals(OriginalReferencePose[Bone]));
    }
    if (!TestEqual(TEXT("No synthetic bone enters PMX metadata"), ImportData->Bones.Num(), OriginalMetadata.Num())) return false;
    for (int32 Bone = 0; Bone < OriginalMetadata.Num(); ++Bone)
    {
        TestEqual(TEXT("PMX metadata parent is preserved"), ImportData->Bones[Bone].ParentIndex, OriginalMetadata[Bone].ParentIndex);
        TestEqual(TEXT("PMX metadata name is preserved"), ImportData->Bones[Bone].AssetName, OriginalMetadata[Bone].AssetName);
    }

    const FString BasePath =
        FPackageName::GetLongPackagePath(Mesh->GetOutermost()->GetName()) / TEXT("Rig");
    const FString RetargeterName = TEXT("RTG_") + Mesh->GetName();
    UIKRetargeter* Retargeter = LoadObject<UIKRetargeter>(nullptr,
        *(BasePath / RetargeterName + TEXT(".") + RetargeterName));
    if (!TestNotNull(TEXT("Generated unified-body RTG"), Retargeter))
    {
        return false;
    }

    UIKRetargeterController* Controller = UIKRetargeterController::GetController(Retargeter);
    if (!TestNotNull(TEXT("Generated RTG controller"), Controller))
    {
        return false;
    }

    TestEqual(TEXT("Legacy post-FK body translation op is absent"),
        Controller->GetIndexOfOpByName(TEXT("MMD Body Translation")), INDEX_NONE);
    TestEqual(TEXT("Independent lower-body pelvis op is absent"),
        Controller->GetIndexOfOpByName(TEXT("MMD Lower Body Motion")), INDEX_NONE);

    FIKRetargetPelvisMotionOp* PelvisOp =
        Controller->GetFirstRetargetOpOfType<FIKRetargetPelvisMotionOp>();
    if (!TestNotNull(TEXT("Shared Pelvis Motion exists"), PelvisOp))
    {
        return false;
    }

    const int32 PelvisIndex = Controller->GetIndexOfRetargetOp(PelvisOp);
    UIKRetargetPelvisMotionController* PelvisController =
        Cast<UIKRetargetPelvisMotionController>(Controller->GetOpController(PelvisIndex));
    if (!TestNotNull(TEXT("Shared pelvis controller"), PelvisController))
    {
        return false;
    }

    TestEqual(TEXT("Manny pelvis source is explicit"),
        PelvisController->GetSourcePelvisBone(), FName(TEXT("pelvis")));
    const FName SharedBodyRoot = PelvisController->GetTargetPelvisBone();
    TestTrue(TEXT("Shared PMX body root is assigned"), SharedBodyRoot != NAME_None);

    const UIKRigDefinition* TargetRig = Controller->GetIKRigWriteable(ERetargetSourceOrTarget::Target);
    if (!TestNotNull(TEXT("Generated target IKR"), TargetRig)) return false;
    TestEqual(TEXT("IKR and RTG use the same body driver"), TargetRig->GetPelvis(), SharedBodyRoot);
    TestEqual(TEXT("Legacy lower-body-only follow is absent"),
        Controller->GetIndexOfOpByName(TEXT("MMD Lower Body Follow")), INDEX_NONE);

    const FReferenceSkeleton& Skeleton = Mesh->GetRefSkeleton();
    for (const FName RequiredBone : {
        FindExactRole(*ImportData, EMMDBoneSemantic::Spine, EMMDSide::Center, EMMDBoneRole::Deform),
        FindExactRole(*ImportData, EMMDBoneSemantic::UpperLeg, EMMDSide::Left, EMMDBoneRole::Deform),
        FindExactRole(*ImportData, EMMDBoneSemantic::UpperLeg, EMMDSide::Right, EMMDBoneRole::Deform)})
    {
        TestTrue(FString::Printf(TEXT("Shared body root contains %s"), *RequiredBone.ToString()),
            RequiredBone != NAME_None && IsDescendantOrSelf(Skeleton, SharedBodyRoot, RequiredBone));
    }

    TestEqual(TEXT("Legacy body follow is replaced rather than stacked"),
        Controller->GetIndexOfOpByName(TEXT("MMD Body Branch Follow")), INDEX_NONE);
    const int32 VirtualWaistIndex = Controller->GetIndexOfOpByName(TEXT("MMD Virtual Waist"));
    if (!TestTrue(TEXT("Generated RTG contains virtual waist"), VirtualWaistIndex != INDEX_NONE)) return false;
    const FIKRetargetOpBase* WaistBase = Controller->GetRetargetOpByIndex(VirtualWaistIndex);
    if (!TestNotNull(TEXT("Virtual waist operation"), WaistBase) ||
        !TestTrue(TEXT("Virtual waist uses its dedicated operation"),
            WaistBase->GetType() == FMMDPmxVirtualWaistOp::StaticStruct())) return false;
    const FMMDPmxVirtualWaistOp* WaistOp = static_cast<const FMMDPmxVirtualWaistOp*>(WaistBase);
    TestEqual(TEXT("Virtual waist consumes the native pelvis body driver"), WaistOp->Settings.BodyRoot.BoneName, SharedBodyRoot);
    TestEqual(TEXT("Upper-body virtual child uses Spine semantic"), WaistOp->Settings.UpperBodyRoot.BoneName,
        FindExactRole(*ImportData, EMMDBoneSemantic::Spine, EMMDSide::Center, EMMDBoneRole::Deform));
    const FName LowerBody = WaistOp->Settings.LowerBodyRoot.BoneName;
    TestTrue(TEXT("Lower-body virtual child is a real branch below the shared root"),
        LowerBody != SharedBodyRoot && IsDescendantOrSelf(Skeleton, SharedBodyRoot, LowerBody));
    TestFalse(TEXT("Upper body is not inside the lower-body branch"),
        IsDescendantOrSelf(Skeleton, LowerBody, WaistOp->Settings.UpperBodyRoot.BoneName));
    for (const EMMDSide Side : {EMMDSide::Left, EMMDSide::Right})
        TestTrue(TEXT("Lower-body virtual child contains both legs"), IsDescendantOrSelf(Skeleton, LowerBody,
            FindExactRole(*ImportData, EMMDBoneSemantic::UpperLeg, Side, EMMDBoneRole::Deform)));

    FIKRetargetFKChainsOp* FkOp =
        Controller->GetFirstRetargetOpOfType<FIKRetargetFKChainsOp>();
    if (!TestNotNull(TEXT("FK Chains op exists"), FkOp))
    {
        return false;
    }
    const int32 FkIndex = Controller->GetIndexOfRetargetOp(FkOp);
    TestTrue(TEXT("Virtual waist runs after pelvis and before FK"),
        VirtualWaistIndex > PelvisIndex && VirtualWaistIndex < FkIndex);
    UIKRetargetFKChainsController* FkController =
        Cast<UIKRetargetFKChainsController>(Controller->GetOpController(FkIndex));
    if (!TestNotNull(TEXT("FK Chains controller"), FkController))
    {
        return false;
    }

    const FIKRetargetFKChainsOpSettings FkSettings = FkController->GetSettings();
    int32 ValidatedClavicleChains = 0;
    int32 ValidatedArmChains = 0;
    for (const FRetargetFKChainSettings& ChainSettings : FkSettings.ChainsToRetarget)
    {
        TestTrue(TEXT("Every PMX FK chain preserves target translations"),
            ChainSettings.TranslationMode == EFKChainTranslationMode::None);

        if (ChainSettings.TargetChainName == TEXT("LeftClavicle") ||
            ChainSettings.TargetChainName == TEXT("RightClavicle"))
        {
            TestTrue(TEXT("Clavicle FK remains enabled"), ChainSettings.EnableFK);
            TestTrue(TEXT("Single-bone clavicle uses OneToOne rotation"),
                ChainSettings.RotationMode == EFKChainRotationMode::OneToOne);
            ++ValidatedClavicleChains;
            continue;
        }

        EMMDSide ArmSide = EMMDSide::Center;
        if (ChainSettings.TargetChainName == TEXT("LeftArm"))
        {
            ArmSide = EMMDSide::Left;
        }
        else if (ChainSettings.TargetChainName == TEXT("RightArm"))
        {
            ArmSide = EMMDSide::Right;
        }
        else
        {
            continue;
        }

        const FName UpperArm = FindExactRole(
            *ImportData, EMMDBoneSemantic::UpperArm, ArmSide, EMMDBoneRole::Deform);
        const FName LowerArm = FindExactRole(
            *ImportData, EMMDBoneSemantic::LowerArm, ArmSide, EMMDBoneRole::Deform);
        const FName Hand = FindExactRole(
            *ImportData, EMMDBoneSemantic::Hand, ArmSide, EMMDBoneRole::Deform);
        const EFKChainRotationMode ExpectedRotationMode =
            HasExactThreeBoneArm(Skeleton, UpperArm, LowerArm, Hand)
                ? EFKChainRotationMode::OneToOne
                : EFKChainRotationMode::Interpolated;

        TestTrue(TEXT("Arm FK remains enabled"), ChainSettings.EnableFK);
        TestTrue(TEXT("Arm rotation mode matches the real target hierarchy"),
            ChainSettings.RotationMode == ExpectedRotationMode);
        TestTrue(TEXT("Arm FK preserves PMX translations and segment lengths"),
            ChainSettings.TranslationMode == EFKChainTranslationMode::None);
        ++ValidatedArmChains;
    }
    TestEqual(TEXT("Both clavicle chains use single-bone OneToOne FK"),
        ValidatedClavicleChains, 2);
    TestEqual(TEXT("Both arm chains use hierarchy-aware FK"), ValidatedArmChains, 2);
    TestEqual(TEXT("Raw global arm Pin Bone compensation is absent"),
        Controller->GetIndexOfOpByName(TEXT("MMD Arm Rotations")), INDEX_NONE);

    FIKRetargetRootMotionOp* RootOp =
        Controller->GetFirstRetargetOpOfType<FIKRetargetRootMotionOp>();
    if (TestNotNull(TEXT("Root Motion op exists"), RootOp))
    {
        TestFalse(TEXT("Root Motion does not independently move PMX body helpers"),
            RootOp->Settings.bPropagateToNonRetargetedChildren);
    }

    const int32 AuthoringIkIndex =
        Controller->GetIndexOfOpByName(TEXT("MMD Authoring IK Targets"));
    TestEqual(TEXT("Legacy target-to-controller Post IK pinning is absent"),
        Controller->GetIndexOfOpByName(TEXT("MMD Post IK Targets")), INDEX_NONE);
    if (AuthoringIkIndex != INDEX_NONE)
    {
        TestEqual(TEXT("MMD Authoring IK Targets remains final operation"),
            AuthoringIkIndex, Controller->GetNumRetargetOps() - 1);
        const FIKRetargetOpBase* AuthoringBase =
            Controller->GetRetargetOpByIndex(AuthoringIkIndex);
        TestTrue(TEXT("Final foot target op is source-driven"),
            AuthoringBase && AuthoringBase->GetType() ==
                FMMDPmxAuthoringIkTargetsOp::StaticStruct());
    }

    return true;
}

#endif
