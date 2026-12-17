#include "VMD/MMDVmdParser.h"

#include "Encoding/MMDEncoding.h"
#include "MMDBinaryReader.h"
#include "Misc/FileHelper.h"

namespace
{
using namespace MMD;

constexpr int32 MaxKeys = 20'000'000;
constexpr int32 MaxIkStates = 1'000'000;

bool ReadCp932Fixed(FMMDBinaryReader& Reader, int32 ByteCount, FString& OutString)
{
    TConstArrayView<uint8> Bytes;
    if (!Reader.ReadBytes(ByteCount, Bytes)) return false;
    if (!Encoding::DecodeCp932(Bytes, OutString))
    {
        Reader.Fail(TEXT("Invalid CP932 string in VMD"));
        return false;
    }
    return true;
}

FMMDBezierCurve BoneCurve(const uint8* Raw, int32 Channel)
{
    FMMDBezierCurve Curve;
    Curve.X1 = Raw[Channel];
    Curve.Y1 = Raw[Channel + 4];
    Curve.X2 = Raw[Channel + 8];
    Curve.Y2 = Raw[Channel + 12];
    return Curve;
}

FMMDBezierCurve CameraCurve(const uint8* Raw, int32 Channel)
{
    const int32 Base = Channel * 4;
    FMMDBezierCurve Curve;
    Curve.X1 = Raw[Base];
    Curve.X2 = Raw[Base + 1];
    Curve.Y1 = Raw[Base + 2];
    Curve.Y2 = Raw[Base + 3];
    return Curve;
}

bool ReadBoneKeys(FMMDBinaryReader& Reader, TArray<FMMDVmdBoneKey>& OutKeys)
{
    int32 Count = 0;
    if (!Reader.ReadCount(Count, MaxKeys, TEXT("VMD bone key"))) return false;
    OutKeys.SetNum(Count);
    for (int32 Index = 0; Index < Count; ++Index)
    {
        FMMDVmdBoneKey& Key = OutKeys[Index];
        uint8 Raw[64]{};
        TConstArrayView<uint8> RawView;
        if (!ReadCp932Fixed(Reader, 15, Key.BoneNameJP) || !Reader.Read(Key.FrameNumber) ||
            !Reader.ReadVector3(Key.Translation) || !Reader.ReadQuat(Key.Rotation) || !Reader.ReadBytes(64, RawView)) return false;
        FMemory::Memcpy(Raw, RawView.GetData(), 64);
        Key.TranslationX = BoneCurve(Raw, 0);
        Key.TranslationY = BoneCurve(Raw, 1);
        Key.TranslationZ = BoneCurve(Raw, 2);
        Key.RotationCurve = BoneCurve(Raw, 3);
        Key.SourceOrder = Index;
        if (!Key.Rotation.IsNormalized()) Key.Rotation.Normalize();
    }
    return true;
}

bool ReadMorphKeys(FMMDBinaryReader& Reader, TArray<FMMDVmdMorphKey>& OutKeys)
{
    int32 Count = 0;
    if (!Reader.ReadCount(Count, MaxKeys, TEXT("VMD morph key"))) return false;
    OutKeys.SetNum(Count);
    for (int32 Index = 0; Index < Count; ++Index)
    {
        FMMDVmdMorphKey& Key = OutKeys[Index];
        if (!ReadCp932Fixed(Reader, 15, Key.MorphNameJP) || !Reader.Read(Key.FrameNumber) || !Reader.Read(Key.Weight)) return false;
        Key.SourceOrder = Index;
    }
    return true;
}

bool ReadCameraKeys(FMMDBinaryReader& Reader, TArray<FMMDVmdCameraKey>& OutKeys)
{
    int32 Count = 0;
    if (!Reader.ReadCount(Count, MaxKeys, TEXT("VMD camera key"))) return false;
    OutKeys.SetNum(Count);
    for (int32 Index = 0; Index < Count; ++Index)
    {
        FMMDVmdCameraKey& Key = OutKeys[Index];
        uint8 Raw[24]{};
        uint8 Perspective = 0;
        TConstArrayView<uint8> RawView;
        if (!Reader.Read(Key.FrameNumber) || !Reader.Read(Key.Distance) || !Reader.ReadVector3(Key.TargetPosition) ||
            !Reader.ReadVector3(Key.Rotation) || !Reader.ReadBytes(24, RawView) || !Reader.Read(Key.ViewAngle) || !Reader.Read(Perspective)) return false;
        FMemory::Memcpy(Raw, RawView.GetData(), 24);
        Key.TranslationX = CameraCurve(Raw, 0);
        Key.TranslationY = CameraCurve(Raw, 1);
        Key.TranslationZ = CameraCurve(Raw, 2);
        Key.RotationCurve = CameraCurve(Raw, 3);
        Key.DistanceCurve = CameraCurve(Raw, 4);
        Key.ViewAngleCurve = CameraCurve(Raw, 5);
        Key.bPerspective = Perspective == 0;
        Key.SourceOrder = Index;
    }
    return true;
}

bool ReadLightKeys(FMMDBinaryReader& Reader, TArray<FMMDVmdLightKey>& OutKeys)
{
    int32 Count = 0;
    if (!Reader.ReadCount(Count, MaxKeys, TEXT("VMD light key"))) return false;
    OutKeys.SetNum(Count);
    for (FMMDVmdLightKey& Key : OutKeys)
    {
        if (!Reader.Read(Key.FrameNumber) || !Reader.ReadVector3(Key.Color) || !Reader.ReadVector3(Key.Position)) return false;
    }
    return true;
}

bool ReadShadowKeys(FMMDBinaryReader& Reader, TArray<FMMDVmdSelfShadowKey>& OutKeys)
{
    int32 Count = 0;
    if (!Reader.ReadCount(Count, MaxKeys, TEXT("VMD shadow key"))) return false;
    OutKeys.SetNum(Count);
    for (FMMDVmdSelfShadowKey& Key : OutKeys)
    {
        if (!Reader.Read(Key.FrameNumber) || !Reader.Read(Key.Mode) || !Reader.Read(Key.Distance)) return false;
    }
    return true;
}

bool ReadIkKeys(FMMDBinaryReader& Reader, TArray<FMMDVmdIkKey>& OutKeys)
{
    if (Reader.Remaining() == 0) return true;
    int32 Count = 0;
    if (!Reader.ReadCount(Count, MaxKeys, TEXT("VMD IK key"))) return false;
    OutKeys.SetNum(Count);
    for (int32 Index = 0; Index < Count; ++Index)
    {
        FMMDVmdIkKey& Key = OutKeys[Index];
        uint8 Visible = 0;
        int32 StateCount = 0;
        if (!Reader.Read(Key.FrameNumber) || !Reader.Read(Visible) || !Reader.ReadCount(StateCount, MaxIkStates, TEXT("VMD IK state"))) return false;
        Key.bModelVisible = Visible != 0;
        Key.SourceOrder = Index;
        Key.States.SetNum(StateCount);
        for (FMMDVmdIkState& State : Key.States)
        {
            uint8 Enabled = 0;
            if (!ReadCp932Fixed(Reader, 20, State.IkBoneNameJP) || !Reader.Read(Enabled)) return false;
            State.bEnabled = Enabled != 0;
        }
    }
    return true;
}

template <typename KeyType, typename NameSelector>
int32 CountDuplicateNamedFrames(const TArray<KeyType>& Keys, NameSelector SelectName)
{
    TSet<FString> Seen;
    int32 Duplicates = 0;
    for (const KeyType& Key : Keys)
    {
        const FString Token = SelectName(Key) + TEXT("\x1f") + LexToString(Key.FrameNumber);
        if (Seen.Contains(Token)) ++Duplicates;
        Seen.Add(Token);
    }
    return Duplicates;
}
}

MMD::FMMDParseResult MMD::FMMDVmdParser::ParseFile(const FString& Filename, FMMDVmdMotion& OutMotion)
{
    TArray<uint8> Bytes;
    if (!FFileHelper::LoadFileToArray(Bytes, *Filename))
    {
        return FMMDParseResult::Failure(0, FString::Printf(TEXT("Unable to read VMD file: %s"), *Filename));
    }
    return ParseBytes(Bytes, OutMotion);
}

MMD::FMMDParseResult MMD::FMMDVmdParser::ParseBytes(TConstArrayView<uint8> Bytes, FMMDVmdMotion& OutMotion)
{
    OutMotion = FMMDVmdMotion{};
    FMMDBinaryReader Reader(Bytes);
    if (!ReadCp932Fixed(Reader, 30, OutMotion.Header) || !OutMotion.Header.StartsWith(TEXT("Vocaloid Motion Data")))
    {
        return FMMDParseResult::Failure(Reader.Tell(), TEXT("Not a supported VMD file"));
    }
    if (!ReadCp932Fixed(Reader, 20, OutMotion.ModelName) ||
        !ReadBoneKeys(Reader, OutMotion.BoneKeys) || !ReadMorphKeys(Reader, OutMotion.MorphKeys) ||
        !ReadCameraKeys(Reader, OutMotion.CameraKeys) || !ReadLightKeys(Reader, OutMotion.LightKeys) ||
        !ReadShadowKeys(Reader, OutMotion.SelfShadowKeys) || !ReadIkKeys(Reader, OutMotion.IkKeys))
    {
        return FMMDParseResult::Failure(Reader.Tell(), Reader.GetError());
    }

    FMMDParseResult Result = FMMDParseResult::Success();
    if (Reader.Remaining() > 0)
    {
        Result.Warnings.Add(FString::Printf(TEXT("VMD has %lld unparsed trailing bytes"), Reader.Remaining()));
    }

    const int32 BoneDuplicates = CountDuplicateNamedFrames(OutMotion.BoneKeys, [](const FMMDVmdBoneKey& Key) { return Key.BoneNameJP; });
    const int32 MorphDuplicates = CountDuplicateNamedFrames(OutMotion.MorphKeys, [](const FMMDVmdMorphKey& Key) { return Key.MorphNameJP; });
    if (BoneDuplicates > 0) Result.Warnings.Add(FString::Printf(TEXT("VMD contains %d duplicate bone keys; last source key wins"), BoneDuplicates));
    if (MorphDuplicates > 0) Result.Warnings.Add(FString::Printf(TEXT("VMD contains %d duplicate morph keys; last source key wins"), MorphDuplicates));
    return Result;
}
