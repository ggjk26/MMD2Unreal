#pragma once

#include "MMDParseResult.h"
#include "PMX/MMDPmxTypes.h"

namespace MMD
{
class MMD2UNREALCORE_API FMMDPmxParser
{
public:
    static FMMDParseResult ParseFile(const FString& Filename, FMMDPmxModel& OutModel);
    static FMMDParseResult ParseBytes(TConstArrayView<uint8> Bytes, FMMDPmxModel& OutModel);
};
}
