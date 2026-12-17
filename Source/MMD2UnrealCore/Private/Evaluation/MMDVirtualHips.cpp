#include "Evaluation/MMDVirtualHips.h"

namespace MMD
{
namespace
{
bool IsUniformTransform(const FTransform& Transform)
{
    const FVector Scale = Transform.GetScale3D();
    return Transform.IsValid() && Scale.X > UE_SMALL_NUMBER &&
        Scale.Equals(FVector(Scale.X), 1.e-4);
}

bool ValidateParentArray(const TArray<int32>& Parents)
{
    for (int32 Bone = 0; Bone < Parents.Num(); ++Bone)
    {
        if (Parents[Bone] < INDEX_NONE || Parents[Bone] >= Bone)
        {
            return false;
        }
    }
    return true;
}

bool BuildReferenceGlobalPose(const TArray<int32>& Parents,
    const TArray<FTransform>& LocalPose, TArray<FTransform>& OutGlobalPose)
{
    if (Parents.Num() != LocalPose.Num())
    {
        return false;
    }

    OutGlobalPose.SetNum(Parents.Num());
    for (int32 Bone = 0; Bone < Parents.Num(); ++Bone)
    {
        if (!IsUniformTransform(LocalPose[Bone]))
        {
            return false;
        }

        const int32 Parent = Parents[Bone];
        OutGlobalPose[Bone] = Parent == INDEX_NONE
            ? LocalPose[Bone]
            : LocalPose[Bone] * OutGlobalPose[Parent];
        OutGlobalPose[Bone].NormalizeRotation();
        if (!IsUniformTransform(OutGlobalPose[Bone]))
        {
            return false;
        }
    }
    return true;
}
}

bool FMMDVirtualHips::IsSourceDescendant(int32 Bone, int32 Ancestor) const
{
    while (SourceParents.IsValidIndex(Bone))
    {
        if (Bone == Ancestor)
        {
            return true;
        }
        Bone = SourceParents[Bone];
    }
    return false;
}

bool FMMDVirtualHips::IsTargetDescendant(int32 Bone, int32 Ancestor) const
{
    while (TargetParents.IsValidIndex(Bone))
    {
        if (Bone == Ancestor)
        {
            return true;
        }
        Bone = TargetParents[Bone];
    }
    return false;
}

bool FMMDVirtualHips::Initialize(
    const TArray<int32>& InSourceParents,
    int32 InSourceRoot,
    int32 InSourceBodyRoot,
    int32 InSourceUpperBody,
    int32 InSourceLowerBody,
    const TArray<int32>& InTargetParents,
    int32 InTargetRoot,
    int32 InTargetPelvis)
{
    SourceParents.Reset();
    TargetParents.Reset();
    TargetPelvisDescendants.Reset();
    SourceReferenceGlobalPose.Reset();
    TargetReferenceGlobalPose.Reset();
    WorkingTargetGlobalPose.Reset();
    ReferenceHips = CurrentHips = FTransform::Identity;
    TranslationScale = 1.0;
    SourceRoot = SourceBodyRoot = SourceUpperBody = SourceLowerBody = INDEX_NONE;
    TargetRoot = TargetPelvis = INDEX_NONE;

    if (!ValidateParentArray(InSourceParents) || !ValidateParentArray(InTargetParents) ||
        !InSourceParents.IsValidIndex(InSourceRoot) ||
        !InSourceParents.IsValidIndex(InSourceBodyRoot) ||
        !InSourceParents.IsValidIndex(InSourceUpperBody) ||
        !InSourceParents.IsValidIndex(InSourceLowerBody) ||
        !InTargetParents.IsValidIndex(InTargetRoot) ||
        !InTargetParents.IsValidIndex(InTargetPelvis))
    {
        return false;
    }

    SourceParents = InSourceParents;
    TargetParents = InTargetParents;
    SourceRoot = InSourceRoot;
    SourceBodyRoot = InSourceBodyRoot;
    SourceUpperBody = InSourceUpperBody;
    SourceLowerBody = InSourceLowerBody;
    TargetRoot = InTargetRoot;
    TargetPelvis = InTargetPelvis;

    // The MMD body root must own two independent body branches. The lower branch
    // is the only source of hips rotation; the upper branch remains an FK child
    // of the synthesized target pelvis.
    if (!IsSourceDescendant(SourceBodyRoot, SourceRoot) ||
        SourceBodyRoot == SourceUpperBody || SourceBodyRoot == SourceLowerBody ||
        !IsSourceDescendant(SourceUpperBody, SourceBodyRoot) ||
        !IsSourceDescendant(SourceLowerBody, SourceBodyRoot) ||
        IsSourceDescendant(SourceUpperBody, SourceLowerBody) ||
        IsSourceDescendant(SourceLowerBody, SourceUpperBody) ||
        !IsTargetDescendant(TargetPelvis, TargetRoot))
    {
        SourceParents.Reset();
        TargetParents.Reset();
        return false;
    }

    for (int32 Bone = 0; Bone < TargetParents.Num(); ++Bone)
    {
        if (Bone != TargetPelvis && IsTargetDescendant(Bone, TargetPelvis))
        {
            TargetPelvisDescendants.Add(Bone);
        }
    }

    SourceReferenceGlobalPose.SetNum(SourceParents.Num());
    TargetReferenceGlobalPose.SetNum(TargetParents.Num());
    WorkingTargetGlobalPose.SetNum(TargetParents.Num());
    return true;
}

bool FMMDVirtualHips::Evaluate(
    const TArray<FTransform>& SourceLocalRetargetPose,
    const TArray<FTransform>& TargetLocalRetargetPose,
    const TArray<FTransform>& SourceGlobalPose,
    const FVector& TranslationOffset,
    TArray<FTransform>& InOutTargetGlobalPose)
{
    if (SourceRoot == INDEX_NONE || TargetPelvis == INDEX_NONE || TranslationOffset.ContainsNaN() ||
        SourceGlobalPose.Num() != SourceParents.Num() ||
        InOutTargetGlobalPose.Num() != TargetParents.Num() ||
        !BuildReferenceGlobalPose(SourceParents, SourceLocalRetargetPose, SourceReferenceGlobalPose) ||
        !BuildReferenceGlobalPose(TargetParents, TargetLocalRetargetPose, TargetReferenceGlobalPose))
    {
        return false;
    }

    for (const FTransform& Transform : SourceGlobalPose)
    {
        if (!IsUniformTransform(Transform))
        {
            return false;
        }
    }

    const FTransform& SourceReferenceRoot = SourceReferenceGlobalPose[SourceRoot];
    const FTransform& TargetReferenceRoot = TargetReferenceGlobalPose[TargetRoot];
    ReferenceHips = SourceReferenceGlobalPose[SourceLowerBody];
    CurrentHips = SourceGlobalPose[SourceLowerBody];
    const FTransform& TargetReferencePelvis = TargetReferenceGlobalPose[TargetPelvis];

    const double SourceHeight = FMath::Abs(
        ReferenceHips.GetTranslation().Z - SourceReferenceRoot.GetTranslation().Z);
    const double TargetHeight = FMath::Abs(
        TargetReferencePelvis.GetTranslation().Z - TargetReferenceRoot.GetTranslation().Z);
    if (SourceHeight <= UE_SMALL_NUMBER || TargetHeight <= UE_SMALL_NUMBER)
    {
        return false;
    }
    TranslationScale = FMath::Clamp(TargetHeight / SourceHeight, 0.05, 20.0);

    // LowerBody already contains the accumulated Center/Groove/root motion in
    // component space. Its own rotation is the missing hips rotation that a
    // standard humanoid skeleton expects above both spine and thighs.
    const FVector SourceTranslationDelta =
        CurrentHips.GetTranslation() - ReferenceHips.GetTranslation();
    FVector TargetPelvisTranslation = TargetReferencePelvis.GetTranslation() +
        SourceTranslationDelta * TranslationScale + TranslationOffset;

    FQuat RotationDelta = CurrentHips.GetRotation() * ReferenceHips.GetRotation().Inverse();
    RotationDelta.Normalize();
    FQuat TargetPelvisRotation = RotationDelta * TargetReferencePelvis.GetRotation();
    TargetPelvisRotation.Normalize();

    FTransform TargetPelvisTransform(
        TargetPelvisRotation,
        TargetPelvisTranslation,
        TargetReferencePelvis.GetScale3D());
    if (!IsUniformTransform(TargetPelvisTransform))
    {
        return false;
    }

    // Work on a copy and commit only after all target descendants were rebuilt.
    WorkingTargetGlobalPose = InOutTargetGlobalPose;
    WorkingTargetGlobalPose[TargetPelvis] = TargetPelvisTransform;
    for (const int32 Bone : TargetPelvisDescendants)
    {
        const int32 Parent = TargetParents[Bone];
        if (!WorkingTargetGlobalPose.IsValidIndex(Parent) ||
            !TargetLocalRetargetPose.IsValidIndex(Bone))
        {
            return false;
        }
        WorkingTargetGlobalPose[Bone] =
            TargetLocalRetargetPose[Bone] * WorkingTargetGlobalPose[Parent];
        WorkingTargetGlobalPose[Bone].NormalizeRotation();
        if (!IsUniformTransform(WorkingTargetGlobalPose[Bone]))
        {
            return false;
        }
    }

    InOutTargetGlobalPose[TargetPelvis] = WorkingTargetGlobalPose[TargetPelvis];
    for (const int32 Bone : TargetPelvisDescendants)
    {
        InOutTargetGlobalPose[Bone] = WorkingTargetGlobalPose[Bone];
    }
    return true;
}
}
