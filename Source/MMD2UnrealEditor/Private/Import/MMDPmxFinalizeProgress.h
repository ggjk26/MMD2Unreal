#pragma once

#include "CoreMinimal.h"

class USkeletalMesh;

/**
 * Repairs and validates generated PMX Control Rigs after the import/reimport
 * callback has fully returned to the editor. This is intentionally deferred:
 * Control Rig compilation regenerates the Blueprint class/CDO and must not rely
 * on the half-finished factory callback state.
 */
class FMMDPmxFinalizeProgress
{
public:
    static void Startup();
    static void Shutdown();

    /** Keep unchecked generated Control Rig assets outside reimport repair. */
    static void SuppressNextReimportFinalization(USkeletalMesh& Mesh);

    // Public for automation tests. Normal editor use is scheduled from
    // OnAssetPostImport / OnAssetReimport on the following editor tick.
    static bool FinalizeGeneratedRigsNow(USkeletalMesh& Mesh, TArray<FString>& Warnings);
};
