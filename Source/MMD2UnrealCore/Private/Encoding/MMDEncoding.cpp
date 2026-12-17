#include "Encoding/MMDEncoding.h"

#include "Containers/StringConv.h"

#if PLATFORM_WINDOWS
#include "Windows/AllowWindowsPlatformTypes.h"
#include <Windows.h>
#include "Windows/HideWindowsPlatformTypes.h"
#endif

namespace
{
TConstArrayView<uint8> TrimAtNull(TConstArrayView<uint8> Bytes)
{
    int32 Length = 0;
    while (Length < Bytes.Num() && Bytes[Length] != 0)
    {
        ++Length;
    }
    return Bytes.Left(Length);
}
}

bool MMD::Encoding::DecodeCp932(TConstArrayView<uint8> Bytes, FString& OutString)
{
    Bytes = TrimAtNull(Bytes);
    OutString.Reset();
    if (Bytes.IsEmpty())
    {
        return true;
    }

#if PLATFORM_WINDOWS
    const int32 Required = ::MultiByteToWideChar(932, 0, reinterpret_cast<const char*>(Bytes.GetData()), Bytes.Num(), nullptr, 0);
    if (Required <= 0)
    {
        return false;
    }

    TArray<WIDECHAR> Buffer;
    Buffer.SetNumUninitialized(Required + 1);
    const int32 Written = ::MultiByteToWideChar(932, 0, reinterpret_cast<const char*>(Bytes.GetData()), Bytes.Num(), Buffer.GetData(), Required);
    if (Written != Required)
    {
        return false;
    }
    Buffer[Written] = 0;
    OutString = FString(Written, Buffer.GetData());
    return true;
#else
    return DecodeUtf8(Bytes, OutString);
#endif
}

bool MMD::Encoding::EncodeCp932(const FString& String, TArray<uint8>& OutBytes)
{
    OutBytes.Reset();
    if (String.IsEmpty())
    {
        return true;
    }

#if PLATFORM_WINDOWS
    BOOL bUsedDefaultChar = false;
    const int32 Required = ::WideCharToMultiByte(
        932,
        WC_NO_BEST_FIT_CHARS,
        reinterpret_cast<LPCWCH>(*String),
        String.Len(),
        nullptr,
        0,
        nullptr,
        &bUsedDefaultChar);
    if (Required <= 0 || bUsedDefaultChar)
    {
        return false;
    }

    OutBytes.SetNumUninitialized(Required);
    bUsedDefaultChar = false;
    const int32 Written = ::WideCharToMultiByte(
        932,
        WC_NO_BEST_FIT_CHARS,
        reinterpret_cast<LPCWCH>(*String),
        String.Len(),
        reinterpret_cast<LPSTR>(OutBytes.GetData()),
        Required,
        nullptr,
        &bUsedDefaultChar);
    if (Written != Required || bUsedDefaultChar)
    {
        OutBytes.Reset();
        return false;
    }
    return true;
#else
    FTCHARToUTF8 Converted(*String, String.Len());
    OutBytes.Append(reinterpret_cast<const uint8*>(Converted.Get()), Converted.Length());
    return true;
#endif
}

bool MMD::Encoding::DecodeUtf8(TConstArrayView<uint8> Bytes, FString& OutString)
{
    Bytes = TrimAtNull(Bytes);
    FUTF8ToTCHAR Converted(reinterpret_cast<const ANSICHAR*>(Bytes.GetData()), Bytes.Num());
    OutString = FString(Converted.Length(), Converted.Get());
    return true;
}

bool MMD::Encoding::DecodeUtf16Le(TConstArrayView<uint8> Bytes, FString& OutString)
{
    if ((Bytes.Num() & 1) != 0)
    {
        return false;
    }

    const int32 UnitCount = Bytes.Num() / 2;
    TArray<UTF16CHAR> Units;
    Units.SetNumUninitialized(UnitCount + 1);
    for (int32 Index = 0; Index < UnitCount; ++Index)
    {
        Units[Index] = static_cast<UTF16CHAR>(Bytes[Index * 2] | (static_cast<uint16>(Bytes[Index * 2 + 1]) << 8));
    }
    Units[UnitCount] = 0;

    FUTF16ToTCHAR Converted(Units.GetData(), UnitCount);
    OutString = FString(Converted.Length(), Converted.Get());
    return true;
}
