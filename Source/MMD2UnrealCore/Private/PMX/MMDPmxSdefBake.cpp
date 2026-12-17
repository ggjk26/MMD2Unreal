#include "PMX/MMDPmxSdefBake.h"

namespace
{
bool FiniteVector(const FVector3f& V)
{
    return FMath::IsFinite(V.X) && FMath::IsFinite(V.Y) && FMath::IsFinite(V.Z);
}

// Invert the weighted rotation as a linear map. InverseTransformVector on
// either bone is not the inverse of linear blend skinning.
bool InverseBlend(const FQuat& R, double W, const FVector& V, FVector& Out)
{
    const FVector X = FVector::ForwardVector * W + R.RotateVector(FVector::ForwardVector) * (1.0 - W);
    const FVector Y = FVector::RightVector * W + R.RotateVector(FVector::RightVector) * (1.0 - W);
    const FVector Z = FVector::UpVector * W + R.RotateVector(FVector::UpVector) * (1.0 - W);
    const double Det = FVector::DotProduct(X, FVector::CrossProduct(Y, Z));
    if (!FMath::IsFinite(Det) || FMath::Abs(Det) < 1.e-4) return false;
    Out = FVector(FVector::DotProduct(V, FVector::CrossProduct(Y, Z)),
        FVector::DotProduct(V, FVector::CrossProduct(Z, X)),
        FVector::DotProduct(V, FVector::CrossProduct(X, Y))) / Det;
    return !Out.ContainsNaN();
}
}

void MMD::EvaluateSdefReference(const FMMDPmxSdefBakeVertex& V,
    const FTransform& A, const FTransform& B, FVector& Position, FVector& Normal)
{
    const double W = V.SourceWeight;
    const FQuat QA = A.GetRotation().GetNormalized();
    FQuat QB = B.GetRotation().GetNormalized();
    if ((QA | QB) < 0.0) QB = QB * -1.0;
    const FQuat R = (QA * W + QB * (1.0 - W)).GetNormalized();
    const FVector C(V.C), R0(V.R0), R1(V.R1);
    const FVector RW = R0 * W + R1 * (1.0 - W);
    Position = R.RotateVector(FVector(V.Position) - C) +
        A.TransformPosition(C + (R0 - RW) * 0.5) * W +
        B.TransformPosition(C + (R1 - RW) * 0.5) * (1.0 - W);
    Normal = R.RotateVector(FVector(V.Normal)).GetSafeNormal();
}

MMD::FMMDPmxSdefBakeResult MMD::BakeSdefToNativeDeformation(
    TConstArrayView<FMMDPmxSdefBakeVertex> Vertices, const FMMDPmxSdefBakeOptions& Options)
{
    FMMDPmxSdefBakeResult Result;
    if (!FMath::IsFinite(Options.SampleRotationStep) || Options.SampleRotationStep < 15.0f ||
        !FMath::IsFinite(Options.MaxRotationDegrees) || Options.MaxRotationDegrees > 150.0f ||
        Options.MaxRotationDegrees < Options.SampleRotationStep ||
        Options.MaxCandidateDeltas < 0 || Options.MaxCorrectiveSamples < 0)
    {
        Result.Failure = EMMDPmxSdefBakeFailure::InvalidOptions;
        Result.Warnings.Add(TEXT("SDEF bake requires a finite step >= 15 degrees and step <= maximum <= 150 degrees, and nonnegative resource budgets."));
        return Result;
    }
    TMap<FIntPoint, TArray<int32>> Groups;
    TArray<FIntPoint> Pairs;
    TSet<int32> Seen;
    for (int32 Index = 0; Index < Vertices.Num(); ++Index)
    {
        const FMMDPmxSdefBakeVertex& Input = Vertices[Index];
        const FMMDPmxSdefBakeVertex& V = Input;
        if (V.RenderVertexIndex < 0 || Seen.Contains(V.RenderVertexIndex) || V.Bone0 < 0 || V.Bone1 < 0 ||
            !FiniteVector(V.Position) || !FiniteVector(V.Normal) ||
            !FiniteVector(V.C) || !FiniteVector(V.R0) || !FiniteVector(V.R1) ||
            Input.Bone1Pivot.ContainsNaN() || !FMath::IsFinite(V.SourceWeight) ||
            V.SourceWeight < 0 || V.SourceWeight > 1 || !FMath::IsFinite(Input.NativeWeight) ||
            Input.NativeWeight < 0 || Input.NativeWeight > 1)
        {
            Result.Failure = EMMDPmxSdefBakeFailure::InvalidVertex;
            Result.Warnings.Add(FString::Printf(TEXT("Invalid SDEF bake vertex at input %d; no corrective data was generated."), Index));
            return Result;
        }
        Seen.Add(V.RenderVertexIndex);
        if (V.Bone0 == V.Bone1) continue;
        const FIntPoint Pair(V.Bone0, V.Bone1);
        if (!Groups.Contains(Pair)) Pairs.Add(Pair);
        Groups.FindOrAdd(Pair).Add(Index);
    }
    if (Options.bGenerateCorrectiveData)
    {
        const int32 Steps = FMath::CeilToInt(Options.MaxRotationDegrees / Options.SampleRotationStep);
        const int64 SamplesPerPair = 26 * Steps;
        int64 ActiveVertices = 0;
        for (const FIntPoint& Pair : Pairs) ActiveVertices += Groups.FindChecked(Pair).Num();
        if (SamplesPerPair * ActiveVertices > Options.MaxCandidateDeltas ||
            SamplesPerPair * Pairs.Num() > Options.MaxCorrectiveSamples)
        {
            Result.Failure = EMMDPmxSdefBakeFailure::ResourceBudget;
            Result.Warnings.Add(FString::Printf(
                TEXT("SDEF candidate exceeds the configured budget: deltas=%lld/%lld samples=%lld/%d bonePairs=%d; no samples were generated."),
                SamplesPerPair * ActiveVertices, Options.MaxCandidateDeltas,
                SamplesPerPair * Pairs.Num(), Options.MaxCorrectiveSamples, Pairs.Num()));
            return Result;
        }
        // The 26 directions cover signed principal axes and combined rotations.
        // 180-degree 50/50 LBS is singular and cannot be repaired by a pre-skin morph.
        for (const FIntPoint& Pair : Pairs)
        {
            for (int32 X = -1; X <= 1; ++X)
            for (int32 Y = -1; Y <= 1; ++Y)
            for (int32 Z = -1; Z <= 1; ++Z)
            {
                if (X == 0 && Y == 0 && Z == 0) continue;
                const FVector Axis = FVector(X, Y, Z).GetSafeNormal();
                for (int32 Step = 1; Step <= Steps; ++Step)
                {
                    FMMDPmxSdefCorrectiveSample Sample;
                    Sample.Bones = Pair;
                    Sample.Rotation = FQuat(Axis, FMath::DegreesToRadians(
                        FMath::Min(Step * Options.SampleRotationStep, Options.MaxRotationDegrees)));
                    for (const int32 Index : Groups.FindChecked(Pair))
                    {
                        const FMMDPmxSdefBakeVertex& Input = Vertices[Index];
                        const FMMDPmxSdefBakeVertex& V = Input;
                        const double W = Input.NativeWeight;
                        const FVector P(V.Position), N(V.Normal);
                        const FTransform B(Sample.Rotation,
                            Input.Bone1Pivot - Sample.Rotation.RotateVector(Input.Bone1Pivot));
                        FVector ExactP, ExactN;
                        EvaluateSdefReference(V, FTransform::Identity, B, ExactP, ExactN);
                        const FVector LinearP = P * W + B.TransformPosition(P) * (1.0 - W);
                        const FVector LinearN = N * W + B.TransformVector(N) * (1.0 - W);
                        FVector DP, DN;
                        if (!InverseBlend(Sample.Rotation, W, ExactP - LinearP, DP) ||
                            !InverseBlend(Sample.Rotation, W, ExactN - LinearN, DN))
                        {
                            Result.Samples.Reset();
                            Result.Failure = EMMDPmxSdefBakeFailure::SingularTransform;
                            Result.Warnings.Add(TEXT("SDEF bake encountered a singular or non-finite skin transform; no samples were committed."));
                            return Result;
                        }
                        FMMDPmxSdefCorrectiveDelta Delta;
                        Delta.VertexIndex = V.RenderVertexIndex;
                        Delta.Position = FVector3f(DP);
                        Delta.Normal = FVector3f(DN);
                        if (!FiniteVector(Delta.Position) || !FiniteVector(Delta.Normal))
                        {
                            Result.Samples.Reset();
                            Result.Failure = EMMDPmxSdefBakeFailure::NonFiniteDelta;
                            Result.Warnings.Add(TEXT("SDEF corrective exceeds finite native morph storage; no samples were committed."));
                            return Result;
                        }
                        const FVector Reconstructed = (P + FVector(Delta.Position)) * W +
                            B.TransformPosition(P + FVector(Delta.Position)) * (1.0 - W);
                        Result.MaxSamplePositionError = FMath::Max(Result.MaxSamplePositionError,
                            FVector::Distance(Reconstructed, ExactP));
                        const FVector MorphedN = N + FVector(Delta.Normal);
                        const FVector ReconstructedN = (MorphedN * W + B.TransformVector(MorphedN) * (1.0 - W)).GetSafeNormal();
                        Result.MaxSampleNormalVectorError = FMath::Max(Result.MaxSampleNormalVectorError,
                            FVector::Distance(ReconstructedN, ExactN));
                        if (!Delta.Position.IsNearlyZero(1.e-6f) || !Delta.Normal.IsNearlyZero(1.e-6f))
                            Sample.Deltas.Add(Delta);
                    }
                    // Keep zero-delta poses as interpolation anchors too.
                    Result.Samples.Add(MoveTemp(Sample));
                }
            }
        }
    }
    Result.ValidatedVertexCount = Vertices.Num();
    Result.CorrectiveSampleCount = Result.Samples.Num();
    Result.bSuccess = true;
    return Result;
}

void MMD::EvaluateSdefCorrectiveWeights(const FQuat& Rotation,
    TConstArrayView<FQuat> Samples, TArray<float>& OutWeights)
{
    OutWeights.Init(0.0f, Samples.Num());
    if (Rotation.ContainsNaN() || Rotation.SizeSquared() < UE_SMALL_NUMBER) return;
    for (const FQuat& Sample : Samples)
        if (Sample.ContainsNaN() || FMath::Abs(Sample.SizeSquared() - 1.0) > 1.e-4) return;
    const FQuat Q = Rotation.GetNormalized();
    auto Distance = [&Q](const FQuat& Target)
    {
        // Squared chord distance on the quaternion hemisphere; sign invariant.
        return FMath::Max(0.0, 1.0 - FMath::Abs(Q | Target));
    };
    const double RestDistance = Distance(FQuat::Identity);
    if (RestDistance < 1.e-10) return;
    // Smooth compact support, including the reference pose. Unlike selecting
    // only the nearest few poses this does not jump at neighbor boundaries.
    constexpr double Radius = 0.1339745962155614; // 60 degrees in quaternion chord space
    auto Kernel = [](double D)
    {
        constexpr double R = 0.1339745962155614;
        const double T = FMath::Max(0.0, 1.0 - D / R);
        return T * T / FMath::Max(D * D, 1.e-20);
    };
    double Sum = Kernel(RestDistance);
    for (int32 Index = 0; Index < Samples.Num(); ++Index)
    {
        const double D = Distance(Samples[Index]);
        if (D < 1.e-10)
        {
            OutWeights.Init(0.0f, Samples.Num());
            OutWeights[Index] = 1.0f;
            return;
        }
        if (D < Radius)
        {
            OutWeights[Index] = static_cast<float>(Kernel(D));
            Sum += OutWeights[Index];
        }
    }
    if (Sum > UE_SMALL_NUMBER)
        for (float& W : OutWeights) W = static_cast<float>(W / Sum);
}
