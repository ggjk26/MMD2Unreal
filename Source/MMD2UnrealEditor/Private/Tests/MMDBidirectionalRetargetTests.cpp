#if WITH_DEV_AUTOMATION_TESTS

#include "Misc/AutomationTest.h"
#include "UObject/Package.h"
#include "Misc/CommandLine.h"
#include "Misc/PackageName.h"
#include "Misc/Parse.h"
#include "Engine/SkeletalMesh.h"
#include "Import/MMDPmxIKRigFixup.h"
#include "PMX/MMDPmxRetargetLocalFollowOp.h"
#include "PMX/MMDPmxAuthoringIkTargetsOp.h"
#include "PMX/MMDPmxVirtualHipsOp.h"
#include "PMX/MMDPmxSourcePoseBakeOp.h"
#include "PMX/MMDPmxVirtualWaistOp.h"
#include "RetargetEditor/IKRetargeterController.h"
#include "Retargeter/IKRetargeter.h"
#include "Retargeter/IKRetargetProcessor.h"
#include "Retargeter/RetargetOps/FKChainsOp.h"
#include "Retargeter/RetargetOps/PelvisMotionOp.h"
#include "Retargeter/RetargetOps/RunIKRigOp.h"
#include "Retargeter/RetargetOps/RootMotionGeneratorOp.h"
#include "Rig/IKRigDefinition.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMMDBidirectionalRetargetTest,
    "MMD2Unreal.Retarget.BidirectionalSetup",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FMMDBidirectionalRetargetTest::RunTest(const FString& Parameters)
{
    FString MeshPath;
    if (!FParse::Value(FCommandLine::Get(), TEXT("MMDRetargetMesh="), MeshPath))
    {
        AddError(TEXT("Supply -MMDRetargetMesh=/Game/.../Mesh.Mesh"));
        return false;
    }

    USkeletalMesh* Mesh = LoadObject<USkeletalMesh>(nullptr, *MeshPath);
    if (!TestNotNull(TEXT("PMX fixture"), Mesh)) return false;

    TArray<FString> Warnings;
    if (!TestTrue(TEXT("Rebuild both directions"),
        MMDPmxIKRigFixup::RebuildGeneratedRetargetAssets(*Mesh, Warnings)))
    {
        for (const FString& Warning : Warnings) AddError(Warning);
        return false;
    }

    const FString RigPath =
        FPackageName::GetLongPackagePath(Mesh->GetOutermost()->GetName()) / TEXT("Rig");
    for (bool bReverse : {false, true})
    {
        const FString Name = TEXT("RTG_") + Mesh->GetName() +
            (bReverse ? TEXT("_ToManny") : TEXT(""));
        UIKRetargeter* RTG = LoadObject<UIKRetargeter>(
            nullptr, *(RigPath / Name + TEXT(".") + Name));
        if (!TestNotNull(*Name, RTG)) return false;

        UIKRetargeterController* Controller = UIKRetargeterController::GetController(RTG);
        USkeletalMesh* Source = Controller->GetPreviewMesh(ERetargetSourceOrTarget::Source);
        USkeletalMesh* Target = Controller->GetPreviewMesh(ERetargetSourceOrTarget::Target);
        TestEqual(TEXT("PMX is on the requested side"), bReverse ? Source : Target, Mesh);

        UIKRigDefinition* SourceRig =
            Controller->GetIKRigWriteable(ERetargetSourceOrTarget::Source);
        UIKRigDefinition* TargetRig =
            Controller->GetIKRigWriteable(ERetargetSourceOrTarget::Target);
        if (!TestNotNull(TEXT("Source rig"), SourceRig) ||
            !TestNotNull(TEXT("Target rig"), TargetRig)) return false;

        for (ERetargetSourceOrTarget Side : {
            ERetargetSourceOrTarget::Source, ERetargetSourceOrTarget::Target})
        {
            UIKRigDefinition* Rig = Controller->GetIKRigWriteable(Side);
            USkeletalMesh* Preview = Controller->GetPreviewMesh(Side);
            if (!TestNotNull(TEXT("Assigned rig"), Rig) ||
                !TestNotNull(TEXT("Assigned preview"), Preview)) return false;
            for (const FBoneChain& Chain : Rig->GetRetargetChains())
            {
                TestTrue(TEXT("Chain start belongs to its skeleton"),
                    Preview->GetRefSkeleton().FindBoneIndex(Chain.StartBone.BoneName) != INDEX_NONE);
                TestTrue(TEXT("Chain end belongs to its skeleton"),
                    Preview->GetRefSkeleton().FindBoneIndex(Chain.EndBone.BoneName) != INDEX_NONE);
            }
        }

        const FIKRetargetRunIKRigOp* RunIkOp =
            Controller->GetFirstRetargetOpOfType<FIKRetargetRunIKRigOp>();
        if (!TestNotNull(TEXT("Run IK Rig op"), RunIkOp)) return false;
        TestEqual(TEXT("Run IK Rig targets the actual target IKR"),
            RunIkOp->Settings.IKRigAsset.Get(),
            static_cast<const UIKRigDefinition*>(TargetRig));
        TestEqual(TEXT("Run IK Rig enabled only for Manny target"),
            RunIkOp->IsEnabled(), bReverse);
        auto* SourceBake = Controller->GetFirstRetargetOpOfType<FMMDPmxSourcePoseBakeOp>();
        TestEqual(TEXT("Offline source evaluation belongs only to ToManny"), SourceBake != nullptr, bReverse);
        if (SourceBake)
        {
            TestEqual(TEXT("Offline source evaluation is the final ToManny op"),
                Controller->GetIndexOfRetargetOp(SourceBake), RTG->GetRetargetOps().Num() - 1);
        }
        TestTrue(TEXT("Both directions acknowledge the intentional PMX root height"),
            Controller->GetAskedToFixRootHeightForMesh(Mesh));
        if (bReverse)
        {
            int32 ArmGoals = 0;
            for (const FIKRetargetRunIKRigChainSettings& Chain : RunIkOp->Settings.Chains)
            {
                if (Chain.TargetChainName == TEXT("LeftArm") || Chain.TargetChainName == TEXT("RightArm"))
                {
                    ++ArmGoals;
                    TestEqual(TEXT("Reverse wrist position stays in the FK target frame"), Chain.ChainPositionAlpha, 0.0);
                    TestEqual(TEXT("Reverse wrist rotation stays in the FK target frame"), Chain.ChainRotationAlpha, 0.0);
                    TestFalse(TEXT("Reverse arm IK stays isolated from complete FK arms"), Chain.bEnableIK);
                }
            }
            TestEqual(TEXT("Both reverse arm goals are configured"), ArmGoals, 2);
        }

        for (const FName TargetChain : {
            FName(TEXT("Spine")), FName(TEXT("Head")),
            FName(TEXT("LeftArm")), FName(TEXT("RightArm")),
            FName(TEXT("LeftLeg")), FName(TEXT("RightLeg"))})
        {
            if (!TargetRig->GetRetargetChainByName(TargetChain)) continue;
            const FName SourceChain = Controller->GetSourceChain(TargetChain);
            TestTrue(*FString::Printf(TEXT("%s has a source mapping"), *TargetChain.ToString()),
                SourceChain != NAME_None);
            TestNotNull(*FString::Printf(TEXT("%s mapping exists in source IKR"),
                *TargetChain.ToString()), SourceRig->GetRetargetChainByName(SourceChain));
        }

        if (bReverse)
        {
            TestNull(TEXT("Reverse removes native pelvis motion"),
                Controller->GetFirstRetargetOpOfType<FIKRetargetPelvisMotionOp>());
            TestTrue(TEXT("Reverse suppresses native pelvis-height prompt"),
                Controller->GetAskedToFixRootHeightForMesh(Source));
            TestNull(TEXT("No MMD target waist on Manny"),
                Controller->GetFirstRetargetOpOfType<FMMDPmxVirtualWaistOp>());
            TestNull(TEXT("No MMD target helper follow on Manny"),
                Controller->GetFirstRetargetOpOfType<FMMDPmxRetargetLocalFollowOp>());
            TestEqual(TEXT("No PMX authoring IK target op on Manny"),
                Controller->GetIndexOfOpByName(TEXT("MMD Authoring IK Targets")), INDEX_NONE);
            TestEqual(TEXT("No legacy PMX Post IK pin op on Manny"),
                Controller->GetIndexOfOpByName(TEXT("MMD Post IK Targets")), INDEX_NONE);

            const int32 HipsIndex = Controller->GetIndexOfOpByName(TEXT("MMD Virtual Hips"));
            if (!TestTrue(TEXT("Reverse contains virtual hips"), HipsIndex != INDEX_NONE))
                return false;
            const FIKRetargetOpBase* HipsBase = Controller->GetRetargetOpByIndex(HipsIndex);
            if (!TestNotNull(TEXT("Virtual hips op"), HipsBase) ||
                !TestTrue(TEXT("Virtual hips uses dedicated op"),
                    HipsBase->GetType() == FMMDPmxVirtualHipsOp::StaticStruct())) return false;
            const auto* HipsOp = static_cast<const FMMDPmxVirtualHipsOp*>(HipsBase);
            TestTrue(TEXT("Virtual hips has PMX root"), HipsOp->Settings.SourceRoot != NAME_None);
            TestTrue(TEXT("Virtual hips has PMX body root"), HipsOp->Settings.SourceBodyRoot != NAME_None);
            TestTrue(TEXT("Virtual hips has upper branch"), HipsOp->Settings.SourceUpperBodyRoot != NAME_None);
            TestTrue(TEXT("Virtual hips has lower branch"), HipsOp->Settings.SourceLowerBodyRoot != NAME_None);
            TestEqual(TEXT("Virtual hips targets Manny root"), HipsOp->Settings.TargetRoot, FName(TEXT("root")));
            TestEqual(TEXT("Virtual hips targets Manny pelvis"), HipsOp->Settings.TargetPelvis, FName(TEXT("pelvis")));

            FIKRetargetFKChainsOp* FkOp =
                Controller->GetFirstRetargetOpOfType<FIKRetargetFKChainsOp>();
            if (!TestNotNull(TEXT("Reverse FK op"), FkOp)) return false;
            TestTrue(TEXT("Virtual hips runs before reverse FK"),
                HipsIndex < Controller->GetIndexOfRetargetOp(FkOp));
            const int32 FkIndex = Controller->GetIndexOfRetargetOp(FkOp);
            auto* FkController = Cast<UIKRetargetFKChainsController>(
                Controller->GetOpController(FkIndex));
            if (!TestNotNull(TEXT("Reverse FK controller"), FkController)) return false;
            for (const FRetargetFKChainSettings& Chain : FkController->GetSettings().ChainsToRetarget)
            {
                TestTrue(TEXT("Reverse FK preserves Manny translations"),
                    Chain.TranslationMode == EFKChainTranslationMode::None);
            }

            for (const TCHAR* Side : {TEXT("Left"), TEXT("Right")})
            {
                const FName Foot(*(FString(Side) + TEXT("Foot")));
                if (TargetRig->GetRetargetChainByName(Foot))
                {
                    TestEqual(TEXT("Reverse toe alias"), Controller->GetSourceChain(Foot),
                        FName(*(FString(Side) + TEXT("Toe"))));
                }
            }
        }
        else
        {
            TestNull(TEXT("Forward has no reverse virtual hips"),
                Controller->GetFirstRetargetOpOfType<FMMDPmxVirtualHipsOp>());
            TestNotNull(TEXT("Forward keeps MMD target waist"),
                Controller->GetFirstRetargetOpOfType<FMMDPmxVirtualWaistOp>());
            TestNotNull(TEXT("Forward generates source-authored MMD IK controls"),
                Controller->GetFirstRetargetOpOfType<FMMDPmxAuthoringIkTargetsOp>());
            if (const FMMDPmxAuthoringIkTargetsOp* Authoring =
                    Controller->GetFirstRetargetOpOfType<FMMDPmxAuthoringIkTargetsOp>())
            {
                TestFalse(TEXT("Forward knee prebend defaults off"),
                    Authoring->Settings.bEnableKneePrebend);
                for (const FMMDPmxAuthoringIkTargetBinding& Binding : Authoring->Settings.Targets)
                {
                    if (Binding.TargetChainName == TEXT("LeftLeg") ||
                        Binding.TargetChainName == TEXT("RightLeg"))
                    {
                        TestTrue(TEXT("Forward foot IK binds deform knee and foot"),
                            !Binding.TargetKnee.IsNone() && !Binding.TargetFoot.IsNone());
                    }
                }
            }
            TestEqual(TEXT("Forward does not feed PMX deform feet back into IK controls"),
                Controller->GetIndexOfOpByName(TEXT("MMD Post IK Targets")), INDEX_NONE);
            for (const TCHAR* Side : {TEXT("Left"), TEXT("Right")})
            {
                const FName Toe(*(FString(Side) + TEXT("Toe")));
                const FName Foot(*(FString(Side) + TEXT("Foot")));
                if (TargetRig->GetRetargetChainByName(Toe) &&
                    !SourceRig->GetRetargetChainByName(Toe))
                {
                    TestEqual(TEXT("Forward foot alias"), Controller->GetSourceChain(Toe), Foot);
                }
            }
        }

        FIKRetargetProcessor Processor;
        FRetargetInitParameters Init;
        Init.SourceSkeletalMesh = Source;
        Init.TargetSkeletalMesh = Target;
        Init.RetargeterAsset = RTG;
        Processor.Initialize(Init);
        if (!TestTrue(*FString::Printf(TEXT("%s initializes"), *Name), Processor.IsInitialized())) return false;
        if (!bReverse)
        {
            auto* PelvisOp = Controller->GetFirstRetargetOpOfType<FIKRetargetPelvisMotionOp>();
            auto* RootOp = Controller->GetFirstRetargetOpOfType<FIKRetargetRootMotionOp>();
            if (!TestNotNull(TEXT("Forward pelvis motion"), PelvisOp) ||
                !TestNotNull(TEXT("Forward root motion"), RootOp)) return false;
            TestTrue(TEXT("Forward displacement is independent of Center height"),
                PelvisOp->Settings.BlendToAbsoluteOffset.Equals(FVector::OneVector));

            const TArray<FTransform> Reference = Processor.GetSkeleton(
                ERetargetSourceOrTarget::Source).RetargetPoses.GetGlobalRetargetPose();
            const int32 SourcePelvis = Source->GetRefSkeleton().FindBoneIndex(TEXT("pelvis"));
            const int32 Body = Target->GetRefSkeleton().FindBoneIndex(PelvisOp->Settings.TargetPelvisBone.BoneName);
            const int32 Root = Target->GetRefSkeleton().FindBoneIndex(RootOp->Settings.TargetRoot.BoneName);
            if (!TestTrue(TEXT("Translation test pelvis exists"), Reference.IsValidIndex(SourcePelvis))) return false;
            TArray<FTransform> Input = Reference;
            FRetargetRunParameters Run;
            Run.SourceGlobalPose = &Input;
            Run.DeltaTime = 1.0f / 30.0f;
            const TArray<FTransform> Baseline = Processor.RunRetargeter(Run);
            if (!TestTrue(TEXT("Translation test target roots exist"),
                Baseline.IsValidIndex(Body) && Baseline.IsValidIndex(Root))) return false;

            // Cover both root-driven locomotion and pelvis-only animation with
            // a stationary root. Neither may disappear or be applied twice.
            for (bool bMoveWholeSource : {false, true})
            {
                for (const FVector Delta : {FVector(30, 0, 0), FVector(0, -20, 0),
                    FVector(0, 0, 10), FVector::ZeroVector})
                {
                    Input = Reference;
                    for (int32 Bone = 0; Bone < Input.Num(); ++Bone)
                    {
                        int32 Ancestor = Bone;
                        while (Ancestor != INDEX_NONE && Ancestor != SourcePelvis)
                            Ancestor = Source->GetRefSkeleton().GetParentIndex(Ancestor);
                        if (bMoveWholeSource || Ancestor == SourcePelvis) Input[Bone].AddToTranslation(Delta);
                    }
                    const TArray<FTransform> Output = Processor.RunRetargeter(Run);
                    if (!TestEqual(TEXT("Translation output bone count"), Output.Num(), Baseline.Num())) return false;
                    TestTrue(TEXT("Forward Center retains source delta without height scaling"),
                        (Output[Body].GetTranslation() - Baseline[Body].GetTranslation()).Equals(Delta, 0.01));
                    const FVector RootDelta = Output[Root].GetTranslation() - Baseline[Root].GetTranslation();
                    TestTrue(TEXT("Generated root retains horizontal locomotion"),
                        FMath::IsNearlyEqual(RootDelta.X, Delta.X, 0.01) &&
                        FMath::IsNearlyEqual(RootDelta.Y, Delta.Y, 0.01));
                }
            }

            // Authoring IK bindings originate from PMX bone order. Force toe
            // followers before foot bindings and require identical controller
            // positions, proving the result no longer depends on that order.
            if (FMMDPmxAuthoringIkTargetsOp* AuthoringOp =
                    Controller->GetFirstRetargetOpOfType<FMMDPmxAuthoringIkTargetsOp>())
            {
                const TArray<FMMDPmxAuthoringIkTargetBinding> SavedTargets =
                    AuthoringOp->Settings.Targets;
                TArray<FMMDPmxAuthoringIkTargetBinding> FollowerFirstTargets;
                FollowerFirstTargets.Reserve(SavedTargets.Num());
                for (const FMMDPmxAuthoringIkTargetBinding& Binding : SavedTargets)
                {
                    if (!Binding.AnchorTargetChainName.IsNone() &&
                        Binding.AnchorTargetChainName != Binding.TargetChainName)
                    {
                        FollowerFirstTargets.Add(Binding);
                    }
                }
                const int32 FollowerCount = FollowerFirstTargets.Num();
                for (const FMMDPmxAuthoringIkTargetBinding& Binding : SavedTargets)
                {
                    if (Binding.AnchorTargetChainName.IsNone() ||
                        Binding.AnchorTargetChainName == Binding.TargetChainName)
                    {
                        FollowerFirstTargets.Add(Binding);
                    }
                }

                if (FollowerCount > 0)
                {
                    Input = Reference;
                    AuthoringOp->Settings.Targets = FollowerFirstTargets;
                    FIKRetargetProcessor FollowerFirstProcessor;
                    FollowerFirstProcessor.Initialize(Init);
                    const bool bFollowerFirstInitialized =
                        FollowerFirstProcessor.IsInitialized();
                    TArray<FTransform> FollowerFirstOutput;
                    if (bFollowerFirstInitialized)
                    {
                        FollowerFirstOutput = FollowerFirstProcessor.RunRetargeter(Run);
                    }
                    AuthoringOp->Settings.Targets = SavedTargets;

                    if (!TestTrue(TEXT("Follower-first authoring IK initializes"),
                        bFollowerFirstInitialized))
                    {
                        return false;
                    }
                    if (!TestEqual(TEXT("Follower-first output bone count"),
                        FollowerFirstOutput.Num(), Baseline.Num()))
                    {
                        return false;
                    }
                    for (const FMMDPmxAuthoringIkTargetBinding& Binding : SavedTargets)
                    {
                        const int32 ControllerBone =
                            Target->GetRefSkeleton().FindBoneIndex(Binding.TargetController);
                        if (!TestTrue(*FString::Printf(
                                TEXT("Authoring controller %s exists"),
                                *Binding.TargetController.ToString()),
                            Baseline.IsValidIndex(ControllerBone) &&
                            FollowerFirstOutput.IsValidIndex(ControllerBone)))
                        {
                            return false;
                        }
                        const double PositionDelta = FVector::Distance(
                            Baseline[ControllerBone].GetTranslation(),
                            FollowerFirstOutput[ControllerBone].GetTranslation());
                        TestTrue(*FString::Printf(
                            TEXT("Authoring controller %s is binding-order invariant: %.8f cm"),
                            *Binding.TargetController.ToString(), PositionDelta),
                            PositionDelta <= 1.0e-4);
                    }
                }
            }
        }
        if (bReverse)
        {
            // A rigid turn of the source must produce the same rigid turn of
            // Manny's body. Exercise the complete stack (including IK), not
            // just Virtual Hips or a successful processor initialization.
            const TArray<FTransform> Reference = Processor.GetSkeleton(
                ERetargetSourceOrTarget::Source).RetargetPoses.GetGlobalRetargetPose();
            TArray<FTransform> Input = Reference;
            FRetargetRunParameters Run;
            Run.SourceGlobalPose = &Input;
            Run.DeltaTime = 1.0f / 30.0f;
            const TArray<FTransform> Baseline = Processor.RunRetargeter(Run);
            const int32 Pelvis = Target->GetRefSkeleton().FindBoneIndex(TEXT("pelvis"));
            if (!TestTrue(TEXT("Baseline pelvis exists"), Baseline.IsValidIndex(Pelvis))) return false;
            // PMX upper/lower body are siblings: rotating only LowerBody must
            // not rotate the chest through the synthesized Manny pelvis.
            const auto* HipsOp = Controller->GetFirstRetargetOpOfType<FMMDPmxVirtualHipsOp>();
            if (!TestNotNull(TEXT("Independent lower body hips adapter"), HipsOp)) return false;
            const int32 LowerBody = Source->GetRefSkeleton().FindBoneIndex(HipsOp->Settings.SourceLowerBodyRoot);
            if (!TestTrue(TEXT("Independent lower body source bone exists"), Reference.IsValidIndex(LowerBody))) return false;
            for (const FVector Axis : {FVector::XAxisVector, FVector::YAxisVector, FVector::ZAxisVector})
            {
                Input = Reference;
                const FQuat Turn(Axis, FMath::DegreesToRadians(35.0));
                const FVector Pivot = Reference[LowerBody].GetTranslation();
                for (int32 Bone = 0; Bone < Input.Num(); ++Bone)
                {
                    int32 Ancestor = Bone;
                    while (Ancestor != INDEX_NONE && Ancestor != LowerBody)
                        Ancestor = Source->GetRefSkeleton().GetParentIndex(Ancestor);
                    if (Ancestor != LowerBody) continue;
                    Input[Bone].SetTranslation(Pivot + Turn.RotateVector(Input[Bone].GetTranslation() - Pivot));
                    Input[Bone].SetRotation((Turn * Input[Bone].GetRotation()).GetNormalized());
                }
                const TArray<FTransform> Output = Processor.RunRetargeter(Run);
                for (const TCHAR* BoneName : {TEXT("spine_05"), TEXT("clavicle_l"), TEXT("hand_l")})
                {
                    const int32 Bone = Target->GetRefSkeleton().FindBoneIndex(BoneName);
                    if (!TestTrue(TEXT("Upper body sample exists"), Output.IsValidIndex(Bone))) return false;
                    const double Error = FMath::RadiansToDegrees(Output[Bone].GetRotation().AngularDistance(Baseline[Bone].GetRotation()));
                    TestTrue(*FString::Printf(TEXT("Independent lower body axis %s leaves %s rotation unchanged: %.3f degrees"), *Axis.ToString(), BoneName, Error), Error < 1.0);
                }
            }
            for (double Degrees : {90.0, 179.0, 180.0, -179.0, -90.0, 0.0})
            {
                const FQuat Turn(FVector::UpVector, FMath::DegreesToRadians(Degrees));
                Input = Reference;
                for (FTransform& Bone : Input)
                {
                    Bone.SetTranslation(Turn.RotateVector(Bone.GetTranslation()));
                    Bone.SetRotation((Turn * Bone.GetRotation()).GetNormalized());
                }
                const TArray<FTransform> Output = Processor.RunRetargeter(Run);
                if (!TestTrue(TEXT("Turn output pelvis exists"), Output.IsValidIndex(Pelvis))) return false;
                for (const TCHAR* BoneName : {TEXT("pelvis"), TEXT("clavicle_l"), TEXT("clavicle_r"),
                    TEXT("upperarm_l"), TEXT("upperarm_r"), TEXT("lowerarm_l"), TEXT("lowerarm_r"),
                    TEXT("hand_l"), TEXT("hand_r"), TEXT("foot_l"), TEXT("foot_r")})
                {
                    const int32 Bone = Target->GetRefSkeleton().FindBoneIndex(BoneName);
                    if (!TestTrue(TEXT("Turn sample bone exists"), Baseline.IsValidIndex(Bone) && Output.IsValidIndex(Bone))) return false;
                    // Compare relative to hips: authored reference pelvis
                    // offsets and root-motion extraction need not share origins.
                    const double PositionError = FVector::Distance(
                        Output[Bone].GetTranslation() - Output[Pelvis].GetTranslation(),
                        Turn.RotateVector(Baseline[Bone].GetTranslation() - Baseline[Pelvis].GetTranslation()));
                    const double RotationError = FMath::RadiansToDegrees(Output[Bone].GetRotation().AngularDistance(
                        (Turn * Baseline[Bone].GetRotation()).GetNormalized()));
                    TestTrue(*FString::Printf(TEXT("%s yaw %.0f position error %.3f cm"), BoneName, Degrees, PositionError), PositionError < 1.0);
                    TestTrue(*FString::Printf(TEXT("%s yaw %.0f rotation error %.3f degrees"), BoneName, Degrees, RotationError), RotationError < 2.0);
                }
            }
        }
    }
    return !HasAnyErrors();
}
#endif
