#pragma once

#include "Animation/BoneReference.h"
#include "Evaluation/MMDVirtualWaist.h"
#include "Retargeter/IKRetargetOps.h"
#include "MMDPmxVirtualWaistOp.generated.h"

USTRUCT(BlueprintType, meta = (DisplayName = "MMD Virtual Waist Settings"))
struct MMD2UNREALCORE_API FMMDPmxVirtualWaistSettings : public FIKRetargetOpSettingsBase
{
    GENERATED_BODY()

    virtual void CopySettingsAtRuntime(const FIKRetargetOpSettingsBase* InSettingsToCopyFrom) override;

    /** Real target body root written by Pelvis Motion, usually Center. */
    UPROPERTY(EditAnywhere, Category = Setup, meta = (ReinitializeOnEdit, NotOverrideable))
    FBoneReference BodyRoot;

    UPROPERTY(EditAnywhere, Category = Setup, meta = (ReinitializeOnEdit, NotOverrideable))
    FBoneReference UpperBodyRoot;

    UPROPERTY(EditAnywhere, Category = Setup, meta = (ReinitializeOnEdit, NotOverrideable))
    FBoneReference LowerBodyRoot;

    /** Optional adjustment to the computed waist pivot in target component space. */
    UPROPERTY(EditAnywhere, Category = Settings, meta = (Units = "cm"))
    FVector PivotOffset = FVector::ZeroVector;
};

/** Virtual upper/lower-body parent between Pelvis Motion and FK. No skeleton mutation. */
USTRUCT(BlueprintType, meta = (DisplayName = "MMD Virtual Waist"))
struct MMD2UNREALCORE_API FMMDPmxVirtualWaistOp : public FIKRetargetOpBase
{
    GENERATED_BODY()

    virtual bool Initialize(const FIKRetargetProcessor& Processor,
        const FRetargetSkeleton& SourceSkeleton, const FTargetSkeleton& TargetSkeleton,
        const FIKRetargetOpBase* ParentOp, FIKRigLogger& Log) override;
    virtual void Run(FIKRetargetProcessor& Processor, double DeltaTime,
        const TArray<FTransform>& SourceGlobalPose, TArray<FTransform>& TargetGlobalPose) override;
    virtual FIKRetargetOpSettingsBase* GetSettings() override { return &Settings; }
    virtual const UScriptStruct* GetSettingsType() const override { return FMMDPmxVirtualWaistSettings::StaticStruct(); }
    virtual const UScriptStruct* GetType() const override { return StaticStruct(); }

    UPROPERTY()
    FMMDPmxVirtualWaistSettings Settings;

private:
    MMD::FMMDVirtualWaist Waist;
    bool bWarnedInvalidPose = false;
};
