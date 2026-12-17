#pragma once

#include "CoreMinimal.h"

class USkeletalMesh;

namespace MMDFaceControlLayout
{
/**
 * Finalizes both generated PMX Control Rigs after import. Vertex-expression
 * controls are reflowed when present, then both rigs receive a full Blueprint
 * compile, GeneratedClass/CDO warm-up, and package save so they are immediately
 * usable and remain compiled after an editor restart.
 */
bool ReflowGeneratedRigs(USkeletalMesh& Mesh, TArray<FString>& Warnings);
}
