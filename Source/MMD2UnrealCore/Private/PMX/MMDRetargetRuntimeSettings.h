#pragma once

#include "Retargeter/IKRetargetOps.h"

namespace MMD
{
// Runtime profiles may change execution gates without rebuilding the op's
// cached bone bindings. UE 5.9 evaluates mesh LOD and quality tiers separately.
inline void CopyRetargetRuntimeFlags(FIKRetargetOpSettingsBase& Dest,
    const FIKRetargetOpSettingsBase& Source)
{
    Dest.bEnabled = Source.bEnabled;
    Dest.MaxLOD = Source.MaxLOD;
    Dest.MinTier = Source.MinTier;
    Dest.MaxTier = Source.MaxTier;
    Dest.bDebugDraw = Source.bDebugDraw;
}
}
