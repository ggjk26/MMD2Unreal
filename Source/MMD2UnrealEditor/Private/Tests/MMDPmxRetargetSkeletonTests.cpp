#if WITH_DEV_AUTOMATION_TESTS

#include "Misc/AutomationTest.h"
#include "Import/MMDImportData.h"
#include "Import/MMDPmxRetargetSkeleton.h"
#include "PMX/MMDPmxTypes.h"
#include "ReferenceSkeleton.h"
#include "UObject/StrongObjectPtr.h"
#include "UObject/UObjectGlobals.h"

namespace
{
struct FRetargetSkeletonFixture
{
    FReferenceSkeleton Skeleton;
    TStrongObjectPtr<UMMDPmxImportData> Data{NewObject<UMMDPmxImportData>()};

    void Add(FName Name, int32 Parent, EMMDBoneSemantic Semantic,
        EMMDSide Side = EMMDSide::Center, EMMDBoneRole Role = EMMDBoneRole::Deform)
    {
        FReferenceSkeletonModifier Modifier(Skeleton, nullptr);
        Modifier.Add(FMeshBoneInfo(Name, Name.ToString(), Parent), FTransform::Identity);
        FMMDImportedBone& Bone = Data->Bones.AddDefaulted_GetRef();
        Bone.AssetName = Name;
        Bone.SemanticMapping.Semantic.Semantic = Semantic;
        Bone.SemanticMapping.Semantic.Side = Side;
        Bone.SemanticMapping.Semantic.Role = Role;
    }
};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMMDCenterBodyRootTest,
    "MMD2Unreal.V2.RetargetSkeleton.CenterBodyRoot",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FMMDCenterBodyRootTest::RunTest(const FString&)
{
    using namespace MMDPmxRetargetSkeleton;
    FRetargetSkeletonFixture Waistless;
    Waistless.Add(TEXT("root"), INDEX_NONE, EMMDBoneSemantic::Root);
    Waistless.Add(TEXT("center"), 0, EMMDBoneSemantic::Center);
    Waistless.Add(TEXT("upper"), 1, EMMDBoneSemantic::Spine);
    Waistless.Add(TEXT("lower"), 1, EMMDBoneSemantic::Pelvis);
    Waistless.Add(TEXT("leg_l"), 3, EMMDBoneSemantic::UpperLeg, EMMDSide::Left);
    Waistless.Add(TEXT("leg_r"), 3, EMMDBoneSemantic::UpperLeg, EMMDSide::Right);
    Waistless.Add(TEXT("outside"), 0, EMMDBoneSemantic::Foot, EMMDSide::Left, EMMDBoneRole::IK);
    TestEqual(TEXT("Waist-less body uses Center, never the lower-body-only pelvis"),
        FindSharedBodyRoot(*Waistless.Data, Waistless.Skeleton), FName(TEXT("center")));
    FName UpperBody, LowerBody;
    TestTrue(TEXT("Waist-less branches resolve without adding a waist bone"),
        FindVirtualWaistBranches(*Waistless.Data, Waistless.Skeleton, TEXT("center"), UpperBody, LowerBody));
    TestEqual(TEXT("Upper branch is the spine"), UpperBody, FName(TEXT("upper")));
    TestEqual(TEXT("Lower branch is the lower-body pelvis"), LowerBody, FName(TEXT("lower")));
    TestFalse(TEXT("Lower-body pelvis is not a whole-body driver"),
        FindVirtualWaistBranches(*Waistless.Data, Waistless.Skeleton, TEXT("lower"), UpperBody, LowerBody));

    const TArray<FName> Descendants = GetBodyDescendants(Waistless.Skeleton, TEXT("center"));
    TestEqual(TEXT("Both body branches are propagated"), Descendants.Num(), 4);
    TestTrue(TEXT("Spine is included before FK"), Descendants.Contains(TEXT("upper")));
    TestTrue(TEXT("Lower body is included before FK"), Descendants.Contains(TEXT("lower")));
    TestTrue(TEXT("Parent precedes left leg"),
        Descendants.IndexOfByKey(TEXT("lower")) < Descendants.IndexOfByKey(TEXT("leg_l")));
    TestFalse(TEXT("Solved root is not reset"), Descendants.Contains(TEXT("center")));
    TestFalse(TEXT("External controller branch is not part of body propagation"), Descendants.Contains(TEXT("outside")));
    TestTrue(TEXT("Unknown body root produces no descendants"),
        GetBodyDescendants(Waistless.Skeleton, TEXT("missing")).IsEmpty());

    FRetargetSkeletonFixture Nested;
    Nested.Add(TEXT("root"), INDEX_NONE, EMMDBoneSemantic::Root);
    Nested.Add(TEXT("center"), 0, EMMDBoneSemantic::Center);
    Nested.Add(TEXT("groove"), 1, EMMDBoneSemantic::Groove);
    Nested.Add(TEXT("waist"), 2, EMMDBoneSemantic::Pelvis);
    Nested.Add(TEXT("upper"), 3, EMMDBoneSemantic::Spine);
    Nested.Add(TEXT("lower"), 3, EMMDBoneSemantic::Pelvis);
    Nested.Add(TEXT("leg_l"), 5, EMMDBoneSemantic::UpperLeg, EMMDSide::Left);
    Nested.Add(TEXT("leg_r"), 5, EMMDBoneSemantic::UpperLeg, EMMDSide::Right);
    TestEqual(TEXT("Center wins over a deeper valid waist"),
        FindSharedBodyRoot(*Nested.Data, Nested.Skeleton), FName(TEXT("center")));
    TestEqual(TEXT("Connectors and both branches are included"),
        GetBodyDescendants(Nested.Skeleton, TEXT("center")).Num(), 6);
    TestTrue(TEXT("Virtual parenting crosses Groove and an existing waist"),
        FindVirtualWaistBranches(*Nested.Data, Nested.Skeleton, TEXT("center"), UpperBody, LowerBody));
    TestEqual(TEXT("Existing shared waist is not mistaken for lower-body branch"), LowerBody, FName(TEXT("lower")));

    Nested.Data->Bones[1].SemanticMapping.Semantic.Role = EMMDBoneRole::Helper;
    TestEqual(TEXT("Groove fallback still contains the entire body"),
        FindSharedBodyRoot(*Nested.Data, Nested.Skeleton), FName(TEXT("groove")));
    Nested.Data->Bones[2].SemanticMapping.Semantic.Role = EMMDBoneRole::Helper;
    TestEqual(TEXT("Waist fallback is a true common ancestor"),
        FindSharedBodyRoot(*Nested.Data, Nested.Skeleton), FName(TEXT("waist")));
    Nested.Add(TEXT("misleading_center"), 0, EMMDBoneSemantic::Center);
    TestEqual(TEXT("A Center outside the body never overrides a valid waist"),
        FindSharedBodyRoot(*Nested.Data, Nested.Skeleton), FName(TEXT("waist")));

    Waistless.Data->Bones[1].SemanticMapping.Semantic.Role = EMMDBoneRole::Helper;
    TestEqual(TEXT("No unchecked fallback to lower-body pelvis or root"),
        FindSharedBodyRoot(*Waistless.Data, Waistless.Skeleton), NAME_None);
    Nested.Data->Bones[7].SemanticMapping.Semantic.Role = EMMDBoneRole::Helper;
    TestEqual(TEXT("Missing anatomical leg rejects humanoid retarget setup"),
        FindSharedBodyRoot(*Nested.Data, Nested.Skeleton), NAME_None);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMMDAuthoringIkMetadataTest,
    "MMD2Unreal.V2.RetargetSkeleton.AuthoringIkMetadata",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FMMDAuthoringIkMetadataTest::RunTest(const FString&)
{
    using namespace MMDPmxRetargetSkeleton;
    FRetargetSkeletonFixture Fixture;
    Fixture.Add(TEXT("root"), INDEX_NONE, EMMDBoneSemantic::Root);
    Fixture.Add(TEXT("leg"), 0, EMMDBoneSemantic::UpperLeg, EMMDSide::Left);
    Fixture.Add(TEXT("ankle"), 1, EMMDBoneSemantic::Foot, EMMDSide::Left);
    Fixture.Add(TEXT("ankle_helper"), 2, EMMDBoneSemantic::Foot, EMMDSide::Left, EMMDBoneRole::Helper);
    Fixture.Add(TEXT("foot_ik"), 0, EMMDBoneSemantic::Foot, EMMDSide::Left, EMMDBoneRole::IK);
    Fixture.Add(TEXT("name_only_ik"), 0, EMMDBoneSemantic::Toe, EMMDSide::Left, EMMDBoneRole::IK);

    // Deliberately reorder metadata without touching the mesh. A normalized
    // PMX index cannot be used directly as a reference-skeleton bone index.
    Fixture.Data->Bones.Swap(0, 3);
    FMMDImportedBone& Controller = Fixture.Data->Bones[4];
    Controller.BoneFlags = static_cast<uint16>(MMD::EPmxBoneFlags::IK);
    Controller.IkTargetIndex = 0;
    Controller.IkLinks.AddDefaulted_GetRef().BoneIndex = 1;
    TArray<FAuthoringIkTarget> Targets;
    if (!TestTrue(TEXT("Actual PMX target resolves through metadata AssetName"),
        BuildAuthoringIkTargets(*Fixture.Data, Fixture.Skeleton, Targets))) return false;
    if (!TestEqual(TEXT("Name-only IK helper is ignored"), Targets.Num(), 1)) return false;
    TestEqual(TEXT("Actual effector wins over semantic deform ankle"),
        Targets[0].Effector, FName(TEXT("ankle_helper")));
    TestEqual(TEXT("Authoring target destination is the PMX controller"), Targets[0].Controller, FName(TEXT("foot_ik")));
    TestEqual(TEXT("Foot IK controller receives the source leg chain"), Targets[0].TargetChain, FName(TEXT("LeftLeg")));
    TestEqual(TEXT("Foot IK controller anchors positional retargeting at the leg chain"),
        Targets[0].AnchorChain, FName(TEXT("LeftLeg")));

    FRetargetSkeletonFixture ToeFixture;
    ToeFixture.Add(TEXT("root"), INDEX_NONE, EMMDBoneSemantic::Root);
    ToeFixture.Add(TEXT("leg"), 0, EMMDBoneSemantic::UpperLeg, EMMDSide::Left);
    ToeFixture.Add(TEXT("ankle"), 1, EMMDBoneSemantic::Foot, EMMDSide::Left);
    ToeFixture.Add(TEXT("toe"), 2, EMMDBoneSemantic::Toe, EMMDSide::Left);
    ToeFixture.Add(TEXT("toe_helper"), 3, EMMDBoneSemantic::Toe, EMMDSide::Left, EMMDBoneRole::Helper);
    ToeFixture.Add(TEXT("toe_ik"), 0, EMMDBoneSemantic::Toe, EMMDSide::Left, EMMDBoneRole::IK);
    FMMDImportedBone& ToeController = ToeFixture.Data->Bones[5];
    ToeController.BoneFlags = static_cast<uint16>(MMD::EPmxBoneFlags::IK);
    ToeController.IkTargetIndex = 4;
    ToeController.IkLinks.AddDefaulted_GetRef().BoneIndex = 3;
    TArray<FAuthoringIkTarget> ToeTargets;
    if (!TestTrue(TEXT("Toe IK metadata resolves"), BuildAuthoringIkTargets(
        *ToeFixture.Data, ToeFixture.Skeleton, ToeTargets))) return false;
    if (!TestEqual(TEXT("One toe IK target is generated"), ToeTargets.Num(), 1)) return false;
    TestEqual(TEXT("Toe controller keeps the semantic toe effector chain"),
        ToeTargets[0].TargetChain, FName(TEXT("LeftToe")));
    TestEqual(TEXT("Toe controller anchors positional retargeting at the leg chain"),
        ToeTargets[0].AnchorChain, FName(TEXT("LeftLeg")));

    Controller.IkTargetIndex = 99;
    TestFalse(TEXT("Invalid metadata target is rejected"), BuildAuthoringIkTargets(*Fixture.Data, Fixture.Skeleton, Targets));
    TestTrue(TEXT("Failure clears previous pairs"), Targets.IsEmpty());
    Controller.IkTargetIndex = 0;
    Controller.IkLinks[0].BoneIndex = 5;
    TestFalse(TEXT("Link outside the effector ancestry is rejected"), BuildAuthoringIkTargets(*Fixture.Data, Fixture.Skeleton, Targets));
    Controller.IkLinks[0].BoneIndex = 0;
    TestFalse(TEXT("Effector cannot be its own link"), BuildAuthoringIkTargets(*Fixture.Data, Fixture.Skeleton, Targets));
    Controller.IkLinks[0].BoneIndex = 1;
    Fixture.Data->Bones[0].AssetName = TEXT("missing_effector");
    TestFalse(TEXT("Missing mesh effector is rejected"), BuildAuthoringIkTargets(*Fixture.Data, Fixture.Skeleton, Targets));
    Controller.BoneFlags = 0;
    TestTrue(TEXT("Models without active foot/toe IK require no authoring target op"),
        BuildAuthoringIkTargets(*Fixture.Data, Fixture.Skeleton, Targets));
    TestTrue(TEXT("No guessed authoring targets remain"), Targets.IsEmpty());
    return true;
}

#endif
