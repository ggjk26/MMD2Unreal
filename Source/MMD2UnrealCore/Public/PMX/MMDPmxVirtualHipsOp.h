#pragma once

#include "Evaluation/MMDVirtualHips.h"
#include "Retargeter/IKRetargetOps.h"
#include "MMDPmxVirtualHipsOp.generated.h"

USTRUCT(BlueprintType, meta = (DisplayName = "MMD Virtual Hips Settings"))
struct MMD2UNREALCORE_API FMMDPmxVirtualHipsSettings : public FIKRetargetOpSettingsBase
{
    GENERATED_BODY()

    virtual void CopySettingsAtRuntime(const FIKRetargetOpSettingsBase* InSettingsToCopyFrom) override;

    UPROPERTY(EditAnywhere, Category = Setup, meta = (ReinitializeOnEdit, NotOverrideable))
    FName SourceRoot;

    UPROPERTY(EditAnywhere, Category = Setup, meta = (ReinitializeOnEdit, NotOverrideable))
    FName SourceBodyRoot;

    UPROPERTY(EditAnywhere, Category = Setup, meta = (ReinitializeOnEdit, NotOverrideable))
    FName SourceUpperBodyRoot;

    UPROPERTY(EditAnywhere, Category = Setup, meta = (ReinitializeOnEdit, NotOverrideable))
    FName SourceLowerBodyRoot;

    UPROPERTY(EditAnywhere, Category = Setup, meta = (ReinitializeOnEdit, NotOverrideable))
    FName TargetRoot = TEXT("root");

    UPROPERTY(EditAnywhere, Category = Setup, meta = (ReinitializeOnEdit, NotOverrideable))
    FName TargetPelvis = TEXT("pelvis");

    UPROPERTY(EditAnywhere, Category = Settings, meta = (Units = "cm"))
    FVector TranslationOffset = FVector::ZeroVector;
};

/**
 * PMX -> humanoid source adapter. Synthesizes the missing common hips parent
 * from MMD Center/Groove translation plus LowerBody rotation, then drives the
 * real target pelvis before FK. No source or target skeleton mutation.
 */
USTRUCT(BlueprintType, meta = (DisplayName = "MMD Virtual Hips"))
struct MMD2UNREALCORE_API FMMDPmxVirtualHipsOp : public FIKRetargetOpBase
{
    GENERATED_BODY()

    virtual bool Initialize(const FIKRetargetProcessor& Processor,
        const FRetargetSkeleton& SourceSkeleton, const FTargetSkeleton& TargetSkeleton,
        const FIKRetargetOpBase* ParentOp, FIKRigLogger& Log) override;
    virtual void Run(FIKRetargetProcessor& Processor, double DeltaTime,
        const TArray<FTransform>& SourceGlobalPose, TArray<FTransform>& TargetGlobalPose) override;
    virtual void CollectRetargetedBones(TSet<int32>& OutRetargetedBones) const override;
    virtual FIKRetargetOpSettingsBase* GetSettings() override { return &Settings; }
    virtual const UScriptStruct* GetSettingsType() const override { return FMMDPmxVirtualHipsSettings::StaticStruct(); }
    virtual const UScriptStruct* GetType() const override { return StaticStruct(); }

    UPROPERTY()
    FMMDPmxVirtualHipsSettings Settings;

private:
    MMD::FMMDVirtualHips VirtualHips;
    TArray<int32> TargetBonesWritten;
    bool bWarnedInvalidPose = false;
};

USTRUCT(BlueprintType)
struct MMD2UNREALCORE_API FMMDPmxSpineSpaceSettings : public FIKRetargetOpSettingsBase
{
    GENERATED_BODY()
    virtual void CopySettingsAtRuntime(const FIKRetargetOpSettingsBase* Other) override;

    UPROPERTY(EditAnywhere, Category = Setup, meta = (ReinitializeOnEdit, NotOverrideable))
    FName SourceSpineEnd;
    UPROPERTY(EditAnywhere, Category = Setup, meta = (ReinitializeOnEdit, NotOverrideable))
    FName TargetSpineStart;
    UPROPERTY(EditAnywhere, Category = Setup, meta = (ReinitializeOnEdit, NotOverrideable))
    FName TargetSpineEnd;
};

/** Reconcile independent PMX upper-body space after FK has used the virtual pelvis. */
USTRUCT(BlueprintType, meta = (DisplayName = "MMD Spine Space"))
struct MMD2UNREALCORE_API FMMDPmxSpineSpaceOp : public FIKRetargetOpBase
{
    GENERATED_BODY()
    virtual bool Initialize(const FIKRetargetProcessor& Processor,
        const FRetargetSkeleton& SourceSkeleton, const FTargetSkeleton& TargetSkeleton,
        const FIKRetargetOpBase* ParentOp, FIKRigLogger& Log) override;
    virtual void Run(FIKRetargetProcessor& Processor, double DeltaTime,
        const TArray<FTransform>& SourceGlobalPose, TArray<FTransform>& TargetGlobalPose) override;
    virtual FIKRetargetOpSettingsBase* GetSettings() override { return &Settings; }
    virtual const UScriptStruct* GetSettingsType() const override { return FMMDPmxSpineSpaceSettings::StaticStruct(); }
    virtual const UScriptStruct* GetType() const override { return StaticStruct(); }

    UPROPERTY()
    FMMDPmxSpineSpaceSettings Settings;
private:
    int32 SourceEnd = INDEX_NONE;
    int32 TargetStart = INDEX_NONE;
    int32 TargetEnd = INDEX_NONE;
};
