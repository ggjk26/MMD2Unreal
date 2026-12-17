#pragma once

#include "CoreTypes.h"

namespace MMD
{
/**
 * Version of the coordinate basis used when converting PMX/VMD data into UE.
 *
 * v1: legacy MMD2Unreal coordinate convention used before the mannequin-space
 *     alignment change.
 * v2: MMD right(+X), up(+Y), forward(+Z) -> UE right(-X), up(+Z), forward(+Y).
 * v3: rotate the v2 asset basis 180 degrees around UE Z so MMD forward(+Z)
 *     maps to the intended UE asset front(-Y): UE right(+X), up(+Z), forward(-Y).
 *
 * Increment this whenever persisted imported data becomes incompatible because
 * the MMD <-> UE coordinate convention changes.
 */
inline constexpr int32 CurrentCoordinateConversionVersion = 3;
}
