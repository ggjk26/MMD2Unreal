#pragma once

#include "CoreMinimal.h"
#include "UObject/ObjectMacros.h"

class USkeletalMesh;
class UMMDPmxImportOptions;

namespace MMD { struct FMMDPmxModel; }

class FMMDPmxAssetImporter
{
public:
    static void UpdateModelNotes(USkeletalMesh& Mesh, const MMD::FMMDPmxModel& Model,
        TArray<FString>& OutWarnings);

    static USkeletalMesh* Import(const FString& Filename, UObject* InParent, FName InName, EObjectFlags Flags,
        const UMMDPmxImportOptions& Options, FText& OutError, TArray<FString>& OutWarnings);

    // Rebuilds only the selected generated companion assets against the
    // existing canonical Mesh/Skeleton pair. This path deliberately avoids
    // creating a throwaway core pair, because Blueprint generated classes and
    // graph nodes must never be compiled against a Skeleton that Reimport will
    // discard moments later.
    static USkeletalMesh* ReimportSelectedCompanionAssets(const FString& Filename, USkeletalMesh& Mesh,
        const UMMDPmxImportOptions& Options, bool bOverwritePhysicsAsset,
        bool bOverwritePostProcessAnimBlueprint, bool bOverwriteIKRig,
        bool bOverwriteControlRigs, FText& OutError, TArray<FString>& OutWarnings);
};
