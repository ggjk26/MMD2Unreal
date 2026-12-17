#if WITH_DEV_AUTOMATION_TESTS

#include "Misc/AutomationTest.h"

#include "Import/MMDImportData.h"
#include "MMDDataVersion.h"
#include "PMX/MMDPmxTypes.h"
#include "UObject/Package.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FMMDImportDataCoordinateVersionTest,
    "MMD2Unreal.Editor.ImportData.CoordinateConversionVersion",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FMMDImportDataCoordinateVersionTest::RunTest(const FString& Parameters)
{
    TestEqual(TEXT("Current coordinate conversion version is v3"),
        MMD::CurrentCoordinateConversionVersion, 3);

    const UMMDPmxImportData* PmxData = NewObject<UMMDPmxImportData>(GetTransientPackage());
    const UMMDVmdAssetUserData* VmdData = NewObject<UMMDVmdAssetUserData>(GetTransientPackage());
    TestNotNull(TEXT("PMX import data can be created"), PmxData);
    TestNotNull(TEXT("VMD asset user data can be created"), VmdData);
    if (PmxData)
    {
        TestEqual(TEXT("New PMX import data records the fixed 8 cm/MMD scale"),
            PmxData->CentimetersPerMmdUnit, 8.0);
        TestEqual(TEXT("New PMX import data is stamped with current coordinate version"),
            PmxData->CoordinateConversionVersion, MMD::CurrentCoordinateConversionVersion);
    }
    if (VmdData)
    {
        TestEqual(TEXT("New VMD user data is stamped with current coordinate version"),
            VmdData->CoordinateConversionVersion, MMD::CurrentCoordinateConversionVersion);
    }

    // The CDO deliberately remains v1. Old assets may have omitted the property
    // because it matched that historic default; keeping the CDO at v1 prevents
    // them from silently loading as the current version after this upgrade.
    TestEqual(TEXT("PMX import-data CDO preserves legacy v1 default"),
        GetDefault<UMMDPmxImportData>()->CoordinateConversionVersion, 1);
    TestEqual(TEXT("VMD user-data CDO preserves legacy v1 default"),
        GetDefault<UMMDVmdAssetUserData>()->CoordinateConversionVersion, 1);

    return true;
}


IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FMMDImportDataSdefSourceMetadataTest,
    "MMD2Unreal.V3.Sdef.SourceMetadata",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FMMDImportDataSdefSourceMetadataTest::RunTest(const FString&)
{
    MMD::FMMDPmxModel Model;
    Model.Vertices.SetNum(2);

    MMD::FMMDPmxVertex& Sdef = Model.Vertices[0];
    Sdef.WeightType = MMD::EPmxWeightType::Sdef;
    Sdef.Position = FVector3f(1.0f, 2.0f, 3.0f);
    Sdef.Normal = FVector3f(0.0f, 1.0f, 0.0f);
    Sdef.BoneIndices[0] = 3;
    Sdef.BoneIndices[1] = 7;
    Sdef.BoneWeights[0] = 0.375f;
    Sdef.BoneWeights[1] = 0.625f;
    Sdef.SdefC = FVector3f(4.0f, 5.0f, 6.0f);
    Sdef.SdefR0 = FVector3f(7.0f, 8.0f, 9.0f);
    Sdef.SdefR1 = FVector3f(10.0f, 11.0f, 12.0f);

    MMD::FMMDPmxVertex& Qdef = Model.Vertices[1];
    Qdef.WeightType = MMD::EPmxWeightType::Qdef;
    Qdef.BoneIndices[0] = 1;
    Qdef.BoneIndices[1] = 2;
    Qdef.BoneIndices[2] = 5;
    Qdef.BoneIndices[3] = 8;
    Qdef.BoneWeights[0] = 0.1f;
    Qdef.BoneWeights[1] = 0.2f;
    Qdef.BoneWeights[2] = 0.3f;
    Qdef.BoneWeights[3] = 0.4f;

    UMMDPmxImportData* Data =
        NewObject<UMMDPmxImportData>(GetTransientPackage());
    TestNotNull(TEXT("PMX import metadata can be created"), Data);
    if (!Data)
    {
        return false;
    }

    Data->SetSourceDeformationMetadata(Model);
    TestTrue(TEXT("SDEF presence is persisted"), Data->SdefMetadata.bHasSdefData);
    TestFalse(TEXT("Source metadata never claims migration by itself"),
        Data->SdefMetadata.bNativeSkinBaked);
    TestEqual(TEXT("One SDEF source record is retained"),
        Data->SdefMetadata.Vertices.Num(), 1);
    TestEqual(TEXT("One QDEF source record is retained"),
        Data->QdefMetadata.Num(), 1);
    if (!Data->SdefMetadata.Vertices.IsEmpty())
    {
        const FMMDPmxSdefVertexMetadata& Stored =
            Data->SdefMetadata.Vertices[0];
        TestEqual(TEXT("SDEF source vertex index remains PMX-domain"),
            Stored.VertexIndex, 0);
        TestEqual(TEXT("SDEF source bone0 remains PMX-domain"),
            Stored.Bone0, 3);
        TestEqual(TEXT("SDEF source bone1 remains PMX-domain"),
            Stored.Bone1, 7);
        TestEqual(TEXT("SDEF source C remains unconverted"),
            Stored.C, Sdef.SdefC);
        TestEqual(TEXT("SDEF source R0 remains unconverted"),
            Stored.R0, Sdef.SdefR0);
        TestEqual(TEXT("SDEF source R1 remains unconverted"),
            Stored.R1, Sdef.SdefR1);
        TestEqual(TEXT("SDEF source weight remains exact"),
            Stored.Bone0Weight, Sdef.BoneWeights[0]);
    }
    if (!Data->QdefMetadata.IsEmpty())
    {
        const FMMDPmxQdefVertexMetadata& Stored =
            Data->QdefMetadata[0];
        TestEqual(TEXT("QDEF source vertex index remains PMX-domain"),
            Stored.VertexIndex, 1);
        TestEqual(TEXT("QDEF source bones remain PMX-domain"),
            Stored.Bones, FIntVector4(1, 2, 5, 8));
        TestEqual(TEXT("QDEF source weights remain exact"),
            Stored.Weights, FVector4f(0.1f, 0.2f, 0.3f, 0.4f));
    }
    return true;
}

#endif
