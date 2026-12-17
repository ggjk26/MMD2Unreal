#pragma once

#include "CoreMinimal.h"
#include "UObject/Object.h"
#include "MMDImportOptions.generated.h"

class USkeletalMesh;

UENUM()
enum class EMMDPmxAssetType : uint8
{
    Character UMETA(DisplayName = "Character"),
    Scene UMETA(DisplayName = "Scene")
};

UENUM()
enum class EMMDVmdImportType : uint8
{
    Auto UMETA(DisplayName = "Auto Detect"),
    CharacterMotion UMETA(DisplayName = "Character Motion"),
    Camera UMETA(DisplayName = "Camera")
};

UENUM()
enum class EMMDSequencerFrameRate : uint8
{
    Fps30 UMETA(DisplayName = "30 FPS"),
    Fps60 UMETA(DisplayName = "60 FPS")
};

/**
 * Display metadata in this header is the canonical English fallback.
 * The import dialog overrides DisplayName / ToolTip / Category metadata at
 * runtime (see MMDImportDialog.cpp + MMDLocalization) so the panel follows
 * the editor language (Simplified Chinese / English / Japanese).
 */
UCLASS()
class MMD2UNREALEDITOR_API UMMDPmxImportOptions : public UObject
{
    GENERATED_BODY()

public:
    UPROPERTY(EditAnywhere, Category = "Assets", meta = (DisplayName = "Asset Type", ToolTip = "Choose whether to import the PMX as a character or a scene."))
    EMMDPmxAssetType AssetType = EMMDPmxAssetType::Character;

    UPROPERTY(EditAnywhere, Category = "Assets", meta = (DisplayName = "Import Textures", ToolTip = "Import the texture files referenced by the PMX model."))
    bool bImportTextures = true;

    UPROPERTY(EditAnywhere, Category = "Assets", meta = (DisplayName = "Create Materials", ToolTip = "Create UE materials and material instances for the imported model."))
    bool bCreateMaterials = true;

    /** Import PMX vertex morphs as UE expression assets and animation curves. */
    UPROPERTY(EditAnywhere, Category = "Assets", meta = (DisplayName = "Import Expressions", ToolTip = "Import PMX vertex morphs as UE Morph Target assets and animation curves. Group / Flip morphs are expanded recursively."))
    bool bImportMorphTargets = true;

    UPROPERTY(EditAnywhere, Category = "Rig", meta = (DisplayName = "Create IK Assets", ToolTip = "Create the PMX IK Rig and UE5 Manny-to-PMX IK Retargeter assets for this model."))
    bool bCreateIKAsset = true;

    UPROPERTY(EditAnywhere, Category = "Rig", meta = (DisplayName = "Create Rig Binding", ToolTip = "Create CR hand-IK and CRMMD arm-FK Control Rig bindings for this PMX model."))
    bool bCreateRigBinding = true;

    UPROPERTY(EditAnywhere, Category = "Rig", meta = (DisplayName = "Arm Constraint Correction", ToolTip = "Correct the generated arm pose constraints to reduce penetration into the torso, neck, head, or the opposite arm."))
    bool bEnableArmAntiClipping = true;

    UPROPERTY(EditAnywhere, Category = "Physics", meta = (DisplayName = "Enable Physics", ToolTip = "Generate Kawaii Physics nodes for PMX dynamic rigid-body chains."))
    bool bEnablePhysics = true;

    UPROPERTY(EditAnywhere, Category = "Physics", meta = (DisplayName = "World Physics Collision", ToolTip = "Enable Allow World Collision on every generated Kawaii Physics node.", EditCondition = "bEnablePhysics"))
    bool bAllowWorldCollision = true;

#if WITH_EDITOR
    virtual void PostEditChangeProperty(FPropertyChangedEvent& PropertyChangedEvent) override;
#endif

};

UCLASS()
class MMD2UNREALEDITOR_API UMMDVmdImportOptions : public UObject
{
    GENERATED_BODY()

public:
    UPROPERTY(EditAnywhere, Category = "VMD", meta = (DisplayName = "Import Type", ToolTip = "Automatically detect whether the VMD contains character motion or camera data."))
    EMMDVmdImportType ImportType = EMMDVmdImportType::Auto;

    UPROPERTY(EditAnywhere, Category = "Character", meta = (DisplayName = "Target Skeletal Mesh", ToolTip = "Skeletal mesh used to retarget the imported character motion.", AllowedClasses = "/Script/Engine.SkeletalMesh"))
    TSoftObjectPtr<USkeletalMesh> TargetSkeletalMesh;

    UPROPERTY(EditAnywhere, Category = "Character", meta = (DisplayName = "Character Bake Rate", ToolTip = "Frame rate of the exported character animation sequence."))
    EMMDSequencerFrameRate CharacterBakeRate = EMMDSequencerFrameRate::Fps30;

    UPROPERTY(EditAnywhere, Category = "Camera", meta = (DisplayName = "Camera Bake Rate", ToolTip = "Frame rate of the exported camera sequence."))
    EMMDSequencerFrameRate CameraFrameRate = EMMDSequencerFrameRate::Fps60;

    /**
     * Keep the default dense, evaluator-baked camera output when disabled.
     * When enabled, write only the source VMD camera keys (retimed to the
     * selected 30/60 FPS sequence) and preserve each channel's VMD Bezier
     * interpolation in the resulting MovieScene curve.
     */
    UPROPERTY(EditAnywhere, Category = "Camera", meta = (DisplayName = "Camera Keyframes Only", ToolTip = "Write only original VMD camera keys and preserve their per-channel Bezier curves. Disabled keeps the full-frame bake."))
    bool bCameraKeyframesOnly = true;

    UPROPERTY(EditAnywhere, Category = "Character", meta = (DisplayName = "Separate Motion and Expression Data", ToolTip = "Separate bone motion and morph expression data into two animation sequences."))
    bool bSeparateMotionAndExpression = false;

};
