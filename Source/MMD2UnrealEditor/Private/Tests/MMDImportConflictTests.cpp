#include "Misc/AutomationTest.h"

#include "Import/MMDImportConflict.h"
#include "Import/MMDImportDialog.h"
#include "Import/MMDImportOptions.h"
#include "Import/MMDLocalization.h"
#include "Misc/Guid.h"
#include "UObject/Package.h"
#include "UObject/UObjectGlobals.h"

#if WITH_DEV_AUTOMATION_TESTS

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FMMDImportConflictTests,
    "MMD2Unreal.Editor.ImportSafety.NameCollision",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FMMDImportConflictTests::RunTest(const FString& Parameters)
{
    const FString TestRoot = FString::Printf(
        TEXT("/Game/MMD2UnrealAutomation/ImportConflict_%s"),
        *FGuid::NewGuid().ToString(EGuidFormats::Digits));
    const FString RequestedPackageName = TestRoot + TEXT("/Motion");
    UPackage* RequestedPackage = CreatePackage(*RequestedPackageName);
    if (!TestNotNull(TEXT("Create empty requested package"), RequestedPackage))
    {
        return false;
    }

    TestFalse(TEXT("An empty unsaved destination package is available"),
        MMDImportConflict::DestinationExists(*RequestedPackage, TEXT("Motion")));

    UMMDVmdImportOptions* ExistingMotion = NewObject<UMMDVmdImportOptions>(
        RequestedPackage, TEXT("Motion"), RF_Public | RF_Standalone | RF_Transient);
    TestNotNull(TEXT("Create existing motion sentinel"), ExistingMotion);
    TestTrue(TEXT("A loaded same-name asset occupies the destination"),
        MMDImportConflict::DestinationExists(*RequestedPackage, TEXT("Motion")));

    const FString ExpressionPackageName = RequestedPackageName + TEXT("_Expression");
    UPackage* ExpressionPackage = CreatePackage(*ExpressionPackageName);
    UMMDVmdImportOptions* ExistingExpression = NewObject<UMMDVmdImportOptions>(
        ExpressionPackage, TEXT("Motion_Expression"), RF_Public | RF_Standalone | RF_Transient);
    TestNotNull(TEXT("Create existing expression sentinel"), ExistingExpression);
    TestTrue(TEXT("A split-expression companion occupies the VMD asset group"),
        MMDImportConflict::ExpressionDestinationExists(*RequestedPackage, TEXT("Motion")));

    UPackage* IncrementOnePackage = CreatePackage(*(TestRoot + TEXT("/Motion_1")));
    UMMDVmdImportOptions* IncrementOne = NewObject<UMMDVmdImportOptions>(
        IncrementOnePackage, TEXT("Motion_1"), RF_Public | RF_Standalone | RF_Transient);
    TestNotNull(TEXT("Create first incremental-name sentinel"), IncrementOne);

    UPackage* IncrementTwoExpressionPackage =
        CreatePackage(*(TestRoot + TEXT("/Motion_2_Expression")));
    UMMDVmdImportOptions* IncrementTwoExpression = NewObject<UMMDVmdImportOptions>(
        IncrementTwoExpressionPackage,
        TEXT("Motion_2_Expression"),
        RF_Public | RF_Standalone | RF_Transient);
    TestNotNull(TEXT("Create second incremental expression sentinel"), IncrementTwoExpression);

    FString IncrementalPackageName;
    FName IncrementalAssetName;
    TestTrue(TEXT("Find a collision-free incremental destination with expression data"),
        MMDImportConflict::FindIncrementalDestination(
            *RequestedPackage,
            TEXT("Motion"),
            true,
            IncrementalPackageName,
            IncrementalAssetName));
    TestEqual(TEXT("Expression-aware incremental naming skips both occupied slots"),
        IncrementalAssetName, FName(TEXT("Motion_3")));
    TestEqual(TEXT("Incremental import uses a matching standalone package"),
        IncrementalPackageName, TestRoot + TEXT("/Motion_3"));

    TestTrue(TEXT("Find a collision-free incremental destination without expression data"),
        MMDImportConflict::FindIncrementalDestination(
            *RequestedPackage,
            TEXT("Motion"),
            false,
            IncrementalPackageName,
            IncrementalAssetName));
    TestEqual(TEXT("A non-split import may use the free second primary slot"),
        IncrementalAssetName, FName(TEXT("Motion_2")));

    TestEqual(TEXT("Simplified Chinese append button is localized"),
        MMDLoc::StringForCulture(TEXT("AppendImportButton"), TEXT("zh-CN")),
        FString(TEXT("追加导入")));
    TestEqual(TEXT("English abandon button is localized"),
        MMDLoc::StringForCulture(TEXT("AbandonImportButton"), TEXT("en-US")),
        FString(TEXT("Abandon Import")));
    TestEqual(TEXT("Japanese PMX conflict title is localized"),
        MMDLoc::StringForCulture(TEXT("PmxConflictTitle"), TEXT("ja-JP")),
        FString(TEXT("M2U PMX のインポート競合")));
    TestTrue(TEXT("All supported cultures have the VMD conflict message"),
        !MMDLoc::StringForCulture(TEXT("VmdConflictMessage"), TEXT("zh-CN")).IsEmpty() &&
        !MMDLoc::StringForCulture(TEXT("VmdConflictMessage"), TEXT("en-US")).IsEmpty() &&
        !MMDLoc::StringForCulture(TEXT("VmdConflictMessage"), TEXT("ja-JP")).IsEmpty());
    TestTrue(TEXT("All supported cultures have the PMX reimport risk message"),
        !MMDLoc::PmxReimportStringForCulture(TEXT("PmxReimportConflictMessage"), TEXT("zh-CN")).IsEmpty() &&
        !MMDLoc::PmxReimportStringForCulture(TEXT("PmxReimportConflictMessage"), TEXT("en-US")).IsEmpty() &&
        !MMDLoc::PmxReimportStringForCulture(TEXT("PmxReimportConflictMessage"), TEXT("ja-JP")).IsEmpty());
    TestEqual(TEXT("Simplified Chinese PMX reimport button is localized"),
        MMDLoc::PmxReimportStringForCulture(TEXT("PmxReimportButton"), TEXT("zh-CN")),
        FString(TEXT("重新导入PMX模型")));
    TestEqual(TEXT("English PMX reimport button is localized"),
        MMDLoc::PmxReimportStringForCulture(TEXT("PmxReimportButton"), TEXT("en-US")),
        FString(TEXT("Reimport PMX Model")));
    TestEqual(TEXT("Japanese PMX reimport button is localized"),
        MMDLoc::PmxReimportStringForCulture(TEXT("PmxReimportButton"), TEXT("ja-JP")),
        FString(TEXT("PMXモデルを再インポート")));
    TestTrue(TEXT("PMX conflict response has a dedicated reimport action"),
        EMMDImportConflictResponse::ReimportPmx != EMMDImportConflictResponse::AppendImport);
    TestTrue(TEXT("Blocked PMX conflicts use a distinct dialog mode"),
        EMMDImportConflictMode::PmxBlocked != EMMDImportConflictMode::Pmx);

    const FMMDPmxReimportOptions DefaultReimportOptions;
    TestTrue(TEXT("PMX Reimport refreshes the Mesh/Skeleton core by default"),
        DefaultReimportOptions.bOverwriteMeshAndSkeleton);
    TestFalse(TEXT("PMX Reimport preserves materials by default"),
        DefaultReimportOptions.bOverwriteMaterials);
    TestFalse(TEXT("PMX Reimport preserves PhysicsAssets by default"),
        DefaultReimportOptions.bOverwritePhysicsAsset);
    TestFalse(TEXT("PMX Reimport preserves the Post Process AnimBP by default"),
        DefaultReimportOptions.bOverwritePostProcessAnimBlueprint);
    TestFalse(TEXT("PMX Reimport preserves IKR/RTG assets by default"),
        DefaultReimportOptions.bOverwriteIKRig);
    TestFalse(TEXT("PMX Reimport preserves Control Rig assets by default"),
        DefaultReimportOptions.bOverwriteControlRigs);
    TestTrue(TEXT("PMX Reimport exposes world collision for regenerated Kawaii nodes"),
        DefaultReimportOptions.bAllowWorldCollision);

    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FMMDLocalizationTests,
    "MMD2Unreal.Editor.Localization.AllIdsHaveThreeCultures",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FMMDLocalizationTests::RunTest(const FString& Parameters)
{
    const TArray<FName> LocalizationIds = MMDLoc::GetStringIds();
    TestTrue(TEXT("MMD localization tables contain entries"), !LocalizationIds.IsEmpty());
    for (const FName Id : LocalizationIds)
    {
        const FString IdText = Id.ToString();
        TestTrue(*FString::Printf(TEXT("Localization id '%s' has English text"), *IdText),
            MMDLoc::HasStringForCulture(Id, TEXT("en-US")));
        TestTrue(*FString::Printf(TEXT("Localization id '%s' has Simplified Chinese text"), *IdText),
            MMDLoc::HasStringForCulture(Id, TEXT("zh-CN")));
        TestTrue(*FString::Printf(TEXT("Localization id '%s' has Japanese text"), *IdText),
            MMDLoc::HasStringForCulture(Id, TEXT("ja-JP")));
    }

    const TArray<FName> PmxReimportIds = MMDLoc::GetPmxReimportStringIds();
    TestTrue(TEXT("PMX reimport localization table contains entries"), !PmxReimportIds.IsEmpty());
    for (const FName Id : PmxReimportIds)
    {
        const FString IdText = Id.ToString();
        TestTrue(*FString::Printf(TEXT("PMX reimport id '%s' has English text"), *IdText),
            MMDLoc::HasPmxReimportStringForCulture(Id, TEXT("en-US")));
        TestTrue(*FString::Printf(TEXT("PMX reimport id '%s' has Simplified Chinese text"), *IdText),
            MMDLoc::HasPmxReimportStringForCulture(Id, TEXT("zh-CN")));
        TestTrue(*FString::Printf(TEXT("PMX reimport id '%s' has Japanese text"), *IdText),
            MMDLoc::HasPmxReimportStringForCulture(Id, TEXT("ja-JP")));
    }
    return true;
}

#endif
