#pragma once

#include "Animation/BoneReference.h"
#include "Retargeter/IKRetargetOps.h"
#include "MMDMannyFingerAnchorOp.generated.h"

USTRUCT(BlueprintType, meta = (DisplayName = "Manny Finger Anchor Settings"))
struct MMD2UNREALCORE_API FMMDMannyFingerAnchorSettings : public FIKRetargetOpSettingsBase
{
    GENERATED_BODY()

    virtual void CopySettingsAtRuntime(const FIKRetargetOpSettingsBase* InSettingsToCopyFrom) override;

    /** Maximum animation delta per joint, measured from the aligned retarget pose. */
    UPROPERTY(EditAnywhere, Category = Settings, meta = (ClampMin = "0.0", ClampMax = "180.0", Units = "deg"))
    float MaxJointRotationDegrees = 120.0f;

    /** Unmapped structural bones between hand and the first animated finger bone.
     * They are rebuilt entirely from the current target retarget pose. */
    UPROPERTY(EditAnywhere, Category = Setup, meta = (ReinitializeOnEdit, NotOverrideable))
    TArray<FBoneReference> StructuralBones;

    /** Mapped finger-chain bones. Their translations are recomposed under the
     * current animated parent. Equal-length PMX/Manny chains also transfer the
     * source finger's local rotation delta exactly once per joint. */
    UPROPERTY(EditAnywhere, Category = Setup, meta = (ReinitializeOnEdit, NotOverrideable))
    TArray<FBoneReference> AnimatedFingerBones;
};

/**
 * PMX -> Manny post-FK adapter.
 *
 * UE5.8 FK chains are evaluated as independent chains. When an Arm chain moves
 * hand_l/hand_r, a separate finger chain can retain its chain-root translation
 * in the old target space, especially when unmapped metacarpals sit between the
 * hand and finger_01. This op rebuilds those structural links and finger-bone
 * translations from Manny's target retarget pose.
 *
 * For equal-length PMX/Manny finger chains it also replaces the chain-level FK
 * rotation result with the PMX bone's local-space animation delta applied once
 * to the corresponding Manny retarget-pose joint. This avoids accumulated
 * chain-space rotation producing visibly over-curled fingers.
 */
USTRUCT(BlueprintType, meta = (DisplayName = "Manny Finger Anchor"))
struct MMD2UNREALCORE_API FMMDMannyFingerAnchorOp : public FIKRetargetOpBase
{
    GENERATED_BODY()

    virtual bool Initialize(const FIKRetargetProcessor& Processor,
        const FRetargetSkeleton& SourceSkeleton, const FTargetSkeleton& TargetSkeleton,
        const FIKRetargetOpBase* ParentOp, FIKRigLogger& Log) override;
    virtual void Run(FIKRetargetProcessor& Processor, double DeltaTime,
        const TArray<FTransform>& SourceGlobalPose, TArray<FTransform>& TargetGlobalPose) override;
    virtual FIKRetargetOpSettingsBase* GetSettings() override { return &Settings; }
    virtual const UScriptStruct* GetSettingsType() const override { return FMMDMannyFingerAnchorSettings::StaticStruct(); }
    virtual const UScriptStruct* GetType() const override { return StaticStruct(); }

    UPROPERTY()
    FMMDMannyFingerAnchorSettings Settings;

private:
    struct FResolvedFingerRotationPair
    {
        int32 SourceIndex = INDEX_NONE;
        int32 TargetIndex = INDEX_NONE;
    };

    TArray<int32> StructuralBoneIndices;
    TArray<int32> AnimatedFingerBoneIndices;
    TArray<FResolvedFingerRotationPair> FingerRotationPairs;
};
