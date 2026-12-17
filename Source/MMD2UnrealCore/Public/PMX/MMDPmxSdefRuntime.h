#pragma once

#include "CoreMinimal.h"
#include "Animation/AnimNodeBase.h"
#include "BoneContainer.h"
#include "Engine/AssetUserData.h"
#include "MMDPmxSdefRuntime.generated.h"

USTRUCT()
struct MMD2UNREALCORE_API FMMDPmxSdefRuntimeSample
{
    GENERATED_BODY()

    UPROPERTY() FQuat Rotation = FQuat::Identity;
    UPROPERTY() FName Curve = NAME_None;
    UPROPERTY() TArray<float> BasisWeights;
};

USTRUCT()
struct MMD2UNREALCORE_API FMMDPmxSdefRuntimePair
{
    GENERATED_BODY()

    UPROPERTY() FName Bone0 = NAME_None;
    UPROPERTY() FName Bone1 = NAME_None;
    UPROPERTY() FQuat ReferenceComponentRotation0 = FQuat::Identity;
    UPROPERTY() FQuat ReferenceComponentRotation1 = FQuat::Identity;
    UPROPERTY() TArray<FMMDPmxSdefRuntimeSample> Samples;
    UPROPERTY() TArray<FName> BasisCurves;
};

/**
 * Cooked native-corrective recipe owned by the SkeletalMesh.
 * Raw PMX source records remain Editor import metadata; runtime only needs the
 * compact pose recipe and generated Morph ownership list.
 */
UCLASS()
class MMD2UNREALCORE_API UMMDPmxSdefRuntimeData : public UAssetUserData
{
    GENERATED_BODY()

public:
    static constexpr int32 CurrentSchemaVersion = 2;
    static constexpr int32 CurrentAlgorithmVersion = 2;

    // Keep serialized defaults at v1: old assets may have omitted their v1
    // values. The builder explicitly writes v2 for newly compressed recipes.
    UPROPERTY() int32 SchemaVersion = 1;
    UPROPERTY() int32 AlgorithmVersion = 1;
    UPROPERTY() FString SourceHash;
    UPROPERTY() int32 CoordinateConversionVersion = 0;
    UPROPERTY() int32 LODIndex = 0;
    UPROPERTY() int32 SourceSdefVertexCount = 0;
    UPROPERTY() int32 RenderSdefVertexCount = 0;
    UPROPERTY() int32 CorrectiveSampleCount = 0;
    UPROPERTY() float SampleRotationStep = 0.0f;
    UPROPERTY() float MaxRotationDegrees = 0.0f;
    UPROPERTY() double MaxSamplePositionError = 0.0;
    UPROPERTY() double MaxCompressionPositionError = 0.0;
    UPROPERTY() double MaxCompressionNormalError = 0.0;
    UPROPERTY() uint32 TopologyHash = 0;
    UPROPERTY() uint32 WeightHash = 0;
    UPROPERTY() uint32 ReferencePoseHash = 0;
    UPROPERTY() TArray<FName> OwnedMorphs;
    UPROPERTY() TArray<FMMDPmxSdefRuntimePair> Pairs;
    UPROPERTY() bool bEnabled = false;

    bool IsCompatible() const
    {
        return bEnabled &&
            ((SchemaVersion == CurrentSchemaVersion && AlgorithmVersion == CurrentAlgorithmVersion) ||
                (SchemaVersion == 1 && AlgorithmVersion == 1)) &&
            LODIndex == 0;
    }
};

/**
 * Final-pose driver for native SDEF corrective Morphs.
 * It owns no vertex data and fully overwrites every generated curve each
 * evaluation. LODs without a baked recipe fall back to uncorrected native skin.
 */
USTRUCT(BlueprintInternalUseOnly)
struct MMD2UNREALCORE_API FAnimNode_MMDSdefCorrective : public FAnimNode_Base
{
    GENERATED_BODY()

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = Links)
    FPoseLink SourcePose;

    virtual void Initialize_AnyThread(const FAnimationInitializeContext& Context) override;
    virtual void CacheBones_AnyThread(const FAnimationCacheBonesContext& Context) override;
    virtual void Update_AnyThread(const FAnimationUpdateContext& Context) override;
    virtual void Evaluate_AnyThread(FPoseContext& Output) override;
    virtual void GatherDebugData(FNodeDebugData& DebugData) override;

private:
    struct FCachedPair
    {
        FCompactPoseBoneIndex Bone0 = FCompactPoseBoneIndex(INDEX_NONE);
        FCompactPoseBoneIndex Bone1 = FCompactPoseBoneIndex(INDEX_NONE);
        FQuat ReferenceComponentRotation0 = FQuat::Identity;
        FQuat ReferenceComponentRotation1 = FQuat::Identity;
        TArray<FQuat> Samples;
        TArray<FName> Curves;
        TArray<int32> OwnedCurveIndices;
        TArray<TArray<float>> BasisWeights;
        bool bCompressed = false;
        bool bValid = false;
    };

    TArray<FCachedPair> CachedPairs;
    TArray<FName> OwnedCurves;
    bool bRecipeValid = false;
};
