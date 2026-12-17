#pragma once

#include "CoreMinimal.h"
#include "MMDPmxSdefMetadata.generated.h"

/**
 * Persistent source information in original PMX coordinates and bone indices.
 *
 * Persistent source schema for V3. Production representation may remain legacy
 * or use an explicitly validated native-corrective recipe.
 */
USTRUCT()
struct MMD2UNREALCORE_API FMMDPmxSdefVertexMetadata
{
    GENERATED_BODY()

    UPROPERTY()
    int32 VertexIndex = INDEX_NONE;

    UPROPERTY()
    FVector3f Position = FVector3f::ZeroVector;

    UPROPERTY()
    FVector3f Normal = FVector3f::UpVector;

    UPROPERTY()
    int32 Bone0 = INDEX_NONE;

    UPROPERTY()
    int32 Bone1 = INDEX_NONE;

    UPROPERTY()
    FVector3f C = FVector3f::ZeroVector;

    UPROPERTY()
    FVector3f R0 = FVector3f::ZeroVector;

    UPROPERTY()
    FVector3f R1 = FVector3f::ZeroVector;

    // Weight used by the import baker when converting SDEF source data into
    // native UE skinning representation.
    UPROPERTY()
    float Bone0Weight = 1.0f;
};

/**
 * PMX SDEF source-record schema persisted by PMX import metadata.
 *
 * This structure preserves the original PMX source metadata. It stores
 * only source information needed for import validation, reimport and bake
 * migration. It is not consumed by the runtime render deformation path.
 */
USTRUCT()
struct MMD2UNREALCORE_API FMMDPmxSdefMetadata
{
    GENERATED_BODY()

    UPROPERTY()
    TArray<FMMDPmxSdefVertexMetadata> Vertices;

    UPROPERTY()
    bool bHasSdefData = false;

    // Reserved legacy scaffold flag. Candidate generation never sets this.
    // It is not sufficient to prove asset migration, persistence or validity.
    UPROPERTY()
    bool bNativeSkinBaked = false;

    bool IsValid() const
    {
        return bHasSdefData && !Vertices.IsEmpty();
    }
};

USTRUCT()
struct MMD2UNREALCORE_API FMMDPmxQdefVertexMetadata
{
    GENERATED_BODY()
    UPROPERTY() int32 VertexIndex = INDEX_NONE;
    UPROPERTY() FVector3f Position = FVector3f::ZeroVector;
    UPROPERTY() FVector3f Normal = FVector3f::UpVector;
    UPROPERTY() FIntVector4 Bones = FIntVector4(INDEX_NONE, INDEX_NONE, INDEX_NONE, INDEX_NONE);
    UPROPERTY() FVector4f Weights = FVector4f(0, 0, 0, 0);
};
