#pragma once

#include "Animation/BoneReference.h"
#include "Retargeter/IKRetargetOps.h"
#include "MMDPmxRetargetLocalFollowOp.generated.h"

USTRUCT(BlueprintType, meta = (DisplayName = "MMD Local Pose Follow Settings"))
struct MMD2UNREALCORE_API FMMDPmxRetargetLocalFollowSettings : public FIKRetargetOpSettingsBase
{
    GENERATED_BODY()

    virtual void CopySettingsAtRuntime(const FIKRetargetOpSettingsBase* InSettingsToCopyFrom) override;

    /** Target bones recomposed from their local retarget pose under the current parent.
     * Use all body descendants before FK; use only unmapped helpers after FK. */
    UPROPERTY(EditAnywhere, Category = Setup, meta = (ReinitializeOnEdit, NotOverrideable))
    TArray<FBoneReference> Bones;
};

/** Composes target local poses in parent-first order for pre-FK body and post-FK helper propagation. */
USTRUCT(BlueprintType, meta = (DisplayName = "MMD Local Pose Follow"))
struct MMD2UNREALCORE_API FMMDPmxRetargetLocalFollowOp : public FIKRetargetOpBase
{
    GENERATED_BODY()

    virtual bool Initialize(const FIKRetargetProcessor& Processor,
        const FRetargetSkeleton& SourceSkeleton, const FTargetSkeleton& TargetSkeleton,
        const FIKRetargetOpBase* ParentOp, FIKRigLogger& Log) override;
    virtual void Run(FIKRetargetProcessor& Processor, double DeltaTime,
        const TArray<FTransform>& SourceGlobalPose, TArray<FTransform>& TargetGlobalPose) override;
    virtual FIKRetargetOpSettingsBase* GetSettings() override { return &Settings; }
    virtual const UScriptStruct* GetSettingsType() const override { return FMMDPmxRetargetLocalFollowSettings::StaticStruct(); }
    virtual const UScriptStruct* GetType() const override { return StaticStruct(); }

    UPROPERTY()
    FMMDPmxRetargetLocalFollowSettings Settings;

private:
    TArray<int32> BoneIndices;
};
