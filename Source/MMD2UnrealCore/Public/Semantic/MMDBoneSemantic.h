#pragma once

#include "CoreMinimal.h"
#include "MMDBoneSemantic.generated.h"

UENUM(BlueprintType)
enum class EMMDBoneSemantic : uint8
{
    Unknown,
    Root,
    Center,
    Groove,
    Pelvis,
    Spine,
    Chest,
    UpperChest,
    Neck,
    Head,
    Eye,
    Shoulder,
    UpperArm,
    LowerArm,
    Hand,
    UpperLeg,
    LowerLeg,
    Foot,
    Toe,
    Finger
};

UENUM(BlueprintType)
enum class EMMDSide : uint8
{
    Center,
    Left,
    Right
};

UENUM(BlueprintType)
enum class EMMDBoneRole : uint8
{
    Deform,
    IK,
    IKTarget,
    Twist,
    Helper,
    Cancel,
    Dummy,
    Physics,
    Unknown
};

UENUM(BlueprintType)
enum class EMMDFinger : uint8
{
    None,
    Thumb,
    Index,
    Middle,
    Ring,
    Pinky
};

UENUM(BlueprintType)
enum class EMMDSemanticDetectionSource : uint8
{
    ExactJapaneseName,
    JapaneseAlias,
    EnglishAlias,
    Hierarchy,
    Heuristic,
    UserOverride,
    Unknown
};

USTRUCT(BlueprintType)
struct MMD2UNREALCORE_API FMMDBoneSemanticInfo
{
    GENERATED_BODY()

    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "MMD")
    EMMDBoneSemantic Semantic = EMMDBoneSemantic::Unknown;

    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "MMD")
    EMMDBoneRole Role = EMMDBoneRole::Unknown;

    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "MMD")
    EMMDSide Side = EMMDSide::Center;

    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "MMD")
    int32 SegmentIndex = 0;

    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "MMD")
    EMMDFinger Finger = EMMDFinger::None;

    bool Is(EMMDBoneSemantic InSemantic, EMMDSide InSide,
        EMMDBoneRole InRole = EMMDBoneRole::Deform) const
    {
        return Semantic == InSemantic && Side == InSide && Role == InRole;
    }
};

USTRUCT(BlueprintType)
struct MMD2UNREALCORE_API FMMDBoneSemanticMapping
{
    GENERATED_BODY()

    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "MMD")
    FMMDBoneSemanticInfo Semantic;

    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "MMD")
    float Confidence = 0.0f;

    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "MMD")
    EMMDSemanticDetectionSource Source = EMMDSemanticDetectionSource::Unknown;

    bool IsKnown() const { return Semantic.Semantic != EMMDBoneSemantic::Unknown; }
};
