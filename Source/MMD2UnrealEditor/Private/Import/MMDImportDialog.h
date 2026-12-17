#pragma once

#include "CoreMinimal.h"

class UObject;

enum class EMMDImportDialogMode : uint8
{
    All,
    Character,
    Camera
};

enum class EMMDImportConflictMode : uint8
{
    VmdCharacter,
    VmdCamera,
    Pmx,
    PmxBlocked
};

enum class EMMDImportConflictResponse : uint8
{
    AbandonImport,
    AppendImport,
    ReimportPmx
};

/**
 * Interactive PMX Reimport V3 policy.
 *
 * The first field keeps its legacy source name for source compatibility and
 * authorizes one atomic core transaction: refresh the SkeletalMesh reference
 * skeleton/LOD and synchronize compatible Skeleton data in place. The
 * canonical USkeleton UObject and object path are never replaced.
 */
struct FMMDPmxReimportOptions
{
    bool bOverwriteMeshAndSkeleton = true;
    bool bOverwriteMaterials = false;
    bool bOverwritePhysicsAsset = false;
    bool bOverwritePostProcessAnimBlueprint = false;
    bool bOverwriteIKRig = false;
    bool bOverwriteControlRigs = false;
    bool bEnableArmAntiClipping = true;
    bool bAllowWorldCollision = true;
};

bool ShowMmdImportOptionsDialog(
    UObject& OptionsObject,
    const FText& Title,
    EMMDImportDialogMode Mode = EMMDImportDialogMode::All);

bool ShowMmdPmxReimportOptionsDialog(FMMDPmxReimportOptions& Options);

void ShowMmdPmxSkeletonCompatibilityBlockedDialog(const FString& Reason);

EMMDImportConflictResponse ShowMmdImportConflictDialog(EMMDImportConflictMode Mode);
