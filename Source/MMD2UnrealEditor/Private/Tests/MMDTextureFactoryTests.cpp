#include "Misc/AutomationTest.h"

#include "Factories/TextureFactory.h"
#include "Import/MMDImportNames.h"
#include "Import/MMDTextureImportUtils.h"
#include "Engine/Texture2D.h"
#include "UObject/Package.h"
#include "UObject/UObjectGlobals.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace
{
bool HasTextureFactoryExtension(const UTextureFactory& Factory, const TCHAR* Extension)
{
    const FString Prefix = FString(Extension) + TEXT(";");
    for (const FString& Format : Factory.Formats)
    {
        if (Format.StartsWith(Prefix, ESearchCase::IgnoreCase))
        {
            return true;
        }
    }
    return false;
}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FMMDTextureFactoryFormatsTest,
    "MMD2Unreal.Editor.PMX.TextureFactoryFormats",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FMMDTextureFactoryFormatsTest::RunTest(const FString& Parameters)
{
    if (FSlateApplication::IsInitialized())
    {
        FSlateNotificationManager& NotificationManager = FSlateNotificationManager::Get();
        const bool bNotificationsWereAllowed = NotificationManager.AreNotificationsAllowed();
        NotificationManager.SetAllowNotifications(true);
        {
            MMDTextureImportUtils::FScopedImportNotificationSuppression Suppression;
            TestFalse(TEXT("PMX texture import suppresses misleading normal-map notifications"),
                NotificationManager.AreNotificationsAllowed());
        }
        TestTrue(TEXT("PMX texture import restores the previous notification state"),
            NotificationManager.AreNotificationsAllowed());
        NotificationManager.SetAllowNotifications(bNotificationsWereAllowed);
    }

    UTextureFactory* TextureFactory = NewObject<UTextureFactory>(GetTransientPackage());
    if (!TestNotNull(TEXT("Create transient UTextureFactory"), TextureFactory))
    {
        return false;
    }
    MMDTextureImportUtils::ConfigureColorTextureFactory(*TextureFactory);
    TestEqual(TEXT("PMX texture factory uses default color compression"), TextureFactory->CompressionSettings, TC_Default);
    TestEqual(TEXT("PMX texture factory uses the world color group"), TextureFactory->LODGroup, TEXTUREGROUP_World);
    TestFalse(TEXT("PMX texture factory does not flip normal-map green"), TextureFactory->bFlipNormalMapGreenChannel);
    TestFalse(TEXT("PMX texture factory does not force uncompressed output"), TextureFactory->NoCompression);
    TestFalse(TEXT("PMX texture factory preserves alpha"), TextureFactory->NoAlpha);
    TestFalse(TEXT("PMX texture factory does not defer compression"), TextureFactory->bDeferCompression);
    TestFalse(TEXT("PMX texture factory does not create a material"), TextureFactory->bCreateMaterial);
    TestEqual(TEXT("PMX texture factory uses sRGB source color space"),
        TextureFactory->ColorSpaceMode, ETextureSourceColorSpace::SRGB);

    static const TCHAR* const RequiredExtensions[] =
    {
        TEXT("bmp"),
        TEXT("jpeg"),
        TEXT("jpg"),
        TEXT("pcx"),
        TEXT("png"),
        TEXT("psd"),
        TEXT("tga"),
        TEXT("dds"),
        TEXT("exr"),
        TEXT("hdr"),
        TEXT("tif"),
        TEXT("tiff")
    };

    for (const TCHAR* Extension : RequiredExtensions)
    {
        TestTrue(
            FString::Printf(TEXT("Transient UTextureFactory advertises .%s"), Extension),
            HasTextureFactoryExtension(*TextureFactory, Extension));
    }

    const FString PaddedReference = TEXT(" \tspa\\hair_s2.bmp  \r\n");
    const FString NormalizedReference = MMDImportNames::NormalizePmxTextureReference(PaddedReference);
    TestEqual(TEXT("PMX texture references discard surrounding whitespace and normalize separators"),
        NormalizedReference, FString(TEXT("spa/hair_s2.bmp")));
    TestTrue(TEXT("Padded sphere texture extensions remain identifiable"),
        MMDImportNames::IsSphereTextureFile(TEXT("sphere.spa  ")));

    UTexture2D* Texture = NewObject<UTexture2D>(GetTransientPackage());
    if (TestNotNull(TEXT("Create transient PMX texture"), Texture))
    {
        Texture->CompressionSettings = TC_Normalmap;
        Texture->LODGroup = TEXTUREGROUP_WorldNormalMap;
        Texture->SRGB = false;
        Texture->bFlipGreenChannel = true;
        Texture->CompressionNoAlpha = true;
        Texture->CompressionForceAlpha = true;
        Texture->CompressionNone = true;
        Texture->DeferCompression = true;
#if WITH_EDITORONLY_DATA
        Texture->bUseLegacyGamma = true;
#endif

        TestTrue(TEXT("PMX texture color settings repair auto-detected normal maps"),
            MMDTextureImportUtils::ConfigureAsColorTexture(*Texture));
        TestEqual(TEXT("PMX texture uses default color compression"), Texture->CompressionSettings, TC_Default);
        TestEqual(TEXT("PMX texture uses the world color group"), Texture->LODGroup, TEXTUREGROUP_World);
        TestTrue(TEXT("PMX texture uses sRGB"), Texture->SRGB);
        TestFalse(TEXT("PMX texture does not flip the green channel"), Texture->bFlipGreenChannel);
        TestFalse(TEXT("PMX texture keeps alpha compression enabled"), Texture->CompressionNoAlpha);
        TestFalse(TEXT("PMX texture does not force an alpha format for opaque images"),
            Texture->CompressionForceAlpha);
        TestFalse(TEXT("PMX texture is not forced uncompressed"), Texture->CompressionNone);
        TestFalse(TEXT("PMX texture compression is not deferred"), Texture->DeferCompression);
#if WITH_EDITORONLY_DATA
        TestFalse(TEXT("PMX texture does not use legacy gamma"), Texture->bUseLegacyGamma);
#endif
        TestFalse(TEXT("Already-normalized PMX texture settings are stable"),
            MMDTextureImportUtils::ConfigureAsColorTexture(*Texture));
    }

    return true;
}

#endif
