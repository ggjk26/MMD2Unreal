#pragma once

#include "CoreMinimal.h"

namespace MMD
{
class FMMDBinaryReader
{
public:
    explicit FMMDBinaryReader(TConstArrayView<uint8> InBytes)
        : Bytes(InBytes)
    {
    }

    int64 Tell() const { return Offset; }
    int64 Remaining() const { return Bytes.Num() - Offset; }
    bool IsOk() const { return bOk; }
    const FString& GetError() const { return Error; }

    template <typename T>
    bool Read(T& OutValue)
    {
        static_assert(std::is_trivially_copyable_v<T>);
        if (!Require(sizeof(T), TEXT("value")))
        {
            OutValue = T{};
            return false;
        }
        FMemory::Memcpy(&OutValue, Bytes.GetData() + Offset, sizeof(T));
        Offset += sizeof(T);
        return true;
    }

    bool ReadBytes(int64 Count, TConstArrayView<uint8>& OutBytes)
    {
        if (!Require(Count, TEXT("byte range")))
        {
            OutBytes = {};
            return false;
        }
        OutBytes = TConstArrayView<uint8>(Bytes.GetData() + Offset, static_cast<int32>(Count));
        Offset += Count;
        return true;
    }

    bool Skip(int64 Count)
    {
        if (!Require(Count, TEXT("skip range")))
        {
            return false;
        }
        Offset += Count;
        return true;
    }

    bool ReadSignedIndex(uint8 Size, int32& OutIndex);
    bool ReadUnsignedIndex(uint8 Size, int32& OutIndex);
    bool ReadVector2(FVector2f& OutValue);
    bool ReadVector3(FVector3f& OutValue);
    bool ReadVector4(FVector4f& OutValue);
    bool ReadQuat(FQuat4f& OutValue);

    bool ReadCount(int32& OutCount, int32 MaxCount, const TCHAR* Label)
    {
        if (!Read(OutCount))
        {
            return false;
        }
        if (OutCount < 0 || OutCount > MaxCount)
        {
            Fail(FString::Printf(TEXT("Invalid %s count: %d"), Label, OutCount));
            return false;
        }
        return true;
    }

    void Fail(FString Message)
    {
        if (bOk)
        {
            bOk = false;
            Error = MoveTemp(Message);
        }
    }

private:
    bool Require(int64 Count, const TCHAR* Label)
    {
        if (!bOk)
        {
            return false;
        }
        if (Count < 0 || Offset < 0 || Count > Remaining())
        {
            Fail(FString::Printf(TEXT("Unexpected end of file while reading %s (%lld bytes required, %lld remain)"), Label, Count, Remaining()));
            return false;
        }
        return true;
    }

    TConstArrayView<uint8> Bytes;
    int64 Offset = 0;
    bool bOk = true;
    FString Error;
};
}
