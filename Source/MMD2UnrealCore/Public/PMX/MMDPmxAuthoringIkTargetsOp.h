#pragma once

#include "Retargeter/IKRetargetOps.h"
#include "Retargeter/IKRetargetProcessor.h"
#include "Retargeter/RetargetOps/IKChainsOp.h"
#include "Rig/IKRigDefinition.h"
#include "MMDPmxAuthoringIkTargetsOp.generated.h"

struct FIKRetargetPelvisMotionOp;

// UE5.8 keeps FIKChainRetargeter implementation symbols private to IKRig.dll.
// Keep the small goal-retargeting adapter local to this module instead of
// relying on non-exported engine symbols.
struct FMMDPmxAuthoringIkChainRetargeter
{
    bool Initialize(
        const FResolvedBoneChain& InSourceBoneChain,
        const FResolvedBoneChain& InTargetBoneChain,
        const FRetargetIKChainSettings& InSettings,
        FIKRigLogger& InLog);

    const FTransform& GenerateGoalTransform(
        const FIKRetargetPelvisMotionOp* InPelvisMotionOp,
        const TArray<FTransform>& InSourceGlobalPose,
        const TArray<FTransform>& InTargetGlobalPose,
        const FRetargetSkeleton& InSourceSkeleton,
        const FRetargetSkeleton& InTargetSkeleton);

private:
    FQuat CalculateGoalRotation(const TArray<FTransform>& InSourceGlobalPose) const;
    FVector CalculateGoalPosition(
        const FIKRetargetPelvisMotionOp* InPelvisMotionOp,
        const TArray<FTransform>& InSourceGlobalPose,
        const TArray<FTransform>& InTargetGlobalPose,
        const FRetargetSkeleton& InSourceSkeleton,
        const FRetargetSkeleton& InTargetSkeleton) const;

    FTransform GoalOutput;
    const FResolvedBoneChain* SourceBoneChain = nullptr;
    const FResolvedBoneChain* TargetBoneChain = nullptr;
    const FRetargetIKChainSettings* Settings = nullptr;
    double InvInitialLengthSource = 1.0;
    double InitialTargetChainLength = 1.0;
    FVector SourceStartReference = FVector::ZeroVector;
    FVector TargetStartReference = FVector::ZeroVector;
};

USTRUCT(BlueprintType)
struct MMD2UNREALCORE_API FMMDPmxAuthoringIkTargetBinding
{
    GENERATED_BODY()

    UPROPERTY(EditAnywhere, Category = Setup, meta = (ReinitializeOnEdit, NotOverrideable))
    FName TargetChainName;

    // Target-side chain used as the positional anchor. Foot uses the leg chain
    // itself; Toe also anchors at the corresponding leg chain so a one-bone Toe
    // chain can still resolve through the current FK chain mapping.
    UPROPERTY(EditAnywhere, Category = Setup, meta = (ReinitializeOnEdit, NotOverrideable))
    FName AnchorTargetChainName;

    UPROPERTY(EditAnywhere, Category = Setup, meta = (ReinitializeOnEdit, NotOverrideable))
    FName TargetEffector;

    UPROPERTY(EditAnywhere, Category = Setup, meta = (ReinitializeOnEdit, NotOverrideable))
    FName TargetController;

    // Foot bindings only: PMX deform joints and the one-sided knee limit.
    UPROPERTY(EditAnywhere, Category = Setup, meta = (ReinitializeOnEdit, NotOverrideable))
    FName TargetKnee;

    UPROPERTY(EditAnywhere, Category = Setup, meta = (ReinitializeOnEdit, NotOverrideable))
    FName TargetFoot;

    UPROPERTY(EditAnywhere, Category = Setup, meta = (ReinitializeOnEdit, NotOverrideable))
    FVector KneeBendAxisLocal = FVector::ZeroVector;
};

USTRUCT(BlueprintType, meta = (DisplayName = "MMD Authoring IK Targets Settings"))
struct MMD2UNREALCORE_API FMMDPmxAuthoringIkTargetsSettings : public FIKRetargetOpSettingsBase
{
    GENERATED_BODY()

    virtual void CopySettingsAtRuntime(const FIKRetargetOpSettingsBase* InSettingsToCopyFrom) override;

    UPROPERTY(EditAnywhere, Category = Setup, meta = (ReinitializeOnEdit, NotOverrideable))
    TArray<FMMDPmxAuthoringIkTargetBinding> Targets;

    // An FK starting-pose hint for near-straight PMX knees. The foot IK goal
    // and foot rotation are authored independently and are not filtered.
    UPROPERTY(EditAnywhere, Category = "Leg Prebend")
    bool bEnableKneePrebend = false;
};

/**
 * Humanoid -> PMX authoring adapter for MMD foot/toe IK controls.
 *
 * Bindings store only target-side semantic information. During Initialize the
 * op reads the current FK Chains operation and its FRetargetChainMapping, then
 * resolves source chain names and bones from the currently assigned source IKR.
 * This allows the same generated PMX RTG to accept Manny or another humanoid
 * source rig without serializing Manny bone names into this op. PMX CCD remains
 * exclusively in ABP_Post.
 */
USTRUCT(BlueprintType, meta = (DisplayName = "MMD Authoring IK Targets"))
struct MMD2UNREALCORE_API FMMDPmxAuthoringIkTargetsOp : public FIKRetargetOpBase
{
    GENERATED_BODY()

    virtual bool Initialize(const FIKRetargetProcessor& Processor,
        const FRetargetSkeleton& SourceSkeleton, const FTargetSkeleton& TargetSkeleton,
        const FIKRetargetOpBase* ParentOp, FIKRigLogger& Log) override;
    virtual void Run(FIKRetargetProcessor& Processor, double DeltaTime,
        const TArray<FTransform>& SourceGlobalPose, TArray<FTransform>& TargetGlobalPose) override;
    virtual void CollectRetargetedBones(TSet<int32>& OutRetargetedBones) const override;
    virtual FIKRetargetOpSettingsBase* GetSettings() override { return &Settings; }
    virtual const UScriptStruct* GetSettingsType() const override
    {
        return FMMDPmxAuthoringIkTargetsSettings::StaticStruct();
    }
    virtual const UScriptStruct* GetType() const override { return StaticStruct(); }

    UPROPERTY()
    FMMDPmxAuthoringIkTargetsSettings Settings;

private:
    struct FCachedTarget
    {
        int32 TargetController = INDEX_NONE;
        int32 TargetEffector = INDEX_NONE;
        int32 Hip = INDEX_NONE;
        int32 Knee = INDEX_NONE;
        int32 Foot = INDEX_NONE;
        FVector KneeBendAxisLocal = FVector::ZeroVector;
        TArray<int32> KneeBranch;
        TArray<FTransform> ScratchLocals;
        TArray<FTransform> ScratchGlobals;
        FTransform TargetEffectorReference = FTransform::Identity;
        FTransform TargetControllerReference = FTransform::Identity;
    };

    TArray<FResolvedBoneChain> SourceChains;
    TArray<FResolvedBoneChain> TargetChains;
    TArray<FRetargetIKChainSettings> ChainSettings;
    TArray<FMMDPmxAuthoringIkChainRetargeter> ChainRetargeters;
    TArray<FCachedTarget> CachedTargets;
    TArray<FVector> ScratchLocations;
    // Full effector goal per binding, kept so a follower can be re-anchored
    // before any controller position is derived.
    TArray<FTransform> ScratchGoals;
    // Toe bindings follow the effector of their leg binding. A PMX toe IK has
    // a single link (the ankle), so its goal is only a foot-aim direction.
    // INDEX_NONE means the binding keeps its own retargeted goal.
    TArray<int32> FollowerFootIndex;
    TArray<int32> TargetBonesWritten;
    bool bWarnedInvalidPose = false;

    void ApplyKneePrebend(const FTargetSkeleton& Skeleton,
        FCachedTarget& Target, TArray<FTransform>& TargetGlobalPose);
};
