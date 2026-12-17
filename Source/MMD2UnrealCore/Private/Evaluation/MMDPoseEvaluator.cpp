#include "Evaluation/MMDPoseEvaluator.h"

#include "Math/MMDBezier.h"

namespace
{
using namespace MMD;

double KeyAlpha(const FMMDBezierCurve& Curve, double Frame, uint32 PreviousFrame, uint32 NextFrame)
{
    if (NextFrame <= PreviousFrame) return 1.0;
    return FMMDBezier::Evaluate(Curve, (Frame - PreviousFrame) / static_cast<double>(NextFrame - PreviousFrame));
}

FQuat ToDoubleQuat(const FQuat4f& Value)
{
    FQuat Result(Value.X, Value.Y, Value.Z, Value.W);
    Result.Normalize();
    return Result;
}

FVector3f QuaternionToXyzEuler(const FQuat& Q)
{
    const double SinXCosY = 2.0 * (Q.W * Q.X + Q.Y * Q.Z);
    const double CosXCosY = 1.0 - 2.0 * (Q.X * Q.X + Q.Y * Q.Y);
    const double SinY = 2.0 * (Q.W * Q.Y - Q.Z * Q.X);
    const double SinZCosY = 2.0 * (Q.W * Q.Z + Q.X * Q.Y);
    const double CosZCosY = 1.0 - 2.0 * (Q.Y * Q.Y + Q.Z * Q.Z);
    return FVector3f(
        FMath::Atan2(SinXCosY, CosXCosY),
        FMath::Abs(SinY) >= 1.0 ? FMath::CopySign(UE_HALF_PI, SinY) : FMath::Asin(SinY),
        FMath::Atan2(SinZCosY, CosZCosY));
}

FQuat XyzEulerToQuaternion(const FVector3f& Euler)
{
    const FQuat X(FVector::XAxisVector, Euler.X);
    const FQuat Y(FVector::YAxisVector, Euler.Y);
    const FQuat Z(FVector::ZAxisVector, Euler.Z);
    return (Z * Y * X).GetNormalized();
}

FQuat ApplyFixedAxis(const FQuat& Rotation, const FVector3f& FixedAxis)
{
    FVector Axis;
    double Angle = 0.0;
    Rotation.ToAxisAndAngle(Axis, Angle);
    const FVector Fixed(FixedAxis);
    if (Fixed.IsNearlyZero()) return Rotation;
    return FQuat(Fixed.GetSafeNormal(), FVector::DotProduct(Axis, Fixed) < 0.0 ? -Angle : Angle).GetNormalized();
}
}

MMD::FMMDPoseEvaluator::FMMDPoseEvaluator(const FMMDNormalizedSkeleton& InSkeleton, const FMMDVmdMotion& InMotion,
    FMMDCoordinateSettings InCoordinateSettings, EMMDIkOverrideMode InLegIkMode, EMMDIkOverrideMode InHandIkMode)
    : Skeleton(InSkeleton)
    , IkKeys(InMotion.IkKeys)
    , Converter(InCoordinateSettings)
    , LegIkMode(InLegIkMode)
    , HandIkMode(InHandIkMode)
{
    TMap<FString, TArray<FMMDVmdBoneKey>> SourceTracks;
    for (const FMMDVmdBoneKey& Key : InMotion.BoneKeys)
    {
        SourceTracks.FindOrAdd(Key.BoneNameJP).Add(Key);
    }

    for (auto& Pair : SourceTracks)
    {
        int32 BoneIndex = Skeleton.FindBySourceName(Pair.Key);
        // Models without a PMX 全ての親 receive a normalized root. VMDs
        // still commonly animate that controller, so map it to the generated
        // root instead of dropping its root-motion track as unmatched.
        if (BoneIndex == INDEX_NONE && Skeleton.bGeneratedRoot &&
            (Pair.Key == TEXT("全ての親") || Pair.Key.Equals(TEXT("root"), ESearchCase::IgnoreCase)))
        {
            BoneIndex = 0;
        }
        if (BoneIndex == INDEX_NONE)
        {
            ++Stats.UnmatchedBoneTracks;
            continue;
        }
        Pair.Value.Sort([](const FMMDVmdBoneKey& A, const FMMDVmdBoneKey& B)
        {
            return A.FrameNumber != B.FrameNumber ? A.FrameNumber < B.FrameNumber : A.SourceOrder < B.SourceOrder;
        });
        for (int32 Index = Pair.Value.Num() - 2; Index >= 0; --Index)
        {
            if (Pair.Value[Index].FrameNumber == Pair.Value[Index + 1].FrameNumber) Pair.Value.RemoveAt(Index);
        }
        BoneTracks.FindOrAdd(BoneIndex).Keys = MoveTemp(Pair.Value);
        ++Stats.MatchedBoneTracks;
    }

    IkKeys.Sort([](const FMMDVmdIkKey& A, const FMMDVmdIkKey& B)
    {
        return A.FrameNumber != B.FrameNumber ? A.FrameNumber < B.FrameNumber : A.SourceOrder < B.SourceOrder;
    });
    for (const FMMDNormalizedBone& Bone : Skeleton.Bones)
    {
        if (EnumHasAnyFlags(Bone.Flags, EPmxBoneFlags::IK) && Bone.IkTargetIndex != INDEX_NONE && !Bone.IkLinks.IsEmpty())
        {
            ++Stats.SolvedIkChains;
            if (IsLegIkName(Bone.SourceNameJP) || (Skeleton.Bones.IsValidIndex(Bone.IkTargetIndex) && IsLegIkName(Skeleton.Bones[Bone.IkTargetIndex].SourceNameJP)))
            {
                Stats.bAutoLegIkDetected |= IsIkChainAutoDetected(Bone);
            }
            if (IsHandIkName(Bone.SourceNameJP) || (Skeleton.Bones.IsValidIndex(Bone.IkTargetIndex) && IsHandIkName(Skeleton.Bones[Bone.IkTargetIndex].SourceNameJP)))
            {
                Stats.bAutoHandIkDetected |= IsIkChainAutoDetected(Bone);
            }
        }
    }
}

void MMD::FMMDPoseEvaluator::EvaluateTrack(int32 BoneIndex, double SourceFrame, FVector3f& OutTranslation, FQuat& OutRotation) const
{
    OutTranslation = FVector3f::ZeroVector;
    OutRotation = FQuat::Identity;
    const FBoneTrack* Track = BoneTracks.Find(BoneIndex);
    if (!Track || Track->Keys.IsEmpty()) return;

    const TArray<FMMDVmdBoneKey>& Keys = Track->Keys;
    int32 Lower = 0;
    int32 Upper = Keys.Num();
    while (Lower < Upper)
    {
        const int32 Middle = Lower + (Upper - Lower) / 2;
        if (static_cast<double>(Keys[Middle].FrameNumber) < SourceFrame) Lower = Middle + 1;
        else Upper = Middle;
    }
    const int32 NextIndex = Lower;
    if (NextIndex <= 0)
    {
        OutTranslation = Keys[0].Translation;
        OutRotation = ToDoubleQuat(Keys[0].Rotation);
        return;
    }
    if (NextIndex >= Keys.Num())
    {
        OutTranslation = Keys.Last().Translation;
        OutRotation = ToDoubleQuat(Keys.Last().Rotation);
        return;
    }

    const FMMDVmdBoneKey& Previous = Keys[NextIndex - 1];
    const FMMDVmdBoneKey& Next = Keys[NextIndex];
    if (SourceFrame >= Next.FrameNumber)
    {
        OutTranslation = Next.Translation;
        OutRotation = ToDoubleQuat(Next.Rotation);
        return;
    }

    OutTranslation.X = FMath::Lerp(Previous.Translation.X, Next.Translation.X,
        KeyAlpha(Next.TranslationX, SourceFrame, Previous.FrameNumber, Next.FrameNumber));
    OutTranslation.Y = FMath::Lerp(Previous.Translation.Y, Next.Translation.Y,
        KeyAlpha(Next.TranslationY, SourceFrame, Previous.FrameNumber, Next.FrameNumber));
    OutTranslation.Z = FMath::Lerp(Previous.Translation.Z, Next.Translation.Z,
        KeyAlpha(Next.TranslationZ, SourceFrame, Previous.FrameNumber, Next.FrameNumber));
    OutRotation = FQuat::Slerp(ToDoubleQuat(Previous.Rotation), ToDoubleQuat(Next.Rotation),
        KeyAlpha(Next.RotationCurve, SourceFrame, Previous.FrameNumber, Next.FrameNumber)).GetNormalized();
}

bool MMD::FMMDPoseEvaluator::IsLegIkName(const FString& Name) const
{
    const FString Lower = Name.ToLower();
    return Name.Contains(TEXT("足")) || Name.Contains(TEXT("ひざ")) || Name.Contains(TEXT("膝")) ||
        Lower.Contains(TEXT("leg")) || Lower.Contains(TEXT("knee")) || Lower.Contains(TEXT("ankle")) || Lower.Contains(TEXT("toe"));
}

bool MMD::FMMDPoseEvaluator::IsHandIkName(const FString& Name) const
{
    const FString Lower = Name.ToLower();
    return Name.Contains(TEXT("腕")) || Name.Contains(TEXT("ひじ")) || Name.Contains(TEXT("肘")) ||
        Name.Contains(TEXT("手")) || Lower.Contains(TEXT("arm")) || Lower.Contains(TEXT("elbow")) ||
        Lower.Contains(TEXT("hand")) || Lower.Contains(TEXT("wrist")) || Lower.Contains(TEXT("finger"));
}

bool MMD::FMMDPoseEvaluator::IsIkChainAutoDetected(const FMMDNormalizedBone& IkBone) const
{
    // Auto is intentionally conservative. A single static IK state at frame
    // zero is common exporter metadata (including NOIK sample files), not
    // proof that this motion wants solver-driven feet/hands. Require a PMX IK
    // controller track and state evidence across at least two VMD frames.
    const int32 ControllerBoneIndex = Skeleton.FindBySourceName(IkBone.SourceNameJP);
    const bool bControllerTrack = ControllerBoneIndex != INDEX_NONE && BoneTracks.Contains(ControllerBoneIndex);
    TSet<uint32> CategoryStateFrames;
    for (const FMMDVmdIkKey& Key : IkKeys)
    {
        for (const FMMDVmdIkState& State : Key.States)
        {
            // State entries toggle one exact PMX controller. Do not let a
            // category-wide "足"/"手" match activate neighboring chains.
            if (State.IkBoneNameJP == IkBone.SourceNameJP)
            {
                CategoryStateFrames.Add(Key.FrameNumber);
            }
        }
    }
    return bControllerTrack && CategoryStateFrames.Num() > 1;
}

bool MMD::FMMDPoseEvaluator::IsIkEnabled(const FMMDNormalizedBone& IkBone, double SourceFrame) const
{
    const bool bLeg = IsLegIkName(IkBone.SourceNameJP) ||
        (Skeleton.Bones.IsValidIndex(IkBone.IkTargetIndex) && IsLegIkName(Skeleton.Bones[IkBone.IkTargetIndex].SourceNameJP));
    const bool bHand = IsHandIkName(IkBone.SourceNameJP) ||
        (Skeleton.Bones.IsValidIndex(IkBone.IkTargetIndex) && IsHandIkName(Skeleton.Bones[IkBone.IkTargetIndex].SourceNameJP));
    // Non-limb PMX IK chains keep legacy enabled behavior; the editor's two
    // explicit overrides only govern leg and hand categories.
    const EMMDIkOverrideMode Override = bLeg ? LegIkMode : (bHand ? HandIkMode : EMMDIkOverrideMode::Enabled);
    if (Override == EMMDIkOverrideMode::Disabled) return false;
    if (Override == EMMDIkOverrideMode::Auto && !IsIkChainAutoDetected(IkBone)) return false;

    bool bEnabled = true;
    for (const FMMDVmdIkKey& Key : IkKeys)
    {
        if (Key.FrameNumber > SourceFrame) break;
        for (const FMMDVmdIkState& State : Key.States)
        {
            if (State.IkBoneNameJP == IkBone.SourceNameJP) bEnabled = State.bEnabled;
        }
    }
    return bEnabled;
}

void MMD::FMMDPoseEvaluator::RecomputeGlobals(FMmdPose& Pose) const
{
    for (int32 Index = 0; Index < Skeleton.Bones.Num(); ++Index)
    {
        const int32 Parent = Skeleton.Bones[Index].ParentIndex;
        if (Parent == INDEX_NONE)
        {
            Pose.GlobalRotations[Index] = Pose.LocalRotations[Index];
            Pose.GlobalPositions[Index] = Pose.LocalTranslations[Index];
        }
        else
        {
            Pose.GlobalRotations[Index] = (Pose.GlobalRotations[Parent] * Pose.LocalRotations[Index]).GetNormalized();
            Pose.GlobalPositions[Index] = Pose.GlobalPositions[Parent] + FVector3f(Pose.GlobalRotations[Parent].RotateVector(FVector(Pose.LocalTranslations[Index])));
        }
    }
}

void MMD::FMMDPoseEvaluator::ApplyDeformation(FMmdPose& Pose, double SourceFrame) const
{
    TArray<int32> Order;
    for (int32 Index = 0; Index < Skeleton.Bones.Num(); ++Index) Order.Add(Index);
    Order.Sort([this](int32 A, int32 B)
    {
        const FMMDNormalizedBone& BoneA = Skeleton.Bones[A];
        const FMMDNormalizedBone& BoneB = Skeleton.Bones[B];
        const bool bAfterPhysicsA = EnumHasAnyFlags(BoneA.Flags, EPmxBoneFlags::TransformAfterPhysics);
        const bool bAfterPhysicsB = EnumHasAnyFlags(BoneB.Flags, EPmxBoneFlags::TransformAfterPhysics);
        if (bAfterPhysicsA != bAfterPhysicsB) return !bAfterPhysicsA;
        return BoneA.TransformLayer != BoneB.TransformLayer ? BoneA.TransformLayer < BoneB.TransformLayer : A < B;
    });

    for (int32 BoneIndex : Order)
    {
        const FMMDNormalizedBone& Bone = Skeleton.Bones[BoneIndex];
        if (Skeleton.Bones.IsValidIndex(Bone.AppendParentIndex))
        {
            const bool bLocal = EnumHasAnyFlags(Bone.Flags, EPmxBoneFlags::AppendLocal);
            const FMMDNormalizedBone& SourceBone = Skeleton.Bones[Bone.AppendParentIndex];
            if (EnumHasAnyFlags(Bone.Flags, EPmxBoneFlags::AppendTranslation))
            {
                const FVector3f Delta =
                    Pose.LocalTranslations[Bone.AppendParentIndex] - SourceBone.RefLocalTranslation;
                const int32 SourceParent = SourceBone.ParentIndex;
                const int32 TargetParent = Bone.ParentIndex;
                const FVector WorldDelta = Skeleton.Bones.IsValidIndex(SourceParent)
                    ? Pose.GlobalRotations[SourceParent].RotateVector(FVector(Delta))
                    : FVector(Delta);
                Pose.LocalTranslations[BoneIndex] += bLocal || TargetParent == INDEX_NONE
                    ? Delta * Bone.AppendRatio
                    : FVector3f(Pose.GlobalRotations[TargetParent].UnrotateVector(
                        WorldDelta) * Bone.AppendRatio);
            }
            if (EnumHasAnyFlags(Bone.Flags, EPmxBoneFlags::AppendRotation))
            {
                const FQuat SourceLocalRotation =
                    Pose.LocalRotations[Bone.AppendParentIndex];
                const int32 SourceParent = SourceBone.ParentIndex;
                const int32 TargetParent = Bone.ParentIndex;
                const FQuat SourceParentRotation = Skeleton.Bones.IsValidIndex(SourceParent)
                    ? Pose.GlobalRotations[SourceParent] : FQuat::Identity;
                const FQuat TargetParentRotation = Skeleton.Bones.IsValidIndex(TargetParent)
                    ? Pose.GlobalRotations[TargetParent] : FQuat::Identity;
                const FQuat ComponentRotation = (SourceParentRotation *
                    SourceLocalRotation * SourceParentRotation.Inverse()).GetNormalized();
                const FQuat SourceRotation = bLocal
                    ? SourceLocalRotation
                    : (TargetParentRotation.Inverse() * ComponentRotation *
                        TargetParentRotation).GetNormalized();
                const FQuat AppendRotation = FQuat::Slerp(FQuat::Identity, SourceRotation, Bone.AppendRatio).GetNormalized();
                Pose.LocalRotations[BoneIndex] = (AppendRotation * Pose.LocalRotations[BoneIndex]).GetNormalized();
            }
        }
        if (EnumHasAnyFlags(Bone.Flags, EPmxBoneFlags::FixedAxis))
        {
            Pose.LocalRotations[BoneIndex] = ApplyFixedAxis(Pose.LocalRotations[BoneIndex], Bone.FixedAxis);
        }
        RecomputeGlobals(Pose);

        // PMX evaluates append/fixed-axis and IK in one deformation order.
        // Solving every IK only after all append bones makes auxiliary/twist
        // bones and leg IK diverge from MMD Tools and MMD runtimes.
        const int32 IkIndex = BoneIndex;
        const FMMDNormalizedBone& IkBone = Bone;
        if (!EnumHasAnyFlags(IkBone.Flags, EPmxBoneFlags::IK) || !Skeleton.Bones.IsValidIndex(IkBone.IkTargetIndex) ||
            IkBone.IkLinks.IsEmpty() || !IsIkEnabled(IkBone, SourceFrame)) continue;

        const int32 LoopCount = FMath::Clamp(IkBone.IkLoopCount, 0, 256);
        const double PerStepLimit = IkBone.IkAngleLimit > 0.0f ? IkBone.IkAngleLimit : UE_PI;
        for (int32 Loop = 0; Loop < LoopCount; ++Loop)
        {
            const FVector GoalPosition(Pose.GlobalPositions[IkIndex]);
            if (FVector::DistSquared(FVector(Pose.GlobalPositions[IkBone.IkTargetIndex]), GoalPosition) < 1.0e-8)
            {
                break;
            }

            bool bConverged = false;
            bool bMoved = false;
            for (const FMMDNormalizedIkLink& Link : IkBone.IkLinks)
            {
                if (!Skeleton.Bones.IsValidIndex(Link.BoneIndex)) continue;
                const FVector LinkPosition(Pose.GlobalPositions[Link.BoneIndex]);
                const FVector EffectorPosition(Pose.GlobalPositions[IkBone.IkTargetIndex]);
                const FVector ToEffector = (EffectorPosition - LinkPosition).GetSafeNormal();
                const FVector ToGoal = (GoalPosition - LinkPosition).GetSafeNormal();
                if (ToEffector.IsNearlyZero() || ToGoal.IsNearlyZero()) continue;

                const double Dot = FMath::Clamp(FVector::DotProduct(ToEffector, ToGoal), -1.0, 1.0);
                const double Angle = FMath::Min(FMath::Acos(Dot), PerStepLimit);
                if (Angle < 1.0e-7) continue;
                const FVector Axis = FVector::CrossProduct(ToEffector, ToGoal).GetSafeNormal();
                if (Axis.IsNearlyZero()) continue;

                const FQuat DeltaWorld(Axis, Angle);
                const int32 Parent = Skeleton.Bones[Link.BoneIndex].ParentIndex;
                const FQuat ParentGlobal = Parent == INDEX_NONE ? FQuat::Identity : Pose.GlobalRotations[Parent];
                const FQuat DeltaLocal = ParentGlobal.Inverse() * DeltaWorld * ParentGlobal;
                Pose.LocalRotations[Link.BoneIndex] = (DeltaLocal * Pose.LocalRotations[Link.BoneIndex]).GetNormalized();
                if (Link.bHasLimit)
                {
                    FVector3f Euler = QuaternionToXyzEuler(Pose.LocalRotations[Link.BoneIndex]);
                    Euler.X = FMath::Clamp(Euler.X, Link.LimitMin.X, Link.LimitMax.X);
                    Euler.Y = FMath::Clamp(Euler.Y, Link.LimitMin.Y, Link.LimitMax.Y);
                    Euler.Z = FMath::Clamp(Euler.Z, Link.LimitMin.Z, Link.LimitMax.Z);
                    Pose.LocalRotations[Link.BoneIndex] = XyzEulerToQuaternion(Euler);
                }
                bMoved = true;
                RecomputeGlobals(Pose);
                if (FVector::DistSquared(FVector(Pose.GlobalPositions[IkBone.IkTargetIndex]), GoalPosition) < 1.0e-8)
                {
                    bConverged = true;
                    break;
                }
            }
            if (bConverged || !bMoved) break;
        }
    }
}

void MMD::FMMDPoseEvaluator::Evaluate(double SourceFrame, TArray<FTransform>& OutUnrealLocalPose) const
{
    FMmdPose Pose;
    const int32 BoneCount = Skeleton.Bones.Num();
    Pose.LocalTranslations.SetNum(BoneCount);
    Pose.LocalRotations.Init(FQuat::Identity, BoneCount);
    Pose.GlobalPositions.SetNum(BoneCount);
    Pose.GlobalRotations.Init(FQuat::Identity, BoneCount);

    for (int32 BoneIndex = 0; BoneIndex < BoneCount; ++BoneIndex)
    {
        FVector3f MotionTranslation;
        FQuat MotionRotation;
        EvaluateTrack(BoneIndex, SourceFrame, MotionTranslation, MotionRotation);
        Pose.LocalTranslations[BoneIndex] = Skeleton.Bones[BoneIndex].RefLocalTranslation + MotionTranslation;
        Pose.LocalRotations[BoneIndex] = MotionRotation;
    }
    RecomputeGlobals(Pose);
    ApplyDeformation(Pose, SourceFrame);

    OutUnrealLocalPose.SetNum(BoneCount);
    const double Scale = Converter.GetSettings().CentimetersPerMmdUnit;
    for (int32 BoneIndex = 0; BoneIndex < BoneCount; ++BoneIndex)
    {
        OutUnrealLocalPose[BoneIndex] = FTransform(
            Converter.ToUnrealRotation(FQuat4f(Pose.LocalRotations[BoneIndex])),
            Converter.ToUnrealDirection(Pose.LocalTranslations[BoneIndex]) * Scale,
            FVector::OneVector);
    }
}

void MMD::FMMDPoseEvaluator::EvaluateRaw(double SourceFrame, TArray<FTransform>& OutUnrealLocalPose) const
{
    const int32 BoneCount = Skeleton.Bones.Num();
    OutUnrealLocalPose.SetNum(BoneCount);
    const double Scale = Converter.GetSettings().CentimetersPerMmdUnit;
    for (int32 BoneIndex = 0; BoneIndex < BoneCount; ++BoneIndex)
    {
        FVector3f MotionTranslation;
        FQuat MotionRotation;
        EvaluateTrack(BoneIndex, SourceFrame, MotionTranslation, MotionRotation);
        const FVector3f LocalTranslation = Skeleton.Bones[BoneIndex].RefLocalTranslation + MotionTranslation;
        OutUnrealLocalPose[BoneIndex] = FTransform(
            Converter.ToUnrealRotation(FQuat4f(
                MotionRotation.X, MotionRotation.Y, MotionRotation.Z, MotionRotation.W)),
            Converter.ToUnrealDirection(LocalTranslation) * Scale,
            FVector::OneVector);
    }
}
