#pragma once

#include "CoreMinimal.h"

class USkeletalMesh;

namespace MMDPmxIKRigFixup
{
    /**
     * Authoritatively rebuild the generated PMX IK Rig and both directional
     * Manny/PMX IK Retargeters. Import and reimport use the same deterministic path.
     * Existing generated chain, goal, solver and retargeter operation state is
     * replaced rather than patched.
     */
    bool RebuildGeneratedRetargetAssets(USkeletalMesh& Mesh, TArray<FString>& Warnings);

    /** Compatibility entry point retained for the importer call site. */
    bool FixupGeneratedIKRig(USkeletalMesh& Mesh, TArray<FString>& Warnings);
}
