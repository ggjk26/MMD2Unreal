#pragma once

#include "CoreMinimal.h"

class UControlRigBlueprint;
class USkeletalMesh;

namespace MMD
{
struct FMMDNormalizedSkeleton;
}

class FMMDControlRigBuilder
{
public:
    // Builds both CR_<MeshName> (hand IK) and CRMMD_<MeshName> (arm FK), and
    // returns the primary CR_<MeshName> asset for legacy callers.
    static UControlRigBlueprint* Build(const MMD::FMMDNormalizedSkeleton& Skeleton,
        USkeletalMesh& Mesh, const FString& BasePath, const FString& MeshName,
        TArray<FString>& Warnings);

    // Compatibility entry used by the PMX importer. Both rigs are now built
    // synchronously while the factory import callback is still active so the
    // Content Browser only observes their final state after import returns.
    static void BuildIncrementally(const MMD::FMMDNormalizedSkeleton& Skeleton,
        USkeletalMesh& Mesh, const FString& BasePath, const FString& MeshName);
};
