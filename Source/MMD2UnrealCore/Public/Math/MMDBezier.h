#pragma once

#include "VMD/MMDVmdTypes.h"

namespace MMD
{
class MMD2UNREALCORE_API FMMDBezier
{
public:
    static double Evaluate(const FMMDBezierCurve& Curve, double LinearTime);
};
}
