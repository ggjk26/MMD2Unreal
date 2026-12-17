#include "VMD/MMDVmdCameraEvaluator.h"

#include "Math/MMDBezier.h"

namespace
{
using namespace MMD;

double SegmentAlpha(const FMMDBezierCurve& Curve, int32 Frame, int32 PreviousFrame, int32 NextFrame)
{
    if (NextFrame <= PreviousFrame) return 1.0;
    const double Linear = static_cast<double>(Frame - PreviousFrame) / static_cast<double>(NextFrame - PreviousFrame);
    return FMMDBezier::Evaluate(Curve, Linear);
}

bool IsCameraCut(const FMMDVmdCameraKey& Previous, const FMMDVmdCameraKey& Next)
{
    return Next.FrameNumber == Previous.FrameNumber + 1 &&
        (Previous.TargetPosition != Next.TargetPosition ||
         Previous.Rotation != Next.Rotation ||
         Previous.Distance != Next.Distance ||
         Previous.ViewAngle != Next.ViewAngle ||
         Previous.bPerspective != Next.bPerspective);
}
}

MMD::FMMDVmdCameraEvaluator::FMMDVmdCameraEvaluator(TConstArrayView<FMMDVmdCameraKey> InKeys, int32 InOutputFrameRate)
{
    Keys = TArray<FMMDVmdCameraKey>(InKeys);
    Keys.Sort([](const FMMDVmdCameraKey& A, const FMMDVmdCameraKey& B)
    {
        return A.FrameNumber != B.FrameNumber ? A.FrameNumber < B.FrameNumber : A.SourceOrder < B.SourceOrder;
    });

    for (int32 Index = Keys.Num() - 2; Index >= 0; --Index)
    {
        if (Keys[Index].FrameNumber == Keys[Index + 1].FrameNumber)
        {
            Keys.RemoveAt(Index);
        }
    }
    OutputFrames = BuildOutputKeyFrames(Keys, InOutputFrameRate);
}

TArray<int32> MMD::FMMDVmdCameraEvaluator::BuildOutputKeyFrames(TConstArrayView<FMMDVmdCameraKey> SortedKeys, int32 OutputFrameRate)
{
    const int32 SafeRate = OutputFrameRate == 60 ? 60 : 30;
    TArray<int32> Frames;
    Frames.Reserve(SortedKeys.Num());
    for (const FMMDVmdCameraKey& Key : SortedKeys)
    {
        Frames.Add(FMath::RoundToInt(static_cast<double>(Key.FrameNumber) * SafeRate / 30.0));
    }

    return Frames;
}

MMD::FMMDVmdEvaluatedCamera MMD::FMMDVmdCameraEvaluator::Evaluate(int32 OutputFrame) const
{
    FMMDVmdEvaluatedCamera Result;
    if (Keys.IsEmpty()) return Result;

    int32 Lower = 0;
    int32 Upper = OutputFrames.Num();
    while (Lower < Upper)
    {
        const int32 Middle = Lower + (Upper - Lower) / 2;
        if (OutputFrames[Middle] < OutputFrame) Lower = Middle + 1;
        else Upper = Middle;
    }
    int32 NextIndex = Lower;
    if (NextIndex <= 0)
    {
        const FMMDVmdCameraKey& Key = Keys[0];
        Result.TargetPosition = Key.TargetPosition;
        Result.MmdRigRotation = FMMDCoordinateConverter{}.MakeMmdCameraRotation(Key.Rotation);
        Result.MmdEulerRadians = Key.Rotation;
        Result.Distance = Key.Distance;
        Result.ViewAngle = Key.ViewAngle;
        Result.bPerspective = Key.bPerspective;
        return Result;
    }
    if (NextIndex >= Keys.Num()) NextIndex = Keys.Num() - 1;

    const int32 PreviousIndex = NextIndex - 1;
    const FMMDVmdCameraKey& Previous = Keys[PreviousIndex];
    const FMMDVmdCameraKey& Next = Keys[NextIndex];
    const int32 PreviousFrame = OutputFrames[PreviousIndex];
    const int32 NextFrame = OutputFrames[NextIndex];
    if (OutputFrame >= NextFrame)
    {
        Result.TargetPosition = Next.TargetPosition;
        Result.MmdRigRotation = FMMDCoordinateConverter{}.MakeMmdCameraRotation(Next.Rotation);
        Result.MmdEulerRadians = Next.Rotation;
        Result.Distance = Next.Distance;
        Result.ViewAngle = Next.ViewAngle;
        Result.bPerspective = Next.bPerspective;
        return Result;
    }

    // A changed key on the immediately following 30 fps source frame is an
    // MMD camera cut.  At 60 fps the inserted odd frame must hold the previous
    // view and jump on the next even frame; interpolating it creates a false
    // one-frame whip while compressing the key time breaks the 30 fps clock.
    if (IsCameraCut(Previous, Next))
    {
        Result.TargetPosition = Previous.TargetPosition;
        Result.MmdEulerRadians = Previous.Rotation;
        Result.MmdRigRotation = FMMDCoordinateConverter{}.MakeMmdCameraRotation(Previous.Rotation);
        Result.Distance = Previous.Distance;
        Result.ViewAngle = Previous.ViewAngle;
        Result.bPerspective = Previous.bPerspective;
        return Result;
    }

    Result.TargetPosition.X = FMath::Lerp(Previous.TargetPosition.X, Next.TargetPosition.X,
        SegmentAlpha(Next.TranslationX, OutputFrame, PreviousFrame, NextFrame));
    Result.TargetPosition.Y = FMath::Lerp(Previous.TargetPosition.Y, Next.TargetPosition.Y,
        SegmentAlpha(Next.TranslationY, OutputFrame, PreviousFrame, NextFrame));
    Result.TargetPosition.Z = FMath::Lerp(Previous.TargetPosition.Z, Next.TargetPosition.Z,
        SegmentAlpha(Next.TranslationZ, OutputFrame, PreviousFrame, NextFrame));

    const double RotationAlpha = SegmentAlpha(Next.RotationCurve, OutputFrame, PreviousFrame, NextFrame);
    Result.MmdEulerRadians.X = FMath::Lerp(Previous.Rotation.X, Next.Rotation.X, RotationAlpha);
    Result.MmdEulerRadians.Y = FMath::Lerp(Previous.Rotation.Y, Next.Rotation.Y, RotationAlpha);
    Result.MmdEulerRadians.Z = FMath::Lerp(Previous.Rotation.Z, Next.Rotation.Z, RotationAlpha);
    // VMD camera rotation is authored as Euler channels.  Interpolating the
    // raw values preserves deliberate full turns (the sample contains -360
    // degree keys); quaternion Slerp would silently replace them with the
    // shortest arc and produce a substantially different MMD view.
    Result.MmdRigRotation = FMMDCoordinateConverter{}.MakeMmdCameraRotation(Result.MmdEulerRadians);
    Result.Distance = FMath::Lerp(Previous.Distance, Next.Distance,
        SegmentAlpha(Next.DistanceCurve, OutputFrame, PreviousFrame, NextFrame));
    Result.ViewAngle = FMath::Lerp(static_cast<double>(Previous.ViewAngle), static_cast<double>(Next.ViewAngle),
        SegmentAlpha(Next.ViewAngleCurve, OutputFrame, PreviousFrame, NextFrame));
    Result.bPerspective = Previous.bPerspective;
    return Result;
}

MMD::FMMDUnrealCameraPose MMD::FMMDVmdCameraEvaluator::EvaluateUnreal(int32 OutputFrame, const FMMDCoordinateConverter& Converter) const
{
    const FMMDVmdEvaluatedCamera Evaluated = Evaluate(OutputFrame);
    return Converter.ToUnrealCamera(Evaluated.TargetPosition, Evaluated.MmdRigRotation, Evaluated.Distance,
        Evaluated.ViewAngle, Evaluated.bPerspective);
}
