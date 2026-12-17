#include "PMX/MMDPmxSourcePoseBakeOp.h"
#include "Animation/AnimSequence.h"
#include "Retargeter/IKRetargetProcessor.h"

DEFINE_LOG_CATEGORY_STATIC(LogMMDSourcePoseBake, Log, All);

FMMDCreateSourcePoseBake& MMDSourcePoseBakeFactory()
{
    static FMMDCreateSourcePoseBake Factory;
    return Factory;
}

void FMMDPmxSourcePoseBakeSettings::CopySettingsAtRuntime(const FIKRetargetOpSettingsBase* Other)
{
    bEnabled = Other->bEnabled;
    LODThreshold = Other->LODThreshold;
    bDebugDraw = Other->bDebugDraw;
}

bool FMMDPmxSourcePoseBakeOp::Initialize(const FIKRetargetProcessor&, const FRetargetSkeleton&,
    const FTargetSkeleton&, const FIKRetargetOpBase*, FIKRigLogger&)
{
    Bake.Reset();
    bIsInitialized = true;
    return true;
}

#if WITH_EDITOR
void FMMDPmxSourcePoseBakeOp::UpdateFromAnimSequence(UAnimSequence* Sequence, float FrameTime)
{
    // UE 5.8 calls this only for offline batch sampling, never from the live anim graph.
    PendingSequence = Sequence;
    PendingTime = FrameTime;
}
#endif

void FMMDPmxSourcePoseBakeOp::Run(FIKRetargetProcessor& Processor, double DeltaTime,
    const TArray<FTransform>&, TArray<FTransform>& TargetPose)
{
    UAnimSequence* Sequence = PendingSequence.Get();
    PendingSequence.Reset(); // one offline sample cannot leak into a later live frame
    if (!Sequence) return;
    if (!IsInGameThread() || !MMDSourcePoseBakeFactory().IsBound())
    {
        UE_LOG(LogMMDSourcePoseBake, Error, TEXT("ToManny source Post sampling requires the editor bake provider on the game thread."));
        return;
    }
    if (!Bake) Bake = MMDSourcePoseBakeFactory().Execute(Processor);
    TArray<FTransform> EvaluatedPose;
    if (!Bake || !Bake->Evaluate(Processor, *Sequence, PendingTime, DeltaTime, EvaluatedPose) ||
        EvaluatedPose.Num() != TargetPose.Num() || EvaluatedPose.ContainsByPredicate(
            [](const FTransform& Transform) { return Transform.ContainsNaN() || !Transform.IsRotationNormalized(); }))
    {
        UE_LOG(LogMMDSourcePoseBake, Error, TEXT("ToManny source Post sampling failed for %s at %.6f s; no partial pose was committed."), *Sequence->GetPathName(), PendingTime);
        return;
    }
    TargetPose = MoveTemp(EvaluatedPose);
}

void FMMDPmxSourcePoseBakeOp::OnPlaybackReset()
{
    PendingSequence.Reset();
    if (Bake) Bake->ResetPlayback();
}

void FMMDPmxSourcePoseBakeOp::AnimGraphPreUpdateMainThread(USkeletalMeshComponent&, USkeletalMeshComponent&)
{
    PendingSequence.Reset();
    Bake.Reset();
}
