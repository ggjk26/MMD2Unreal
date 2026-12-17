#pragma once

#include "CoreMinimal.h"
#include "Semantic/MMDBoneSemantic.h"

namespace MMD
{
struct FMMDNormalizedSkeleton;

class MMD2UNREALCORE_API FMMDBoneSemanticResolver
{
public:
    static void Resolve(FMMDNormalizedSkeleton& Skeleton);
};
}
