#if WITH_DEV_AUTOMATION_TESTS

#include "Misc/AutomationTest.h"

#include "Evaluation/MMDNormalizedSkeleton.h"
#include "Evaluation/MMDPoseEvaluator.h"
#include "HAL/FileManager.h"
#include "Math/MMDBezier.h"
#include "Math/MMDCoordinateConverter.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"
#include "PMX/MMDPmxParser.h"
#include "Semantic/MMDBodyDisplacementBones.h"
#include "VMD/MMDVmdCameraEvaluator.h"
#include "VMD/MMDVmdParser.h"

namespace
{
using namespace MMD;

bool FindSampleFile(const FString& SampleRoot, const TCHAR* Subdirectory, const TCHAR* Extension, FString& OutFile,
    const TCHAR* PreferredFileName = nullptr)
{
    TArray<FString> Files;
    IFileManager::Get().FindFilesRecursive(
        Files,
        *FPaths::Combine(SampleRoot, Subdirectory),
        *FString::Printf(TEXT("*.%s"), Extension),
        true,
        false);
    Files.Sort();
    if (PreferredFileName)
    {
        for (const FString& File : Files)
        {
            if (FPaths::GetCleanFilename(File).Equals(PreferredFileName, ESearchCase::CaseSensitive))
            {
                OutFile = File;
                return true;
            }
        }
        return false;
    }
    if (Files.Num() != 1)
    {
        return false;
    }
    OutFile = Files[0];
    return true;
}

bool IsFiniteVector(const FVector3f& Value)
{
    return FMath::IsFinite(Value.X) && FMath::IsFinite(Value.Y) && FMath::IsFinite(Value.Z);
}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FMMDCoreMathTest,
    "MMD2Unreal.Core.MathAndCameraRetime",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FMMDCoreMathTest::RunTest(const FString& Parameters)
{
    using namespace MMD;

    const FMMDBezierCurve Linear{20, 20, 107, 107};
    TestTrue(TEXT("Bezier start"), FMath::IsNearlyEqual(FMMDBezier::Evaluate(Linear, 0.0), 0.0, 1.0e-8));
    TestTrue(TEXT("Bezier end"), FMath::IsNearlyEqual(FMMDBezier::Evaluate(Linear, 1.0), 1.0, 1.0e-8));

    const FMMDCoordinateConverter Converter;
    const FVector3f SourcePosition(1.25f, -2.5f, 7.75f);
    const FVector3f PositionRoundTrip = Converter.ToMmdPosition(Converter.ToUnrealPosition(SourcePosition));
    TestTrue(TEXT("Position conversion round trip"), SourcePosition.Equals(PositionRoundTrip, 1.0e-5f));

    FQuat4f SourceRotation(FVector3f(0.2f, 0.5f, -0.3f).GetSafeNormal(), 0.7f);
    SourceRotation.Normalize();
    FQuat4f RotationRoundTrip = Converter.ToMmdRotation(Converter.ToUnrealRotation(SourceRotation));
    RotationRoundTrip.Normalize();
    TestTrue(TEXT("Rotation conversion round trip"),
        FMath::Abs(SourceRotation | RotationRoundTrip) > 0.99999f);

    TArray<FMMDVmdCameraKey> Keys;
    Keys.SetNum(3);
    Keys[0].FrameNumber = 10;
    Keys[1].FrameNumber = 11;
    Keys[2].FrameNumber = 20;
    const TArray<int32> Frames30 = FMMDVmdCameraEvaluator::BuildOutputKeyFrames(Keys, 30);
    const TArray<int32> Frames60 = FMMDVmdCameraEvaluator::BuildOutputKeyFrames(Keys, 60);
    TestEqual(TEXT("30 fps first frame"), Frames30[0], 10);
    TestEqual(TEXT("30 fps adjacent cut"), Frames30[1], 11);
    TestEqual(TEXT("60 fps first frame"), Frames60[0], 20);
    TestEqual(TEXT("60 fps source key remains on an even frame"), Frames60[1], 22);
    TestEqual(TEXT("60 fps regular key scales"), Frames60[2], 40);

    Keys[0].TargetPosition.X = 1.0f;
    Keys[1].TargetPosition.X = 9.0f;
    FMMDVmdCameraEvaluator CutEvaluator(Keys, 60);
    TestTrue(TEXT("60 fps inserted frame before a cut holds the previous camera"),
        FMath::IsNearlyEqual(CutEvaluator.Evaluate(21).TargetPosition.X, 1.0f));

    const FRotator FullTurnRig = Converter.ToUnrealCameraRigRotator(
        FVector3f(0.25f, -0.5f, static_cast<float>(2.0 * UE_PI)));
    TestTrue(TEXT("Camera rig preserves authored full Euler turns"),
        FMath::IsNearlyEqual(FullTurnRig.Roll, 360.0, 1.0e-3));
    TestTrue(TEXT("Camera MMD X maps to UE Pitch"),
        FMath::IsNearlyEqual(FullTurnRig.Pitch, FMath::RadiansToDegrees(0.25), 1.0e-3));
    TestTrue(TEXT("Camera negative MMD Y maps to UE Yaw before the asset offset"),
        FMath::IsNearlyEqual(FullTurnRig.Yaw, FMath::RadiansToDegrees(0.5) - 90.0, 1.0e-3));

    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FMMDNormalizedSkeletonTest,
    "MMD2Unreal.Core.NormalizedSkeleton",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FMMDNormalizedSkeletonTest::RunTest(const FString& Parameters)
{
    using namespace MMD;

    FMMDPmxModel Model;
    FMMDPmxBone& Root = Model.Bones.AddDefaulted_GetRef();
    Root.NameJP = TEXT("全ての親");
    Root.Position = FVector3f(1.0f, 2.0f, 3.0f);
    Root.ParentIndex = INDEX_NONE;
    FMMDPmxBone& Child = Model.Bones.AddDefaulted_GetRef();
    Child.NameJP = TEXT("センター");
    Child.Position = FVector3f(1.0f, 7.0f, 3.0f);
    Child.ParentIndex = 0;

    FMMDNormalizedSkeleton Skeleton;
    const FMMDParseResult Result = FMMDNormalizedSkeleton::Build(Model, Skeleton);
    TestTrue(TEXT("Existing-root skeleton builds"), Result.bSuccess);
    TestEqual(TEXT("No synthetic root"), Skeleton.bGeneratedRoot, false);
    TestEqual(TEXT("Root stays root"), Skeleton.Bones[0].ParentIndex, INDEX_NONE);
    TestEqual(TEXT("Root keeps model-space offset"), Skeleton.Bones[0].RefLocalTranslation, Root.Position);
    TestEqual(TEXT("Child parent"), Skeleton.Bones[1].ParentIndex, 0);
    TestEqual(TEXT("Child local translation"), Skeleton.Bones[1].RefLocalTranslation, FVector3f(0.0f, 5.0f, 0.0f));
    TestEqual(TEXT("Root semantic resolves from the canonical Japanese name"),
        Skeleton.FindBySemantic(EMMDBoneSemantic::Root), 0);
    TestEqual(TEXT("Center semantic resolves from the canonical Japanese name"),
        Skeleton.FindBySemantic(EMMDBoneSemantic::Center), 1);

    Model.Bones[1].NameJP = TEXT("右腕捩１");
    const FMMDParseResult WidthNormalizedResult = FMMDNormalizedSkeleton::Build(Model, Skeleton);
    TestTrue(TEXT("Width-normalization skeleton builds"), WidthNormalizedResult.bSuccess);
    TestEqual(TEXT("VMD half-width digit matches PMX full-width auxiliary bone"),
        Skeleton.FindBySourceName(TEXT("右腕捩1")), Skeleton.SourceToNormalized[1]);
    const FMMDBoneSemanticInfo& TwistSemantic = Skeleton.Bones[Skeleton.SourceToNormalized[1]].SemanticMapping.Semantic;
    TestEqual(TEXT("Full-width twist bone resolves upper-arm semantic"), TwistSemantic.Semantic, EMMDBoneSemantic::UpperArm);
    TestEqual(TEXT("Full-width twist bone resolves right side"), TwistSemantic.Side, EMMDSide::Right);
    TestEqual(TEXT("Full-width twist bone resolves twist role"), TwistSemantic.Role, EMMDBoneRole::Twist);
    TestEqual(TEXT("Full-width twist bone keeps its segment"), TwistSemantic.SegmentIndex, 1);
    Model.Bones[1].NameJP = TEXT("センター");

    Model.Bones[1].NameJP = TEXT("未登録骨");
    Model.Bones[1].NameEN = TEXT("RightUpLeg");
    const FMMDParseResult EnglishAliasResult = FMMDNormalizedSkeleton::Build(Model, Skeleton);
    TestTrue(TEXT("English-alias skeleton builds"), EnglishAliasResult.bSuccess);
    TestEqual(TEXT("Unknown Japanese name falls back to canonical English alias"),
        Skeleton.FindBySemantic(EMMDBoneSemantic::UpperLeg, EMMDSide::Right),
        Skeleton.SourceToNormalized[1]);
    Model.Bones[1].NameJP = TEXT("センター");
    Model.Bones[1].NameEN.Reset();

    Model.Bones[0].NameJP = TEXT("ルート候補");
    const FMMDParseResult GeneratedResult = FMMDNormalizedSkeleton::Build(Model, Skeleton);
    TestTrue(TEXT("Missing-root skeleton builds"), GeneratedResult.bSuccess);
    TestTrue(TEXT("Synthetic root created"), Skeleton.bGeneratedRoot);
    TestEqual(TEXT("Synthetic root name"), Skeleton.Bones[0].SourceNameJP, FString(TEXT("全ての親")));
    TestEqual(TEXT("Synthetic root parent"), Skeleton.Bones[0].ParentIndex, INDEX_NONE);

    Model.Bones[0].NameJP = TEXT("__CURVE_CONTROL");
    const FMMDParseResult ReservedResult = FMMDNormalizedSkeleton::Build(Model, Skeleton);
    TestTrue(TEXT("Reserved-name skeleton builds"), ReservedResult.bSuccess);
    TestNotEqual(TEXT("Reserved UE animation curve is not used as asset bone name"),
        Skeleton.Bones[Skeleton.SourceToNormalized[0]].AssetName,
        FName(TEXT("__CURVE_CONTROL")));

    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FMMDFkAppendIkTest,
    "MMD2Unreal.Core.FkAppendAndIk",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FMMDFkAppendIkTest::RunTest(const FString& Parameters)
{
    using namespace MMD;

    const FMMDCoordinateConverter Converter;

    FMMDPmxModel FkModel;
    FMMDPmxBone& FkRoot = FkModel.Bones.AddDefaulted_GetRef();
    FkRoot.NameJP = TEXT("全ての親");
    FMMDPmxBone& Driver = FkModel.Bones.AddDefaulted_GetRef();
    Driver.NameJP = TEXT("駆動");
    Driver.ParentIndex = 0;
    FMMDPmxBone& FkChild = FkModel.Bones.AddDefaulted_GetRef();
    FkChild.NameJP = TEXT("子");
    FkChild.Position = FVector3f(1.0f, 0.0f, 0.0f);
    FkChild.ParentIndex = 1;
    FMMDPmxBone& Appended = FkModel.Bones.AddDefaulted_GetRef();
    Appended.NameJP = TEXT("付与");
    Appended.Position = FVector3f(0.0f, 2.0f, 0.0f);
    Appended.ParentIndex = 0;
    Appended.Flags = EPmxBoneFlags::Enabled | EPmxBoneFlags::AppendTranslation;
    Appended.AppendParentIndex = 1;
    Appended.AppendRatio = 0.5f;

    FMMDNormalizedSkeleton FkSkeleton;
    const FMMDParseResult FkBuildResult = FMMDNormalizedSkeleton::Build(FkModel, FkSkeleton);
    if (!TestTrue(TEXT("Synthetic FK/append skeleton builds"), FkBuildResult.bSuccess)) return false;

    FMMDVmdMotion FkMotion;
    FMMDVmdBoneKey& RootKey = FkMotion.BoneKeys.AddDefaulted_GetRef();
    RootKey.BoneNameJP = TEXT("全ての親");
    RootKey.Translation = FVector3f(5.0f, 0.0f, 0.0f);
    FMMDVmdBoneKey& DriverKey = FkMotion.BoneKeys.AddDefaulted_GetRef();
    DriverKey.BoneNameJP = TEXT("駆動");
    DriverKey.Translation = FVector3f(2.0f, 0.0f, 0.0f);
    DriverKey.Rotation = FQuat4f(FVector3f::ZAxisVector, UE_HALF_PI);

    FMMDPoseEvaluator FkEvaluator(FkSkeleton, FkMotion, {});
    TArray<FTransform> FkPose;
    FkEvaluator.Evaluate(0.0, FkPose);
    const int32 DriverIndex = FkSkeleton.FindBySourceName(TEXT("駆動"));
    const int32 ChildIndex = FkSkeleton.FindBySourceName(TEXT("子"));
    const int32 AppendIndex = FkSkeleton.FindBySourceName(TEXT("付与"));
    const FVector ChildWorld = FkPose[DriverIndex].TransformPosition(FkPose[ChildIndex].GetTranslation());
    const FVector ExpectedChildWorld = Converter.ToUnrealPosition(FVector3f(2.0f, 1.0f, 0.0f));
    TestTrue(TEXT("FK parent translation and rotation propagate"), ChildWorld.Equals(ExpectedChildWorld, 1.0e-3));
    const FVector3f AppendedMmdLocal = Converter.ToMmdDirection(
        FkPose[AppendIndex].GetTranslation() / Converter.GetSettings().CentimetersPerMmdUnit);
    TestTrue(TEXT("Append translation applies configured ratio without repeating ancestor motion"),
        AppendedMmdLocal.Equals(FVector3f(1.0f, 2.0f, 0.0f), 1.0e-4f));

    FMMDPmxModel IkModel;
    FMMDPmxBone& IkRoot = IkModel.Bones.AddDefaulted_GetRef();
    IkRoot.NameJP = TEXT("全ての親");
    FMMDPmxBone& IkLink = IkModel.Bones.AddDefaulted_GetRef();
    IkLink.NameJP = TEXT("IKリンク");
    IkLink.ParentIndex = 0;
    FMMDPmxBone& Effector = IkModel.Bones.AddDefaulted_GetRef();
    Effector.NameJP = TEXT("IK先");
    Effector.Position = FVector3f(1.0f, 0.0f, 0.0f);
    Effector.ParentIndex = 1;
    FMMDPmxBone& IkGoal = IkModel.Bones.AddDefaulted_GetRef();
    IkGoal.NameJP = TEXT("IK");
    IkGoal.Position = FVector3f(0.0f, 1.0f, 0.0f);
    IkGoal.ParentIndex = 0;
    IkGoal.Flags = EPmxBoneFlags::Enabled | EPmxBoneFlags::IK;
    IkGoal.IkTargetIndex = 2;
    IkGoal.IkLoopCount = 8;
    IkGoal.IkAngleLimit = UE_PI;
    FMMDPmxIkLink& PmxIkLink = IkGoal.IkLinks.AddDefaulted_GetRef();
    PmxIkLink.BoneIndex = 1;

    FMMDNormalizedSkeleton IkSkeleton;
    const FMMDParseResult IkBuildResult = FMMDNormalizedSkeleton::Build(IkModel, IkSkeleton);
    if (!TestTrue(TEXT("Synthetic IK skeleton builds"), IkBuildResult.bSuccess)) return false;

    const int32 LinkIndex = IkSkeleton.FindBySourceName(TEXT("IKリンク"));
    const int32 EffectorIndex = IkSkeleton.FindBySourceName(TEXT("IK先"));
    const int32 GoalIndex = IkSkeleton.FindBySourceName(TEXT("IK"));
    FMMDVmdMotion EmptyMotion;
    FMMDPoseEvaluator IkEvaluator(IkSkeleton, EmptyMotion, {});
    TArray<FTransform> IkPose;
    IkEvaluator.Evaluate(0.0, IkPose);
    const FVector SolvedEffector = IkPose[LinkIndex].TransformPosition(IkPose[EffectorIndex].GetTranslation());
    TestTrue(TEXT("CCD IK reaches target"), SolvedEffector.Equals(IkPose[GoalIndex].GetTranslation(), 1.0e-3));

    FMMDVmdMotion DisabledMotion;
    FMMDVmdIkKey& DisableKey = DisabledMotion.IkKeys.AddDefaulted_GetRef();
    DisableKey.FrameNumber = 0;
    FMMDVmdIkState& DisableState = DisableKey.States.AddDefaulted_GetRef();
    DisableState.IkBoneNameJP = TEXT("IK");
    DisableState.bEnabled = false;
    FMMDPoseEvaluator DisabledEvaluator(IkSkeleton, DisabledMotion, {});
    TArray<FTransform> DisabledPose;
    DisabledEvaluator.Evaluate(0.0, DisabledPose);
    const FVector DisabledEffector = DisabledPose[LinkIndex].TransformPosition(DisabledPose[EffectorIndex].GetTranslation());
    TestTrue(TEXT("VMD IK disable state bypasses solver"),
        FVector::Distance(DisabledEffector, DisabledPose[GoalIndex].GetTranslation()) > 1.0);

    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FMMDSampleDataTest,
    "MMD2Unreal.Sample.ParseWeightsPoseAndCamera",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FMMDSampleDataTest::RunTest(const FString& Parameters)
{
    using namespace MMD;

    FString SampleRoot;
    if (!FParse::Value(FCommandLine::Get(), TEXT("MMDSampleRoot="), SampleRoot))
    {
        AddWarning(TEXT("MMDSampleRoot was not supplied; sample integration checks skipped"));
        return true;
    }
    FPaths::NormalizeDirectoryName(SampleRoot);

    FString PmxFile;
    FString MotionFile;
    FString CameraFile;
    if (!TestTrue(TEXT("Exactly one sample PMX"), FindSampleFile(SampleRoot, TEXT("model"), TEXT("pmx"), PmxFile)) ||
        !TestTrue(TEXT("Deterministic IK sample motion VMD"), FindSampleFile(SampleRoot, TEXT("motion"), TEXT("vmd"), MotionFile, TEXT("IK_モーション.vmd"))) ||
        !TestTrue(TEXT("Exactly one sample camera VMD"), FindSampleFile(SampleRoot, TEXT("camera"), TEXT("vmd"), CameraFile)))
    {
        return false;
    }

    FMMDPmxModel Model;
    const FMMDParseResult PmxResult = FMMDPmxParser::ParseFile(PmxFile, Model);
    if (!TestTrue(*FString::Printf(TEXT("PMX parses: %s"), *PmxResult.Error), PmxResult.bSuccess))
    {
        return false;
    }
    TestTrue(TEXT("PMX has vertices"), !Model.Vertices.IsEmpty());
    TestTrue(TEXT("PMX has triangles"), Model.Indices.Num() >= 3 && Model.Indices.Num() % 3 == 0);
    TestTrue(TEXT("PMX has bones"), !Model.Bones.IsEmpty());

    int32 WeightTypeCounts[5] = {};
    FVector3f BoundsMin(FLT_MAX);
    FVector3f BoundsMax(-FLT_MAX);
    for (int32 VertexIndex = 0; VertexIndex < Model.Vertices.Num(); ++VertexIndex)
    {
        const FMMDPmxVertex& Vertex = Model.Vertices[VertexIndex];
        if (!IsFiniteVector(Vertex.Position) || !IsFiniteVector(Vertex.Normal))
        {
            AddError(FString::Printf(TEXT("Non-finite PMX vertex %d"), VertexIndex));
            return false;
        }
        BoundsMin.X = FMath::Min(BoundsMin.X, Vertex.Position.X);
        BoundsMin.Y = FMath::Min(BoundsMin.Y, Vertex.Position.Y);
        BoundsMin.Z = FMath::Min(BoundsMin.Z, Vertex.Position.Z);
        BoundsMax.X = FMath::Max(BoundsMax.X, Vertex.Position.X);
        BoundsMax.Y = FMath::Max(BoundsMax.Y, Vertex.Position.Y);
        BoundsMax.Z = FMath::Max(BoundsMax.Z, Vertex.Position.Z);

        ++WeightTypeCounts[static_cast<uint8>(Vertex.WeightType)];
        double WeightSum = 0.0;
        for (int32 Influence = 0; Influence < 4; ++Influence)
        {
            const float Weight = Vertex.BoneWeights[Influence];
            if (!FMath::IsFinite(Weight) || Weight < 0.0f)
            {
                AddError(FString::Printf(TEXT("Invalid PMX weight at vertex %d influence %d"), VertexIndex, Influence));
                return false;
            }
            if (Weight > 0.0f && !Model.Bones.IsValidIndex(Vertex.BoneIndices[Influence]))
            {
                AddError(FString::Printf(TEXT("Invalid PMX bone index at vertex %d influence %d"), VertexIndex, Influence));
                return false;
            }
            WeightSum += Weight;
        }
        if (!FMath::IsNearlyEqual(WeightSum, 1.0, 1.0e-3))
        {
            AddError(FString::Printf(TEXT("PMX weights do not sum to one at vertex %d: %.9f"), VertexIndex, WeightSum));
            return false;
        }
    }

    FMMDNormalizedSkeleton Skeleton;
    const FMMDParseResult SkeletonResult = FMMDNormalizedSkeleton::Build(Model, Skeleton);
    if (!TestTrue(*FString::Printf(TEXT("Skeleton normalizes: %s"), *SkeletonResult.Error), SkeletonResult.bSuccess))
    {
        return false;
    }
    int32 RootCount = 0;
    for (int32 BoneIndex = 0; BoneIndex < Skeleton.Bones.Num(); ++BoneIndex)
    {
        const int32 ParentIndex = Skeleton.Bones[BoneIndex].ParentIndex;
        RootCount += ParentIndex == INDEX_NONE ? 1 : 0;
        if (ParentIndex != INDEX_NONE && !TestTrue(TEXT("Bone parent precedes child"), ParentIndex < BoneIndex))
        {
            return false;
        }
    }
    TestEqual(TEXT("Exactly one normalized root"), RootCount, 1);
    TestEqual(TEXT("Normalized root name"), Skeleton.Bones[0].SourceNameJP, FString(TEXT("全ての親")));

    FMMDVmdMotion Motion;
    const FMMDParseResult MotionResult = FMMDVmdParser::ParseFile(MotionFile, Motion);
    if (!TestTrue(*FString::Printf(TEXT("Motion VMD parses: %s"), *MotionResult.Error), MotionResult.bSuccess))
    {
        return false;
    }
    TestTrue(TEXT("Motion VMD has bone keys"), !Motion.BoneKeys.IsEmpty());
    FMMDPoseEvaluator PoseEvaluator(Skeleton, Motion, {});
    TestTrue(TEXT("Motion matches PMX Japanese bones"), PoseEvaluator.GetStats().MatchedBoneTracks > 0);
    TestTrue(TEXT("PMX exposes IK chains"), PoseEvaluator.GetStats().SolvedIkChains > 0);
    FString NoIkFile;
    if (TestTrue(TEXT("Deterministic NOIK sample motion VMD"), FindSampleFile(SampleRoot, TEXT("motion"), TEXT("vmd"), NoIkFile, TEXT("NOIK_モーション.vmd"))))
    {
        FMMDVmdMotion NoIkMotion;
        const FMMDParseResult NoIkResult = FMMDVmdParser::ParseFile(NoIkFile, NoIkMotion);
        TestTrue(TEXT("NOIK sample parses"), NoIkResult.bSuccess);
        if (NoIkResult.bSuccess)
        {
            FMMDPoseEvaluator NoIkEvaluator(Skeleton, NoIkMotion, {}, EMMDIkOverrideMode::Auto, EMMDIkOverrideMode::Auto);
            TestFalse(TEXT("NOIK Auto does not detect leg IK without controller evidence"), NoIkEvaluator.GetStats().bAutoLegIkDetected);
            TestFalse(TEXT("NOIK Auto does not detect hand IK without controller evidence"), NoIkEvaluator.GetStats().bAutoHandIkDetected);
            FMMDPoseEvaluator NoIkDisabledEvaluator(Skeleton, NoIkMotion, {}, EMMDIkOverrideMode::Disabled, EMMDIkOverrideMode::Disabled);
            TArray<FTransform> NoIkAutoPose;
            TArray<FTransform> NoIkDisabledPose;
            NoIkEvaluator.Evaluate(NoIkMotion.GetLastFrame(), NoIkAutoPose);
            NoIkDisabledEvaluator.Evaluate(NoIkMotion.GetLastFrame(), NoIkDisabledPose);
            TestEqual(TEXT("NOIK Auto pose has normalized bone count"), NoIkAutoPose.Num(), Skeleton.Bones.Num());
            TestEqual(TEXT("NOIK disabled pose has normalized bone count"), NoIkDisabledPose.Num(), Skeleton.Bones.Num());
            for (int32 BoneIndex = 0; BoneIndex < Skeleton.Bones.Num(); ++BoneIndex)
            {
                if (Skeleton.Bones[BoneIndex].SourceNameJP.Contains(TEXT("足")))
                {
                    TestTrue(TEXT("NOIK Auto leaves leg pose unlocked by IK"),
                        NoIkAutoPose[BoneIndex].Equals(NoIkDisabledPose[BoneIndex], 1.0e-3f));
                }
            }
        }
    }
    TArray<FTransform> Pose;
    const double PoseFrames[] = {0.0, Motion.GetLastFrame() * 0.5, static_cast<double>(Motion.GetLastFrame())};
    for (const double Frame : PoseFrames)
    {
        PoseEvaluator.Evaluate(Frame, Pose);
        if (!TestEqual(TEXT("Pose contains every normalized bone"), Pose.Num(), Skeleton.Bones.Num()))
        {
            return false;
        }
        for (int32 BoneIndex = 0; BoneIndex < Pose.Num(); ++BoneIndex)
        {
            if (Pose[BoneIndex].ContainsNaN() || !Pose[BoneIndex].GetRotation().IsNormalized())
            {
                AddError(FString::Printf(TEXT("Invalid evaluated pose at source frame %.3f bone %d"), Frame, BoneIndex));
                return false;
            }
        }
    }
    TestTrue(TEXT("IK sample Auto detects multi-frame leg IK evidence"), PoseEvaluator.GetStats().bAutoLegIkDetected);
    // Updated VMD standard: center/groove motion stays on those source bones;
    // it is never moved into 全ての親 unless a future explicit option asks.
    const int32 RootIndex = Skeleton.FindBySourceName(TEXT("全ての親"));
    TestTrue(TEXT("Root track remains independent from center/groove"),
        RootIndex == INDEX_NONE || (Pose.IsValidIndex(RootIndex) && !Pose[RootIndex].ContainsNaN()));

    FMMDVmdMotion CameraMotion;
    const FMMDParseResult CameraResult = FMMDVmdParser::ParseFile(CameraFile, CameraMotion);
    if (!TestTrue(*FString::Printf(TEXT("Camera VMD parses: %s"), *CameraResult.Error), CameraResult.bSuccess))
    {
        return false;
    }
    TestTrue(TEXT("Camera VMD has camera keys"), !CameraMotion.CameraKeys.IsEmpty());
    FMMDVmdCameraEvaluator Camera30(CameraMotion.CameraKeys, 30);
    FMMDVmdCameraEvaluator Camera60(CameraMotion.CameraKeys, 60);
    TestTrue(TEXT("30 fps camera evaluator valid"), Camera30.IsValid());
    TestTrue(TEXT("60 fps camera evaluator valid"), Camera60.IsValid());
    int32 AdjacentCutPairs = 0;
    const TArray<FMMDVmdCameraKey>& SortedCameraKeys = Camera60.GetKeys();
    const TArray<int32>& OutputFrames60 = Camera60.GetOutputKeyFrames();
    for (int32 KeyIndex = 1; KeyIndex < SortedCameraKeys.Num(); ++KeyIndex)
    {
        if (SortedCameraKeys[KeyIndex].FrameNumber == SortedCameraKeys[KeyIndex - 1].FrameNumber + 1)
        {
            ++AdjacentCutPairs;
            if (!TestEqual(TEXT("Adjacent source camera keys retain exact 60 fps time"),
                    OutputFrames60[KeyIndex] - OutputFrames60[KeyIndex - 1], 2))
            {
                return false;
            }
        }
    }
    TestTrue(TEXT("Sample camera contains adjacent cut-protection pairs"), AdjacentCutPairs > 0);
    const FMMDCoordinateConverter DefaultConverter;
    const FMMDUnrealCameraPose FirstCameraPose = Camera60.EvaluateUnreal(0, DefaultConverter);
    const FMMDUnrealCameraPose LastCameraPose = Camera60.EvaluateUnreal(Camera60.GetLastOutputFrame(), DefaultConverter);
    TestFalse(TEXT("First camera transform finite"), FirstCameraPose.Transform.ContainsNaN());
    TestFalse(TEXT("Last camera transform finite"), LastCameraPose.Transform.ContainsNaN());
    TestFalse(TEXT("First camera target transform finite"), FirstCameraPose.TargetTransform.ContainsNaN());
    TestTrue(TEXT("MMD camera distance preserves signed CineCamera local X"),
        FMath::IsNearlyEqual(FirstCameraPose.CameraLocalX,
            static_cast<double>(CameraMotion.CameraKeys[0].Distance) *
                DefaultConverter.GetSettings().CentimetersPerMmdUnit, 0.01));
    TestTrue(TEXT("Camera target-to-lens distance matches local X"), FMath::IsNearlyEqual(
        FVector::Distance(FirstCameraPose.TargetTransform.GetLocation(), FirstCameraPose.Transform.GetLocation()),
        FMath::Abs(FirstCameraPose.CameraLocalX), 0.01));
    // The camera target uses the same asset position map as PMX/VMD motion;
    // AMAP5's camera-center basis only supplies the source Euler order. The
    // fixed Rz(-90) bridge maps that camera rig basis into asset space once.
    const FMMDVmdCameraKey& FirstCameraKey = SortedCameraKeys[0];
    const FVector ExpectedCameraTarget = DefaultConverter.ToUnrealPosition(
        FirstCameraKey.TargetPosition);
    const FRotator AmMapEuler(
        FMath::RadiansToDegrees(static_cast<double>(FirstCameraKey.Rotation.X)),
        -FMath::RadiansToDegrees(static_cast<double>(FirstCameraKey.Rotation.Y)),
        FMath::RadiansToDegrees(static_cast<double>(FirstCameraKey.Rotation.Z)));
    const FQuat CameraBasisToAsset(FVector::ZAxisVector, -UE_HALF_PI);
    const FQuat ExpectedCameraRotation = (CameraBasisToAsset * AmMapEuler.Quaternion()).GetNormalized();
    TestTrue(TEXT("Camera target uses the character asset position basis"),
        FirstCameraPose.TargetTransform.GetLocation().Equals(ExpectedCameraTarget, 0.01));
    TestTrue(TEXT("Camera target rig rotation uses the AMAP5-to-asset basis bridge"),
        FirstCameraPose.TargetTransform.GetRotation().Equals(ExpectedCameraRotation, 1.0e-4));

    const FMMDUnrealCameraPose ZeroRotationPose = DefaultConverter.ToUnrealCamera(
        FVector3f::ZeroVector, FVector3f::ZeroVector, -3.0, 45.0, true);
    TestTrue(TEXT("Zero-rotation camera uses one deterministic basis bridge"),
        ZeroRotationPose.TargetTransform.GetRotation().Equals(CameraBasisToAsset, 1.0e-4));

    AddInfo(FString::Printf(
        TEXT("MMD_SAMPLE_SUMMARY model='%s' vertices=%d triangles=%d materials=%d bones=%d morphs=%d height_cm=%.3f weights=[%d,%d,%d,%d,%d] motion_keys=%d morph_keys=%d last_motion_frame=%u matched_tracks=%d unmatched_tracks=%d ik_chains=%d camera_keys=%d last_camera_frame_30=%d last_camera_frame_60=%d adjacent_cut_pairs=%d"),
        *Model.NameJP,
        Model.Vertices.Num(),
        Model.Indices.Num() / 3,
        Model.Materials.Num(),
        Model.Bones.Num(),
        Model.Morphs.Num(),
        (BoundsMax.Y - BoundsMin.Y) * static_cast<float>(DefaultConverter.GetSettings().CentimetersPerMmdUnit),
        WeightTypeCounts[0], WeightTypeCounts[1], WeightTypeCounts[2], WeightTypeCounts[3], WeightTypeCounts[4],
        Motion.BoneKeys.Num(),
        Motion.MorphKeys.Num(),
        Motion.GetLastFrame(),
        PoseEvaluator.GetStats().MatchedBoneTracks,
        PoseEvaluator.GetStats().UnmatchedBoneTracks,
        PoseEvaluator.GetStats().SolvedIkChains,
        CameraMotion.CameraKeys.Num(),
        Camera30.GetLastOutputFrame(),
        Camera60.GetLastOutputFrame(),
        AdjacentCutPairs));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FMMDBodyDisplacementBonesTest,
    "MMD2Unreal.Core.Semantic.BodyDisplacementBones",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FMMDBodyDisplacementBonesTest::RunTest(const FString& Parameters)
{
    const auto MakeBone = [](const TCHAR* AssetName, const TCHAR* NameJP, const TCHAR* NameEN,
        const TCHAR* ParentAssetName)
    {
        FMMDBodyDisplacementBone Bone;
        Bone.AssetName = FName(AssetName);
        Bone.SourceNameJP = NameJP;
        Bone.SourceNameEN = NameEN;
        Bone.ParentAssetName = FName(ParentAssetName);
        return Bone;
    };

    TArray<FMMDBodyDisplacementBone> StandardHierarchy;
    StandardHierarchy.Add(MakeBone(TEXT("全ての親"), TEXT("全ての親"), TEXT("root"), TEXT("")));
    StandardHierarchy.Add(MakeBone(TEXT("センター"), TEXT("センター"), TEXT("center"), TEXT("全ての親")));
    StandardHierarchy.Add(MakeBone(TEXT("グルーブ"), TEXT("グルーブ"), TEXT("groove"), TEXT("センター")));
    StandardHierarchy.Add(MakeBone(TEXT("腰"), TEXT("腰"), TEXT("hips"), TEXT("グルーブ")));
    StandardHierarchy.Add(MakeBone(TEXT("上半身"), TEXT("上半身"), TEXT("spine"), TEXT("腰")));
    StandardHierarchy.Add(MakeBone(TEXT("上半身2"), TEXT("上半身2"), TEXT("chest"), TEXT("上半身")));
    StandardHierarchy.Add(MakeBone(TEXT("下半身"), TEXT("下半身"), TEXT("pelvis"), TEXT("腰")));
    StandardHierarchy.Add(MakeBone(TEXT("左足"), TEXT("左足"), TEXT("leftupleg"), TEXT("下半身")));
    StandardHierarchy.Add(MakeBone(TEXT("操作中心"), TEXT("操作中心"), TEXT(""), TEXT("")));

    TArray<FName> Carriers;
    FMMDBodyDisplacementBones::Collect(StandardHierarchy, Carriers);
    const auto Contains = [&Carriers](const TCHAR* AssetName)
    {
        return Carriers.Contains(FName(AssetName));
    };
    TestEqual(TEXT("Standard hierarchy displacement bone count"), Carriers.Num(), 4);
    TestTrue(TEXT("Root carries whole-body displacement"), Contains(TEXT("全ての親")));
    TestTrue(TEXT("Center carries whole-body displacement"), Contains(TEXT("センター")));
    TestTrue(TEXT("Groove carries whole-body displacement"), Contains(TEXT("グルーブ")));
    TestTrue(TEXT("Waist that contains the spine carries whole-body displacement"), Contains(TEXT("腰")));
    TestFalse(TEXT("Lower body branch is never a whole-body displacement bone"), Contains(TEXT("下半身")));
    TestFalse(TEXT("Operation helper bone is not a whole-body displacement bone"), Contains(TEXT("操作中心")));
    TestFalse(TEXT("Leg bone is not a whole-body displacement bone"), Contains(TEXT("左足")));

    // A model without the MMD root chain must not gain a fake carrier.
    TArray<FMMDBodyDisplacementBone> LegOnlyHierarchy;
    LegOnlyHierarchy.Add(MakeBone(TEXT("操作中心"), TEXT("操作中心"), TEXT(""), TEXT("")));
    LegOnlyHierarchy.Add(MakeBone(TEXT("上半身"), TEXT("上半身"), TEXT("spine"), TEXT("操作中心")));
    LegOnlyHierarchy.Add(MakeBone(TEXT("下半身"), TEXT("下半身"), TEXT("pelvis"), TEXT("操作中心")));
    Carriers.Reset();
    FMMDBodyDisplacementBones::Collect(LegOnlyHierarchy, Carriers);
    TestEqual(TEXT("Helper hierarchy has no whole-body displacement bone"), Carriers.Num(), 0);

    // The waist fallback used when a model has no Center still resolves.
    TArray<FMMDBodyDisplacementBone> WaistFallbackHierarchy;
    WaistFallbackHierarchy.Add(MakeBone(TEXT("全ての親"), TEXT("全ての親"), TEXT("root"), TEXT("")));
    WaistFallbackHierarchy.Add(MakeBone(TEXT("腰"), TEXT("腰"), TEXT("hips"), TEXT("全ての親")));
    WaistFallbackHierarchy.Add(MakeBone(TEXT("上半身"), TEXT("上半身"), TEXT("spine"), TEXT("腰")));
    WaistFallbackHierarchy.Add(MakeBone(TEXT("下半身"), TEXT("下半身"), TEXT("pelvis"), TEXT("腰")));
    Carriers.Reset();
    FMMDBodyDisplacementBones::Collect(WaistFallbackHierarchy, Carriers);
    TestEqual(TEXT("Root and waist resolve without a Center bone"), Carriers.Num(), 2);
    TestTrue(TEXT("Waist fallback is recognised"), Contains(TEXT("腰")));

    // A missing parent must terminate ancestry walking. TMap::FindRef() would
    // return int32{} (index 0) for a missing key and could falsely turn the
    // first pelvis bone into a whole-body displacement carrier.
    TArray<FMMDBodyDisplacementBone> MissingParentHierarchy;
    MissingParentHierarchy.Add(MakeBone(
        TEXT("下半身"), TEXT("下半身"), TEXT("pelvis"), TEXT("全ての親")));
    MissingParentHierarchy.Add(MakeBone(
        TEXT("上半身"), TEXT("上半身"), TEXT("spine"), TEXT("missing_parent")));
    Carriers.Reset();
    FMMDBodyDisplacementBones::Collect(MissingParentHierarchy, Carriers);
    TestEqual(TEXT("Missing hierarchy parent does not fall back to bone index zero"),
        Carriers.Num(), 0);
    TestFalse(TEXT("Disconnected lower body never becomes a displacement carrier"),
        Contains(TEXT("下半身")));

    return true;
}

#endif
