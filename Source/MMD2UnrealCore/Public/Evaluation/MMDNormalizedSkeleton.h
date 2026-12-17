#pragma once

#include "MMDParseResult.h"
#include "PMX/MMDPmxTypes.h"
#include "Semantic/MMDBoneSemantic.h"

namespace MMD
{
struct FMMDNormalizedIkLink
{
    int32 BoneIndex = INDEX_NONE;
    bool bHasLimit = false;
    FVector3f LimitMin = FVector3f::ZeroVector;
    FVector3f LimitMax = FVector3f::ZeroVector;
};

struct FMMDNormalizedBone
{
    int32 SourceIndex = INDEX_NONE;
    FString SourceNameJP;
    FString SourceNameEN;
    FName AssetName;
    int32 ParentIndex = INDEX_NONE;
    FVector3f SourcePosition = FVector3f::ZeroVector;
    FVector3f RefLocalTranslation = FVector3f::ZeroVector;
    int32 TransformLayer = 0;
    EPmxBoneFlags Flags = EPmxBoneFlags::Enabled;
    int32 AppendParentIndex = INDEX_NONE;
    float AppendRatio = 0.0f;
    FVector3f FixedAxis = FVector3f::ZeroVector;
    int32 IkTargetIndex = INDEX_NONE;
    int32 IkLoopCount = 0;
    float IkAngleLimit = 0.0f;
    TArray<FMMDNormalizedIkLink> IkLinks;
    FMMDBoneSemanticMapping SemanticMapping;
};

struct MMD2UNREALCORE_API FMMDNormalizedSkeleton
{
    TArray<FMMDNormalizedBone> Bones;
    TArray<int32> SourceToNormalized;
    bool bGeneratedRoot = false;

    static FMMDParseResult Build(const FMMDPmxModel& Model, FMMDNormalizedSkeleton& OutSkeleton);
    int32 FindBySourceName(const FString& SourceNameJP) const;
    int32 FindBySemantic(EMMDBoneSemantic Semantic, EMMDSide Side = EMMDSide::Center,
        EMMDBoneRole Role = EMMDBoneRole::Deform) const;
};
}
