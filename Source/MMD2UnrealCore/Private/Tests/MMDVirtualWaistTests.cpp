#if WITH_DEV_AUTOMATION_TESTS

#include "Misc/AutomationTest.h"
#include "Evaluation/MMDVirtualWaist.h"
#include "Math/MMDCoordinateConverter.h"
#include "VMD/MMDVmdParser.h"
#include "VMD/MMDVmdWriter.h"

namespace
{
struct FVirtualWaistFixture
{
    TArray<int32> Parents{INDEX_NONE, 0, 1, 1, 3, 3, 2, 0};
    TArray<FName> Names{TEXT("全ての親"), TEXT("センター"), TEXT("上半身"), TEXT("下半身"),
        TEXT("左足"), TEXT("右足"), TEXT("上半身２"), TEXT("左足ＩＫ")};
    TArray<FTransform> Local{
        FTransform::Identity, FTransform(FVector(0, 0, 90)), FTransform(FVector(0, 0, 10)),
        FTransform(FVector(0, 0, -5)), FTransform(FVector(0, -8, -5)),
        FTransform(FVector(0, 8, -5)), FTransform(FVector(0, 0, 10)), FTransform(FVector(15, -10, 0))};

    TArray<FTransform> Global() const
    {
        TArray<FTransform> Result = Local;
        for (int32 Bone = 0; Bone < Parents.Num(); ++Bone)
            if (Parents[Bone] != INDEX_NONE) Result[Bone] *= Result[Parents[Bone]];
        return Result;
    }
};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMMDVirtualWaistPoseTest,
    "MMD2Unreal.Core.Retarget.VirtualWaist.Pose",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FMMDVirtualWaistPoseTest::RunTest(const FString&)
{
    FVirtualWaistFixture Fixture;
    MMD::FMMDVirtualWaist Waist;
    if (!TestTrue(TEXT("Separate body branches initialize"), Waist.Initialize(Fixture.Parents, 1, 2, 3))) return false;
    const TArray<FTransform> Reference = Fixture.Global();
    TArray<FTransform> Pose = Reference;
    if (!TestTrue(TEXT("Reference pose evaluates"), Waist.Evaluate(Fixture.Local, FVector::ZeroVector, Pose))) return false;
    TestTrue(TEXT("Computed waist is below the lower-body reference anchor"),
        Waist.GetReferenceWaist().GetTranslation().Equals(FVector(0, 0, 70), 1.e-6));
    for (int32 Bone = 0; Bone < Pose.Num(); ++Bone)
        TestTrue(TEXT("Virtual reparenting preserves rest pose"), Pose[Bone].Equals(Reference[Bone], 1.e-6));

    const FQuat Rotation(FVector::YAxisVector, FMath::DegreesToRadians(30.0));
    const FVector Translation(30, 0, 20);
    const FTransform Driver(Rotation, Reference[1].GetTranslation() + Translation);
    Pose[1] = Driver;
    if (!TestTrue(TEXT("Animated waist evaluates"), Waist.Evaluate(Fixture.Local, FVector::ZeroVector, Pose))) return false;
    TestEqual(TEXT("No virtual bone is appended to output"), Pose.Num(), Reference.Num());
    const FVector Pivot(0, 0, 70);
    for (const int32 Bone : {1, 2, 3, 4, 5, 6})
    {
        const FVector Expected = Pivot + Translation + Rotation.RotateVector(Reference[Bone].GetTranslation() - Pivot);
        TestTrue(TEXT("Both branches rotate around the waist pivot"), Pose[Bone].GetTranslation().Equals(Expected, 1.e-5));
        if (Bone != 1)
        {
            const FTransform Local = Pose[Bone].GetRelativeTransform(Pose[Fixture.Parents[Bone]]);
            TestTrue(TEXT("Original parent-local offsets and bone lengths are preserved"), Local.Equals(Fixture.Local[Bone], 1.e-5));
        }
    }
    TestFalse(TEXT("Center includes pivot compensation, not just its input translation"),
        Pose[1].GetTranslation().Equals(Driver.GetTranslation(), 1.e-5));
    TestTrue(TEXT("External control branch remains unchanged"), Pose[7].Equals(Reference[7]));
    TestTrue(TEXT("Original skeleton root remains unchanged"), Pose[0].Equals(Reference[0]));

    const TArray<FTransform> Previous = Pose;
    Pose[1] = Driver; // Pelvis Motion supplies a fresh driver every frame.
    TestTrue(TEXT("Next frame evaluates"), Waist.Evaluate(Fixture.Local, FVector::ZeroVector, Pose));
    for (int32 Bone = 0; Bone < Pose.Num(); ++Bone)
        TestTrue(TEXT("Previous-frame output does not accumulate"), Pose[Bone].Equals(Previous[Bone], 1.e-5));

    Fixture.Local[2].SetTranslation(FVector(0, 0, 20));
    Fixture.Local[2].SetRotation(FQuat(FVector::XAxisVector, 0.2));
    Pose = Fixture.Global();
    const TArray<FTransform> ChangedReference = Pose;
    TestTrue(TEXT("Retarget pose can switch without rebuilding the skeleton"),
        Waist.Evaluate(Fixture.Local, FVector(2, 0, 0), Pose));
    TestTrue(TEXT("Pivot is recomputed from the new pose and user offset"),
        Waist.GetReferenceWaist().GetTranslation().Equals(FVector(2, 0, 60), 1.e-5));
    for (int32 Bone = 0; Bone < Pose.Num(); ++Bone)
        TestTrue(TEXT("Changed reference rotations survive virtual parenting"), Pose[Bone].Equals(ChangedReference[Bone], 1.e-5));

    const TArray<int32> NestedParents{INDEX_NONE, 0, 1, 2, 3, 3};
    TArray<FTransform> NestedLocal{FTransform(FQuat(FVector::ZAxisVector, 0.3), FVector(5, 6, 0)),
        FTransform(FVector(0, 0, 90)), FTransform(FVector(0, 0, 2)), FTransform(FVector(0, 0, -2)),
        FTransform(FQuat(FVector::XAxisVector, 0.2), FVector(0, 0, 10)), FTransform(FVector(0, 0, -5))};
    TArray<FTransform> NestedPose = NestedLocal;
    for (int32 Bone = 1; Bone < NestedPose.Num(); ++Bone) NestedPose[Bone] *= NestedPose[NestedParents[Bone]];
    if (!TestTrue(TEXT("Nested reference hierarchy initializes"), Waist.Initialize(NestedParents, 1, 4, 5))) return false;
    NestedPose[1].SetRotation(Rotation * NestedPose[1].GetRotation());
    NestedPose[1].AddToTranslation(Translation);
    if (!TestTrue(TEXT("Nested connectors and rotated reference axes evaluate"),
        Waist.Evaluate(NestedLocal, FVector::ZeroVector, NestedPose))) return false;
    for (int32 Bone = 2; Bone < NestedPose.Num(); ++Bone)
        TestTrue(TEXT("Existing Groove/waist and branch offsets survive folding"),
            NestedPose[Bone].GetRelativeTransform(NestedPose[NestedParents[Bone]]).Equals(NestedLocal[Bone], 1.e-5));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMMDVirtualWaistVmdTest,
    "MMD2Unreal.Core.Retarget.VirtualWaist.OriginalHierarchyVmdRoundTrip",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FMMDVirtualWaistVmdTest::RunTest(const FString&)
{
    using namespace MMD;
    FVirtualWaistFixture Fixture;
    FMMDVirtualWaist Waist;
    if (!TestTrue(TEXT("Initialize original PMX hierarchy"), Waist.Initialize(Fixture.Parents, 1, 2, 3))) return false;
    TArray<FTransform> Pose = Fixture.Global();
    Pose[1].SetRotation(FQuat(FVector::YAxisVector, 0.5));
    Pose[1].AddToTranslation(FVector(30, 20, 10));
    if (!TestTrue(TEXT("Solve virtual waist"), Waist.Evaluate(Fixture.Local, FVector::ZeroVector, Pose))) return false;

    // Exercise the same local-pose/coordinate representation used by VMD
    // export, on the ORIGINAL bone names and parents, then write/read VMD.
    // This fixture is FK-only; it does not claim a full PMX Grant/CCD round trip.
    FMMDCoordinateConverter Converter;
    FMMDVmdMotion Motion;
    Motion.Header = TEXT("Vocaloid Motion Data 0002");
    Motion.ModelName = TEXT("VirtualWaistTest");
    for (int32 Bone = 0; Bone < Pose.Num(); ++Bone)
    {
        const FTransform Local = Fixture.Parents[Bone] == INDEX_NONE ? Pose[Bone]
            : Pose[Bone].GetRelativeTransform(Pose[Fixture.Parents[Bone]]);
        FMMDVmdBoneKey& Key = Motion.BoneKeys.AddDefaulted_GetRef();
        Key.BoneNameJP = Fixture.Names[Bone].ToString();
        Key.FrameNumber = 0;
        Key.Translation = Converter.ToMmdPosition(Local.GetTranslation() - Fixture.Local[Bone].GetTranslation());
        Key.Rotation = Converter.ToMmdRotation(Local.GetRotation());
    }
    TArray<uint8> Bytes;
    FString Error;
    if (!TestTrue(TEXT("Write original bone tracks"), FMMDVmdWriter::WriteBytes(Motion, Bytes, Error))) return false;
    FMMDVmdMotion Parsed;
    if (!TestTrue(TEXT("Read original bone tracks"), FMMDVmdParser::ParseBytes(Bytes, Parsed).bSuccess)) return false;
    TestEqual(TEXT("VMD contains only the original track count"), Parsed.BoneKeys.Num(), Fixture.Names.Num());
    TMap<FName, FMMDVmdBoneKey> Keys;
    for (const FMMDVmdBoneKey& Key : Parsed.BoneKeys)
    {
        TestTrue(TEXT("Every exported name belongs to the original PMX"), Fixture.Names.Contains(FName(*Key.BoneNameJP)));
        Keys.Add(FName(*Key.BoneNameJP), Key);
    }
    TestFalse(TEXT("No waist track is present"), Keys.Contains(TEXT("腰")));
    TArray<FTransform> Rebuilt = Fixture.Local;
    for (int32 Bone = 0; Bone < Rebuilt.Num(); ++Bone)
    {
        const FMMDVmdBoneKey* Key = Keys.Find(Fixture.Names[Bone]);
        if (!TestNotNull(TEXT("Original bone key survives"), Key)) return false;
        Rebuilt[Bone].SetTranslation(Fixture.Local[Bone].GetTranslation() + Converter.ToUnrealPosition(Key->Translation));
        Rebuilt[Bone].SetRotation(Converter.ToUnrealRotation(Key->Rotation));
        if (Fixture.Parents[Bone] != INDEX_NONE) Rebuilt[Bone] *= Rebuilt[Fixture.Parents[Bone]];
        TestTrue(TEXT("Waist motion survives on original hierarchy after VMD serialization"), Rebuilt[Bone].Equals(Pose[Bone], 1.e-4));
    }
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMMDVirtualWaistValidationTest,
    "MMD2Unreal.Core.Retarget.VirtualWaist.Validation",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FMMDVirtualWaistValidationTest::RunTest(const FString&)
{
    FVirtualWaistFixture Fixture;
    MMD::FMMDVirtualWaist Waist;
    TestFalse(TEXT("Overlapping upper/lower branches are rejected"), Waist.Initialize(Fixture.Parents, 1, 2, 6));
    TestFalse(TEXT("Missing branch is rejected"), Waist.Initialize(Fixture.Parents, 1, 2, INDEX_NONE));
    TArray<int32> InvalidParents = Fixture.Parents;
    InvalidParents[1] = 2;
    TestFalse(TEXT("Cycles are rejected"), Waist.Initialize(InvalidParents, 1, 2, 3));
    if (!TestTrue(TEXT("Valid state can initialize after failure"), Waist.Initialize(Fixture.Parents, 1, 2, 3))) return false;
    TArray<FTransform> Pose = Fixture.Global();
    Pose[1].SetScale3D(FVector(1, 2, 1));
    const TArray<FTransform> Before = Pose;
    TestFalse(TEXT("Non-uniform driver scale is rejected"), Waist.Evaluate(Fixture.Local, FVector::ZeroVector, Pose));
    for (int32 Bone = 0; Bone < Pose.Num(); ++Bone)
        TestTrue(TEXT("Invalid evaluation does not partially overwrite input"), Pose[Bone].Equals(Before[Bone]));
    Pose.Pop();
    TestFalse(TEXT("Output cannot grow to hold a virtual bone"), Waist.Evaluate(Fixture.Local, FVector::ZeroVector, Pose));

    // Center -> Groove -> existing waist -> upper/lower remains unchanged too.
    TestTrue(TEXT("Multi-level real connectors remain supported"),
        Waist.Initialize({INDEX_NONE, 0, 1, 2, 3, 3}, 1, 4, 5));
    return true;
}

#endif
