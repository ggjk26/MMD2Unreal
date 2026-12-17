#pragma once

#include "CoreMinimal.h"

class USkeletalMesh;
class UMMDPmxImportOptions;

/**
 * Strict in-place PMX core reimport for the selective Reimport path.
 *
 * This path rebuilds only USkeletalMesh-owned core data. The canonical
 * USkeleton is treated as read-only and is never renamed, reconstructed,
 * merged or dirtied, so animation assets and unchecked Post Process AnimBPs
 * do not receive dependency invalidation merely because geometry is refreshed.
 */
class FMMDPmxCoreReimport
{
public:
    static USkeletalMesh* Reimport(
        const FString& Filename,
        USkeletalMesh& Mesh,
        const UMMDPmxImportOptions& Options,
        FText& OutError,
        TArray<FString>& OutWarnings,
        FString* OutSkeletonCompatibilityReason = nullptr);
};
