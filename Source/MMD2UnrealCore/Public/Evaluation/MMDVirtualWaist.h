#pragma once

#include "CoreMinimal.h"

namespace MMD
{
/** Transient virtual parenting; never adds a bone to the input/output skeleton. */
class MMD2UNREALCORE_API FMMDVirtualWaist
{
public:
    bool Initialize(const TArray<int32>& InParents, int32 InBodyRoot,
        int32 InUpperBody, int32 InLowerBody);

    /** Input body root is the current Pelvis Motion result. Must run before FK.
     * Rebuilds body branches, then folds the virtual pivot into the real body
     * root so local output can use the ORIGINAL parents without losing motion.
     * Failure leaves InOutGlobalPose unchanged. Reference pose can change each frame.
     */
    bool Evaluate(const TArray<FTransform>& LocalRetargetPose, const FVector& PivotOffset,
        TArray<FTransform>& InOutGlobalPose);

    const FTransform& GetReferenceWaist() const { return ReferenceWaist; }
    const FTransform& GetCurrentWaist() const { return CurrentWaist; }

private:
    bool IsDescendant(int32 Bone, int32 Ancestor) const;
    TArray<int32> Parents;
    TArray<int32> BodyBones;
    TArray<FTransform> ReferenceGlobalPose;
    TArray<FTransform> WorkingGlobalPose;
    int32 BodyRoot = INDEX_NONE;
    int32 UpperBody = INDEX_NONE;
    int32 LowerBody = INDEX_NONE;
    FTransform ReferenceWaist = FTransform::Identity;
    FTransform CurrentWaist = FTransform::Identity;
};
}
