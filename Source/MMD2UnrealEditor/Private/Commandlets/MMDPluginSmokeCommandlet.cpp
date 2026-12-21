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
#include "PMX/MMDMannyFingerAnchorOp.h"
#include "PMX/MMDPmxArmRetargetOp.h"
#include "PMX/MMDPmxAuthoringIkTargetsOp.h"
#include "PMX/MMDPmxRetargetLocalFollowOp.h"
#include "PMX/MMDPmxSourcePoseBakeOp.h"
#include "PMX/MMDPmxVirtualHipsOp.h"
#include "PMX/MMDPmxVirtualWaistOp.h"
#include "Serialization/MemoryReader.h"
#include "Serialization/MemoryWriter.h"
#include "Serialization/ObjectAndNameAsStringProxyArchive.h"
#include "Rig/IKRigDefinition.h"
#include "UObject/Class.h"
#include "UObject/CoreRedirects.h"
#include "UObject/UObjectGlobals.h"

namespace
{
// Use UE's own reflected properties and serializer. This checks current-format
// round trips, not migration of a real asset saved with an earlier engine.
template<typename TSettings>
bool CheckMmdRetargetSettings()
{
    TSettings Defaults;
    auto Unrestricted = [](const TSettings& Value)
    {
        return Value.MaxLOD == INDEX_NONE && Value.MinTier == INDEX_NONE && Value.MaxTier == INDEX_NONE;
    };
    if (!Unrestricted(Defaults)) return false;
    TSettings Source;
    Source.MaxLOD = 4;
    Source.MinTier = 1;
    Source.MaxTier = 2;
    TSettings Applied;
    Applied.CopySettingsAtRuntime(&Source);
    if (Applied.MaxLOD != 4 || Applied.MinTier != 1 || Applied.MaxTier != 2) return false;
    TArray<uint8> Bytes;
    {
        FMemoryWriter Writer(Bytes, true);
        FObjectAndNameAsStringProxyArchive Save(Writer, false);
        TSettings::StaticStruct()->SerializeItem(Save, &Applied, nullptr);
        if (Save.IsError() || Writer.IsError() || Bytes.IsEmpty()) return false;
    }
    TSettings Loaded;
    FMemoryReader Reader(Bytes, true);
    FObjectAndNameAsStringProxyArchive Load(Reader, false);
    TSettings::StaticStruct()->SerializeItem(Load, &Loaded, nullptr);
    if (Load.IsError() || Reader.IsError() ||
        Loaded.MaxLOD != 4 || Loaded.MinTier != 1 || Loaded.MaxTier != 2 ||
        Loaded.IsAllowedAtTier(0) || !Loaded.IsAllowedAtTier(1) ||
        !Loaded.IsAllowedAtTier(2) || Loaded.IsAllowedAtTier(3)) return false;
    Loaded.CopySettingsAtRuntime(&Defaults);
    return Unrestricted(Loaded);
}
}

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

    // UE59-REDIRECT: the old serialized property name is test input only.
    const FCoreRedirectObjectName OldLimit(FName(TEXT("LODThreshold")), FName(TEXT("IKRetargetOpSettingsBase")), FName(TEXT("/Script/IKRig")));
    const FCoreRedirectObjectName NewLimit = FCoreRedirects::GetRedirectedName(ECoreRedirectFlags::Type_Property, OldLimit);
    Require(NewLimit.ObjectName == FName(TEXT("MaxLOD")), TEXT("IKRig mesh LOD property redirect is unavailable"));

    Require(CheckMmdRetargetSettings<FMMDMannyFingerAnchorSettings>(), TEXT("FMMDMannyFingerAnchorSettings default/copy/serialization mismatch"));
    Require(CheckMmdRetargetSettings<FMMDPmxArmRetargetSettings>(), TEXT("FMMDPmxArmRetargetSettings default/copy/serialization mismatch"));
    Require(CheckMmdRetargetSettings<FMMDPmxAuthoringIkTargetsSettings>(), TEXT("FMMDPmxAuthoringIkTargetsSettings default/copy/serialization mismatch"));
    Require(CheckMmdRetargetSettings<FMMDPmxRetargetLocalFollowSettings>(), TEXT("FMMDPmxRetargetLocalFollowSettings default/copy/serialization mismatch"));
    Require(CheckMmdRetargetSettings<FMMDPmxSourcePoseBakeSettings>(), TEXT("FMMDPmxSourcePoseBakeSettings default/copy/serialization mismatch"));
    Require(CheckMmdRetargetSettings<FMMDPmxVirtualHipsSettings>(), TEXT("FMMDPmxVirtualHipsSettings default/copy/serialization mismatch"));
    Require(CheckMmdRetargetSettings<FMMDPmxSpineSpaceSettings>(), TEXT("FMMDPmxSpineSpaceSettings default/copy/serialization mismatch"));
    Require(CheckMmdRetargetSettings<FMMDPmxVirtualWaistSettings>(), TEXT("FMMDPmxVirtualWaistSettings default/copy/serialization mismatch"));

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
