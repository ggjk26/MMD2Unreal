#include "PMX/MMDMannyFingerAnchorOp.h"

#include "IKRigLogger.h"
#include "Retargeter/IKRetargetProcessor.h"
#include "Semantic/MMDBoneSemanticRegistry.h"

namespace
{
struct FIndexedFingerBone
{
    int32 BoneIndex = INDEX_NONE;
    int32 Segment = 0;
};

int32 MakeFingerKey(EMMDSide Side, EMMDFinger Finger)
{
    return (static_cast<int32>(Side) << 8) | static_cast<int32>(Finger);
}

bool ParseMannyFingerBone(const FName BoneName, EMMDSide& OutSide,
    EMMDFinger& OutFinger, int32& OutSegment)
{
    FString Name = BoneName.ToString().ToLower();
    if (Name.EndsWith(TEXT("_l")))
    {
        OutSide = EMMDSide::Left;
    }
    else if (Name.EndsWith(TEXT("_r")))
    {
        OutSide = EMMDSide::Right;
    }
    else
    {
        return false;
    }

    if (Name.StartsWith(TEXT("thumb_")))
    {
        OutFinger = EMMDFinger::Thumb;
    }
    else if (Name.StartsWith(TEXT("index_")))
    {
        OutFinger = EMMDFinger::Index;
    }
    else if (Name.StartsWith(TEXT("middle_")))
    {
        OutFinger = EMMDFinger::Middle;
    }
    else if (Name.StartsWith(TEXT("ring_")))
    {
        OutFinger = EMMDFinger::Ring;
    }
    else if (Name.StartsWith(TEXT("pinky_")))
    {
        OutFinger = EMMDFinger::Pinky;
    }
    else
    {
        return false;
    }

    int32 FirstUnderscore = INDEX_NONE;
    int32 LastUnderscore = INDEX_NONE;
    if (!Name.FindChar(TEXT('_'), FirstUnderscore) ||
        !Name.FindLastChar(TEXT('_'), LastUnderscore) ||
        LastUnderscore <= FirstUnderscore + 1)
    {
        return false;
    }

    const FString SegmentText = Name.Mid(
        FirstUnderscore + 1, LastUnderscore - FirstUnderscore - 1);
    if (!SegmentText.IsNumeric())
    {
        return false;
    }

    OutSegment = FCString::Atoi(*SegmentText);
    return OutSegment > 0;
}
}

void FMMDMannyFingerAnchorSettings::CopySettingsAtRuntime(
    const FIKRetargetOpSettingsBase* InSettingsToCopyFrom)
{
    bEnabled = InSettingsToCopyFrom->bEnabled;
    LODThreshold = InSettingsToCopyFrom->LODThreshold;
    bDebugDraw = InSettingsToCopyFrom->bDebugDraw;
    MaxJointRotationDegrees = static_cast<const FMMDMannyFingerAnchorSettings*>(InSettingsToCopyFrom)->MaxJointRotationDegrees;
}

bool FMMDMannyFingerAnchorOp::Initialize(const FIKRetargetProcessor& Processor,
    const FRetargetSkeleton& SourceSkeleton, const FTargetSkeleton& TargetSkeleton,
    const FIKRetargetOpBase* ParentOp, FIKRigLogger& Log)
{
    StructuralBoneIndices.Reset(Settings.StructuralBones.Num());
    AnimatedFingerBoneIndices.Reset(Settings.AnimatedFingerBones.Num());
    FingerRotationPairs.Reset();

    auto ResolveBones = [&](const TArray<FBoneReference>& Bones, TArray<int32>& OutIndices) -> bool
    {
        bool bAllValid = true;
        for (const FBoneReference& Bone : Bones)
        {
            const int32 Index = TargetSkeleton.FindBoneIndexByName(Bone.BoneName);
            if (Index == INDEX_NONE || TargetSkeleton.GetParentIndex(Index) == INDEX_NONE)
            {
                bAllValid = false;
                continue;
            }
            OutIndices.AddUnique(Index);
        }
        OutIndices.Sort();
        return bAllValid;
    };

    const bool bStructuralValid = ResolveBones(
        Settings.StructuralBones, StructuralBoneIndices);
    const bool bAnimatedValid = ResolveBones(
        Settings.AnimatedFingerBones, AnimatedFingerBoneIndices);

    bIsInitialized = bStructuralValid && bAnimatedValid &&
        !AnimatedFingerBoneIndices.IsEmpty();
    if (!bIsInitialized)
    {
        Log.LogError(NSLOCTEXT("MMD2Unreal", "MannyFingerAnchorInvalidBones",
            "Manny Finger Anchor requires valid target finger-chain bones and valid parents."));
        return false;
    }

    TMap<int32, TArray<FIndexedFingerBone>> SourceGroups;
    for (int32 BoneIndex = 0; BoneIndex < SourceSkeleton.BoneNames.Num(); ++BoneIndex)
    {
        const FString BoneName = SourceSkeleton.BoneNames[BoneIndex].ToString();
        FMMDBoneSemanticMapping Mapping =
            MMD::FMMDBoneSemanticRegistry::ResolveJapaneseName(BoneName);
        if (!Mapping.IsKnown())
        {
            Mapping = MMD::FMMDBoneSemanticRegistry::ResolveEnglishName(BoneName);
        }

        const FMMDBoneSemanticInfo& Info = Mapping.Semantic;
        if (Info.Semantic != EMMDBoneSemantic::Finger ||
            Info.Role != EMMDBoneRole::Deform ||
            (Info.Side != EMMDSide::Left && Info.Side != EMMDSide::Right) ||
            Info.Finger == EMMDFinger::None)
        {
            continue;
        }

        SourceGroups.FindOrAdd(MakeFingerKey(Info.Side, Info.Finger)).Add(
            {BoneIndex, Info.SegmentIndex});
    }

    TMap<int32, TArray<FIndexedFingerBone>> TargetGroups;
    for (const int32 BoneIndex : AnimatedFingerBoneIndices)
    {
        if (!TargetSkeleton.BoneNames.IsValidIndex(BoneIndex))
        {
            continue;
        }

        EMMDSide Side = EMMDSide::Center;
        EMMDFinger Finger = EMMDFinger::None;
        int32 Segment = 0;
        if (!ParseMannyFingerBone(
            TargetSkeleton.BoneNames[BoneIndex], Side, Finger, Segment))
        {
            continue;
        }

        TargetGroups.FindOrAdd(MakeFingerKey(Side, Finger)).Add(
            {BoneIndex, Segment});
    }

    auto SortBySegment = [](TArray<FIndexedFingerBone>& Bones)
    {
        Bones.Sort([](const FIndexedFingerBone& A, const FIndexedFingerBone& B)
        {
            return A.Segment == B.Segment
                ? A.BoneIndex < B.BoneIndex
                : A.Segment < B.Segment;
        });
    };

    for (TPair<int32, TArray<FIndexedFingerBone>>& TargetGroup : TargetGroups)
    {
        TArray<FIndexedFingerBone>* SourceGroup = SourceGroups.Find(TargetGroup.Key);
        if (!SourceGroup)
        {
            continue;
        }

        SortBySegment(*SourceGroup);
        SortBySegment(TargetGroup.Value);
        if (SourceGroup->Num() != TargetGroup.Value.Num())
        {
            // Keep UE's normal FK rotation result for non-1:1 finger chains.
            // Their positions are still repaired by this op.
            continue;
        }

        for (int32 PairIndex = 0; PairIndex < SourceGroup->Num(); ++PairIndex)
        {
            FingerRotationPairs.Add({
                (*SourceGroup)[PairIndex].BoneIndex,
                TargetGroup.Value[PairIndex].BoneIndex});
        }
    }

    return true;
}

void FMMDMannyFingerAnchorOp::Run(FIKRetargetProcessor& Processor, double DeltaTime,
    const TArray<FTransform>& SourceGlobalPose, TArray<FTransform>& TargetGlobalPose)
{
    if (!bIsInitialized)
    {
        return;
    }

    const FRetargetSkeleton& SourceSkeleton = Processor.GetSkeleton(
        ERetargetSourceOrTarget::Source);
    const FTargetSkeleton& TargetSkeleton = Processor.GetTargetSkeleton();
    const TArray<FTransform>& SourceRetargetLocalPose =
        SourceSkeleton.RetargetPoses.GetLocalRetargetPose();
    const TArray<FTransform>& SourceRetargetGlobalPose =
        SourceSkeleton.RetargetPoses.GetGlobalRetargetPose();
    const TArray<FTransform>& TargetRetargetLocalPose =
        TargetSkeleton.RetargetPoses.GetLocalRetargetPose();
    const TArray<FTransform>& TargetRetargetGlobalPose =
        TargetSkeleton.RetargetPoses.GetGlobalRetargetPose();

    for (const int32 Bone : StructuralBoneIndices)
    {
        const int32 Parent = TargetSkeleton.GetParentIndex(Bone);
        if (!TargetGlobalPose.IsValidIndex(Bone) ||
            !TargetGlobalPose.IsValidIndex(Parent) ||
            !TargetRetargetLocalPose.IsValidIndex(Bone))
        {
            continue;
        }

        TargetGlobalPose[Bone] =
            TargetRetargetLocalPose[Bone] * TargetGlobalPose[Parent];
        TargetGlobalPose[Bone].NormalizeRotation();
    }

    auto FindSourceForTarget = [&](const int32 TargetBone) -> int32
    {
        for (const FResolvedFingerRotationPair& Pair : FingerRotationPairs)
        {
            if (Pair.TargetIndex == TargetBone)
            {
                return Pair.SourceIndex;
            }
        }
        return INDEX_NONE;
    };

    for (const int32 Bone : AnimatedFingerBoneIndices)
    {
        const int32 Parent = TargetSkeleton.GetParentIndex(Bone);
        if (!TargetGlobalPose.IsValidIndex(Bone) ||
            !TargetGlobalPose.IsValidIndex(Parent) ||
            !TargetRetargetLocalPose.IsValidIndex(Bone))
        {
            continue;
        }

        const int32 SourceBone = FindSourceForTarget(Bone);
        const int32 SourceParent = SourceBone != INDEX_NONE
            ? SourceSkeleton.GetParentIndex(SourceBone)
            : INDEX_NONE;
        if (SourceBone != INDEX_NONE &&
            SourceGlobalPose.IsValidIndex(SourceBone) &&
            SourceRetargetLocalPose.IsValidIndex(SourceBone) &&
            (SourceParent == INDEX_NONE || SourceRetargetGlobalPose.IsValidIndex(SourceParent)) &&
            TargetRetargetGlobalPose.IsValidIndex(Parent))
        {
            const FTransform SourceAnimatedLocal =
                SourceSkeleton.GetLocalTransformOfSingleBone(
                    SourceBone, SourceGlobalPose);
            const FQuat SourceBaseRotation =
                SourceRetargetLocalPose[SourceBone].GetRotation().GetNormalized();
            const FQuat SourceLocalDelta =
                (SourceAnimatedLocal.GetRotation().GetNormalized() *
                    SourceBaseRotation.Inverse()).GetNormalized();

            const FQuat SourceParentRotation = SourceParent == INDEX_NONE
                ? FQuat::Identity
                : SourceRetargetGlobalPose[SourceParent].GetRotation().GetNormalized();
            const FQuat TargetParentRotation =
                TargetRetargetGlobalPose[Parent].GetRotation().GetNormalized();
            const FQuat ComponentDelta =
                (SourceParentRotation * SourceLocalDelta *
                    SourceParentRotation.Inverse()).GetNormalized();
            FQuat TargetLocalDelta =
                (TargetParentRotation.Inverse() * ComponentDelta *
                    TargetParentRotation).GetNormalized();
            const double Angle = FQuat::Identity.AngularDistance(TargetLocalDelta);
            const double Limit = FMath::DegreesToRadians(FMath::Clamp(Settings.MaxJointRotationDegrees, 0.0f, 180.0f));
            if (Angle > Limit && Angle > UE_SMALL_NUMBER)
            {
                TargetLocalDelta = FQuat::Slerp(FQuat::Identity, TargetLocalDelta, Limit / Angle).GetNormalized();
            }

            FTransform TargetLocal = TargetRetargetLocalPose[Bone];
            TargetLocal.SetRotation((TargetLocalDelta *
                TargetLocal.GetRotation()).GetNormalized());
            TargetLocal.NormalizeRotation();
            TargetGlobalPose[Bone] = TargetLocal * TargetGlobalPose[Parent];
            TargetGlobalPose[Bone].NormalizeRotation();
            continue;
        }

        // Non-1:1 finger chains retain the FK result for rotation but still
        // receive the corrected target-local translation under the current parent.
        const FQuat AnimatedGlobalRotation =
            TargetGlobalPose[Bone].GetRotation().GetNormalized();
        FTransform Reanchored =
            TargetRetargetLocalPose[Bone] * TargetGlobalPose[Parent];
        Reanchored.SetRotation(AnimatedGlobalRotation);
        Reanchored.NormalizeRotation();
        TargetGlobalPose[Bone] = Reanchored;
    }
}
