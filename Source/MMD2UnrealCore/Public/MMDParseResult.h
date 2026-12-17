#pragma once

#include "CoreMinimal.h"

namespace MMD
{
struct FMMDParseResult
{
    bool bSuccess = false;
    int64 ErrorOffset = INDEX_NONE;
    FString Error;
    TArray<FString> Warnings;

    static FMMDParseResult Success()
    {
        FMMDParseResult Result;
        Result.bSuccess = true;
        return Result;
    }

    static FMMDParseResult Failure(int64 Offset, FString Message)
    {
        FMMDParseResult Result;
        Result.ErrorOffset = Offset;
        Result.Error = MoveTemp(Message);
        return Result;
    }
};
}
