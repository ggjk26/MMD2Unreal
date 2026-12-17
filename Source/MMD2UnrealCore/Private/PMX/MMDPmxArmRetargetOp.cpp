#include "PMX/MMDPmxArmRetargetOp.h"
#include "IKRigLogger.h"
#include "Retargeter/IKRetargetProcessor.h"
#include "Semantic/MMDBoneSemanticRegistry.h"

namespace
{
bool DescendsFrom(const FRetargetSkeleton& Skeleton, int32 Bone, int32 Root)
{
    for (; Bone != INDEX_NONE; Bone = Skeleton.GetParentIndex(Bone))
        if (Bone == Root) return true;
    return false;
}
}

void FMMDPmxArmRetargetSettings::CopySettingsAtRuntime(const FIKRetargetOpSettingsBase* Other)
{
    bEnabled = Other->bEnabled;
    LODThreshold = Other->LODThreshold;
    bDebugDraw = Other->bDebugDraw;
    HandContactAlpha = static_cast<const FMMDPmxArmRetargetSettings*>(Other)->HandContactAlpha;
}

bool FMMDPmxArmRetargetOp::Initialize(const FIKRetargetProcessor& Processor,
    const FRetargetSkeleton& SourceSkeleton, const FTargetSkeleton& TargetSkeleton,
    const FIKRetargetOpBase* ParentOp, FIKRigLogger& Log)
{
    Source.Reset(); Target.Reset();
    SourcePalm.Reset(); TargetPalm.Reset();
    for (int32 Side = 0; Side < 2; ++Side) { ArmBranches[Side].Reset(); HandBranches[Side].Reset(); }
    bIsInitialized = false;
    if (Settings.SourceBones.Num() != 7 || Settings.TargetBones.Num() != 7) return false;
    for (int32 Index = 0; Index < 7; ++Index)
    {
        Source.Add(SourceSkeleton.FindBoneIndexByName(Settings.SourceBones[Index]));
        Target.Add(TargetSkeleton.FindBoneIndexByName(Settings.TargetBones[Index]));
        if (Source.Last() == INDEX_NONE || Target.Last() == INDEX_NONE) return false;
    }
    for (int32 Side = 0; Side < 2; ++Side)
    {
        const int32 Base = 1 + Side * 3;
        if (!DescendsFrom(TargetSkeleton, Target[Base + 1], Target[Base]) ||
            !DescendsFrom(TargetSkeleton, Target[Base + 2], Target[Base + 1]))
        {
            Log.LogError(NSLOCTEXT("MMD2Unreal", "ArmRetargetHierarchy", "MMD Anatomical Arms requires upper arm -> elbow -> wrist ancestry."));
            return false;
        }
        for (int32 Bone = 0; Bone < TargetSkeleton.BoneNames.Num(); ++Bone)
        {
            if (DescendsFrom(TargetSkeleton, Bone, Target[Base])) ArmBranches[Side].Add(Bone);
            if (Bone != Target[Base + 2] && DescendsFrom(TargetSkeleton, Bone, Target[Base + 2]))
            {
                for (int32 Ancestor = Bone; Ancestor != Target[Base + 2] && Ancestor != INDEX_NONE;
                    Ancestor = TargetSkeleton.GetParentIndex(Ancestor))
                {
                    const auto Mapping = MMD::FMMDBoneSemanticRegistry::ResolveJapaneseName(TargetSkeleton.BoneNames[Ancestor].ToString());
                    if (Mapping.Semantic.Semantic == EMMDBoneSemantic::Finger)
                    {
                        HandBranches[Side].Add(Bone);
                        break;
                    }
                }
            }
        }
    }
    if (Settings.SourcePalmBones.Num() == 4 && Settings.TargetPalmBones.Num() == 4)
        for (int32 Index = 0; Index < 4; ++Index)
        {
            SourcePalm.Add(SourceSkeleton.FindBoneIndexByName(Settings.SourcePalmBones[Index]));
            TargetPalm.Add(TargetSkeleton.FindBoneIndexByName(Settings.TargetPalmBones[Index]));
        }
    bIsInitialized = true;
    return true;
}

void FMMDPmxArmRetargetOp::Run(FIKRetargetProcessor& Processor, double DeltaTime,
    const TArray<FTransform>& SourceGlobalPose, TArray<FTransform>& TargetGlobalPose)
{
    if (!bIsInitialized) return;
    const FRetargetSkeleton& SourceSkeleton = Processor.GetSkeleton(ERetargetSourceOrTarget::Source);
    const FTargetSkeleton& Skeleton = Processor.GetTargetSkeleton();
    const auto& SourceRef = SourceSkeleton.RetargetPoses.GetGlobalRetargetPose();
    const auto& TargetRef = Skeleton.RetargetPoses.GetGlobalRetargetPose();
    const auto& TargetLocalRef = Skeleton.RetargetPoses.GetLocalRetargetPose();
    if (SourceGlobalPose.Num() != SourceRef.Num() || TargetGlobalPose.Num() != TargetRef.Num()) return;
    for (int32 Index = 0; Index < 7; ++Index)
        if (!SourceGlobalPose[Source[Index]].IsValid() || !TargetGlobalPose[Target[Index]].IsValid()) return;

    // Preserve the already-retargeted fingers while removing FK interpolation
    // from twist/IK/helper branches. Their authored local input is zero motion;
    // the existing Post ABP remains responsible for Grant and CCD output.
    TArray<FTransform> FingerLocals[2];
    for (int32 Side = 0; Side < 2; ++Side)
        for (int32 Bone : HandBranches[Side])
            FingerLocals[Side].Add(Skeleton.GetLocalTransformOfSingleBone(Bone, TargetGlobalPose));

    FVector Shoulder[2], Elbow[2], Wrist[2];
    FQuat Rotation[2][3];
    double UpperLength[2], LowerLength[2];
    double SourceArmLength = 0.0, TargetArmLength = 0.0;
    for (int32 Side = 0; Side < 2; ++Side)
    {
        const int32 Base = 1 + Side * 3;
        UpperLength[Side] = FVector::Distance(TargetRef[Target[Base]].GetLocation(), TargetRef[Target[Base + 1]].GetLocation());
        LowerLength[Side] = FVector::Distance(TargetRef[Target[Base + 1]].GetLocation(), TargetRef[Target[Base + 2]].GetLocation());
        if (UpperLength[Side] < UE_KINDA_SMALL_NUMBER || LowerLength[Side] < UE_KINDA_SMALL_NUMBER) return;
        TargetArmLength += UpperLength[Side] + LowerLength[Side];
        SourceArmLength += FVector::Distance(SourceRef[Source[Base]].GetLocation(), SourceRef[Source[Base + 1]].GetLocation()) +
            FVector::Distance(SourceRef[Source[Base + 1]].GetLocation(), SourceRef[Source[Base + 2]].GetLocation());
        for (int32 Joint = 0; Joint < 3; ++Joint)
            Rotation[Side][Joint] = (SourceGlobalPose[Source[Base + Joint]].GetRotation() *
                SourceRef[Source[Base + Joint]].GetRotation().Inverse() * TargetRef[Target[Base + Joint]].GetRotation()).GetNormalized();
        const int32 Parent = Skeleton.GetParentIndex(Target[Base]);
        if (Parent == INDEX_NONE) return;
        Shoulder[Side] = (TargetLocalRef[Target[Base]] * TargetGlobalPose[Parent]).GetLocation();
        const FQuat UpperDelta = Rotation[Side][0] * TargetRef[Target[Base]].GetRotation().Inverse();
        const FQuat LowerDelta = Rotation[Side][1] * TargetRef[Target[Base + 1]].GetRotation().Inverse();
        Elbow[Side] = Shoulder[Side] + UpperDelta.RotateVector(TargetRef[Target[Base + 1]].GetLocation() - TargetRef[Target[Base]].GetLocation());
        Wrist[Side] = Elbow[Side] + LowerDelta.RotateVector(TargetRef[Target[Base + 2]].GetLocation() - TargetRef[Target[Base + 1]].GetLocation());
    }
    if (SourceArmLength < UE_KINDA_SMALL_NUMBER) return;

    // Close-hand gestures use a common midpoint. Independent shoulder-relative
    // scaling otherwise retains the wider/narrower target shoulder separation.
    const double Scale = TargetArmLength / SourceArmLength;
    double PalmScale = Scale;
    if (SourcePalm.Num() == 4 && TargetPalm.Num() == 4 &&
        !SourcePalm.Contains(INDEX_NONE) && !TargetPalm.Contains(INDEX_NONE))
    {
        double SourceWidth = 0.0, TargetWidth = 0.0;
        for (int32 Side = 0; Side < 2; ++Side)
        {
            SourceWidth += FVector::Distance(SourceRef[SourcePalm[Side * 2]].GetLocation(), SourceRef[SourcePalm[Side * 2 + 1]].GetLocation());
            TargetWidth += FVector::Distance(TargetRef[TargetPalm[Side * 2]].GetLocation(), TargetRef[TargetPalm[Side * 2 + 1]].GetLocation());
        }
        if (SourceWidth > UE_KINDA_SMALL_NUMBER && TargetWidth > UE_KINDA_SMALL_NUMBER) PalmScale = TargetWidth / SourceWidth;
    }
    const FTransform& SourceChest = SourceGlobalPose[Source[0]];
    const FTransform& TargetChest = TargetGlobalPose[Target[0]];
    // Compare in reference component axes, not the unrelated Manny/PMX local
    // chest axes. Remove only the animated chest rotation on each skeleton.
    const FQuat SourceChestDelta = (SourceChest.GetRotation() * SourceRef[Source[0]].GetRotation().Inverse()).GetNormalized();
    const FQuat TargetChestDelta = (TargetChest.GetRotation() * TargetRef[Target[0]].GetRotation().Inverse()).GetNormalized();
    const FVector SourceLeft = SourceChestDelta.UnrotateVector(SourceGlobalPose[Source[3]].GetLocation() - SourceChest.GetLocation());
    const FVector SourceRight = SourceChestDelta.UnrotateVector(SourceGlobalPose[Source[6]].GetLocation() - SourceChest.GetLocation());
    const double Separation = FVector::Distance(SourceLeft, SourceRight);
    const double ContactRange = SourceArmLength * 0.18;
    double Contact = FMath::Clamp((ContactRange - Separation) / (ContactRange * 0.6), 0.0, 1.0);
    Contact = Contact * Contact * (3.0 - 2.0 * Contact) * FMath::Clamp(Settings.HandContactAlpha, 0.0f, 1.0f);
    const FVector SourceMidRef = (SourceRef[Source[3]].GetLocation() + SourceRef[Source[6]].GetLocation()) * 0.5 - SourceRef[Source[0]].GetLocation();
    const FVector TargetMidRef = (TargetRef[Target[3]].GetLocation() + TargetRef[Target[6]].GetLocation()) * 0.5 - TargetRef[Target[0]].GetLocation();
    const FVector Mid = TargetMidRef + ((SourceLeft + SourceRight) * 0.5 - SourceMidRef) * Scale;
    const FVector HalfSpan = (SourceLeft - SourceRight) * (0.5 * PalmScale);

    for (int32 Side = 0; Side < 2; ++Side)
    {
        const int32 Base = 1 + Side * 3;
        const FVector Goal = FMath::Lerp(Wrist[Side], TargetChest.GetLocation() + TargetChestDelta.RotateVector(Mid + (Side == 0 ? HalfSpan : -HalfSpan)), Contact);
        if (Contact > UE_SMALL_NUMBER && !Goal.Equals(Wrist[Side], 1.e-4))
        {
            const FVector ToGoal = Goal - Shoulder[Side];
            FVector Direction = ToGoal.GetSafeNormal();
            if (Direction.IsNearlyZero()) Direction = (Wrist[Side] - Shoulder[Side]).GetSafeNormal();
            const double A = UpperLength[Side], B = LowerLength[Side];
            const double Distance = FMath::Clamp(ToGoal.Size(), FMath::Abs(A - B) + 1.e-4, A + B - 1.e-4);
            FVector Bend = Elbow[Side] - Shoulder[Side];
            Bend = (Bend - Direction * FVector::DotProduct(Bend, Direction)).GetSafeNormal();
            if (Bend.IsNearlyZero())
            {
                // Stable plane for a straight resting arm; no arbitrary large bend.
                FVector Other;
                Direction.FindBestAxisVectors(Bend, Other);
            }
            const double Along = (A * A + Distance * Distance - B * B) / (2.0 * Distance);
            const FVector NewElbow = Shoulder[Side] + Direction * Along + Bend * FMath::Sqrt(FMath::Max(0.0, A * A - Along * Along));
            const FVector NewWrist = Shoulder[Side] + Direction * Distance;
            Rotation[Side][0] = (FQuat::FindBetweenNormals((Elbow[Side] - Shoulder[Side]).GetSafeNormal(), (NewElbow - Shoulder[Side]).GetSafeNormal()) * Rotation[Side][0]).GetNormalized();
            Rotation[Side][1] = (FQuat::FindBetweenNormals((Wrist[Side] - Elbow[Side]).GetSafeNormal(), (NewWrist - NewElbow).GetSafeNormal()) * Rotation[Side][1]).GetNormalized();
        }

        for (int32 Bone : ArmBranches[Side])
        {
            const int32 Parent = Skeleton.GetParentIndex(Bone);
            if (Parent == INDEX_NONE) continue;
            FTransform Local = TargetLocalRef[Bone];
            const int32 Finger = HandBranches[Side].Find(Bone);
            if (Finger != INDEX_NONE) Local = FingerLocals[Side][Finger];
            TargetGlobalPose[Bone] = Local * TargetGlobalPose[Parent];
            for (int32 Joint = 0; Joint < 3; ++Joint)
                if (Bone == Target[Base + Joint]) TargetGlobalPose[Bone].SetRotation(Rotation[Side][Joint]);
            TargetGlobalPose[Bone].NormalizeRotation();
        }
    }
}
