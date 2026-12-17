#if WITH_DEV_AUTOMATION_TESTS

#include "Misc/AutomationTest.h"

#include "Math/MMDCoordinateConverter.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FMMDCoordinateConventionTest,
    "MMD2Unreal.Core.CoordinateConvention",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FMMDCoordinateConventionTest::RunTest(const FString& Parameters)
{
    using namespace MMD;

    const FMMDCoordinateConverter DefaultConverter;
    TestTrue(TEXT("Default MMD scale is fixed at 8 cm per unit"),
        FMath::IsNearlyEqual(DefaultConverter.GetSettings().CentimetersPerMmdUnit, 8.0));
    const FMMDCoordinateConverter Converter;

    TestTrue(TEXT("MMD forward +Z maps to UE asset front -Y"),
        Converter.ToUnrealDirection(FVector3f::ZAxisVector).Equals(-FVector::YAxisVector, 1.0e-6));
    TestTrue(TEXT("MMD right +X maps to UE right +X"),
        Converter.ToUnrealDirection(FVector3f::XAxisVector).Equals(FVector::XAxisVector, 1.0e-6));
    TestTrue(TEXT("MMD up +Y maps to UE up +Z"),
        Converter.ToUnrealDirection(FVector3f::YAxisVector).Equals(FVector::ZAxisVector, 1.0e-6));

    const FVector3f SourcePosition(1.25f, -2.5f, 7.75f);
    TestTrue(TEXT("Asset-space position conversion remains reversible"),
        SourcePosition.Equals(Converter.ToMmdPosition(Converter.ToUnrealPosition(SourcePosition)), 1.0e-5f));

    FQuat4f SourceRotation(FVector3f(0.2f, 0.5f, -0.3f).GetSafeNormal(), 0.7f);
    SourceRotation.Normalize();
    FQuat4f RotationRoundTrip = Converter.ToMmdRotation(Converter.ToUnrealRotation(SourceRotation));
    RotationRoundTrip.Normalize();
    TestTrue(TEXT("Asset-space rotation conversion remains reversible"),
        FMath::Abs(SourceRotation | RotationRoundTrip) > 0.99999f);

    const FVector3f MmdVector(0.3f, 0.7f, -0.2f);
    const FVector ConvertedBeforeRotation = Converter.ToUnrealDirection(MmdVector);
    const FVector ConvertedAfterRotation = Converter.ToUnrealDirection(
        SourceRotation.RotateVector(MmdVector));
    const FVector RotatedAfterConversion = Converter.ToUnrealRotation(SourceRotation).RotateVector(ConvertedBeforeRotation);
    TestTrue(TEXT("Rotation and basis conversion commute"),
        ConvertedAfterRotation.Equals(RotatedAfterConversion, 1.0e-5));

    return true;
}

#endif
