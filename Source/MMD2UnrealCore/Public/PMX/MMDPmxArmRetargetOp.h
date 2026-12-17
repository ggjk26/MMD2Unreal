#pragma once

#include "Retargeter/IKRetargetOps.h"
#include "MMDPmxArmRetargetOp.generated.h"

USTRUCT(BlueprintType)
struct MMD2UNREALCORE_API FMMDPmxArmRetargetSettings : public FIKRetargetOpSettingsBase
{
    GENERATED_BODY()
    virtual void CopySettingsAtRuntime(const FIKRetargetOpSettingsBase* Other) override;

    /** Chest, left upper arm/elbow/wrist, right upper arm/elbow/wrist. */
    UPROPERTY(EditAnywhere, Category = Setup, meta = (ReinitializeOnEdit, NotOverrideable))
    TArray<FName> SourceBones;
    UPROPERTY(EditAnywhere, Category = Setup, meta = (ReinitializeOnEdit, NotOverrideable))
    TArray<FName> TargetBones;

    /** Optional left/right index and pinky bases, used to preserve palm-sized gaps. */
    UPROPERTY(EditAnywhere, Category = Setup, meta = (ReinitializeOnEdit, NotOverrideable))
    TArray<FName> SourcePalmBones;
    UPROPERTY(EditAnywhere, Category = Setup, meta = (ReinitializeOnEdit, NotOverrideable))
    TArray<FName> TargetPalmBones;

    /** Preserve nearby wrists as a pair; 0 disables the contact adjustment. */
    UPROPERTY(EditAnywhere, Category = Settings, meta = (ClampMin = "0.0", ClampMax = "1.0"))
    float HandContactAlpha = 1.0f;
};

/** Manny -> PMX only. Anatomical arms precede the model's own Post ABP constraints. */
USTRUCT(BlueprintType, meta = (DisplayName = "MMD Anatomical Arms"))
struct MMD2UNREALCORE_API FMMDPmxArmRetargetOp : public FIKRetargetOpBase
{
    GENERATED_BODY()
    virtual bool Initialize(const FIKRetargetProcessor& Processor,
        const FRetargetSkeleton& SourceSkeleton, const FTargetSkeleton& TargetSkeleton,
        const FIKRetargetOpBase* ParentOp, FIKRigLogger& Log) override;
    virtual void Run(FIKRetargetProcessor& Processor, double DeltaTime,
        const TArray<FTransform>& SourceGlobalPose, TArray<FTransform>& TargetGlobalPose) override;
    virtual FIKRetargetOpSettingsBase* GetSettings() override { return &Settings; }
    virtual const UScriptStruct* GetSettingsType() const override { return FMMDPmxArmRetargetSettings::StaticStruct(); }
    virtual const UScriptStruct* GetType() const override { return StaticStruct(); }
    UPROPERTY()
    FMMDPmxArmRetargetSettings Settings;
private:
    TArray<int32> Source, Target;
    TArray<int32> SourcePalm, TargetPalm;
    TArray<int32> ArmBranches[2];
    TArray<int32> HandBranches[2];
};
