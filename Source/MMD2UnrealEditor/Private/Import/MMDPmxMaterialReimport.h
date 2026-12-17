#pragma once

#include "CoreMinimal.h"

class USkeletalMesh;

class FMMDPmxMaterialReimport
{
public:
    /**
     * Updates only the material/texture assets already owned by an imported PMX
     * model. The SkeletalMesh and canonical Skeleton are treated as read-only.
     */
    static bool Reimport(
        const FString& Filename,
        USkeletalMesh& Mesh,
        FText& OutError,
        TArray<FString>& OutWarnings);
};
