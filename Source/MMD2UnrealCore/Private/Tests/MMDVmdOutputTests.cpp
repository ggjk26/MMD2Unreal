#if WITH_DEV_AUTOMATION_TESTS

#include "Misc/AutomationTest.h"

#include "Encoding/MMDEncoding.h"
#include "Math/MMDCoordinateConverter.h"
#include "VMD/MMDVmdCameraCompiler.h"
#include "VMD/MMDVmdCameraEvaluator.h"
#include "VMD/MMDVmdParser.h"
#include "VMD/MMDVmdWriter.h"

namespace
{
using namespace MMD;

FMMDVmdCameraKey MakeCameraKey(uint32 Frame, const FVector3f& Target,
    const FVector3f& Rotation, float Distance, uint32 ViewAngle, const FMMDBezierCurve& Curve)
{
    FMMDVmdCameraKey Key;
    Key.FrameNumber = Frame;
    Key.TargetPosition = Target;
    Key.Rotation = Rotation;
    Key.Distance = Distance;
    Key.ViewAngle = ViewAngle;
    Key.bPerspective = true;
    Key.TranslationX = Curve;
    Key.TranslationY = Curve;
    Key.TranslationZ = Curve;
    Key.RotationCurve = Curve;
    Key.DistanceCurve = Curve;
    Key.ViewAngleCurve = Curve;
    return Key;
}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FMMDVmdWriterRoundTripTest,
    "MMD2Unreal.Core.VMD.Output.WriterRoundTrip",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FMMDVmdWriterRoundTripTest::RunTest(const FString& Parameters)
{
    using namespace MMD;

    FMMDVmdMotion Source;
    Source.Header = TEXT("Vocaloid Motion Data 0002");
    Source.ModelName = TEXT("カメラ・照明");

    FMMDBezierCurve Curve;
    Curve.X1 = 24;
    Curve.Y1 = 11;
    Curve.X2 = 103;
    Curve.Y2 = 119;
    Source.CameraKeys.Add(MakeCameraKey(
        0, FVector3f(1.0f, 2.0f, 3.0f), FVector3f(0.1f, -0.2f, 0.3f), -45.0f, 45, Curve));
    Source.CameraKeys.Add(MakeCameraKey(
        30, FVector3f(5.0f, -1.0f, 7.0f), FVector3f(-0.4f, 0.5f, -0.2f), -25.0f, 32, Curve));

    TArray<uint8> Bytes;
    FString Error;
    TestTrue(TEXT("Writer serializes camera-only VMD"), FMMDVmdWriter::WriteBytes(Source, Bytes, Error));
    if (!Error.IsEmpty()) AddError(Error);

    FMMDVmdMotion Parsed;
    const FMMDParseResult ParseResult = FMMDVmdParser::ParseBytes(Bytes, Parsed);
    TestTrue(TEXT("Serialized VMD parses again"), ParseResult.bSuccess);
    if (!ParseResult.bSuccess) AddError(ParseResult.Error);

    TestEqual(TEXT("Model name survives CP932 round trip"), Parsed.ModelName, Source.ModelName);
    TestEqual(TEXT("Camera key count survives round trip"), Parsed.CameraKeys.Num(), Source.CameraKeys.Num());
    if (Parsed.CameraKeys.Num() == Source.CameraKeys.Num())
    {
        for (int32 Index = 0; Index < Source.CameraKeys.Num(); ++Index)
        {
            const FMMDVmdCameraKey& A = Source.CameraKeys[Index];
            const FMMDVmdCameraKey& B = Parsed.CameraKeys[Index];
            TestEqual(TEXT("Camera frame survives round trip"), B.FrameNumber, A.FrameNumber);
            TestTrue(TEXT("Camera target survives round trip"), B.TargetPosition.Equals(A.TargetPosition, 1.0e-6f));
            TestTrue(TEXT("Camera rotation survives round trip"), B.Rotation.Equals(A.Rotation, 1.0e-6f));
            TestTrue(TEXT("Camera distance survives round trip"), FMath::IsNearlyEqual(B.Distance, A.Distance, 1.0e-6f));
            TestEqual(TEXT("Camera view angle survives round trip"), B.ViewAngle, A.ViewAngle);
            TestEqual(TEXT("Camera curve X1 survives round trip"), B.TranslationX.X1, A.TranslationX.X1);
            TestEqual(TEXT("Camera curve Y1 survives round trip"), B.RotationCurve.Y1, A.RotationCurve.Y1);
            TestEqual(TEXT("Camera curve X2 survives round trip"), B.DistanceCurve.X2, A.DistanceCurve.X2);
            TestEqual(TEXT("Camera curve Y2 survives round trip"), B.ViewAngleCurve.Y2, A.ViewAngleCurve.Y2);
        }
    }

    FMMDVmdMotion NonCp932Source;
    NonCp932Source.Header = TEXT("Vocaloid Motion Data 0002");
    NonCp932Source.ModelName = TEXT("洛天依_列车员_v1.0");
    Bytes.Reset();
    Error.Reset();
    TestTrue(TEXT("Writer sanitizes a non-CP932 VMD model name"),
        FMMDVmdWriter::WriteBytes(NonCp932Source, Bytes, Error));
    if (!Error.IsEmpty()) AddError(Error);

    FMMDVmdMotion SanitizedParsed;
    const FMMDParseResult SanitizedParseResult = FMMDVmdParser::ParseBytes(Bytes, SanitizedParsed);
    TestTrue(TEXT("VMD with sanitized model name parses again"), SanitizedParseResult.bSuccess);
    if (!SanitizedParseResult.bSuccess) AddError(SanitizedParseResult.Error);
    TArray<uint8> SanitizedModelNameBytes;
    TestTrue(TEXT("Sanitized model name is valid CP932"),
        Encoding::EncodeCp932(SanitizedParsed.ModelName, SanitizedModelNameBytes));
    TestTrue(TEXT("Sanitized model name fits the VMD header field"), SanitizedModelNameBytes.Num() <= 20);
    TestNotEqual(TEXT("Unsupported model-name characters are replaced"),
        SanitizedParsed.ModelName, NonCp932Source.ModelName);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FMMDVmdBoneInterpolationBinaryLayoutTest,
    "MMD2Unreal.Core.VMD.Output.BoneInterpolationBinaryLayout",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FMMDVmdBoneInterpolationBinaryLayoutTest::RunTest(const FString& Parameters)
{
    using namespace MMD;

    FMMDVmdMotion Source;
    Source.Header = TEXT("Vocaloid Motion Data 0002");
    Source.ModelName = TEXT("test");

    FMMDVmdBoneKey& Key = Source.BoneKeys.AddDefaulted_GetRef();
    Key.BoneNameJP = TEXT("センター");
    Key.FrameNumber = 12;
    Key.Rotation = FQuat4f::Identity;

    Key.TranslationX = FMMDBezierCurve{ 1, 5, 9, 13 };
    Key.TranslationY = FMMDBezierCurve{ 2, 6, 10, 14 };
    Key.TranslationZ = FMMDBezierCurve{ 3, 7, 11, 15 };
    Key.RotationCurve = FMMDBezierCurve{ 4, 8, 12, 16 };

    TArray<uint8> Bytes;
    FString Error;
    TestTrue(TEXT("Writer serializes bone VMD"), FMMDVmdWriter::WriteBytes(Source, Bytes, Error));
    if (!Error.IsEmpty()) AddError(Error);

    constexpr int32 InterpolationOffset =
        30 + 20 + 4 + 15 + 4 + 12 + 16;
    TestTrue(TEXT("Serialized VMD contains full bone interpolation payload"),
        Bytes.Num() >= InterpolationOffset + 64);
    if (Bytes.Num() < InterpolationOffset + 64) return false;

    uint8 FirstBlock[16];
    for (int32 Index = 0; Index < 16; ++Index)
    {
        FirstBlock[Index] = static_cast<uint8>(Index + 1);
    }

    for (int32 Row = 0; Row < 4; ++Row)
    {
        for (int32 Column = 0; Column < 16; ++Column)
        {
            const int32 SourceIndex = Row + Column;
            const uint8 Expected = SourceIndex < 16 ? FirstBlock[SourceIndex] : 0;
            const uint8 Actual = Bytes[InterpolationOffset + Row * 16 + Column];
            TestEqual(
                *FString::Printf(TEXT("Bone interpolation byte %d matches MMD shifted layout"),
                    Row * 16 + Column),
                Actual, Expected);
        }
    }

    FMMDVmdMotion Parsed;
    const FMMDParseResult ParseResult = FMMDVmdParser::ParseBytes(Bytes, Parsed);
    TestTrue(TEXT("Bone-layout test VMD parses again"), ParseResult.bSuccess);
    if (!ParseResult.bSuccess)
    {
        AddError(ParseResult.Error);
        return false;
    }
    TestEqual(TEXT("Bone key count survives layout round trip"), Parsed.BoneKeys.Num(), 1);
    if (Parsed.BoneKeys.Num() == 1)
    {
        TestEqual(TEXT("X curve survives layout round trip"), Parsed.BoneKeys[0].TranslationX.Y2, static_cast<uint8>(13));
        TestEqual(TEXT("Y curve survives layout round trip"), Parsed.BoneKeys[0].TranslationY.X2, static_cast<uint8>(10));
        TestEqual(TEXT("Z curve survives layout round trip"), Parsed.BoneKeys[0].TranslationZ.Y1, static_cast<uint8>(7));
        TestEqual(TEXT("Rotation curve survives layout round trip"), Parsed.BoneKeys[0].RotationCurve.Y2, static_cast<uint8>(16));
    }
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FMMDVmdCameraInverseConversionTest,
    "MMD2Unreal.Core.VMD.Output.CameraInverseConversion",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FMMDVmdCameraInverseConversionTest::RunTest(const FString& Parameters)
{
    using namespace MMD;

    const FMMDCoordinateConverter Converter;
    const FVector3f Target(12.5f, 7.0f, -4.0f);
    const FVector3f Rotation(0.42f, -0.73f, 0.18f);
    constexpr double Distance = -38.25;
    constexpr double ViewAngle = 37.0;

    const FMMDUnrealCameraPose Unreal = Converter.ToUnrealCamera(
        Target, Rotation, Distance, ViewAngle, true);
    const FMMDMmdCameraPose Inverse = Converter.ToMmdCamera(
        Unreal.Transform, Unreal.CameraLocalX, ViewAngle, true);
    const FMMDUnrealCameraPose Reconstructed = Converter.ToUnrealCamera(
        Inverse.Target, Inverse.RotationEulerRadians, Inverse.Distance,
        Inverse.VerticalFovDegrees, Inverse.bPerspective);

    TestTrue(TEXT("Inverse camera target reconstructs final location"),
        Reconstructed.Transform.GetLocation().Equals(Unreal.Transform.GetLocation(), 1.0e-4));
    TestTrue(TEXT("Inverse camera rotation reconstructs final orientation"),
        Reconstructed.Transform.GetRotation().AngularDistance(Unreal.Transform.GetRotation()) < 1.0e-6);
    TestTrue(TEXT("Signed distance survives inverse conversion"),
        FMath::IsNearlyEqual(Inverse.Distance, Distance, 1.0e-6));
    TestTrue(TEXT("Vertical FOV survives inverse conversion"),
        FMath::IsNearlyEqual(Inverse.VerticalFovDegrees, ViewAngle, 1.0e-6));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FMMDVmdCameraSparseCompilerTest,
    "MMD2Unreal.Core.VMD.Output.SparseCameraCompiler",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FMMDVmdCameraSparseCompilerTest::RunTest(const FString& Parameters)
{
    using namespace MMD;

    FMMDBezierCurve SourceCurve;
    SourceCurve.X1 = 18;
    SourceCurve.Y1 = 8;
    SourceCurve.X2 = 102;
    SourceCurve.Y2 = 121;

    TArray<FMMDVmdCameraKey> SourceKeys;
    SourceKeys.Add(MakeCameraKey(
        0, FVector3f(-2.0f, 5.0f, 0.0f), FVector3f(-0.1f, 0.25f, 0.0f), -45.0f, 45, SourceCurve));
    SourceKeys.Add(MakeCameraKey(
        60, FVector3f(18.0f, 9.0f, -6.0f), FVector3f(0.35f, -0.5f, 0.12f), -20.0f, 30, SourceCurve));

    const FMMDVmdCameraEvaluator SourceEvaluator(SourceKeys, 30);
    TArray<FMMDVmdCameraSample> Samples;
    for (int32 Frame = 0; Frame <= 60; ++Frame)
    {
        const FMMDVmdEvaluatedCamera Camera = SourceEvaluator.Evaluate(Frame);
        FMMDVmdCameraSample& Sample = Samples.AddDefaulted_GetRef();
        Sample.FrameNumber = Frame;
        Sample.Pose.Target = Camera.TargetPosition;
        Sample.Pose.RotationEulerRadians = Camera.MmdEulerRadians;
        Sample.Pose.Distance = Camera.Distance;
        Sample.Pose.VerticalFovDegrees = Camera.ViewAngle;
        Sample.Pose.bPerspective = Camera.bPerspective;
        Sample.bCutStart = Frame == 0;
    }

    FMMDVmdCameraCompileSettings Settings;
    Settings.PositionToleranceMmd = 0.02;
    Settings.DistanceToleranceMmd = 0.02;
    Settings.RotationToleranceDegrees = 0.02;
    Settings.ViewAngleToleranceDegrees = 0.5;

    TArray<FMMDVmdCameraKey> Compiled;
    FMMDVmdCameraCompileReport Report;
    FString Error;
    TestTrue(TEXT("Dense camera samples compile into sparse VMD"),
        FMMDVmdCameraCompiler::Compile(Samples, Settings, Compiled, Report, Error));
    if (!Error.IsEmpty()) AddError(Error);
    TestTrue(TEXT("Compiler removes most dense samples"), Compiled.Num() < Samples.Num() / 4);
    TestEqual(TEXT("Compiler reports dense sample count"), Report.DenseSampleCount, Samples.Num());
    TestEqual(TEXT("Compiler reports sparse key count"), Report.OutputKeyCount, Compiled.Num());
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FMMDVmdCameraCutProtectionTest,
    "MMD2Unreal.Core.VMD.Output.CameraCutProtection",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FMMDVmdCameraCutProtectionTest::RunTest(const FString& Parameters)
{
    using namespace MMD;

    TArray<FMMDVmdCameraSample> Samples;
    for (int32 Frame = 0; Frame <= 60; ++Frame)
    {
        FMMDVmdCameraSample& Sample = Samples.AddDefaulted_GetRef();
        Sample.FrameNumber = Frame;
        Sample.Pose.Target = Frame < 30
            ? FVector3f(static_cast<float>(Frame), 0.0f, 0.0f)
            : FVector3f(100.0f + static_cast<float>(Frame - 30), 20.0f, -5.0f);
        Sample.Pose.RotationEulerRadians = Frame < 30
            ? FVector3f::ZeroVector
            : FVector3f(0.0f, 0.7f, 0.0f);
        Sample.Pose.Distance = Frame < 30 ? -45.0 : -20.0;
        Sample.Pose.VerticalFovDegrees = Frame < 30 ? 45.0 : 30.0;
        Sample.Pose.bPerspective = true;
        Sample.bCutStart = Frame == 0 || Frame == 30;
    }

    TArray<FMMDVmdCameraKey> Compiled;
    FMMDVmdCameraCompileReport Report;
    FString Error;
    const FMMDVmdCameraCompileSettings Settings;
    TestTrue(TEXT("Cut samples compile"),
        FMMDVmdCameraCompiler::Compile(Samples, Settings, Compiled, Report, Error));
    if (!Error.IsEmpty()) AddError(Error);

    const bool bHasPreCut = Compiled.ContainsByPredicate([](const FMMDVmdCameraKey& Key)
    {
        return Key.FrameNumber == 29;
    });
    const bool bHasPostCut = Compiled.ContainsByPredicate([](const FMMDVmdCameraKey& Key)
    {
        return Key.FrameNumber == 30;
    });
    TestTrue(TEXT("Frame before camera cut is protected"), bHasPreCut);
    TestTrue(TEXT("First frame after camera cut is protected"), bHasPostCut);
    return true;
}

#endif
