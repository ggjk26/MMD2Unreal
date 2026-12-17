#pragma once

#include "CineCameraActor.h"
#include "MMDCineCameraActor.generated.h"

class USceneComponent;

/**
 * MMD's camera is a two-node rig: a target/rotation node plus a camera whose
 * local X translation stores distance. ACineCameraActor normally uses its
 * camera component as the root, so it cannot represent both transforms.
 */
UCLASS()
class MMD2UNREALCORE_API AMMDCineCameraActor : public ACineCameraActor
{
    GENERATED_BODY()

public:
    AMMDCineCameraActor(const FObjectInitializer& ObjectInitializer);

    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "MMD Camera")
    TObjectPtr<USceneComponent> MmdCameraTarget;
};
