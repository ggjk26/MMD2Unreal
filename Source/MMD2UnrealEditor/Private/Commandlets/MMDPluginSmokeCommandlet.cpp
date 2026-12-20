#include "Commandlets/MMDPluginSmokeCommandlet.h"

#include "Camera/MMDCineCameraActor.h"
#include "Engine/SkeletalMesh.h"
#include "Import/MMDKawaiiNodeView.h"
#include "Import/MMDPmxFactory.h"
#include "Import/MMDVmdFactory.h"
#include "Interfaces/IPluginManager.h"
#include "Materials/MaterialFunction.h"
#include "Modules/ModuleManager.h"
#include "PluginDescriptor.h"
#include "Rig/IKRigDefinition.h"
#include "UObject/UObjectGlobals.h"

UMMDPluginSmokeCommandlet::UMMDPluginSmokeCommandlet()
{
    IsClient = false;
    IsServer = false;
    IsEditor = true;
    LogToConsole = true;
}

int32 UMMDPluginSmokeCommandlet::Main(const FString& /*Params*/)
{
    bool bOK = true;
    auto Require = [&bOK](bool bCondition, const TCHAR* What)
    {
        if (!bCondition)
        {
            UE_LOG(LogTemp, Error, TEXT("MMD binary smoke: %s"), What);
            bOK = false;
        }
    };

    for (const FName Module : { FName(TEXT("MMD2UnrealCore")), FName(TEXT("MMD2UnrealEditor")),
        FName(TEXT("KawaiiPhysics")), FName(TEXT("KawaiiPhysicsEd")) })
    {
        Require(FModuleManager::Get().IsModuleLoaded(Module), *FString::Printf(
            TEXT("Module not loaded: %s"), *Module.ToString()));
    }
    const TSharedPtr<IPlugin> Kawaii = IPluginManager::Get().FindPlugin(TEXT("KawaiiPhysics"));
    Require(Kawaii.IsValid() && Kawaii->GetDescriptor().VersionName == TEXT("1.22.1"),
        TEXT("Expected the tested KawaiiPhysics 1.22.1 dependency"));

    // Exercise reflected layouts on an actual graph node, not just sizeof()
    // against the headers used to compile this plugin.
    UAnimGraphNode_KawaiiPhysics* Node = NewObject<UAnimGraphNode_KawaiiPhysics>();
    MMD::FKawaiiNodeView View;
    if (!Node || !View.Bind(*Node))
    {
        Require(false, *FString::Printf(TEXT("KawaiiPhysics reflected field mismatch: %s"),
            *View.InvalidField.ToString()));
    }

    Require(UMMDPmxFactory::StaticClass() != nullptr, TEXT("PMX factory unavailable"));
    Require(UMMDVmdFactory::StaticClass() != nullptr, TEXT("VMD factory unavailable"));
    Require(AMMDCineCameraActor::StaticClass() != nullptr, TEXT("MMD camera class unavailable"));

    USkeletalMesh* Manny = LoadObject<USkeletalMesh>(nullptr,
        TEXT("/MMD2Unreal/Manny/SKM_Manny_Simple.SKM_Manny_Simple"));
    UIKRigDefinition* MannyRig = LoadObject<UIKRigDefinition>(nullptr,
        TEXT("/MMD2Unreal/Manny/IK_SKM_Manny_Simple.IK_SKM_Manny_Simple"));
    Require(Manny != nullptr, TEXT("Bundled Manny mesh failed to load"));
    Require(MannyRig && MannyRig->GetPreviewMesh() == Manny && Manny != nullptr,
        TEXT("Bundled Manny IK Rig or its preview mesh failed to load"));
    Require(LoadObject<UMaterialFunction>(nullptr,
        TEXT("/MMD2Unreal/Materials/MF_MMD_RedialC.MF_MMD_RedialC")) != nullptr,
        TEXT("Bundled MMD material function failed to load"));

    if (!bOK)
    {
        return 1;
    }
    UE_LOG(LogTemp, Display, TEXT("MMD2UNREAL_BINARY_SMOKE_OK"));
    return 0;
}
