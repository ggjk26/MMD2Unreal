#pragma once

#include "Factories/TextureFactory.h"
#include "Engine/Texture2D.h"
#include "Framework/Application/SlateApplication.h"
#include "Framework/Notifications/NotificationManager.h"

namespace MMDTextureImportUtils
{
class FScopedImportNotificationSuppression
{
public:
    FScopedImportNotificationSuppression()
    {
        if (!FSlateApplication::IsInitialized())
        {
            return;
        }

        FSlateNotificationManager& NotificationManager = FSlateNotificationManager::Get();
        bNotificationsWereAllowed = NotificationManager.AreNotificationsAllowed();
        NotificationManager.SetAllowNotifications(false);
        bIsActive = true;
    }

    ~FScopedImportNotificationSuppression()
    {
        if (bIsActive)
        {
            FSlateNotificationManager::Get().SetAllowNotifications(bNotificationsWereAllowed);
        }
    }

    FScopedImportNotificationSuppression(const FScopedImportNotificationSuppression&) = delete;
    FScopedImportNotificationSuppression& operator=(const FScopedImportNotificationSuppression&) = delete;

private:
    bool bNotificationsWereAllowed = false;
    bool bIsActive = false;
};

inline void ConfigureColorTextureFactory(UTextureFactory& Factory)
{
    // UTextureFactory's normal-map detector is content based, so a PMX
    // diffuse/toon/sphere reference can be temporarily classified as a normal
    // map even though PMX has no normal-map semantic here. Set every factory
    // default that can carry that classification before decoding the bytes.
    Factory.CompressionSettings = TC_Default;
    Factory.LODGroup = TEXTUREGROUP_World;
    Factory.bFlipNormalMapGreenChannel = false;
    Factory.NoCompression = false;
    Factory.NoAlpha = false;
    Factory.bDeferCompression = false;
    Factory.bCreateMaterial = false;
    Factory.ColorSpaceMode = ETextureSourceColorSpace::SRGB;
    Factory.bUsingExistingSettings = false;
}

inline bool ConfigureAsColorTexture(UTexture2D& Texture)
{
    bool bChanged =
        Texture.CompressionSettings != TC_Default ||
        Texture.LODGroup != TEXTUREGROUP_World ||
        !Texture.SRGB ||
        Texture.bFlipGreenChannel ||
        Texture.CompressionNoAlpha ||
        Texture.CompressionForceAlpha ||
        Texture.CompressionNone ||
        Texture.DeferCompression;
#if WITH_EDITORONLY_DATA
    bChanged = bChanged || Texture.bUseLegacyGamma;
#endif
    if (!bChanged)
    {
        return false;
    }

    // UTextureFactory runs NormalMapIdentification after decoding. MMD has no
    // texture semantic declaring a normal map, and its diffuse/toon/sphere
    // references are all sampled as colors, so content-based guessing is not
    // valid for this importer.
    auto ApplyColorSettings = [&Texture]()
    {
        Texture.CompressionSettings = TC_Default;
        Texture.LODGroup = TEXTUREGROUP_World;
        Texture.SRGB = true;
        Texture.bFlipGreenChannel = false;
        Texture.CompressionNoAlpha = false;
        // Let TC_Default's AutoDXT path select an alpha-capable format only
        // when the imported pixels actually need it. This preserves real
        // transparency without doubling opaque-texture memory unnecessarily.
        Texture.CompressionForceAlpha = false;
        Texture.CompressionNone = false;
        Texture.DeferCompression = false;
#if WITH_EDITORONLY_DATA
        Texture.bUseLegacyGamma = false;
#endif
    };

    Texture.Modify();
    Texture.PreEditChange(nullptr);
    ApplyColorSettings();
    Texture.PostEditChange();
    Texture.MarkPackageDirty();
    return true;
}
}
