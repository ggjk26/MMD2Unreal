#include "Import/MMDPmxMaterialReimport.h"

#include "AssetImportTask.h"
#include "AssetToolsModule.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/Texture2D.h"
#include "Factories/TextureFactory.h"
#include "IAssetTools.h"
#include "Import/MMDImportNames.h"
#include "Import/MMDTextureImportUtils.h"
#include "Materials/MaterialInstanceConstant.h"
#include "MMD2UnrealCoreModule.h"
#include "Misc/PackageName.h"
#include "Misc/Paths.h"
#include "ObjectTools.h"
#include "PMX/MMDPmxParser.h"
#include "UObject/UObjectGlobals.h"

namespace
{
using namespace MMD;

FString SafeObjectName(const FString& Name, const FString& Fallback)
{
    const FString Sanitized = ObjectTools::SanitizeObjectName(Name);
    return Sanitized.IsEmpty() ? Fallback : Sanitized;
}

TArray<FName> BuildExpectedSlotNames(const FMMDPmxModel& Model)
{
    TArray<FName> Result;
    TSet<FName> UsedNames;
    const int32 Count = FMath::Max(Model.Materials.Num(), 1);
    Result.Reserve(Count);
    for (int32 Index = 0; Index < Count; ++Index)
    {
        const FMMDPmxMaterial* Source = Model.Materials.IsValidIndex(Index)
            ? &Model.Materials[Index]
            : nullptr;
        FString Name = SafeObjectName(
            Source ? Source->NameJP : FString(),
            FString::Printf(TEXT("Material_%d"), Index));
        FName SlotName(*Name);
        if (UsedNames.Contains(SlotName))
        {
            SlotName = FName(*(Name + FString::Printf(TEXT("_%d"), Index)));
        }
        UsedNames.Add(SlotName);
        Result.Add(SlotName);
    }
    return Result;
}

bool ValidateMaterialTargets(
    const FMMDPmxModel& Model,
    const USkeletalMesh& Mesh,
    FString& OutFailureReason)
{
    const TArray<FName> ExpectedSlotNames = BuildExpectedSlotNames(Model);
    const TArray<FSkeletalMaterial>& MeshMaterials = Mesh.GetMaterials();
    if (MeshMaterials.Num() != ExpectedSlotNames.Num())
    {
        OutFailureReason = FString::Printf(
            TEXT("material slot count changed (source=%d existing=%d)"),
            ExpectedSlotNames.Num(), MeshMaterials.Num());
        return false;
    }

    for (int32 Index = 0; Index < MeshMaterials.Num(); ++Index)
    {
        if (!Cast<UMaterialInstanceConstant>(MeshMaterials[Index].MaterialInterface))
        {
            OutFailureReason = FString::Printf(
                TEXT("material slot %d ('%s') is not a generated MaterialInstanceConstant"),
                Index, *MeshMaterials[Index].MaterialSlotName.ToString());
            return false;
        }
    }
    return true;
}

TArray<UTexture2D*> ReimportTextures(
    const FMMDPmxModel& Model,
    const FString& PmxFilename,
    const FString& BasePath,
    TArray<FString>& Warnings)
{
    TArray<UTexture2D*> Textures;
    Textures.Init(nullptr, Model.Textures.Num());
    if (Model.Textures.IsEmpty())
    {
        return Textures;
    }

    const FString TextureDestination = BasePath / TEXT("Textures");
    TSet<int32> SphereTextureIndices;
    for (const FMMDPmxMaterial& Material : Model.Materials)
    {
        if (Material.SphereMode != EPmxSphereMode::Disabled &&
            Model.Textures.IsValidIndex(Material.SphereTextureIndex))
        {
            SphereTextureIndices.Add(Material.SphereTextureIndex);
        }
    }

    TArray<FString> NormalizedReferences;
    TArray<FString> FullPaths;
    NormalizedReferences.SetNum(Model.Textures.Num());
    FullPaths.SetNum(Model.Textures.Num());
    TSet<FString> SpherePaths;
    for (int32 Index = 0; Index < Model.Textures.Num(); ++Index)
    {
        NormalizedReferences[Index] =
            MMDImportNames::NormalizePmxTextureReference(Model.Textures[Index]);
        FullPaths[Index] = FPaths::ConvertRelativePathToFull(
            FPaths::Combine(FPaths::GetPath(PmxFilename), NormalizedReferences[Index]));
        FPaths::NormalizeFilename(FullPaths[Index]);
        if (SphereTextureIndices.Contains(Index))
        {
            SpherePaths.Add(FullPaths[Index]);
        }
    }

    IAssetTools& AssetTools = FAssetToolsModule::GetModule().Get();
    UTextureFactory* TextureFactory = NewObject<UTextureFactory>(GetTransientPackage());
    TextureFactory->AddToRoot();
    MMDTextureImportUtils::ConfigureColorTextureFactory(*TextureFactory);

    TArray<UAssetImportTask*> Tasks;
    TArray<FString> TaskSourcePaths;
    TArray<FString> TaskAssetNames;
    TMap<FString, UTexture2D*> ImportedBySourcePath;
    TSet<FString> ScheduledPaths;

    for (int32 Index = 0; Index < Model.Textures.Num(); ++Index)
    {
        const FString& FullPath = FullPaths[Index];
        if (ScheduledPaths.Contains(FullPath))
        {
            continue;
        }
        ScheduledPaths.Add(FullPath);

        if (!FPaths::FileExists(FullPath))
        {
            Warnings.Add(FString::Printf(TEXT("Missing PMX texture: %s"), *FullPath));
            continue;
        }

        const FString SourceAssetName = SafeObjectName(
            ObjectTools::SanitizeObjectName(FPaths::GetBaseFilename(FullPath)),
            TEXT("Texture"));
        const FString AssetName = MMDImportNames::MakeImportedTextureAssetName(
            SourceAssetName,
            NormalizedReferences[Index],
            SpherePaths.Contains(FullPath));

        const FString Extension = FPaths::GetExtension(FullPath);
        if (Extension.Equals(TEXT("spa"), ESearchCase::IgnoreCase) ||
            Extension.Equals(TEXT("sph"), ESearchCase::IgnoreCase))
        {
            TextureFactory->Formats.AddUnique(Extension + TEXT(";Texture"));
        }

        UAssetImportTask* Task = NewObject<UAssetImportTask>(GetTransientPackage());
        Task->AddToRoot();
        Task->Filename = FullPath;
        Task->DestinationPath = TextureDestination;
        Task->DestinationName = AssetName;
        Task->bReplaceExisting = true;
        Task->bReplaceExistingSettings = true;
        Task->bAutomated = true;
        Task->bSave = false;
        Task->bAsync = false;
        Task->Factory = TextureFactory;
        Tasks.Add(Task);
        TaskSourcePaths.Add(FullPath);
        TaskAssetNames.Add(AssetName);
    }

    if (!Tasks.IsEmpty())
    {
        MMDTextureImportUtils::FScopedImportNotificationSuppression NotificationSuppression;
        AssetTools.ImportAssetTasks(Tasks);
    }

    for (int32 TaskIndex = 0; TaskIndex < Tasks.Num(); ++TaskIndex)
    {
        UTexture2D* Texture = nullptr;
        for (UObject* ImportedObject : Tasks[TaskIndex]->GetObjects())
        {
            if (UTexture2D* ImportedTexture = Cast<UTexture2D>(ImportedObject))
            {
                MMDTextureImportUtils::ConfigureAsColorTexture(*ImportedTexture);
                Texture = ImportedTexture;
                break;
            }
        }

        if (!Texture)
        {
            const FString ObjectPath =
                TextureDestination / TaskAssetNames[TaskIndex] +
                TEXT(".") + TaskAssetNames[TaskIndex];
            Texture = LoadObject<UTexture2D>(nullptr, *ObjectPath, nullptr, LOAD_NoWarn);
        }

        if (Texture)
        {
            ImportedBySourcePath.Add(TaskSourcePaths[TaskIndex], Texture);
        }
        else
        {
            Warnings.Add(FString::Printf(
                TEXT("Failed to reimport PMX texture: %s"),
                *TaskSourcePaths[TaskIndex]));
        }
    }

    for (int32 Index = 0; Index < FullPaths.Num(); ++Index)
    {
        if (UTexture2D** Texture = ImportedBySourcePath.Find(FullPaths[Index]))
        {
            Textures[Index] = *Texture;
        }
    }

    for (UAssetImportTask* Task : Tasks)
    {
        Task->RemoveFromRoot();
    }
    TextureFactory->RemoveFromRoot();
    return Textures;
}

bool UpdateMaterialInstances(
    const FMMDPmxModel& Model,
    USkeletalMesh& Mesh,
    const TArray<UTexture2D*>& Textures,
    TArray<FString>& Warnings,
    FString& OutFailureReason)
{
    if (!ValidateMaterialTargets(Model, Mesh, OutFailureReason))
    {
        return false;
    }

    const TArray<FName> ExpectedSlotNames = BuildExpectedSlotNames(Model);
    const TArray<FSkeletalMaterial>& MeshMaterials = Mesh.GetMaterials();
    for (int32 Index = 0; Index < MeshMaterials.Num(); ++Index)
    {
        UMaterialInstanceConstant* Instance =
            CastChecked<UMaterialInstanceConstant>(MeshMaterials[Index].MaterialInterface);
        const FMMDPmxMaterial* Source = Model.Materials.IsValidIndex(Index)
            ? &Model.Materials[Index]
            : nullptr;

        Instance->Modify();
        const bool bTwoSided = Source && ((Source->DrawFlags & 0x01u) != 0);
        Instance->BasePropertyOverrides.bOverride_TwoSided = bTwoSided;
        Instance->BasePropertyOverrides.TwoSided = bTwoSided;

        if (Source)
        {
            Instance->SetVectorParameterValueEditorOnly(
                FMaterialParameterInfo(TEXT("DiffuseColor")),
                FLinearColor(
                    Source->Diffuse.X,
                    Source->Diffuse.Y,
                    Source->Diffuse.Z,
                    Source->Diffuse.W));

            UTexture2D* DiffuseTexture =
                Textures.IsValidIndex(Source->TextureIndex)
                    ? Textures[Source->TextureIndex]
                    : nullptr;
            Instance->SetTextureParameterValueEditorOnly(
                FMaterialParameterInfo(TEXT("Diffuse")), DiffuseTexture);

            UTexture2D* SphereTexture = nullptr;
            float SphereAdd = 0.0f;
            float SphereMul = 0.0f;
            if (Source->SphereMode == EPmxSphereMode::Add ||
                Source->SphereMode == EPmxSphereMode::Multiply)
            {
                SphereTexture = Textures.IsValidIndex(Source->SphereTextureIndex)
                    ? Textures[Source->SphereTextureIndex]
                    : nullptr;
                if (SphereTexture)
                {
                    SphereAdd = Source->SphereMode == EPmxSphereMode::Add ? 1.0f : 0.0f;
                    SphereMul = 1.0f - SphereAdd;
                }
                else
                {
                    Warnings.Add(FString::Printf(
                        TEXT("Material '%s' references missing sphere texture index %d"),
                        *ExpectedSlotNames[Index].ToString(),
                        Source->SphereTextureIndex));
                }
            }
            Instance->SetTextureParameterValueEditorOnly(
                FMaterialParameterInfo(TEXT("Sphere")), SphereTexture);
            Instance->SetScalarParameterValueEditorOnly(
                FMaterialParameterInfo(TEXT("SphereAddStrength")), SphereAdd);
            Instance->SetScalarParameterValueEditorOnly(
                FMaterialParameterInfo(TEXT("SphereMulStrength")), SphereMul);
        }

        Instance->UpdateStaticPermutation();
        Instance->PostEditChange();
        Instance->MarkPackageDirty();
    }
    return true;
}
}

bool FMMDPmxMaterialReimport::Reimport(
    const FString& Filename,
    USkeletalMesh& Mesh,
    FText& OutError,
    TArray<FString>& OutWarnings)
{
    using namespace MMD;

    FMMDPmxModel Model;
    const FMMDParseResult ParseResult = FMMDPmxParser::ParseFile(Filename, Model);
    OutWarnings.Append(ParseResult.Warnings);
    if (!ParseResult.bSuccess)
    {
        OutError = FText::FromString(ParseResult.Error);
        return false;
    }

    FString ValidationFailure;
    if (!ValidateMaterialTargets(Model, Mesh, ValidationFailure))
    {
        OutError = FText::FromString(
            TEXT("Selective material Reimport refused before writing textures/materials: ") +
            ValidationFailure);
        return false;
    }

    const FString BasePath = FPackageName::GetLongPackagePath(
        Mesh.GetOutermost()->GetName());
    const TArray<UTexture2D*> Textures =
        ReimportTextures(Model, Filename, BasePath, OutWarnings);

    if (!UpdateMaterialInstances(
        Model, Mesh, Textures, OutWarnings, ValidationFailure))
    {
        OutError = FText::FromString(
            TEXT("Selective material Reimport refused: ") + ValidationFailure);
        return false;
    }

    UE_LOG(LogMMD2Unreal, Display,
        TEXT("[ReimportV3] Materials updated for '%s' without touching SkeletalMesh/Skeleton state"),
        *Mesh.GetPathName());
    return true;
}
