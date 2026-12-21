#pragma once

#include "Retargeter/IKRetargetOps.h"
#include <type_traits>

// Compile against the selected engine's actual base struct. Do not mirror
// UPROPERTYs here: the IKRig property redirect handles saved mesh LOD limits.
static_assert(std::is_same_v<decltype(FIKRetargetOpSettingsBase::MaxLOD), int32>);
static_assert(std::is_same_v<decltype(FIKRetargetOpSettingsBase::MinTier), int32>);
static_assert(std::is_same_v<decltype(FIKRetargetOpSettingsBase::MaxTier), int32>);

namespace MMD
{
// Runtime profiles may change execution gates without rebuilding the op's
// cached bone bindings. MaxLOD is an inclusive mesh LOD cap. The independent
// inclusive MinTier/MaxTier range uses the asset's quality policy. INDEX_NONE
// removes a limit, so an unbounded override must also overwrite a prior cap.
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
