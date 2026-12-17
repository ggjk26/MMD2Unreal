#if WITH_DEV_AUTOMATION_TESTS

#include "Misc/AutomationTest.h"
#include "UObject/Package.h"
#include "Misc/CommandLine.h"
#include "Misc/PackageName.h"
#include "Misc/Parse.h"
#include "Engine/SkeletalMesh.h"
#include "Import/MMDPmxIKRigFixup.h"
#include "RetargetEditor/IKRetargeterController.h"
#include "Retargeter/IKRetargeter.h"
#include "Retargeter/RetargetOps/CurveRemapOp.h"

namespace
{
struct FExpectedCurveRemapPair
{
    const TCHAR* Source;
    const TCHAR* Target;
};

bool VerifyCurveRemap(
    FAutomationTestBase& Test,
    const FString& RigPath,
    const FString& AssetName,
    const FExpectedCurveRemapPair* ExpectedPairs,
    int32 ExpectedPairCount)
{
    const FString ObjectPath = RigPath / AssetName + TEXT(".") + AssetName;
    UIKRetargeter* Retargeter = LoadObject<UIKRetargeter>(
        nullptr, *ObjectPath, nullptr, LOAD_NoWarn);
    if (!Test.TestNotNull(*FString::Printf(TEXT("%s asset"), *AssetName), Retargeter))
    {
        return false;
    }

    UIKRetargeterController* Controller = UIKRetargeterController::GetController(Retargeter);
    if (!Test.TestNotNull(TEXT("RTG controller"), Controller))
    {
        return false;
    }

    const FIKRetargetCurveRemapOp* CurveOp =
        Controller->GetFirstRetargetOpOfType<FIKRetargetCurveRemapOp>();
    if (!Test.TestNotNull(TEXT("Curve Remap op"), CurveOp))
    {
        return false;
    }

    Test.TestTrue(TEXT("Curve remapping is enabled"), CurveOp->Settings.bRemapCurves);
    if (!Test.TestEqual(TEXT("Expression remap pair count"),
        CurveOp->Settings.CurvesToRemap.Num(), ExpectedPairCount))
    {
        return false;
    }

    for (int32 Index = 0; Index < ExpectedPairCount; ++Index)
    {
        const FCurveRemapPair& Actual = CurveOp->Settings.CurvesToRemap[Index];
        const FExpectedCurveRemapPair& Expected = ExpectedPairs[Index];
        Test.TestEqual(
            *FString::Printf(TEXT("Curve remap %d source"), Index),
            Actual.SourceCurve,
            FName(Expected.Source));
        Test.TestEqual(
            *FString::Printf(TEXT("Curve remap %d target"), Index),
            Actual.TargetCurve,
            FName(Expected.Target));
    }

    return true;
}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMMDFacialCurveRemapTest,
    "MMD2Unreal.Retarget.FacialCurveRemap",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FMMDFacialCurveRemapTest::RunTest(const FString& Parameters)
{
    FString MeshPath;
    if (!FParse::Value(FCommandLine::Get(), TEXT("MMDRetargetMesh="), MeshPath))
    {
        AddError(TEXT("Supply -MMDRetargetMesh=/Game/.../Mesh.Mesh"));
        return false;
    }

    USkeletalMesh* Mesh = LoadObject<USkeletalMesh>(nullptr, *MeshPath);
    if (!TestNotNull(TEXT("PMX fixture"), Mesh))
    {
        return false;
    }

    TArray<FString> Warnings;
    if (!TestTrue(TEXT("Rebuild both directions"),
        MMDPmxIKRigFixup::RebuildGeneratedRetargetAssets(*Mesh, Warnings)))
    {
        for (const FString& Warning : Warnings)
        {
            AddError(Warning);
        }
        return false;
    }

    static const FExpectedCurveRemapPair MannyToMmdPairs[] = {
        {TEXT("jawOpen"), TEXT("あ")},
        {TEXT("mouthStretchLeft"), TEXT("い")},
        {TEXT("mouthPucker"), TEXT("う")},
        {TEXT("mouthDimpleLeft"), TEXT("え")},
        {TEXT("mouthFunnel"), TEXT("お")},
        {TEXT("eyeBlinkLeft"), TEXT("まばたき")}
    };

    static const FExpectedCurveRemapPair MmdToMannyPairs[] = {
        {TEXT("あ"), TEXT("jawOpen")},
        {TEXT("い"), TEXT("mouthStretchLeft")},
        {TEXT("い"), TEXT("mouthStretchRight")},
        {TEXT("う"), TEXT("mouthPucker")},
        {TEXT("え"), TEXT("mouthDimpleLeft")},
        {TEXT("え"), TEXT("mouthDimpleRight")},
        {TEXT("お"), TEXT("mouthFunnel")},
        {TEXT("まばたき"), TEXT("eyeBlinkLeft")},
        {TEXT("まばたき"), TEXT("eyeBlinkRight")}
    };

    const FString RigPath =
        FPackageName::GetLongPackagePath(Mesh->GetOutermost()->GetName()) / TEXT("Rig");
    const FString RetargeterName = TEXT("RTG_") + Mesh->GetName();

    return VerifyCurveRemap(
               *this,
               RigPath,
               RetargeterName,
               MannyToMmdPairs,
               UE_ARRAY_COUNT(MannyToMmdPairs)) &&
        VerifyCurveRemap(
               *this,
               RigPath,
               RetargeterName + TEXT("_ToManny"),
               MmdToMannyPairs,
               UE_ARRAY_COUNT(MmdToMannyPairs));
}

#endif
