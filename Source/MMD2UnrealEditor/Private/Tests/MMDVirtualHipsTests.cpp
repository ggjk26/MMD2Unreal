#if WITH_DEV_AUTOMATION_TESTS

#include "Misc/AutomationTest.h"
#include "Evaluation/MMDVirtualHips.h"

namespace
{
TArray<FTransform> BuildGlobalPose(
    const TArray<int32>& Parents, const TArray<FTransform>& LocalPose)
{
    TArray<FTransform> GlobalPose;
    GlobalPose.SetNum(LocalPose.Num());
    for (int32 Bone = 0; Bone < LocalPose.Num(); ++Bone)
    {
        GlobalPose[Bone] = Parents[Bone] == INDEX_NONE
            ? LocalPose[Bone]
            : LocalPose[Bone] * GlobalPose[Parents[Bone]];
        GlobalPose[Bone].NormalizeRotation();
    }
    return GlobalPose;
}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMMDVirtualHipsTest,
    "MMD2Unreal.Retarget.VirtualHips",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FMMDVirtualHipsTest::RunTest(const FString&)
{
    const TArray<int32> SourceParents = {INDEX_NONE, 0, 1, 1, 3, 3};
    const TArray<int32> TargetParents = {INDEX_NONE, 0, 1, 1};

    TArray<FTransform> SourceReferenceLocal = {
        FTransform::Identity,
        FTransform(FQuat::Identity, FVector(0.0, 0.0, 0.0)),
        FTransform(FQuat::Identity, FVector(0.0, 0.0, 100.0)),
        FTransform(FQuat::Identity, FVector(0.0, 0.0, 80.0)),
        FTransform(FQuat::Identity, FVector(10.0, 0.0, -10.0)),
        FTransform(FQuat::Identity, FVector(-10.0, 0.0, -10.0))};
    TArray<FTransform> TargetReferenceLocal = {
        FTransform::Identity,
        FTransform(FQuat::Identity, FVector(0.0, 0.0, 100.0)),
        FTransform(FQuat::Identity, FVector(0.0, 0.0, 30.0)),
        FTransform(FQuat::Identity, FVector(10.0, 0.0, -10.0))};

    TArray<FTransform> SourceAnimatedLocal = SourceReferenceLocal;
    SourceAnimatedLocal[1].SetTranslation(FVector(8.0, 0.0, 0.0));
    SourceAnimatedLocal[3].SetRotation(FQuat(FVector::UpVector, FMath::DegreesToRadians(90.0)));
    const TArray<FTransform> SourceAnimatedGlobal =
        BuildGlobalPose(SourceParents, SourceAnimatedLocal);
    TArray<FTransform> TargetGlobal =
        BuildGlobalPose(TargetParents, TargetReferenceLocal);

    MMD::FMMDVirtualHips VirtualHips;
    if (!TestTrue(TEXT("Virtual hips hierarchy initializes"),
        VirtualHips.Initialize(
            SourceParents, 0, 1, 2, 3,
            TargetParents, 0, 1)))
    {
        return false;
    }

    if (!TestTrue(TEXT("Virtual hips evaluates animated PMX body"),
        VirtualHips.Evaluate(
            SourceReferenceLocal,
            TargetReferenceLocal,
            SourceAnimatedGlobal,
            FVector::ZeroVector,
            TargetGlobal)))
    {
        return false;
    }

    TestTrue(TEXT("Reference-height ratio scales hips translation"),
        FMath::IsNearlyEqual(VirtualHips.GetTranslationScale(), 1.25, 1.e-6));
    TestTrue(TEXT("Center translation reaches Manny pelvis"),
        TargetGlobal[1].GetTranslation().Equals(FVector(10.0, 0.0, 100.0), 1.e-4));

    const FQuat ExpectedTurn(FVector::UpVector, FMath::DegreesToRadians(90.0));
    TestTrue(TEXT("Lower-body turn becomes common Manny hips rotation"),
        TargetGlobal[1].GetRotation().Equals(ExpectedTurn, 1.e-4));

    const FVector ExpectedSpine =
        ExpectedTurn.RotateVector(FVector(0.0, 0.0, 30.0)) + TargetGlobal[1].GetTranslation();
    const FVector ExpectedThigh =
        ExpectedTurn.RotateVector(FVector(10.0, 0.0, -10.0)) + TargetGlobal[1].GetTranslation();
    TestTrue(TEXT("Target spine follows synthesized hips before FK"),
        TargetGlobal[2].GetTranslation().Equals(ExpectedSpine, 1.e-4));
    TestTrue(TEXT("Target leg follows synthesized hips before FK"),
        TargetGlobal[3].GetTranslation().Equals(ExpectedThigh, 1.e-4));
    return true;
}

#endif
