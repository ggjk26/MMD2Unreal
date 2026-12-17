#include "Math/MMDBezier.h"

namespace
{
double Cubic(double P1, double P2, double T)
{
    const double OneMinusT = 1.0 - T;
    return 3.0 * OneMinusT * OneMinusT * T * P1 + 3.0 * OneMinusT * T * T * P2 + T * T * T;
}

}

double MMD::FMMDBezier::Evaluate(const FMMDBezierCurve& Curve, double LinearTime)
{
    const double X = FMath::Clamp(LinearTime, 0.0, 1.0);
    if (X <= 0.0 || X >= 1.0) return X;

    const double X1 = FMath::Clamp(static_cast<double>(Curve.X1) / 127.0, 0.0, 1.0);
    const double Y1 = FMath::Clamp(static_cast<double>(Curve.Y1) / 127.0, 0.0, 1.0);
    const double X2 = FMath::Clamp(static_cast<double>(Curve.X2) / 127.0, 0.0, 1.0);
    const double Y2 = FMath::Clamp(static_cast<double>(Curve.Y2) / 127.0, 0.0, 1.0);

    // AMAP5 VMD behavior (commit ad77e85c...): solve the x component with
    // the same deterministic 15-step binary walk used by VmdBoneWriter.py.
    // Using Newton iterations here changes sampled keys for steep controls.
    double T = 0.5;
    double S = 0.5;
    for (int32 Iteration = 0; Iteration < 15; ++Iteration)
    {
        const double Error = Cubic(X1, X2, T) - X;
        if (FMath::Abs(Error) < 1.0e-4) break;
        const double Step = 1.0 / static_cast<double>(4 << Iteration);
        if (Error > 0.0) T -= Step;
        else T += Step;
        S = 1.0 - T;
    }
    return FMath::Clamp(3.0 * S * S * T * Y1 + 3.0 * S * T * T * Y2 + T * T * T, 0.0, 1.0);
}
