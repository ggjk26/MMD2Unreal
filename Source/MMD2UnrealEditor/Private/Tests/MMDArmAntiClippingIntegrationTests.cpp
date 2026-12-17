#if WITH_DEV_AUTOMATION_TESTS

#include "Misc/AutomationTest.h"

#include "Animation/MMDArmAntiClippingAnimNode.h"
#include "Engine/SkeletalMesh.h"
#include "Import/MMDArmAntiClippingBuilder.h"
#include "Import/MMDImportData.h"
#include "Import/MMDImportOptions.h"
#include "Import/MMDLocalization.h"
#include "UObject/UnrealType.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FMMDArmAntiClippingDefaultsTest,
    "MMD2Unreal.AntiClipping.Defaults",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FMMDArmAntiClippingDefaultsTest::RunTest(const FString&)
{
    UMMDPmxImportOptions* ImportOptions = NewObject<UMMDPmxImportOptions>();
    TestNotNull(TEXT("PMX import options can be created"), ImportOptions);
    if (ImportOptions)
    {
        TestTrue(TEXT("Arm Constraint Correction is enabled by default for PMX character import"),
            ImportOptions->bEnableArmAntiClipping);
        TestTrue(TEXT("World collision is enabled by default for PMX character import"),
            ImportOptions->bAllowWorldCollision);

        FProperty* AssetTypeProperty =
            UMMDPmxImportOptions::StaticClass()->FindPropertyByName(
                GET_MEMBER_NAME_CHECKED(UMMDPmxImportOptions, AssetType));
        TestNotNull(TEXT("PMX AssetType property is available"), AssetTypeProperty);
        if (AssetTypeProperty)
        {
            FPropertyChangedEvent AssetTypeChanged(AssetTypeProperty);
            ImportOptions->AssetType = EMMDPmxAssetType::Scene;
            ImportOptions->PostEditChangeProperty(AssetTypeChanged);
            TestFalse(TEXT("Scene import defaults Arm Constraint Correction to off"),
                ImportOptions->bEnableArmAntiClipping);
            TestFalse(TEXT("Scene import defaults World Physics Collision to off"),
                ImportOptions->bAllowWorldCollision);

            ImportOptions->AssetType = EMMDPmxAssetType::Character;
            ImportOptions->PostEditChangeProperty(AssetTypeChanged);
            TestTrue(TEXT("Switching back to Character restores Arm Constraint Correction default"),
                ImportOptions->bEnableArmAntiClipping);
            TestTrue(TEXT("Switching back to Character restores World Physics Collision default"),
                ImportOptions->bAllowWorldCollision);
        }
    }

    const UMMDPmxImportData* ImportData = NewObject<UMMDPmxImportData>();
    TestNotNull(TEXT("PMX import data can be created"), ImportData);
    if (ImportData)
    {
        TestTrue(TEXT("Persisted Arm Constraint Correction state defaults to enabled"),
            ImportData->bEnableArmAntiClipping);
    }

    FAnimNode_MMDArmAntiClipping Node;
    TestTrue(TEXT("Cross-arm collision is enabled by default"),
        Node.bEnableCrossArmCollision);
    TestTrue(TEXT("Cross-arm priority defaults to +0.2"),
        FMath::IsNearlyEqual(Node.CrossArmPriority, 0.2f));
    TestTrue(TEXT("Neck collision is enabled by default"),
        Node.bEnableNeckCollision);
    TestTrue(TEXT("Head collision is enabled by default"),
        Node.bEnableHeadCollision);
    TestEqual(TEXT("Default solver iteration count"), Node.SolverIterations, 4);
    TestTrue(TEXT("Default contact margin is positive"), Node.ContactMarginCm > 0.0f);
    TestTrue(TEXT("Default soft zone is positive"), Node.SoftZoneCm > 0.0f);

    FProperty* PriorityProperty =
        FAnimNode_MMDArmAntiClipping::StaticStruct()->FindPropertyByName(
            GET_MEMBER_NAME_CHECKED(FAnimNode_MMDArmAntiClipping, CrossArmPriority));
    TestNotNull(TEXT("Cross Arm Priority property is reflected"), PriorityProperty);
    if (PriorityProperty)
    {
        TestEqual(TEXT("Cross Arm Priority UI minimum"),
            PriorityProperty->GetMetaData(TEXT("UIMin")), FString(TEXT("-1.0")));
        TestEqual(TEXT("Cross Arm Priority UI maximum"),
            PriorityProperty->GetMetaData(TEXT("UIMax")), FString(TEXT("1.0")));
        TestEqual(TEXT("Cross Arm Priority clamp minimum"),
            PriorityProperty->GetMetaData(TEXT("ClampMin")), FString(TEXT("-1.0")));
        TestEqual(TEXT("Cross Arm Priority clamp maximum"),
            PriorityProperty->GetMetaData(TEXT("ClampMax")), FString(TEXT("1.0")));
    }
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FMMDArmAntiClippingPreservedPostBoundaryTest,
    "MMD2Unreal.AntiClipping.PreservedPostBoundary",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FMMDArmAntiClippingPreservedPostBoundaryTest::RunTest(const FString&)
{
    USkeletalMesh* Mesh = NewObject<USkeletalMesh>();
    TestNotNull(TEXT("Transient skeletal mesh can be created"), Mesh);
    if (!Mesh)
    {
        return false;
    }

    TArray<FString> Warnings;
    TestTrue(
        TEXT("Preserved Post Process boundary succeeds without inspecting an AnimBP"),
        FMMDArmAntiClippingBuilder::Apply(*Mesh, true, false, Warnings));
    TestTrue(
        TEXT("Preserved Post Process boundary emits no graph warnings"),
        Warnings.IsEmpty());
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FMMDArmAntiClippingLocalizationTest,
    "MMD2Unreal.AntiClipping.Localization",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FMMDArmAntiClippingLocalizationTest::RunTest(const FString&)
{
    TestEqual(
        TEXT("Simplified Chinese user-facing feature name"),
        MMDLoc::PmxReimportStringForCulture(TEXT("PmxHandAntiClipping"), TEXT("zh-CN")),
        FString(TEXT("手臂约束修正")));
    TestEqual(
        TEXT("Simplified Chinese reimport feature name"),
        MMDLoc::PmxReimportStringForCulture(TEXT("PmxReimportHandAntiClipping"), TEXT("zh-CN")),
        FString(TEXT("手臂约束修正")));
    TestEqual(
        TEXT("English feature name"),
        MMDLoc::PmxReimportStringForCulture(TEXT("PmxHandAntiClipping"), TEXT("en-US")),
        FString(TEXT("Arm Constraint Correction")));
    TestEqual(
        TEXT("Japanese feature name"),
        MMDLoc::PmxReimportStringForCulture(TEXT("PmxHandAntiClipping"), TEXT("ja-JP")),
        FString(TEXT("腕の拘束補正")));
    return true;
}

#endif
