#include "VMD/MMDVmdCameraCompiler.h"

#include "Math/MMDBezier.h"
#include "VMD/MMDVmdCameraEvaluator.h"

namespace
{
using namespace MMD;

constexpr double CurveEpsilon = 1.0e-9;

FMMDBezierCurve MakeCurve(const int32 Controls[4])
{
    FMMDBezierCurve Curve;
    Curve.X1 = static_cast<uint8>(Controls[0]);
    Curve.Y1 = static_cast<uint8>(Controls[1]);
    Curve.X2 = static_cast<uint8>(Controls[2]);
    Curve.Y2 = static_cast<uint8>(Controls[3]);
    return Curve;
}

bool IsValidCurveControls(const int32 Controls[4])
{
    return Controls[0] >= 0 && Controls[0] <= 127 &&
        Controls[1] >= 0 && Controls[1] <= 127 &&
        Controls[2] >= 0 && Controls[2] <= 127 &&
        Controls[3] >= 0 && Controls[3] <= 127 &&
        Controls[0] <= Controls[2];
}

template <typename Objective>
FMMDBezierCurve OptimizeCurve(Objective&& EvaluateObjective)
{
    int32 Controls[4] = { 20, 20, 107, 107 };
    double Best = EvaluateObjective(MakeCurve(Controls));
    constexpr int32 Steps[] = { 32, 16, 8, 4, 2, 1 };

    for (const int32 Step : Steps)
    {
        bool bChanged = true;
        for (int32 Pass = 0; Pass < 4 && bChanged; ++Pass)
        {
            bChanged = false;
            for (int32 ControlIndex = 0; ControlIndex < 4; ++ControlIndex)
            {
                int32 BestControls[4] = { Controls[0], Controls[1], Controls[2], Controls[3] };
                double LocalBest = Best;
                for (const int32 Direction : { -1, 1 })
                {
                    int32 Candidate[4] = { Controls[0], Controls[1], Controls[2], Controls[3] };
                    Candidate[ControlIndex] = FMath::Clamp(Candidate[ControlIndex] + Direction * Step, 0, 127);
                    if (!IsValidCurveControls(Candidate)) continue;
                    const double Score = EvaluateObjective(MakeCurve(Candidate));
                    if (Score + CurveEpsilon < LocalBest)
                    {
                        LocalBest = Score;
                        FMemory::Memcpy(BestControls, Candidate, sizeof(BestControls));
                    }
                }
                if (LocalBest + CurveEpsilon < Best)
                {
                    FMemory::Memcpy(Controls, BestControls, sizeof(Controls));
                    Best = LocalBest;
                    bChanged = true;
                }
            }
        }
    }
    return MakeCurve(Controls);
}

double SegmentTime(const FMMDVmdCameraSample& Sample,
    const FMMDVmdCameraSample& Start, const FMMDVmdCameraSample& End)
{
    const int32 Span = End.FrameNumber - Start.FrameNumber;
    if (Span <= 0) return 1.0;
    return FMath::Clamp(
        static_cast<double>(Sample.FrameNumber - Start.FrameNumber) / static_cast<double>(Span),
        0.0,
        1.0);
}

template <typename Getter>
FMMDBezierCurve FitScalarCurve(TConstArrayView<FMMDVmdCameraSample> Samples,
    int32 StartIndex, int32 EndIndex, Getter&& GetValue)
{
    if (EndIndex <= StartIndex + 1) return FMMDBezierCurve{};
    const double StartValue = GetValue(Samples[StartIndex]);
    const double EndValue = GetValue(Samples[EndIndex]);

    return OptimizeCurve([&](const FMMDBezierCurve& Curve)
    {
        double Score = 0.0;
        for (int32 Index = StartIndex + 1; Index < EndIndex; ++Index)
        {
            const double T = SegmentTime(Samples[Index], Samples[StartIndex], Samples[EndIndex]);
            const double Alpha = FMMDBezier::Evaluate(Curve, T);
            const double Predicted = FMath::Lerp(StartValue, EndValue, Alpha);
            const double Error = Predicted - GetValue(Samples[Index]);
            Score += Error * Error;
        }
        return Score;
    });
}

FMMDBezierCurve FitRotationCurve(TConstArrayView<FMMDVmdCameraSample> Samples,
    int32 StartIndex, int32 EndIndex)
{
    if (EndIndex <= StartIndex + 1) return FMMDBezierCurve{};
    const FVector3f StartValue = Samples[StartIndex].Pose.RotationEulerRadians;
    const FVector3f EndValue = Samples[EndIndex].Pose.RotationEulerRadians;

    return OptimizeCurve([&](const FMMDBezierCurve& Curve)
    {
        double Score = 0.0;
        for (int32 Index = StartIndex + 1; Index < EndIndex; ++Index)
        {
            const double T = SegmentTime(Samples[Index], Samples[StartIndex], Samples[EndIndex]);
            const double Alpha = FMMDBezier::Evaluate(Curve, T);
            const FVector3f Predicted(
                static_cast<float>(FMath::Lerp(static_cast<double>(StartValue.X), static_cast<double>(EndValue.X), Alpha)),
                static_cast<float>(FMath::Lerp(static_cast<double>(StartValue.Y), static_cast<double>(EndValue.Y), Alpha)),
                static_cast<float>(FMath::Lerp(static_cast<double>(StartValue.Z), static_cast<double>(EndValue.Z), Alpha)));
            const FVector3f Error = Predicted - Samples[Index].Pose.RotationEulerRadians;
            Score += static_cast<double>(Error.SizeSquared());
        }
        return Score;
    });
}

uint32 QuantizeViewAngle(double Degrees)
{
    return static_cast<uint32>(FMath::Clamp(FMath::RoundToInt(Degrees), 1, 170));
}

struct FSegmentCurves
{
    FMMDBezierCurve X;
    FMMDBezierCurve Y;
    FMMDBezierCurve Z;
    FMMDBezierCurve Rotation;
    FMMDBezierCurve Distance;
    FMMDBezierCurve ViewAngle;
};

FSegmentCurves FitSegment(TConstArrayView<FMMDVmdCameraSample> Samples, int32 StartIndex, int32 EndIndex)
{
    FSegmentCurves Result;
    Result.X = FitScalarCurve(Samples, StartIndex, EndIndex,
        [](const FMMDVmdCameraSample& S) { return static_cast<double>(S.Pose.Target.X); });
    Result.Y = FitScalarCurve(Samples, StartIndex, EndIndex,
        [](const FMMDVmdCameraSample& S) { return static_cast<double>(S.Pose.Target.Y); });
    Result.Z = FitScalarCurve(Samples, StartIndex, EndIndex,
        [](const FMMDVmdCameraSample& S) { return static_cast<double>(S.Pose.Target.Z); });
    Result.Rotation = FitRotationCurve(Samples, StartIndex, EndIndex);
    Result.Distance = FitScalarCurve(Samples, StartIndex, EndIndex,
        [](const FMMDVmdCameraSample& S) { return S.Pose.Distance; });
    Result.ViewAngle = FitScalarCurve(Samples, StartIndex, EndIndex,
        [](const FMMDVmdCameraSample& S) { return static_cast<double>(QuantizeViewAngle(S.Pose.VerticalFovDegrees)); });
    return Result;
}

FMMDMmdCameraPose EvaluateSegment(const FMMDVmdCameraSample& Start,
    const FMMDVmdCameraSample& End, const FSegmentCurves& Curves,
    const FMMDVmdCameraSample& Sample)
{
    const double T = SegmentTime(Sample, Start, End);
    FMMDMmdCameraPose Result;
    Result.Target.X = static_cast<float>(FMath::Lerp(static_cast<double>(Start.Pose.Target.X), static_cast<double>(End.Pose.Target.X), FMMDBezier::Evaluate(Curves.X, T)));
    Result.Target.Y = static_cast<float>(FMath::Lerp(static_cast<double>(Start.Pose.Target.Y), static_cast<double>(End.Pose.Target.Y), FMMDBezier::Evaluate(Curves.Y, T)));
    Result.Target.Z = static_cast<float>(FMath::Lerp(static_cast<double>(Start.Pose.Target.Z), static_cast<double>(End.Pose.Target.Z), FMMDBezier::Evaluate(Curves.Z, T)));

    const double RotationAlpha = FMMDBezier::Evaluate(Curves.Rotation, T);
    Result.RotationEulerRadians.X = static_cast<float>(FMath::Lerp(static_cast<double>(Start.Pose.RotationEulerRadians.X), static_cast<double>(End.Pose.RotationEulerRadians.X), RotationAlpha));
    Result.RotationEulerRadians.Y = static_cast<float>(FMath::Lerp(static_cast<double>(Start.Pose.RotationEulerRadians.Y), static_cast<double>(End.Pose.RotationEulerRadians.Y), RotationAlpha));
    Result.RotationEulerRadians.Z = static_cast<float>(FMath::Lerp(static_cast<double>(Start.Pose.RotationEulerRadians.Z), static_cast<double>(End.Pose.RotationEulerRadians.Z), RotationAlpha));

    Result.Distance = FMath::Lerp(Start.Pose.Distance, End.Pose.Distance, FMMDBezier::Evaluate(Curves.Distance, T));
    Result.VerticalFovDegrees = FMath::Lerp(
        static_cast<double>(QuantizeViewAngle(Start.Pose.VerticalFovDegrees)),
        static_cast<double>(QuantizeViewAngle(End.Pose.VerticalFovDegrees)),
        FMMDBezier::Evaluate(Curves.ViewAngle, T));
    Result.bPerspective = Start.Pose.bPerspective;
    return Result;
}

double RotationErrorDegrees(const FVector3f& A, const FVector3f& B)
{
    const FMMDCoordinateConverter Converter;
    const FQuat QA = Converter.MakeMmdCameraRotation(A);
    const FQuat QB = Converter.MakeMmdCameraRotation(B);
    return FMath::RadiansToDegrees(QA.AngularDistance(QB));
}

double ErrorRatio(const FMMDMmdCameraPose& Actual, const FMMDMmdCameraPose& Predicted,
    const FMMDVmdCameraCompileSettings& Settings)
{
    if (Actual.bPerspective != Predicted.bPerspective) return TNumericLimits<double>::Max();
    const double PositionTolerance = FMath::Max(Settings.PositionToleranceMmd, UE_DOUBLE_SMALL_NUMBER);
    const double DistanceTolerance = FMath::Max(Settings.DistanceToleranceMmd, UE_DOUBLE_SMALL_NUMBER);
    const double RotationTolerance = FMath::Max(Settings.RotationToleranceDegrees, UE_DOUBLE_SMALL_NUMBER);
    const double ViewTolerance = FMath::Max(Settings.ViewAngleToleranceDegrees, UE_DOUBLE_SMALL_NUMBER);

    const double PositionError = static_cast<double>((Actual.Target - Predicted.Target).Size());
    const double DistanceError = FMath::Abs(Actual.Distance - Predicted.Distance);
    const double RotationError = RotationErrorDegrees(Actual.RotationEulerRadians, Predicted.RotationEulerRadians);
    const double ViewError = FMath::Abs(Actual.VerticalFovDegrees - Predicted.VerticalFovDegrees);
    return FMath::Max(
        PositionError / PositionTolerance,
        DistanceError / DistanceTolerance,
        RotationError / RotationTolerance,
        ViewError / ViewTolerance);
}

bool DirectionTurns(double A, double B, double C)
{
    const double Before = B - A;
    const double After = C - B;
    if (FMath::Abs(Before) < 1.0e-7 || FMath::Abs(After) < 1.0e-7) return false;
    return (Before > 0.0) != (After > 0.0);
}

bool IsFeatureKey(const FMMDVmdCameraSample& A, const FMMDVmdCameraSample& B, const FMMDVmdCameraSample& C)
{
    if (B.bPreferredKey) return true;
    if (DirectionTurns(A.Pose.Target.X, B.Pose.Target.X, C.Pose.Target.X) ||
        DirectionTurns(A.Pose.Target.Y, B.Pose.Target.Y, C.Pose.Target.Y) ||
        DirectionTurns(A.Pose.Target.Z, B.Pose.Target.Z, C.Pose.Target.Z) ||
        DirectionTurns(A.Pose.Distance, B.Pose.Distance, C.Pose.Distance) ||
        DirectionTurns(A.Pose.VerticalFovDegrees, B.Pose.VerticalFovDegrees, C.Pose.VerticalFovDegrees) ||
        DirectionTurns(A.Pose.RotationEulerRadians.X, B.Pose.RotationEulerRadians.X, C.Pose.RotationEulerRadians.X) ||
        DirectionTurns(A.Pose.RotationEulerRadians.Y, B.Pose.RotationEulerRadians.Y, C.Pose.RotationEulerRadians.Y) ||
        DirectionTurns(A.Pose.RotationEulerRadians.Z, B.Pose.RotationEulerRadians.Z, C.Pose.RotationEulerRadians.Z))
    {
        return true;
    }
    return false;
}

FMMDVmdCameraKey MakeKey(const FMMDVmdCameraSample& Sample, uint32 SourceOrder)
{
    FMMDVmdCameraKey Key;
    Key.FrameNumber = static_cast<uint32>(FMath::Max(0, Sample.FrameNumber));
    Key.Distance = static_cast<float>(Sample.Pose.Distance);
    Key.TargetPosition = Sample.Pose.Target;
    Key.Rotation = Sample.Pose.RotationEulerRadians;
    Key.ViewAngle = QuantizeViewAngle(Sample.Pose.VerticalFovDegrees);
    Key.bPerspective = Sample.Pose.bPerspective;
    Key.SourceOrder = SourceOrder;
    return Key;
}

void ApplyCurves(FMMDVmdCameraKey& Destination, const FSegmentCurves& Curves)
{
    Destination.TranslationX = Curves.X;
    Destination.TranslationY = Curves.Y;
    Destination.TranslationZ = Curves.Z;
    Destination.RotationCurve = Curves.Rotation;
    Destination.DistanceCurve = Curves.Distance;
    Destination.ViewAngleCurve = Curves.ViewAngle;
}

bool ValidateInput(TConstArrayView<FMMDVmdCameraSample> Samples,
    const FMMDVmdCameraCompileSettings& Settings, FString& OutError)
{
    if (Samples.IsEmpty())
    {
        OutError = TEXT("Camera compiler received no samples");
        return false;
    }
    if (Settings.MaxOutputKeys < 2)
    {
        OutError = TEXT("Camera compiler MaxOutputKeys must be at least 2");
        return false;
    }
    for (int32 Index = 0; Index < Samples.Num(); ++Index)
    {
        if (Samples[Index].FrameNumber < 0)
        {
            OutError = TEXT("Camera compiler does not accept negative VMD frames");
            return false;
        }
        if (Index > 0 && Samples[Index].FrameNumber <= Samples[Index - 1].FrameNumber)
        {
            OutError = TEXT("Camera compiler samples must be strictly increasing by frame number");
            return false;
        }
    }
    return true;
}
}

bool MMD::FMMDVmdCameraCompiler::Compile(TConstArrayView<FMMDVmdCameraSample> Samples,
    const FMMDVmdCameraCompileSettings& Settings, TArray<FMMDVmdCameraKey>& OutKeys,
    FMMDVmdCameraCompileReport& OutReport, FString& OutError)
{
    OutKeys.Reset();
    OutReport = {};
    OutError.Reset();
    OutReport.DenseSampleCount = Samples.Num();
    if (!ValidateInput(Samples, Settings, OutError)) return false;

    if (Samples.Num() == 1)
    {
        OutKeys.Add(MakeKey(Samples[0], 0));
        OutReport.OutputKeyCount = 1;
        return true;
    }

    TSet<int32> Selected;
    Selected.Add(0);
    Selected.Add(Samples.Num() - 1);

    for (int32 Index = 1; Index < Samples.Num(); ++Index)
    {
        if (Samples[Index].bCutStart ||
            Samples[Index].Pose.bPerspective != Samples[Index - 1].Pose.bPerspective)
        {
            Selected.Add(Index - 1);
            Selected.Add(Index);
        }
    }
    for (int32 Index = 1; Index + 1 < Samples.Num(); ++Index)
    {
        if (IsFeatureKey(Samples[Index - 1], Samples[Index], Samples[Index + 1]))
        {
            Selected.Add(Index);
        }
    }

    auto BuildSortedSelected = [&Selected]()
    {
        TArray<int32> Result = Selected.Array();
        Result.Sort();
        return Result;
    };

    TArray<TPair<int32, int32>> Pending;
    {
        const TArray<int32> Initial = BuildSortedSelected();
        for (int32 Index = 1; Index < Initial.Num(); ++Index)
        {
            Pending.Emplace(Initial[Index - 1], Initial[Index]);
        }
    }

    while (!Pending.IsEmpty())
    {
        const TPair<int32, int32> Segment = Pending.Pop(EAllowShrinking::No);
        const int32 StartIndex = Segment.Key;
        const int32 EndIndex = Segment.Value;
        if (EndIndex <= StartIndex + 1) continue;

        const FSegmentCurves Curves = FitSegment(Samples, StartIndex, EndIndex);
        double WorstRatio = 0.0;
        int32 WorstIndex = INDEX_NONE;
        for (int32 Index = StartIndex + 1; Index < EndIndex; ++Index)
        {
            const FMMDMmdCameraPose Predicted = EvaluateSegment(
                Samples[StartIndex], Samples[EndIndex], Curves, Samples[Index]);
            const double Ratio = ErrorRatio(Samples[Index].Pose, Predicted, Settings);
            if (Ratio > WorstRatio)
            {
                WorstRatio = Ratio;
                WorstIndex = Index;
            }
        }

        if (WorstRatio > 1.0 && WorstIndex != INDEX_NONE)
        {
            if (Selected.Num() >= Settings.MaxOutputKeys)
            {
                OutError = FString::Printf(TEXT("Camera compiler exceeded MaxOutputKeys (%d)"), Settings.MaxOutputKeys);
                return false;
            }
            Selected.Add(WorstIndex);
            Pending.Emplace(StartIndex, WorstIndex);
            Pending.Emplace(WorstIndex, EndIndex);
        }
    }

    const TArray<int32> SelectedIndices = BuildSortedSelected();
    OutKeys.Reserve(SelectedIndices.Num());
    for (int32 KeyIndex = 0; KeyIndex < SelectedIndices.Num(); ++KeyIndex)
    {
        OutKeys.Add(MakeKey(Samples[SelectedIndices[KeyIndex]], static_cast<uint32>(KeyIndex)));
        if (KeyIndex > 0)
        {
            ApplyCurves(OutKeys.Last(), FitSegment(Samples, SelectedIndices[KeyIndex - 1], SelectedIndices[KeyIndex]));
        }
    }

    FMMDVmdCameraEvaluator Evaluator(OutKeys, 30);
    for (const FMMDVmdCameraSample& Sample : Samples)
    {
        const FMMDVmdEvaluatedCamera Evaluated = Evaluator.Evaluate(Sample.FrameNumber);
        const double PositionError = static_cast<double>((Sample.Pose.Target - Evaluated.TargetPosition).Size());
        const double DistanceError = FMath::Abs(Sample.Pose.Distance - Evaluated.Distance);
        const double RotationError = RotationErrorDegrees(Sample.Pose.RotationEulerRadians, Evaluated.MmdEulerRadians);
        const double ViewError = FMath::Abs(Sample.Pose.VerticalFovDegrees - Evaluated.ViewAngle);

        OutReport.MaxPositionErrorMmd = FMath::Max(OutReport.MaxPositionErrorMmd, PositionError);
        OutReport.MaxDistanceErrorMmd = FMath::Max(OutReport.MaxDistanceErrorMmd, DistanceError);
        OutReport.MaxRotationErrorDegrees = FMath::Max(OutReport.MaxRotationErrorDegrees, RotationError);
        OutReport.MaxViewAngleErrorDegrees = FMath::Max(OutReport.MaxViewAngleErrorDegrees, ViewError);

        if (Sample.Pose.bPerspective != Evaluated.bPerspective ||
            PositionError > Settings.PositionToleranceMmd + 1.0e-6 ||
            DistanceError > Settings.DistanceToleranceMmd + 1.0e-6 ||
            RotationError > Settings.RotationToleranceDegrees + 1.0e-6 ||
            ViewError > Settings.ViewAngleToleranceDegrees + 1.0e-6)
        {
            OutError = FString::Printf(
                TEXT("Compiled camera VMD exceeds tolerance at frame %d (position %.6f MMD, distance %.6f MMD, rotation %.6f deg, view %.6f deg)"),
                Sample.FrameNumber, PositionError, DistanceError, RotationError, ViewError);
            OutKeys.Reset();
            return false;
        }
    }

    OutReport.OutputKeyCount = OutKeys.Num();
    return true;
}
