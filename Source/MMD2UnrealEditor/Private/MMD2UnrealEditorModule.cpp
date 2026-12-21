#include "MMD2UnrealEditorModule.h"

#include "MMD2UnrealCoreModule.h"
#include "Animation/MorphTarget.h"
#include "Animation/MMDToMannySourcePoseBake.h"
#include "Editor/MMDFaceControlPanelVisualizer.h"
#include "Engine/RendererSettings.h"
#include "Engine/SkeletalMesh.h"
#include "Export/MMDVmdExportTool.h"
#include "Factories/TextureFactory.h"
#include "HAL/IConsoleManager.h"
#include "Import/MMDPmxFinalizeProgress.h"
#include "Import/MMDImportData.h"
#include "UObject/UObjectGlobals.h"

namespace
{
FDelegateHandle GPmxMorphRenamedHandle;
bool bInteractiveToolsStarted = false;

void OnPmxMorphRenamed(UObject* Object, UObject* OldOuter, FName OldName)
{
    UMorphTarget* Morph = Cast<UMorphTarget>(Object);
    USkeletalMesh* Mesh = Morph ? Cast<USkeletalMesh>(Morph->GetOuter()) : nullptr;
    if (!IsInGameThread() || !Mesh || OldOuter != Mesh ||
        OldName == Morph->GetFName() || Mesh->IsCompiling() ||
        !Cast<UMMDPmxImportData>(Mesh->GetAssetImportData()) ||
        Mesh->HasMeshDescription(0) || !Mesh->GetMorphTargets().Contains(Morph))
    {
        return;
    }

    // Persona normally commits renamed MeshDescription attributes to change
    // the DDC key. Direct PMX LODs have no such attributes, so a rename would
    // reload models under their old names on the next PostEditChange build.
    Mesh->InitMorphTargets();
    Mesh->InvalidateDeriveDataCacheGUID();
}

void EnsureProjectMotionBlurDefaultDisabled()
{
    URendererSettings* RendererSettings = GetMutableDefault<URendererSettings>();
    if (!RendererSettings)
    {
        UE_LOG(LogMMD2Unreal, Warning, TEXT("Unable to access renderer settings while disabling the default Motion Blur setting."));
        return;
    }

    if (RendererSettings->bDefaultFeatureMotionBlur)
    {
        RendererSettings->bDefaultFeatureMotionBlur = false;

        if (RendererSettings->TryUpdateDefaultConfigFile(FString(), true))
        {
            UE_LOG(LogMMD2Unreal, Display, TEXT("Disabled the project default Motion Blur setting in DefaultEngine.ini."));
        }
        else
        {
            UE_LOG(LogMMD2Unreal, Warning, TEXT("Failed to persist the disabled project default Motion Blur setting to DefaultEngine.ini."));
        }
    }

    if (IConsoleVariable* MotionBlurDefaultCVar = IConsoleManager::Get().FindConsoleVariable(TEXT("r.DefaultFeature.MotionBlur")))
    {
        if (MotionBlurDefaultCVar->GetInt() != 0)
        {
            MotionBlurDefaultCVar->Set(0, ECVF_SetByProjectSetting);
        }
    }
}

void EnsurePmxTextureFactoryFormatsRegistered()
{
    UTextureFactory* TextureFactoryDefaults = GetMutableDefault<UTextureFactory>();
    if (!TextureFactoryDefaults)
    {
        UE_LOG(LogMMD2Unreal, Warning, TEXT("Unable to access UTextureFactory defaults for PMX texture import compatibility."));
        return;
    }

    // PMX import intentionally uses a UTextureFactory on UAssetImportTask so
    // .spa/.sph files can be decoded by their image payload. In UE 5.8 the
    // normal Content Browser path is commonly handled by Interchange, so the
    // legacy factory can reach AssetTools without the standard image suffixes
    // advertised in Formats. AssetTools rejects those files before the texture
    // factory gets a chance to inspect their bytes. Restore the UE 5.8 texture
    // extensions on the factory CDO so each transient PMX texture factory
    // inherits a complete extension list.
    static const TCHAR* const RequiredFormats[] =
    {
        TEXT("bmp;Bitmap"),
        TEXT("jpeg;JPEG"),
        TEXT("jpg;JPEG"),
        TEXT("pcx;PCX"),
        TEXT("png;PNG"),
        TEXT("psd;Photoshop"),
        TEXT("tga;Targa"),
        TEXT("dds;DirectDraw Surface"),
        TEXT("exr;OpenEXR"),
        TEXT("hdr;Radiance HDR"),
        TEXT("tif;TIFF"),
        TEXT("tiff;TIFF")
    };

    for (const TCHAR* RequiredFormat : RequiredFormats)
    {
        TextureFactoryDefaults->Formats.AddUnique(RequiredFormat);
    }
}
}

void FMMD2UnrealEditorModule::StartupModule()
{
    MMDToMannySourcePoseBake::Startup();
    GPmxMorphRenamedHandle = FCoreUObjectDelegates::OnObjectRenamed.AddStatic(&OnPmxMorphRenamed);
    FMMDPmxFinalizeProgress::Startup();
    // Post-process AnimBlueprints are authored only by the explicit PMX import
    // and Reimport path. The former cold-load repair delegate could normalize,
    // compile and save a preserved ABP merely because its Skeleton was loaded;
    // that violates the Reimport checkbox boundary and can delete user-edited
    // Kawaii/arm graph state. Do not register that global mutator.
    // Arm Constraint Correction finalization is registered by its dedicated
    // AssetRegistry/ObjectModified finalizer. Do not also register the legacy
    // ImportSubsystem callbacks: the PMX factory owns a custom ImportObject
    // path and those callbacks are neither reliable nor component-space aware.
    EnsurePmxTextureFactoryFormatsRegistered();
    // Commandlets (including the installed-plugin smoke check) need the
    // factories, not interactive Slate/Sequencer extenders or config writes.
    if (!IsRunningCommandlet())
    {
        EnsureProjectMotionBlurDefaultDisabled();
        FMMDFaceControlPanelVisualizer::Startup();
        FMMDVmdExportTool::Get().Startup();
        bInteractiveToolsStarted = true;
    }
}

void FMMD2UnrealEditorModule::ShutdownModule()
{
    MMDToMannySourcePoseBake::Shutdown();
    FCoreUObjectDelegates::OnObjectRenamed.Remove(GPmxMorphRenamedHandle);
    GPmxMorphRenamedHandle.Reset();
    FMMDPmxFinalizeProgress::Shutdown();
    if (bInteractiveToolsStarted)
    {
        FMMDVmdExportTool::Get().Shutdown();
        FMMDFaceControlPanelVisualizer::Shutdown();
        bInteractiveToolsStarted = false;
    }
}

IMPLEMENT_MODULE(FMMD2UnrealEditorModule, MMD2UnrealEditor)
