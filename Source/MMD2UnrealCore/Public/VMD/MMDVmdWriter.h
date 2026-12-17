#pragma once

#include "CoreMinimal.h"
#include "VMD/MMDVmdTypes.h"

namespace MMD
{
class MMD2UNREALCORE_API FMMDVmdWriter
{
public:
    static bool WriteBytes(const FMMDVmdMotion& Motion, TArray<uint8>& OutBytes, FString& OutError);
    static bool WriteFile(const FString& Filename, const FMMDVmdMotion& Motion, FString& OutError);
};
}
