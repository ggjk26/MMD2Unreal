#pragma once

#include "CoreMinimal.h"

class USkeletalMesh;

class FMMDPmxPostProcessRepair
{
public:
    static void Startup();
    static void Shutdown();

    /**
     * The PMX Reimport dialog treats an unchecked Post Process AnimBP as a
     * strict asset boundary. Keep deferred repair/finalizer writes suppressed
     * for this mesh until a later Reimport explicitly allows Post Process
     * AnimBP regeneration again.
     */
    static void SuppressNextReimportRepair(USkeletalMesh& Mesh);

    /** Returns whether M2U must currently treat this mesh's Post Process ABP as read-only. */
    static bool IsReimportRepairSuppressed(const FString& MeshObjectPath);

    /** Clears the persistent read-only marker after an explicit Post Process ABP overwrite. */
    static void ClearReimportRepairSuppression(const FString& MeshObjectPath);
};
