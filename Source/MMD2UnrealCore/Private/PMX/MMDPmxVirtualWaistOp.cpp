#include "PMX/MMDPmxVirtualWaistOp.h"

#include "IKRigLogger.h"
#include "Retargeter/IKRetargetProcessor.h"

DEFINE_LOG_CATEGORY_STATIC(LogMMDVirtualWaist, Log, All);

void FMMDPmxVirtualWaistSettings::CopySettingsAtRuntime(
    const FIKRetargetOpSettingsBase* InSettingsToCopyFrom)
{
    const auto* Other = static_cast<const FMMDPmxVirtualWaistSettings*>(InSettingsToCopyFrom);
    bEnabled = Other->bEnabled;
    LODThreshold = Other->LODThreshold;
    bDebugDraw = Other->bDebugDraw;
    PivotOffset = Other->PivotOffset;
    // Body root references require reinitialization of Waist; do not copy them here.
}

bool FMMDPmxVirtualWaistOp::Initialize(const FIKRetargetProcessor& Processor,
    const FRetargetSkeleton& SourceSkeleton, const FTargetSkeleton& TargetSkeleton,
    const FIKRetargetOpBase* ParentOp, FIKRigLogger& Log)
{
    bWarnedInvalidPose = false;
    bIsInitialized = Waist.Initialize(TargetSkeleton.ParentIndices,
        TargetSkeleton.FindBoneIndexByName(Settings.BodyRoot.BoneName),
        TargetSkeleton.FindBoneIndexByName(Settings.UpperBodyRoot.BoneName),
        TargetSkeleton.FindBoneIndexByName(Settings.LowerBodyRoot.BoneName));
    if (!bIsInitialized)
    {
        Log.LogError(NSLOCTEXT("MMD2Unreal", "VirtualWaistInvalidHierarchy",
            "MMD Virtual Waist requires separate upper/lower body branches below the real body root."));
    }
    return bIsInitialized;
}

void FMMDPmxVirtualWaistOp::Run(FIKRetargetProcessor& Processor, double DeltaTime,
    const TArray<FTransform>& SourceGlobalPose, TArray<FTransform>& TargetGlobalPose)
{
    if (!bIsInitialized) return;
    if (!Waist.Evaluate(Processor.GetTargetSkeleton().RetargetPoses.GetLocalRetargetPose(),
        Settings.PivotOffset, TargetGlobalPose) && !bWarnedInvalidPose)
    {
        UE_LOG(LogMMDVirtualWaist, Warning,
            TEXT("MMD Virtual Waist skipped an invalid pose. Require matching bone counts, finite normalized transforms and positive uniform scale. Input pose was preserved."));
        bWarnedInvalidPose = true;
    }
}
