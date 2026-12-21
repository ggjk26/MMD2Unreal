#if WITH_DEV_AUTOMATION_TESTS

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
#include "Retargeter/RetargetOps/FKChainsOp.h"
#include "Retargeter/RetargetOps/RunIKRigOp.h"
#include "Rig/IKRigDefinition.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMMDReverseArmIkIsolationTest,
    "MMD2Unreal.Retarget.ReverseArmIkIsolation",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FMMDReverseArmIkIsolationTest::RunTest(const FString& Parameters)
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
    const FString RetargeterName = TEXT("RTG_") + Mesh->GetName() + TEXT("_ToManny");
    UIKRetargeter* Retargeter = LoadObject<UIKRetargeter>(
        nullptr, *(RigPath / RetargeterName + TEXT(".") + RetargeterName));
    if (!TestNotNull(TEXT("PMX to Manny retargeter"), Retargeter))
    {
        return false;
    }

    UIKRetargeterController* Controller = UIKRetargeterController::GetController(Retargeter);
    if (!TestNotNull(TEXT("Retargeter controller"), Controller))
    {
        return false;
    }

    FIKRetargetRunIKRigOp* RunIkOp =
        Controller->GetFirstRetargetOpOfType<FIKRetargetRunIKRigOp>();
    if (!TestNotNull(TEXT("Reverse Run IK Rig op"), RunIkOp))
    {
        return false;
    }

    TestTrue(TEXT("Reverse Run IK Rig stays enabled for lower-body solving"),
        RunIkOp->IsEnabled());

    int32 ArmChainCount = 0;
    int32 EnabledLegChainCount = 0;
    for (const FIKRetargetRunIKRigChainSettings& Chain : RunIkOp->Settings.Chains)
    {
        if (Chain.TargetChainName == TEXT("LeftArm") ||
            Chain.TargetChainName == TEXT("RightArm"))
        {
            ++ArmChainCount;
            TestFalse(TEXT("Reverse Manny arm IK is disabled"), Chain.bEnableIK);
            TestEqual(TEXT("Reverse Manny arm IK has no position pull"),
                Chain.ChainPositionAlpha, 0.0);
            TestEqual(TEXT("Reverse Manny arm IK has no rotation pull"),
                Chain.ChainRotationAlpha, 0.0);
        }
        else if ((Chain.TargetChainName == TEXT("LeftLeg") ||
                  Chain.TargetChainName == TEXT("RightLeg")) && Chain.bEnableIK)
        {
            ++EnabledLegChainCount;
        }
    }

    TestEqual(TEXT("Both Manny arm chains are isolated from Run IK Rig"),
        ArmChainCount, 2);
    TestTrue(TEXT("At least one Manny leg IK chain remains enabled"),
        EnabledLegChainCount > 0);

    const int32 AnchorIndex = Controller->GetIndexOfOpByName(TEXT("Manny Finger Anchor"));
    FIKRetargetFKChainsOp* FkOp =
        Controller->GetFirstRetargetOpOfType<FIKRetargetFKChainsOp>();
    const int32 FkIndex = FkOp ? Controller->GetIndexOfRetargetOp(FkOp) : INDEX_NONE;
    const int32 RunIkIndex = Controller->GetIndexOfRetargetOp(RunIkOp);
    if (!TestTrue(TEXT("Reverse contains Manny Finger Anchor"), AnchorIndex != INDEX_NONE) ||
        !TestNotNull(TEXT("Reverse FK op"), FkOp))
    {
        return false;
    }
    TestTrue(TEXT("Finger Anchor runs immediately after FK and before IK"),
        AnchorIndex == FkIndex + 1 && AnchorIndex < RunIkIndex);

    const FIKRetargetOpBase* AnchorBase = Controller->GetRetargetOpByIndex(AnchorIndex);
    if (!TestNotNull(TEXT("Finger Anchor op"), AnchorBase) ||
        !TestTrue(TEXT("Finger Anchor uses dedicated op"),
            AnchorBase->GetType() == FMMDMannyFingerAnchorOp::StaticStruct()))
    {
        return false;
    }
    const FMMDMannyFingerAnchorOp* AnchorOp =
        static_cast<const FMMDMannyFingerAnchorOp*>(AnchorBase);
    TestTrue(TEXT("Finger Anchor contains animated finger bones"),
        !AnchorOp->Settings.AnimatedFingerBones.IsEmpty());

    USkeletalMesh* Source = Controller->GetPreviewMesh(ERetargetSourceOrTarget::Source);
    USkeletalMesh* Target = Controller->GetPreviewMesh(ERetargetSourceOrTarget::Target);
    UIKRigDefinition* SourceRig =
        Controller->GetIKRigWriteable(ERetargetSourceOrTarget::Source);
    UIKRigDefinition* TargetRig =
        Controller->GetIKRigWriteable(ERetargetSourceOrTarget::Target);
    if (!TestNotNull(TEXT("Reverse source mesh"), Source) ||
        !TestNotNull(TEXT("Reverse target mesh"), Target) ||
        !TestNotNull(TEXT("Reverse source rig"), SourceRig) ||
        !TestNotNull(TEXT("Reverse target rig"), TargetRig))
    {
        return false;
    }

    FIKRetargetProcessor Processor;
    FRetargetInitParameters Init;
    Init.SourceSkeletalMesh = Source;
    Init.TargetSkeletalMesh = Target;
    Init.RetargeterAsset = Retargeter;
    Processor.Initialize(Init);
    if (!TestTrue(TEXT("Reverse processor initializes"), Processor.IsInitialized()))
    {
        return false;
    }

    const TArray<FTransform> Reference = Processor.GetSkeleton(
        ERetargetSourceOrTarget::Source).RetargetPoses.GetGlobalRetargetPose();
    TArray<FTransform> Input = Reference;
    FRetargetRunParameters Run;
    Run.SourceGlobalPose = &Input;
    Run.DeltaTime = 1.0f / 30.0f;
    const TArray<FTransform> Baseline = Processor.RunRetargeter(Run);

    const FName SourceArmChainName = Controller->GetSourceChain(FName(TEXT("LeftArm")));
    const FBoneChain* SourceArmChain = SourceRig->GetRetargetChainByName(SourceArmChainName);
    if (!TestNotNull(TEXT("Mapped source left arm chain"), SourceArmChain))
    {
        return false;
    }

    const FReferenceSkeleton& SourceSkeleton = Source->GetRefSkeleton();
    const int32 SourceArmRoot = SourceSkeleton.FindBoneIndex(
        SourceArmChain->StartBone.BoneName);
    if (!TestTrue(TEXT("Source left arm root exists"),
        Reference.IsValidIndex(SourceArmRoot)))
    {
        return false;
    }

    const FVector Pivot = Input[SourceArmRoot].GetTranslation();
    const FQuat ArmTurn(FVector::UpVector, FMath::DegreesToRadians(55.0));
    for (int32 Bone = 0; Bone < Input.Num(); ++Bone)
    {
        int32 Ancestor = Bone;
        while (Ancestor != INDEX_NONE && Ancestor != SourceArmRoot)
        {
            Ancestor = SourceSkeleton.GetParentIndex(Ancestor);
        }
        if (Ancestor != SourceArmRoot)
        {
            continue;
        }

        const FVector Relative = Input[Bone].GetTranslation() - Pivot;
        Input[Bone].SetTranslation(Pivot + ArmTurn.RotateVector(Relative));
        Input[Bone].SetRotation(
            (ArmTurn * Input[Bone].GetRotation()).GetNormalized());
    }

    const TArray<FTransform> Output = Processor.RunRetargeter(Run);
    const FReferenceSkeleton& TargetSkeleton = Target->GetRefSkeleton();
    const int32 TargetHand = TargetSkeleton.FindBoneIndex(TEXT("hand_l"));
    if (!TestTrue(TEXT("Target left hand exists"),
        Baseline.IsValidIndex(TargetHand) && Output.IsValidIndex(TargetHand)))
    {
        return false;
    }
    TestTrue(TEXT("Synthetic source arm turn actually moves the target hand"),
        FVector::Distance(Baseline[TargetHand].GetTranslation(),
            Output[TargetHand].GetTranslation()) > 1.0);

    for (const FName FingerChainName : {
        FName(TEXT("LeftThumb")), FName(TEXT("LeftIndex")),
        FName(TEXT("LeftMiddle")), FName(TEXT("LeftRing")), FName(TEXT("LeftPinky"))})
    {
        const FBoneChain* FingerChain = TargetRig->GetRetargetChainByName(FingerChainName);
        if (!TestNotNull(*FString::Printf(TEXT("%s target chain"),
            *FingerChainName.ToString()), FingerChain))
        {
            return false;
        }

        int32 Bone = TargetSkeleton.FindBoneIndex(FingerChain->EndBone.BoneName);
        if (!TestTrue(TEXT("Finger end exists"), Bone != INDEX_NONE))
        {
            return false;
        }

        while (Bone != TargetHand)
        {
            const int32 Parent = TargetSkeleton.GetParentIndex(Bone);
            if (!TestTrue(TEXT("Finger path reaches hand"), Parent != INDEX_NONE) ||
                !Baseline.IsValidIndex(Bone) || !Baseline.IsValidIndex(Parent) ||
                !Output.IsValidIndex(Bone) || !Output.IsValidIndex(Parent))
            {
                return false;
            }

            const double BaselineLength = FVector::Distance(
                Baseline[Bone].GetTranslation(), Baseline[Parent].GetTranslation());
            const double OutputLength = FVector::Distance(
                Output[Bone].GetTranslation(), Output[Parent].GetTranslation());
            TestTrue(*FString::Printf(TEXT("%s keeps parent segment length %.4f -> %.4f cm"),
                *TargetSkeleton.GetBoneName(Bone).ToString(), BaselineLength, OutputLength),
                FMath::IsNearlyEqual(BaselineLength, OutputLength, 0.05));
            Bone = Parent;
        }
    }

    return !HasAnyErrors();
}

#endif
