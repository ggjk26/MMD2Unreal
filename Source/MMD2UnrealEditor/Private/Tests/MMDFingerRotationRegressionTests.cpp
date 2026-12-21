#if WITH_DEV_AUTOMATION_TESTS

#include "Algo/Reverse.h"
#include "Misc/AutomationTest.h"
#include "UObject/Package.h"
#include "Misc/CommandLine.h"
#include "Misc/PackageName.h"
#include "Misc/Parse.h"
#include "Engine/SkeletalMesh.h"
#include "Import/MMDPmxIKRigFixup.h"
#include "PMX/MMDMannyFingerAnchorOp.h"
#include "RetargetEditor/IKRetargeterController.h"
#include "Retargeter/IKRetargeter.h"
#include "Retargeter/IKRetargetProcessor.h"
#include "Rig/IKRigDefinition.h"

namespace
{
bool GetChainBoneIndices(const FBoneChain& Chain, const FReferenceSkeleton& Skeleton,
    TArray<int32>& OutBones)
{
    OutBones.Reset();
    const int32 Start = Skeleton.FindBoneIndex(Chain.StartBone.BoneName);
    int32 Bone = Skeleton.FindBoneIndex(Chain.EndBone.BoneName);
    if (Start == INDEX_NONE || Bone == INDEX_NONE)
    {
        return false;
    }

    while (true)
    {
        OutBones.Add(Bone);
        if (Bone == Start)
        {
            break;
        }
        Bone = Skeleton.GetParentIndex(Bone);
        if (Bone == INDEX_NONE)
        {
            OutBones.Reset();
            return false;
        }
    }
    Algo::Reverse(OutBones);
    return true;
}

void RebuildGlobalPose(const FRetargetSkeleton& Skeleton,
    const TArray<FTransform>& LocalPose, TArray<FTransform>& OutGlobalPose)
{
    OutGlobalPose.SetNum(LocalPose.Num());
    for (int32 Bone = 0; Bone < LocalPose.Num(); ++Bone)
    {
        const int32 Parent = Skeleton.GetParentIndex(Bone);
        OutGlobalPose[Bone] = Parent == INDEX_NONE
            ? LocalPose[Bone]
            : LocalPose[Bone] * OutGlobalPose[Parent];
        OutGlobalPose[Bone].NormalizeRotation();
    }
}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMMDFingerRotationAmplitudeTest,
    "MMD2Unreal.Retarget.FingerRotationAmplitude",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FMMDFingerRotationAmplitudeTest::RunTest(const FString& Parameters)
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
    if (!TestTrue(TEXT("Rebuild generated retarget assets"),
        MMDPmxIKRigFixup::RebuildGeneratedRetargetAssets(*Mesh, Warnings)))
    {
        for (const FString& Warning : Warnings)
        {
            AddError(Warning);
        }
        return false;
    }

    const FString RigPath =
        FPackageName::GetLongPackagePath(Mesh->GetOutermost()->GetName()) / TEXT("Rig");
    const FString RtgName = TEXT("RTG_") + Mesh->GetName() + TEXT("_ToManny");
    UIKRetargeter* Retargeter = LoadObject<UIKRetargeter>(
        nullptr, *(RigPath / RtgName + TEXT(".") + RtgName));
    if (!TestNotNull(TEXT("PMX to Manny RTG"), Retargeter))
    {
        return false;
    }

    UIKRetargeterController* Controller = UIKRetargeterController::GetController(Retargeter);
    if (!TestNotNull(TEXT("RTG controller"), Controller))
    {
        return false;
    }

    UIKRigDefinition* SourceRig =
        Controller->GetIKRigWriteable(ERetargetSourceOrTarget::Source);
    UIKRigDefinition* TargetRig =
        Controller->GetIKRigWriteable(ERetargetSourceOrTarget::Target);
    USkeletalMesh* SourceMesh = Controller->GetPreviewMesh(ERetargetSourceOrTarget::Source);
    USkeletalMesh* TargetMesh = Controller->GetPreviewMesh(ERetargetSourceOrTarget::Target);
    if (!TestNotNull(TEXT("Source IKR"), SourceRig) ||
        !TestNotNull(TEXT("Target IKR"), TargetRig) ||
        !TestNotNull(TEXT("Source mesh"), SourceMesh) ||
        !TestNotNull(TEXT("Target mesh"), TargetMesh))
    {
        return false;
    }

    FIKRetargetProcessor Processor;
    FRetargetInitParameters Init;
    Init.SourceSkeletalMesh = SourceMesh;
    Init.TargetSkeletalMesh = TargetMesh;
    Init.RetargeterAsset = Retargeter;
    Processor.Initialize(Init);
    if (!TestTrue(TEXT("Reverse processor initializes"), Processor.IsInitialized()))
    {
        return false;
    }

    const FRetargetSkeleton& SourceSkeleton = Processor.GetSkeleton(
        ERetargetSourceOrTarget::Source);
    const FRetargetSkeleton& TargetSkeleton = Processor.GetSkeleton(
        ERetargetSourceOrTarget::Target);
    const TArray<FTransform> SourceReference =
        SourceSkeleton.RetargetPoses.GetGlobalRetargetPose();

    TArray<FTransform> SourceReferenceLocal;
    SourceReferenceLocal.SetNum(SourceReference.Num());
    for (int32 Bone = 0; Bone < SourceReference.Num(); ++Bone)
    {
        SourceReferenceLocal[Bone] =
            SourceSkeleton.GetLocalTransformOfSingleBone(Bone, SourceReference);
    }

    TArray<FTransform> Input = SourceReference;
    FRetargetRunParameters Run;
    Run.SourceGlobalPose = &Input;
    Run.DeltaTime = 1.0f / 30.0f;
    const TArray<FTransform> Baseline = Processor.RunRetargeter(Run);

    int32 ValidatedChains = 0;
    constexpr double TestAngleDegrees = 35.0;
    const FQuat TestDelta(FVector::XAxisVector,
        FMath::DegreesToRadians(TestAngleDegrees));

    for (const FName FingerChainName : {
        FName(TEXT("LeftThumb")), FName(TEXT("LeftIndex")),
        FName(TEXT("LeftMiddle")), FName(TEXT("LeftRing")), FName(TEXT("LeftPinky")),
        FName(TEXT("RightThumb")), FName(TEXT("RightIndex")),
        FName(TEXT("RightMiddle")), FName(TEXT("RightRing")), FName(TEXT("RightPinky"))})
    {
        const FBoneChain* SourceChain = SourceRig->GetRetargetChainByName(FingerChainName);
        const FBoneChain* TargetChain = TargetRig->GetRetargetChainByName(FingerChainName);
        if (!SourceChain || !TargetChain ||
            Controller->GetSourceChain(FingerChainName) != FingerChainName)
        {
            continue;
        }

        TArray<int32> SourceBones;
        TArray<int32> TargetBones;
        if (!GetChainBoneIndices(*SourceChain, SourceMesh->GetRefSkeleton(), SourceBones) ||
            !GetChainBoneIndices(*TargetChain, TargetMesh->GetRefSkeleton(), TargetBones) ||
            SourceBones.Num() != TargetBones.Num() || SourceBones.IsEmpty())
        {
            continue;
        }

        ++ValidatedChains;
        TArray<FTransform> LocalInput = SourceReferenceLocal;
        const int32 SourceRoot = SourceBones[0];
        LocalInput[SourceRoot].SetRotation((TestDelta *
            LocalInput[SourceRoot].GetRotation()).GetNormalized());
        RebuildGlobalPose(SourceSkeleton, LocalInput, Input);
        const TArray<FTransform> Output = Processor.RunRetargeter(Run);

        const int32 TargetRoot = TargetBones[0];
        if (!Baseline.IsValidIndex(TargetRoot) || !Output.IsValidIndex(TargetRoot))
        {
            AddError(FString::Printf(TEXT("%s target root pose is invalid"),
                *FingerChainName.ToString()));
            continue;
        }

        const FTransform BaselineRootLocal =
            TargetSkeleton.GetLocalTransformOfSingleBone(TargetRoot, Baseline);
        const FTransform OutputRootLocal =
            TargetSkeleton.GetLocalTransformOfSingleBone(TargetRoot, Output);
        const double RootAngle = FMath::RadiansToDegrees(
            BaselineRootLocal.GetRotation().AngularDistance(
                OutputRootLocal.GetRotation()));
        TestTrue(*FString::Printf(TEXT("%s transfers one 35 degree local joint rotation once (%.3f deg)"),
            *FingerChainName.ToString(), RootAngle),
            FMath::IsNearlyEqual(RootAngle, TestAngleDegrees, 1.0));

        // A large input bend must hit the configurable guard without leaking
        // that bend into downstream joints.
        const auto* Anchor = Controller->GetFirstRetargetOpOfType<FMMDMannyFingerAnchorOp>();
        if (!TestNotNull(TEXT("Finger joint adapter exists"), Anchor)) return false;
        LocalInput = SourceReferenceLocal;
        LocalInput[SourceRoot].SetRotation((FQuat(FVector::XAxisVector, FMath::DegreesToRadians(170.0)) *
            LocalInput[SourceRoot].GetRotation()).GetNormalized());
        RebuildGlobalPose(SourceSkeleton, LocalInput, Input);
        const TArray<FTransform> ClampedOutput = Processor.RunRetargeter(Run);
        const FTransform ClampedLocal = TargetSkeleton.GetLocalTransformOfSingleBone(TargetRoot, ClampedOutput);
        const double ClampedAngle = FMath::RadiansToDegrees(BaselineRootLocal.GetRotation().AngularDistance(ClampedLocal.GetRotation()));
        TestTrue(*FString::Printf(TEXT("%s large joint delta is limited: %.3f degrees"), *FingerChainName.ToString(), ClampedAngle),
            FMath::IsNearlyEqual(ClampedAngle, static_cast<double>(Anchor->Settings.MaxJointRotationDegrees), 1.0));

        for (int32 BoneOffset = 1; BoneOffset < TargetBones.Num(); ++BoneOffset)
        {
            const int32 TargetBone = TargetBones[BoneOffset];
            if (!Baseline.IsValidIndex(TargetBone) || !Output.IsValidIndex(TargetBone))
            {
                continue;
            }

            const FTransform BaselineLocal =
                TargetSkeleton.GetLocalTransformOfSingleBone(TargetBone, Baseline);
            const FTransform OutputLocal =
                TargetSkeleton.GetLocalTransformOfSingleBone(TargetBone, Output);
            const double ChildAngle = FMath::RadiansToDegrees(
                BaselineLocal.GetRotation().AngularDistance(
                    OutputLocal.GetRotation()));
            TestTrue(*FString::Printf(TEXT("%s child %d does not accumulate the root bend (%.3f deg)"),
                *FingerChainName.ToString(), BoneOffset, ChildAngle),
                ChildAngle < 1.0);
        }
    }

    TestEqual(TEXT("All ten anatomical finger chains are validated"), ValidatedChains, 10);
    return !HasAnyErrors();
}

#endif
