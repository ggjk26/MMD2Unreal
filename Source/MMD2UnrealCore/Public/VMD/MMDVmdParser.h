#pragma once

#include "MMDParseResult.h"
#include "VMD/MMDVmdTypes.h"

namespace MMD
{
class MMD2UNREALCORE_API FMMDVmdParser
{
public:
    static FMMDParseResult ParseFile(const FString& Filename, FMMDVmdMotion& OutMotion);
    static FMMDParseResult ParseBytes(TConstArrayView<uint8> Bytes, FMMDVmdMotion& OutMotion);
};
}
