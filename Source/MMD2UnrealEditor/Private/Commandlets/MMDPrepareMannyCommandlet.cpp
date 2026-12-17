#include "Commandlets/MMDPrepareMannyCommandlet.h"

#include "AssetRegistry/AssetRegistryModule.h"
#include "AssetToolsModule.h"
#include "IAssetTools.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/Texture.h"
#include "FileHelpers.h"
#include "HAL/FileManager.h"
#include "Import/MMDPmxIKRigFixup.h"
#include "Logging/TokenizedMessage.h"
#include "Misc/PackageName.h"
#include "Misc/Parse.h"
#include "RetargetEditor/IKRetargeterController.h"
#include "Retargeter/IKRetargeter.h"
#include "Retargeter/IKRetargetProcessor.h"
#include "TextureAssetActionsBP.h"
#include "UObject/Package.h"
#include "UObject/StrongObjectPtr.h"

UMMDPrepareMannyCommandlet::UMMDPrepareMannyCommandlet()
{
    IsClient = false;
    IsServer = false;
    IsEditor = true;
    LogToConsole = true;
}

int32 UMMDPrepareMannyCommandlet::Main(const FString& Params)
{
    FString MmdMeshPath;
    if (!FParse::Value(*Params, TEXT("MmdMesh="), MmdMeshPath))
    {
        UE_LOG(LogTemp, Error, TEXT("Specify -MmdMesh=/Game/.../Mesh.Mesh for the two example RTGs."));
        return 1;
    }
    TStrongObjectPtr<USkeletalMesh> MmdMesh(LoadObject<USkeletalMesh>(nullptr, *MmdMeshPath));
    if (!MmdMesh.IsValid()) return 1;

    // Copy dependency packages, not the entire Mannequins folder or referencers.
    // AdvancedCopy also remaps hard/soft references between the copied packages.
    IAssetRegistry& Registry = FModuleManager::LoadModuleChecked<FAssetRegistryModule>(TEXT("AssetRegistry")).Get();
    Registry.SearchAllAssets(true);
    TArray<FName> Pending = {
        TEXT("/Game/Characters/Mannequins/Meshes/SKM_Manny_Simple"),
        TEXT("/Game/Characters/Mannequins/Meshes/IK_SKM_Manny_Simple")};
    TMap<FString, FString> Copies;
    TSet<FString> Destinations;
    for (int32 Index = 0; Index < Pending.Num(); ++Index)
    {
        const FString Source = Pending[Index].ToString();
        if (Copies.Contains(Source)) continue;
        if (!FPackageName::DoesPackageExist(Source))
        {
            UE_LOG(LogTemp, Error, TEXT("Missing Manny dependency: %s"), *Source);
            return 1;
        }
        const FString Destination = TEXT("/MMD2Unreal/Manny/") + FPackageName::GetShortName(Source);
        // Refuse collisions/overwrites: this is a first-time authoring command.
        if (Destinations.Contains(Destination) || FPackageName::DoesPackageExist(Destination))
        {
            UE_LOG(LogTemp, Error, TEXT("Manny destination already exists or collides: %s"), *Destination);
            return 1;
        }
        Copies.Add(Source, Destination);
        Destinations.Add(Destination);
        TArray<FName> Dependencies;
        Registry.GetDependencies(Pending[Index], Dependencies);
        for (const FName Dependency : Dependencies)
        {
            const FString Path = Dependency.ToString();
            if (Path.StartsWith(TEXT("/Game/"))) Pending.AddUnique(Dependency);
            else if (!Path.StartsWith(TEXT("/Engine/")) && !Path.StartsWith(TEXT("/Script/")) &&
                !Path.StartsWith(TEXT("/MMD2Unreal/")))
            {
                UE_LOG(LogTemp, Error, TEXT("Unexpected external Manny dependency: %s"), *Path);
                return 1;
            }
        }
    }

    IAssetTools& AssetTools = FModuleManager::LoadModuleChecked<FAssetToolsModule>(TEXT("AssetTools")).Get();
    if (!AssetTools.AdvancedCopyPackages(Copies, true, false, nullptr, EMessageSeverity::Error)) return 1;
    TArray<UPackage*> Packages;
    for (const auto& Pair : Copies)
    {
        const FString ObjectPath = Pair.Value + TEXT(".") + FPackageName::GetShortName(Pair.Value);
        UObject* Asset = LoadObject<UObject>(nullptr, *ObjectPath);
        if (!Asset) return 1;
        if (UTexture* Texture = Cast<UTexture>(Asset))
        {
            // MaxTextureSize alone leaves the original multi-megapixel payload.
            if (UTextureAssetActionsBlueprintFns::ResizeTextureSource(Texture, 256) ==
                ETextureAssetActionsBlueprintReturn::Error) return 1;
            if (Texture->Source.GetSizeX() > 256 || Texture->Source.GetSizeY() > 256) return 1;
            Texture->MaxTextureSize = 256;
            Texture->LODBias = 0;
            Texture->PostEditChange();
        }
        Asset->MarkPackageDirty();
        Packages.AddUnique(Asset->GetOutermost());
    }
    if (!UEditorLoadingAndSavingUtils::SavePackages(Packages, true)) return 1;

    // On-disk dependency audit: the shipped Manny must work without /Game assets.
    TArray<FString> SavedFiles;
    int64 TotalBytes = 0;
    for (const auto& Pair : Copies)
    {
        const FString Filename = FPackageName::LongPackageNameToFilename(Pair.Value, FPackageName::GetAssetPackageExtension());
        SavedFiles.Add(Filename);
        TotalBytes += IFileManager::Get().FileSize(*Filename);
    }
    Registry.ScanFilesSynchronous(SavedFiles, true);
    for (const auto& Pair : Copies)
    {
        TArray<FName> Dependencies;
        Registry.GetDependencies(FName(*Pair.Value), Dependencies);
        for (FName Dependency : Dependencies)
        {
            if (Dependency.ToString().StartsWith(TEXT("/Game/")))
            {
                UE_LOG(LogTemp, Error, TEXT("Unremapped dependency: %s -> %s"), *Pair.Value, *Dependency.ToString());
                return 1;
            }
        }
    }

    TArray<FString> Warnings;
    if (!MMDPmxIKRigFixup::RebuildGeneratedRetargetAssets(*MmdMesh, Warnings))
    {
        for (const FString& Warning : Warnings) UE_LOG(LogTemp, Error, TEXT("%s"), *Warning);
        return 1;
    }
    Packages.Reset();
    const FString RigPath = FPackageName::GetLongPackagePath(MmdMesh->GetOutermost()->GetName()) / TEXT("Rig");
    for (const FString& Name : {TEXT("IKR_") + MmdMesh->GetName(), TEXT("RTG_") + MmdMesh->GetName(),
        TEXT("RTG_") + MmdMesh->GetName() + TEXT("_ToManny")})
    {
        UObject* Asset = LoadObject<UObject>(nullptr, *(RigPath / Name + TEXT(".") + Name));
        if (!Asset) return 1;
        if (UIKRetargeter* Retargeter = Cast<UIKRetargeter>(Asset))
        {
            UIKRetargeterController* Controller = UIKRetargeterController::GetController(Retargeter);
            FIKRetargetProcessor Processor;
            FRetargetInitParameters Init;
            Init.SourceSkeletalMesh = Controller->GetPreviewMesh(ERetargetSourceOrTarget::Source);
            Init.TargetSkeletalMesh = Controller->GetPreviewMesh(ERetargetSourceOrTarget::Target);
            Init.RetargeterAsset = Retargeter;
            Processor.Initialize(Init);
            if (!Processor.IsInitialized()) return 1;
        }
        Packages.AddUnique(Asset->GetOutermost());
    }
    if (!UEditorLoadingAndSavingUtils::SavePackages(Packages, true)) return 1;
    UE_LOG(LogTemp, Display, TEXT("Manny prepared: %d packages, %lld bytes; both example RTGs saved in %s."),
        Copies.Num(), TotalBytes, *RigPath);
    return 0;
}
