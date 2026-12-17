#include "Camera/MMDCineCameraActor.h"

#include "CineCameraComponent.h"
#include "Components/SceneComponent.h"

AMMDCineCameraActor::AMMDCineCameraActor(const FObjectInitializer& ObjectInitializer)
    : Super(ObjectInitializer)
{
    MmdCameraTarget = CreateDefaultSubobject<USceneComponent>(TEXT("MmdCameraTarget"));
    SetRootComponent(MmdCameraTarget);

    UCineCameraComponent* Camera = GetCineCameraComponent();
    Camera->SetupAttachment(MmdCameraTarget);
    Camera->SetRelativeTransform(FTransform::Identity);
    Camera->FocusSettings.FocusMethod = ECameraFocusMethod::Disable;
}
