#include "Math/MMDCoordinateConverter.h"

FVector MMD::FMMDCoordinateConverter::ToUnrealPosition(const FVector3f& MmdPosition) const
{
    // Keep PMX mesh, VMD motion, camera and generated retarget assets in one
    // shared asset-space basis. MMD right(+X), up(+Y), forward(+Z) map to UE
    // right(+X), up(+Z), forward(-Y), which is one explicit +90 degree X
    // basis change and is shared by all asset-space conversions.
    return FVector(MmdPosition.X, -MmdPosition.Z, MmdPosition.Y) * Settings.CentimetersPerMmdUnit;
}

FVector MMD::FMMDCoordinateConverter::ToUnrealDirection(const FVector3f& MmdDirection) const
{
    return FVector(MmdDirection.X, -MmdDirection.Z, MmdDirection.Y);
}

FQuat MMD::FMMDCoordinateConverter::ToUnrealRotation(const FQuat4f& MmdRotation) const
{
    // This basis is a proper rotation, so the quaternion vector part follows
    // the same axis mapping as directions while W is unchanged.
    FQuat Result(MmdRotation.X, -MmdRotation.Z, MmdRotation.Y, MmdRotation.W);
    Result.Normalize();
    return Result;
}

FVector3f MMD::FMMDCoordinateConverter::ToMmdPosition(const FVector& UnrealPosition) const
{
    const double SafeScale = FMath::Max(Settings.CentimetersPerMmdUnit, UE_DOUBLE_SMALL_NUMBER);
    return FVector3f(UnrealPosition.X / SafeScale, UnrealPosition.Z / SafeScale, -UnrealPosition.Y / SafeScale);
}

FVector3f MMD::FMMDCoordinateConverter::ToMmdDirection(const FVector& UnrealDirection) const
{
    return FVector3f(UnrealDirection.X, UnrealDirection.Z, -UnrealDirection.Y);
}

FQuat4f MMD::FMMDCoordinateConverter::ToMmdRotation(const FQuat& UnrealRotation) const
{
    FQuat Normalized = UnrealRotation;
    Normalized.Normalize();
    return FQuat4f(Normalized.X, Normalized.Z, -Normalized.Y, Normalized.W);
}

FQuat MMD::FMMDCoordinateConverter::MakeMmdCameraRotation(const FVector3f& MmdEulerRadians) const
{
    // AMAP5's animated Sequencer channels (not its inconsistent one-time
    // FRotator initialization) map MMD camera rotation as X -> UE Pitch,
    // Y -> negative UE Yaw, and Z -> UE Roll. Build that pre-asset-basis rig
    // quaternion directly; do not reuse the character quaternion map.
    const FRotator RigRotation(
        FMath::RadiansToDegrees(static_cast<double>(MmdEulerRadians.X)),
        -FMath::RadiansToDegrees(static_cast<double>(MmdEulerRadians.Y)),
        FMath::RadiansToDegrees(static_cast<double>(MmdEulerRadians.Z)));
    return RigRotation.Quaternion();
}

FRotator MMD::FMMDCoordinateConverter::ToUnrealCameraRigRotator(const FVector3f& MmdEulerRadians) const
{
    // Rz(-90) bridges AMAP's (MMD Z,MMD X,MMD Y) world into the project's
    // (MMD X,-MMD Z,MMD Y) asset world. Since UE composes a rotator as
    // Yaw * Pitch * Roll, the leading basis rotation subtracts 90 degrees from
    // the mapped -MMD-Y yaw channel. Returning raw fields (without Normalize)
    // preserves authored +/-360 degree camera turns.
    return FRotator(
        FMath::RadiansToDegrees(static_cast<double>(MmdEulerRadians.X)),
        -FMath::RadiansToDegrees(static_cast<double>(MmdEulerRadians.Y)) - 90.0,
        FMath::RadiansToDegrees(static_cast<double>(MmdEulerRadians.Z)));
}

MMD::FMMDUnrealCameraPose MMD::FMMDCoordinateConverter::ToUnrealCamera(
    const FVector3f& Target, const FQuat& MmdRigRotation, double Distance,
    double VerticalFovDegrees, bool bPerspective) const
{
    const FVector UnrealTarget = ToUnrealPosition(Target);
    const FQuat CameraBasisToAsset(FVector::ZAxisVector, -UE_HALF_PI);
    const FQuat UnrealRigRotation = (CameraBasisToAsset * MmdRigRotation).GetNormalized();
    const double SignedDistance = Distance * Settings.CentimetersPerMmdUnit;

    FMMDUnrealCameraPose Result;
    Result.TargetTransform = FTransform(UnrealRigRotation, UnrealTarget, FVector::OneVector);
    Result.CameraLocalX = SignedDistance;
    Result.Transform = FTransform(
        UnrealRigRotation,
        UnrealTarget + UnrealRigRotation.RotateVector(FVector(SignedDistance, 0.0, 0.0)),
        FVector::OneVector);
    Result.VerticalFovDegrees = FMath::Clamp(VerticalFovDegrees, 1.0, 170.0);
    Result.OrthographicWidth = FMath::Max(
        1.0,
        25.0 * FMath::Abs(Distance) / 45.0 * Settings.CentimetersPerMmdUnit);
    Result.bPerspective = bPerspective;
    return Result;
}

MMD::FMMDUnrealCameraPose MMD::FMMDCoordinateConverter::ToUnrealCamera(
    const FVector3f& Target, const FVector3f& MmdEulerRadians, double Distance,
    double VerticalFovDegrees, bool bPerspective) const
{
    return ToUnrealCamera(Target, MakeMmdCameraRotation(MmdEulerRadians), Distance,
        VerticalFovDegrees, bPerspective);
}

MMD::FMMDMmdCameraPose MMD::FMMDCoordinateConverter::ToMmdCamera(
    const FTransform& UnrealCameraTransform, double SignedDistanceCentimeters,
    double VerticalFovDegrees, bool bPerspective) const
{
    FQuat UnrealRigRotation = UnrealCameraTransform.GetRotation();
    UnrealRigRotation.Normalize();

    const FVector UnrealTarget = UnrealCameraTransform.GetLocation() -
        UnrealRigRotation.RotateVector(FVector(SignedDistanceCentimeters, 0.0, 0.0));

    const FQuat CameraBasisToAsset(FVector::ZAxisVector, -UE_HALF_PI);
    const FQuat MmdRigRotation = (CameraBasisToAsset.Inverse() * UnrealRigRotation).GetNormalized();
    const FRotator MmdRigRotator = MmdRigRotation.Rotator();

    const double SafeScale = FMath::Max(Settings.CentimetersPerMmdUnit, UE_DOUBLE_SMALL_NUMBER);

    FMMDMmdCameraPose Result;
    Result.Target = ToMmdPosition(UnrealTarget);
    Result.RotationEulerRadians = FVector3f(
        static_cast<float>(FMath::DegreesToRadians(MmdRigRotator.Pitch)),
        static_cast<float>(FMath::DegreesToRadians(-MmdRigRotator.Yaw)),
        static_cast<float>(FMath::DegreesToRadians(MmdRigRotator.Roll)));
    Result.Distance = SignedDistanceCentimeters / SafeScale;
    Result.VerticalFovDegrees = FMath::Clamp(VerticalFovDegrees, 1.0, 170.0);
    Result.bPerspective = bPerspective;
    return Result;
}
