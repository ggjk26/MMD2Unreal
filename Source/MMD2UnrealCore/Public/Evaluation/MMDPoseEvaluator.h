#pragma once

#include "Evaluation/MMDNormalizedSkeleton.h"
#include "Math/MMDCoordinateConverter.h"
#include "VMD/MMDVmdTypes.h"

namespace MMD
{
struct FMMDPoseEvaluationStats
{
    int32 MatchedBoneTracks = 0;
    int32 UnmatchedBoneTracks = 0;
    int32 SolvedIkChains = 0;
    bool bAutoLegIkDetected = false;
    bool bAutoHandIkDetected = false;
};

enum class EMMDIkOverrideMode : uint8
{
    Auto,
    Enabled,
    Disabled
};

class MMD2UNREALCORE_API FMMDPoseEvaluator
{
public:
    FMMDPoseEvaluator(const FMMDNormalizedSkeleton& InSkeleton, const FMMDVmdMotion& InMotion,
        FMMDCoordinateSettings InCoordinateSettings = {},
        EMMDIkOverrideMode InLegIkMode = EMMDIkOverrideMode::Enabled,
        EMMDIkOverrideMode InHandIkMode = EMMDIkOverrideMode::Enabled);

    void Evaluate(double SourceFrame, TArray<FTransform>& OutUnrealLocalPose) const;
    /** AMAP5-compatible raw VMD sampling. PMX grants/IK stay in the post-process AnimBP. */
    void EvaluateRaw(double SourceFrame, TArray<FTransform>& OutUnrealLocalPose) const;
    const FMMDPoseEvaluationStats& GetStats() const { return Stats; }

private:
    struct FBoneTrack
    {
        TArray<FMMDVmdBoneKey> Keys;
    };

    struct FMmdPose
    {
        TArray<FVector3f> LocalTranslations;
        TArray<FQuat> LocalRotations;
        TArray<FVector3f> GlobalPositions;
        TArray<FQuat> GlobalRotations;
    };

    void EvaluateTrack(int32 BoneIndex, double SourceFrame, FVector3f& OutTranslation, FQuat& OutRotation) const;
    bool IsIkEnabled(const FMMDNormalizedBone& IkBone, double SourceFrame) const;
    bool IsIkChainAutoDetected(const FMMDNormalizedBone& IkBone) const;
    bool IsLegIkName(const FString& Name) const;
    bool IsHandIkName(const FString& Name) const;
    void RecomputeGlobals(FMmdPose& Pose) const;
    void ApplyDeformation(FMmdPose& Pose, double SourceFrame) const;

    const FMMDNormalizedSkeleton& Skeleton;
    TMap<int32, FBoneTrack> BoneTracks;
    TArray<FMMDVmdIkKey> IkKeys;
    FMMDCoordinateConverter Converter;
    EMMDIkOverrideMode LegIkMode = EMMDIkOverrideMode::Enabled;
    EMMDIkOverrideMode HandIkMode = EMMDIkOverrideMode::Enabled;
    mutable FMMDPoseEvaluationStats Stats;
};
}
