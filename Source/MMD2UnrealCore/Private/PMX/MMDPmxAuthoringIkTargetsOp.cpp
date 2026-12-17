#include "PMX/MMDPmxAuthoringIkTargetsOp.h"

#include "IKRigLogger.h"
#include "Retargeter/IKRetargetProcessor.h"
#include "Retargeter/IKRetargetChainMapping.h"
#include "Retargeter/RetargetOps/FKChainsOp.h"
#include "Retargeter/RetargetOps/PelvisMotionOp.h"

namespace
{
template <typename TSkeletonType>
int32 CountBonePath(const TSkeletonType& Skeleton, FName StartBone, FName EndBone)
{
    const int32 StartIndex = Skeleton.FindBoneIndexByName(StartBone);
    int32 BoneIndex = Skeleton.FindBoneIndexByName(EndBone);
    if (StartIndex == INDEX_NONE || BoneIndex == INDEX_NONE)
    {
        return 0;
    }

    int32 Count = 1;
    while (BoneIndex != StartIndex)
    {
        BoneIndex = Skeleton.GetParentIndex(BoneIndex);
        if (BoneIndex == INDEX_NONE)
        {
            return 0;
        }
        ++Count;
    }
    return Count;
}
}

bool FMMDPmxAuthoringIkChainRetargeter::Initialize(
    const FResolvedBoneChain& InSourceBoneChain,
    const FResolvedBoneChain& InTargetBoneChain,
    const FRetargetIKChainSettings& InSettings,
    FIKRigLogger& InLog)
{
    if (InSourceBoneChain.BoneIndices.Num() < 2)
    {
        InLog.LogWarning(NSLOCTEXT("MMD2Unreal", "AuthoringIkTargetsSourceChainShort",
            "MMD Authoring IK Targets found a source chain with fewer than two joints."));
        return false;
    }
    if (InTargetBoneChain.BoneIndices.Num() < 2)
    {
        InLog.LogWarning(NSLOCTEXT("MMD2Unreal", "AuthoringIkTargetsTargetChainShort",
            "MMD Authoring IK Targets found a target chain with fewer than two joints."));
        return false;
    }

    SourceBoneChain = &InSourceBoneChain;
    TargetBoneChain = &InTargetBoneChain;
    Settings = &InSettings;

    const FTransform& InitialSourceStartGlobal = InSourceBoneChain.RefPoseGlobalTransforms[0];
    const FTransform& InitialSourceEndGlobal = InSourceBoneChain.RefPoseGlobalTransforms.Last();
    const float InitialStartLength = static_cast<float>(
        (InitialSourceStartGlobal.GetLocation() - InitialSourceEndGlobal.GetLocation()).Size());
    if (InitialStartLength <= UE_KINDA_SMALL_NUMBER)
    {
        InLog.LogWarning(NSLOCTEXT("MMD2Unreal", "AuthoringIkTargetsSourceChainZeroLength",
            "MMD Authoring IK Targets found a zero-length source chain."));
        return false;
    }
    InvInitialLengthSource = 1.0 / InitialStartLength;
    SourceStartReference = InitialSourceStartGlobal.GetLocation();

    const FTransform& InitialTargetStartGlobal = InTargetBoneChain.RefPoseGlobalTransforms[0];
    const FTransform& InitialTargetEndGlobal = InTargetBoneChain.RefPoseGlobalTransforms.Last();
    InitialTargetChainLength = static_cast<float>(
        (InitialTargetStartGlobal.GetTranslation() - InitialTargetEndGlobal.GetTranslation()).Size());
    if (InitialTargetChainLength <= UE_KINDA_SMALL_NUMBER)
    {
        InLog.LogWarning(NSLOCTEXT("MMD2Unreal", "AuthoringIkTargetsTargetChainZeroLength",
            "MMD Authoring IK Targets found a zero-length target chain."));
        return false;
    }
    TargetStartReference = InitialTargetStartGlobal.GetTranslation();

    return true;
}

const FTransform& FMMDPmxAuthoringIkChainRetargeter::GenerateGoalTransform(
    const FIKRetargetPelvisMotionOp* InPelvisMotionOp,
    const TArray<FTransform>& InSourceGlobalPose,
    const TArray<FTransform>& InTargetGlobalPose,
    const FRetargetSkeleton& InSourceSkeleton,
    const FRetargetSkeleton& InTargetSkeleton)
{
    GoalOutput.SetRotation(CalculateGoalRotation(InSourceGlobalPose));
    GoalOutput.SetTranslation(CalculateGoalPosition(
        InPelvisMotionOp, InSourceGlobalPose, InTargetGlobalPose,
        InSourceSkeleton, InTargetSkeleton));
    return GoalOutput;
}

FQuat FMMDPmxAuthoringIkChainRetargeter::CalculateGoalRotation(
    const TArray<FTransform>& InSourceGlobalPose) const
{
    const int32 SourceEndBoneIndex = SourceBoneChain->BoneIndices.Last();
    const FTransform& InitialSourceEndGlobal = SourceBoneChain->RefPoseGlobalTransforms.Last();
    const FTransform& InitialTargetEndGlobal = TargetBoneChain->RefPoseGlobalTransforms.Last();
    const FTransform& CurrentSourceEndGlobal = InSourceGlobalPose[SourceEndBoneIndex];

    const FQuat SourceDeltaRotation =
        (CurrentSourceEndGlobal.GetRotation() * InitialSourceEndGlobal.GetRotation().Inverse()).GetNormalized();
    FQuat GoalRotation = SourceDeltaRotation * InitialTargetEndGlobal.GetRotation();

    const double BlendToSourceRotation = Settings->BlendToSource * Settings->BlendToSourceRotation;
    if (BlendToSourceRotation > UE_KINDA_SMALL_NUMBER)
    {
        GoalRotation = FQuat::FastLerp(
            GoalRotation, CurrentSourceEndGlobal.GetRotation(), BlendToSourceRotation);
        GoalRotation.Normalize();
    }

    return GoalRotation * Settings->StaticRotationOffset.Quaternion();
}

FVector FMMDPmxAuthoringIkChainRetargeter::CalculateGoalPosition(
    const FIKRetargetPelvisMotionOp* InPelvisMotionOp,
    const TArray<FTransform>& InSourceGlobalPose,
    const TArray<FTransform>& InTargetGlobalPose,
    const FRetargetSkeleton& InSourceSkeleton,
    const FRetargetSkeleton& InTargetSkeleton) const
{
    const int32 SourceEndBoneIndex = SourceBoneChain->BoneIndices.Last();
    const FTransform& CurrentSourceEndGlobal = InSourceGlobalPose[SourceEndBoneIndex];

    // Anchor on the reference chain start, not the current one. UE's chain
    // retargeter assumes the target chain start travels k times as far as the
    // source one, but a PMX pelvis sits far above the thigh root (16.3 cm on
    // Miku against 8.6 cm for a humanoid HIPS), so a pelvis rotation copied 1:1
    // swings the target thigh nearly twice as far. Anchoring on that moving
    // thigh leaks the excess into the goal and a planted foot slides. The
    // reference anchor makes the goal a plain proportional map of the source
    // effector, which is what the PMX CCD in ABP_Post is driven by.
    const FVector SourceSpanFromReference =
        CurrentSourceEndGlobal.GetLocation() - SourceStartReference;

    const FVector PelvisTranslationDelta = InPelvisMotionOp
        ? InPelvisMotionOp->GetPelvisTranslationOffset() : FVector::ZeroVector;
    const FVector AffectIKWeights = InPelvisMotionOp
        ? InPelvisMotionOp->GetAffectIKWeightAsVector() : FVector::ZeroVector;
    const FVector InvRootModification = PelvisTranslationDelta * (FVector::OneVector - AffectIKWeights);
    const int32 TargetStartBoneIndex = TargetBoneChain->BoneIndices[0];
    const FVector CurrentTargetStartLocation =
        InTargetGlobalPose[TargetStartBoneIndex].GetTranslation() - InvRootModification;
    FVector GoalPosition = TargetStartReference +
        SourceSpanFromReference * (InitialTargetChainLength * InvInitialLengthSource);

    const double BlendToSourceTranslation = Settings->BlendToSource * Settings->BlendToSourceTranslation;
    if (BlendToSourceTranslation > UE_KINDA_SMALL_NUMBER)
    {
        const FVector Weight = BlendToSourceTranslation * Settings->BlendToSourceWeights;
        FVector SourceLocation = CurrentSourceEndGlobal.GetLocation();
        if (Settings->ApplyPelvisOffsetToSourceGoals)
        {
            SourceLocation += PelvisTranslationDelta * AffectIKWeights;
        }
        GoalPosition.X = FMath::Lerp(GoalPosition.X, SourceLocation.X, Weight.X);
        GoalPosition.Y = FMath::Lerp(GoalPosition.Y, SourceLocation.Y, Weight.Y);
        GoalPosition.Z = FMath::Lerp(GoalPosition.Z, SourceLocation.Z, Weight.Z);
    }

    GoalPosition += Settings->StaticOffset;
    GoalPosition += GoalOutput.GetRotation().RotateVector(Settings->StaticLocalOffset);
    GoalPosition.Z *= Settings->ScaleVertical;
    if (!FMath::IsNearlyEqual(Settings->Extension, 1.0))
    {
        GoalPosition = CurrentTargetStartLocation +
            (GoalPosition - CurrentTargetStartLocation) * Settings->Extension;
    }
    return GoalPosition;
}

DEFINE_LOG_CATEGORY_STATIC(LogMMDAuthoringIkTargets, Log, All);

void FMMDPmxAuthoringIkTargetsSettings::CopySettingsAtRuntime(
    const FIKRetargetOpSettingsBase* InSettingsToCopyFrom)
{
    bEnabled = InSettingsToCopyFrom->bEnabled;
    LODThreshold = InSettingsToCopyFrom->LODThreshold;
    bDebugDraw = InSettingsToCopyFrom->bDebugDraw;
    bEnableKneePrebend = static_cast<const FMMDPmxAuthoringIkTargetsSettings*>(
        InSettingsToCopyFrom)->bEnableKneePrebend;
    // Chain/controller bindings require processor reinitialization and are
    // intentionally not copied by runtime profiles.
}

bool FMMDPmxAuthoringIkTargetsOp::Initialize(
    const FIKRetargetProcessor& Processor,
    const FRetargetSkeleton& SourceSkeleton,
    const FTargetSkeleton& TargetSkeleton,
    const FIKRetargetOpBase* ParentOp,
    FIKRigLogger& Log)
{
    bWarnedInvalidPose = false;
    SourceChains.Reset();
    TargetChains.Reset();
    ChainSettings.Reset();
    ChainRetargeters.Reset();
    CachedTargets.Reset();
    ScratchLocations.Reset();
    ScratchGoals.Reset();
    FollowerFootIndex.Reset();
    TargetBonesWritten.Reset();

    if (Settings.Targets.IsEmpty())
    {
        bIsInitialized = false;
        Log.LogError(NSLOCTEXT("MMD2Unreal", "AuthoringIkTargetsEmpty",
            "MMD Authoring IK Targets requires at least one PMX target/controller binding."));
        return false;
    }

    // Resolve the FK Chains op by type from the running processor rather than
    // by display name. The user may rename the op, but its current chain
    // mapping remains the authoritative source for target -> source chains.
    const FIKRetargetFKChainsOp* FkOp =
        Processor.GetFirstRetargetOpOfType<FIKRetargetFKChainsOp>(
            ERetargetOpsToSearch::ProcessorOps);
    // Call through the base const overload. FIKRetargetFKChainsOp overrides
    // only the mutable GetChainMapping(), which otherwise hides the base
    // const overload when accessed through a const derived pointer.
    const FIKRetargetOpBase* FkBase = FkOp;
    const FRetargetChainMapping* ChainMapping =
        FkBase ? FkBase->GetChainMapping() : nullptr;
    // UE5.8 exposes GetIKRig() as non-const even though this op only has a
    // read-only chain mapping. The engine call does not mutate the mapping.
    FRetargetChainMapping* MutableChainMapping =
        const_cast<FRetargetChainMapping*>(ChainMapping);
    const UIKRigDefinition* SourceRig = MutableChainMapping
        ? MutableChainMapping->GetIKRig(ERetargetSourceOrTarget::Source) : nullptr;
    const UIKRigDefinition* TargetRig = MutableChainMapping
        ? MutableChainMapping->GetIKRig(ERetargetSourceOrTarget::Target) : nullptr;
    if (!ChainMapping || !ChainMapping->IsReady() || !SourceRig || !TargetRig)
    {
        bIsInitialized = false;
        Log.LogError(NSLOCTEXT("MMD2Unreal", "AuthoringIkTargetsNoFkMapping",
            "MMD Authoring IK Targets requires the current FK Chains mapping and both IK Rigs."));
        return false;
    }

    const TArray<FTransform>& TargetReference =
        TargetSkeleton.RetargetPoses.GetGlobalRetargetPose();
    TSet<int32> SeenTargetControllers;

    SourceChains.Reserve(Settings.Targets.Num());
    TargetChains.Reserve(Settings.Targets.Num());
    ChainSettings.Reserve(Settings.Targets.Num());
    CachedTargets.Reserve(Settings.Targets.Num());

    for (const FMMDPmxAuthoringIkTargetBinding& Binding : Settings.Targets)
    {
        const int32 TargetController =
            TargetSkeleton.FindBoneIndexByName(Binding.TargetController);
        const int32 TargetEffector =
            TargetSkeleton.FindBoneIndexByName(Binding.TargetEffector);
        if (TargetController == INDEX_NONE || TargetEffector == INDEX_NONE ||
            !TargetReference.IsValidIndex(TargetController) ||
            !TargetReference.IsValidIndex(TargetEffector) ||
            SeenTargetControllers.Contains(TargetController))
        {
            bIsInitialized = false;
            Log.LogError(NSLOCTEXT("MMD2Unreal", "AuthoringIkTargetsInvalidController",
                "MMD Authoring IK Targets contains an invalid or duplicate PMX target controller."));
            return false;
        }

        const FName SourceEffectorChainName = ChainMapping->GetChainMappedTo(
            Binding.TargetChainName, ERetargetSourceOrTarget::Target);
        const FBoneChain* SourceEffectorChain =
            SourceRig->GetRetargetChainByName(SourceEffectorChainName);
        if (!SourceEffectorChain ||
            SourceEffectorChain->EndBone.BoneName.IsNone())
        {
            bIsInitialized = false;
            Log.LogError(NSLOCTEXT("MMD2Unreal", "AuthoringIkTargetsMissingMappedEffectorChain",
                "MMD Authoring IK Targets could not resolve its source effector chain from the current FK Chains mapping."));
            return false;
        }

        const FBoneChain* SourceAnchorChain = nullptr;
        const FBoneChain* TargetAnchorChain = nullptr;
        int32 BestTargetPathLength = MAX_int32;

        auto TryAnchorChain = [&](FName TargetAnchorName, bool bPreferCandidate) -> bool
        {
            if (TargetAnchorName.IsNone())
            {
                return false;
            }

            const FName SourceAnchorName = ChainMapping->GetChainMappedTo(
                TargetAnchorName, ERetargetSourceOrTarget::Target);
            const FBoneChain* CandidateSource =
                SourceRig->GetRetargetChainByName(SourceAnchorName);
            const FBoneChain* CandidateTarget =
                TargetRig->GetRetargetChainByName(TargetAnchorName);
            if (!CandidateSource || !CandidateTarget ||
                CandidateSource->StartBone.BoneName.IsNone() ||
                CandidateTarget->StartBone.BoneName.IsNone())
            {
                return false;
            }

            const int32 SourcePathLength = CountBonePath(
                SourceSkeleton,
                CandidateSource->StartBone.BoneName,
                SourceEffectorChain->EndBone.BoneName);
            const int32 TargetPathLength = CountBonePath(
                TargetSkeleton,
                CandidateTarget->StartBone.BoneName,
                Binding.TargetEffector);
            if (SourcePathLength < 2 || TargetPathLength < 2)
            {
                return false;
            }

            // Prefer an explicitly generated target-side anchor when valid.
            // Otherwise choose the closest mapped target chain that still
            // spans a non-zero source/target positional path. This lets old
            // assets with no AnchorTargetChainName self-heal at initialization.
            if (bPreferCandidate || TargetPathLength < BestTargetPathLength)
            {
                SourceAnchorChain = CandidateSource;
                TargetAnchorChain = CandidateTarget;
                BestTargetPathLength = TargetPathLength;
            }
            return true;
        };

        bool bHasAnchor = TryAnchorChain(Binding.AnchorTargetChainName, true);
        if (!bHasAnchor)
        {
            // Old generated assets do not have AnchorTargetChainName. The
            // semantic target chain itself is the best first candidate for
            // ordinary foot chains; one-bone toe mappings naturally fail the
            // non-zero source-path check and fall through to an ancestor chain.
            bHasAnchor = TryAnchorChain(Binding.TargetChainName, false);
        }
        if (!bHasAnchor)
        {
            for (const FBoneChain& Candidate : TargetRig->GetRetargetChains())
            {
                if (TryAnchorChain(Candidate.ChainName, false))
                {
                    bHasAnchor = true;
                }
            }
        }

        if (!bHasAnchor || !SourceAnchorChain || !TargetAnchorChain)
        {
            bIsInitialized = false;
            Log.LogError(NSLOCTEXT("MMD2Unreal", "AuthoringIkTargetsMissingMappedAnchorChain",
                "MMD Authoring IK Targets could not infer a valid source/target anchor chain from the current FK Chains mapping."));
            return false;
        }

        FBoneChain SourceDefinition;
        SourceDefinition.ChainName = Binding.TargetChainName;
        SourceDefinition.StartBone.BoneName = SourceAnchorChain->StartBone.BoneName;
        SourceDefinition.EndBone.BoneName = SourceEffectorChain->EndBone.BoneName;

        FBoneChain TargetDefinition;
        TargetDefinition.ChainName = Binding.TargetChainName;
        TargetDefinition.StartBone.BoneName = TargetAnchorChain->StartBone.BoneName;
        TargetDefinition.EndBone.BoneName = Binding.TargetEffector;

        SourceChains.Emplace(SourceDefinition, SourceSkeleton, Log);
        TargetChains.Emplace(TargetDefinition, TargetSkeleton, Log);
        FResolvedBoneChain& SourceChain = SourceChains.Last();
        FResolvedBoneChain& TargetChain = TargetChains.Last();
        if (!SourceChain.IsValid() || !TargetChain.IsValid())
        {
            bIsInitialized = false;
            Log.LogError(NSLOCTEXT("MMD2Unreal", "AuthoringIkTargetsInvalidChain",
                "MMD Authoring IK Targets could not resolve one of its source/target chain pairs."));
            return false;
        }

        ChainSettings.Emplace(Binding.TargetChainName);
        FRetargetIKChainSettings& IKSettings = ChainSettings.Last();
        IKSettings.EnableIK = true;
        IKSettings.BlendToSource = 0.0;
        IKSettings.ApplyPelvisOffsetToSourceGoals = false;
        IKSettings.Extension = 1.0;
        IKSettings.ScaleVertical = 1.0;
        IKSettings.StaticOffset = FVector::ZeroVector;
        IKSettings.StaticLocalOffset = FVector::ZeroVector;
        IKSettings.StaticRotationOffset = FRotator::ZeroRotator;

        FCachedTarget& Cached = CachedTargets.AddDefaulted_GetRef();
        Cached.TargetController = TargetController;
        Cached.TargetEffector = TargetEffector;
        Cached.TargetEffectorReference = TargetReference[TargetEffector];
        Cached.TargetControllerReference = TargetReference[TargetController];

        if (Binding.TargetChainName == TEXT("LeftLeg") ||
            Binding.TargetChainName == TEXT("RightLeg"))
        {
            const int32 Hip = TargetChain.BoneIndices[0];
            const int32 Knee = TargetSkeleton.FindBoneIndexByName(Binding.TargetKnee);
            const int32 Foot = TargetSkeleton.FindBoneIndexByName(Binding.TargetFoot);
            if (TargetSkeleton.BoneNames.IsValidIndex(Hip) &&
                Knee != INDEX_NONE && Foot != INDEX_NONE &&
                !Binding.KneeBendAxisLocal.IsNearlyZero() &&
                CountBonePath(TargetSkeleton, TargetSkeleton.BoneNames[Hip], Binding.TargetKnee) >= 2 &&
                CountBonePath(TargetSkeleton, Binding.TargetKnee, Binding.TargetFoot) >= 2 &&
                TargetReference.IsValidIndex(Knee) && TargetReference.IsValidIndex(Foot))
            {
                Cached.Hip = Hip;
                Cached.Knee = Knee;
                Cached.Foot = Foot;
                Cached.KneeBendAxisLocal = Binding.KneeBendAxisLocal.GetSafeNormal();
                for (int32 Bone = Knee; Bone < TargetSkeleton.BoneNames.Num(); ++Bone)
                {
                    for (int32 Ancestor = Bone; Ancestor != INDEX_NONE;
                        Ancestor = TargetSkeleton.GetParentIndex(Ancestor))
                    {
                        if (Ancestor == Knee)
                        {
                            Cached.KneeBranch.Add(Bone);
                            break;
                        }
                    }
                }
                Cached.ScratchLocals.SetNum(Cached.KneeBranch.Num());
                Cached.ScratchGlobals.SetNum(Cached.KneeBranch.Num());
            }
            if (Cached.Knee == INDEX_NONE && Settings.bEnableKneePrebend)
            {
                Log.LogWarning(NSLOCTEXT("MMD2Unreal", "AuthoringIkTargetsNoPrebend",
                    "MMD knee prebend needs a PMX one-sided knee limit and deform knee/foot binding. Rebuild the RTG after updating the plugin."));
            }
        }

        SeenTargetControllers.Add(TargetController);
        TargetBonesWritten.Add(TargetController);
    }

    ChainRetargeters.SetNum(Settings.Targets.Num());
    for (int32 Index = 0; Index < Settings.Targets.Num(); ++Index)
    {
        if (!ChainRetargeters[Index].Initialize(
                SourceChains[Index], TargetChains[Index], ChainSettings[Index], Log))
        {
            bIsInitialized = false;
            Log.LogError(NSLOCTEXT("MMD2Unreal", "AuthoringIkTargetsRetargeterInit",
                "MMD Authoring IK Targets could not initialize the UE5.8 IK goal retargeter."));
            return false;
        }
    }

    // A PMX toe binding anchors at its own leg chain, so the binding owning
    // that chain is its ankle. Feet anchor at the chain they already own and
    // must not match themselves.
    FollowerFootIndex.SetNum(Settings.Targets.Num());
    for (int32 Index = 0; Index < Settings.Targets.Num(); ++Index)
    {
        FollowerFootIndex[Index] = INDEX_NONE;
        const FName AnchorName = Settings.Targets[Index].AnchorTargetChainName;
        if (AnchorName.IsNone())
        {
            continue;
        }
        for (int32 Other = 0; Other < Settings.Targets.Num(); ++Other)
        {
            if (Other != Index && Settings.Targets[Other].TargetChainName == AnchorName)
            {
                FollowerFootIndex[Index] = Other;
                break;
            }
        }
    }

    ScratchLocations.SetNum(CachedTargets.Num());
    ScratchGoals.SetNum(CachedTargets.Num());
    bIsInitialized = !CachedTargets.IsEmpty();
    return bIsInitialized;
}

void FMMDPmxAuthoringIkTargetsOp::ApplyKneePrebend(
    const FTargetSkeleton& Skeleton, FCachedTarget& Target,
    TArray<FTransform>& TargetGlobalPose)
{
    if (Target.Knee == INDEX_NONE || Target.KneeBranch.IsEmpty() ||
        !TargetGlobalPose.IsValidIndex(Target.Hip) ||
        !TargetGlobalPose.IsValidIndex(Target.Knee) ||
        !TargetGlobalPose.IsValidIndex(Target.Foot)) return;

    const int32 KneeParent = Skeleton.GetParentIndex(Target.Knee);
    const TArray<FTransform>& ReferenceLocal = Skeleton.RetargetPoses.GetLocalRetargetPose();
    if (!TargetGlobalPose.IsValidIndex(KneeParent) ||
        !ReferenceLocal.IsValidIndex(Target.Knee)) return;

    const FTransform& Hip = TargetGlobalPose[Target.Hip];
    const FTransform& Knee = TargetGlobalPose[Target.Knee];
    const FTransform& Foot = TargetGlobalPose[Target.Foot];
    if (!Hip.IsValid() || !Knee.IsValid() || !Foot.IsValid()) return;
    const FVector Upper = Knee.GetLocation() - Hip.GetLocation();
    const FVector Lower = Foot.GetLocation() - Knee.GetLocation();
    if (Upper.IsNearlyZero() || Lower.IsNearlyZero()) return;

    // A two-degree FK seed is enough to distinguish the knee's bend side near
    // full extension. Fade it out before the normal animation reaches 8 deg.
    const double FlexDegrees = FMath::RadiansToDegrees(FMath::Acos(
        FMath::Clamp(FVector::DotProduct(Upper.GetSafeNormal(), Lower.GetSafeNormal()),
            -1.0, 1.0)));
    if (FlexDegrees >= 8.0) return;

    const FTransform KneeLocal = Knee.GetRelativeTransform(TargetGlobalPose[KneeParent]);
    FQuat RelativeToReference = (KneeLocal.GetRotation() *
        ReferenceLocal[Target.Knee].GetRotation().Inverse()).GetNormalized();
    if (RelativeToReference.W < 0.0)
    {
        RelativeToReference = FQuat(-RelativeToReference.X,
            -RelativeToReference.Y, -RelativeToReference.Z, -RelativeToReference.W);
    }
    FVector DeltaAxis;
    float DeltaAngle = 0.0f;
    RelativeToReference.ToAxisAndAngle(DeltaAxis, DeltaAngle);
    // A large local rotation is not a near-straight hinge seed, even if its
    // endpoint positions happen to line up after retargeting.
    if (DeltaAngle > FMath::DegreesToRadians(15.0f)) return;
    const double SignedBendDegrees = DeltaAngle <= UE_KINDA_SMALL_NUMBER
        ? 0.0
        : FMath::RadiansToDegrees(static_cast<double>(DeltaAngle) *
            FVector::DotProduct(DeltaAxis, Target.KneeBendAxisLocal));
    if (!FMath::IsFinite(SignedBendDegrees)) return;

    const double T = FMath::Clamp((8.0 - FlexDegrees) / 6.0, 0.0, 1.0);
    const double ExtensionWeight = T * T * (3.0 - 2.0 * T);
    // Near zero, taper continuously across a small wrong-side interval;
    // never try to mirror an already inverted knee as the prior trial did.
    const double SideT = FMath::Clamp((SignedBendDegrees + 0.5) / 0.5, 0.0, 1.0);
    const double SideWeight = SideT * SideT * (3.0 - 2.0 * SideT);
    const double AddedDegrees = FMath::Max(0.0,
        2.0 - FMath::Max(0.0, SignedBendDegrees)) * ExtensionWeight * SideWeight;
    if (AddedDegrees <= 0.001) return;

    const FVector OriginalFootLocation = Foot.GetLocation();
    const FQuat OriginalFootRotation = Foot.GetRotation();
    for (int32 Index = 0; Index < Target.KneeBranch.Num(); ++Index)
    {
        const int32 Bone = Target.KneeBranch[Index];
        const int32 Parent = Skeleton.GetParentIndex(Bone);
        if (!TargetGlobalPose.IsValidIndex(Bone) ||
            !TargetGlobalPose.IsValidIndex(Parent)) return;
        Target.ScratchGlobals[Index] = TargetGlobalPose[Bone];
        if (Bone != Target.Knee)
        {
            Target.ScratchLocals[Index] =
                TargetGlobalPose[Bone].GetRelativeTransform(TargetGlobalPose[Parent]);
        }
    }

    FTransform PrebentKnee = KneeLocal;
    PrebentKnee.SetRotation((FQuat(Target.KneeBendAxisLocal,
        FMath::DegreesToRadians(AddedDegrees)) * KneeLocal.GetRotation()).GetNormalized());
    TargetGlobalPose[Target.Knee] = PrebentKnee * TargetGlobalPose[KneeParent];
    for (int32 Index = 1; Index < Target.KneeBranch.Num(); ++Index)
    {
        const int32 Bone = Target.KneeBranch[Index];
        const int32 Parent = Skeleton.GetParentIndex(Bone);
        TargetGlobalPose[Bone] = Target.ScratchLocals[Index] * TargetGlobalPose[Parent];
        if (Bone == Target.Foot)
        {
            TargetGlobalPose[Bone].SetRotation(OriginalFootRotation);
        }
        TargetGlobalPose[Bone].NormalizeRotation();
    }

    // This is only an FK seed. Its small foot displacement is resolved by the
    // existing Post ABP IK against the unchanged authoring IK controller.
    const double LegLength = Upper.Size() + Lower.Size();
    bool bValid = FVector::Distance(TargetGlobalPose[Target.Foot].GetLocation(),
        OriginalFootLocation) <= LegLength * 0.03;
    for (const int32 Bone : Target.KneeBranch)
    {
        bValid &= TargetGlobalPose[Bone].IsValid();
    }
    if (!bValid)
    {
        for (int32 Index = 0; Index < Target.KneeBranch.Num(); ++Index)
        {
            TargetGlobalPose[Target.KneeBranch[Index]] = Target.ScratchGlobals[Index];
        }
    }
}

void FMMDPmxAuthoringIkTargetsOp::Run(
    FIKRetargetProcessor& Processor,
    double DeltaTime,
    const TArray<FTransform>& SourceGlobalPose,
    TArray<FTransform>& TargetGlobalPose)
{
    if (!bIsInitialized)
    {
        return;
    }

    const FRetargetSkeleton& SourceSkeleton =
        Processor.GetSkeleton(ERetargetSourceOrTarget::Source);
    const FTargetSkeleton& TargetSkeleton = Processor.GetTargetSkeleton();

    for (int32 Index = 0; Index < CachedTargets.Num(); ++Index)
    {
        if (!TargetGlobalPose.IsValidIndex(CachedTargets[Index].TargetController))
        {
            return;
        }

        const FTransform& RetargetedGoal =
            ChainRetargeters[Index].GenerateGoalTransform(
                nullptr,
                SourceGlobalPose,
                TargetGlobalPose,
                SourceSkeleton,
                TargetSkeleton);
        if (RetargetedGoal.ContainsNaN())
        {
            if (!bWarnedInvalidPose)
            {
                UE_LOG(LogMMDAuthoringIkTargets, Warning,
                    TEXT("MMD Authoring IK Targets skipped a non-finite UE5.8 retarget goal. The target pose was preserved."));
                bWarnedInvalidPose = true;
            }
            return;
        }

        ScratchGoals[Index] = RetargetedGoal;
    }

    // Resolve followers only after every raw goal for this frame exists. This
    // preserves the current foot-first result exactly while making PMX files
    // whose IK controllers are stored toe-first produce the same output.
    for (int32 Index = 0; Index < CachedTargets.Num(); ++Index)
    {
        // A PMX toe IK rotates the ankle only, so the goal it receives is
        // purely a foot-aim target. A retargeted source toe position aims the
        // ankle somewhere unrelated to the leg the ankle IK just solved, and
        // the solver answers with a large compensating ankle rotation. Aiming
        // at the ankle goal displaced by the FK toe vector reproduces the
        // pre-Post foot orientation instead and leaves nothing to inject.
        const int32 FootIndex = FollowerFootIndex.IsValidIndex(Index)
            ? FollowerFootIndex[Index] : INDEX_NONE;
        if (FootIndex != INDEX_NONE &&
            ScratchGoals.IsValidIndex(FootIndex) &&
            TargetGlobalPose.IsValidIndex(CachedTargets[Index].TargetEffector) &&
            TargetGlobalPose.IsValidIndex(CachedTargets[FootIndex].TargetEffector))
        {
            const FVector FKToe =
                TargetGlobalPose[CachedTargets[Index].TargetEffector].GetTranslation();
            const FVector FKAnkle =
                TargetGlobalPose[CachedTargets[FootIndex].TargetEffector].GetTranslation();
            FTransform Followed = ScratchGoals[FootIndex];
            Followed.SetTranslation(
                ScratchGoals[FootIndex].GetTranslation() + (FKToe - FKAnkle));
            ScratchGoals[Index] = Followed;
        }
    }

    for (int32 Index = 0; Index < CachedTargets.Num(); ++Index)
    {
        const FTransform ControllerRelativeToEffector =
            CachedTargets[Index].TargetControllerReference.GetRelativeTransform(
                CachedTargets[Index].TargetEffectorReference);
        const FVector Candidate =
            (ControllerRelativeToEffector * ScratchGoals[Index]).GetLocation();
        if (Candidate.ContainsNaN())
        {
            if (!bWarnedInvalidPose)
            {
                UE_LOG(LogMMDAuthoringIkTargets, Warning,
                    TEXT("MMD Authoring IK Targets produced a non-finite controller position. The target pose was preserved."));
                bWarnedInvalidPose = true;
            }
            return;
        }
        ScratchLocations[Index] = Candidate;
    }

    if (Settings.bEnableKneePrebend)
    {
        for (FCachedTarget& Target : CachedTargets)
        {
            ApplyKneePrebend(TargetSkeleton, Target, TargetGlobalPose);
        }
    }

    for (int32 Index = 0; Index < CachedTargets.Num(); ++Index)
    {
        const int32 TargetController = CachedTargets[Index].TargetController;
        FTransform Updated = TargetGlobalPose[TargetController];
        Updated.SetTranslation(ScratchLocations[Index]);
        TargetGlobalPose[TargetController] = Updated;
    }
}

void FMMDPmxAuthoringIkTargetsOp::CollectRetargetedBones(
    TSet<int32>& OutRetargetedBones) const
{
    for (const int32 BoneIndex : TargetBonesWritten)
    {
        OutRetargetedBones.Add(BoneIndex);
    }
}
