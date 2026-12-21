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
#include "PMX/MMDPmxVirtualWaistOp.h"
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

    FMMDPmxVirtualWaistSettings Waist, Override;
    Waist.BodyRoot.BoneName = TEXT("Original");
    Override.MaxLOD = 3;
    Override.MinTier = 1;
    Override.MaxTier = 2;
    Waist.CopySettingsAtRuntime(&Override);
    Require(Waist.MaxLOD == 3 && Waist.MinTier == 1 && Waist.MaxTier == 2 &&
        Waist.BodyRoot.BoneName == FName(TEXT("Original")), TEXT("Retarget runtime settings mismatch"));

    // Verify that the native classes can be used from the installed binaries.
    UClass* GraphClass = MMD::KawaiiGraphClass();
    UEdGraphNode* Node = GraphClass ? NewObject<UEdGraphNode>(GetTransientPackage(), GraphClass) : nullptr;
    MMD::FKawaiiNodeView View;
    if (!Node || !View.Bind(*Node))
    {
        Require(false, *FString::Printf(TEXT("KawaiiPhysics reflected field mismatch: %s"),
            *View.InvalidField.ToString()));
    }
    else
    {
        View.ResetRootsAndConstraints();
        View.AddRoot(TEXT("Secondary"));
        View.AddConstraint(TEXT("Left"), TEXT("Right"));
        const auto Pair = View.ConstraintNames(0);
        Require(Pair.Key == FName(TEXT("Left")) && Pair.Value == FName(TEXT("Right")),
            TEXT("Kawaii constraint bones did not round-trip"));
        View.SetBaseBoneSpace(true);
        Require(View.IsBaseBoneSpace() && View.AdditionalRootNames().Contains(FName(TEXT("Secondary"))),
            TEXT("Kawaii root or simulation space did not round-trip"));
        UObject* Asset = NewObject<UObject>(GetTransientPackage(), View.ConstraintAssetClass());
        Require(Asset && View.WriteConstraintAsset(*Asset, nullptr) && View.ConstraintAsset() == Asset &&
            View.AssetConstraintCount() == 1 && View.CachedConstraintCount() == 1 && View.ConstraintCount() == 0,
            TEXT("Kawaii asset or runtime constraint conversion failed"));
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
