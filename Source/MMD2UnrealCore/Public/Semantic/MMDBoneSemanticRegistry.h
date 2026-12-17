#pragma once

#include "CoreMinimal.h"
#include "Semantic/MMDBoneSemantic.h"

namespace MMD
{
class MMD2UNREALCORE_API FMMDBoneSemanticRegistry
{
public:
    static FString NormalizeLookupName(const FString& Name);
    static FMMDBoneSemanticMapping ResolveJapaneseName(const FString& Name);
    static FMMDBoneSemanticMapping ResolveEnglishName(const FString& Name);
};
}
