#pragma once

#include "CoreMinimal.h"

namespace MMD
{
    struct FMMDPmxSdefBakeOptions
    {
        float SampleRotationStep = 30.0f;
        float MaxRotationDegrees = 150.0f;
        bool bGenerateCorrectiveData = true;
        int64 MaxCandidateDeltas = 32000000;
        int32 MaxCorrectiveSamples = 32768;
    };

    // Experimental derived input, in UE reference component-space centimeters.
    // These are final LOD render indices and normalized mesh bone indices, never
    // original PMX indices. NativeWeight includes section-local bone remapping.
    struct FMMDPmxSdefBakeVertex
    {
        int32 RenderVertexIndex = INDEX_NONE;
        int32 Bone0 = INDEX_NONE;
        int32 Bone1 = INDEX_NONE;
        FVector3f Position = FVector3f::ZeroVector;
        FVector3f Normal = FVector3f::UpVector;
        FVector3f C = FVector3f::ZeroVector;
        FVector3f R0 = FVector3f::ZeroVector;
        FVector3f R1 = FVector3f::ZeroVector;
        float SourceWeight = 1.0f;
        float NativeWeight = 1.0f;
        FVector Bone1Pivot = FVector::ZeroVector;
    };

    struct FMMDPmxSdefCorrectiveDelta
    {
        int32 VertexIndex = INDEX_NONE;
        FVector3f Position = FVector3f::ZeroVector;
        FVector3f Normal = FVector3f::ZeroVector;
    };

    struct FMMDPmxSdefCorrectiveSample
    {
        FIntPoint Bones = FIntPoint(INDEX_NONE, INDEX_NONE);
        FQuat Rotation = FQuat::Identity;
        TArray<FMMDPmxSdefCorrectiveDelta> Deltas;
        // Compressed recipes retain every pose anchor and project its weight
        // onto the basis Morphs belonging to this bone pair.
        TArray<float> BasisWeights;
    };

    enum class EMMDPmxSdefBakeFailure : uint8
    {
        None, InvalidOptions, InvalidVertex, ResourceBudget,
        SingularTransform, NonFiniteDelta
    };

    struct FMMDPmxSdefBakeResult
    {
        bool bSuccess = false;
        EMMDPmxSdefBakeFailure Failure = EMMDPmxSdefBakeFailure::None;
        int32 ValidatedVertexCount = 0;
        int32 CorrectiveSampleCount = 0;
        double MaxSamplePositionError = 0.0;
        double MaxSampleNormalVectorError = 0.0;
        TArray<FMMDPmxSdefCorrectiveSample> Samples;
        TArray<FMMDPmxSdefCorrectiveSample> BasisMorphs;
        bool bCompressed = false;
        double MaxCompressionPositionError = 0.0;
        double MaxCompressionNormalError = 0.0;
        TArray<FString> Warnings;
    };

    // Internal reference matching existing M2U hemisphere-corrected NLERP.
    // Independent MMD agreement is not established by this candidate test.
    MMD2UNREALCORE_API void EvaluateSdefReference(
        const FMMDPmxSdefBakeVertex& Vertex, const FTransform& A,
        const FTransform& B, FVector& Position, FVector& Normal);

    // Experimental candidate only, not connected to production import/runtime.
    // Returns reference-space morph deltas, before native linear skinning.
    // Empty input succeeds. Invalid input fails atomically without sample data.
    MMD2UNREALCORE_API FMMDPmxSdefBakeResult BakeSdefToNativeDeformation(
        TConstArrayView<FMMDPmxSdefBakeVertex> Vertices,
        const FMMDPmxSdefBakeOptions& Options = FMMDPmxSdefBakeOptions());

    // Per-pair rank reduction, verified against float Morph/weight storage.
    // Keeps the original pose interpolation. A pair that cannot satisfy the
    // error bounds uses its original samples as a lossless basis instead.
    MMD2UNREALCORE_API bool CompressSdefCorrectiveSamples(
        FMMDPmxSdefBakeResult& Bake,
        double PositionTolerance = 0.01,
        double NormalTolerance = 0.001);

    // Pose-space interpolation includes an implicit zero-delta reference pose.
    // q and -q produce identical weights. Every output slot is overwritten.
    MMD2UNREALCORE_API void EvaluateSdefCorrectiveWeights(const FQuat& Rotation,
        TConstArrayView<FQuat> Samples, TArray<float>& OutWeights);
}
