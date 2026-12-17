#pragma once

#include "Retargeter/IKRetargetOps.h"
#include "MMDPmxSourcePoseBakeOp.generated.h"

/** Editor implementation owns offline component evaluation. Core never depends on UnrealEd. */
class MMD2UNREALCORE_API IMMDPmxSourcePoseBake
{
public:
    virtual ~IMMDPmxSourcePoseBake() = default;
    virtual bool Evaluate(const FIKRetargetProcessor& Processor, UAnimSequence& Sequence,
        float Time, double DeltaTime, TArray<FTransform>& OutPose) = 0;
    virtual void ResetPlayback() = 0;
};

DECLARE_DELEGATE_RetVal_OneParam(TSharedPtr<IMMDPmxSourcePoseBake>, FMMDCreateSourcePoseBake,
    const FIKRetargetProcessor&);
MMD2UNREALCORE_API FMMDCreateSourcePoseBake& MMDSourcePoseBakeFactory();

USTRUCT(BlueprintType)
struct MMD2UNREALCORE_API FMMDPmxSourcePoseBakeSettings : public FIKRetargetOpSettingsBase
{
    GENERATED_BODY()
    virtual void CopySettingsAtRuntime(const FIKRetargetOpSettingsBase* Other) override;
};

/** Last ToManny op: offline source Post pose -> complete RTG pose. Live evaluation is a no-op. */
USTRUCT(BlueprintType, meta = (DisplayName = "MMD Source Pose Bake"))
struct MMD2UNREALCORE_API FMMDPmxSourcePoseBakeOp : public FIKRetargetOpBase
{
    GENERATED_BODY()
    virtual bool Initialize(const FIKRetargetProcessor&, const FRetargetSkeleton&,
        const FTargetSkeleton&, const FIKRetargetOpBase*, FIKRigLogger&) override;
#if WITH_EDITOR
    virtual void UpdateFromAnimSequence(UAnimSequence* Sequence, float FrameTime) override;
#endif
    virtual void Run(FIKRetargetProcessor& Processor, double DeltaTime,
        const TArray<FTransform>& SourcePose, TArray<FTransform>& TargetPose) override;
    virtual void OnPlaybackReset() override;
    virtual void AnimGraphPreUpdateMainThread(USkeletalMeshComponent&, USkeletalMeshComponent&) override;
    virtual FIKRetargetOpSettingsBase* GetSettings() override { return &Settings; }
    virtual const UScriptStruct* GetSettingsType() const override { return FMMDPmxSourcePoseBakeSettings::StaticStruct(); }
    virtual const UScriptStruct* GetType() const override { return StaticStruct(); }

    UPROPERTY()
    FMMDPmxSourcePoseBakeSettings Settings;
private:
    TSharedPtr<IMMDPmxSourcePoseBake> Bake;
    TWeakObjectPtr<UAnimSequence> PendingSequence;
    float PendingTime = 0.f;
};
