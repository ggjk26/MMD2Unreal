#include "Import/MMDImportConflict.h"

#include "AssetRegistry/AssetData.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "AssetRegistry/IAssetRegistry.h"
#include "Misc/PackageName.h"
#include "UObject/Package.h"
#include "UObject/SoftObjectPath.h"
#include "UObject/UObjectGlobals.h"

namespace
{
FString MakeObjectPath(const FString& PackageName, FName AssetName)
{
    return PackageName + TEXT(".") + AssetName.ToString();
}

bool IsDestinationOccupied(const FString& PackageName, FName AssetName)
{
    if (PackageName.IsEmpty() || AssetName.IsNone())
    {
        return true;
    }

    if (UPackage* LoadedPackage = FindPackage(nullptr, *PackageName))
    {
        if (StaticFindObjectFast(UObject::StaticClass(), LoadedPackage, AssetName))
        {
            return true;
        }
    }

    if (FModuleManager::Get().IsModuleLoaded(TEXT("AssetRegistry")))
    {
        const IAssetRegistry& AssetRegistry =
            FModuleManager::GetModuleChecked<FAssetRegistryModule>(TEXT("AssetRegistry")).Get();
        const FAssetData AssetData = AssetRegistry.GetAssetByObjectPath(
            FSoftObjectPath(MakeObjectPath(PackageName, AssetName)));
        if (AssetData.IsValid())
        {
            return true;
        }
    }

    // A package on disk is occupied even when its asset-registry entry is not
    // loaded yet. RedialC never reuses an existing package for incremental data.
    return FPackageName::DoesPackageExist(PackageName);
}

FString GetDestinationFolder(const UObject& InParent)
{
    return FPackageName::GetLongPackagePath(InParent.GetOutermost()->GetName());
}

FString JoinPackageName(const FString& Folder, const FString& AssetName)
{
    return Folder.EndsWith(TEXT("/"))
        ? Folder + AssetName
        : Folder + TEXT("/") + AssetName;
}
}

namespace MMDImportConflict
{
bool DestinationExists(const UObject& InParent, FName InName)
{
    return IsDestinationOccupied(InParent.GetOutermost()->GetName(), InName);
}

bool ExpressionDestinationExists(const UObject& InParent, FName InName)
{
    const FString ExpressionAssetName = InName.ToString() + TEXT("_Expression");
    const FString ExpressionPackageName =
        InParent.GetOutermost()->GetName() + TEXT("_Expression");
    return IsDestinationOccupied(ExpressionPackageName, FName(*ExpressionAssetName));
}

bool FindIncrementalDestination(const UObject& InParent, FName InName, bool bIncludeExpressionAsset,
    FString& OutPackageName, FName& OutAssetName)
{
    OutPackageName.Reset();
    OutAssetName = NAME_None;

    const FString Folder = GetDestinationFolder(InParent);
    const FString BaseName = InName.ToString();
    if (Folder.IsEmpty() || BaseName.IsEmpty())
    {
        return false;
    }

    for (int32 Counter = 1; Counter < MAX_int32; ++Counter)
    {
        const FString CandidateName = FString::Printf(TEXT("%s_%d"), *BaseName, Counter);
        const FName CandidateAssetName(*CandidateName);
        const FString CandidatePackageName = JoinPackageName(Folder, CandidateName);
        if (IsDestinationOccupied(CandidatePackageName, CandidateAssetName))
        {
            continue;
        }

        if (bIncludeExpressionAsset)
        {
            const FString ExpressionName = CandidateName + TEXT("_Expression");
            const FString ExpressionPackageName = CandidatePackageName + TEXT("_Expression");
            if (IsDestinationOccupied(ExpressionPackageName, FName(*ExpressionName)))
            {
                continue;
            }
        }

        OutPackageName = CandidatePackageName;
        OutAssetName = CandidateAssetName;
        return true;
    }

    return false;
}
}
