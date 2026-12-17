#include "Import/MMDImportOptions.h"

#include "UObject/UnrealType.h"

#if WITH_EDITOR
void UMMDPmxImportOptions::PostEditChangeProperty(FPropertyChangedEvent& PropertyChangedEvent)
{
    if (PropertyChangedEvent.Property &&
        PropertyChangedEvent.Property->GetFName() == GET_MEMBER_NAME_CHECKED(UMMDPmxImportOptions, AssetType))
    {
        const bool bIsCharacter = AssetType == EMMDPmxAssetType::Character;
        bCreateIKAsset = bIsCharacter;
        bCreateRigBinding = bIsCharacter;
        bEnableArmAntiClipping = bIsCharacter;
        bAllowWorldCollision = bIsCharacter;
    }

    Super::PostEditChangeProperty(PropertyChangedEvent);
}
#endif