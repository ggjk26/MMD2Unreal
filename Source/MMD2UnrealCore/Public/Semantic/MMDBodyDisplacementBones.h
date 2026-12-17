#pragma once

#include "CoreMinimal.h"
#include "Semantic/MMDBoneSemantic.h"

namespace MMD
{
/** Model bone plus the hierarchy data needed to resolve whole-body displacement carriers. */
struct FMMDBodyDisplacementBone
{
    FName AssetName;
    FString SourceNameJP;
    FString SourceNameEN;
    FName ParentAssetName;
};

/**
 * Resolves the bones that carry whole-character motion in MMD motion data.
 *
 * Root / Center / Groove always qualify. Pelvis-semantic bones such as `腰` only
 * qualify when they contain the spine branch, so the PMX `下半身` leg branch that
 * shares the Pelvis semantic is never treated as a whole-body carrier.
 */
class MMD2UNREALCORE_API FMMDBodyDisplacementBones
{
public:
    static void Collect(TConstArrayView<FMMDBodyDisplacementBone> Bones, TArray<FName>& OutAssetNames);
};
}
