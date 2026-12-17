#pragma once

#include "BoneControllers/AnimNode_SkeletalControlBase.h"
#include "BoneContainer.h"
#include "MMDArmAntiClippingAnimNode.generated.h"

UENUM()
enum class EMMDArmAntiClippingShape : uint8
{
    Sphere,
    Capsule,
    Box
};

UENUM()
enum class EMMDArmAntiClippingBlockerRegion : uint8
{
    Torso,
    Neck,
    Head,
    Leg
};

USTRUCT()
struct MMD2UNREALCORE_API FMMDArmAntiClippingPrimitive
{
    GENERATED_BODY()

    UPROPERTY(EditAnywhere, Category = "AntiClipping")
    FBoneReference DrivingBone;

    UPROPERTY(EditAnywhere, Category = "AntiClipping")
    EMMDArmAntiClippingShape Shape = EMMDArmAntiClippingShape::Sphere;

    UPROPERTY(EditAnywhere, Category = "AntiClipping")
    EMMDArmAntiClippingBlockerRegion Region = EMMDArmAntiClippingBlockerRegion::Torso;

    UPROPERTY(EditAnywhere, Category = "AntiClipping")
    FTransform LocalTransform = FTransform::Identity;

    UPROPERTY(EditAnywhere, Category = "AntiClipping")
    FVector Dimensions = FVector::ZeroVector;
};

USTRUCT()
struct MMD2UNREALCORE_API FMMDArmAntiClippingChain
{
    GENERATED_BODY()

    UPROPERTY(EditAnywhere, Category = "AntiClipping")
    FBoneReference Shoulder;

    UPROPERTY(EditAnywhere, Category = "AntiClipping")
    FBoneReference UpperArm;

    UPROPERTY(EditAnywhere, Category = "AntiClipping")
    FBoneReference LowerArm;

    UPROPERTY(EditAnywhere, Category = "AntiClipping")
    FBoneReference Hand;

    // Generated from actual LOD0 skin influences plus PMX parent/append
    // dependency. These are the bones that visibly deform the mesh even when
    // the semantic MMD controller bone itself carries no vertex weights.
    UPROPERTY()
    TArray<FBoneReference> UpperDeformFollowers;

    UPROPERTY()
    TArray<FBoneReference> LowerDeformFollowers;

    UPROPERTY()
    TArray<FBoneReference> HandDeformFollowers;

    UPROPERTY(EditAnywhere, Category = "AntiClipping", meta = (ClampMin = "0.1"))
    float UpperArmRadiusCm = 2.5f;

    UPROPERTY(EditAnywhere, Category = "AntiClipping", meta = (ClampMin = "0.1"))
    float ForearmRadiusCm = 2.2f;

    UPROPERTY(EditAnywhere, Category = "AntiClipping", meta = (ClampMin = "0.1"))
    float HandRadiusCm = 4.5f;
};

USTRUCT(BlueprintInternalUseOnly)
struct MMD2UNREALCORE_API FAnimNode_MMDArmAntiClipping : public FAnimNode_SkeletalControlBase
{
    GENERATED_BODY()

    UPROPERTY(EditAnywhere, Category = "Arm Constraint Correction")
    FMMDArmAntiClippingChain LeftArm;

    UPROPERTY(EditAnywhere, Category = "Arm Constraint Correction")
    FMMDArmAntiClippingChain RightArm;

    UPROPERTY(EditAnywhere, Category = "Arm Constraint Correction")
    TArray<FMMDArmAntiClippingPrimitive> BodyBlockers;

    UPROPERTY(EditAnywhere, Category = "Arm Constraint Correction|Response", meta = (
        DisplayName = "Contact Margin (cm)", ClampMin = "0.0", ClampMax = "10.0",
        ToolTip = "Hard visual spacing kept between the arm probe and blocker surface."))
    float ContactMarginCm = 0.8f;

    /** Legacy serialized value retained for existing generated assets. */
    UPROPERTY()
    float SoftZoneCm = 2.5f;

    UPROPERTY(EditAnywhere, Category = "Arm Constraint Correction|Response", meta = (
        DisplayName = "Avoidance Soft Zone (cm)", ClampMin = "0.0", ClampMax = "10.0",
        ToolTip = "How far before hard contact correction starts fading in. Smaller values preserve the authored pose until the arm is close to actual penetration."))
    float AvoidanceSoftZoneCm = 0.65f;

    /** Legacy serialized value retained for existing generated assets. */
    UPROPERTY()
    float MaxCorrectionDistanceCm = 12.0f;

    UPROPERTY(EditAnywhere, Category = "Arm Constraint Correction|Response", meta = (
        DisplayName = "Crossing Guard Distance (cm)", ClampMin = "0.0", ClampMax = "100.0",
        ToolTip = "Maximum distance the solver may move elbow or wrist away from the authored pose to stop a limb crossing through a blocker. Raise this if a fast or deep motion snaps through in one frame."))
    float CrossingGuardDistanceCm = 32.0f;

    UPROPERTY(EditAnywhere, Category = "Arm Constraint Correction|Response", meta = (
        DisplayName = "Solver Iterations", ClampMin = "1", ClampMax = "12"))
    int32 SolverIterations = 4;

    /** Legacy serialized value retained for existing generated assets. */
    UPROPERTY()
    float OriginalPoseWeight = 0.12f;

    UPROPERTY(EditAnywhere, Category = "Arm Constraint Correction|Response", meta = (
        DisplayName = "Pose Preservation Weight", ClampMin = "0.0", ClampMax = "1.0",
        ToolTip = "Pulls the solved arm back toward the authored pose between collision passes. Higher values reduce unnecessary pose changes while the final collision pass still prevents penetration."))
    float PosePreservationWeight = 0.35f;

    UPROPERTY(EditAnywhere, Category = "Arm Constraint Correction|Response", meta = (
        DisplayName = "Max Elbow Bend (deg)", ClampMin = "90.0", ClampMax = "175.0",
        UIMin = "90.0", UIMax = "175.0",
        ToolTip = "Maximum geometric elbow flexion used by the terminal-wrist FK reconstruction. Lower values prevent over-folding and elbow flips on aggressive collision corrections."))
    float MaxElbowBendDegrees = 155.0f;

    UPROPERTY(EditAnywhere, Category = "Arm Constraint Correction|Probes", meta = (
        DisplayName = "Upper Arm Probe Start", ClampMin = "0.0", ClampMax = "0.8",
        ToolTip = "Fraction of the upper-arm segment ignored near the shoulder. This prevents the normal shoulder and torso attachment from being treated as penetration."))
    float UpperArmProbeStartRatio = 0.32f;

    UPROPERTY(EditAnywhere, Category = "Arm Constraint Correction|Probes", meta = (DisplayName = "Upper Arm Collision"))
    bool bEnableUpperArmCollision = true;

    UPROPERTY(EditAnywhere, Category = "Arm Constraint Correction|Probes", meta = (DisplayName = "Forearm Collision"))
    bool bEnableForearmCollision = true;

    UPROPERTY(EditAnywhere, Category = "Arm Constraint Correction|Probes", meta = (DisplayName = "Hand Collision"))
    bool bEnableHandCollision = true;

    UPROPERTY(EditAnywhere, Category = "Arm Constraint Correction|Rotation", meta = (
        DisplayName = "Hand Rotation Follow", ClampMin = "0.0", ClampMax = "1.0",
        ToolTip = "How much the hand orientation follows the collision correction. 0 preserves the authored hand orientation and avoids wrist twisting; 1 follows the corrected forearm completely."))
    float HandRotationFollowAlpha = 0.0f;

    UPROPERTY(EditAnywhere, Category = "Arm Constraint Correction|Collision", meta = (DisplayName = "Cross Arm Collision"))
    bool bEnableCrossArmCollision = true;

    UPROPERTY(EditAnywhere, Category = "Arm Constraint Correction|Collision", meta = (
        DisplayName = "Cross Arm Response Scale", ClampMin = "0.0", ClampMax = "1.0",
        ToolTip = "Strength of opposite-arm avoidance. Lower values let overlapping hands yield gently while leaving body collision correction unchanged."))
    float CrossArmResponseScale = 0.65f;

    UPROPERTY(EditAnywhere, Category = "Arm Constraint Correction|Collision", meta = (
        DisplayName = "Cross Arm Soft Zone (cm)", ClampMin = "0.1", ClampMax = "10.0",
        ToolTip = "Blends in opposite-arm avoidance before contact and fades the push direction near coincident probes to prevent abrupt flips during hand crossing."))
    float CrossArmSoftZoneCm = 3.0f;

    UPROPERTY(EditAnywhere, Category = "Arm Constraint Correction|Collision", meta = (
        DisplayName = "Cross Arm Priority", ClampMin = "-1.0", ClampMax = "1.0",
        UIMin = "-1.0", UIMax = "1.0",
        ToolTip = "Chooses which authored arm pose wins during left/right arm contact. -1 fully prioritizes the left arm so the right arm yields; 0 splits correction evenly; +1 fully prioritizes the right arm so the left arm yields."))
    float CrossArmPriority = 0.2f;

    UPROPERTY(EditAnywhere, Category = "Arm Constraint Correction|Collision", meta = (DisplayName = "Neck Collision"))
    bool bEnableNeckCollision = true;

    UPROPERTY(EditAnywhere, Category = "Arm Constraint Correction|Collision", meta = (DisplayName = "Head Collision"))
    bool bEnableHeadCollision = true;

    UPROPERTY(EditAnywhere, Category = "Arm Constraint Correction|Collision", meta = (DisplayName = "Leg Collision"))
    bool bEnableLegCollision = true;

    UPROPERTY(EditAnywhere, Category = "Arm Constraint Correction|Debug", meta = (
        DisplayName = "Debug Draw",
        ToolTip = "Draw the actual body blockers, activation boundary, authored arm path and solved arm probes while this node is evaluated."))
    bool bDebugDraw = false;

    UPROPERTY(EditAnywhere, Category = "Arm Constraint Correction|Debug", meta = (
        DisplayName = "Debug Draw Alpha", ClampMin = "0.0", ClampMax = "1.0",
        UIMin = "0.0", UIMax = "1.0",
        ToolTip = "Opacity applied to all Arm Constraint Correction debug primitives."))
    float DebugDrawAlpha = 1.0f;

    struct FCachedChain
    {
        FCompactPoseBoneIndex Shoulder = FCompactPoseBoneIndex(INDEX_NONE);
        FCompactPoseBoneIndex UpperArm = FCompactPoseBoneIndex(INDEX_NONE);
        FCompactPoseBoneIndex LowerArm = FCompactPoseBoneIndex(INDEX_NONE);
        FCompactPoseBoneIndex Hand = FCompactPoseBoneIndex(INDEX_NONE);
        TArray<FCompactPoseBoneIndex> UpperIntermediates;
        TArray<FCompactPoseBoneIndex> LowerIntermediates;
        TArray<FCompactPoseBoneIndex> UpperDeformFollowers;
        TArray<FCompactPoseBoneIndex> LowerDeformFollowers;
        TArray<FCompactPoseBoneIndex> HandDeformFollowers;
        bool bValid = false;
    };

    struct FCachedBlocker
    {
        FCompactPoseBoneIndex DrivingBone = FCompactPoseBoneIndex(INDEX_NONE);
        int32 SourceIndex = INDEX_NONE;
        bool bValid = false;
    };

    virtual void EvaluateSkeletalControl_AnyThread(
        FComponentSpacePoseContext& Output,
        TArray<FBoneTransform>& OutBoneTransforms) override;

    virtual bool IsValidToEvaluate(
        const USkeleton* Skeleton,
        const FBoneContainer& RequiredBones) override;

    virtual void InitializeBoneReferences(const FBoneContainer& RequiredBones) override;
    virtual void GatherDebugData(FNodeDebugData& DebugData) override;

private:
    FCachedChain CachedLeft;
    FCachedChain CachedRight;
    TArray<FCachedBlocker> CachedBlockers;
};
