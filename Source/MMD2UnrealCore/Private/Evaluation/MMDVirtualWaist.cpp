#include "Evaluation/MMDVirtualWaist.h"

namespace MMD
{
namespace
{
bool IsUniformTransform(const FTransform& Transform)
{
    const FVector Scale = Transform.GetScale3D();
    // Non-uniform scale can introduce shear when folding a rotated virtual
    // parent. FTransform (and VMD) cannot represent that result faithfully.
    return Transform.IsValid() && Scale.X > UE_SMALL_NUMBER &&
        Scale.Equals(FVector(Scale.X), 1.e-4);
}
}

bool FMMDVirtualWaist::IsDescendant(int32 Bone, int32 Ancestor) const
{
    while (Parents.IsValidIndex(Bone))
    {
        if (Bone == Ancestor) return true;
        Bone = Parents[Bone];
    }
    return false;
}

bool FMMDVirtualWaist::Initialize(const TArray<int32>& InParents, int32 InBodyRoot,
    int32 InUpperBody, int32 InLowerBody)
{
    Parents.Reset();
    BodyBones.Reset();
    ReferenceGlobalPose.Reset();
    WorkingGlobalPose.Reset();
    BodyRoot = UpperBody = LowerBody = INDEX_NONE;
    ReferenceWaist = CurrentWaist = FTransform::Identity;
    if (!InParents.IsValidIndex(InBodyRoot) || !InParents.IsValidIndex(InUpperBody) ||
        !InParents.IsValidIndex(InLowerBody)) return false;
    for (int32 Bone = 0; Bone < InParents.Num(); ++Bone)
    {
        // Parent-first ordering also rejects cycles and out-of-range parents.
        if (InParents[Bone] < INDEX_NONE || InParents[Bone] >= Bone) return false;
    }
    Parents = InParents;
    if (InBodyRoot == InUpperBody || InBodyRoot == InLowerBody ||
        !IsDescendant(InUpperBody, InBodyRoot) || !IsDescendant(InLowerBody, InBodyRoot) ||
        IsDescendant(InUpperBody, InLowerBody) || IsDescendant(InLowerBody, InUpperBody))
    {
        Parents.Reset();
        return false;
    }
    BodyRoot = InBodyRoot;
    UpperBody = InUpperBody;
    LowerBody = InLowerBody;
    for (int32 Bone = 0; Bone < Parents.Num(); ++Bone)
        if (IsDescendant(Bone, BodyRoot)) BodyBones.Add(Bone);
    ReferenceGlobalPose.SetNum(Parents.Num());
    WorkingGlobalPose.SetNum(Parents.Num());
    return true;
}

bool FMMDVirtualWaist::Evaluate(const TArray<FTransform>& LocalRetargetPose,
    const FVector& PivotOffset, TArray<FTransform>& InOutGlobalPose)
{
    if (BodyRoot == INDEX_NONE || LocalRetargetPose.Num() != Parents.Num() ||
        InOutGlobalPose.Num() != Parents.Num() || PivotOffset.ContainsNaN()) return false;

    // Read the current retarget pose, not a cached mesh reference pose. This
    // preserves the meaning of edits and runtime retarget-pose switches.
    for (int32 Bone = 0; Bone < Parents.Num(); ++Bone)
    {
        if (!IsUniformTransform(LocalRetargetPose[Bone])) return false;
        ReferenceGlobalPose[Bone] = Parents[Bone] == INDEX_NONE ? LocalRetargetPose[Bone]
            : LocalRetargetPose[Bone] * ReferenceGlobalPose[Parents[Bone]];
        if (!IsUniformTransform(ReferenceGlobalPose[Bone])) return false;
    }
    const FTransform Driver = InOutGlobalPose[BodyRoot];
    if (!IsUniformTransform(Driver)) return false;
    const FTransform& BodyReference = ReferenceGlobalPose[BodyRoot];
    const FVector Upper = ReferenceGlobalPose[UpperBody].GetTranslation();
    const FVector Lower = ReferenceGlobalPose[LowerBody].GetTranslation();
    FVector WaistPosition(Lower.X, Lower.Y, Lower.Z - FMath::Abs(Upper.Z - Lower.Z));
    WaistPosition += PivotOffset; // target component space, centimetres
    ReferenceWaist = FTransform(BodyReference.GetRotation(), WaistPosition, BodyReference.GetScale3D());

    // Keep the already-retargeted translation delta and rotation, but apply
    // them ABOUT the virtual waist, not about Center. Do not calculate a
    // second source/target height ratio or multiply the parent's delta twice.
    CurrentWaist = FTransform(Driver.GetRotation(),
        WaistPosition + Driver.GetTranslation() - BodyReference.GetTranslation(), Driver.GetScale3D());
    if (!IsUniformTransform(ReferenceWaist) || !IsUniformTransform(CurrentWaist)) return false;
    for (const int32 Bone : BodyBones)
    {
        if (Bone == BodyRoot || Bone == UpperBody || Bone == LowerBody)
        {
            // The upper and lower branch roots are virtual children of waist.
            // Also carry the real Center by its waist-relative offset: this
            // folds the virtual parent's movement into an existing track and
            // keeps the original branch-local translations intact on export.
            WorkingGlobalPose[Bone] = ReferenceGlobalPose[Bone].GetRelativeTransform(ReferenceWaist) * CurrentWaist;
        }
        else
        {
            WorkingGlobalPose[Bone] = LocalRetargetPose[Bone] * WorkingGlobalPose[Parents[Bone]];
        }
        WorkingGlobalPose[Bone].NormalizeRotation();
        if (!IsUniformTransform(WorkingGlobalPose[Bone])) return false;
    }
    // Commit only after the whole body has been evaluated successfully. The
    // original pose length, indices, parents and non-body branches are intact.
    for (const int32 Bone : BodyBones) InOutGlobalPose[Bone] = WorkingGlobalPose[Bone];
    return true;
}
}
