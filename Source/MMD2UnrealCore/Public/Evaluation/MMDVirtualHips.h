#pragma once

#include "CoreMinimal.h"

namespace MMD
{
/**
 * Builds a transient hips transform for PMX -> humanoid retargeting.
 *
 * MMD commonly stores whole-body translation on Center/Groove while lower-body
 * rotation lives on a separate Pelvis branch. Humanoid rigs such as Manny expect
 * one hips/pelvis parent for both the spine and legs. This helper synthesizes
 * that missing parent at runtime without adding or reparenting skeleton bones.
 */
class MMD2UNREALCORE_API FMMDVirtualHips
{
public:
    bool Initialize(
        const TArray<int32>& InSourceParents,
        int32 InSourceRoot,
        int32 InSourceBodyRoot,
        int32 InSourceUpperBody,
        int32 InSourceLowerBody,
        const TArray<int32>& InTargetParents,
        int32 InTargetRoot,
        int32 InTargetPelvis);

    /**
     * Writes a synthesized target pelvis and rebuilds its descendants from the
     * target retarget pose before FK executes. SourceLowerBody supplies the hips
     * rotation and its global motion already includes Center/Groove translation.
     * Failure leaves InOutTargetGlobalPose unchanged.
     */
    bool Evaluate(
        const TArray<FTransform>& SourceLocalRetargetPose,
        const TArray<FTransform>& TargetLocalRetargetPose,
        const TArray<FTransform>& SourceGlobalPose,
        const FVector& TranslationOffset,
        TArray<FTransform>& InOutTargetGlobalPose);

    const FTransform& GetReferenceHips() const { return ReferenceHips; }
    const FTransform& GetCurrentHips() const { return CurrentHips; }
    double GetTranslationScale() const { return TranslationScale; }

private:
    bool IsSourceDescendant(int32 Bone, int32 Ancestor) const;
    bool IsTargetDescendant(int32 Bone, int32 Ancestor) const;

    TArray<int32> SourceParents;
    TArray<int32> TargetParents;
    TArray<int32> TargetPelvisDescendants;
    TArray<FTransform> SourceReferenceGlobalPose;
    TArray<FTransform> TargetReferenceGlobalPose;
    TArray<FTransform> WorkingTargetGlobalPose;

    int32 SourceRoot = INDEX_NONE;
    int32 SourceBodyRoot = INDEX_NONE;
    int32 SourceUpperBody = INDEX_NONE;
    int32 SourceLowerBody = INDEX_NONE;
    int32 TargetRoot = INDEX_NONE;
    int32 TargetPelvis = INDEX_NONE;

    FTransform ReferenceHips = FTransform::Identity;
    FTransform CurrentHips = FTransform::Identity;
    double TranslationScale = 1.0;
};
}
