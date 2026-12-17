#include "PMX/MMDPmxRetargetLocalFollowOp.h"

#include "Retargeter/IKRetargetProcessor.h"

void FMMDPmxRetargetLocalFollowSettings::CopySettingsAtRuntime(
    const FIKRetargetOpSettingsBase* InSettingsToCopyFrom)
{
    // Bones require reinitialization: keep them consistent with cached BoneIndices.
    bEnabled = InSettingsToCopyFrom->bEnabled;
    LODThreshold = InSettingsToCopyFrom->LODThreshold;
    bDebugDraw = InSettingsToCopyFrom->bDebugDraw;
}

bool FMMDPmxRetargetLocalFollowOp::Initialize(const FIKRetargetProcessor& Processor,
    const FRetargetSkeleton& SourceSkeleton, const FTargetSkeleton& TargetSkeleton,
    const FIKRetargetOpBase* ParentOp, FIKRigLogger& Log)
{
    BoneIndices.Reset(Settings.Bones.Num());
    bIsInitialized = true;
    for (const FBoneReference& Bone : Settings.Bones)
    {
        const int32 Index = TargetSkeleton.FindBoneIndexByName(Bone.BoneName);
        if (Index == INDEX_NONE || TargetSkeleton.GetParentIndex(Index) == INDEX_NONE)
        {
            bIsInitialized = false;
            continue;
        }
        BoneIndices.AddUnique(Index);
    }
    BoneIndices.Sort();
    return bIsInitialized;
}

void FMMDPmxRetargetLocalFollowOp::Run(FIKRetargetProcessor& Processor, double DeltaTime,
    const TArray<FTransform>& SourceGlobalPose, TArray<FTransform>& TargetGlobalPose)
{
    const FTargetSkeleton& Skeleton = Processor.GetTargetSkeleton();
    // Read the currently resolved target pose, so switching retarget poses at
    // runtime also updates helpers. Target proportions never inherit Manny's
    // individual bone translations or a source-scaled pin offset.
    const TArray<FTransform>& LocalPose = Skeleton.RetargetPoses.GetLocalRetargetPose();
    for (const int32 Bone : BoneIndices)
    {
        const int32 Parent = Skeleton.GetParentIndex(Bone);
        if (!TargetGlobalPose.IsValidIndex(Bone) || !TargetGlobalPose.IsValidIndex(Parent) ||
            !LocalPose.IsValidIndex(Bone)) continue;
        // Parents precede children. The pre-FK body pass includes deform bones;
        // the post-FK auxiliary pass excludes them. Source-driven MMD authoring IK targets run last.
        TargetGlobalPose[Bone] = LocalPose[Bone] * TargetGlobalPose[Parent];
        TargetGlobalPose[Bone].NormalizeRotation();
    }
}
