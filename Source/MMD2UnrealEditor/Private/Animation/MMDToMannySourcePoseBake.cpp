#include "Animation/MMDToMannySourcePoseBake.h"

#include "Animation/AnimSequence.h"
#include "Animation/AnimSingleNodeInstance.h"
#include "Animation/AnimSingleNodeInstanceProxy.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/SkeletalMesh.h"
#include "PMX/MMDPmxSourcePoseBakeOp.h"
#include "PreviewScene.h"
#include "Retargeter/IKRetargeter.h"
#include "Retargeter/IKRetargetProcessor.h"
#include "UObject/StrongObjectPtr.h"

namespace
{
struct FSourcePoseProxy : FAnimSingleNodeInstanceProxy
{
    explicit FSourcePoseProxy(UAnimInstance* Instance) : FAnimSingleNodeInstanceProxy(Instance)
    {
        bIgnoreRootLock = true;
        bCanProcessAdditiveAnimations = true;
    }
};

class FSourcePoseBake final : public IMMDPmxSourcePoseBake
{
public:
    explicit FSourcePoseBake(const FIKRetargetProcessor& Original)
        : Scene(FPreviewScene::ConstructionValues().SetCreatePhysicsScene(false)),
          Source(NewObject<USkeletalMeshComponent>()),
          Retargeter(const_cast<UIKRetargeter*>(Original.GetRetargetAsset()))
    {
        // Disable this adapter only in the private processor, never on the source asset.
        FMMDPmxSourcePoseBakeSettings DisabledAdapter;
        DisabledAdapter.bEnabled = false;
        FRetargetProfile InitProfile;
        InitProfile.RetargetOpProfiles.Emplace(NAME_None, FMMDPmxSourcePoseBakeSettings::StaticStruct(), &DisabledAdapter);
        FRetargetInitParameters Init;
        Init.SourceSkeletalMesh = Original.GetSkeleton(ERetargetSourceOrTarget::Source).SkeletalMesh;
        Init.TargetSkeletalMesh = Original.GetSkeleton(ERetargetSourceOrTarget::Target).SkeletalMesh;
        Init.RetargeterAsset = Retargeter.Get();
        Init.CustomProfile = &InitProfile;
        Processor.Initialize(Init);
        Source->SetSkeletalMesh(const_cast<USkeletalMesh*>(Init.SourceSkeletalMesh));
        Source->SetAnimInstanceClass(UMMDToMannySourcePoseInstance::StaticClass());
        Source->SetForcedLOD(1);
        Source->bEnableUpdateRateOptimizations = false;
        Scene.AddComponent(Source.Get(), FTransform::Identity);
    }

    virtual ~FSourcePoseBake() override
    {
        Scene.RemoveComponent(Source.Get());
        Source->DestroyComponent();
    }

    virtual void ResetPlayback() override
    {
        Processor.OnPlaybackReset();
    }

    virtual bool Evaluate(const FIKRetargetProcessor& Original, UAnimSequence& Sequence,
        float Time, double DeltaTime, TArray<FTransform>& OutPose) override
    {
        UAnimSingleNodeInstance* Player = Source->GetSingleNodeInstance();
        if (!Processor.IsInitialized() || !Player || !Source->GetSkeletalMeshAsset() || !Sequence.GetSkeleton() ||
            Sequence.GetSkeleton() != Source->GetSkeletalMeshAsset()->GetSkeleton() ||
            !FMath::IsFinite(Time) || Time < 0.f || Time > Sequence.GetPlayLength() + KINDA_SMALL_NUMBER)
            return false;
        if (Player->GetCurrentAsset() != &Sequence)
        {
            Source->SetAnimation(&Sequence);
            Source->GetSingleNodeInstance()->SetPlaying(false);
            ResetPlayback();
        }
        Source->SetPosition(Time, false);
        // PMX constraints run at the exact sample time. A zero delta avoids introducing
        // nondeterministic cloth/physics simulation into source humanoid motion.
        Source->TickAnimation(0.f, false);
        Source->RefreshBoneTransforms();
        TArray<FTransform> Pose = Source->GetComponentSpaceTransforms();
        if (Pose.Num() != Original.GetSkeleton(ERetargetSourceOrTarget::Source).BoneNames.Num()) return false;
        for (FTransform& Transform : Pose) Transform.SetScale3D(FVector::OneVector);

        // Forward the primary processor's already-applied settings, including bound overrides,
        // to the private pass. Do not silently fall back to asset-default FK/IK settings.
        FRetargetProfile Profile;
        FMMDPmxSourcePoseBakeSettings DisabledAdapter;
        DisabledAdapter.bEnabled = false;
        Profile.RetargetOpProfiles.Emplace(NAME_None, FMMDPmxSourcePoseBakeSettings::StaticStruct(), &DisabledAdapter);
        for (const FInstancedStruct& Struct : Original.GetRetargetOps())
        {
            const FIKRetargetOpBase& Op = Struct.Get<FIKRetargetOpBase>();
            if (Op.GetType() != FMMDPmxSourcePoseBakeOp::StaticStruct())
                Profile.RetargetOpProfiles.Emplace(Op.GetName(), Op.GetSettingsType(), Op.GetSettingsConst());
        }
        Profile.SourceRetargetPoseName = Original.GetSkeleton(ERetargetSourceOrTarget::Source).RetargetPoses.CurrentRetargetPoseName;
        Profile.TargetRetargetPoseName = Original.GetSkeleton(ERetargetSourceOrTarget::Target).RetargetPoses.CurrentRetargetPoseName;
        Profile.bForceAllIKOff = Original.IsIKForcedOff();
        Processor.ApplySourceScaleToPose(Pose);
        Processor.UpdateOpsFromAnimSequence(&Sequence, Time);
        FRetargetRunParameters Run;
        Run.SourceGlobalPose = &Pose;
        Run.Profile = &Profile;
        Run.DeltaTime = DeltaTime;
        OutPose = Processor.RunRetargeter(Run);
        return true;
    }

private:
    FPreviewScene Scene;
    TStrongObjectPtr<USkeletalMeshComponent> Source;
    TStrongObjectPtr<UIKRetargeter> Retargeter;
    FIKRetargetProcessor Processor;
};
}

FAnimInstanceProxy* UMMDToMannySourcePoseInstance::CreateAnimInstanceProxy()
{
    return new FSourcePoseProxy(this);
}

void MMDToMannySourcePoseBake::Startup()
{
    MMDSourcePoseBakeFactory().BindLambda([](const FIKRetargetProcessor& Processor) -> TSharedPtr<IMMDPmxSourcePoseBake>
    {
        return MakeShared<FSourcePoseBake>(Processor);
    });
}

void MMDToMannySourcePoseBake::Shutdown()
{
    MMDSourcePoseBakeFactory().Unbind();
}
