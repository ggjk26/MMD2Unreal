#include "MMDBinaryReader.h"

bool MMD::FMMDBinaryReader::ReadSignedIndex(uint8 Size, int32& OutIndex)
{
    switch (Size)
    {
    case 1:
    {
        int8 Value = 0;
        if (!Read(Value)) return false;
        OutIndex = Value;
        return true;
    }
    case 2:
    {
        int16 Value = 0;
        if (!Read(Value)) return false;
        OutIndex = Value;
        return true;
    }
    case 4:
        return Read(OutIndex);
    default:
        Fail(FString::Printf(TEXT("Unsupported signed index size: %u"), Size));
        OutIndex = INDEX_NONE;
        return false;
    }
}

bool MMD::FMMDBinaryReader::ReadUnsignedIndex(uint8 Size, int32& OutIndex)
{
    switch (Size)
    {
    case 1:
    {
        uint8 Value = 0;
        if (!Read(Value)) return false;
        OutIndex = Value;
        return true;
    }
    case 2:
    {
        uint16 Value = 0;
        if (!Read(Value)) return false;
        OutIndex = Value;
        return true;
    }
    case 4:
    {
        uint32 Value = 0;
        if (!Read(Value)) return false;
        if (Value > static_cast<uint32>(MAX_int32))
        {
            Fail(TEXT("Unsigned index exceeds int32 range"));
            return false;
        }
        OutIndex = static_cast<int32>(Value);
        return true;
    }
    default:
        Fail(FString::Printf(TEXT("Unsupported unsigned index size: %u"), Size));
        OutIndex = INDEX_NONE;
        return false;
    }
}

bool MMD::FMMDBinaryReader::ReadVector2(FVector2f& OutValue)
{
    return Read(OutValue.X) && Read(OutValue.Y);
}

bool MMD::FMMDBinaryReader::ReadVector3(FVector3f& OutValue)
{
    return Read(OutValue.X) && Read(OutValue.Y) && Read(OutValue.Z);
}

bool MMD::FMMDBinaryReader::ReadVector4(FVector4f& OutValue)
{
    return Read(OutValue.X) && Read(OutValue.Y) && Read(OutValue.Z) && Read(OutValue.W);
}

bool MMD::FMMDBinaryReader::ReadQuat(FQuat4f& OutValue)
{
    return Read(OutValue.X) && Read(OutValue.Y) && Read(OutValue.Z) && Read(OutValue.W);
}
