#pragma once

#include "CoreMinimal.h"

class USkeletalMesh;

class FMMDArmAntiClippingBuilder
{
public:
    static void Startup();
    static void Shutdown();

    /** Called by the normal PMX import dialog after the user accepts it. */
    static void SetPendingImportEnabled(bool bEnabled);

    /** Called by the PMX reimport dialog after the user accepts it. */
    static void SetPendingReimportOptions(bool bEnabled, bool bAllowGraphMutation);

    /**
     * Creates/reconfigures the generated Hand Anti-Clipping node when graph
     * mutation is allowed. When the Post Process AnimBP is preserved, only an
     * already-existing generated node may have its Alpha updated.
     */
    static bool Apply(
        USkeletalMesh& Mesh,
        bool bEnabled,
        bool bAllowGraphMutation,
        TArray<FString>& Warnings);
};
