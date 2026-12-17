#include "Import/MMDMannequinRetargetSetup.h"

#include "Engine/SkeletalMesh.h"
#include "Import/MMDImportData.h"
#include "Import/MMDPmxRetargetSkeleton.h"
#include "PMX/MMDMannyFingerAnchorOp.h"
#include "PMX/MMDPmxArmRetargetOp.h"
#include "PMX/MMDPmxAuthoringIkTargetsOp.h"
#include "PMX/MMDPmxRetargetLocalFollowOp.h"
#include "PMX/MMDPmxVirtualHipsOp.h"
#include "PMX/MMDPmxSourcePoseBakeOp.h"
#include "PMX/MMDPmxVirtualWaistOp.h"
#include "RetargetEditor/IKRetargeterController.h"
#include "RetargetEditor/IKRetargeterPoseGenerator.h"
#include "Retargeter/IKRetargeter.h"
#include "Retargeter/IKRetargetProcessor.h"
#include "Math/RotationMatrix.h"
#include "Retargeter/RetargetOps/FKChainsOp.h"
#include "Retargeter/RetargetOps/RunIKRigOp.h"
#include "Retargeter/RetargetOps/PelvisMotionOp.h"
#include "Retargeter/RetargetOps/RootMotionGeneratorOp.h"
#include "Rig/IKRigDefinition.h"

namespace MMDMannequinRetargetSetup
{
namespace
{
const FName MmdVirtualWaistOpName(TEXT("MMD Virtual Waist"));
const FName MmdVirtualHipsOpName(TEXT("MMD Virtual Hips"));
const FName MmdMannyFingerAnchorOpName(TEXT("Manny Finger Anchor"));
const FName MmdAuxiliaryBoneFollowOpName(TEXT("MMD Auxiliary Bone Follow"));
const FName MmdAuthoringIkTargetsOpName(TEXT("MMD Authoring IK Targets"));

bool IsPmx(const USkeletalMesh* Mesh)
{
    return Mesh && Cast<UMMDPmxImportData>(Mesh->GetAssetImportData()) != nullptr;
}

bool IsMannequin(const USkeletalMesh* Mesh)
{
    if (!Mesh)
    {
        return false;
    }

    const FReferenceSkeleton& Skeleton = Mesh->GetRefSkeleton();
    for (const FName BoneName : {
        FName(TEXT("root")),
        FName(TEXT("pelvis")),
        FName(TEXT("spine_01")),
        FName(TEXT("upperarm_l")),
        FName(TEXT("upperarm_r")),
        FName(TEXT("lowerarm_l")),
        FName(TEXT("lowerarm_r")),
        FName(TEXT("hand_l")),
        FName(TEXT("hand_r")),
        FName(TEXT("thigh_l")),
        FName(TEXT("thigh_r")),
        FName(TEXT("foot_l")),
        FName(TEXT("foot_r"))
    })
    {
        if (Skeleton.FindBoneIndex(BoneName) == INDEX_NONE)
        {
            return false;
        }
    }
    return true;
}

FName FindPmxSemanticExactRole(const UMMDPmxImportData& ImportData,
    EMMDBoneSemantic Semantic, EMMDSide Side, EMMDBoneRole Role)
{
    for (const FMMDImportedBone& Bone : ImportData.Bones)
    {
        const FMMDBoneSemanticInfo& Info = Bone.SemanticMapping.Semantic;
        if (Info.Semantic == Semantic && Info.Side == Side && Info.Role == Role &&
            Bone.AssetName != NAME_None)
        {
            return Bone.AssetName;
        }
    }
    return NAME_None;
}

FName FindPmxSemantic(const UMMDPmxImportData& ImportData,
    EMMDBoneSemantic Semantic, EMMDSide Side = EMMDSide::Center,
    EMMDBoneRole PreferredRole = EMMDBoneRole::Deform)
{
    if (const FName Preferred = FindPmxSemanticExactRole(
        ImportData, Semantic, Side, PreferredRole); Preferred != NAME_None)
    {
        return Preferred;
    }

    for (const FMMDImportedBone& Bone : ImportData.Bones)
    {
        const FMMDBoneSemanticInfo& Info = Bone.SemanticMapping.Semantic;
        if (Info.Semantic == Semantic && Info.Side == Side && Bone.AssetName != NAME_None)
        {
            return Bone.AssetName;
        }
    }
    return NAME_None;
}

FVector FindPmxKneeBendAxis(const UMMDPmxImportData& ImportData,
    FName FootIkController, FName Knee)
{
    for (const FMMDImportedBone& Controller : ImportData.Bones)
    {
        if (Controller.AssetName != FootIkController) continue;
        for (const FMMDImportedIkLink& Link : Controller.IkLinks)
        {
            if (!Link.bHasLimit || !ImportData.Bones.IsValidIndex(Link.BoneIndex) ||
                ImportData.Bones[Link.BoneIndex].AssetName != Knee) continue;

            const float Min[3] = {Link.LimitMin.X, Link.LimitMin.Y, Link.LimitMin.Z};
            const float Max[3] = {Link.LimitMax.X, Link.LimitMax.Y, Link.LimitMax.Z};
            const FVector Axes[3] = {
                FVector::XAxisVector, FVector::YAxisVector, FVector::ZAxisVector};
            int32 BestAxis = INDEX_NONE;
            float BestRange = 0.0f;
            float BestSign = 0.0f;
            for (int32 Axis = 0; Axis < 3; ++Axis)
            {
                const float Negative = FMath::Max(0.0f, -Min[Axis]);
                const float Positive = FMath::Max(0.0f, Max[Axis]);
                const float Range = FMath::Max(Negative, Positive);
                if (Range > BestRange && FMath::Abs(Negative - Positive) > 0.01f)
                {
                    BestAxis = Axis;
                    BestRange = Range;
                    BestSign = Negative > Positive ? -1.0f : 1.0f;
                }
            }
            return BestAxis != INDEX_NONE ? Axes[BestAxis] * BestSign : FVector::ZeroVector;
        }
    }
    return FVector::ZeroVector;
}

bool IsPrimaryFingerChain(FName ChainName)
{
    for (const FName FingerChain : {
        FName(TEXT("LeftThumb")), FName(TEXT("LeftIndex")),
        FName(TEXT("LeftMiddle")), FName(TEXT("LeftRing")), FName(TEXT("LeftPinky")),
        FName(TEXT("RightThumb")), FName(TEXT("RightIndex")),
        FName(TEXT("RightMiddle")), FName(TEXT("RightRing")), FName(TEXT("RightPinky"))})
    {
        if (ChainName == FingerChain)
        {
            return true;
        }
    }
    return false;
}

bool IsMannyMetacarpalChain(FName ChainName)
{
    for (const FName MetacarpalChain : {
        FName(TEXT("LeftIndexMetacarpal")), FName(TEXT("LeftMiddleMetacarpal")),
        FName(TEXT("LeftRingMetacarpal")), FName(TEXT("LeftPinkyMetacarpal")),
        FName(TEXT("RightIndexMetacarpal")), FName(TEXT("RightMiddleMetacarpal")),
        FName(TEXT("RightRingMetacarpal")), FName(TEXT("RightPinkyMetacarpal"))})
    {
        if (ChainName == MetacarpalChain)
        {
            return true;
        }
    }
    return false;
}

int32 CountChainBones(const UIKRigDefinition& Rig, const USkeletalMesh& Mesh, FName ChainName)
{
    const FBoneChain* Chain = Rig.GetRetargetChainByName(ChainName);
    if (!Chain)
    {
        return 0;
    }

    const FReferenceSkeleton& Skeleton = Mesh.GetRefSkeleton();
    const int32 StartIndex = Skeleton.FindBoneIndex(Chain->StartBone.BoneName);
    int32 BoneIndex = Skeleton.FindBoneIndex(Chain->EndBone.BoneName);
    if (StartIndex == INDEX_NONE || BoneIndex == INDEX_NONE)
    {
        return 0;
    }

    int32 Count = 1;
    while (BoneIndex != StartIndex)
    {
        BoneIndex = Skeleton.GetParentIndex(BoneIndex);
        if (BoneIndex == INDEX_NONE)
        {
            return 0;
        }
        ++Count;
    }
    return Count;
}

void ResetMannyMetacarpalPose(UIKRetargeterController& Controller,
    ERetargetSourceOrTarget MannequinSide, const USkeletalMesh& MannyMesh)
{
    const FReferenceSkeleton& Skeleton = MannyMesh.GetRefSkeleton();
    for (const FName BoneName : {
        FName(TEXT("index_metacarpal_l")), FName(TEXT("middle_metacarpal_l")),
        FName(TEXT("ring_metacarpal_l")), FName(TEXT("pinky_metacarpal_l")),
        FName(TEXT("index_metacarpal_r")), FName(TEXT("middle_metacarpal_r")),
        FName(TEXT("ring_metacarpal_r")), FName(TEXT("pinky_metacarpal_r"))})
    {
        if (Skeleton.FindBoneIndex(BoneName) != INDEX_NONE)
        {
            Controller.SetRotationOffsetForRetargetPoseBone(
                BoneName, FQuat::Identity, MannequinSide);
        }
    }
}

void AlignMannyPalms(UIKRetargeter& Retargeter, UIKRetargeterController& Controller,
    ERetargetSourceOrTarget MannySide, const USkeletalMesh& MannyMesh,
    const UIKRigDefinition& MannyRig, const USkeletalMesh& PmxMesh, const UIKRigDefinition& PmxRig)
{
    const ERetargetSourceOrTarget PmxSide = MannySide == ERetargetSourceOrTarget::Source
        ? ERetargetSourceOrTarget::Target : ERetargetSourceOrTarget::Source;
    FRetargetSkeleton Manny, Pmx;
    Manny.Initialize(&MannyMesh, MannySide, &Retargeter, MannyRig.GetPelvis(), FRetargetPoseScaleWithPivot());
    Pmx.Initialize(&PmxMesh, PmxSide, &Retargeter, PmxRig.GetPelvis(), FRetargetPoseScaleWithPivot());
    const auto* ImportData = Cast<UMMDPmxImportData>(PmxMesh.GetAssetImportData());
    if (!ImportData) return;

    auto PalmFrame = [](const FRetargetSkeleton& Skeleton, const UIKRigDefinition& Rig,
        const FString& Prefix, FName Hand, FQuat& Out) -> bool
    {
        const auto& Pose = Skeleton.RetargetPoses.GetGlobalRetargetPose();
        const int32 Wrist = Skeleton.FindBoneIndexByName(Hand);
        auto FingerBase = [&](const TCHAR* Finger) -> int32
        {
            const FBoneChain* Chain = Rig.GetRetargetChainByName(FName(*(Prefix + Finger)));
            return Chain ? Skeleton.FindBoneIndexByName(Chain->StartBone.BoneName) : INDEX_NONE;
        };
        const int32 Index = FingerBase(TEXT("Index")), Middle = FingerBase(TEXT("Middle")), Pinky = FingerBase(TEXT("Pinky"));
        if (!Pose.IsValidIndex(Wrist) || !Pose.IsValidIndex(Index) || !Pose.IsValidIndex(Middle) || !Pose.IsValidIndex(Pinky)) return false;
        const FVector Forward = (Pose[Middle].GetTranslation() - Pose[Wrist].GetTranslation()).GetSafeNormal();
        const FVector Across = (Pose[Index].GetTranslation() - Pose[Pinky].GetTranslation()).GetSafeNormal();
        if (Forward.IsNearlyZero() || FVector::CrossProduct(Forward, Across).IsNearlyZero()) return false;
        Out = FRotationMatrix::MakeFromXY(Forward, Across).ToQuat().GetNormalized();
        return true;
    };

    TArray<FName> FingerBones;
    for (const EMMDSide Side : {EMMDSide::Left, EMMDSide::Right})
    {
        const FString Prefix = Side == EMMDSide::Left ? TEXT("Left") : TEXT("Right");
        const FName Hand = Side == EMMDSide::Left ? FName(TEXT("hand_l")) : FName(TEXT("hand_r"));
        const FName PmxHand = FindPmxSemanticExactRole(*ImportData, EMMDBoneSemantic::Hand, Side, EMMDBoneRole::Deform);
        FQuat MannyFrame, PmxFrame;
        if (PalmFrame(Manny, MannyRig, Prefix, Hand, MannyFrame) && PalmFrame(Pmx, PmxRig, Prefix, PmxHand, PmxFrame))
        {
            const FQuat Correction = (PmxFrame * MannyFrame.Inverse()).GetNormalized();
            const FQuat HandGlobal = Manny.RetargetPoses.GetGlobalRetargetPose()[Manny.FindBoneIndexByName(Hand)].GetRotation();
            const FQuat LocalCorrection = (HandGlobal.Inverse() * Correction * HandGlobal).GetNormalized();
            const FQuat Offset = Controller.GetRotationOffsetForRetargetPoseBone(Hand, MannySide);
            Controller.SetRotationOffsetForRetargetPoseBone(Hand, (Offset * LocalCorrection).GetNormalized(), MannySide);
        }
        // Parent changes invalidate the finger alignment computed by AutoAlignAllBones.
        // Re-align phalanges only, leaving structural metacarpals at rest.
        for (const TCHAR* Finger : {TEXT("Thumb"), TEXT("Index"), TEXT("Middle"), TEXT("Ring"), TEXT("Pinky")})
        {
            const FBoneChain* Chain = MannyRig.GetRetargetChainByName(FName(*(Prefix + Finger)));
            if (!Chain) continue;
            const FReferenceSkeleton& Ref = MannyMesh.GetRefSkeleton();
            const int32 Start = Ref.FindBoneIndex(Chain->StartBone.BoneName);
            if (Start == INDEX_NONE) continue;
            for (int32 Bone = Ref.FindBoneIndex(Chain->EndBone.BoneName); Bone != INDEX_NONE; Bone = Ref.GetParentIndex(Bone))
            {
                FingerBones.AddUnique(Ref.GetBoneName(Bone));
                if (Bone == Start) break;
            }
        }
    }
    if (!FingerBones.IsEmpty())
        Controller.AutoAlignBones(FingerBones, ERetargetAutoAlignMethod::ChainToChain, MannySide);
}

bool ConfigureMannySpineSpace(UIKRetargeterController& Controller,
    const UIKRigDefinition& SourceRig, const UIKRigDefinition& TargetRig)
{
    const FBoneChain* Source = SourceRig.GetRetargetChainByName(Controller.GetSourceChain(TEXT("Spine")));
    const FBoneChain* Target = TargetRig.GetRetargetChainByName(TEXT("Spine"));
    if (!Source || !Target) return false;
    const int32 Index = Controller.AddRetargetOp(FMMDPmxSpineSpaceOp::StaticStruct(), NAME_None);
    if (Index == INDEX_NONE) return false;
    Controller.SetOpName(TEXT("MMD Spine Space"), Index);
    auto* Op = static_cast<FMMDPmxSpineSpaceOp*>(Controller.GetRetargetOpByIndex(Index));
    if (!Op) return false;
    Op->Settings.SourceSpineEnd = Source->EndBone.BoneName;
    Op->Settings.TargetSpineStart = Target->StartBone.BoneName;
    Op->Settings.TargetSpineEnd = Target->EndBone.BoneName;
    const int32 Anchor = Controller.GetIndexOfOpByName(MmdMannyFingerAnchorOpName);
    if (Anchor == INDEX_NONE || !Controller.SetRetargetOpEnabled(Index, true)) return false;
    return Index == Anchor + 1 || Controller.MoveRetargetOpInStack(Index, Anchor + 1);
}

bool ValidatePmxRetargetSide(const USkeletalMesh& PmxMesh, const UIKRigDefinition& PmxRig,
    bool bRequirePostIkTargets)
{
    const UMMDPmxImportData* ImportData =
        Cast<UMMDPmxImportData>(PmxMesh.GetAssetImportData());
    if (!ImportData)
    {
        return false;
    }

    const FReferenceSkeleton& Skeleton = PmxMesh.GetRefSkeleton();
    const FName BodyRoot = MMDPmxRetargetSkeleton::FindSharedBodyRoot(*ImportData, Skeleton);
    FName UpperBody, LowerBody;
    if (BodyRoot == NAME_None || PmxRig.GetPelvis() != BodyRoot ||
        !MMDPmxRetargetSkeleton::FindVirtualWaistBranches(
            *ImportData, Skeleton, BodyRoot, UpperBody, LowerBody))
    {
        return false;
    }

    FName RootBone = FindPmxSemantic(*ImportData, EMMDBoneSemantic::Root);
    if (RootBone == NAME_None)
    {
        RootBone = BodyRoot;
    }
    if (Skeleton.FindBoneIndex(RootBone) == INDEX_NONE)
    {
        return false;
    }

    if (bRequirePostIkTargets)
    {
        TArray<MMDPmxRetargetSkeleton::FAuthoringIkTarget> Pairs;
        if (!MMDPmxRetargetSkeleton::BuildAuthoringIkTargets(*ImportData, Skeleton, Pairs))
        {
            return false;
        }
    }
    return true;
}

bool ConfigureMmdPelvisAndRootMotion(
    UIKRetargeterController& Controller, USkeletalMesh& PmxMesh)
{
    const UMMDPmxImportData* ImportData =
        Cast<UMMDPmxImportData>(PmxMesh.GetAssetImportData());
    if (!ImportData)
    {
        return false;
    }

    FName TargetRoot = FindPmxSemantic(*ImportData, EMMDBoneSemantic::Root);
    if (TargetRoot == NAME_None)
    {
        TargetRoot = FindPmxSemantic(*ImportData, EMMDBoneSemantic::Center);
    }
    if (TargetRoot == NAME_None)
    {
        TargetRoot = FindPmxSemantic(*ImportData, EMMDBoneSemantic::Groove);
    }

    // Match the IKR's Center-first, topology-validated shared body driver.
    // A lower-body-only Pelvis is never a valid fallback for the spine.
    const FName PrimaryTargetPelvis = MMDPmxRetargetSkeleton::FindSharedBodyRoot(
        *ImportData, PmxMesh.GetRefSkeleton());

    if (TargetRoot == NAME_None || PrimaryTargetPelvis == NAME_None)
    {
        return false;
    }

    // The selected target is the shared body driver. A second Pelvis Motion on
    // a child such as 下半身 would calculate a second height ratio and make the
    // upper and lower body drift apart as the source pelvis moves.
    FIKRetargetPelvisMotionOp* PrimaryPelvisOp =
        Controller.GetFirstRetargetOpOfType<FIKRetargetPelvisMotionOp>();
    if (!PrimaryPelvisOp)
    {
        return false;
    }

    const int32 PrimaryPelvisIndex = Controller.GetIndexOfRetargetOp(PrimaryPelvisOp);
    UIKRetargetPelvisMotionController* PrimaryPelvisController =
        PrimaryPelvisIndex != INDEX_NONE
        ? Cast<UIKRetargetPelvisMotionController>(Controller.GetOpController(PrimaryPelvisIndex))
        : nullptr;
    if (!PrimaryPelvisController)
    {
        return false;
    }

    PrimaryPelvisController->SetSourcePelvisBone(TEXT("pelvis"));
    PrimaryPelvisController->SetTargetPelvisBone(PrimaryTargetPelvis);
    // Center is a control, not an anatomical pelvis: it can be at Z=0.
    // Native target/source pelvis-height scaling then erases all translation.
    // Transfer the source delta in centimetres while retaining the target's
    // reference position. Do not use BlendToSourceTranslation (absolute position)
    // or raise the PMX retarget pose to disguise the zero-height control.
    PrimaryPelvisOp->Settings.BlendToAbsoluteOffset = FVector::OneVector;
    PrimaryPelvisOp->Settings.TranslationAlpha = 1.0;
    PrimaryPelvisOp->Settings.FloorConstraintWeight = 0.0;
    if (!Controller.SetRetargetOpEnabled(PrimaryPelvisIndex, true))
    {
        return false;
    }

    FName UpperBody, LowerBody;
    if (!MMDPmxRetargetSkeleton::FindVirtualWaistBranches(*ImportData,
        PmxMesh.GetRefSkeleton(), PrimaryTargetPelvis, UpperBody, LowerBody)) return false;

    // A transient waist parents both branches during evaluation. Its movement
    // is folded back into the real Center before FK, so neither the processor
    // hierarchy nor the final skeleton/animation acquires a synthetic bone.
    const int32 WaistIndex = Controller.AddRetargetOp(
        FMMDPmxVirtualWaistOp::StaticStruct(), NAME_None);
    if (WaistIndex == INDEX_NONE) return false;
    Controller.SetOpName(MmdVirtualWaistOpName, WaistIndex);
    FMMDPmxVirtualWaistOp* WaistOp = static_cast<FMMDPmxVirtualWaistOp*>(
        Controller.GetRetargetOpByIndex(WaistIndex));
    if (!WaistOp) return false;
    WaistOp->Settings.BodyRoot = FBoneReference(PrimaryTargetPelvis);
    WaistOp->Settings.UpperBodyRoot = FBoneReference(UpperBody);
    WaistOp->Settings.LowerBodyRoot = FBoneReference(LowerBody);
    WaistOp->Settings.PivotOffset = FVector::ZeroVector;
    if (!Controller.SetRetargetOpEnabled(WaistIndex, true)) return false;
    const int32 DesiredIndex = PrimaryPelvisIndex + 1;
    if (WaistIndex != DesiredIndex &&
        !Controller.MoveRetargetOpInStack(WaistIndex, DesiredIndex)) return false;

    FIKRetargetRootMotionOp* RootOp =
        Controller.GetFirstRetargetOpOfType<FIKRetargetRootMotionOp>();
    if (!RootOp)
    {
        return false;
    }

    const int32 RootIndex = Controller.GetIndexOfRetargetOp(RootOp);
    UIKRetargetRootMotionController* RootController =
        RootIndex != INDEX_NONE
        ? Cast<UIKRetargetRootMotionController>(Controller.GetOpController(RootIndex))
        : nullptr;
    if (!RootController)
    {
        return false;
    }

    // Manny locomotion is commonly authored on pelvis/hips while its skeleton
    // root remains near the origin. MMD expects whole-character motion on the
    // Root semantic (normally 全ての親), so generate target root motion from
    // the already-retargeted primary PMX pelvis. Root Motion Bone is independent
    // from Retarget Chains in UE5.8; no zero-length Root chain is required.
    RootController->SetSourceRootBone(TEXT("root"));
    RootController->SetTargetRootBone(TargetRoot);
    RootController->SetTargetPelvisBone(PrimaryTargetPelvis);

    // UE5.8 does not export FIKRetargetRootMotionOpSettings::PostLoad from the
    // IKRig DLL. Modify the existing public settings object in place instead
    // of constructing/copying the struct in this module.
    FIKRetargetRootMotionOpSettings& Settings = RootOp->Settings;
    Settings.RootMotionSource = ERootMotionSource::GenerateFromTargetPelvis;
    Settings.bRotateWithPelvis = false;
    Settings.bMaintainOffsetFromPelvis = true;
    // Pelvis Motion already places the complete deform body. Propagating the
    // generated root transform to non-retargeted descendants would additionally
    // move PMX helpers such as 下半身 while leaving the retargeted Spine chain
    // untouched, separating the two branches. Keep root motion on the target
    // root only and let the shared pelvis driver own the visible body.
    Settings.bPropagateToNonRetargetedChildren = false;
    Settings.GlobalOffset = FTransform::Identity;

    return Controller.SetRetargetOpEnabled(RootIndex, true);
}

bool ConfigureMannyTarget(UIKRetargeterController& Controller, USkeletalMesh& PmxMesh)
{
    const UMMDPmxImportData* ImportData =
        Cast<UMMDPmxImportData>(PmxMesh.GetAssetImportData());
    if (!ImportData)
    {
        return false;
    }

    const FReferenceSkeleton& Skeleton = PmxMesh.GetRefSkeleton();
    const FName BodyRoot = MMDPmxRetargetSkeleton::FindSharedBodyRoot(*ImportData, Skeleton);
    FName UpperBody, LowerBody;
    if (BodyRoot == NAME_None ||
        !MMDPmxRetargetSkeleton::FindVirtualWaistBranches(
            *ImportData, Skeleton, BodyRoot, UpperBody, LowerBody))
    {
        return false;
    }

    FName SourceRoot = FindPmxSemantic(*ImportData, EMMDBoneSemantic::Root);
    if (SourceRoot == NAME_None)
    {
        SourceRoot = BodyRoot;
    }
    if (Skeleton.FindBoneIndex(SourceRoot) == INDEX_NONE)
    {
        return false;
    }

    // PMX LowerBody is only the leg branch below Center, not the shared hips
    // parent expected by a humanoid target. Remove the native Pelvis Motion so
    // UE never applies pelvis-height scaling/correction to that MMD control bone.
    FIKRetargetPelvisMotionOp* NativePelvisOp =
        Controller.GetFirstRetargetOpOfType<FIKRetargetPelvisMotionOp>();
    if (!NativePelvisOp)
    {
        return false;
    }
    const int32 NativePelvisIndex = Controller.GetIndexOfRetargetOp(NativePelvisOp);
    if (NativePelvisIndex == INDEX_NONE || !Controller.RemoveRetargetOp(NativePelvisIndex))
    {
        return false;
    }

    const int32 HipsIndex = Controller.AddRetargetOp(
        FMMDPmxVirtualHipsOp::StaticStruct(), NAME_None);
    if (HipsIndex == INDEX_NONE)
    {
        return false;
    }
    Controller.SetOpName(MmdVirtualHipsOpName, HipsIndex);
    FMMDPmxVirtualHipsOp* HipsOp = static_cast<FMMDPmxVirtualHipsOp*>(
        Controller.GetRetargetOpByIndex(HipsIndex));
    if (!HipsOp)
    {
        return false;
    }
    HipsOp->Settings.SourceRoot = SourceRoot;
    HipsOp->Settings.SourceBodyRoot = BodyRoot;
    HipsOp->Settings.SourceUpperBodyRoot = UpperBody;
    HipsOp->Settings.SourceLowerBodyRoot = LowerBody;
    HipsOp->Settings.TargetRoot = TEXT("root");
    HipsOp->Settings.TargetPelvis = TEXT("pelvis");
    HipsOp->Settings.TranslationOffset = FVector::ZeroVector;
    if (!Controller.SetRetargetOpEnabled(HipsIndex, true))
    {
        return false;
    }

    // The virtual hips must establish Manny's common parent before FK maps
    // spine and legs. It replaces, rather than supplements, native Pelvis Motion.
    FIKRetargetFKChainsOp* FkOp =
        Controller.GetFirstRetargetOpOfType<FIKRetargetFKChainsOp>();
    if (!FkOp)
    {
        return false;
    }
    const int32 CurrentHipsIndex = Controller.GetIndexOfOpByName(MmdVirtualHipsOpName);
    const int32 FkIndex = Controller.GetIndexOfRetargetOp(FkOp);
    if (CurrentHipsIndex == INDEX_NONE || FkIndex == INDEX_NONE)
    {
        return false;
    }
    if (CurrentHipsIndex > FkIndex &&
        !Controller.MoveRetargetOpInStack(CurrentHipsIndex, FkIndex))
    {
        return false;
    }

    // Virtual Hips owns whole-body translation. FK transfers rotations only so
    // Manny's reference translations and bone lengths remain authoritative.
    const int32 UpdatedFkIndex = Controller.GetIndexOfRetargetOp(FkOp);
    UIKRetargetFKChainsController* FkController =
        UpdatedFkIndex != INDEX_NONE
        ? Cast<UIKRetargetFKChainsController>(Controller.GetOpController(UpdatedFkIndex))
        : nullptr;
    UIKRigDefinition* SourceRig =
        Controller.GetIKRigWriteable(ERetargetSourceOrTarget::Source);
    UIKRigDefinition* TargetRig =
        Controller.GetIKRigWriteable(ERetargetSourceOrTarget::Target);
    USkeletalMesh* TargetManny =
        Controller.GetPreviewMesh(ERetargetSourceOrTarget::Target);
    if (!FkController || !SourceRig || !TargetRig || !TargetManny)
    {
        return false;
    }

    FIKRetargetFKChainsOpSettings FkSettings = FkController->GetSettings();
    for (FRetargetFKChainSettings& ChainSettings : FkSettings.ChainsToRetarget)
    {
        ChainSettings.TranslationMode = EFKChainTranslationMode::None;
        ChainSettings.TranslationAlpha = 1.0f;

        if (IsMannyMetacarpalChain(ChainSettings.TargetChainName))
        {
            // Manny has four extra metacarpal chains per hand that standard PMX
            // skeletons do not expose. They are structural parents, not a second
            // copy of the corresponding PMX finger motion. Keep them at the
            // target reference pose instead of duplicating finger rotation.
            ChainSettings.EnableFK = false;
            ChainSettings.RotationAlpha = 0.0f;
            continue;
        }

        if (!IsPrimaryFingerChain(ChainSettings.TargetChainName))
        {
            continue;
        }

        const FName SourceChain = Controller.GetSourceChain(ChainSettings.TargetChainName);
        if (SourceChain == NAME_None)
        {
            continue;
        }

        const int32 SourceBoneCount = CountChainBones(*SourceRig, PmxMesh, SourceChain);
        const int32 TargetBoneCount = CountChainBones(
            *TargetRig, *TargetManny, ChainSettings.TargetChainName);
        if (SourceBoneCount <= 0 || TargetBoneCount <= 0)
        {
            return false;
        }

        ChainSettings.EnableFK = true;
        ChainSettings.RotationMode = SourceBoneCount == TargetBoneCount
            ? EFKChainRotationMode::OneToOne
            : EFKChainRotationMode::Interpolated;
        ChainSettings.RotationAlpha = 1.0f;
    }
    FkController->SetSettings(FkSettings);

    FIKRetargetRootMotionOp* RootOp =
        Controller.GetFirstRetargetOpOfType<FIKRetargetRootMotionOp>();
    if (!RootOp)
    {
        return false;
    }
    const int32 RootIndex = Controller.GetIndexOfRetargetOp(RootOp);
    UIKRetargetRootMotionController* RootController =
        RootIndex != INDEX_NONE
        ? Cast<UIKRetargetRootMotionController>(Controller.GetOpController(RootIndex))
        : nullptr;
    if (!RootController)
    {
        return false;
    }

    RootController->SetSourceRootBone(SourceRoot);
    RootController->SetTargetRootBone(TEXT("root"));
    RootController->SetTargetPelvisBone(TEXT("pelvis"));
    RootOp->Settings.RootMotionSource = ERootMotionSource::GenerateFromTargetPelvis;
    RootOp->Settings.bRotateWithPelvis = false;
    RootOp->Settings.bMaintainOffsetFromPelvis = true;
    RootOp->Settings.bPropagateToNonRetargetedChildren = false;
    RootOp->Settings.GlobalOffset = FTransform::Identity;
    return Controller.SetRetargetOpEnabled(RootIndex, true);
}

bool ConfigureMannyFingerAnchor(UIKRetargeterController& Controller,
    const UIKRigDefinition& TargetRig, const USkeletalMesh& MannyMesh)
{
    const FReferenceSkeleton& Skeleton = MannyMesh.GetRefSkeleton();
    TSet<int32> StructuralBones;
    TSet<int32> AnimatedFingerBones;

    for (const FName FingerChainName : {
        FName(TEXT("LeftThumb")), FName(TEXT("LeftIndex")),
        FName(TEXT("LeftMiddle")), FName(TEXT("LeftRing")), FName(TEXT("LeftPinky")),
        FName(TEXT("RightThumb")), FName(TEXT("RightIndex")),
        FName(TEXT("RightMiddle")), FName(TEXT("RightRing")), FName(TEXT("RightPinky"))})
    {
        if (Controller.GetSourceChain(FingerChainName) == NAME_None)
        {
            continue;
        }

        const FBoneChain* Chain = TargetRig.GetRetargetChainByName(FingerChainName);
        if (!Chain)
        {
            return false;
        }

        const int32 StartIndex = Skeleton.FindBoneIndex(Chain->StartBone.BoneName);
        const int32 EndIndex = Skeleton.FindBoneIndex(Chain->EndBone.BoneName);
        const bool bLeft = FingerChainName.ToString().StartsWith(TEXT("Left"));
        const int32 HandIndex = Skeleton.FindBoneIndex(
            bLeft ? FName(TEXT("hand_l")) : FName(TEXT("hand_r")));
        if (StartIndex == INDEX_NONE || EndIndex == INDEX_NONE || HandIndex == INDEX_NONE)
        {
            return false;
        }

        int32 BoneIndex = EndIndex;
        while (true)
        {
            AnimatedFingerBones.Add(BoneIndex);
            if (BoneIndex == StartIndex)
            {
                break;
            }
            BoneIndex = Skeleton.GetParentIndex(BoneIndex);
            if (BoneIndex == INDEX_NONE)
            {
                return false;
            }
        }

        int32 ParentIndex = Skeleton.GetParentIndex(StartIndex);
        while (ParentIndex != HandIndex)
        {
            if (ParentIndex == INDEX_NONE)
            {
                return false;
            }
            StructuralBones.Add(ParentIndex);
            ParentIndex = Skeleton.GetParentIndex(ParentIndex);
        }
    }

    if (AnimatedFingerBones.IsEmpty())
    {
        return true;
    }

    const int32 AnchorIndex = Controller.AddRetargetOp(
        FMMDMannyFingerAnchorOp::StaticStruct(), NAME_None);
    if (AnchorIndex == INDEX_NONE)
    {
        return false;
    }
    Controller.SetOpName(MmdMannyFingerAnchorOpName, AnchorIndex);

    FMMDMannyFingerAnchorOp* AnchorOp = static_cast<FMMDMannyFingerAnchorOp*>(
        Controller.GetRetargetOpByIndex(AnchorIndex));
    if (!AnchorOp)
    {
        return false;
    }

    TArray<int32> StructuralBoneIndices = StructuralBones.Array();
    TArray<int32> AnimatedBoneIndices = AnimatedFingerBones.Array();
    StructuralBoneIndices.Sort();
    AnimatedBoneIndices.Sort();
    for (const int32 Bone : StructuralBoneIndices)
    {
        AnchorOp->Settings.StructuralBones.Add(FBoneReference(Skeleton.GetBoneName(Bone)));
    }
    for (const int32 Bone : AnimatedBoneIndices)
    {
        AnchorOp->Settings.AnimatedFingerBones.Add(FBoneReference(Skeleton.GetBoneName(Bone)));
    }

    FIKRetargetFKChainsOp* FkOp =
        Controller.GetFirstRetargetOpOfType<FIKRetargetFKChainsOp>();
    if (!FkOp)
    {
        return false;
    }
    const int32 CurrentAnchorIndex = Controller.GetIndexOfOpByName(MmdMannyFingerAnchorOpName);
    const int32 CurrentFkIndex = Controller.GetIndexOfRetargetOp(FkOp);
    if (CurrentAnchorIndex == INDEX_NONE || CurrentFkIndex == INDEX_NONE)
    {
        return false;
    }
    const int32 DesiredIndex = CurrentFkIndex + 1;
    if (CurrentAnchorIndex != DesiredIndex &&
        !Controller.MoveRetargetOpInStack(CurrentAnchorIndex, DesiredIndex))
    {
        return false;
    }
    return Controller.SetRetargetOpEnabled(
        Controller.GetIndexOfOpByName(MmdMannyFingerAnchorOpName), true);
}

bool ConfigureTargetRunIkRig(UIKRetargeterController& Controller,
    const UIKRigDefinition& TargetRig, bool bEnabled)
{
    FIKRetargetRunIKRigOp* RunOp =
        Controller.GetFirstRetargetOpOfType<FIKRetargetRunIKRigOp>();
    if (!RunOp)
    {
        return false;
    }

    const int32 RunIndex = Controller.GetIndexOfRetargetOp(RunOp);
    UIKRetargetRunIKRigController* RunController =
        RunIndex != INDEX_NONE
        ? Cast<UIKRetargetRunIKRigController>(Controller.GetOpController(RunIndex))
        : nullptr;
    if (!RunController)
    {
        return false;
    }

    FIKRetargetRunIKRigOpSettings Settings = RunController->GetSettings();
    Settings.IKRigAsset = &TargetRig;
    RunController->SetSettings(Settings);
    if (bEnabled)
    {
        // Reverse FK already supplies the complete Manny arm/hand/finger pose.
        // Running the Manny hand goals afterwards may move hand_l/hand_r without
        // recomposing non-solver finger descendants, leaving the fingers behind.
        // Keep Run IK Rig for the legs, but make both arm chains FK-only.
        Settings = RunController->GetSettings();
        for (FIKRetargetRunIKRigChainSettings& Chain : Settings.Chains)
        {
            if (Chain.TargetChainName == TEXT("LeftArm") ||
                Chain.TargetChainName == TEXT("RightArm"))
            {
                Chain.bEnableIK = false;
                Chain.ChainPositionAlpha = 0.0;
                Chain.ChainRotationAlpha = 0.0;
            }
        }
        RunController->SetSettings(Settings);
    }
    return Controller.SetRetargetOpEnabled(RunIndex, bEnabled);
}

bool ConfigureDirectionalChainMapping(UIKRetargeterController& Controller,
    const UIKRigDefinition& SourceRig, const UIKRigDefinition& TargetRig)
{
    Controller.AutoMapChains(EAutoMapChainType::Exact, true);

    // Stock auto-characterized Manny rigs call the ball chains Left/RightFoot,
    // while the generated PMX IKR exposes Left/RightToe. Keep the alias in the
    // RTG only so neither shared IKR is modified, and apply it in either direction.
    for (const TCHAR* Side : {TEXT("Left"), TEXT("Right")})
    {
        const FName Toe(*(FString(Side) + TEXT("Toe")));
        const FName Foot(*(FString(Side) + TEXT("Foot")));
        if (TargetRig.GetRetargetChainByName(Toe) &&
            !SourceRig.GetRetargetChainByName(Toe) && SourceRig.GetRetargetChainByName(Foot))
        {
            Controller.SetSourceChain(Foot, Toe);
        }
        else if (TargetRig.GetRetargetChainByName(Foot) &&
            !SourceRig.GetRetargetChainByName(Foot) && SourceRig.GetRetargetChainByName(Toe))
        {
            Controller.SetSourceChain(Toe, Foot);
        }
    }

    // The five anatomical finger chains are the portable contract between PMX
    // and Manny. Manny's extra metacarpal chains intentionally remain unmapped;
    // mapping the same PMX chain to both levels would apply the rotation twice.
    for (const FName FingerChain : {
        FName(TEXT("LeftThumb")), FName(TEXT("LeftIndex")),
        FName(TEXT("LeftMiddle")), FName(TEXT("LeftRing")), FName(TEXT("LeftPinky")),
        FName(TEXT("RightThumb")), FName(TEXT("RightIndex")),
        FName(TEXT("RightMiddle")), FName(TEXT("RightRing")), FName(TEXT("RightPinky"))})
    {
        if (SourceRig.GetRetargetChainByName(FingerChain) &&
            TargetRig.GetRetargetChainByName(FingerChain))
        {
            Controller.SetSourceChain(FingerChain, FingerChain);
            if (Controller.GetSourceChain(FingerChain) != FingerChain)
            {
                return false;
            }
        }
    }

    // These are the minimum body chains required for a useful generated RTG.
    // Only validate a name when the target IKR actually defines it so compatible
    // Manny variants remain supported without weakening directional mapping.
    for (const FName TargetChain : {
        FName(TEXT("Spine")),
        FName(TEXT("Head")),
        FName(TEXT("LeftArm")),
        FName(TEXT("RightArm")),
        FName(TEXT("LeftLeg")),
        FName(TEXT("RightLeg")),
        FName(TEXT("LeftToe")),
        FName(TEXT("RightToe")),
        FName(TEXT("LeftFoot")),
        FName(TEXT("RightFoot"))})
    {
        if (!TargetRig.GetRetargetChainByName(TargetChain))
        {
            continue;
        }
        const FName SourceChain = Controller.GetSourceChain(TargetChain);
        if (SourceChain == NAME_None || !SourceRig.GetRetargetChainByName(SourceChain))
        {
            return false;
        }
    }
    return true;
}

bool ConfigureMmdFkChains(UIKRetargeterController& Controller, USkeletalMesh& PmxMesh)
{
    const UMMDPmxImportData* ImportData =
        Cast<UMMDPmxImportData>(PmxMesh.GetAssetImportData());
    if (!ImportData)
    {
        return false;
    }

    const FReferenceSkeleton& Skeleton = PmxMesh.GetRefSkeleton();

    struct FArmSide
    {
        EMMDSide Side;
        FName ClavicleChain;
        FName ArmChain;
    };

    TMap<FName, EFKChainRotationMode> RotationModes;
    for (const FArmSide& Arm : {
        FArmSide{EMMDSide::Left, TEXT("LeftClavicle"), TEXT("LeftArm")},
        FArmSide{EMMDSide::Right, TEXT("RightClavicle"), TEXT("RightArm")}
    })
    {
        const FName TargetShoulder = FindPmxSemanticExactRole(
            *ImportData, EMMDBoneSemantic::Shoulder, Arm.Side, EMMDBoneRole::Deform);
        if (TargetShoulder != NAME_None)
        {
            // The clavicle target is a single anatomical bone. Length-normalized
            // interpolation has no useful meaning here and can make the shoulder
            // anchor diverge from the already-retargeted spine space.
            RotationModes.Add(Arm.ClavicleChain, EFKChainRotationMode::OneToOne);
        }

        const FName TargetUpperArm = FindPmxSemanticExactRole(
            *ImportData, EMMDBoneSemantic::UpperArm, Arm.Side, EMMDBoneRole::Deform);
        const FName TargetLowerArm = FindPmxSemanticExactRole(
            *ImportData, EMMDBoneSemantic::LowerArm, Arm.Side, EMMDBoneRole::Deform);
        const FName TargetHand = FindPmxSemanticExactRole(
            *ImportData, EMMDBoneSemantic::Hand, Arm.Side, EMMDBoneRole::Deform);

        const int32 UpperArmIndex = Skeleton.FindBoneIndex(TargetUpperArm);
        const int32 LowerArmIndex = Skeleton.FindBoneIndex(TargetLowerArm);
        const int32 HandIndex = Skeleton.FindBoneIndex(TargetHand);
        if (UpperArmIndex == INDEX_NONE || LowerArmIndex == INDEX_NONE || HandIndex == INDEX_NONE)
        {
            continue;
        }

        // SetBoneExcluded() belongs to IK-solver characterization; it does not
        // remove a bone from a retarget chain. OneToOne is therefore valid only
        // when the real target hierarchy is exactly UpperArm -> LowerArm -> Hand.
        // Semi-standard MMD arms with 腕捩 / 手捩 / helper intermediates retain a
        // longer resolved chain and must use the length-aware Interpolated mode.
        const bool bExactThreeBoneArm =
            Skeleton.GetParentIndex(HandIndex) == LowerArmIndex &&
            Skeleton.GetParentIndex(LowerArmIndex) == UpperArmIndex;
        RotationModes.Add(Arm.ArmChain,
            bExactThreeBoneArm
                ? EFKChainRotationMode::OneToOne
                : EFKChainRotationMode::Interpolated);
    }

    FIKRetargetFKChainsOp* FkOp =
        Controller.GetFirstRetargetOpOfType<FIKRetargetFKChainsOp>();
    if (!FkOp)
    {
        return false;
    }

    const int32 FkIndex = Controller.GetIndexOfRetargetOp(FkOp);
    UIKRetargetFKChainsController* FkController =
        FkIndex != INDEX_NONE
        ? Cast<UIKRetargetFKChainsController>(Controller.GetOpController(FkIndex))
        : nullptr;
    if (!FkController)
    {
        return false;
    }

    FIKRetargetFKChainsOpSettings FkSettings = FkController->GetSettings();
    int32 ConfiguredChainCount = 0;
    for (FRetargetFKChainSettings& ChainSettings : FkSettings.ChainsToRetarget)
    {
        // PMX proportions and helper hierarchy are authoritative. Copying
        // source-chain translations scales individual branches independently,
        // which stretches bones and separates the spine from the leg branch.
        // Pelvis/Root Motion owns body translation; FK chains only rotate.
        ChainSettings.TranslationMode = EFKChainTranslationMode::None;
        ChainSettings.TranslationAlpha = 1.0f;

        if (const EFKChainRotationMode* RotationMode =
                RotationModes.Find(ChainSettings.TargetChainName))
        {
            ChainSettings.EnableFK = true;
            ChainSettings.RotationMode = *RotationMode;
            ChainSettings.RotationAlpha = 1.0f;
            ++ConfiguredChainCount;
        }
    }
    if (ConfiguredChainCount != RotationModes.Num())
    {
        return false;
    }
    FkController->SetSettings(FkSettings);

    return true;
}

bool ConfigurePmxAuxiliaryBoneFollow(UIKRetargeterController& Controller,
    USkeletalMesh& PmxMesh, const UIKRigDefinition& TargetRig)
{
    const UMMDPmxImportData* ImportData =
        Cast<UMMDPmxImportData>(PmxMesh.GetAssetImportData());
    if (!ImportData)
    {
        return false;
    }

    const FReferenceSkeleton& Skeleton = PmxMesh.GetRefSkeleton();
    TSet<int32> RetargetDrivenBones;
    for (const FBoneChain& Chain : TargetRig.GetRetargetChains())
    {
        // A target IKR can contain more chains than Manny maps. Only protect
        // the bones actually written by the FK op; every other PMX helper is
        // stabilized below.
        if (Controller.GetSourceChain(Chain.ChainName) == NAME_None)
        {
            continue;
        }

        const int32 StartIndex = Skeleton.FindBoneIndex(Chain.StartBone.BoneName);
        int32 BoneIndex = Skeleton.FindBoneIndex(Chain.EndBone.BoneName);
        while (BoneIndex != INDEX_NONE)
        {
            RetargetDrivenBones.Add(BoneIndex);
            if (BoneIndex == StartIndex)
            {
                break;
            }
            BoneIndex = Skeleton.GetParentIndex(BoneIndex);
        }
    }

    // These bones are written by non-FK operations and must not be reset by
    // the auxiliary pass even when they are not present in a mapped chain.
    for (const FName BoneName : {
        FindPmxSemantic(*ImportData, EMMDBoneSemantic::Root),
        MMDPmxRetargetSkeleton::FindSharedBodyRoot(*ImportData, Skeleton)})
    {
        const int32 BoneIndex = Skeleton.FindBoneIndex(BoneName);
        if (BoneIndex != INDEX_NONE)
        {
            RetargetDrivenBones.Add(BoneIndex);
        }
    }

    const int32 PinIndex = Controller.AddRetargetOp(
        FMMDPmxRetargetLocalFollowOp::StaticStruct(), NAME_None);
    if (PinIndex == INDEX_NONE)
    {
        return false;
    }

    Controller.SetOpName(MmdAuxiliaryBoneFollowOpName, PinIndex);
    FMMDPmxRetargetLocalFollowOp* FollowOp =
        static_cast<FMMDPmxRetargetLocalFollowOp*>(Controller.GetRetargetOpByIndex(PinIndex));
    if (!FollowOp)
    {
        return false;
    }
    FollowOp->Settings.Bones.Reset();

    int32 PairCount = 0;
    for (int32 BoneIndex = 0; BoneIndex < Skeleton.GetNum(); ++BoneIndex)
    {
        const int32 ParentIndex = Skeleton.GetParentIndex(BoneIndex);
        if (ParentIndex == INDEX_NONE || RetargetDrivenBones.Contains(BoneIndex))
        {
            continue;
        }

        FollowOp->Settings.Bones.Add(FBoneReference(Skeleton.GetBoneName(BoneIndex)));
        ++PairCount;
    }

    if (PairCount == 0)
    {
        return Controller.RemoveRetargetOp(PinIndex);
    }
    return Controller.SetRetargetOpEnabled(PinIndex, true);
}

bool ConfigurePmxAnatomicalArms(UIKRetargeterController& Controller, USkeletalMesh& PmxMesh)
{
    const auto* ImportData = Cast<UMMDPmxImportData>(PmxMesh.GetAssetImportData());
    const auto* SourceRig = Controller.GetIKRigWriteable(ERetargetSourceOrTarget::Source);
    const auto* TargetRig = Controller.GetIKRigWriteable(ERetargetSourceOrTarget::Target);
    if (!ImportData || !SourceRig || !TargetRig) return false;
    const FBoneChain* SourceSpine = SourceRig->GetRetargetChainByName(Controller.GetSourceChain(TEXT("Spine")));
    const FBoneChain* TargetSpine = TargetRig->GetRetargetChainByName(TEXT("Spine"));
    if (!SourceSpine || !TargetSpine) return false;
    TArray<FName> Sources{SourceSpine->EndBone.BoneName, TEXT("upperarm_l"), TEXT("lowerarm_l"), TEXT("hand_l"),
        TEXT("upperarm_r"), TEXT("lowerarm_r"), TEXT("hand_r")};
    TArray<FName> Targets{TargetSpine->EndBone.BoneName};
    for (EMMDSide Side : {EMMDSide::Left, EMMDSide::Right})
        for (EMMDBoneSemantic Joint : {EMMDBoneSemantic::UpperArm, EMMDBoneSemantic::LowerArm, EMMDBoneSemantic::Hand})
        {
            const FName Bone = FindPmxSemanticExactRole(*ImportData, Joint, Side, EMMDBoneRole::Deform);
            if (Bone.IsNone()) return false;
            Targets.Add(Bone);
        }
    const int32 Index = Controller.AddRetargetOp(FMMDPmxArmRetargetOp::StaticStruct(), NAME_None);
    if (Index == INDEX_NONE) return false;
    auto* Op = static_cast<FMMDPmxArmRetargetOp*>(Controller.GetRetargetOpByIndex(Index));
    if (!Op) return false;
    Op->Settings.SourceBones = MoveTemp(Sources);
    Op->Settings.TargetBones = MoveTemp(Targets);
    for (const TCHAR* ChainName : {TEXT("LeftIndex"), TEXT("LeftPinky"), TEXT("RightIndex"), TEXT("RightPinky")})
    {
        const FBoneChain* SourceFinger = SourceRig->GetRetargetChainByName(Controller.GetSourceChain(FName(ChainName)));
        const FBoneChain* TargetFinger = TargetRig->GetRetargetChainByName(FName(ChainName));
        Op->Settings.SourcePalmBones.Add(SourceFinger ? SourceFinger->StartBone.BoneName : NAME_None);
        Op->Settings.TargetPalmBones.Add(TargetFinger ? TargetFinger->StartBone.BoneName : NAME_None);
    }
    Controller.SetOpName(TEXT("MMD Anatomical Arms"), Index);
    return Controller.SetRetargetOpEnabled(Index, true);
}

bool ConfigurePmxAuthoringIkTargets(
    UIKRetargeterController& Controller,
    USkeletalMesh& PmxMesh)
{
    const UMMDPmxImportData* ImportData =
        Cast<UMMDPmxImportData>(PmxMesh.GetAssetImportData());
    if (!ImportData)
    {
        return false;
    }

    TArray<MMDPmxRetargetSkeleton::FAuthoringIkTarget> Pairs;
    if (!MMDPmxRetargetSkeleton::BuildAuthoringIkTargets(
            *ImportData, PmxMesh.GetRefSkeleton(), Pairs))
    {
        return false;
    }

    if (Pairs.IsEmpty())
    {
        return true;
    }

    const int32 OpIndex = Controller.AddRetargetOp(
        FMMDPmxAuthoringIkTargetsOp::StaticStruct(), NAME_None);
    if (OpIndex == INDEX_NONE)
    {
        return false;
    }

    Controller.SetOpName(MmdAuthoringIkTargetsOpName, OpIndex);
    FMMDPmxAuthoringIkTargetsOp* Op =
        static_cast<FMMDPmxAuthoringIkTargetsOp*>(
            Controller.GetRetargetOpByIndex(OpIndex));
    if (!Op)
    {
        return false;
    }

    Op->Settings.Targets.Reset();

    // Store only PMX/target-side semantic information. Source bones are
    // intentionally resolved later by the runtime op from the *current*
    // FK Chains mapping. This keeps the generated RTG valid when the user
    // replaces Manny with another humanoid source IKR/preview mesh.
    for (const MMDPmxRetargetSkeleton::FAuthoringIkTarget& Pair : Pairs)
    {
        if (Pair.TargetChain == NAME_None ||
            Pair.AnchorChain == NAME_None ||
            Pair.Effector == NAME_None ||
            Pair.Controller == NAME_None)
        {
            return false;
        }

        FMMDPmxAuthoringIkTargetBinding& Binding =
            Op->Settings.Targets.AddDefaulted_GetRef();
        Binding.TargetChainName = Pair.TargetChain;
        Binding.AnchorTargetChainName = Pair.AnchorChain;
        Binding.TargetEffector = Pair.Effector;
        Binding.TargetController = Pair.Controller;
        if (Pair.TargetChain == TEXT("LeftLeg") ||
            Pair.TargetChain == TEXT("RightLeg"))
        {
            const EMMDSide Side = Pair.TargetChain == TEXT("LeftLeg")
                ? EMMDSide::Left : EMMDSide::Right;
            Binding.TargetKnee = FindPmxSemanticExactRole(
                *ImportData, EMMDBoneSemantic::LowerLeg, Side, EMMDBoneRole::Deform);
            Binding.TargetFoot = FindPmxSemanticExactRole(
                *ImportData, EMMDBoneSemantic::Foot, Side, EMMDBoneRole::Deform);
            Binding.KneeBendAxisLocal = FindPmxKneeBendAxis(
                *ImportData, Pair.Controller, Binding.TargetKnee);
        }
    }

    if (!Controller.SetRetargetOpEnabled(OpIndex, true))
    {
        return false;
    }

    const int32 DesiredIndex = Controller.GetNumRetargetOps() - 1;
    const int32 CurrentIndex = Controller.GetIndexOfOpByName(MmdAuthoringIkTargetsOpName);
    if (CurrentIndex != INDEX_NONE && CurrentIndex != DesiredIndex)
    {
        return Controller.MoveRetargetOpInStack(CurrentIndex, DesiredIndex);
    }
    return true;
}
}

bool Configure(UIKRetargeter& Retargeter)
{
    UIKRetargeterController* Controller = UIKRetargeterController::GetController(&Retargeter);
    if (!Controller)
    {
        return false;
    }

    UIKRigDefinition* SourceRig = Controller->GetIKRigWriteable(ERetargetSourceOrTarget::Source);
    UIKRigDefinition* TargetRig = Controller->GetIKRigWriteable(ERetargetSourceOrTarget::Target);
    USkeletalMesh* SourceMesh = Controller->GetPreviewMesh(ERetargetSourceOrTarget::Source);
    USkeletalMesh* TargetMesh = Controller->GetPreviewMesh(ERetargetSourceOrTarget::Target);
    if (!SourceRig || !TargetRig || !SourceMesh || !TargetMesh)
    {
        return false;
    }

    ERetargetSourceOrTarget MannequinSide;
    USkeletalMesh* PmxMesh = nullptr;
    const UIKRigDefinition* PmxRig = nullptr;
    bool bPmxIsTarget = false;
    if (IsMannequin(SourceMesh) && IsPmx(TargetMesh))
    {
        MannequinSide = ERetargetSourceOrTarget::Source;
        PmxMesh = TargetMesh;
        PmxRig = TargetRig;
        bPmxIsTarget = true;
    }
    else if (IsPmx(SourceMesh) && IsMannequin(TargetMesh))
    {
        MannequinSide = ERetargetSourceOrTarget::Target;
        PmxMesh = SourceMesh;
        PmxRig = SourceRig;
    }
    else
    {
        return false;
    }

    // Validate the PMX topology before replacing an existing operation stack.
    // Forward additionally validates the real PMX foot/toe IK constraints used
    // to bind source authoring motion to MMD control bones. Reverse does not use
    // any PMX-target-only authoring operation.
    if (!PmxMesh || !PmxRig ||
        !ValidatePmxRetargetSide(*PmxMesh, *PmxRig, bPmxIsTarget))
    {
        return false;
    }

    Retargeter.Modify();

    Controller->RemoveAllOps();
    Controller->AddDefaultOps();
    if (!ConfigureDirectionalChainMapping(*Controller, *SourceRig, *TargetRig))
    {
        return false;
    }

    const FName DefaultPose = UIKRetargeter::GetDefaultPoseName();
    if (!Controller->SetCurrentRetargetPose(DefaultPose, ERetargetSourceOrTarget::Source) ||
        !Controller->SetCurrentRetargetPose(DefaultPose, ERetargetSourceOrTarget::Target))
    {
        return false;
    }

    Controller->ResetRetargetPose(DefaultPose, {}, ERetargetSourceOrTarget::Source);
    Controller->ResetRetargetPose(DefaultPose, {}, ERetargetSourceOrTarget::Target);

    // Center is a whole-body control and can intentionally lie on the ground.
    // Both PMX directions have explicit body/waist handling; the editor's
    // generic "raise pelvis" suggestion would alter the authored retarget pose.
    // This flag belongs to this RTG, not to the shared mesh or IKR.
    Controller->SetAskedToFixRootHeightForMesh(PmxMesh, true);

    Controller->AutoAlignAllBones(MannequinSide);
    Controller->SetRotationOffsetForRetargetPoseBone(TEXT("foot_l"), FQuat::Identity, MannequinSide);
    Controller->SetRotationOffsetForRetargetPoseBone(TEXT("foot_r"), FQuat::Identity, MannequinSide);
    const USkeletalMesh* MannyMesh = bPmxIsTarget ? SourceMesh : TargetMesh;
    ResetMannyMetacarpalPose(*Controller, MannequinSide, *MannyMesh);
    AlignMannyPalms(Retargeter, *Controller, MannequinSide, *MannyMesh,
        *(bPmxIsTarget ? SourceRig : TargetRig), *PmxMesh, *PmxRig);

    if (bPmxIsTarget)
    {
        // Manny -> PMX. RTG produces MMD authoring controls only; PMX target
        // CCD remains exclusively in ABP_Post. Target-only waist/helper and
        // source-driven authoring IK operations are installed here only.
        if (!ConfigureMmdPelvisAndRootMotion(*Controller, *PmxMesh) ||
            !ConfigureMmdFkChains(*Controller, *PmxMesh) ||
            !ConfigureTargetRunIkRig(*Controller, *TargetRig, false) ||
            !ConfigurePmxAuxiliaryBoneFollow(*Controller, *PmxMesh, *TargetRig) ||
            !ConfigurePmxAnatomicalArms(*Controller, *PmxMesh) ||
            !ConfigurePmxAuthoringIkTargets(*Controller, *PmxMesh))
        {
            return false;
        }
    }
    else
    {
        // PMX -> Manny. Build a transient common hips before FK; never reuse
        // operations that exist solely for a PMX target.
        if (!ConfigureMannyTarget(*Controller, *PmxMesh) ||
            !ConfigureMannyFingerAnchor(*Controller, *TargetRig, *TargetMesh) ||
            !ConfigureMannySpineSpace(*Controller, *SourceRig, *TargetRig) ||
            !ConfigureTargetRunIkRig(*Controller, *TargetRig, true))
        {
            return false;
        }
        if (Controller->AddRetargetOp(FMMDPmxSourcePoseBakeOp::StaticStruct(), NAME_None) == INDEX_NONE)
        {
            return false;
        }
    }

    Controller->CleanAsset();
    Retargeter.MarkPackageDirty();
    return true;
}
}
