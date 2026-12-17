#pragma once

#include "Animation/AnimNodeBase.h"
#include "BoneContainer.h"
#include "BonePose.h"
#include "PMX/MMDPmxExpressionData.h"
#include "MMDPmxConstraintAnimNode.generated.h"

/** One PMX IK link and its optional Euler limits, expressed in degrees. */
USTRUCT(BlueprintInternalUseOnly)
struct MMD2UNREALCORE_API FMMDPmxIKLink
{
    GENERATED_BODY()

    UPROPERTY(EditAnywhere, Category = "PMX|IK")
    FBoneReference LinkBone;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "PMX|IK")
    bool bEnableLimitX = false;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "PMX|IK")
    bool bEnableLimitY = false;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "PMX|IK")
    bool bEnableLimitZ = false;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "PMX|IK")
    FVector MinLimitDeg = FVector::ZeroVector;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "PMX|IK")
    FVector MaxLimitDeg = FVector::ZeroVector;
};

/** A PMX CCD IK chain. BoneIndex/BoneClass retain the source evaluation order. */
USTRUCT(BlueprintInternalUseOnly)
struct MMD2UNREALCORE_API FMMDPmxIKChain
{
    GENERATED_BODY()

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "PMX|IK")
    int32 BoneClass = 0;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "PMX|IK")
    int32 BoneIndex = 0;

    UPROPERTY(EditAnywhere, Category = "PMX|IK")
    FBoneReference IkBone;

    UPROPERTY(EditAnywhere, Category = "PMX|IK")
    FBoneReference TargetBone;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "PMX|IK", meta = (ClampMin = "0", ClampMax = "256"))
    int32 LoopCount = 40;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "PMX|IK", meta = (ClampMin = "0"))
    float UnitAngleDeg = 114.5916f;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "PMX|IK")
    TArray<FMMDPmxIKLink> Links;
};

/** A PMX grant/append transform entry. */
USTRUCT(BlueprintInternalUseOnly)
struct MMD2UNREALCORE_API FMMDPmxGrantEntry
{
    GENERATED_BODY()

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "PMX|Grant")
    int32 BoneClass = 0;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "PMX|Grant")
    int32 BoneIndex = 0;

    UPROPERTY(EditAnywhere, Category = "PMX|Grant")
    FBoneReference BoneName;

    UPROPERTY(EditAnywhere, Category = "PMX|Grant")
    FBoneReference GrantBoneName;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "PMX|Grant")
    float GrantWeight = 1.0f;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "PMX|Grant")
    bool bGrantRotation = false;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "PMX|Grant")
    bool bGrantTranslation = false;

    /** PMX local-append flag. Defaults to the legacy node behavior for existing serialized Post ABPs. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "PMX|Grant")
    bool bLocal = true;

};

/**
 * Native PMX constraint node.  It intentionally lives in MMD2UnrealCore so a
 * generated post-process AnimBlueprint remains loadable without AMAP5.
 */
USTRUCT(BlueprintInternalUseOnly)
struct MMD2UNREALCORE_API FAnimNode_MMDPmxConstraint : public FAnimNode_Base
{
    GENERATED_BODY()

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = Links)
    FPoseLink SourcePose;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = Settings, meta = (PinShownByDefault, ClampMin = "0", ClampMax = "1"))
    float Alpha = 1.0f;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = Settings, meta = (PinShownByDefault))
    TArray<float> IKAlpha;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "PMX|IK", meta = (DisplayName = "IK Chains"))
    TArray<FMMDPmxIKChain> IKChains;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "PMX|Grant")
    TArray<FMMDPmxGrantEntry> Grants;

    /** Legacy serialized field kept so existing generated Post ABPs keep loading. Runtime evaluation ignores it. */
    UPROPERTY(EditAnywhere, Category = "PMX|Grant")
    TArray<FBoneReference> PreserveComponentSpaceBones;

    UPROPERTY(EditAnywhere, Category = "PMX|Expressions")
    TObjectPtr<UMMDPmxExpressionData> Expressions;

    virtual void Initialize_AnyThread(const FAnimationInitializeContext& Context) override;
    virtual void CacheBones_AnyThread(const FAnimationCacheBonesContext& Context) override;
    virtual void Update_AnyThread(const FAnimationUpdateContext& Context) override;
    virtual void Evaluate_AnyThread(FPoseContext& Output) override;
    virtual void GatherDebugData(FNodeDebugData& DebugData) override;

private:
    struct FCachedGrant
    {
        FCompactPoseBoneIndex Target = FCompactPoseBoneIndex(INDEX_NONE);
        FCompactPoseBoneIndex Source = FCompactPoseBoneIndex(INDEX_NONE);
        FTransform SourceReferenceLocal = FTransform::Identity;
        bool bValid = false;
    };

    struct FCachedIKChain
    {
        FCompactPoseBoneIndex Ik = FCompactPoseBoneIndex(INDEX_NONE);
        FCompactPoseBoneIndex Target = FCompactPoseBoneIndex(INDEX_NONE);
        TArray<FCompactPoseBoneIndex> ChainIndices;
        TArray<int32> LinkIndices;
        TArray<FQuat> ReferenceLocalRotations;
        bool bValid = false;
    };

    struct FConstraintEntry
    {
        int32 BoneClass = 0;
        int32 BoneIndex = 0;
        int32 EvalType = 0;
        int32 SourceIndex = INDEX_NONE;
    };

    TArray<FCachedGrant> CachedGrants;
    TArray<FCompactPoseBoneIndex> CachedPreserveComponentSpaceBones;
    TArray<FCachedIKChain> CachedIKChains;
    TArray<FConstraintEntry> SortedEntries;
    TArray<FTransform> ScratchTransforms;
    TArray<FTransform> ScratchInitialTransforms;
    TArray<FTransform> ScratchLocalRelations;
    TArray<FBoneTransform> ScratchBoneTransforms;
    TSet<int32> FailedBoneClasses;

    static int32 ResolveBone(const FBoneContainer& BoneContainer, const FBoneReference& Reference);
    static FCompactPoseBoneIndex ResolveCompactBone(const FBoneContainer& BoneContainer,
        const FBoneReference& Reference);
    static FTransform ReferenceLocalTransform(const FBoneContainer& BoneContainer, FCompactPoseBoneIndex BoneIndex);
};