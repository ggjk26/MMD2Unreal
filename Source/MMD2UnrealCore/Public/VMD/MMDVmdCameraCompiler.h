#pragma once

#include "CoreMinimal.h"
#include "Math/MMDCoordinateConverter.h"
#include "VMD/MMDVmdTypes.h"

namespace MMD
{
struct FMMDVmdCameraSample
{
    int32 FrameNumber = 0;
    FMMDMmdCameraPose Pose;
    /** True on the first frame of a new Sequencer camera cut/shot. */
    bool bCutStart = false;
    /** Authoring hint. Preferred times are kept unless doing so would violate format rules. */
    bool bPreferredKey = false;
};

struct FMMDVmdCameraCompileSettings
{
    /** Position error in MMD units. 0.125 equals 1 cm at the project standard scale. */
    double PositionToleranceMmd = 0.125;
    double DistanceToleranceMmd = 0.125;
    double RotationToleranceDegrees = 0.05;
    /** VMD stores ViewAngle as an integer, so values below 0.5 degrees are not generally achievable. */
    double ViewAngleToleranceDegrees = 0.5;
    int32 MaxOutputKeys = 200000;
};

struct FMMDVmdCameraCompileReport
{
    int32 DenseSampleCount = 0;
    int32 OutputKeyCount = 0;
    double MaxPositionErrorMmd = 0.0;
    double MaxDistanceErrorMmd = 0.0;
    double MaxRotationErrorDegrees = 0.0;
    double MaxViewAngleErrorDegrees = 0.0;
};

/**
 * Compiles dense 30 fps MMD-camera ground truth into sparse VMD camera keys.
 * Curves are fitted in VMD's quantized Bezier domain and any segment that
 * exceeds the configured visual tolerances is recursively split.
 */
class MMD2UNREALCORE_API FMMDVmdCameraCompiler
{
public:
    static bool Compile(TConstArrayView<FMMDVmdCameraSample> Samples,
        const FMMDVmdCameraCompileSettings& Settings,
        TArray<FMMDVmdCameraKey>& OutKeys,
        FMMDVmdCameraCompileReport& OutReport,
        FString& OutError);
};
}
