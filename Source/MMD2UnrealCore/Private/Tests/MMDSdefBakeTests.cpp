#if WITH_DEV_AUTOMATION_TESTS
#include "Misc/AutomationTest.h"
#include "PMX/MMDPmxSdefBake.h"
#include <limits>

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMMDSdefBakeTest, "MMD2Unreal.V3.Sdef.Bake",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FMMDSdefBakeTest::RunTest(const FString&)
{
    TArray<MMD::FMMDPmxSdefBakeVertex> Inputs;
    for (int32 Index = 0; Index < 3; ++Index)
    {
        auto& V = Inputs.AddDefaulted_GetRef();
        V.RenderVertexIndex = Index; V.Bone0 = 0; V.Bone1 = 1;
        V.Position = FVector3f(3, 2, -1); V.Normal = FVector3f(0, 0, 1);
        V.C = FVector3f(1, -2, 1); V.R0 = FVector3f(0.2f, 0.4f, 0);
        V.R1 = FVector3f(-0.3f, 0, 0.5f);
        V.SourceWeight = Index == 0 ? 0.35f : Index == 1 ? 0.5f : 1.0f;
        V.NativeWeight = FMath::RoundToInt(V.SourceWeight * 65535.0f) / 65535.0f;
        V.Bone1Pivot = FVector(0, 4, 1);
    }
    const auto Result = MMD::BakeSdefToNativeDeformation(Inputs);
    if (!TestTrue(TEXT("Bake succeeds"), Result.bSuccess)) return false;
    TestEqual(TEXT("Every render corner validated"), Result.ValidatedVertexCount, 3);
    TestEqual(TEXT("26 signed directions and five angles"), Result.Samples.Num(), 130);
    TestTrue(TEXT("Float morph storage keeps sampled position error below 0.001 cm"), Result.MaxSamplePositionError < 0.001);
    const FTransform Common(FQuat(FVector(1, 2, 3).GetSafeNormal(), 1.1), FVector(17, -9, 3));
    double MaxCommonError = 0;
    for (const auto& Sample : Result.Samples)
    {
        for (const auto& Input : Inputs)
        {
            const auto* Delta = Sample.Deltas.FindByPredicate([&Input](const auto& D)
                { return D.VertexIndex == Input.RenderVertexIndex; });
            const FVector DP = Delta ? FVector(Delta->Position) : FVector::ZeroVector;
            const FVector DN = Delta ? FVector(Delta->Normal) : FVector::ZeroVector;
            const FVector P(Input.Position), N(Input.Normal);
            const FTransform B(Sample.Rotation, Input.Bone1Pivot - Sample.Rotation.RotateVector(Input.Bone1Pivot));
            FVector ExactP, ExactN;
            MMD::EvaluateSdefReference(Input, Common, B * Common, ExactP, ExactN);
            const FVector ActualP = Common.TransformPosition((P + DP) * Input.NativeWeight +
                B.TransformPosition(P + DP) * (1.0 - Input.NativeWeight));
            const FVector ActualN = Common.TransformVector((N + DN) * Input.NativeWeight +
                B.TransformVector(N + DN) * (1.0 - Input.NativeWeight)).GetSafeNormal();
            MaxCommonError = FMath::Max(MaxCommonError, FVector::Distance(ActualP, ExactP));
            TestTrue(TEXT("Native morph normal agrees at sampled pose"), ActualN.Equals(ExactN, 1.e-4));
        }
    }
    TestTrue(TEXT("Common rigid motion commutes with the bake"), MaxCommonError < 0.001);
    auto Compressed = Result;
    if (!TestTrue(TEXT("Sample compression succeeds"), MMD::CompressSdefCorrectiveSamples(Compressed))) return false;
    TestEqual(TEXT("Compression retains all pose anchors"), Compressed.Samples.Num(), Result.Samples.Num());
    TestTrue(TEXT("Shared bases reduce native Morph count"), Compressed.BasisMorphs.Num() < Result.Samples.Num());
    for (int32 SampleIndex = 0; SampleIndex < Result.Samples.Num(); ++SampleIndex)
    {
        const auto& Anchor = Compressed.Samples[SampleIndex];
        TestEqual(TEXT("Every anchor maps to every basis"), Anchor.BasisWeights.Num(), Compressed.BasisMorphs.Num());
        for (const float Weight : Anchor.BasisWeights)
            TestTrue(TEXT("Basis weights stay in the native render range"), FMath::IsFinite(Weight) && FMath::Abs(Weight) <= 1.0f);
        for (const auto& Input : Inputs)
        {
            FVector Position = FVector::ZeroVector, Normal = FVector::ZeroVector;
            for (int32 BasisIndex = 0; BasisIndex < Compressed.BasisMorphs.Num(); ++BasisIndex)
            {
                const auto* Delta = Compressed.BasisMorphs[BasisIndex].Deltas.FindByPredicate([&Input](const auto& D)
                    { return D.VertexIndex == Input.RenderVertexIndex; });
                if (Delta)
                {
                    Position += FVector(Delta->Position) * Anchor.BasisWeights[BasisIndex];
                    Normal += FVector(Delta->Normal) * Anchor.BasisWeights[BasisIndex];
                }
            }
            const auto* Original = Result.Samples[SampleIndex].Deltas.FindByPredicate([&Input](const auto& D)
                { return D.VertexIndex == Input.RenderVertexIndex; });
            TestTrue(TEXT("Float basis reconstruction preserves sampled position"),
                Position.Equals(Original ? FVector(Original->Position) : FVector::ZeroVector, 0.01));
            TestTrue(TEXT("Float basis reconstruction preserves sampled normal"),
                Normal.Equals(Original ? FVector(Original->Normal) : FVector::ZeroVector, 0.001));
        }
    }
    TestTrue(TEXT("Compression rejects invalid bounds"), !MMD::CompressSdefCorrectiveSamples(Compressed, -1.0, 0.001));
    MMD::FMMDPmxSdefBakeResult PairSamples;
    PairSamples.bSuccess = true;
    for (int32 SampleIndex = 0; SampleIndex < 4; ++SampleIndex)
    {
        auto& Sample = PairSamples.Samples.AddDefaulted_GetRef();
        Sample.Bones = SampleIndex < 2 ? FIntPoint(0, 1) : FIntPoint(2, 3);
        Sample.Rotation = FQuat::Identity;
        auto& Delta = Sample.Deltas.AddDefaulted_GetRef();
        Delta.VertexIndex = SampleIndex < 2 ? 10 : 20;
        // Normal-only basis entries must survive native materialization too.
        Delta.Normal = FVector3f(0, 0, SampleIndex % 2 == 0 ? 0.01f : 0.02f);
    }
    TestTrue(TEXT("Independent normal-only pairs compress"), MMD::CompressSdefCorrectiveSamples(PairSamples));
    TestEqual(TEXT("Each bone pair keeps its own basis"), PairSamples.BasisMorphs.Num(), 2);
    TestTrue(TEXT("Normal-only data is retained"), PairSamples.BasisMorphs[0].Deltas[0].Position.IsZero() &&
        !PairSamples.BasisMorphs[0].Deltas[0].Normal.IsZero());
    TArray<FQuat> Rotations;
    for (const auto& Sample : Result.Samples) Rotations.Add(Sample.Rotation);
    TArray<float> Weights, Negated;
    MMD::EvaluateSdefCorrectiveWeights(FQuat::Identity, Rotations, Weights);
    for (float W : Weights) TestEqual(TEXT("Rest pose has no correction"), W, 0.0f);
    for (int32 Index = 0; Index < Rotations.Num(); ++Index)
    {
        MMD::EvaluateSdefCorrectiveWeights(Rotations[Index], Rotations, Weights);
        MMD::EvaluateSdefCorrectiveWeights(Rotations[Index] * -1.0, Rotations, Negated);
        TestEqual(TEXT("Sample interpolates exactly"), Weights[Index], 1.0f);
        TestTrue(TEXT("Quaternion sign does not alter curves"), Weights == Negated);
    }
    // Unsampled, coupled rotations must have bounded finite weights, not NaNs
    // or a forced full-strength nearest sample near the reference pose.
    for (double Angle : {0.001, 0.25, 0.77, 1.43, 2.5, 3.141592653589793})
    {
        MMD::EvaluateSdefCorrectiveWeights(FQuat(FVector(1, 0.4, -0.7).GetSafeNormal(), Angle), Rotations, Weights);
        float Sum = 0;
        for (float W : Weights) { TestTrue(TEXT("Finite nonnegative curve"), FMath::IsFinite(W) && W >= 0 && W <= 1); Sum += W; }
        TestTrue(TEXT("No overweight correction"), Sum <= 1.00001f);
    }
    MMD::FMMDPmxSdefBakeOptions Invalid; Invalid.SampleRotationStep = 0;
    TestFalse(TEXT("Zero step fails"), MMD::BakeSdefToNativeDeformation(Inputs, Invalid).bSuccess);
    Invalid.SampleRotationStep = std::numeric_limits<float>::quiet_NaN();
    TestFalse(TEXT("NaN step fails"), MMD::BakeSdefToNativeDeformation(Inputs, Invalid).bSuccess);
    MMD::FMMDPmxSdefBakeOptions Budget;
    Budget.MaxCandidateDeltas = 1;
    const auto OverBudget = MMD::BakeSdefToNativeDeformation(Inputs, Budget);
    TestTrue(TEXT("Delta budget failure is explicit"), OverBudget.Failure == MMD::EMMDPmxSdefBakeFailure::ResourceBudget);
    TestTrue(TEXT("Budget failure produces no samples"), OverBudget.Samples.IsEmpty());
    Budget.MaxCandidateDeltas = 8000000; Budget.MaxCorrectiveSamples = 1;
    TestFalse(TEXT("Sample count budget is enforced"), MMD::BakeSdefToNativeDeformation(Inputs, Budget).bSuccess);
    // Sour uses 32 ordered SDEF bone pairs: 4,160 samples at the default
    // resolution, just above the former 4,096-sample limit.
    TArray<MMD::FMMDPmxSdefBakeVertex> ManyPairs;
    for (int32 Index = 0; Index < 32; ++Index)
    {
        auto V = Inputs[0];
        V.RenderVertexIndex = Index;
        V.Bone0 = Index * 2;
        V.Bone1 = Index * 2 + 1;
        ManyPairs.Add(V);
    }
    Budget.MaxCorrectiveSamples = 4096;
    const auto OldLimit = MMD::BakeSdefToNativeDeformation(ManyPairs, Budget);
    TestTrue(TEXT("32 pairs reproduce the former sample budget failure"),
        OldLimit.Failure == MMD::EMMDPmxSdefBakeFailure::ResourceBudget && OldLimit.Samples.IsEmpty());
    const auto ManyPairResult = MMD::BakeSdefToNativeDeformation(ManyPairs);
    TestTrue(TEXT("Default budget accepts 32 SDEF pairs"), ManyPairResult.bSuccess);
    TestEqual(TEXT("32 pairs retain the full sampling resolution"), ManyPairResult.CorrectiveSampleCount, 4160);
    Rotations[0] = FQuat(0, 0, 0, 0);
    MMD::EvaluateSdefCorrectiveWeights(FQuat(FVector::UpVector, 0.5), Rotations, Weights);
    for (float W : Weights) TestEqual(TEXT("Invalid recipe clears every output"), W, 0.0f);
    Inputs[1].RenderVertexIndex = Inputs[0].RenderVertexIndex;
    const auto Bad = MMD::BakeSdefToNativeDeformation(Inputs);
    TestFalse(TEXT("Duplicate render index rejected"), Bad.bSuccess);
    TestTrue(TEXT("Failure is atomic"), Bad.Samples.IsEmpty());
    Inputs.Reset();
    TestTrue(TEXT("BDEF/QDEF-only meshes need no SDEF data"), MMD::BakeSdefToNativeDeformation(Inputs).bSuccess);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMMDSdefRepresentabilityTest,
    "MMD2Unreal.V3.Sdef.Representability", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FMMDSdefRepresentabilityTest::RunTest(const FString&)
{
    MMD::FMMDPmxSdefBakeVertex Vertex;
    Vertex.Position = FVector3f(1, 0, 0); Vertex.Normal = FVector3f(0, 0, 1);
    Vertex.SourceWeight = Vertex.NativeWeight = 0.5f;
    const FTransform HalfTurn(FQuat(FVector::UpVector, PI));
    FVector ExactP, ExactN;
    MMD::EvaluateSdefReference(Vertex, FTransform::Identity, HalfTurn, ExactP, ExactN);
    // Equal-weight I + Rz(180) has rank one. No pre-skin displacement
    // restores a nonzero XY position after this linear map.
    const FVector ArbitraryMorphedPosition(15, 37, 0);
    const FVector NativeP = (ArbitraryMorphedPosition + HalfTurn.TransformPosition(ArbitraryMorphedPosition)) * 0.5;
    TestTrue(TEXT("SDEF preserves unit radius at half turn"), FMath::IsNearlyEqual(ExactP.Size(), 1.0));
    TestTrue(TEXT("Singular native blend erases the plane"), NativeP.IsNearlyZero(1.e-6));
    TestTrue(TEXT("Native corrective architecture cannot claim exact universal SDEF"), FVector::Distance(NativeP, ExactP) > 0.999);
    return true;
}
#endif
