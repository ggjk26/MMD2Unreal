#include "Import/MMDPmxIKRigFixup.h"
#include "AssetRegistry/AssetData.h"

#include "AssetRegistry/AssetRegistryModule.h"
#include "Engine/SkeletalMesh.h"
#include "Import/MMDImportData.h"
#include "Import/MMDPmxRetargetSkeleton.h"
#include "Import/MMDMannequinRetargetSetup.h"
#include "Misc/PackageName.h"
#include "RetargetEditor/IKRetargeterController.h"
#include "Retargeter/IKRetargeter.h"
#include "Retargeter/RetargetOps/CurveRemapOp.h"
#include "Rig/IKRigDefinition.h"
#include "Rig/Solvers/IKRigFullBodyIK.h"
#include "RigEditor/IKRigController.h"
#include "Semantic/MMDBoneSemanticRegistry.h"
#include "UObject/Package.h"
#include "UObject/UObjectGlobals.h"

namespace
{
FName FindImportedSemanticExactRole(const UMMDPmxImportData& ImportData,
    EMMDBoneSemantic Semantic, EMMDSide Side, EMMDBoneRole Role)
{
    for (const FMMDImportedBone& Bone : ImportData.Bones)
    {
        const FMMDBoneSemanticInfo& Info = Bone.SemanticMapping.Semantic;
        if (Info.Semantic == Semantic && Info.Side == Side && Info.Role == Role &&
            Bone.AssetName != NAME_None)
        {
            return Bone.AssetName;
        }
    }
    return NAME_None;
}

FName FindImportedSemantic(const UMMDPmxImportData& ImportData,
    EMMDBoneSemantic Semantic, EMMDSide Side = EMMDSide::Center,
    EMMDBoneRole PreferredRole = EMMDBoneRole::Deform)
{
    if (const FName Preferred = FindImportedSemanticExactRole(
        ImportData, Semantic, Side, PreferredRole); Preferred != NAME_None)
    {
        return Preferred;
    }

    for (const FMMDImportedBone& Bone : ImportData.Bones)
    {
        const FMMDBoneSemanticInfo& Info = Bone.SemanticMapping.Semantic;
        if (Info.Semantic == Semantic && Info.Side == Side && Bone.AssetName != NAME_None)
        {
            return Bone.AssetName;
        }
    }
    return NAME_None;
}

FName FindImportedFinger(const UMMDPmxImportData& ImportData, EMMDSide Side,
    EMMDFinger Finger, bool bLast)
{
    const FMMDImportedBone* Best = nullptr;
    int32 BestSegment = bLast ? MIN_int32 : MAX_int32;
    for (const FMMDImportedBone& Bone : ImportData.Bones)
    {
        const FMMDBoneSemanticInfo& Info = Bone.SemanticMapping.Semantic;
        // Existing import metadata can predate fingertip/metacarpal classification.
        const FMMDBoneSemanticMapping CurrentNameMapping =
            MMD::FMMDBoneSemanticRegistry::ResolveJapaneseName(Bone.AssetName.ToString());
        if (Info.Semantic != EMMDBoneSemantic::Finger || Info.Side != Side ||
            Info.Role != EMMDBoneRole::Deform || Info.Finger != Finger ||
            Bone.AssetName == NAME_None ||
            (CurrentNameMapping.Semantic.Semantic == EMMDBoneSemantic::Finger &&
             CurrentNameMapping.Semantic.Role != EMMDBoneRole::Deform))
        {
            continue;
        }

        if (!Best || (bLast ? Info.SegmentIndex > BestSegment : Info.SegmentIndex < BestSegment))
        {
            Best = &Bone;
            BestSegment = Info.SegmentIndex;
        }
    }
    return Best ? Best->AssetName : NAME_None;
}

bool IsDescendantOrSelf(const FReferenceSkeleton& Skeleton, FName Ancestor, FName Descendant)
{
    const int32 AncestorIndex = Skeleton.FindBoneIndex(Ancestor);
    int32 CurrentIndex = Skeleton.FindBoneIndex(Descendant);
    if (AncestorIndex == INDEX_NONE || CurrentIndex == INDEX_NONE)
    {
        return false;
    }

    while (CurrentIndex != INDEX_NONE)
    {
        if (CurrentIndex == AncestorIndex)
        {
            return true;
        }
        CurrentIndex = Skeleton.GetParentIndex(CurrentIndex);
    }
    return false;
}

void ExcludeIntermediateBones(UIKRigController& Controller,
    const FReferenceSkeleton& Skeleton, FName Start, FName End)
{
    const int32 StartIndex = Skeleton.FindBoneIndex(Start);
    int32 CurrentIndex = Skeleton.FindBoneIndex(End);
    if (StartIndex == INDEX_NONE || CurrentIndex == INDEX_NONE ||
        !IsDescendantOrSelf(Skeleton, Start, End))
    {
        return;
    }

    CurrentIndex = Skeleton.GetParentIndex(CurrentIndex);
    while (CurrentIndex != INDEX_NONE && CurrentIndex != StartIndex)
    {
        Controller.SetBoneExcluded(Skeleton.GetBoneName(CurrentIndex), true);
        CurrentIndex = Skeleton.GetParentIndex(CurrentIndex);
    }
}

FName FindCommonAncestor(const FReferenceSkeleton& Skeleton, FName Seed,
    const TArray<FName>& Descendants)
{
    int32 CandidateIndex = Skeleton.FindBoneIndex(Seed);
    if (CandidateIndex == INDEX_NONE)
    {
        return Skeleton.GetNum() > 0 ? Skeleton.GetBoneName(0) : NAME_None;
    }

    for (const FName Descendant : Descendants)
    {
        if (Descendant == NAME_None || Skeleton.FindBoneIndex(Descendant) == INDEX_NONE)
        {
            continue;
        }

        while (CandidateIndex != INDEX_NONE &&
            !IsDescendantOrSelf(Skeleton, Skeleton.GetBoneName(CandidateIndex), Descendant))
        {
            CandidateIndex = Skeleton.GetParentIndex(CandidateIndex);
        }
        if (CandidateIndex == INDEX_NONE)
        {
            return Skeleton.GetNum() > 0 ? Skeleton.GetBoneName(0) : NAME_None;
        }
    }

    return Skeleton.GetBoneName(CandidateIndex);
}

void ResetIKRig(UIKRigDefinition& Rig, UIKRigController& Controller)
{
    for (int32 SolverIndex = Controller.GetNumSolvers() - 1; SolverIndex >= 0; --SolverIndex)
    {
        Controller.RemoveSolver(SolverIndex);
    }

    TArray<FName> GoalNames;
    for (const UIKRigEffectorGoal* Goal : Rig.GetGoalArray())
    {
        if (Goal)
        {
            GoalNames.Add(Goal->GoalName);
        }
    }
    for (const FName GoalName : GoalNames)
    {
        Controller.RemoveGoal(GoalName);
    }

    TArray<FName> ChainNames;
    for (const FBoneChain& Chain : Controller.GetRetargetChains())
    {
        ChainNames.Add(Chain.ChainName);
    }
    for (const FName ChainName : ChainNames)
    {
        Controller.RemoveRetargetChain(ChainName);
    }
}

bool AddChain(UIKRigController& Controller, const FReferenceSkeleton& Skeleton,
    FName ChainName, FName Start, FName End, TArray<FString>& Warnings)
{
    if (Start == NAME_None || End == NAME_None)
    {
        return false;
    }
    if (!IsDescendantOrSelf(Skeleton, Start, End))
    {
        Warnings.Add(FString::Printf(
            TEXT("Retarget chain '%s' skipped because '%s' is not below '%s'."),
            *ChainName.ToString(), *End.ToString(), *Start.ToString()));
        return false;
    }
    if (Controller.AddRetargetChain(ChainName, Start, End, NAME_None) == NAME_None)
    {
        Warnings.Add(FString::Printf(
            TEXT("Unable to create retarget chain '%s' (%s -> %s)."),
            *ChainName.ToString(), *Start.ToString(), *End.ToString()));
        return false;
    }
    return true;
}

UIKRigDefinition* LoadOrCreateIKRig(const FString& RigPath, const FString& AssetName,
    bool& bOutCreated)
{
    bOutCreated = false;
    const FString ObjectPath = RigPath / AssetName + TEXT(".") + AssetName;
    if (UIKRigDefinition* Existing = LoadObject<UIKRigDefinition>(
        nullptr, *ObjectPath, nullptr, LOAD_NoWarn))
    {
        return Existing;
    }

    UPackage* Package = CreatePackage(*(RigPath / AssetName));
    if (!Package)
    {
        return nullptr;
    }

    UIKRigDefinition* Rig = NewObject<UIKRigDefinition>(
        Package, *AssetName, RF_Public | RF_Standalone);
    if (Rig)
    {
        FAssetRegistryModule::AssetCreated(Rig);
        bOutCreated = true;
    }
    return Rig;
}

UIKRetargeter* LoadOrCreateRetargeter(const FString& RigPath, const FString& AssetName,
    bool& bOutCreated)
{
    bOutCreated = false;
    const FString ObjectPath = RigPath / AssetName + TEXT(".") + AssetName;
    if (UIKRetargeter* Existing = LoadObject<UIKRetargeter>(
        nullptr, *ObjectPath, nullptr, LOAD_NoWarn))
    {
        return Existing;
    }

    UPackage* Package = CreatePackage(*(RigPath / AssetName));
    if (!Package)
    {
        return nullptr;
    }

    UIKRetargeter* Retargeter = NewObject<UIKRetargeter>(
        Package, *AssetName, RF_Public | RF_Standalone);
    if (Retargeter)
    {
        FAssetRegistryModule::AssetCreated(Retargeter);
        bOutCreated = true;
    }
    return Retargeter;
}

bool AddGoal(UIKRigController& Controller, int32 SolverIndex,
    FName GoalName, FName BoneName, FName ChainName)
{
    if (BoneName == NAME_None || SolverIndex == INDEX_NONE)
    {
        return false;
    }

    const FName AddedGoal = Controller.AddNewGoal(GoalName, BoneName);
    if (AddedGoal == NAME_None)
    {
        return false;
    }

    Controller.ConnectGoalToSolver(AddedGoal, SolverIndex);
    if (ChainName != NAME_None)
    {
        Controller.SetRetargetChainGoal(ChainName, AddedGoal);
    }
    return true;
}

void SetAllGoalPullChainAlphaZero(FIKRigFullBodyIKSolver& Solver)
{
    for (FIKRigFBIKGoalSettings& GoalSettings : Solver.AllGoalSettings)
    {
        GoalSettings.PullChainAlpha = 0.0f;
    }
}

void ConfigurePmxBoneSettings(UIKRigController& Controller, int32 SolverIndex,
    FName RetargetRoot, FName LeftShoulder, FName RightShoulder,
    FName LeftKnee, FName RightKnee, FName LeftFoot, FName RightFoot)
{
    UIKRigFBIKController* FBIK = Cast<UIKRigFBIKController>(
        Controller.GetSolverController(SolverIndex));
    FIKRigSolverBase* Solver = Controller.GetSolverAtIndex(SolverIndex);
    if (!FBIK || !Solver)
    {
        return;
    }

    auto SetStiffness = [&](FName BoneName, float Stiffness)
    {
        if (BoneName == NAME_None) return;
        Solver->AddSettingsToBone(BoneName);
        FIKRigFBIKBoneSettings Settings = FBIK->GetBoneSettings(BoneName);
        Settings.RotationStiffness = Stiffness;
        FBIK->SetBoneSettings(BoneName, Settings);
    };

    auto SetKnee = [&](FName BoneName)
    {
        if (BoneName == NAME_None) return;
        Solver->AddSettingsToBone(BoneName);
        FIKRigFBIKBoneSettings Settings = FBIK->GetBoneSettings(BoneName);
        Settings.RotationStiffness = 0.5f;
        Settings.bUsePreferredAngles = true;
        Settings.PreferredAngles = FVector(-45.0, 0.0, 0.0);
        Settings.Y = EPBIKLimitType::Locked;
        Settings.Z = EPBIKLimitType::Locked;
        FBIK->SetBoneSettings(BoneName, Settings);
    };

    SetStiffness(RetargetRoot, 1.0f);
    SetStiffness(LeftShoulder, 0.95f);
    SetStiffness(RightShoulder, 0.95f);
    SetKnee(LeftKnee);
    SetKnee(RightKnee);
    SetStiffness(LeftFoot, 0.85f);
    SetStiffness(RightFoot, 0.85f);
}

bool RebuildPmxRig(UIKRigDefinition& Rig, USkeletalMesh& Mesh,
    const UMMDPmxImportData& ImportData, TArray<FString>& Warnings)
{
    UIKRigController* Controller = UIKRigController::GetController(&Rig);
    if (!Controller)
    {
        Warnings.Add(TEXT("Unable to obtain the UE5.8 IK Rig controller for the generated PMX rig."));
        return false;
    }

    const FName RetargetRoot = MMDPmxRetargetSkeleton::FindSharedBodyRoot(
        ImportData, Mesh.GetRefSkeleton());
    if (RetargetRoot == NAME_None)
    {
        Warnings.Add(TEXT("PMX retarget generation requires a Center, Groove or Pelvis ancestor shared by Spine and both UpperLeg deform bones. Existing retarget assets were not rebuilt; check the PMX hierarchy and semantic metadata."));
        return false;
    }

    Rig.Modify();
    if (!Controller->SetSkeletalMesh(&Mesh))
    {
        Warnings.Add(TEXT("Unable to assign the imported PMX skeletal mesh to the generated IK Rig."));
        return false;
    }
    ResetIKRig(Rig, *Controller);

    const FReferenceSkeleton& Skeleton = Mesh.GetRefSkeleton();
    for (int32 BoneIndex = 0; BoneIndex < Skeleton.GetNum(); ++BoneIndex)
    {
        const FName BoneName = Skeleton.GetBoneName(BoneIndex);
        bool bExclude = BoneName.ToString().Contains(TEXT("捩"));
        for (const FMMDImportedBone& ImportedBone : ImportData.Bones)
        {
            if (ImportedBone.AssetName == BoneName &&
                ImportedBone.SemanticMapping.Semantic.Role == EMMDBoneRole::Twist)
            {
                bExclude = true;
                break;
            }
        }
        Controller->SetBoneExcluded(BoneName, bExclude);
    }

    FName RootMotionBone = FindImportedSemantic(ImportData, EMMDBoneSemantic::Root);
    if (RootMotionBone == NAME_None)
    {
        RootMotionBone = FindImportedSemantic(ImportData, EMMDBoneSemantic::Center);
    }
    if (RootMotionBone == NAME_None)
    {
        RootMotionBone = FindImportedSemantic(ImportData, EMMDBoneSemantic::Groove);
    }
    if (RootMotionBone == NAME_None)
    {
        RootMotionBone = RetargetRoot;
    }

    if (RetargetRoot != NAME_None)
    {
        Controller->SetRetargetRoot(RetargetRoot);
    }
    if (RootMotionBone != NAME_None)
    {
        // UE5.8 stores the root-motion bone independently from retarget chains.
        // Do not create a zero-length Root chain: the chain normalizer rejects
        // root->root pairs as "chain too short" and can make the RTG fall back
        // to the reference pose. Root Motion owns 全ての親 directly instead.
        Controller->SetRootMotionBone(RootMotionBone);
    }

    const FName SpineStart = FindImportedSemantic(ImportData, EMMDBoneSemantic::Spine);
    FName SpineEnd = FindImportedSemantic(ImportData, EMMDBoneSemantic::UpperChest);
    if (SpineEnd == NAME_None)
    {
        SpineEnd = FindImportedSemantic(ImportData, EMMDBoneSemantic::Chest);
    }
    if (SpineEnd == NAME_None)
    {
        SpineEnd = SpineStart;
    }
    AddChain(*Controller, Skeleton, TEXT("Spine"), SpineStart, SpineEnd, Warnings);

    const FName Neck = FindImportedSemantic(ImportData, EMMDBoneSemantic::Neck);
    const FName Head = FindImportedSemantic(ImportData, EMMDBoneSemantic::Head);
    AddChain(*Controller, Skeleton, TEXT("Neck"), Neck, Neck, Warnings);
    AddChain(*Controller, Skeleton, TEXT("Head"), Head, Head, Warnings);

    struct FSideData
    {
        EMMDSide Side;
        const TCHAR* Prefix;
    };
    const FSideData Sides[] = {
        {EMMDSide::Left, TEXT("Left")},
        {EMMDSide::Right, TEXT("Right")}
    };

    FName LeftHand = NAME_None;
    FName RightHand = NAME_None;
    FName LeftFoot = NAME_None;
    FName RightFoot = NAME_None;
    FName LeftShoulder = NAME_None;
    FName RightShoulder = NAME_None;
    FName LeftKnee = NAME_None;
    FName RightKnee = NAME_None;

    for (const FSideData& SideData : Sides)
    {
        const FName Shoulder = FindImportedSemantic(
            ImportData, EMMDBoneSemantic::Shoulder, SideData.Side);
        AddChain(*Controller, Skeleton,
            FName(*(FString(SideData.Prefix) + TEXT("Clavicle"))),
            Shoulder, Shoulder, Warnings);

        const FName UpperArm = FindImportedSemanticExactRole(
            ImportData, EMMDBoneSemantic::UpperArm, SideData.Side, EMMDBoneRole::Deform);
        const FName LowerArm = FindImportedSemanticExactRole(
            ImportData, EMMDBoneSemantic::LowerArm, SideData.Side, EMMDBoneRole::Deform);
        const FName Hand = FindImportedSemanticExactRole(
            ImportData, EMMDBoneSemantic::Hand, SideData.Side, EMMDBoneRole::Deform);
        // PMX arms often insert twist/helper bones between the three anatomical
        // joints. Exclusion only affects the IK solver, not FK chain length.
        ExcludeIntermediateBones(*Controller, Skeleton, UpperArm, LowerArm);
        ExcludeIntermediateBones(*Controller, Skeleton, LowerArm, Hand);
        AddChain(*Controller, Skeleton,
            FName(*(FString(SideData.Prefix) + TEXT("Arm"))),
            UpperArm, Hand, Warnings);

        const FName UpperLeg = FindImportedSemanticExactRole(
            ImportData, EMMDBoneSemantic::UpperLeg, SideData.Side, EMMDBoneRole::Deform);
        const FName Foot = FindImportedSemanticExactRole(
            ImportData, EMMDBoneSemantic::Foot, SideData.Side, EMMDBoneRole::Deform);
        AddChain(*Controller, Skeleton,
            FName(*(FString(SideData.Prefix) + TEXT("Leg"))),
            UpperLeg, Foot, Warnings);

        const FName Toe = FindImportedSemanticExactRole(
            ImportData, EMMDBoneSemantic::Toe, SideData.Side, EMMDBoneRole::Deform);
        AddChain(*Controller, Skeleton,
            FName(*(FString(SideData.Prefix) + TEXT("Toe"))),
            Toe, Toe, Warnings);

        struct FFingerData
        {
            EMMDFinger Finger;
            const TCHAR* Name;
        };
        const FFingerData Fingers[] = {
            {EMMDFinger::Thumb, TEXT("Thumb")},
            {EMMDFinger::Index, TEXT("Index")},
            {EMMDFinger::Middle, TEXT("Middle")},
            {EMMDFinger::Ring, TEXT("Ring")},
            {EMMDFinger::Pinky, TEXT("Pinky")}
        };
        for (const FFingerData& FingerData : Fingers)
        {
            const FName Start = FindImportedFinger(
                ImportData, SideData.Side, FingerData.Finger, false);
            const FName End = FindImportedFinger(
                ImportData, SideData.Side, FingerData.Finger, true);
            AddChain(*Controller, Skeleton,
                FName(*(FString(SideData.Prefix) + FingerData.Name)),
                Start, End, Warnings);
        }

        if (SideData.Side == EMMDSide::Left)
        {
            LeftHand = Hand;
            LeftFoot = Foot;
            LeftShoulder = Shoulder;
            LeftKnee = FindImportedSemanticExactRole(
                ImportData, EMMDBoneSemantic::LowerLeg, EMMDSide::Left, EMMDBoneRole::Deform);
        }
        else
        {
            RightHand = Hand;
            RightFoot = Foot;
            RightShoulder = Shoulder;
            RightKnee = FindImportedSemanticExactRole(
                ImportData, EMMDBoneSemantic::LowerLeg, EMMDSide::Right, EMMDBoneRole::Deform);
        }
    }

    const int32 SolverIndex = Controller->AddSolver(FIKRigFullBodyIKSolver::StaticStruct());
    FIKRigFullBodyIKSolver* Solver = SolverIndex != INDEX_NONE
        ? Controller->GetSolverStructAtIndex(SolverIndex)->GetMutablePtr<FIKRigFullBodyIKSolver>()
        : nullptr;
    if (!Solver)
    {
        Warnings.Add(TEXT("Unable to create the PMX Full Body IK solver."));
        return false;
    }

    Solver->Settings.RootBehavior = EPBIKRootBehavior::PinToInput;
    Solver->Settings.GlobalPullChainAlpha = 0.0f;
    const FName SolverRoot = FindCommonAncestor(
        Skeleton,
        RetargetRoot != NAME_None ? RetargetRoot : RootMotionBone,
        {LeftHand, RightHand, LeftFoot, RightFoot});
    if (SolverRoot != NAME_None)
    {
        Controller->SetStartBone(SolverRoot, SolverIndex);
    }

    AddGoal(*Controller, SolverIndex, TEXT("LeftHandIK"), LeftHand, TEXT("LeftArm"));
    AddGoal(*Controller, SolverIndex, TEXT("RightHandIK"), RightHand, TEXT("RightArm"));
    AddGoal(*Controller, SolverIndex, TEXT("LeftFootIK"), LeftFoot, TEXT("LeftLeg"));
    AddGoal(*Controller, SolverIndex, TEXT("RightFootIK"), RightFoot, TEXT("RightLeg"));
    SetAllGoalPullChainAlphaZero(*Solver);

    ConfigurePmxBoneSettings(
        *Controller, SolverIndex, RetargetRoot,
        LeftShoulder, RightShoulder,
        LeftKnee, RightKnee, LeftFoot, RightFoot);
    Controller->ResetInitialGoalTransforms();
    Rig.MarkPackageDirty();
    return true;
}

bool AddMannyChain(UIKRigController& Controller, const FReferenceSkeleton& Skeleton,
    const TCHAR* Chain, const TCHAR* Start, const TCHAR* End)
{
    const FName StartName(Start);
    const FName EndName(End);
    if (Skeleton.FindBoneIndex(StartName) == INDEX_NONE ||
        Skeleton.FindBoneIndex(EndName) == INDEX_NONE ||
        !IsDescendantOrSelf(Skeleton, StartName, EndName))
    {
        return false;
    }
    return Controller.AddRetargetChain(FName(Chain), StartName, EndName, NAME_None) != NAME_None;
}

bool RebuildMannyRig(UIKRigDefinition& Rig, USkeletalMesh& Mesh)
{
    UIKRigController* Controller = UIKRigController::GetController(&Rig);
    if (!Controller || !Controller->SetSkeletalMesh(&Mesh))
    {
        return false;
    }

    Rig.Modify();
    ResetIKRig(Rig, *Controller);
    const FReferenceSkeleton& Skeleton = Mesh.GetRefSkeleton();
    if (Skeleton.GetNum() == 0)
    {
        return false;
    }

    const FName Root = Skeleton.GetBoneName(0);
    Controller->SetRootMotionBone(Root);
    Controller->SetRetargetRoot(TEXT("pelvis"));
    // Root motion is characterized independently in UE5.8; do not add a
    // zero-length Root chain to the generated fallback Manny IKR.
    AddMannyChain(*Controller, Skeleton, TEXT("Spine"), TEXT("spine_01"), TEXT("spine_05"));
    AddMannyChain(*Controller, Skeleton, TEXT("Neck"), TEXT("neck_01"), TEXT("neck_02"));
    AddMannyChain(*Controller, Skeleton, TEXT("Head"), TEXT("head"), TEXT("head"));
    AddMannyChain(*Controller, Skeleton, TEXT("LeftClavicle"), TEXT("clavicle_l"), TEXT("clavicle_l"));
    AddMannyChain(*Controller, Skeleton, TEXT("LeftArm"), TEXT("upperarm_l"), TEXT("hand_l"));
    AddMannyChain(*Controller, Skeleton, TEXT("RightClavicle"), TEXT("clavicle_r"), TEXT("clavicle_r"));
    AddMannyChain(*Controller, Skeleton, TEXT("RightArm"), TEXT("upperarm_r"), TEXT("hand_r"));
    AddMannyChain(*Controller, Skeleton, TEXT("LeftLeg"), TEXT("thigh_l"), TEXT("foot_l"));
    AddMannyChain(*Controller, Skeleton, TEXT("RightLeg"), TEXT("thigh_r"), TEXT("foot_r"));
    AddMannyChain(*Controller, Skeleton, TEXT("LeftToe"), TEXT("ball_l"), TEXT("ball_l"));
    AddMannyChain(*Controller, Skeleton, TEXT("RightToe"), TEXT("ball_r"), TEXT("ball_r"));

    struct FMannyFingerChain
    {
        const TCHAR* Chain;
        const TCHAR* Start;
        const TCHAR* End;
    };
    const FMannyFingerChain FingerChains[] = {
        {TEXT("LeftIndexMetacarpal"), TEXT("index_metacarpal_l"), TEXT("index_metacarpal_l")},
        {TEXT("LeftIndex"), TEXT("index_01_l"), TEXT("index_03_l")},
        {TEXT("LeftMiddleMetacarpal"), TEXT("middle_metacarpal_l"), TEXT("middle_metacarpal_l")},
        {TEXT("LeftMiddle"), TEXT("middle_01_l"), TEXT("middle_03_l")},
        {TEXT("LeftThumb"), TEXT("thumb_01_l"), TEXT("thumb_03_l")},
        {TEXT("LeftPinkyMetacarpal"), TEXT("pinky_metacarpal_l"), TEXT("pinky_metacarpal_l")},
        {TEXT("LeftPinky"), TEXT("pinky_01_l"), TEXT("pinky_03_l")},
        {TEXT("LeftRingMetacarpal"), TEXT("ring_metacarpal_l"), TEXT("ring_metacarpal_l")},
        {TEXT("LeftRing"), TEXT("ring_01_l"), TEXT("ring_03_l")},
        {TEXT("RightIndexMetacarpal"), TEXT("index_metacarpal_r"), TEXT("index_metacarpal_r")},
        {TEXT("RightIndex"), TEXT("index_01_r"), TEXT("index_03_r")},
        {TEXT("RightMiddleMetacarpal"), TEXT("middle_metacarpal_r"), TEXT("middle_metacarpal_r")},
        {TEXT("RightMiddle"), TEXT("middle_01_r"), TEXT("middle_03_r")},
        {TEXT("RightThumb"), TEXT("thumb_01_r"), TEXT("thumb_03_r")},
        {TEXT("RightPinkyMetacarpal"), TEXT("pinky_metacarpal_r"), TEXT("pinky_metacarpal_r")},
        {TEXT("RightPinky"), TEXT("pinky_01_r"), TEXT("pinky_03_r")},
        {TEXT("RightRingMetacarpal"), TEXT("ring_metacarpal_r"), TEXT("ring_metacarpal_r")},
        {TEXT("RightRing"), TEXT("ring_01_r"), TEXT("ring_03_r")}
    };
    for (const FMannyFingerChain& Chain : FingerChains)
    {
        AddMannyChain(*Controller, Skeleton, Chain.Chain, Chain.Start, Chain.End);
    }

    const int32 SolverIndex = Controller->AddSolver(FIKRigFullBodyIKSolver::StaticStruct());
    FIKRigFullBodyIKSolver* Solver = SolverIndex != INDEX_NONE
        ? Controller->GetSolverStructAtIndex(SolverIndex)->GetMutablePtr<FIKRigFullBodyIKSolver>()
        : nullptr;
    UIKRigFBIKController* FBIK = SolverIndex != INDEX_NONE
        ? Cast<UIKRigFBIKController>(Controller->GetSolverController(SolverIndex))
        : nullptr;
    FIKRigSolverBase* SolverBase = SolverIndex != INDEX_NONE
        ? Controller->GetSolverAtIndex(SolverIndex)
        : nullptr;
    if (!Solver || !FBIK || !SolverBase)
    {
        return false;
    }

    Solver->Settings.RootBehavior = EPBIKRootBehavior::Free;
    Solver->Settings.GlobalPullChainAlpha = 0.0f;
    Controller->SetStartBone(TEXT("pelvis"), SolverIndex);

    auto SetStiffness = [&](FName BoneName, float Value)
    {
        if (Skeleton.FindBoneIndex(BoneName) == INDEX_NONE) return;
        SolverBase->AddSettingsToBone(BoneName);
        FIKRigFBIKBoneSettings Settings = FBIK->GetBoneSettings(BoneName);
        Settings.RotationStiffness = Value;
        FBIK->SetBoneSettings(BoneName, Settings);
    };
    for (const FName BoneName : {
        FName(TEXT("pelvis")), FName(TEXT("clavicle_l")), FName(TEXT("clavicle_r"))})
    {
        SetStiffness(BoneName, 0.95f);
    }

    auto SetLimbHint = [&](FName BoneName)
    {
        if (Skeleton.FindBoneIndex(BoneName) == INDEX_NONE) return;
        SolverBase->AddSettingsToBone(BoneName);
        FIKRigFBIKBoneSettings Settings = FBIK->GetBoneSettings(BoneName);
        Settings.X = EPBIKLimitType::Locked;
        Settings.Y = EPBIKLimitType::Locked;
        Settings.RotationStiffness = 0.5f;
        Settings.bUsePreferredAngles = true;
        Settings.PreferredAngles = FVector(0.0, 0.0, 45.0);
        FBIK->SetBoneSettings(BoneName, Settings);
    };
    for (const FName BoneName : {
        FName(TEXT("lowerarm_l")), FName(TEXT("lowerarm_r")),
        FName(TEXT("calf_l")), FName(TEXT("calf_r")),
        FName(TEXT("foot_l")), FName(TEXT("foot_r"))})
    {
        SetLimbHint(BoneName);
    }

    AddGoal(*Controller, SolverIndex, TEXT("LeftHandIK"), TEXT("hand_l"), TEXT("LeftArm"));
    AddGoal(*Controller, SolverIndex, TEXT("RightHandIK"), TEXT("hand_r"), TEXT("RightArm"));
    AddGoal(*Controller, SolverIndex, TEXT("LeftFootIK"), TEXT("foot_l"), TEXT("LeftLeg"));
    AddGoal(*Controller, SolverIndex, TEXT("RightFootIK"), TEXT("foot_r"), TEXT("RightLeg"));
    SetAllGoalPullChainAlphaZero(*Solver);
    Controller->ResetInitialGoalTransforms();
    Rig.MarkPackageDirty();
    return true;
}

bool HasRequiredMannyChains(const UIKRigDefinition& Rig)
{
    for (const FName ChainName : {
        FName(TEXT("Spine")), FName(TEXT("Head")),
        FName(TEXT("LeftArm")), FName(TEXT("RightArm")),
        FName(TEXT("LeftLeg")), FName(TEXT("RightLeg"))})
    {
        if (!Rig.GetRetargetChainByName(ChainName))
        {
            return false;
        }
    }
    return true;
}

UIKRigDefinition* ResolveMannyRig(const FString& RigPath, TArray<FString>& Warnings)
{
    static const TCHAR* const ExistingRigPaths[] = {
        TEXT("/MMD2Unreal/Manny/IK_SKM_Manny_Simple.IK_SKM_Manny_Simple"),
        TEXT("/Game/Characters/Mannequins/Meshes/IK_SKM_Manny_Simple.IK_SKM_Manny_Simple"),
        TEXT("/Game/Characters/Mannequins/Rigs/IK_Mannequin.IK_Mannequin"),
        TEXT("/Game/Characters/UE5_Mannequins/Rigs/IK_UE5_Mannequin_Retarget.IK_UE5_Mannequin_Retarget")
    };
    for (const TCHAR* RigObjectPath : ExistingRigPaths)
    {
        if (UIKRigDefinition* Rig = LoadObject<UIKRigDefinition>(
            nullptr, RigObjectPath, nullptr, LOAD_NoWarn))
        {
            if (Rig->GetPreviewMesh() && HasRequiredMannyChains(*Rig))
            {
                return Rig;
            }
        }
    }

    // User/template rigs may live outside the stock Rigs directory. Reuse a
    // compatible project asset without rewriting its chains or creating a copy.
    FAssetRegistryModule& Registry = FModuleManager::LoadModuleChecked<FAssetRegistryModule>(TEXT("AssetRegistry"));
    FARFilter Filter;
    Filter.ClassPaths.Add(UIKRigDefinition::StaticClass()->GetClassPathName());
    Filter.PackagePaths.Add(TEXT("/Game"));
    Filter.bRecursivePaths = true;
    TArray<FAssetData> Assets;
    Registry.Get().GetAssets(Filter, Assets);
    Assets.Sort([](const FAssetData& A, const FAssetData& B)
    {
        return A.GetSoftObjectPath().ToString() < B.GetSoftObjectPath().ToString();
    });
    for (const FAssetData& Asset : Assets)
    {
        UIKRigDefinition* Rig = Cast<UIKRigDefinition>(Asset.GetAsset());
        const USkeletalMesh* Preview = Rig ? Rig->GetPreviewMesh() : nullptr;
        if (Preview && Preview->GetRefSkeleton().FindBoneIndex(TEXT("thigh_l")) != INDEX_NONE &&
            Preview->GetRefSkeleton().FindBoneIndex(TEXT("pelvis")) != INDEX_NONE &&
            HasRequiredMannyChains(*Rig))
        {
            return Rig;
        }
    }

    static const TCHAR* const MannyMeshPaths[] = {
        TEXT("/Game/Characters/Mannequins/Meshes/SKM_Manny_Simple.SKM_Manny_Simple"),
        TEXT("/Game/Characters/Mannequins/Meshes/SKM_Manny.SKM_Manny")
    };
    USkeletalMesh* MannyMesh = nullptr;
    for (const TCHAR* MeshObjectPath : MannyMeshPaths)
    {
        MannyMesh = LoadObject<USkeletalMesh>(nullptr, MeshObjectPath, nullptr, LOAD_NoWarn);
        if (MannyMesh)
        {
            break;
        }
    }
    if (!MannyMesh)
    {
        Warnings.Add(TEXT("UE5 Manny content is unavailable. Generated the PMX IK Rig, but skipped RTG generation because neither a compatible stock Mannequin IK Rig nor SKM_Manny_Simple could be loaded."));
        return nullptr;
    }

    bool bCreated = false;
    UIKRigDefinition* GeneratedMannyRig = LoadOrCreateIKRig(
        RigPath, TEXT("IKR_MMD2Unreal_UE5Mannequin"), bCreated);
    if (!GeneratedMannyRig || !RebuildMannyRig(*GeneratedMannyRig, *MannyMesh))
    {
        Warnings.Add(TEXT("Unable to generate the deterministic fallback UE5 Mannequin IK Rig."));
        return nullptr;
    }
    return GeneratedMannyRig;
}

void AddExpressionCurveRemapPair(
    FIKRetargetCurveRemapOpSettings& Settings,
    const TCHAR* SourceCurve,
    const TCHAR* TargetCurve)
{
    FCurveRemapPair& Pair = Settings.CurvesToRemap.AddDefaulted_GetRef();
    Pair.SourceCurve = FName(SourceCurve);
    Pair.TargetCurve = FName(TargetCurve);
}

bool ConfigureExpressionCurveRemap(
    UIKRetargeterController& Controller,
    bool bToManny)
{
    FIKRetargetCurveRemapOp* CurveOp =
        Controller.GetFirstRetargetOpOfType<FIKRetargetCurveRemapOp>();
    if (!CurveOp)
    {
        return false;
    }

    const int32 CurveOpIndex = Controller.GetIndexOfRetargetOp(CurveOp);
    if (CurveOpIndex == INDEX_NONE)
    {
        return false;
    }

    FIKRetargetCurveRemapOpSettings& Settings = CurveOp->Settings;
    Settings.bRemapCurves = true;
    Settings.CurvesToRemap.Reset();

    if (bToManny)
    {
        AddExpressionCurveRemapPair(Settings, TEXT("あ"), TEXT("jawOpen"));
        AddExpressionCurveRemapPair(Settings, TEXT("い"), TEXT("mouthStretchLeft"));
        AddExpressionCurveRemapPair(Settings, TEXT("い"), TEXT("mouthStretchRight"));
        AddExpressionCurveRemapPair(Settings, TEXT("う"), TEXT("mouthPucker"));
        AddExpressionCurveRemapPair(Settings, TEXT("え"), TEXT("mouthDimpleLeft"));
        AddExpressionCurveRemapPair(Settings, TEXT("え"), TEXT("mouthDimpleRight"));
        AddExpressionCurveRemapPair(Settings, TEXT("お"), TEXT("mouthFunnel"));
        AddExpressionCurveRemapPair(Settings, TEXT("まばたき"), TEXT("eyeBlinkLeft"));
        AddExpressionCurveRemapPair(Settings, TEXT("まばたき"), TEXT("eyeBlinkRight"));
    }
    else
    {
        // Canonicalize asymmetric ARKit curves to one MMD curve per expression.
        // Mapping both sides into the same target would make the final writer win.
        AddExpressionCurveRemapPair(Settings, TEXT("jawOpen"), TEXT("あ"));
        AddExpressionCurveRemapPair(Settings, TEXT("mouthStretchLeft"), TEXT("い"));
        AddExpressionCurveRemapPair(Settings, TEXT("mouthPucker"), TEXT("う"));
        AddExpressionCurveRemapPair(Settings, TEXT("mouthDimpleLeft"), TEXT("え"));
        AddExpressionCurveRemapPair(Settings, TEXT("mouthFunnel"), TEXT("お"));
        AddExpressionCurveRemapPair(Settings, TEXT("eyeBlinkLeft"), TEXT("まばたき"));
    }

    return Controller.SetRetargetOpEnabled(CurveOpIndex, true);
}

bool RebuildRetargeter(UIKRetargeter& Retargeter, UIKRigDefinition& MannyRig,
    UIKRigDefinition& PmxRig, TArray<FString>& Warnings, bool bToManny = false)
{
    UIKRetargeterController* Controller = UIKRetargeterController::GetController(&Retargeter);
    if (!Controller)
    {
        Warnings.Add(TEXT("Unable to obtain the UE5.8 IK Retargeter controller."));
        return false;
    }

    Retargeter.Modify();
    UIKRigDefinition* SourceRig = bToManny ? &PmxRig : &MannyRig;
    UIKRigDefinition* TargetRig = bToManny ? &MannyRig : &PmxRig;
    // Clear per-asset preview overrides too: swapping only the meshes leaves
    // the old skeleton-specific operations and rig assignments behind.
    Controller->RemoveAllOps();
    Controller->SetIKRig(ERetargetSourceOrTarget::Source, SourceRig);
    Controller->SetIKRig(ERetargetSourceOrTarget::Target, TargetRig);
    Controller->SetPreviewMesh(ERetargetSourceOrTarget::Source, SourceRig->GetPreviewMesh());
    Controller->SetPreviewMesh(ERetargetSourceOrTarget::Target, TargetRig->GetPreviewMesh());
    Retargeter.TargetMeshOffset.Set(100.0, 0.0, 0.0);

    if (!MMDMannequinRetargetSetup::Configure(Retargeter))
    {
        Warnings.Add(bToManny ? TEXT("Failed to configure the generated PMX-to-Manny IK Retargeter.")
            : TEXT("Failed to configure the generated Manny-to-PMX IK Retargeter."));
        return false;
    }

    if (!ConfigureExpressionCurveRemap(*Controller, bToManny))
    {
        Warnings.Add(bToManny
            ? TEXT("Failed to configure MMD-to-ARKit expression curve remapping.")
            : TEXT("Failed to configure ARKit-to-MMD expression curve remapping."));
        return false;
    }

    Retargeter.MarkPackageDirty();
    return true;
}
}

bool MMDPmxIKRigFixup::RebuildGeneratedRetargetAssets(
    USkeletalMesh& Mesh, TArray<FString>& Warnings)
{
    const UMMDPmxImportData* ImportData = Cast<UMMDPmxImportData>(Mesh.GetAssetImportData());
    if (!ImportData)
    {
        Warnings.Add(TEXT("Retarget asset generation skipped because PMX import metadata is unavailable."));
        return false;
    }

    // Validate the pair before mutating either existing asset during Reimport.
    if (MMDPmxRetargetSkeleton::FindSharedBodyRoot(*ImportData, Mesh.GetRefSkeleton()) == NAME_None)
    {
        Warnings.Add(TEXT("Retarget assets were not rebuilt: no Center, Groove or Pelvis bone is a shared ancestor of Spine and both UpperLeg deform bones."));
        return false;
    }
    FName UpperBody, LowerBody;
    if (!MMDPmxRetargetSkeleton::FindVirtualWaistBranches(*ImportData, Mesh.GetRefSkeleton(),
        MMDPmxRetargetSkeleton::FindSharedBodyRoot(*ImportData, Mesh.GetRefSkeleton()), UpperBody, LowerBody))
    {
        Warnings.Add(TEXT("Retarget assets were not rebuilt: MMD Virtual Waist requires separate Spine and lower-body Pelvis branches below the shared body root. The lower branch must contain both UpperLeg deform bones."));
        return false;
    }
    TArray<MMDPmxRetargetSkeleton::FAuthoringIkTarget> AuthoringIkTargets;
    if (!MMDPmxRetargetSkeleton::BuildAuthoringIkTargets(*ImportData, Mesh.GetRefSkeleton(), AuthoringIkTargets))
    {
        Warnings.Add(TEXT("Retarget assets were not rebuilt: a PMX foot/toe IK constraint has a missing controller, invalid target or non-ancestor link. Source-authored IK targets cannot be generated safely."));
        return false;
    }

    const FString BasePath = FPackageName::GetLongPackagePath(Mesh.GetOutermost()->GetName());
    const FString RigPath = BasePath / TEXT("Rig");

    bool bPmxRigCreated = false;
    const FString PmxRigName = TEXT("IKR_") + Mesh.GetName();
    UIKRigDefinition* PmxRig = LoadOrCreateIKRig(RigPath, PmxRigName, bPmxRigCreated);
    if (!PmxRig || !RebuildPmxRig(*PmxRig, Mesh, *ImportData, Warnings))
    {
        return false;
    }

    UIKRigDefinition* MannyRig = ResolveMannyRig(RigPath, Warnings);
    if (!MannyRig)
    {
        return true;
    }

    bool bRetargeterCreated = false;
    const FString RetargeterName = TEXT("RTG_") + Mesh.GetName();
    UIKRetargeter* Retargeter = LoadOrCreateRetargeter(
        RigPath, RetargeterName, bRetargeterCreated);
    if (!Retargeter)
    {
        Warnings.Add(TEXT("Unable to create the generated IK Retargeter asset."));
        return false;
    }

    if (!RebuildRetargeter(*Retargeter, *MannyRig, *PmxRig, Warnings)) return false;

    bool bReverseCreated = false;
    UIKRetargeter* Reverse = LoadOrCreateRetargeter(
        RigPath, RetargeterName + TEXT("_ToManny"), bReverseCreated);
    if (!Reverse)
    {
        Warnings.Add(TEXT("Unable to create the generated PMX-to-Manny IK Retargeter asset."));
        return false;
    }
    return RebuildRetargeter(*Reverse, *MannyRig, *PmxRig, Warnings, true);
}

bool MMDPmxIKRigFixup::FixupGeneratedIKRig(USkeletalMesh& Mesh, TArray<FString>& Warnings)
{
    return RebuildGeneratedRetargetAssets(Mesh, Warnings);
}
