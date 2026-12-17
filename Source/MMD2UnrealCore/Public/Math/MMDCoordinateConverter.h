#pragma once

#include "CoreMinimal.h"

namespace MMD
{
struct FMMDCoordinateSettings
{
    double CentimetersPerMmdUnit = 8.0;
};

struct FMMDUnrealCameraPose
{
    /** Transform of the MMD target/rotation node, before applying distance. */
    FTransform TargetTransform = FTransform::Identity;
    /** CineCameraComponent local X. Preserve the signed MMD camera distance. */
    double CameraLocalX = 450.0;
    FTransform Transform = FTransform::Identity;
    /** VMD ViewAngle is a vertical field of view (Blender MMD tools semantics). */
    double VerticalFovDegrees = 45.0;
    /** Orthographic width in UE world units, derived from VMD distance. */
    double OrthographicWidth = 250.0;
    bool bPerspective = true;
};

/** MMD-native camera parameters used by VMD output before serialization. */
struct FMMDMmdCameraPose
{
    FVector3f Target = FVector3f::ZeroVector;
    FVector3f RotationEulerRadians = FVector3f::ZeroVector;
    double Distance = 0.0;
    double VerticalFovDegrees = 45.0;
    bool bPerspective = true;
};

class MMD2UNREALCORE_API FMMDCoordinateConverter
{
public:
    explicit FMMDCoordinateConverter(FMMDCoordinateSettings InSettings = {})
        : Settings(InSettings)
    {
    }

    FVector ToUnrealPosition(const FVector3f& MmdPosition) const;
    FVector ToUnrealDirection(const FVector3f& MmdDirection) const;
    FQuat ToUnrealRotation(const FQuat4f& MmdRotation) const;
    FVector3f ToMmdPosition(const FVector& UnrealPosition) const;
    FVector3f ToMmdDirection(const FVector& UnrealDirection) const;
    FQuat4f ToMmdRotation(const FQuat& UnrealRotation) const;

    /** AMAP/MMD camera-center rotation before the project asset-space basis. */
    FQuat MakeMmdCameraRotation(const FVector3f& MmdEulerRadians) const;
    /**
     * Camera-center Euler channels in UE transform-channel order.  This keeps
     * authored turns such as -360 degrees, which quaternion decomposition
     * would discard and which MMD camera motions use intentionally.
     */
    FRotator ToUnrealCameraRigRotator(const FVector3f& MmdEulerRadians) const;
    FMMDUnrealCameraPose ToUnrealCamera(const FVector3f& Target, const FQuat& MmdRigRotation,
        double Distance, double VerticalFovDegrees, bool bPerspective) const;
    /** MMD camera-rig conversion preserving the raw Euler channel order. */
    FMMDUnrealCameraPose ToUnrealCamera(const FVector3f& Target, const FVector3f& MmdEulerRadians,
        double Distance, double VerticalFovDegrees, bool bPerspective) const;

    /**
     * Inverse of ToUnrealCamera for a final UE camera transform and an explicit
     * signed MMD-rig distance expressed in centimeters.  Generic UE cameras do
     * not contain a unique target/distance decomposition, so the caller owns
     * the distance reconstruction policy.
     */
    FMMDMmdCameraPose ToMmdCamera(const FTransform& UnrealCameraTransform,
        double SignedDistanceCentimeters, double VerticalFovDegrees, bool bPerspective) const;

    const FMMDCoordinateSettings& GetSettings() const { return Settings; }

private:
    FMMDCoordinateSettings Settings;
};
}
