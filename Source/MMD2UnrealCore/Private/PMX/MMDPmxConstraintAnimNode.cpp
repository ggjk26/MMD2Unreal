#include "PMX/MMDPmxConstraintAnimNode.h"

#include "AnimationRuntime.h"
#include "Animation/AnimInstanceProxy.h"
#include "ReferenceSkeleton.h"
#include "Semantic/MMDBoneSemanticRegistry.h"

namespace
{
static float WrapAngle(float Value)
{
    Value = FMath::Fmod(Value + PI, 2.0f * PI);
    if (Value < 0.0f)
    {
        Value += 2.0f * PI;
    }
    return Value - PI;
}

static bool IsAngleInInterval(float Value, float MinValue, float MaxValue)
{
    if (MinValue == MaxValue)
    {
        return Value == MinValue;
    }
    if (MaxValue >= MinValue)
    {
        return Value >= MinValue && Value <= MaxValue;
    }
    return Value >= MinValue || Value <= MaxValue;
}

static float ShortestArc(float A, float B)
{
    return FMath::Abs(WrapAngle(A - B));
}

static TPair<float, float> ClampAngle(float Value, float MinValue, float MaxValue)
{
    Value = WrapAngle(Value);
    MinValue = WrapAngle(MinValue);
    MaxValue = WrapAngle(MaxValue);

    if (MinValue == MaxValue)
    {
        return { MinValue, ShortestArc(Value, MinValue) };
    }
    if (IsAngleInInterval(Value, MinValue, MaxValue))
    {
        return { Value, 0.0f };
    }

    const float ToMin = ShortestArc(Value, MinValue);
    const float ToMax = ShortestArc(Value, MaxValue);
    return ToMin < ToMax
        ? TPair<float, float>(MinValue, ToMin)
        : TPair<float, float>(MaxValue, ToMax);
}

static float AngleAroundAxis(const FQuat& Rotation, const FVector& Axis)
{
    const FVector V(Rotation.X, Rotation.Y, Rotation.Z);
    return WrapAngle(2.0f * FMath::Atan2(FVector::DotProduct(Axis, V), Rotation.W));
}

static FQuat ApplyPmxLimit(const FQuat& Rotation, const FMMDPmxIKLink& Link)
{
    if (!Link.bEnableLimitX && !Link.bEnableLimitY && !Link.bEnableLimitZ)
    {
        return Rotation;
    }

    // PMX uses X, Z, -Y as its local axes.  This is the same basis used by
    // the importer coordinate conversion and keeps limits stable after import.
    const FVector AxisX(1.0f, 0.0f, 0.0f);
    const FVector AxisY(0.0f, 0.0f, 1.0f);
    const FVector AxisZ(0.0f, -1.0f, 0.0f);
    const float MaxX = FMath::DegreesToRadians(Link.MaxLimitDeg.X);
    const float MaxY = FMath::DegreesToRadians(Link.MaxLimitDeg.Y);
    const float MaxZ = FMath::DegreesToRadians(Link.MaxLimitDeg.Z);
    const float MinX = FMath::DegreesToRadians(Link.MinLimitDeg.X);
    const float MinY = FMath::DegreesToRadians(Link.MinLimitDeg.Y);
    const float MinZ = FMath::DegreesToRadians(Link.MinLimitDeg.Z);

    const bool LockX = !Link.bEnableLimitX;
    const bool LockY = !Link.bEnableLimitY;
    const bool LockZ = !Link.bEnableLimitZ;
    if (LockX && LockY && LockZ)
    {
        return FQuat::Identity;
    }

    bool bHinge = false;
    FVector HingeAxis = AxisX;
    float HingeMin = MinX;
    float HingeMax = MaxX;
    if (LockX && LockY)
    {
        bHinge = true;
        HingeAxis = AxisZ;
        HingeMin = MinZ;
        HingeMax = MaxZ;
    }
    else if (LockY && LockZ)
    {
        bHinge = true;
        HingeAxis = AxisX;
        HingeMin = MinX;
        HingeMax = MaxX;
    }
    else if (LockX && LockZ)
    {
        bHinge = true;
        HingeAxis = AxisY;
        HingeMin = MinY;
        HingeMax = MaxY;
    }

    auto HingeLambda = [&](const FVector& Axis, float MinValue, float MaxValue) -> FQuat
    {
        const float Angle = AngleAroundAxis(Rotation, Axis);
        const TPair<float, float> Clamped = ClampAngle(Angle, MinValue, MaxValue);
        float ResultAngle = Clamped.Key;
        if (Clamped.Value > 0.0f)
        {
            const TPair<float, float> Reversed = ClampAngle(-Angle, MinValue, MaxValue);
            if (Reversed.Value < Clamped.Value)
            {
                ResultAngle = Reversed.Key;
            }
        }
        return FQuat(Axis, ResultAngle);
    };

    if (bHinge)
    {
        return HingeLambda(HingeAxis, HingeMin, HingeMax).GetNormalized();
    }

    const FQuat X = HingeLambda(AxisX, MinX, MaxX);
    const FQuat Y = HingeLambda(AxisY, MinY, MaxY);
    const FQuat Z = HingeLambda(AxisZ, MinZ, MaxZ);
    constexpr float HalfPi = PI * 0.5f;
    if (MinX > -HalfPi && MaxX < HalfPi)
    {
        return (Z * X * Y).GetNormalized();
    }
    if (MinY > -HalfPi && MaxY < HalfPi)
    {
        return (X * Y * Z).GetNormalized();
    }
    return (Y * Z * X).GetNormalized();
}

static void RebuildComponentPose(FCSPose<FCompactPose>& CSPose, FCompactPose& LocalPose)
{
    FCSPose<FCompactPose>::ConvertComponentPosesToLocalPosesSafe(CSPose, LocalPose);
    CSPose.InitPose(LocalPose);
}
}

void FAnimNode_MMDPmxConstraint::Initialize_AnyThread(const FAnimationInitializeContext& Context)
{
    SourcePose.Initialize(Context);
}

void FAnimNode_MMDPmxConstraint::CacheBones_AnyThread(const FAnimationCacheBonesContext& Context)
{
    SourcePose.CacheBones(Context);

    CachedGrants.Reset(Grants.Num());
    CachedGrants.SetNum(Grants.Num());
    CachedPreserveComponentSpaceBones.Reset(PreserveComponentSpaceBones.Num());
    CachedIKChains.Reset(IKChains.Num());
    CachedIKChains.SetNum(IKChains.Num());
    SortedEntries.Reset(Grants.Num() + IKChains.Num());
    if (!Context.AnimInstanceProxy)
    {
        return;
    }

    const FBoneContainer& BoneContainer = Context.AnimInstanceProxy->GetRequiredBones();
    for (FBoneReference& Bone : PreserveComponentSpaceBones)
    {
        Bone.Initialize(BoneContainer);
        const FCompactPoseBoneIndex CompactIndex = ResolveCompactBone(BoneContainer, Bone);
        if (CompactIndex != FCompactPoseBoneIndex(INDEX_NONE))
        {
            CachedPreserveComponentSpaceBones.AddUnique(CompactIndex);
        }
    }
    {
        // Generated Post ABPs may contain no preservation list or an older
        // direct shoulder-to-hand list. Selective reimport can intentionally
        // leave either asset unchanged, so always augment it from the current
        // skeleton with twist endpoints, sleeves and wrist helper branches.
        TArray<FCompactPoseBoneIndex> Shoulders;
        const FReferenceSkeleton& ReferenceSkeleton = BoneContainer.GetReferenceSkeleton();
        for (int32 CompactIndex = 0; CompactIndex < BoneContainer.GetCompactPoseNumBones(); ++CompactIndex)
        {
            const FCompactPoseBoneIndex BoneIndex(CompactIndex);
            const int32 MeshIndex = BoneContainer.MakeMeshPoseIndex(BoneIndex).GetInt();
            if (MeshIndex == INDEX_NONE)
            {
                continue;
            }
            const FString BoneName = ReferenceSkeleton.GetBoneName(MeshIndex).ToString();
            FMMDBoneSemanticMapping Mapping =
                MMD::FMMDBoneSemanticRegistry::ResolveJapaneseName(BoneName);
            if (!Mapping.IsKnown())
            {
                Mapping = MMD::FMMDBoneSemanticRegistry::ResolveEnglishName(BoneName);
            }
            const FMMDBoneSemanticInfo& Semantic = Mapping.Semantic;
            if (Semantic.Semantic == EMMDBoneSemantic::Shoulder &&
                Semantic.Role == EMMDBoneRole::Deform &&
                (Semantic.Side == EMMDSide::Left || Semantic.Side == EMMDSide::Right))
            {
                Shoulders.AddUnique(BoneIndex);
            }
        }

        for (int32 CompactIndex = 0; CompactIndex < BoneContainer.GetCompactPoseNumBones(); ++CompactIndex)
        {
            const FCompactPoseBoneIndex Candidate(CompactIndex);
            for (FCompactPoseBoneIndex Ancestor = Candidate;
                Ancestor != FCompactPoseBoneIndex(INDEX_NONE);
                Ancestor = BoneContainer.GetParentBoneIndex(Ancestor))
            {
                if (Shoulders.Contains(Ancestor))
                {
                    CachedPreserveComponentSpaceBones.AddUnique(Candidate);
                    break;
                }
            }
        }
    }
    CachedPreserveComponentSpaceBones.Sort([](const FCompactPoseBoneIndex A,
        const FCompactPoseBoneIndex B)
    {
        return A.GetInt() < B.GetInt();
    });

    // Legacy arm-position preservation forced the entire shoulder subtree back
    // to its pre-constraint component-space translations. That prevents normal
    // parent propagation and can make correct BDEF4 arm weights appear torn.
    // Keep the serialized field for old generated ABPs, but disable the cache
    // so Grant/IK output remains the sole authority for the final arm pose.
    CachedPreserveComponentSpaceBones.Reset();

    for (int32 GrantIndex = 0; GrantIndex < Grants.Num(); ++GrantIndex)
    {
        FMMDPmxGrantEntry& Grant = Grants[GrantIndex];
        Grant.BoneName.Initialize(BoneContainer);
        Grant.GrantBoneName.Initialize(BoneContainer);
        FCachedGrant& Cached = CachedGrants[GrantIndex];
        Cached.Target = ResolveCompactBone(BoneContainer, Grant.BoneName);
        Cached.Source = ResolveCompactBone(BoneContainer, Grant.GrantBoneName);
        Cached.bValid = Cached.Target != FCompactPoseBoneIndex(INDEX_NONE) &&
            Cached.Source != FCompactPoseBoneIndex(INDEX_NONE);
        if (Cached.bValid)
        {
            Cached.SourceReferenceLocal = ReferenceLocalTransform(
                BoneContainer, Cached.Source);
        }
        if (Grant.bGrantRotation || Grant.bGrantTranslation)
        {
            SortedEntries.Add({ Grant.BoneClass, Grant.BoneIndex, 0, GrantIndex });
        }
    }

    for (int32 ChainIndex = 0; ChainIndex < IKChains.Num(); ++ChainIndex)
    {
        FMMDPmxIKChain& Chain = IKChains[ChainIndex];
        Chain.IkBone.Initialize(BoneContainer);
        Chain.TargetBone.Initialize(BoneContainer);
        FCachedIKChain& Cached = CachedIKChains[ChainIndex];
        Cached.ChainIndices.Reset(Chain.Links.Num() + 1);
        Cached.LinkIndices.Reset(Chain.Links.Num());
        Cached.ReferenceLocalRotations.Reset(Chain.Links.Num() + 1);
        Cached.Ik = ResolveCompactBone(BoneContainer, Chain.IkBone);
        Cached.Target = ResolveCompactBone(BoneContainer, Chain.TargetBone);
        Cached.bValid = Cached.Ik != FCompactPoseBoneIndex(INDEX_NONE) &&
            Cached.Target != FCompactPoseBoneIndex(INDEX_NONE);
        for (int32 LinkIndex = Chain.Links.Num() - 1; LinkIndex >= 0 && Cached.bValid; --LinkIndex)
        {
            FMMDPmxIKLink& Link = Chain.Links[LinkIndex];
            Link.LinkBone.Initialize(BoneContainer);
            const FCompactPoseBoneIndex CompactIndex = ResolveCompactBone(BoneContainer, Link.LinkBone);
            if (CompactIndex == FCompactPoseBoneIndex(INDEX_NONE))
            {
                Cached.bValid = false;
                break;
            }
            Cached.ChainIndices.Add(CompactIndex);
            Cached.LinkIndices.Add(LinkIndex);
        }
        if (Cached.bValid && !Cached.ChainIndices.IsEmpty())
        {
            Cached.ChainIndices.Add(Cached.Target);
            Cached.ReferenceLocalRotations.SetNum(Cached.ChainIndices.Num());
            for (int32 Index = 0; Index < Cached.ChainIndices.Num(); ++Index)
            {
                Cached.ReferenceLocalRotations[Index] = ReferenceLocalTransform(
                    BoneContainer, Cached.ChainIndices[Index]).GetRotation().GetNormalized();
            }
        }
        else
        {
            Cached.ChainIndices.Reset();
            Cached.LinkIndices.Reset();
            Cached.ReferenceLocalRotations.Reset();
        }
        SortedEntries.Add({ Chain.BoneClass, Chain.BoneIndex, 1, ChainIndex });
    }

    SortedEntries.Sort([](const FConstraintEntry& A, const FConstraintEntry& B)
    {
        if (A.BoneClass != B.BoneClass) return A.BoneClass < B.BoneClass;
        if (A.BoneIndex != B.BoneIndex) return A.BoneIndex < B.BoneIndex;
        return A.EvalType < B.EvalType;
    });

    ScratchTransforms.Reserve(32);
    ScratchInitialTransforms.Reserve(32);
    ScratchLocalRelations.Reserve(32);
    ScratchBoneTransforms.Reserve(32);
}

void FAnimNode_MMDPmxConstraint::Update_AnyThread(const FAnimationUpdateContext& Context)
{
    SourcePose.Update(Context);
}

int32 FAnimNode_MMDPmxConstraint::ResolveBone(const FBoneContainer& BoneContainer, const FBoneReference& Reference)
{
    if (Reference.CachedCompactPoseIndex != FCompactPoseBoneIndex(INDEX_NONE))
    {
        return BoneContainer.MakeMeshPoseIndex(Reference.CachedCompactPoseIndex).GetInt();
    }
    if (Reference.BoneName.IsNone())
    {
        return INDEX_NONE;
    }
    const FReferenceSkeleton& Skeleton = BoneContainer.GetReferenceSkeleton();
    const int32 ExactIndex = Skeleton.FindBoneIndex(Reference.BoneName);
    if (ExactIndex != INDEX_NONE) return ExactIndex;

    // AMAP5 compatibility for assets authored before the normalized skeleton
    // names were persisted with their final suffix.  This is a bounded lookup
    // performed during CacheBones, never in the per-frame evaluator.
    const FString BaseName = Reference.BoneName.ToString();
    for (int32 Suffix = 2; Suffix < 100; ++Suffix)
    {
        const FName Candidate(*FString::Printf(TEXT("%s_%02d"), *BaseName, Suffix));
        const int32 CandidateIndex = Skeleton.FindBoneIndex(Candidate);
        if (CandidateIndex != INDEX_NONE) return CandidateIndex;
    }
    return INDEX_NONE;
}

FCompactPoseBoneIndex FAnimNode_MMDPmxConstraint::ResolveCompactBone(
    const FBoneContainer& BoneContainer, const FBoneReference& Reference)
{
    if (Reference.CachedCompactPoseIndex != FCompactPoseBoneIndex(INDEX_NONE))
    {
        return Reference.CachedCompactPoseIndex;
    }
    const int32 SkeletonIndex = ResolveBone(BoneContainer, Reference);
    return SkeletonIndex == INDEX_NONE
        ? FCompactPoseBoneIndex(INDEX_NONE)
        : BoneContainer.MakeCompactPoseIndex(FMeshPoseBoneIndex(SkeletonIndex));
}

FTransform FAnimNode_MMDPmxConstraint::ReferenceLocalTransform(const FBoneContainer& BoneContainer,
    FCompactPoseBoneIndex BoneIndex)
{
    // Compact, mesh and USkeleton indices are different domains. The bone
    // container also owns any mesh-specific reference-pose override.
    return BoneContainer.GetRefPoseTransform(BoneIndex);
}

void FAnimNode_MMDPmxConstraint::Evaluate_AnyThread(FPoseContext& Output)
{
    SourcePose.Evaluate(Output);
    if (Expressions)
    {
        TArray<float> Inputs, Weights;
        for (const FMMDExpression& Expression : Expressions->Expressions)
            Inputs.Add(Output.Curve.Get(Expression.Curve));
        Expressions->ResolveWeights(Inputs, Weights);
        const FBoneContainer& Bones = Output.Pose.GetBoneContainer();
        for (int32 Index = 0; Index < Weights.Num(); ++Index)
        {
            if (FMath::IsNearlyZero(Weights[Index])) continue;
            for (const FMMDExpressionBoneOffset& Offset : Expressions->Expressions[Index].Bones)
            {
                const int32 MeshIndex = Bones.GetReferenceSkeleton().FindBoneIndex(Offset.Bone);
                if (MeshIndex == INDEX_NONE) continue;
                const FCompactPoseBoneIndex Bone = Bones.MakeCompactPoseIndex(FMeshPoseBoneIndex(MeshIndex));
                if (Bone == FCompactPoseBoneIndex(INDEX_NONE)) continue;
                FTransform& Transform = Output.Pose[Bone];
                Transform.AddToTranslation(Offset.Translation * Weights[Index]);
                Transform.SetRotation((Transform.GetRotation() *
                    FQuat::Slerp(FQuat::Identity, Offset.Rotation, Weights[Index])).GetNormalized());
            }
        }
    }
    const float ClampedAlpha = FMath::Clamp(Alpha, 0.0f, 1.0f);
    if (ClampedAlpha <= 0.0f)
    {
        return;
    }

    FCompactPose BasePose;
    BasePose.CopyBonesFrom(Output.Pose);
    FCSPose<FCompactPose> BaseCSPose;
    BaseCSPose.InitPose(BasePose);
    FCSPose<FCompactPose> CSPose;
    CSPose.InitPose(Output.Pose);
    const FBoneContainer& BoneContainer = Output.Pose.GetBoneContainer();

    auto ApplyGrant = [&](int32 GrantIndex) -> bool
    {
        if (!Grants.IsValidIndex(GrantIndex) || !CachedGrants.IsValidIndex(GrantIndex)) return false;
        const FMMDPmxGrantEntry& Grant = Grants[GrantIndex];
        if (!Grant.bGrantRotation && !Grant.bGrantTranslation)
        {
            return true;
        }
        const FCachedGrant& Cached = CachedGrants[GrantIndex];
        if (!Cached.bValid)
        {
            return false;
        }
        const FCompactPoseBoneIndex Target = Cached.Target;
        const FCompactPoseBoneIndex Source = Cached.Source;
        FTransform TargetLocal = Output.Pose[Target];
        const FTransform SourceLocal = Output.Pose[Source];
        const FCompactPoseBoneIndex SourceParent =
            BoneContainer.GetParentBoneIndex(Source);
        const FCompactPoseBoneIndex TargetParent =
            BoneContainer.GetParentBoneIndex(Target);
        const FQuat SourceParentRotation = SourceParent == FCompactPoseBoneIndex(INDEX_NONE)
            ? FQuat::Identity
            : CSPose.GetComponentSpaceTransform(SourceParent).GetRotation();
        const FQuat TargetParentRotation = TargetParent == FCompactPoseBoneIndex(INDEX_NONE)
            ? FQuat::Identity
            : CSPose.GetComponentSpaceTransform(TargetParent).GetRotation();
        const float Weight = Grant.GrantWeight;
        if (Grant.bGrantRotation)
        {
            const FQuat SourceLocalDelta = (SourceLocal.GetRotation() *
                Cached.SourceReferenceLocal.GetRotation().Inverse()).GetNormalized();
            // A non-local PMX Grant inherits the source bone's own transform
            // expressed through the animated source/target parent frames.  It
            // must not use sourceComponent-refComponent: that difference also
            // contains every ancestor's retarget motion and adds pelvis/spine
            // translation and rotation a second time to hands, legs and helper
            // bones.
            const FQuat ComponentDelta = (SourceParentRotation * SourceLocalDelta *
                SourceParentRotation.Inverse()).GetNormalized();
            const FQuat Delta = Grant.bLocal
                ? SourceLocalDelta
                : (TargetParentRotation.Inverse() * ComponentDelta *
                    TargetParentRotation).GetNormalized();
            TargetLocal.SetRotation((FQuat::Slerp(FQuat::Identity, Delta, Weight) * TargetLocal.GetRotation()).GetNormalized());
        }
        if (Grant.bGrantTranslation)
        {
            const FVector SourceLocalDelta = SourceLocal.GetTranslation() -
                Cached.SourceReferenceLocal.GetTranslation();
            const FVector ComponentDelta =
                SourceParentRotation.RotateVector(SourceLocalDelta);
            const FVector TargetLocalDelta = Grant.bLocal
                ? SourceLocalDelta
                : TargetParentRotation.UnrotateVector(ComponentDelta);
            TargetLocal.AddToTranslation(TargetLocalDelta * Weight);
        }
        TargetLocal.NormalizeRotation();
        Output.Pose[Target] = TargetLocal;
        CSPose.InitPose(Output.Pose);
        return true;
    };

    auto ApplyIK = [&](int32 ChainIndex) -> bool
    {
        if (!IKChains.IsValidIndex(ChainIndex) || !CachedIKChains.IsValidIndex(ChainIndex)) return false;
        const FMMDPmxIKChain& Chain = IKChains[ChainIndex];
        const FCachedIKChain& Cached = CachedIKChains[ChainIndex];
        if (!Cached.bValid || Cached.ChainIndices.IsEmpty() || Chain.Links.IsEmpty())
        {
            return false;
        }

        const FCompactPoseBoneIndex IkIndex = Cached.Ik;
        const TArray<FCompactPoseBoneIndex>& ChainIndices = Cached.ChainIndices;

        ScratchTransforms.SetNum(ChainIndices.Num());
        ScratchInitialTransforms.SetNum(ChainIndices.Num());
        ScratchLocalRelations.SetNum(ChainIndices.Num());
        for (int32 Index = 0; Index < ChainIndices.Num(); ++Index)
        {
            ScratchTransforms[Index] = CSPose.GetComponentSpaceTransform(ChainIndices[Index]);
            ScratchInitialTransforms[Index] = ScratchTransforms[Index];
        }
        const FVector Goal = CSPose.GetComponentSpaceTransform(IkIndex).GetLocation();
        const float MaxAngle = FMath::DegreesToRadians(FMath::Max(0.0f, Chain.UnitAngleDeg));

        ScratchLocalRelations[0] = FTransform::Identity;
        for (int32 Index = 1; Index < ScratchTransforms.Num(); ++Index)
        {
            ScratchLocalRelations[Index] = ScratchTransforms[Index].GetRelativeTransform(ScratchTransforms[Index - 1]);
            ScratchLocalRelations[Index].NormalizeRotation();
        }

        for (int32 Iteration = 0; Iteration < FMath::Clamp(Chain.LoopCount, 0, 256); ++Iteration)
        {
            if (FVector::DistSquared(ScratchTransforms.Last().GetLocation(), Goal) < 0.0001f)
            {
                break;
            }
            for (int32 BoneIndex = ScratchTransforms.Num() - 2; BoneIndex >= 0; --BoneIndex)
            {
                const FVector Origin = ScratchTransforms[BoneIndex].GetLocation();
                FVector ToEffector = ScratchTransforms.Last().GetLocation() - Origin;
                FVector ToGoal = Goal - Origin;
                if (ToEffector.IsNearlyZero() || ToGoal.IsNearlyZero())
                {
                    continue;
                }
                ToEffector.Normalize();
                ToGoal.Normalize();
                FQuat Delta = FQuat::FindBetweenNormals(ToEffector, ToGoal);
                FVector Axis;
                float Angle = 0.0f;
                Delta.ToAxisAndAngle(Axis, Angle);
                if (MaxAngle > KINDA_SMALL_NUMBER && Angle > MaxAngle)
                {
                    Delta = FQuat(Axis, MaxAngle);
                }
                ScratchTransforms[BoneIndex].SetRotation((Delta * ScratchTransforms[BoneIndex].GetRotation()).GetNormalized());
                if (BoneIndex < Cached.LinkIndices.Num())
                {
                    const FMMDPmxIKLink& Link = Chain.Links[Cached.LinkIndices[BoneIndex]];
                    if (Link.bEnableLimitX || Link.bEnableLimitY || Link.bEnableLimitZ)
                    {
                        FTransform Parent = FTransform::Identity;
                        bool bHasParent = false;
                        if (BoneIndex > 0)
                        {
                            Parent = ScratchTransforms[BoneIndex - 1];
                            bHasParent = true;
                        }
                        else
                        {
                            const FCompactPoseBoneIndex ParentIndex = BoneContainer.GetParentBoneIndex(ChainIndices[BoneIndex]);
                            if (ParentIndex != INDEX_NONE)
                            {
                            Parent = CSPose.GetComponentSpaceTransform(ParentIndex);
                                bHasParent = true;
                            }
                        }
                        if (bHasParent)
                        {
                            FTransform Local = ScratchTransforms[BoneIndex].GetRelativeTransform(Parent);
                            const FQuat RefRotation = Cached.ReferenceLocalRotations.IsValidIndex(BoneIndex)
                                ? Cached.ReferenceLocalRotations[BoneIndex]
                                : ReferenceLocalTransform(BoneContainer, ChainIndices[BoneIndex]).GetRotation();
                            const FQuat DeltaRotation = (Local.GetRotation() * RefRotation.Inverse()).GetNormalized();
                            Local.SetRotation((ApplyPmxLimit(DeltaRotation, Link) * RefRotation).GetNormalized());
                            Local.NormalizeRotation();
                            ScratchTransforms[BoneIndex] = Local * Parent;
                        }
                    }
                }
                if (BoneIndex > 0)
                {
                    ScratchLocalRelations[BoneIndex] = ScratchTransforms[BoneIndex].GetRelativeTransform(ScratchTransforms[BoneIndex - 1]);
                    ScratchLocalRelations[BoneIndex].NormalizeRotation();
                }
                for (int32 Child = BoneIndex + 1; Child < ScratchTransforms.Num(); ++Child)
                {
                    ScratchTransforms[Child] = ScratchLocalRelations[Child] * ScratchTransforms[Child - 1];
                    ScratchTransforms[Child].NormalizeRotation();
                }
            }
        }

        const float ChainAlpha = IKAlpha.IsValidIndex(ChainIndex) ? FMath::Clamp(IKAlpha[ChainIndex], 0.0f, 1.0f) : 1.0f;
        if (ChainAlpha < 1.0f)
        {
            for (int32 Index = 0; Index < ScratchTransforms.Num(); ++Index)
            {
                ScratchTransforms[Index].BlendWith(ScratchInitialTransforms[Index], 1.0f - ChainAlpha);
                ScratchTransforms[Index].NormalizeRotation();
            }
        }
        ScratchBoneTransforms.Reset(ChainIndices.Num());
        for (int32 Index = 0; Index < ChainIndices.Num(); ++Index)
        {
            ScratchBoneTransforms.Emplace(ChainIndices[Index], ScratchTransforms[Index]);
        }
        ScratchBoneTransforms.Sort(FCompareBoneTransformIndex());
        // Descendants may already have a cached component transform from an
        // earlier Grant/IK entry. Convert those children back to local space
        // before moving the chain, so they follow the new parent transform.
        CSPose.SafeSetCSBoneTransforms(ScratchBoneTransforms);
        RebuildComponentPose(CSPose, Output.Pose);
        return true;
    };

    FailedBoneClasses.Reset();
    for (const FConstraintEntry& Entry : SortedEntries)
    {
        if (FailedBoneClasses.Contains(Entry.BoneClass)) continue;
        const bool bSuccess = Entry.EvalType == 0
            ? ApplyGrant(Entry.SourceIndex)
            : ApplyIK(Entry.SourceIndex);
        if (!bSuccess) FailedBoneClasses.Add(Entry.BoneClass);
    }
    FCSPose<FCompactPose>::ConvertComponentPosesToLocalPosesSafe(CSPose, Output.Pose);
    if (!CachedPreserveComponentSpaceBones.IsEmpty())
    {
        // Snapshot the solved rotations once. Because every preserved bone is
        // assigned its pre-Post component translation, a preserved parent's
        // desired component transform can be composed directly without
        // rebuilding the complete component pose after every bone.
        CSPose.InitPose(Output.Pose);
        for (const FCompactPoseBoneIndex Bone : CachedPreserveComponentSpaceBones)
        {
            const FCompactPoseBoneIndex Parent = BoneContainer.GetParentBoneIndex(Bone);
            FTransform DesiredGlobal = CSPose.GetComponentSpaceTransform(Bone);
            DesiredGlobal.SetTranslation(
                BaseCSPose.GetComponentSpaceTransform(Bone).GetTranslation());
            FTransform DesiredParent = Parent == FCompactPoseBoneIndex(INDEX_NONE)
                ? FTransform::Identity
                : CSPose.GetComponentSpaceTransform(Parent);
            if (CachedPreserveComponentSpaceBones.Contains(Parent))
            {
                DesiredParent.SetTranslation(
                    BaseCSPose.GetComponentSpaceTransform(Parent).GetTranslation());
            }
            FTransform DesiredLocal = DesiredGlobal.GetRelativeTransform(DesiredParent);
            DesiredLocal.NormalizeRotation();
            Output.Pose[Bone] = DesiredLocal;
        }
    }

    if (ClampedAlpha < 1.0f)
    {
        FCompactPose ConstrainedPose;
        ConstrainedPose.CopyBonesFrom(Output.Pose);
        Output.Pose.CopyBonesFrom(BasePose);
        for (const FCompactPoseBoneIndex BoneIndex : Output.Pose.ForEachBoneIndex())
        {
            FTransform Blended = Output.Pose[BoneIndex];
            Blended.BlendWith(ConstrainedPose[BoneIndex], ClampedAlpha);
            Blended.NormalizeRotation();
            Output.Pose[BoneIndex] = Blended;
        }
    }
}

void FAnimNode_MMDPmxConstraint::GatherDebugData(FNodeDebugData& DebugData)
{
    DebugData.AddDebugItem(DebugData.GetNodeName(this));
    SourcePose.GatherDebugData(DebugData);
}
