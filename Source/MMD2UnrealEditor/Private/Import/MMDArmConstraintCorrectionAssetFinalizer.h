#pragma once

#include "CoreMinimal.h"

class USkeletalMesh;

namespace MMDArmConstraintCorrectionFinalizer
{
    /**
     * Deterministically restores/configures the generated Arm Constraint
     * Correction graph in the current call stack. Asset-registry callbacks are
     * only a recovery path; import/reimport must use this before succeeding.
     */
    bool FinalizeNow(
        USkeletalMesh& Mesh,
        TOptional<bool> EnabledOverride,
        TArray<FString>& Warnings);
}
