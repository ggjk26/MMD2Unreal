#pragma once

#include "CoreMinimal.h"
#include "PMX/MMDPmxSdefBake.h"
#include "PMX/MMDPmxSdefMetadata.h"

class USkeletalMesh;
class FSkeletalMeshLODModel;
namespace MMD
{
    struct FMMDPmxModel;
    struct FMMDNormalizedSkeleton;
    class FMMDCoordinateConverter;
}

struct FMMDPreparedSdef
{
    FMMDPmxSdefMetadata Metadata;
    TArray<FMMDPmxQdefVertexMetadata> QdefMetadata;
    MMD::FMMDPmxSdefBakeResult Bake;
    MMD::FMMDPmxSdefBakeOptions BakeOptions;
    TArray<FName> CurveNames;
    TArray<TArray<int32>> SourceToRender;
    int32 CulledSourceVertices = 0;
    int32 RenderSdefVertexCount = 0;
    uint32 TopologyHash = 0;
    uint32 WeightHash = 0;
};

// Preparation remains read-only. ApplyNative is the explicit asset-write gate
// used by the production native-SDEF import/reimport path.
namespace MMDPmxSdefBuilder
{
    bool Prepare(
        const MMD::FMMDPmxModel& Model,
        const MMD::FMMDNormalizedSkeleton& Skeleton,
        const MMD::FMMDCoordinateConverter& Converter,
        const FSkeletalMeshLODModel& LOD,
        const TArray<TArray<int32>>& PmxToRender,
        FMMDPreparedSdef& Out,
        TArray<FString>& Warnings);

    bool IsCompleteCandidate(const FMMDPreparedSdef& Prepared);

    bool ApplyNative(
        USkeletalMesh& Mesh,
        const FMMDPreparedSdef& Prepared,
        const FString& SourceHash,
        int32 CoordinateConversionVersion,
        TConstArrayView<FName> ProtectedMorphNames,
        TArray<FString>& Warnings,
        bool bEnableRuntime);

    bool FinalizeNative(
        USkeletalMesh& Mesh,
        TArray<FString>& Warnings);

    bool DiscardStagedNative(
        USkeletalMesh& Mesh,
        TArray<FString>& Warnings);

    bool ClearNative(
        USkeletalMesh& Mesh,
        TConstArrayView<FName> ProtectedMorphNames,
        TArray<FString>& Warnings);

    bool HasNativeRecipe(const USkeletalMesh& Mesh);
}
