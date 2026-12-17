#include "PMX/MMDPmxVirtualHipsOp.h"

#include "IKRigLogger.h"
#include "Retargeter/IKRetargetProcessor.h"

DEFINE_LOG_CATEGORY_STATIC(LogMMDVirtualHips, Log, All);

namespace
{
bool IsDescendantOrSelf(const TArray<int32>& Parents, int32 Bone, int32 Ancestor)
{
    while (Parents.IsValidIndex(Bone))
    {
        if (Bone == Ancestor) return true;
        Bone = Parents[Bone];
    }
    return false;
}
}

void FMMDPmxVirtualHipsSettings::CopySettingsAtRuntime(
    const FIKRetargetOpSettingsBase* InSettingsToCopyFrom)
{
    const auto* Other = static_cast<const FMMDPmxVirtualHipsSettings*>(InSettingsToCopyFrom);
    bEnabled = Other->bEnabled;
    LODThreshold = Other->LODThreshold;
    bDebugDraw = Other->bDebugDraw;
    TranslationOffset = Other->TranslationOffset;
}

bool FMMDPmxVirtualHipsOp::Initialize(const FIKRetargetProcessor& Processor,
    const FRetargetSkeleton& SourceSkeleton, const FTargetSkeleton& TargetSkeleton,
    const FIKRetargetOpBase* ParentOp, FIKRigLogger& Log)
{
    bWarnedInvalidPose = false;
    TargetBonesWritten.Reset();
    const int32 TargetPelvisIndex = TargetSkeleton.FindBoneIndexByName(Settings.TargetPelvis);
    bIsInitialized = VirtualHips.Initialize(
        SourceSkeleton.ParentIndices,
        SourceSkeleton.FindBoneIndexByName(Settings.SourceRoot),
        SourceSkeleton.FindBoneIndexByName(Settings.SourceBodyRoot),
        SourceSkeleton.FindBoneIndexByName(Settings.SourceUpperBodyRoot),
        SourceSkeleton.FindBoneIndexByName(Settings.SourceLowerBodyRoot),
        TargetSkeleton.ParentIndices,
        TargetSkeleton.FindBoneIndexByName(Settings.TargetRoot),
        TargetPelvisIndex);

    if (!bIsInitialized)
    {
        Log.LogError(NSLOCTEXT("MMD2Unreal", "VirtualHipsInvalidHierarchy",
            "MMD Virtual Hips requires a PMX root/body root with separate upper/lower body branches and a target pelvis below the target root."));
        return false;
    }

    for (int32 Bone = 0; Bone < TargetSkeleton.ParentIndices.Num(); ++Bone)
    {
        if (IsDescendantOrSelf(TargetSkeleton.ParentIndices, Bone, TargetPelvisIndex))
        {
            TargetBonesWritten.Add(Bone);
        }
    }
    return true;
}

void FMMDPmxVirtualHipsOp::Run(FIKRetargetProcessor& Processor, double DeltaTime,
    const TArray<FTransform>& SourceGlobalPose, TArray<FTransform>& TargetGlobalPose)
{
    if (!bIsInitialized) return;

    const FRetargetSkeleton& SourceSkeleton =
        Processor.GetSkeleton(ERetargetSourceOrTarget::Source);
    const FTargetSkeleton& TargetSkeleton = Processor.GetTargetSkeleton();
    if (!VirtualHips.Evaluate(
        SourceSkeleton.RetargetPoses.GetLocalRetargetPose(),
        TargetSkeleton.RetargetPoses.GetLocalRetargetPose(),
        SourceGlobalPose,
        Settings.TranslationOffset,
        TargetGlobalPose) && !bWarnedInvalidPose)
    {
        UE_LOG(LogMMDVirtualHips, Warning,
            TEXT("MMD Virtual Hips skipped an invalid pose. Require valid PMX body branches, finite normalized transforms, positive uniform scale and non-zero source/target hips height. Input target pose was preserved."));
        bWarnedInvalidPose = true;
    }
}

void FMMDPmxVirtualHipsOp::CollectRetargetedBones(TSet<int32>& OutRetargetedBones) const
{
    for (const int32 BoneIndex : TargetBonesWritten)
    {
        OutRetargetedBones.Add(BoneIndex);
    }
}

void FMMDPmxSpineSpaceSettings::CopySettingsAtRuntime(const FIKRetargetOpSettingsBase* Other)
{
    bEnabled = Other->bEnabled;
    LODThreshold = Other->LODThreshold;
    bDebugDraw = Other->bDebugDraw;
}

bool FMMDPmxSpineSpaceOp::Initialize(const FIKRetargetProcessor& Processor,
    const FRetargetSkeleton& SourceSkeleton, const FTargetSkeleton& TargetSkeleton,
    const FIKRetargetOpBase* ParentOp, FIKRigLogger& Log)
{
    SourceEnd = SourceSkeleton.FindBoneIndexByName(Settings.SourceSpineEnd);
    TargetStart = TargetSkeleton.FindBoneIndexByName(Settings.TargetSpineStart);
    TargetEnd = TargetSkeleton.FindBoneIndexByName(Settings.TargetSpineEnd);
    bIsInitialized = SourceEnd != INDEX_NONE && TargetStart != INDEX_NONE && TargetEnd != INDEX_NONE &&
        IsDescendantOrSelf(TargetSkeleton.ParentIndices, TargetEnd, TargetStart);
    if (!bIsInitialized)
        Log.LogError(NSLOCTEXT("MMD2Unreal", "SpineSpaceInvalidBones", "MMD Spine Space requires valid source and target spine chains."));
    return bIsInitialized;
}

void FMMDPmxSpineSpaceOp::Run(FIKRetargetProcessor& Processor, double DeltaTime,
    const TArray<FTransform>& SourceGlobalPose, TArray<FTransform>& TargetGlobalPose)
{
    if (!bIsInitialized) return;
    const auto& SourceReference = Processor.GetSkeleton(ERetargetSourceOrTarget::Source).RetargetPoses.GetGlobalRetargetPose();
    const FTargetSkeleton& Target = Processor.GetTargetSkeleton();
    const auto& TargetReference = Target.RetargetPoses.GetGlobalRetargetPose();
    if (!SourceGlobalPose.IsValidIndex(SourceEnd) || !SourceReference.IsValidIndex(SourceEnd) ||
        !TargetGlobalPose.IsValidIndex(TargetEnd) || !TargetReference.IsValidIndex(TargetEnd) ||
        !TargetGlobalPose.IsValidIndex(TargetStart)) return;

    // Use the observed end-of-spine error, not an unconditional inverse pelvis
    // rotation. Common root turns already present in both branches cancel here.
    const FQuat DesiredChest = (SourceGlobalPose[SourceEnd].GetRotation() *
        SourceReference[SourceEnd].GetRotation().Inverse() * TargetReference[TargetEnd].GetRotation()).GetNormalized();
    const FQuat Correction = (DesiredChest * TargetGlobalPose[TargetEnd].GetRotation().Inverse()).GetNormalized();
    if (Correction.ContainsNaN()) return;
    FTransform Spine = TargetGlobalPose[TargetStart];
    Spine.SetRotation((Correction * Spine.GetRotation()).GetNormalized());
    // Preserve FK spine shape and all upper-body local transforms/segment lengths.
    // Legs remain under the virtual pelvis; only the spine subtree changes space.
    Target.SetGlobalTransformAndUpdateChildren(TargetStart, Spine, TargetGlobalPose);
}
