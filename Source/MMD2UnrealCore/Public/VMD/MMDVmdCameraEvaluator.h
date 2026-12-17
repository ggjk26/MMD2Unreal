#pragma once

#include "Math/MMDCoordinateConverter.h"
#include "VMD/MMDVmdTypes.h"

namespace MMD
{
struct FMMDVmdEvaluatedCamera
{
    FVector3f TargetPosition = FVector3f::ZeroVector;
    FQuat MmdRigRotation = FQuat::Identity;
    FVector3f MmdEulerRadians = FVector3f::ZeroVector;
    double Distance = 0.0;
    double ViewAngle = 45.0;
    bool bPerspective = true;
};

class MMD2UNREALCORE_API FMMDVmdCameraEvaluator
{
public:
    FMMDVmdCameraEvaluator(TConstArrayView<FMMDVmdCameraKey> InKeys, int32 InOutputFrameRate);

    bool IsValid() const { return !Keys.IsEmpty(); }
    int32 GetLastOutputFrame() const { return OutputFrames.IsEmpty() ? 0 : OutputFrames.Last(); }
    const TArray<FMMDVmdCameraKey>& GetKeys() const { return Keys; }
    const TArray<int32>& GetOutputKeyFrames() const { return OutputFrames; }
    FMMDVmdEvaluatedCamera Evaluate(int32 OutputFrame) const;
    FMMDUnrealCameraPose EvaluateUnreal(int32 OutputFrame, const FMMDCoordinateConverter& Converter) const;

    static TArray<int32> BuildOutputKeyFrames(TConstArrayView<FMMDVmdCameraKey> SortedKeys, int32 OutputFrameRate);

private:
    TArray<FMMDVmdCameraKey> Keys;
    TArray<int32> OutputFrames;
};
}
