#pragma once

#include "CoreMinimal.h"

namespace MMD::Encoding
{
MMD2UNREALCORE_API bool DecodeCp932(TConstArrayView<uint8> Bytes, FString& OutString);
MMD2UNREALCORE_API bool EncodeCp932(const FString& String, TArray<uint8>& OutBytes);
MMD2UNREALCORE_API bool DecodeUtf8(TConstArrayView<uint8> Bytes, FString& OutString);
MMD2UNREALCORE_API bool DecodeUtf16Le(TConstArrayView<uint8> Bytes, FString& OutString);
}
