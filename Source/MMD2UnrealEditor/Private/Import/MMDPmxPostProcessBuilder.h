#pragma once

#include "CoreMinimal.h"

class UAnimBlueprint;
class USkeletalMesh;

namespace MMD
{
class FMMDCoordinateConverter;
struct FMMDNormalizedSkeleton;
struct FMMDPmxModel;
}

class FMMDPmxPostProcessBuilder
{
public:
    static UAnimBlueprint* Build(const MMD::FMMDPmxModel& Model,
        const MMD::FMMDNormalizedSkeleton& Skeleton,
        const MMD::FMMDCoordinateConverter& Converter,
        USkeletalMesh& Mesh,
        const FString& RigPath,
        const FString& PhysicsBasePath,
        const FString& MeshName,
        bool bEnablePhysics,
        bool bAllowWorldCollision,
        TArray<FString>& Warnings);
};
