#include "VMD/MMDVmdWriter.h"

#include "Containers/StringConv.h"
#include "Encoding/MMDEncoding.h"
#include "Misc/FileHelper.h"

namespace
{
using namespace MMD;

template <typename T>
void AppendPod(TArray<uint8>& Bytes, const T& Value)
{
    const int32 Offset = Bytes.AddUninitialized(sizeof(T));
    FMemory::Memcpy(Bytes.GetData() + Offset, &Value, sizeof(T));
}

void AppendVector3(TArray<uint8>& Bytes, const FVector3f& Value)
{
    AppendPod(Bytes, Value.X);
    AppendPod(Bytes, Value.Y);
    AppendPod(Bytes, Value.Z);
}

void AppendQuat(TArray<uint8>& Bytes, const FQuat4f& Value)
{
    AppendPod(Bytes, Value.X);
    AppendPod(Bytes, Value.Y);
    AppendPod(Bytes, Value.Z);
    AppendPod(Bytes, Value.W);
}

bool AppendCp932Fixed(TArray<uint8>& Bytes, const FString& String, int32 ByteCount, FString& OutError)
{
    TArray<uint8> Encoded;
    if (!Encoding::EncodeCp932(String, Encoded))
    {
        OutError = FString::Printf(TEXT("VMD string cannot be encoded as CP932: %s"), *String);
        return false;
    }
    if (Encoded.Num() > ByteCount)
    {
        OutError = FString::Printf(TEXT("VMD CP932 string exceeds %d bytes: %s"), ByteCount, *String);
        return false;
    }

    const int32 Offset = Bytes.AddZeroed(ByteCount);
    if (!Encoded.IsEmpty())
    {
        FMemory::Memcpy(Bytes.GetData() + Offset, Encoded.GetData(), Encoded.Num());
    }
    return true;
}

void AppendCp932ModelNameFixed(TArray<uint8>& Bytes, const FString& String, int32 ByteCount)
{
    TArray<uint8> Encoded;
    if (!Encoding::EncodeCp932(String, Encoded) || Encoded.Num() > ByteCount)
    {
        Encoded.Reset();
        for (int32 Index = 0; Index < String.Len();)
        {
            int32 CharacterLength = 1;
            if (sizeof(TCHAR) == sizeof(uint16) && Index + 1 < String.Len() &&
                StringConv::IsHighSurrogate(static_cast<uint32>(String[Index])) &&
                StringConv::IsLowSurrogate(static_cast<uint32>(String[Index + 1])))
            {
                CharacterLength = 2;
            }

            const FString Character(CharacterLength, *String + Index);
            TArray<uint8> CharacterBytes;
            if (!Encoding::EncodeCp932(Character, CharacterBytes))
            {
                CharacterBytes.Add(static_cast<uint8>('_'));
            }
            if (Encoded.Num() + CharacterBytes.Num() > ByteCount) break;

            Encoded.Append(CharacterBytes);
            Index += CharacterLength;
        }
    }

    const int32 Offset = Bytes.AddZeroed(ByteCount);
    if (!Encoded.IsEmpty())
    {
        FMemory::Memcpy(Bytes.GetData() + Offset, Encoded.GetData(), Encoded.Num());
    }
}

void AppendCameraCurve(TArray<uint8>& Raw, const FMMDBezierCurve& Curve)
{
    Raw.Add(Curve.X1);
    Raw.Add(Curve.X2);
    Raw.Add(Curve.Y1);
    Raw.Add(Curve.Y2);
}

void FillBoneInterpolation(uint8 (&Raw)[64], const FMMDVmdBoneKey& Key)
{
    const FMMDBezierCurve Curves[4] =
    {
        Key.TranslationX,
        Key.TranslationY,
        Key.TranslationZ,
        Key.RotationCurve
    };

    uint8 FirstBlock[16]{};
    for (int32 Channel = 0; Channel < 4; ++Channel)
    {
        FirstBlock[Channel] = Curves[Channel].X1;
        FirstBlock[Channel + 4] = Curves[Channel].Y1;
        FirstBlock[Channel + 8] = Curves[Channel].X2;
        FirstBlock[Channel + 12] = Curves[Channel].Y2;
    }

    // MMD stores the 16 meaningful interpolation bytes as four overlapping
    // rows.  Each following row is the first row shifted left by one byte,
    // with zero padding in the unused tail bytes (the layout written by modern
    // 64-bit MMD).  Repeating the same 16-byte block four times looks valid to
    // parsers that only inspect bytes 0..15, but MMD reads the shifted copies
    // and therefore reconstructs different curves for non-linear motion.
    for (int32 Row = 0; Row < 4; ++Row)
    {
        const int32 CopyCount = 16 - Row;
        FMemory::Memcpy(Raw + Row * 16, FirstBlock + Row, CopyCount);
    }
}

bool AppendBoneKeys(TArray<uint8>& Bytes, TConstArrayView<FMMDVmdBoneKey> Keys, FString& OutError)
{
    AppendPod(Bytes, static_cast<int32>(Keys.Num()));
    for (const FMMDVmdBoneKey& Key : Keys)
    {
        if (!AppendCp932Fixed(Bytes, Key.BoneNameJP, 15, OutError)) return false;
        AppendPod(Bytes, Key.FrameNumber);
        AppendVector3(Bytes, Key.Translation);
        AppendQuat(Bytes, Key.Rotation);
        uint8 Raw[64]{};
        FillBoneInterpolation(Raw, Key);
        Bytes.Append(Raw, UE_ARRAY_COUNT(Raw));
    }
    return true;
}

bool AppendMorphKeys(TArray<uint8>& Bytes, TConstArrayView<FMMDVmdMorphKey> Keys, FString& OutError)
{
    AppendPod(Bytes, static_cast<int32>(Keys.Num()));
    for (const FMMDVmdMorphKey& Key : Keys)
    {
        if (!AppendCp932Fixed(Bytes, Key.MorphNameJP, 15, OutError)) return false;
        AppendPod(Bytes, Key.FrameNumber);
        AppendPod(Bytes, Key.Weight);
    }
    return true;
}

void AppendCameraKeys(TArray<uint8>& Bytes, TConstArrayView<FMMDVmdCameraKey> Keys)
{
    AppendPod(Bytes, static_cast<int32>(Keys.Num()));
    for (const FMMDVmdCameraKey& Key : Keys)
    {
        AppendPod(Bytes, Key.FrameNumber);
        AppendPod(Bytes, Key.Distance);
        AppendVector3(Bytes, Key.TargetPosition);
        AppendVector3(Bytes, Key.Rotation);

        TArray<uint8> Raw;
        Raw.Reserve(24);
        AppendCameraCurve(Raw, Key.TranslationX);
        AppendCameraCurve(Raw, Key.TranslationY);
        AppendCameraCurve(Raw, Key.TranslationZ);
        AppendCameraCurve(Raw, Key.RotationCurve);
        AppendCameraCurve(Raw, Key.DistanceCurve);
        AppendCameraCurve(Raw, Key.ViewAngleCurve);
        Bytes.Append(Raw);

        AppendPod(Bytes, Key.ViewAngle);
        const uint8 Perspective = Key.bPerspective ? 0 : 1;
        AppendPod(Bytes, Perspective);
    }
}

void AppendLightKeys(TArray<uint8>& Bytes, TConstArrayView<FMMDVmdLightKey> Keys)
{
    AppendPod(Bytes, static_cast<int32>(Keys.Num()));
    for (const FMMDVmdLightKey& Key : Keys)
    {
        AppendPod(Bytes, Key.FrameNumber);
        AppendVector3(Bytes, Key.Color);
        AppendVector3(Bytes, Key.Position);
    }
}

void AppendShadowKeys(TArray<uint8>& Bytes, TConstArrayView<FMMDVmdSelfShadowKey> Keys)
{
    AppendPod(Bytes, static_cast<int32>(Keys.Num()));
    for (const FMMDVmdSelfShadowKey& Key : Keys)
    {
        AppendPod(Bytes, Key.FrameNumber);
        AppendPod(Bytes, Key.Mode);
        AppendPod(Bytes, Key.Distance);
    }
}

bool AppendIkKeys(TArray<uint8>& Bytes, TConstArrayView<FMMDVmdIkKey> Keys, FString& OutError)
{
    AppendPod(Bytes, static_cast<int32>(Keys.Num()));
    for (const FMMDVmdIkKey& Key : Keys)
    {
        AppendPod(Bytes, Key.FrameNumber);
        const uint8 Visible = Key.bModelVisible ? 1 : 0;
        AppendPod(Bytes, Visible);
        AppendPod(Bytes, static_cast<int32>(Key.States.Num()));
        for (const FMMDVmdIkState& State : Key.States)
        {
            if (!AppendCp932Fixed(Bytes, State.IkBoneNameJP, 20, OutError)) return false;
            const uint8 Enabled = State.bEnabled ? 1 : 0;
            AppendPod(Bytes, Enabled);
        }
    }
    return true;
}
}

bool MMD::FMMDVmdWriter::WriteBytes(const FMMDVmdMotion& Motion, TArray<uint8>& OutBytes, FString& OutError)
{
    OutBytes.Reset();
    OutError.Reset();

    const FString Header = Motion.Header.IsEmpty() ? TEXT("Vocaloid Motion Data 0002") : Motion.Header;
    if (!Header.StartsWith(TEXT("Vocaloid Motion Data")))
    {
        OutError = TEXT("VMD header must start with 'Vocaloid Motion Data'");
        return false;
    }
    if (!AppendCp932Fixed(OutBytes, Header, 30, OutError)) return false;
    AppendCp932ModelNameFixed(OutBytes, Motion.ModelName, 20);
    if (!AppendBoneKeys(OutBytes, Motion.BoneKeys, OutError)) return false;
    if (!AppendMorphKeys(OutBytes, Motion.MorphKeys, OutError)) return false;
    AppendCameraKeys(OutBytes, Motion.CameraKeys);
    AppendLightKeys(OutBytes, Motion.LightKeys);
    AppendShadowKeys(OutBytes, Motion.SelfShadowKeys);
    if (!AppendIkKeys(OutBytes, Motion.IkKeys, OutError)) return false;
    return true;
}

bool MMD::FMMDVmdWriter::WriteFile(const FString& Filename, const FMMDVmdMotion& Motion, FString& OutError)
{
    TArray<uint8> Bytes;
    if (!WriteBytes(Motion, Bytes, OutError)) return false;
    if (!FFileHelper::SaveArrayToFile(Bytes, *Filename))
    {
        OutError = FString::Printf(TEXT("Unable to write VMD file: %s"), *Filename);
        return false;
    }
    return true;
}
