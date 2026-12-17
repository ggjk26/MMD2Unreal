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
#include "Retargeter/RetargetOps/FKChainsOp.h"
#include "Rig/IKRigDefinition.h"

namespace
{
int32 CountFingerChainBones(const UIKRigDefinition& Rig, const USkeletalMesh& Mesh, FName ChainName)
{
    const FBoneChain* Chain = Rig.GetRetargetChainByName(ChainName);
    if (!Chain)
    {
        return 0;
    }

    const FReferenceSkeleton& Skeleton = Mesh.GetRefSkeleton();
    const int32 StartIndex = Skeleton.FindBoneIndex(Chain->StartBone.BoneName);
    int32 BoneIndex = Skeleton.FindBoneIndex(Chain->EndBone.BoneName);
    if (StartIndex == INDEX_NONE || BoneIndex == INDEX_NONE)
    {
        return 0;
    }

    int32 Count = 1;
    while (BoneIndex != StartIndex)
    {
        BoneIndex = Skeleton.GetParentIndex(BoneIndex);
        if (BoneIndex == INDEX_NONE)
        {
            return 0;
        }
        ++Count;
    }
    return Count;
}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMMDFingerRetargetTest,
    "MMD2Unreal.Retarget.FingerSetup",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FMMDFingerRetargetTest::RunTest(const FString& Parameters)
{
    FString MeshPath;
    if (!FParse::Value(FCommandLine::Get(), TEXT("MMDRetargetMesh="), MeshPath))
    {
        AddError(TEXT("Supply -MMDRetargetMesh=/Game/.../Mesh.Mesh"));
        return false;
    }

    USkeletalMesh* PmxMesh = LoadObject<USkeletalMesh>(nullptr, *MeshPath);
    if (!TestNotNull(TEXT("PMX fixture"), PmxMesh))
    {
        return false;
    }

    TArray<FString> Warnings;
    if (!TestTrue(TEXT("Rebuild generated retarget assets"),
        MMDPmxIKRigFixup::RebuildGeneratedRetargetAssets(*PmxMesh, Warnings)))
    {
        for (const FString& Warning : Warnings)
        {
            AddError(Warning);
        }
        return false;
    }

    const FString RigPath =
        FPackageName::GetLongPackagePath(PmxMesh->GetOutermost()->GetName()) / TEXT("Rig");
    const FString RtgName = TEXT("RTG_") + PmxMesh->GetName() + TEXT("_ToManny");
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
    if (!TestNotNull(TEXT("PMX source IKR"), SourceRig) ||
        !TestNotNull(TEXT("Manny target IKR"), TargetRig) ||
        !TestNotNull(TEXT("PMX source mesh"), SourceMesh) ||
        !TestNotNull(TEXT("Manny target mesh"), TargetMesh))
    {
        return false;
    }

    FIKRetargetFKChainsOp* FkOp =
        Controller->GetFirstRetargetOpOfType<FIKRetargetFKChainsOp>();
    if (!TestNotNull(TEXT("Reverse FK op"), FkOp))
    {
        return false;
    }

    const int32 FkIndex = Controller->GetIndexOfRetargetOp(FkOp);
    UIKRetargetFKChainsController* FkController =
        FkIndex != INDEX_NONE
        ? Cast<UIKRetargetFKChainsController>(Controller->GetOpController(FkIndex))
        : nullptr;
    if (!TestNotNull(TEXT("Reverse FK controller"), FkController))
    {
        return false;
    }

    const FIKRetargetFKChainsOpSettings FkSettings = FkController->GetSettings();
    auto FindSettings = [&FkSettings](FName TargetChain) -> const FRetargetFKChainSettings*
    {
        for (const FRetargetFKChainSettings& Settings : FkSettings.ChainsToRetarget)
        {
            if (Settings.TargetChainName == TargetChain)
            {
                return &Settings;
            }
        }
        return nullptr;
    };

    int32 ValidatedFingerChains = 0;
    for (const FName FingerChain : {
        FName(TEXT("LeftThumb")), FName(TEXT("LeftIndex")),
        FName(TEXT("LeftMiddle")), FName(TEXT("LeftRing")), FName(TEXT("LeftPinky")),
        FName(TEXT("RightThumb")), FName(TEXT("RightIndex")),
        FName(TEXT("RightMiddle")), FName(TEXT("RightRing")), FName(TEXT("RightPinky"))})
    {
        if (!SourceRig->GetRetargetChainByName(FingerChain) ||
            !TargetRig->GetRetargetChainByName(FingerChain))
        {
            continue;
        }

        ++ValidatedFingerChains;
        TestEqual(*FString::Printf(TEXT("%s uses exact source chain"), *FingerChain.ToString()),
            Controller->GetSourceChain(FingerChain), FingerChain);

        const FRetargetFKChainSettings* Settings = FindSettings(FingerChain);
        if (!TestNotNull(*FString::Printf(TEXT("%s has FK settings"), *FingerChain.ToString()), Settings))
        {
            continue;
        }

        TestTrue(*FString::Printf(TEXT("%s FK is enabled"), *FingerChain.ToString()),
            Settings->EnableFK);
        TestTrue(*FString::Printf(TEXT("%s does not retarget translation"), *FingerChain.ToString()),
            Settings->TranslationMode == EFKChainTranslationMode::None);

        const int32 SourceBoneCount = CountFingerChainBones(*SourceRig, *SourceMesh, FingerChain);
        const int32 TargetBoneCount = CountFingerChainBones(*TargetRig, *TargetMesh, FingerChain);
        TestTrue(*FString::Printf(TEXT("%s source chain is valid"), *FingerChain.ToString()),
            SourceBoneCount > 0);
        TestTrue(*FString::Printf(TEXT("%s target chain is valid"), *FingerChain.ToString()),
            TargetBoneCount > 0);
        TestTrue(*FString::Printf(TEXT("%s chooses rotation mode by chain length"),
            *FingerChain.ToString()),
            Settings->RotationMode ==
                (SourceBoneCount == TargetBoneCount
                    ? EFKChainRotationMode::OneToOne
                    : EFKChainRotationMode::Interpolated));
    }

    TestTrue(TEXT("At least one PMX finger chain is available for validation"),
        ValidatedFingerChains > 0);

    for (const FName MetacarpalChain : {
        FName(TEXT("LeftIndexMetacarpal")), FName(TEXT("LeftMiddleMetacarpal")),
        FName(TEXT("LeftRingMetacarpal")), FName(TEXT("LeftPinkyMetacarpal")),
        FName(TEXT("RightIndexMetacarpal")), FName(TEXT("RightMiddleMetacarpal")),
        FName(TEXT("RightRingMetacarpal")), FName(TEXT("RightPinkyMetacarpal"))})
    {
        if (!TargetRig->GetRetargetChainByName(MetacarpalChain))
        {
            continue;
        }

        TestEqual(*FString::Printf(TEXT("%s intentionally has no PMX source chain"),
            *MetacarpalChain.ToString()),
            Controller->GetSourceChain(MetacarpalChain), NAME_None);

        if (const FRetargetFKChainSettings* Settings = FindSettings(MetacarpalChain))
        {
            TestFalse(*FString::Printf(TEXT("%s does not duplicate finger FK"),
                *MetacarpalChain.ToString()), Settings->EnableFK);
        }
    }

    return true;
}

#endif
