#if WITH_DEV_AUTOMATION_TESTS
#include "Misc/AutomationTest.h"
#include "UObject/Package.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Misc/PackageName.h"
#include "Engine/SkeletalMesh.h"
#include "Import/MMDMannequinRetargetSetup.h"
#include "PMX/MMDPmxArmRetargetOp.h"
#include "RetargetEditor/IKRetargeterController.h"
#include "Retargeter/IKRetargeter.h"
#include "Retargeter/IKRetargetProcessor.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMMDForwardArmRestTest, "MMD2Unreal.Retarget.ForwardArmRest",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FMMDForwardArmRestTest::RunTest(const FString&)
{
    FString MeshPath;
    if (!FParse::Value(FCommandLine::Get(), TEXT("MMDRetargetMesh="), MeshPath)) return false;
    USkeletalMesh* Mesh = LoadObject<USkeletalMesh>(nullptr, *MeshPath);
    if (!TestNotNull(TEXT("PMX fixture"), Mesh)) return false;
    const FString Name = TEXT("RTG_") + Mesh->GetName();
    const FString Path = FPackageName::GetLongPackagePath(Mesh->GetOutermost()->GetName()) / TEXT("Rig") / Name;
    UIKRetargeter* RTG = LoadObject<UIKRetargeter>(nullptr, *(Path + TEXT(".") + Name));
    if (!TestNotNull(TEXT("Forward RTG"), RTG) || !TestTrue(TEXT("Configure forward only"), MMDMannequinRetargetSetup::Configure(*RTG))) return false;
    auto* Controller = UIKRetargeterController::GetController(RTG);
    const auto* Configured = Controller->GetFirstRetargetOpOfType<FMMDPmxArmRetargetOp>();
    if (!TestNotNull(TEXT("Forward anatomical arm op"), Configured)) return false;
    const int32 ArmIndex = Controller->GetIndexOfOpByName(TEXT("MMD Anatomical Arms"));
    TestTrue(TEXT("Arm reconstruction follows auxiliary rebuild and precedes source-driven authoring IK targets"),
        ArmIndex > Controller->GetIndexOfOpByName(TEXT("MMD Auxiliary Bone Follow")) &&
        ArmIndex < Controller->GetIndexOfOpByName(TEXT("MMD Authoring IK Targets")));
    FIKRetargetProcessor Processor;
    FRetargetInitParameters Init;
    Init.SourceSkeletalMesh = Controller->GetPreviewMesh(ERetargetSourceOrTarget::Source);
    Init.TargetSkeletalMesh = Mesh;
    Init.RetargeterAsset = RTG;
    Processor.Initialize(Init);
    if (!TestTrue(TEXT("Forward processor initializes"), Processor.IsInitialized())) return false;
    const auto& Source = Processor.GetSkeleton(ERetargetSourceOrTarget::Source);
    const auto& Target = Processor.GetTargetSkeleton();
    const TArray<FTransform> Reference = Target.RetargetPoses.GetGlobalRetargetPose();
    const TArray<FTransform> SourcePose = Source.RetargetPoses.GetGlobalRetargetPose();
    TArray<FTransform> Output = Reference;
    // Seed the exact failure mode: an interpolated rotation on a twist driver.
    int32 Poisoned = 0;
    for (const TCHAR* NameToPoison : {TEXT("左腕捩"), TEXT("右腕捩"), TEXT("左手捩"), TEXT("右手捩")})
    {
        const int32 Bone = Target.FindBoneIndexByName(FName(NameToPoison));
        if (Bone == INDEX_NONE) continue;
        FTransform Bad = Output[Bone];
        Bad.SetRotation((FQuat(FVector::UpVector, 0.8) * Bad.GetRotation()).GetNormalized());
        Target.SetGlobalTransformAndUpdateChildren(Bone, Bad, Output);
        ++Poisoned;
    }
    FMMDPmxArmRetargetOp Op;
    Op.Settings = Configured->Settings;
    FIKRigLogger Log;
    if (!TestTrue(TEXT("Arm adapter initializes"), Op.Initialize(Processor, Source, Target, nullptr, Log))) return false;
    Op.Run(Processor, 1.0 / 30.0, SourcePose, Output);
    TestTrue(TEXT("Fixture exercises actual twist drivers"), Poisoned > 0);
    // Arm and helper reference transforms must be recovered, and no torso or
    // lower-body bone may change. Fingers preserve their incoming local pose.
    for (int32 Bone = 0; Bone < Output.Num(); ++Bone)
    {
        TestTrue(*FString::Printf(TEXT("Reference reconstruction: %s"), *Target.BoneNames[Bone].ToString()),
            Output[Bone].Equals(Reference[Bone], 0.001));
    }
    if (!TestEqual(TEXT("Palm calibration has four source landmarks"), Op.Settings.SourcePalmBones.Num(), 4) ||
        !TestEqual(TEXT("Palm calibration has four target landmarks"), Op.Settings.TargetPalmBones.Num(), 4)) return false;
    double SourceWidth = 0.0, TargetWidth = 0.0;
    for (int32 Side = 0; Side < 2; ++Side)
    {
        const int32 SI = Source.FindBoneIndexByName(Op.Settings.SourcePalmBones[Side * 2]);
        const int32 SP = Source.FindBoneIndexByName(Op.Settings.SourcePalmBones[Side * 2 + 1]);
        const int32 TI = Target.FindBoneIndexByName(Op.Settings.TargetPalmBones[Side * 2]);
        const int32 TP = Target.FindBoneIndexByName(Op.Settings.TargetPalmBones[Side * 2 + 1]);
        if (!TestTrue(TEXT("Palm landmarks resolve"), SI != INDEX_NONE && SP != INDEX_NONE && TI != INDEX_NONE && TP != INDEX_NONE)) return false;
        SourceWidth += FVector::Distance(SourcePose[SI].GetLocation(), SourcePose[SP].GetLocation()) * 0.5;
        TargetWidth += FVector::Distance(Reference[TI].GetLocation(), Reference[TP].GetLocation()) * 0.5;
    }
    const int32 SL = Source.FindBoneIndexByName(Op.Settings.SourceBones[3]);
    const int32 SR = Source.FindBoneIndexByName(Op.Settings.SourceBones[6]);
    const int32 TL = Target.FindBoneIndexByName(Op.Settings.TargetBones[3]);
    const int32 TR = Target.FindBoneIndexByName(Op.Settings.TargetBones[6]);
    TArray<FTransform> CloseHands = SourcePose;
    const FVector Middle = (SourcePose[SL].GetLocation() + SourcePose[SR].GetLocation()) * 0.5;
    const FVector Across = (SourcePose[SL].GetLocation() - SourcePose[SR].GetLocation()).GetSafeNormal();
    CloseHands[SL].SetTranslation(Middle + Across * SourceWidth * 0.25);
    CloseHands[SR].SetTranslation(Middle - Across * SourceWidth * 0.25);
    Output = Reference;
    Op.Run(Processor, 1.0 / 30.0, CloseHands, Output);
    const double Gap = FVector::Distance(Output[TL].GetLocation(), Output[TR].GetLocation());
    TestTrue(*FString::Printf(TEXT("Close wrist gap follows palm width: %.3f expected %.3f cm"), Gap, TargetWidth * 0.5),
        FMath::IsNearlyEqual(Gap, TargetWidth * 0.5, 0.1));
    return !HasAnyErrors();
}
#endif
