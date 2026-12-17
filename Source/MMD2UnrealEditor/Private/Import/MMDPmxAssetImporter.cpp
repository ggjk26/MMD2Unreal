#include "Import/MMDPmxAssetImporter.h"

#include "MMD2UnrealCoreModule.h"
#include "Animation/Skeleton.h"
#include "Animation/MorphTarget.h"
#include "AssetImportTask.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "AssetToolsModule.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/Texture2D.h"
#include "Evaluation/MMDNormalizedSkeleton.h"
#include "Factories/TextureFactory.h"
#include "HAL/IConsoleManager.h"
#include "IAssetTools.h"
#include "Import/MMDImportData.h"
#include "Import/MMDControlRigBuilder.h"
#include "Import/MMDImportNames.h"
#include "Import/MMDImportOptions.h"
#include "Import/MMDLocalization.h"
#include "Import/MMDPmxPostProcessBuilder.h"
#include "Import/MMDArmConstraintCorrectionAssetFinalizer.h"
#include "Import/MMDPmxSdefBuilder.h"
#include "Import/MMDPmxIKRigFixup.h"
#include "Import/MMDTextureImportUtils.h"
#include "Model/MMDTextAsset.h"
#include "Materials/Material.h"
#include "Materials/MaterialExpressionMaterialFunctionCall.h"
#include "Materials/MaterialInstance.h"
#include "Materials/MaterialInstanceConstant.h"
#include "Materials/MaterialInstanceBasePropertyOverrides.h"
#include "Materials/MaterialFunction.h"
#include "MaterialDomain.h"
#include "MaterialEditingLibrary.h"
#include "Math/MMDCoordinateConverter.h"
#include "MeshDescription.h"
#include "Misc/App.h"
#include "Misc/PackageName.h"
#include "Misc/ScopedSlowTask.h"
#include "Misc/SecureHash.h"
#include "ObjectTools.h"
#include "PMX/MMDPmxParser.h"
#include "ReferenceSkeleton.h"
#include "Rendering/SkeletalMeshLODModel.h"
#include "Rendering/SkeletalMeshLODRenderData.h"
#include "Rendering/SkeletalMeshModel.h"
#include "Rendering/SkeletalMeshRenderData.h"
#include "Rendering/MorphTargetVertexInfoBuffers.h"
#include "RenderingThread.h"
#include "SceneUtils.h"
#include "SkeletalMeshAttributes.h"
#include "SkinnedAssetCompiler.h"
#include "UObject/Package.h"
#include "UObject/StrongObjectPtr.h"
#include "UObject/UObjectGlobals.h"
#include "RigEditor/IKRigController.h"
#include "RigEditor/IKRigDefinitionFactory.h"
#include "Rig/IKRigDefinition.h"
#include "PMX/MMDPmxExpressionData.h"
#include "Rig/Solvers/IKRigFullBodyIK.h"


namespace
{
using namespace MMD;

class FScopedPmxImportAntiAliasingOverride
{
public:
    FScopedPmxImportAntiAliasingOverride()
    {
        if (!IsInGameThread() || IsRunningCommandlet())
        {
            return;
        }

        AntiAliasingMethod = IConsoleManager::Get().FindConsoleVariable(TEXT("r.AntiAliasingMethod"));
        if (!AntiAliasingMethod || AntiAliasingMethod->GetInt() != AAM_TSR)
        {
            AntiAliasingMethod = nullptr;
            return;
        }

        // UE 5.8 validates TSR's selected global-shader permutation from the
        // render thread while synchronous editor imports repeatedly invalidate
        // viewports and compile materials. Keep those redraws on TAA for the
        // duration of this import, then restore the exact CVar stack entry.
        // Draining both transitions prevents a partially-updated view family
        // from reaching FTSRRejectShadingCS during the scoped override.
        FlushRenderingCommands();
        AntiAliasingMethod->Set(AAM_TemporalAA, ECVF_SetByTemp, OverrideTag);
        bOverridePushed = true;
        FlushRenderingCommands();
    }

    ~FScopedPmxImportAntiAliasingOverride()
    {
        if (!bOverridePushed || !AntiAliasingMethod)
        {
            return;
        }

        FlushRenderingCommands();
        AntiAliasingMethod->Unset(ECVF_SetByTemp, OverrideTag);
        FlushRenderingCommands();
    }

    FScopedPmxImportAntiAliasingOverride(const FScopedPmxImportAntiAliasingOverride&) = delete;
    FScopedPmxImportAntiAliasingOverride& operator=(const FScopedPmxImportAntiAliasingOverride&) = delete;

private:
    static inline const FName OverrideTag = TEXT("MMD2Unreal.PMXImport");
    IConsoleVariable* AntiAliasingMethod = nullptr;
    bool bOverridePushed = false;
};

FString SafeObjectName(const FString& Name, const FString& Fallback)
{
    const FString Sanitized = ObjectTools::SanitizeObjectName(Name);
    return Sanitized.IsEmpty() ? Fallback : Sanitized;
}

UPackage* CreateAssetPackage(const FString& BasePath, const FString& AssetName)
{
    return CreatePackage(*(BasePath / AssetName));
}

FString BuildPmxCommentText(const FMMDPmxModel& Model)
{
    FString Text = Model.CommentJP.IsEmpty() ? Model.CommentEN : Model.CommentJP;
    if (!Model.CommentJP.IsEmpty() && !Model.CommentEN.IsEmpty() && Model.CommentJP != Model.CommentEN)
    {
        Text += TEXT("\n\n") + Model.CommentEN;
    }
    return Text;
}

UMMDTextAsset* CreateOrUpdatePmxCommentAsset(const FMMDPmxModel& Model, const FString& BasePath,
    const FString& MeshName, TArray<FString>& Warnings)
{
    const FString AssetName = TEXT("RM_") + SafeObjectName(MeshName, TEXT("Model"));
    const FString ObjectPath = BasePath / AssetName + TEXT(".") + AssetName;
    UMMDTextAsset* TextAsset = LoadObject<UMMDTextAsset>(nullptr, *ObjectPath, nullptr, LOAD_NoWarn);
    const bool bCreated = TextAsset == nullptr;
    UPackage* Package = bCreated ? CreateAssetPackage(BasePath, AssetName) : TextAsset->GetOutermost();
    if (!Package)
    {
        Warnings.Add(FString::Printf(TEXT("Unable to create PMX comment asset package: %s"), *ObjectPath));
        return nullptr;
    }

    if (bCreated)
    {
        TextAsset = NewObject<UMMDTextAsset>(Package, *AssetName, RF_Public | RF_Standalone);
    }
    else
    {
        TextAsset->Modify();
    }
    if (!TextAsset)
    {
        Warnings.Add(FString::Printf(TEXT("Unable to create PMX comment asset: %s"), *ObjectPath));
        return nullptr;
    }

    TextAsset->Text = BuildPmxCommentText(Model);
    TextAsset->PostEditChange();
    TextAsset->MarkPackageDirty();
    if (bCreated) FAssetRegistryModule::AssetCreated(TextAsset);
    return TextAsset;
}

UMaterial* GetOrCreateMasterMaterial(const FString& BasePath, const FString& ModelName)
{
    // Keep one canonical parent per imported model. The model-level MSi_
    // instance below is the single replacement point for all of that model's
    // final Mi_ instances.
    const FString AssetName = TEXT("MS_") + SafeObjectName(ModelName, TEXT("Model"));
    const FString ObjectPath = BasePath / AssetName + TEXT(".") + AssetName;
    UMaterial* Material = LoadObject<UMaterial>(nullptr, *ObjectPath, nullptr, LOAD_NoWarn);
    const bool bCreated = Material == nullptr;
    UPackage* Package = bCreated ? CreateAssetPackage(BasePath, AssetName) : Material->GetOutermost();
    if (bCreated) Material = NewObject<UMaterial>(Package, *AssetName, RF_Public | RF_Standalone);
    if (!Material) return nullptr;

    // This is a user-editable parent. Do not rebuild it on every PMX import: a
    // later import must preserve deliberate edits made to the model's one
    // canonical master. The default remains single-sided; PMX double-sided
    // flags are represented by final child-instance property overrides below.
    if (!bCreated)
    {
        return Material;
    }

    // PMX alpha is represented as masked dither. The canonical master is
    // intentionally single-sided; only a child with DrawFlag::DoubleSided
    // receives a TwoSided base-property override.
    Material->BlendMode = BLEND_Masked;
    Material->TwoSided = false;

    UMaterialFunction* MaterialFunction = LoadObject<UMaterialFunction>(
        nullptr, TEXT("/MMD2Unreal/Materials/MF_MMD_RedialC.MF_MMD_RedialC"), nullptr, LOAD_NoWarn);
    if (!MaterialFunction)
    {
        UE_LOG(LogMMD2Unreal, Error,
            TEXT("Required material function /MMD2Unreal/Materials/MF_MMD_RedialC is unavailable"));
        return nullptr;
    }

    // This checked-in function is the stable material contract. It owns every
    // texture and parameter, while the generated master only forwards named
    // outputs to the corresponding UE material channels.
    auto* FunctionCall = Cast<UMaterialExpressionMaterialFunctionCall>(
        UMaterialEditingLibrary::CreateMaterialExpression(
            Material, UMaterialExpressionMaterialFunctionCall::StaticClass(), -300, -100));
    if (!FunctionCall) return nullptr;
    FunctionCall->MaterialFunction = MaterialFunction;
    FunctionCall->UpdateFromFunctionResource();

    const bool bConnected =
        UMaterialEditingLibrary::ConnectMaterialProperty(FunctionCall, TEXT("BaseColor"), MP_BaseColor) &&
        UMaterialEditingLibrary::ConnectMaterialProperty(FunctionCall, TEXT("Metallic"), MP_Metallic) &&
        UMaterialEditingLibrary::ConnectMaterialProperty(FunctionCall, TEXT("Roughness"), MP_Roughness) &&
        UMaterialEditingLibrary::ConnectMaterialProperty(FunctionCall, TEXT("Specular"), MP_Specular) &&
        UMaterialEditingLibrary::ConnectMaterialProperty(FunctionCall, TEXT("Emissive"), MP_EmissiveColor) &&
        UMaterialEditingLibrary::ConnectMaterialProperty(FunctionCall, TEXT("Normal"), MP_Normal) &&
        UMaterialEditingLibrary::ConnectMaterialProperty(FunctionCall, TEXT("Anisotropy"), MP_Anisotropy) &&
        UMaterialEditingLibrary::ConnectMaterialProperty(FunctionCall, TEXT("Opacity"), MP_Opacity) &&
        UMaterialEditingLibrary::ConnectMaterialProperty(FunctionCall, TEXT("Opacity"), MP_OpacityMask) &&
        UMaterialEditingLibrary::ConnectMaterialProperty(FunctionCall, TEXT("WPO"), MP_WorldPositionOffset);
    if (!bConnected)
    {
        UE_LOG(LogMMD2Unreal, Error,
            TEXT("MF_MMD_RedialC does not expose the complete generated-master channel contract"));
        return nullptr;
    }
    Material->DitherOpacityMask = true;
    // Arrange all reachable expressions after the final property connections
    // so the generated graph is readable and nodes do not overlap on import.
    UMaterialEditingLibrary::LayoutMaterialExpressions(Material);
    UMaterialEditingLibrary::RecompileMaterial(Material);
    Material->MarkPackageDirty();
    if (bCreated) FAssetRegistryModule::AssetCreated(Material);
    return Material;
}

UMaterialInstanceConstant* GetOrCreateMaterialInstance(const FString& BasePath, const FString& AssetName,
    UMaterialInterface* Parent)
{
    if (!Parent) return nullptr;

    const FString ObjectPath = BasePath / AssetName + TEXT(".") + AssetName;
    UMaterialInstanceConstant* Instance = LoadObject<UMaterialInstanceConstant>(nullptr, *ObjectPath, nullptr, LOAD_NoWarn);
    const bool bCreated = Instance == nullptr;
    UPackage* Package = bCreated ? CreateAssetPackage(BasePath, AssetName) : Instance->GetOutermost();
    if (!Package) return nullptr;

    if (bCreated)
    {
        Instance = NewObject<UMaterialInstanceConstant>(Package, *AssetName, RF_Public | RF_Standalone);
    }
    else
    {
        Instance->Modify();
    }
    if (!Instance) return nullptr;

    // Reimporting keeps the model-level MSi_ and final Mi_ assets attached to
    // the current parent chain. This also migrates an asset created by an
    // earlier importer version if the new name already exists in the package.
    if (bCreated || Instance->Parent != Parent)
    {
        Instance->SetParentEditorOnly(Parent);
    }
    Instance->PostEditChange();
    Instance->MarkPackageDirty();
    if (bCreated) FAssetRegistryModule::AssetCreated(Instance);
    return Instance;
}

TArray<UTexture2D*> ImportTextures(const FMMDPmxModel& Model, const FString& PmxFilename, const FString& BasePath,
    TArray<FString>& Warnings)
{
    TArray<UTexture2D*> Textures;
    Textures.Init(nullptr, Model.Textures.Num());
    IAssetTools& AssetTools = FAssetToolsModule::GetModule().Get();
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

    TArray<FString> NormalizedTextureReferences;
    NormalizedTextureReferences.SetNum(Model.Textures.Num());
    TArray<FString> NormalizedTexturePaths;
    NormalizedTexturePaths.SetNum(Model.Textures.Num());
    TSet<FString> SphereTexturePaths;
    for (int32 Index = 0; Index < Model.Textures.Num(); ++Index)
    {
        FString& TextureReference = NormalizedTextureReferences[Index];
        TextureReference = MMDImportNames::NormalizePmxTextureReference(Model.Textures[Index]);
        FString& FullPath = NormalizedTexturePaths[Index];
        FullPath = FPaths::ConvertRelativePathToFull(
            FPaths::Combine(FPaths::GetPath(PmxFilename), TextureReference));
        FPaths::NormalizeFilename(FullPath);
        if (SphereTextureIndices.Contains(Index))
        {
            SphereTexturePaths.Add(FullPath);
        }
    }

    // Set the final asset name on the import task itself. This keeps naming out
    // of the post-import path, which otherwise makes every texture go through
    // an additional asset rename and package update.
    TArray<UAssetImportTask*> ImportTasks;
    TArray<FString> ImportTaskPaths;
    TSet<FString> ScheduledPaths;
    TSet<FName> ReservedAssetNames;
    UTextureFactory* TextureFactory = nullptr;
    for (int32 Index = 0; Index < Model.Textures.Num(); ++Index)
    {
        const FString& FullPath = NormalizedTexturePaths[Index];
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

        const FString SourceFilename = FPaths::GetCleanFilename(FullPath);
        const FString SourceAssetName = SafeObjectName(
            ObjectTools::SanitizeObjectName(FPaths::GetBaseFilename(SourceFilename)), TEXT("Texture"));
        const FString DesiredAssetName = MMDImportNames::MakeImportedTextureAssetName(
            SourceAssetName, NormalizedTextureReferences[Index], SphereTexturePaths.Contains(FullPath));

        FString UniquePackageName;
        FString UniqueAssetName;
        for (int32 Suffix = 0;; ++Suffix)
        {
            const FString CandidateName = Suffix == 0
                ? DesiredAssetName
                : DesiredAssetName + FString::Printf(TEXT("_%d"), Suffix);
            AssetTools.CreateUniqueAssetName(
                TextureDestination / CandidateName, TEXT(""), UniquePackageName, UniqueAssetName);
            if (!ReservedAssetNames.Contains(FName(*UniqueAssetName)))
            {
                break;
            }
        }
        ReservedAssetNames.Add(FName(*UniqueAssetName));

        if (!TextureFactory)
        {
            TextureFactory = NewObject<UTextureFactory>(GetTransientPackage());
            TextureFactory->AddToRoot();
            MMDTextureImportUtils::ConfigureColorTextureFactory(*TextureFactory);
        }

        // PMX sphere maps are commonly PNG data with a .spa/.sph suffix. The
        // legacy texture factory identifies the image by its bytes, so teach
        // it these two source suffixes while retaining the normal image path.
        const FString Extension = FPaths::GetExtension(FullPath);
        if (Extension.Equals(TEXT("spa"), ESearchCase::IgnoreCase) ||
            Extension.Equals(TEXT("sph"), ESearchCase::IgnoreCase))
        {
            TextureFactory->Formats.AddUnique(Extension + TEXT(";Texture"));
        }

        UAssetImportTask* ImportTask = NewObject<UAssetImportTask>(GetTransientPackage());
        ImportTask->AddToRoot();
        ImportTask->Filename = FullPath;
        ImportTask->DestinationPath = TextureDestination;
        ImportTask->DestinationName = UniqueAssetName;
        ImportTask->bReplaceExisting = true;
        ImportTask->bReplaceExistingSettings = true;
        ImportTask->bAutomated = true;
        ImportTask->bSave = false;
        ImportTask->bAsync = false;
        ImportTask->Factory = TextureFactory;
        ImportTasks.Add(ImportTask);
        ImportTaskPaths.Add(FullPath);
    }

    if (!ImportTasks.IsEmpty())
    {
        // UE's content heuristic can briefly classify a PMX color texture as
        // a normal map before ConfigureAsColorTexture repairs the final asset.
        // Suppress that misleading global toast only for this synchronous PMX
        // texture batch, then restore the editor's previous notification state.
        MMDTextureImportUtils::FScopedImportNotificationSuppression NotificationSuppression;
        AssetTools.ImportAssetTasks(ImportTasks);
    }

    TMap<FString, UTexture2D*> ImportedByPath;
    for (int32 TaskIndex = 0; TaskIndex < ImportTasks.Num(); ++TaskIndex)
    {
        const TArray<UObject*>& Imported = ImportTasks[TaskIndex]->GetObjects();
        UTexture2D* Texture = nullptr;
        for (UObject* ImportedObject : Imported)
        {
            if (UTexture2D* ImportedTexture = Cast<UTexture2D>(ImportedObject))
            {
                MMDTextureImportUtils::ConfigureAsColorTexture(*ImportedTexture);
                Texture = Texture ? Texture : ImportedTexture;
            }
        }
        if (!Texture)
        {
            Warnings.Add(FString::Printf(TEXT("Failed to import PMX texture: %s"), *ImportTaskPaths[TaskIndex]));
            continue;
        }
        ImportedByPath.Add(ImportTaskPaths[TaskIndex], Texture);
    }

    for (int32 Index = 0; Index < NormalizedTexturePaths.Num(); ++Index)
    {
        if (UTexture2D** Imported = ImportedByPath.Find(NormalizedTexturePaths[Index]))
        {
            Textures[Index] = *Imported;
        }
    }

    for (UAssetImportTask* ImportTask : ImportTasks)
    {
        ImportTask->RemoveFromRoot();
    }
    if (TextureFactory)
    {
        TextureFactory->RemoveFromRoot();
    }
    return Textures;
}

TArray<UMaterialInterface*> CreateMaterials(const FMMDPmxModel& Model, const FString& BasePath,
    const FString& ModelName, const TArray<UTexture2D*>& Textures, TArray<FName>& OutSlotNames, TArray<FString>& Warnings)
{
    TArray<UMaterialInterface*> Result;
    const FString MaterialPath = BasePath / TEXT("Materials");
    const FString MotherMaterialPath = MaterialPath / TEXT("MotherMat");
    const FString ModelTag = SafeObjectName(ModelName, TEXT("Model"));
    UMaterial* Master = GetOrCreateMasterMaterial(MotherMaterialPath, ModelTag);
    if (!Master)
    {
        Warnings.Add(TEXT("Unable to create PMX master material; using engine default material"));
    }

    UMaterialInstanceConstant* ModelInstance = Master
        ? GetOrCreateMaterialInstance(MotherMaterialPath, TEXT("MSi_") + ModelTag, Master)
        : nullptr;
    if (!ModelInstance)
    {
        Warnings.Add(TEXT("Unable to create PMX model material instance; using engine default material"));
    }

    TSet<FName> UsedNames;
    const int32 Count = FMath::Max(Model.Materials.Num(), 1);
    Result.Reserve(Count);
    OutSlotNames.Reserve(Count);
    for (int32 Index = 0; Index < Count; ++Index)
    {
        const FMMDPmxMaterial* Source = Model.Materials.IsValidIndex(Index) ? &Model.Materials[Index] : nullptr;
        FString Name = SafeObjectName(Source ? Source->NameJP : FString(), FString::Printf(TEXT("Material_%d"), Index));
        FName SlotName(*Name);
        if (UsedNames.Contains(SlotName)) SlotName = FName(*(Name + FString::Printf(TEXT("_%d"), Index)));
        UsedNames.Add(SlotName);
        OutSlotNames.Add(SlotName);

        if (!Master || !ModelInstance)
        {
            Result.Add(UMaterial::GetDefaultMaterial(MD_Surface));
            continue;
        }
        const bool bTwoSided = Source && ((Source->DrawFlags & 0x01u) != 0);
        const FString AssetName = TEXT("Mi_") + ModelTag + TEXT("_") + SlotName.ToString();
        UMaterialInstanceConstant* Instance = GetOrCreateMaterialInstance(MaterialPath, AssetName, ModelInstance);
        if (!Instance)
        {
            Result.Add(UMaterial::GetDefaultMaterial(MD_Surface));
            continue;
        }
        Instance->Modify();
        Instance->BasePropertyOverrides.bOverride_TwoSided = bTwoSided;
        Instance->BasePropertyOverrides.TwoSided = bTwoSided;
        Instance->UpdateStaticPermutation();
        if (Source)
        {
            Instance->SetVectorParameterValueEditorOnly(FMaterialParameterInfo(TEXT("DiffuseColor")),
                FLinearColor(Source->Diffuse.X, Source->Diffuse.Y, Source->Diffuse.Z, Source->Diffuse.W));
            if (Textures.IsValidIndex(Source->TextureIndex) && Textures[Source->TextureIndex])
            {
                Instance->SetTextureParameterValueEditorOnly(FMaterialParameterInfo(TEXT("Diffuse")), Textures[Source->TextureIndex]);
            }
            // Apply the PMX sphere (matcap) texture according to its mode:
            // Add = added on top of the diffuse result, Multiply = multiplied
            // with it. SubTexture is not handled by the default material yet.
            if (Source->SphereMode == EPmxSphereMode::Add || Source->SphereMode == EPmxSphereMode::Multiply)
            {
                if (Textures.IsValidIndex(Source->SphereTextureIndex) && Textures[Source->SphereTextureIndex])
                {
                    Instance->SetTextureParameterValueEditorOnly(FMaterialParameterInfo(TEXT("Sphere")), Textures[Source->SphereTextureIndex]);
                    const float Strength = Source->SphereMode == EPmxSphereMode::Add ? 1.0f : 0.0f;
                    Instance->SetScalarParameterValueEditorOnly(FMaterialParameterInfo(TEXT("SphereAddStrength")), Strength);
                    Instance->SetScalarParameterValueEditorOnly(FMaterialParameterInfo(TEXT("SphereMulStrength")), 1.0f - Strength);
                }
                else
                {
                    Warnings.Add(FString::Printf(TEXT("Material %s references a missing sphere texture index %d"), *Name, Source->SphereTextureIndex));
                }
            }
        }
        Instance->PostEditChange();
        Instance->MarkPackageDirty();
        Result.Add(Instance);
    }
    return Result;
}

bool AccumulateVertexMorphOffsets(const FMMDPmxModel& Model, int32 MorphIndex, float Weight,
    TMap<int32, FVector3f>& OutOffsets, TSet<int32>& ActiveMorphs, TArray<FString>& Warnings)
{
    if (!Model.Morphs.IsValidIndex(MorphIndex) || FMath::IsNearlyZero(Weight))
    {
        return false;
    }

    if (ActiveMorphs.Contains(MorphIndex))
    {
        Warnings.AddUnique(FString::Printf(
            TEXT("Cyclic PMX group/flip morph reference at index %d"), MorphIndex));
        return false;
    }

    ActiveMorphs.Add(MorphIndex);
    const FMMDPmxMorph& Morph = Model.Morphs[MorphIndex];
    bool bAdded = false;
    if (Morph.Type == EPmxMorphType::Vertex)
    {
        for (const FMMDPmxVertexMorphOffset& Offset : Morph.VertexOffsets)
        {
            if (!Model.Vertices.IsValidIndex(Offset.VertexIndex)) continue;
            OutOffsets.FindOrAdd(Offset.VertexIndex) += Offset.Offset * Weight;
            bAdded = true;
        }
    }
    else if (Morph.Type == EPmxMorphType::Group || Morph.Type == EPmxMorphType::Flip)
    {
        for (const FMMDPmxGroupMorphOffset& Group : Morph.GroupOffsets)
        {
            bAdded |= AccumulateVertexMorphOffsets(
                Model, Group.MorphIndex, Weight * Group.Weight, OutOffsets, ActiveMorphs, Warnings);
        }
    }
    ActiveMorphs.Remove(MorphIndex);
    return bAdded;
}

bool BuildFlattenedVertexMorph(const FMMDPmxModel& Model, int32 MorphIndex,
    TMap<int32, FVector3f>& OutOffsets, TArray<FString>& Warnings)
{
    OutOffsets.Reset();
    TSet<int32> ActiveMorphs;
    return AccumulateVertexMorphOffsets(Model, MorphIndex, 1.0f, OutOffsets, ActiveMorphs, Warnings) &&
        !OutOffsets.IsEmpty();
}

TArray<bool> BuildReferencedPmxVertexMask(const FMMDPmxModel& Model)
{
    TArray<bool> ReferencedVertices;
    ReferencedVertices.Init(false, Model.Vertices.Num());
    for (const int32 SourceVertexIndex : Model.Indices)
    {
        if (ReferencedVertices.IsValidIndex(SourceVertexIndex))
        {
            ReferencedVertices[SourceVertexIndex] = true;
        }
    }
    return ReferencedVertices;
}

bool HasRenderableVertexMorphOffsets(const TMap<int32, FVector3f>& MorphOffsets,
    const TArray<bool>& ReferencedVertices,
    float PositionScale)
{
    for (const TPair<int32, FVector3f>& Offset : MorphOffsets)
    {
        if (ReferencedVertices.IsValidIndex(Offset.Key) && ReferencedVertices[Offset.Key] &&
            !(Offset.Value * PositionScale).IsNearlyZero())
        {
            return true;
        }
    }
    return false;
}

struct FMMDPreparedMorph
{
    int32 SourceIndex = INDEX_NONE;
    FString SourceNameJP;
    FName AssetName = NAME_None;
    TMap<int32, FVector3f> VertexOffsets;
};

using FMMDPreparedMorphs = TArray<FMMDPreparedMorph>;

void BuildPreparedMorphs(const FMMDPmxModel& Model, float PositionScale,
    FMMDPreparedMorphs& OutMorphs, TArray<FString>& Warnings)
{
    OutMorphs.Reset();
    const TArray<bool> ReferencedVertices = BuildReferencedPmxVertexMask(Model);
    TSet<FName> UsedMorphNames;

    for (int32 MorphIndex = 0; MorphIndex < Model.Morphs.Num(); ++MorphIndex)
    {
        const FMMDPmxMorph& SourceMorph = Model.Morphs[MorphIndex];
        const FName ExpressionName = MMDImportNames::MakeUniqueMorphAssetName(
            SourceMorph.NameJP, MorphIndex, UsedMorphNames);

        FMMDPreparedMorph Prepared;
        Prepared.VertexOffsets.Reset();
        if (!BuildFlattenedVertexMorph(Model, MorphIndex, Prepared.VertexOffsets, Warnings) ||
            !HasRenderableVertexMorphOffsets(Prepared.VertexOffsets, ReferencedVertices, PositionScale))
        {
            continue;
        }

        Prepared.SourceIndex = MorphIndex;
        Prepared.SourceNameJP = SourceMorph.NameJP;
        Prepared.AssetName = ExpressionName;
        if (Prepared.AssetName != FName(*SourceMorph.NameJP))
        {
            Warnings.Add(FString::Printf(
                TEXT("PMX morph '%s' uses UE-safe asset name '%s'"),
                *SourceMorph.NameJP, *Prepared.AssetName.ToString()));
        }
        OutMorphs.Add(MoveTemp(Prepared));
    }
}

bool BuildMeshDescription(const FMMDPmxModel& Model, const FMMDNormalizedSkeleton& Skeleton,
    const FMMDCoordinateConverter& Converter, const TArray<FName>& SlotNames,
    const FMMDPreparedMorphs& PreparedMorphs, FMeshDescription& OutDescription,
    bool bImportMorphTargets, TArray<FString>& Warnings)
{
    FSkeletalMeshAttributes Attributes(OutDescription);
    Attributes.Register();
    Attributes.RegisterImportPointIndexAttribute();
    auto Positions = Attributes.GetVertexPositions();
    auto Normals = Attributes.GetVertexInstanceNormals();
    auto Tangents = Attributes.GetVertexInstanceTangents();
    auto BinormalSigns = Attributes.GetVertexInstanceBinormalSigns();
    auto UVs = Attributes.GetVertexInstanceUVs();
    UVs.SetNumChannels(1);
    auto MaterialSlotNames = Attributes.GetPolygonGroupMaterialSlotNames();
    auto ImportPointIndices = OutDescription.VertexAttributes().GetAttributesRef<int32>(MeshAttribute::Vertex::ImportPointIndex);
    auto SkinWeights = Attributes.GetVertexSkinWeights();

    TArray<FVertexID> VertexIds;
    VertexIds.Reserve(Model.Vertices.Num());
    int32 SdefCount = 0;
    int32 QdefCount = 0;
    int32 RepairedWeights = 0;

    // PMX files frequently carry vertices that no triangle references
    // (editing leftovers) or stray vertices parked thousands of units away.
    // They never render, but MeshDescription emits every created vertex into
    // the built LOD where they inflate mesh bounds and drag the editor
    // preview camera out to frame empty space.  Emit only referenced
    // vertices and keep VertexIds aligned with PMX indices via invalid IDs.
    const TArray<bool> ReferencedVertex = BuildReferencedPmxVertexMask(Model);
    int32 UnreferencedVertexCount = 0;
    TArray<float> ReferencedRadii;
    ReferencedRadii.Reserve(Model.Vertices.Num());

    for (int32 SourceVertexIndex = 0; SourceVertexIndex < Model.Vertices.Num(); ++SourceVertexIndex)
    {
        if (!ReferencedVertex[SourceVertexIndex])
        {
            VertexIds.Add(FVertexID());
            ++UnreferencedVertexCount;
            continue;
        }
        const FMMDPmxVertex& Source = Model.Vertices[SourceVertexIndex];
        const FVertexID VertexId = OutDescription.CreateVertex();
        VertexIds.Add(VertexId);
        const FVector3f UnrealPosition(Converter.ToUnrealPosition(Source.Position));
        Positions[VertexId] = UnrealPosition;
        ReferencedRadii.Add(UnrealPosition.Size());
        ImportPointIndices[VertexId] = SourceVertexIndex;

        TArray<UE::AnimationCore::FBoneWeight, TInlineAllocator<4>> Weights;
        for (int32 InfluenceIndex = 0; InfluenceIndex < 4; ++InfluenceIndex)
        {
            const int32 SourceBoneIndex = Source.BoneIndices[InfluenceIndex];
            const float Weight = Source.BoneWeights[InfluenceIndex];
            if (!Skeleton.SourceToNormalized.IsValidIndex(SourceBoneIndex) || !FMath::IsFinite(Weight) || Weight <= 0.0f) continue;
            const int32 BoneIndex = Skeleton.SourceToNormalized[SourceBoneIndex];
            if (BoneIndex == INDEX_NONE) continue;
            Weights.Emplace(static_cast<FBoneIndexType>(BoneIndex), FMath::Clamp(Weight, 0.0f, 1.0f));
        }
        if (Weights.IsEmpty())
        {
            Weights.Emplace(static_cast<FBoneIndexType>(0), 1.0f);
            ++RepairedWeights;
        }
        SkinWeights.Set(VertexId, MakeArrayView(Weights));
        if (Source.WeightType == EPmxWeightType::Sdef) ++SdefCount;
        if (Source.WeightType == EPmxWeightType::Qdef) ++QdefCount;
    }
    if (SdefCount > 0) Warnings.Add(FString::Printf(TEXT("%d SDEF vertices use BDEF2 display approximation; source type remains in PMX"), SdefCount));
    if (QdefCount > 0) Warnings.Add(FString::Printf(TEXT("%d QDEF vertices use linear skinning display approximation; source type remains in PMX"), QdefCount));
    if (RepairedWeights > 0) Warnings.Add(FString::Printf(TEXT("Repaired empty/invalid weights on %d vertices"), RepairedWeights));

    Attributes.ReserveNewBones(Skeleton.Bones.Num());
    auto BoneNames = Attributes.GetBoneNames();
    auto BoneParents = Attributes.GetBoneParentIndices();
    auto BonePoses = Attributes.GetBonePoses();
    for (int32 BoneIndex = 0; BoneIndex < Skeleton.Bones.Num(); ++BoneIndex)
    {
        const FMMDNormalizedBone& Bone = Skeleton.Bones[BoneIndex];
        const FBoneID BoneId = Attributes.CreateBone();
        BoneNames[BoneId] = Bone.AssetName;
        BoneParents[BoneId] = Bone.ParentIndex;
        BonePoses[BoneId] = FTransform(FQuat::Identity,
            Converter.ToUnrealDirection(Bone.RefLocalTranslation) * Converter.GetSettings().CentimetersPerMmdUnit, FVector::OneVector);
    }

    TArray<FPolygonGroupID> Groups;
    const int32 GroupCount = FMath::Max(SlotNames.Num(), 1);
    Groups.Reserve(GroupCount);
    for (int32 Index = 0; Index < GroupCount; ++Index)
    {
        const FPolygonGroupID Group = OutDescription.CreatePolygonGroup();
        Groups.Add(Group);
        MaterialSlotNames[Group] = SlotNames.IsValidIndex(Index) ? SlotNames[Index] : FName(TEXT("Material_0"));
    }

    TArray<int32> TriangleMaterials;
    TriangleMaterials.Init(0, Model.Indices.Num() / 3);
    int32 IndexCursor = 0;
    for (int32 MaterialIndex = 0; MaterialIndex < Model.Materials.Num(); ++MaterialIndex)
    {
        const int32 End = FMath::Min(IndexCursor + Model.Materials[MaterialIndex].SurfaceIndexCount, Model.Indices.Num());
        for (int32 SurfaceIndex = IndexCursor; SurfaceIndex + 2 < End; SurfaceIndex += 3)
        {
            TriangleMaterials[SurfaceIndex / 3] = MaterialIndex;
        }
        IndexCursor = End;
    }

    for (int32 TriangleIndex = 0; TriangleIndex < TriangleMaterials.Num(); ++TriangleIndex)
    {
        TArray<FVertexInstanceID, TInlineAllocator<3>> Instances;
        bool bValid = true;
        // PMX and UE are both left-handed, while their mesh front-face winding
        // conventions differ in this direct MeshDescription path. Keep the
        // established PMX winding reversal independently of the axis basis.
        static constexpr int32 Winding[3] = {0, 2, 1};
        for (int32 Corner = 0; Corner < 3; ++Corner)
        {
            const int32 SourceVertexIndex = Model.Indices[TriangleIndex * 3 + Winding[Corner]];
            if (!VertexIds.IsValidIndex(SourceVertexIndex) || VertexIds[SourceVertexIndex] == INDEX_NONE)
            {
                bValid = false;
                break;
            }
            const FVertexInstanceID Instance = OutDescription.CreateVertexInstance(VertexIds[SourceVertexIndex]);
            Instances.Add(Instance);
            const FMMDPmxVertex& Source = Model.Vertices[SourceVertexIndex];
            Normals[Instance] = FVector3f(Converter.ToUnrealDirection(Source.Normal).GetSafeNormal());
            Tangents[Instance] = FVector3f::ZeroVector;
            BinormalSigns[Instance] = 1.0f;
            UVs.Set(Instance, 0, Source.UV);
        }
        if (!bValid)
        {
            Warnings.Add(FString::Printf(TEXT("Skipped triangle %d with invalid vertex index"), TriangleIndex));
            continue;
        }
        const int32 MaterialIndex = FMath::Clamp(TriangleMaterials[TriangleIndex], 0, Groups.Num() - 1);
        OutDescription.CreatePolygon(Groups[MaterialIndex], Instances);
    }

    if (UnreferencedVertexCount > 0)
    {
        Warnings.Add(FString::Printf(
            TEXT("Dropped %d unreferenced PMX vertices before mesh build; they would have inflated mesh bounds"),
            UnreferencedVertexCount));
    }
    if (ReferencedRadii.Num() > 0)
    {
        // Robust outlier probe: a handful of referenced-but-stray vertices
        // stretches bounds without being visually obvious in the source.
        ReferencedRadii.Sort();
        const float TypicalRadius = FMath::Max(ReferencedRadii[ReferencedRadii.Num() * 9 / 10], 1.0f);
        const float MaxRadius = ReferencedRadii.Last();
        if (MaxRadius > TypicalRadius * 100.0f)
        {
            int32 FarVertexCount = 0;
            for (const float Radius : ReferencedRadii)
            {
                if (Radius > TypicalRadius * 10.0f) ++FarVertexCount;
            }
            Warnings.Add(FString::Printf(
                TEXT("%d referenced vertices sit abnormally far from the origin (max %.0fcm vs typical %.0fcm); "
                    "mesh bounds and the preview camera will cover that volume. Consider cleaning the source PMX."),
                FarVertexCount, MaxRadius, TypicalRadius));
        }
    }

    if (!bImportMorphTargets) return OutDescription.Polygons().Num() > 0;
    for (const FMMDPreparedMorph& PreparedMorph : PreparedMorphs)
    {
        const FName MorphName = PreparedMorph.AssetName;
        const TMap<int32, FVector3f>& VertexOffsets = PreparedMorph.VertexOffsets;

        // Keep the committed MeshDescription morph set aligned with renderable
        // data.  PMX commonly contains editor-only morphs whose offsets point
        // at vertices that are not referenced by any polygon.  Registering an
        // empty attribute for those entries makes the later SkeletalMesh build
        // create empty placeholders which can overwrite the explicit manual
        // MorphTarget list.  The manual path below still preserves every
        // renderable morph and expands its deltas across UV/material seams.
        bool bHasMappedDelta = false;
        for (const TPair<int32, FVector3f>& Offset : VertexOffsets)
        {
            if (!VertexIds.IsValidIndex(Offset.Key) || VertexIds[Offset.Key] == INDEX_NONE)
            {
                continue;
            }
            const FVector3f PositionDelta = FVector3f(
                Converter.ToUnrealDirection(Offset.Value) * Converter.GetSettings().CentimetersPerMmdUnit);
            if (!PositionDelta.IsNearlyZero())
            {
                bHasMappedDelta = true;
                break;
            }
        }
        if (!bHasMappedDelta)
        {
            Warnings.Add(FString::Printf(
                TEXT("PMX morph '%s' has no referenced render vertex in MeshDescription"),
                *PreparedMorph.SourceNameJP));
            continue;
        }
        if (!Attributes.RegisterMorphTargetAttribute(MorphName, false))
        {
            Warnings.Add(FString::Printf(TEXT("Skipped duplicate/invalid vertex morph '%s'"), *PreparedMorph.SourceNameJP));
            continue;
        }
        auto Deltas = Attributes.GetVertexMorphPositionDelta(MorphName);
        for (const TPair<int32, FVector3f>& Offset : VertexOffsets)
        {
            if (VertexIds.IsValidIndex(Offset.Key) && VertexIds[Offset.Key] != INDEX_NONE)
            {
                Deltas.Set(VertexIds[Offset.Key], FVector3f(
                    Converter.ToUnrealDirection(Offset.Value) * Converter.GetSettings().CentimetersPerMmdUnit));
            }
        }
    }
    return OutDescription.Polygons().Num() > 0;
}

// AMAP5-style direct LOD construction. The important invariant is established
// at the point where each final soft vertex is appended: its original PMX
// vertex index is recorded in OutPmxToFinalVertices. MorphTarget SourceIdx
// values therefore never depend on MeshDescription builder ordering.
bool BuildDirectSkeletalMeshLODModel(const FMMDPmxModel& Model,
    const FMMDNormalizedSkeleton& Skeleton, const FMMDCoordinateConverter& Converter,
    USkeletalMesh& Mesh, TArray<TArray<int32>>& OutPmxToFinalVertices,
    FBox& OutBounds, TArray<FString>& Warnings)
{
    if (Model.Vertices.IsEmpty() || Model.Indices.Num() < 3)
    {
        return false;
    }

    FSkeletalMeshModel* ImportedModel = Mesh.GetImportedModel();
    if (!ImportedModel)
    {
        return false;
    }
    ImportedModel->LODModels.Empty();
    ImportedModel->LODModels.Add(new FSkeletalMeshLODModel());
    FSkeletalMeshLODModel& LODModel = ImportedModel->LODModels[0];

    struct FSectionBuild
    {
        int32 MaterialIndex = 0;
        int32 MaxInfluences = 1;
        TArray<FSoftSkinVertex> SoftVertices;
        TArray<int32> BoneMap;
        TArray<uint32> LocalIndices;
        TArray<int32> LocalSourcePmx;
        TArray<FVector3f> SourceNormals;
        TArray<FVector3f> TangentAccum;
        TArray<FVector3f> BitangentAccum;
    };

    const int32 SectionCount = FMath::Max(Model.Materials.Num(), 1);
    TArray<FSectionBuild> SectionBuilds;
    SectionBuilds.SetNum(SectionCount);
    for (int32 SectionIndex = 0; SectionIndex < SectionCount; ++SectionIndex)
    {
        SectionBuilds[SectionIndex].MaterialIndex = SectionIndex;
    }

    OutPmxToFinalVertices.Reset();
    OutPmxToFinalVertices.SetNum(Model.Vertices.Num());
    FVector3f BoundsMin = FVector3f::ZeroVector;
    FVector3f BoundsMax = FVector3f::ZeroVector;
    bool bHasBounds = false;
    int32 SdefCount = 0;
    int32 QdefCount = 0;
    int32 RepairedWeights = 0;
    int32 InvalidTriangleCount = 0;
    int32 DegenerateTriangleCount = 0;
    TSet<int32> ReferencedPmxVertices;
    TSet<int32> ActiveBoneIndices;

    auto AddSectionVertex = [&](FSectionBuild& Section, const int32 PmxIndex) -> int32
    {
        const FMMDPmxVertex& Source = Model.Vertices[PmxIndex];
        FSoftSkinVertex SoftVertex =
        {
            FVector3f::ZeroVector,
            FVector3f::ZeroVector,
            FVector3f::ZeroVector,
            FVector4f(0.0f, 0.0f, 1.0f, 1.0f)
        };
        SoftVertex.Position = FVector3f(Converter.ToUnrealPosition(Source.Position));
        SoftVertex.Color = FColor::White;
        SoftVertex.TangentX = FVector3f::ZeroVector;
        SoftVertex.TangentY = FVector3f::ZeroVector;
        SoftVertex.TangentZ = FVector4f(0.0f, 0.0f, 1.0f, 1.0f);
        for (int32 UvIndex = 0; UvIndex < MAX_TEXCOORDS; ++UvIndex)
        {
            SoftVertex.UVs[UvIndex] = FVector2f::ZeroVector;
        }
        SoftVertex.UVs[0] = Source.UV;

        struct FInfluence
        {
            int32 BoneIndex = INDEX_NONE;
            float Weight = 0.0f;
        };
        // QDEF uses the same four-bone linear weights as BDEF4. Source PMX
        // type/weights stay in import metadata; there is no runtime DQS path.
        TArray<FInfluence, TInlineAllocator<4>> Influences;
        for (int32 InfluenceIndex = 0; InfluenceIndex < 4; ++InfluenceIndex)
        {
            const int32 SourceBoneIndex = Source.BoneIndices[InfluenceIndex];
            const float Weight = Source.BoneWeights[InfluenceIndex];
            if (!Skeleton.SourceToNormalized.IsValidIndex(SourceBoneIndex) ||
                !FMath::IsFinite(Weight) || Weight <= 0.0f)
            {
                continue;
            }
            const int32 BoneIndex = Skeleton.SourceToNormalized[SourceBoneIndex];
            if (!Skeleton.Bones.IsValidIndex(BoneIndex))
            {
                continue;
            }
            const float ClampedWeight = FMath::Clamp(Weight, 0.0f, 1.0f);
            if (FInfluence* Existing = Influences.FindByPredicate(
                [BoneIndex](const FInfluence& Influence)
                {
                    return Influence.BoneIndex == BoneIndex;
                }))
            {
                Existing->Weight += ClampedWeight;
            }
            else
            {
                Influences.Add({ BoneIndex, ClampedWeight });
            }
        }
        Influences.Sort([](const FInfluence& A, const FInfluence& B)
        {
            return A.Weight > B.Weight;
        });
        if (Influences.Num() > MAX_TOTAL_INFLUENCES)
        {
            Influences.SetNum(MAX_TOTAL_INFLUENCES);
        }
        if (Influences.IsEmpty())
        {
            Influences.Add({ 0, 1.0f });
            ++RepairedWeights;
        }

        float WeightSum = 0.0f;
        for (const FInfluence& Influence : Influences)
        {
            WeightSum += Influence.Weight;
        }
        WeightSum = FMath::Max(WeightSum, SMALL_NUMBER);

        constexpr int32 MaxQuantizedWeight = TNumericLimits<uint16>::Max();
        int32 QuantizedWeightSum = 0;
        int32 StrongestInfluenceIndex = 0;
        for (int32 InfluenceIndex = 0; InfluenceIndex < Influences.Num(); ++InfluenceIndex)
        {
            const FInfluence& Influence = Influences[InfluenceIndex];
            const int32 LocalBoneIndex = Section.BoneMap.AddUnique(Influence.BoneIndex);
            SoftVertex.InfluenceBones[InfluenceIndex] = static_cast<uint16>(LocalBoneIndex);
            const int32 QuantizedWeight = FMath::Clamp(FMath::RoundToInt(
                Influence.Weight / WeightSum * MaxQuantizedWeight), 0, MaxQuantizedWeight);
            SoftVertex.InfluenceWeights[InfluenceIndex] = static_cast<uint16>(QuantizedWeight);
            QuantizedWeightSum += QuantizedWeight;
            ActiveBoneIndices.Add(Influence.BoneIndex);
        }
        if (QuantizedWeightSum != MaxQuantizedWeight)
        {
            const int32 CorrectedWeight = static_cast<int32>(
                SoftVertex.InfluenceWeights[StrongestInfluenceIndex]) +
                (MaxQuantizedWeight - QuantizedWeightSum);
            SoftVertex.InfluenceWeights[StrongestInfluenceIndex] = static_cast<uint16>(
                FMath::Clamp(CorrectedWeight, 0, MaxQuantizedWeight));
        }
        Section.MaxInfluences = FMath::Max(Section.MaxInfluences, Influences.Num());

        const int32 LocalVertexIndex = Section.SoftVertices.Add(SoftVertex);
        Section.LocalSourcePmx.Add(PmxIndex);
        Section.SourceNormals.Add(FVector3f(
            Converter.ToUnrealDirection(Source.Normal).GetSafeNormal()));
        Section.TangentAccum.Add(FVector3f::ZeroVector);
        Section.BitangentAccum.Add(FVector3f::ZeroVector);
        ReferencedPmxVertices.Add(PmxIndex);

        if (!bHasBounds)
        {
            BoundsMin = SoftVertex.Position;
            BoundsMax = SoftVertex.Position;
            bHasBounds = true;
        }
        else
        {
            BoundsMin.X = FMath::Min(BoundsMin.X, SoftVertex.Position.X);
            BoundsMin.Y = FMath::Min(BoundsMin.Y, SoftVertex.Position.Y);
            BoundsMin.Z = FMath::Min(BoundsMin.Z, SoftVertex.Position.Z);
            BoundsMax.X = FMath::Max(BoundsMax.X, SoftVertex.Position.X);
            BoundsMax.Y = FMath::Max(BoundsMax.Y, SoftVertex.Position.Y);
            BoundsMax.Z = FMath::Max(BoundsMax.Z, SoftVertex.Position.Z);
        }
        if (Source.WeightType == EPmxWeightType::Sdef) ++SdefCount;
        if (Source.WeightType == EPmxWeightType::Qdef) ++QdefCount;
        return LocalVertexIndex;
    };

    auto AddTriangle = [&](FSectionBuild& Section, const int32 A, const int32 B, const int32 C)
    {
        if (!Model.Vertices.IsValidIndex(A) || !Model.Vertices.IsValidIndex(B) ||
            !Model.Vertices.IsValidIndex(C))
        {
            ++InvalidTriangleCount;
            return;
        }
        if (A == B || B == C || C == A)
        {
            ++DegenerateTriangleCount;
            return;
        }

        const FVector3f PmxA(Converter.ToUnrealPosition(Model.Vertices[A].Position));
        const FVector3f PmxB(Converter.ToUnrealPosition(Model.Vertices[B].Position));
        const FVector3f PmxC(Converter.ToUnrealPosition(Model.Vertices[C].Position));
        if (FVector3f::CrossProduct(PmxB - PmxA, PmxC - PmxA).IsNearlyZero())
        {
            ++DegenerateTriangleCount;
            return;
        }

        // Preserve the project's established PMX -> UE winding reversal.
        const int32 L0 = AddSectionVertex(Section, A);
        const int32 L1 = AddSectionVertex(Section, C);
        const int32 L2 = AddSectionVertex(Section, B);
        Section.LocalIndices.Add(static_cast<uint32>(L0));
        Section.LocalIndices.Add(static_cast<uint32>(L1));
        Section.LocalIndices.Add(static_cast<uint32>(L2));

        const FVector3f P0 = Section.SoftVertices[L0].Position;
        const FVector3f P1 = Section.SoftVertices[L1].Position;
        const FVector3f P2 = Section.SoftVertices[L2].Position;
        const FVector2f Uv0 = Section.SoftVertices[L0].UVs[0];
        const FVector2f Uv1 = Section.SoftVertices[L1].UVs[0];
        const FVector2f Uv2 = Section.SoftVertices[L2].UVs[0];
        const FVector3f Edge1 = P1 - P0;
        const FVector3f Edge2 = P2 - P0;
        const FVector2f UvEdge1 = Uv1 - Uv0;
        const FVector2f UvEdge2 = Uv2 - Uv0;
        const float Denominator = UvEdge1.X * UvEdge2.Y - UvEdge2.X * UvEdge1.Y;
        if (FMath::Abs(Denominator) > SMALL_NUMBER)
        {
            const float Reciprocal = 1.0f / Denominator;
            const FVector3f Tangent =
                (Edge1 * UvEdge2.Y - Edge2 * UvEdge1.Y) * Reciprocal;
            const FVector3f Bitangent =
                (Edge2 * UvEdge1.X - Edge1 * UvEdge2.X) * Reciprocal;
            for (const int32 LocalIndex : { L0, L1, L2 })
            {
                Section.TangentAccum[LocalIndex] += Tangent;
                Section.BitangentAccum[LocalIndex] += Bitangent;
            }
        }
    };

    int32 IndexCursor = 0;
    for (int32 MaterialIndex = 0; MaterialIndex < Model.Materials.Num(); ++MaterialIndex)
    {
        FSectionBuild& Section = SectionBuilds[MaterialIndex];
        const int32 MaterialEnd = FMath::Min(
            IndexCursor + FMath::Max(Model.Materials[MaterialIndex].SurfaceIndexCount, 0),
            Model.Indices.Num());
        while (IndexCursor + 2 < MaterialEnd)
        {
            AddTriangle(Section, Model.Indices[IndexCursor], Model.Indices[IndexCursor + 1],
                Model.Indices[IndexCursor + 2]);
            IndexCursor += 3;
        }
        IndexCursor = MaterialEnd;
    }
    while (IndexCursor + 2 < Model.Indices.Num())
    {
        AddTriangle(SectionBuilds[0], Model.Indices[IndexCursor], Model.Indices[IndexCursor + 1],
            Model.Indices[IndexCursor + 2]);
        IndexCursor += 3;
    }

    TArray<uint32> GlobalIndices;
    int32 RunningVertex = 0;
    int32 RunningIndex = 0;
    int32 UsedSectionCount = 0;
    for (FSectionBuild& SectionBuild : SectionBuilds)
    {
        if (SectionBuild.SoftVertices.IsEmpty() || SectionBuild.LocalIndices.IsEmpty())
        {
            continue;
        }
        for (int32 VertexIndex = 0; VertexIndex < SectionBuild.SoftVertices.Num(); ++VertexIndex)
        {
            FVector3f Normal = SectionBuild.SourceNormals[VertexIndex];
            if (Normal.IsNearlyZero()) Normal = FVector3f::UpVector;
            Normal.Normalize();
            FVector3f Tangent = SectionBuild.TangentAccum[VertexIndex] -
                Normal * FVector3f::DotProduct(Normal, SectionBuild.TangentAccum[VertexIndex]);
            if (Tangent.IsNearlyZero())
            {
                Tangent = FVector3f::CrossProduct(Normal, FVector3f::UpVector);
                if (Tangent.IsNearlyZero())
                {
                    Tangent = FVector3f::CrossProduct(Normal, FVector3f::ForwardVector);
                }
            }
            Tangent.Normalize();
            const FVector3f Cross = FVector3f::CrossProduct(Normal, Tangent);
            const float Handedness = FVector3f::DotProduct(
                Cross, SectionBuild.BitangentAccum[VertexIndex]) < 0.0f ? -1.0f : 1.0f;
            SectionBuild.SoftVertices[VertexIndex].TangentX = Tangent;
            SectionBuild.SoftVertices[VertexIndex].TangentY = Cross * Handedness;
            SectionBuild.SoftVertices[VertexIndex].TangentZ = FVector4f(
                Normal.X, Normal.Y, Normal.Z, Handedness);
        }

        FSkelMeshSection Section;
        Section.MaterialIndex = static_cast<uint16>(SectionBuild.MaterialIndex);
        Section.BaseVertexIndex = RunningVertex;
        Section.BaseIndex = RunningIndex;
        Section.NumTriangles = SectionBuild.LocalIndices.Num() / 3;
        Section.NumVertices = SectionBuild.SoftVertices.Num();
        Section.SoftVertices = MoveTemp(SectionBuild.SoftVertices);
        Section.MaxBoneInfluences = FMath::Clamp(
            SectionBuild.MaxInfluences, 1, static_cast<int32>(MAX_TOTAL_INFLUENCES));
        Section.bDisabled = false;
        Section.OriginalDataSectionIndex = UsedSectionCount;
        Section.bUse16BitBoneIndex = SectionBuild.BoneMap.Num() > MAX_uint8;
        for (const int32 BoneIndex : SectionBuild.BoneMap)
        {
            Section.BoneMap.Add(static_cast<FBoneIndexType>(BoneIndex));
        }
        if (Section.BoneMap.IsEmpty())
        {
            Section.BoneMap.Add(static_cast<FBoneIndexType>(0));
        }

        for (int32 LocalVertexIndex = 0;
            LocalVertexIndex < SectionBuild.LocalSourcePmx.Num(); ++LocalVertexIndex)
        {
            const int32 PmxIndex = SectionBuild.LocalSourcePmx[LocalVertexIndex];
            const int32 FinalVertexIndex = RunningVertex + LocalVertexIndex;
            OutPmxToFinalVertices[PmxIndex].Add(FinalVertexIndex);
            LODModel.MeshToImportVertexMap.Add(PmxIndex);
            LODModel.GetRawPointIndices().Add(static_cast<uint32>(PmxIndex));
        }
        for (const uint32 LocalIndex : SectionBuild.LocalIndices)
        {
            GlobalIndices.Add(static_cast<uint32>(RunningVertex) + LocalIndex);
        }

        RunningVertex += Section.NumVertices;
        RunningIndex += SectionBuild.LocalIndices.Num();
        LODModel.Sections.Add(MoveTemp(Section));
        ++UsedSectionCount;
    }

    if (LODModel.Sections.IsEmpty())
    {
        return false;
    }
    LODModel.NumVertices = RunningVertex;
    LODModel.NumTexCoords = 1;
    LODModel.IndexBuffer = MoveTemp(GlobalIndices);
    LODModel.MaxImportVertex = Model.Vertices.Num() - 1;
    LODModel.RequiredBones.Reset(Skeleton.Bones.Num());
    for (int32 BoneIndex = 0; BoneIndex < Skeleton.Bones.Num(); ++BoneIndex)
    {
        LODModel.RequiredBones.Add(static_cast<FBoneIndexType>(BoneIndex));
    }
    const FReferenceSkeleton& RefSkeleton = Mesh.GetRefSkeleton();
    for (const int32 ActiveBoneIndex : ActiveBoneIndices.Array())
    {
        int32 ParentIndex = RefSkeleton.GetParentIndex(ActiveBoneIndex);
        while (ParentIndex != INDEX_NONE)
        {
            ActiveBoneIndices.Add(ParentIndex);
            ParentIndex = RefSkeleton.GetParentIndex(ParentIndex);
        }
    }
    TArray<int32> SortedActiveBones = ActiveBoneIndices.Array();
    SortedActiveBones.Sort();
    for (const int32 BoneIndex : SortedActiveBones)
    {
        LODModel.ActiveBoneIndices.Add(static_cast<FBoneIndexType>(BoneIndex));
    }

    const int32 UnreferencedVertexCount = Model.Vertices.Num() - ReferencedPmxVertices.Num();
    if (UnreferencedVertexCount > 0)
    {
        Warnings.Add(FString::Printf(
            TEXT("Dropped %d unreferenced PMX vertices before direct LOD build"),
            UnreferencedVertexCount));
    }
    if (InvalidTriangleCount > 0)
    {
        Warnings.Add(FString::Printf(TEXT("Skipped %d PMX triangles with invalid indices"),
            InvalidTriangleCount));
    }
    if (DegenerateTriangleCount > 0)
    {
        Warnings.Add(FString::Printf(TEXT("Skipped %d degenerate PMX triangles"),
            DegenerateTriangleCount));
    }
    if (SdefCount > 0)
    {
        Warnings.Add(FString::Printf(TEXT("%d SDEF render corners retain source parameters for native corrective generation"), SdefCount));
    }
    if (QdefCount > 0)
    {
        Warnings.Add(FString::Printf(TEXT("%d QDEF render corners use BDEF4 linear skinning approximation; twisting and bending may lose volume compared with MMD"), QdefCount));
    }
    if (RepairedWeights > 0)
    {
        Warnings.Add(FString::Printf(TEXT("Repaired empty/invalid weights on %d rendered corners"), RepairedWeights));
    }

    OutBounds = bHasBounds
        ? FBox(FVector(BoundsMin), FVector(BoundsMax))
        : FBox(FVector(-1.0), FVector(1.0));
    ImportedModel->GenerateNewGUID();
    return true;
}

#if 0 // Retired UE5.8 post-build morph reconstruction. MeshDescription source attributes are authoritative.
int32 ApplyManualPmxMorphTargets(USkeletalMesh& Mesh, const FMMDPmxModel& Model,
    const FMMDCoordinateConverter& Converter, const FMMDPreparedMorphs& PreparedMorphs,
    bool bRebuildRenderData, TArray<FString>& Warnings);

void FinalizeMorphTargets(USkeletalMesh& Mesh, const FMMDPmxModel& Model,
    const FMMDCoordinateConverter& Converter, const FMMDPreparedMorphs& PreparedMorphs,
    bool bImportMorphTargets, TArray<FString>& Warnings)
{
    if (!bImportMorphTargets) return;

    // USkeletalMesh::Build() is asynchronous in UE5.8.  Reading the imported
    // LOD immediately after Build() races the derived-data task and used to
    // make this importer conclude that there was no render-to-import mapping,
    // so every PMX morph was silently skipped.  AMAP5 builds its LOD
    // synchronously; explicitly drain the UE5.8 compiler before constructing
    // the manual MorphTarget objects.
    FSkinnedAssetCompilingManager::Get().FinishCompilation({ &Mesh });

    FSkeletalMeshModel* ImportedModel = Mesh.GetImportedModel();
    if (!ImportedModel || !ImportedModel->LODModels.IsValidIndex(0))
    {
        Warnings.Add(TEXT("PMX morph targets were skipped because the imported skeletal LOD is unavailable"));
        return;
    }
    // Build() may finish its derived-data task after returning.  Accessing the
    // The public MorphTargets property drains that async lock before creating
    // the manual VRM4U-style targets, so no in-flight build can overwrite the
    // explicit LOD0 data later.
    (void)Mesh.GetMorphTargets();

    // Do not call PostEditChange here.  In UE5.8 it queues another skeletal
    // build, and that build can replace the explicit LOD0 MorphTarget models
    // created below with the MeshDescription-derived (often empty) list.
    int32 AppliedMorphCount = ApplyManualPmxMorphTargets(
        Mesh, Model, Converter, PreparedMorphs, true, Warnings);
    UE_LOG(LogMMD2Unreal, Display,
        TEXT("[MorphDiag] FinalizeMorphTargets done: pmxEntries=%d validRegistered=%d meshReports=%d"),
        PreparedMorphs.Num(), FMath::Max(AppliedMorphCount, 0), Mesh.GetMorphTargets().Num());

    if (USkeleton* SkeletonOwner = Mesh.GetSkeleton()) SkeletonOwner->MarkPackageDirty();
}

int32 ApplyManualPmxMorphTargets(USkeletalMesh& Mesh, const FMMDPmxModel& Model,
    const FMMDCoordinateConverter& Converter, const FMMDPreparedMorphs& PreparedMorphs,
    bool bRebuildRenderData, TArray<FString>& Warnings)
{
    FSkeletalMeshModel* ImportedModel = Mesh.GetImportedModel();
    if (!ImportedModel || !ImportedModel->LODModels.IsValidIndex(0))
    {
        Warnings.Add(TEXT("PMX morph application found no imported skeletal LOD"));
        return INDEX_NONE;
    }
    FSkeletalMeshLODModel& LODModel = ImportedModel->LODModels[0];
    const FMeshDescription* SourceMeshDescription = Mesh.GetMeshDescription(0);
    TVertexAttributesConstRef<int32> ImportPointIndices;
    if (SourceMeshDescription)
    {
        ImportPointIndices = SourceMeshDescription->VertexAttributes().GetAttributesRef<int32>(
            MeshAttribute::Vertex::ImportPointIndex);
    }

    const int32 NumRenderVertices = static_cast<int32>(LODModel.NumVertices);

    // CreateFromMeshDescription copies ImportPointIndex into PointToRawMap,
    // then the skeletal mesh builder copies PointToRawMap directly into
    // MeshToImportVertexMap.  Because BuildMeshDescription stores the original
    // PMX vertex index in ImportPointIndex, MeshToImportVertexMap is already in
    // PMX/import-point space and must not be interpreted as an FVertexID again.
    // RawPointIndices keeps the pre-build point (FVertexID) instead, so only
    // that fallback needs to resolve through the MeshDescription attribute.
    auto ResolveRawPointIndex = [SourceMeshDescription, &ImportPointIndices, &Model](uint32 RawPointIndex)
        -> int32
    {
        const FVertexID SourceVertexId(static_cast<int32>(RawPointIndex));
        if (SourceMeshDescription && ImportPointIndices.IsValid() &&
            SourceMeshDescription->Vertices().IsValid(SourceVertexId))
        {
            const int32 PmxVertexIndex = ImportPointIndices[SourceVertexId];
            if (Model.Vertices.IsValidIndex(PmxVertexIndex)) return PmxVertexIndex;
        }
        // Keep a direct PMX fallback for cooked/reloaded LODs where the
        // MeshDescription ImportPointIndex attribute is unavailable.
        return Model.Vertices.IsValidIndex(static_cast<int32>(RawPointIndex))
            ? static_cast<int32>(RawPointIndex) : INDEX_NONE;
    };

    TArray<int32> RenderToImportVertex;
    bool bRenderMappingValid = LODModel.MeshToImportVertexMap.Num() == NumRenderVertices;
    if (bRenderMappingValid)
    {
        RenderToImportVertex.SetNum(NumRenderVertices);
        for (int32 RenderVertexIndex = 0; RenderVertexIndex < NumRenderVertices; ++RenderVertexIndex)
        {
            const int32 PmxVertexIndex = LODModel.MeshToImportVertexMap[RenderVertexIndex];
            RenderToImportVertex[RenderVertexIndex] = PmxVertexIndex;
            if (!Model.Vertices.IsValidIndex(PmxVertexIndex))
            {
                bRenderMappingValid = false;
                break;
            }
        }
    }
    if (!bRenderMappingValid)
    {
        const TArray<uint32>& RawPointIndices = LODModel.GetRawPointIndices();
        if (RawPointIndices.Num() == NumRenderVertices)
        {
            RenderToImportVertex.SetNum(NumRenderVertices);
            bRenderMappingValid = true;
            for (int32 RenderVertexIndex = 0; RenderVertexIndex < RenderToImportVertex.Num(); ++RenderVertexIndex)
            {
                RenderToImportVertex[RenderVertexIndex] = ResolveRawPointIndex(
                    RawPointIndices[RenderVertexIndex]);
                if (RenderToImportVertex[RenderVertexIndex] == INDEX_NONE)
                {
                    bRenderMappingValid = false;
                    break;
                }
            }
            if (bRenderMappingValid)
            {
                Warnings.Add(TEXT("PMX morph import reconstructed LOD0 render mapping from RawPointIndices through ImportPointIndex"));
            }
        }
    }
    if (!bRenderMappingValid && SourceMeshDescription)
    {
        // Last-resort reconstruction for UE5.8 builds that leave both LOD
        // maps empty.  Vertex-instance order is the same source order used by
        // the MeshDescription skeletal build, and ImportPointIndex restores
        // the original PMX vertex index even when unreferenced PMX vertices
        // were omitted from the description.
        TArray<FVertexInstanceID> VertexInstances;
        for (const FVertexInstanceID VertexInstance :
            SourceMeshDescription->VertexInstances().GetElementIDs())
        {
            VertexInstances.Add(VertexInstance);
        }
        if (VertexInstances.Num() >= NumRenderVertices)
        {
            RenderToImportVertex.SetNum(NumRenderVertices);
            bRenderMappingValid = true;
            for (int32 RenderVertexIndex = 0; RenderVertexIndex < NumRenderVertices; ++RenderVertexIndex)
            {
                const FVertexID SourceVertexId = SourceMeshDescription->GetVertexInstanceVertex(
                    VertexInstances[RenderVertexIndex]);
                RenderToImportVertex[RenderVertexIndex] = ResolveRawPointIndex(
                    static_cast<uint32>(SourceVertexId.GetValue()));
                if (RenderToImportVertex[RenderVertexIndex] == INDEX_NONE)
                {
                    bRenderMappingValid = false;
                    break;
                }
            }
            if (bRenderMappingValid)
            {
                Warnings.Add(TEXT("PMX morph import reconstructed LOD0 render mapping from MeshDescription vertex-instance order"));
            }
        }
    }
    if (!bRenderMappingValid || RenderToImportVertex.Num() != NumRenderVertices)
    {
        Warnings.Add(TEXT("PMX morph targets were skipped because LOD0 render-to-source mapping could not be normalized through ImportPointIndex"));
        return INDEX_NONE;
    }

    // Build the reverse lookup once. A PMX vertex can expand to multiple UE
    // render vertices at UV/material seams, and walking the complete render
    // map for every morph delta is prohibitively expensive on large models.
    // RenderToImportVertex has now been normalized to PMX/import-point space
    // for both the MeshToImportVertexMap and RawPointIndices paths.
    TArray<TArray<int32>> ImportToRenderVertices;
    ImportToRenderVertices.SetNum(Model.Vertices.Num());
    for (int32 RenderVertexIndex = 0; RenderVertexIndex < RenderToImportVertex.Num(); ++RenderVertexIndex)
    {
        const int32 ImportVertexIndex = RenderToImportVertex[RenderVertexIndex];
        if (ImportToRenderVertices.IsValidIndex(ImportVertexIndex))
        {
            ImportToRenderVertices[ImportVertexIndex].Add(RenderVertexIndex);
        }
    }

    USkeleton* Skeleton = Mesh.GetSkeleton();
    if (Skeleton)
    {
        TArray<FName> ExistingCurveNames;
        Skeleton->GetCurveMetaDataNames(ExistingCurveNames);
        for (const FName CurveName : ExistingCurveNames)
        {
            if (const FCurveMetaData* Metadata = Skeleton->GetCurveMetaData(CurveName);
                Metadata && Metadata->Type.bMorphtarget)
            {
                Skeleton->RemoveCurveMetaData(CurveName);
            }
        }
    }

    // MeshDescription commit/build can create mesh-owned MorphTarget
    // placeholders without LOD0 data.  Follow VRM4U's UE5.8 manual path:
    // map source PMX vertex morphs through the
    // rendered LOD's MeshToImportVertexMap, and own the resulting deltas in
    // explicit UMorphTarget objects.  This also keeps the source-to-asset
    // naming order identical to BuildMeshDescription and FillImportData.
    TArray<UMorphTarget*> ValidMorphTargets;
    ValidMorphTargets.Reserve(PreparedMorphs.Num());
    for (const FMMDPreparedMorph& PreparedMorph : PreparedMorphs)
    {
        const FString& SourceMorphName = PreparedMorph.SourceNameJP;
        const FName MorphName = PreparedMorph.AssetName;
        const TMap<int32, FVector3f>& VertexOffsets = PreparedMorph.VertexOffsets;

        TArray<FMorphTargetDelta> Deltas;
        for (const TPair<int32, FVector3f>& Offset : VertexOffsets)
        {
            if (!ImportToRenderVertices.IsValidIndex(Offset.Key)) continue;
            const FVector3f PositionDelta = FVector3f(
                Converter.ToUnrealDirection(Offset.Value) * Converter.GetSettings().CentimetersPerMmdUnit);
            if (PositionDelta.IsNearlyZero()) continue;

            const TArray<int32>& RenderVertices = ImportToRenderVertices[Offset.Key];
            Deltas.Reserve(Deltas.Num() + RenderVertices.Num());
            for (const int32 RenderVertexIndex : RenderVertices)
            {
                FMorphTargetDelta& Delta = Deltas.AddDefaulted_GetRef();
                Delta.SourceIdx = RenderVertexIndex;
                Delta.PositionDelta = PositionDelta;
                Delta.TangentZDelta = FVector3f::ZeroVector;
            }
        }
        if (Deltas.IsEmpty())
        {
            Warnings.Add(FString::Printf(
                TEXT("PMX morph '%s' has no render vertices in LOD0 MeshToImportVertexMap"),
                *SourceMorphName));
            continue;
        }
        Deltas.Sort([](const FMorphTargetDelta& A, const FMorphTargetDelta& B)
        {
            return A.SourceIdx < B.SourceIdx;
        });

        // Reuse the MeshDescription-created object when present. Creating a
        // second UObject with the same outer/name can silently suffix the
        // object name and break the persisted PMX-name mapping.
        UMorphTarget* MorphTarget = Mesh.FindMorphTarget(MorphName);
        if (!MorphTarget)
        {
            // A prior application pass may have left the object unregistered
            // but alive under this exact outer/name; reuse it instead of
            // letting NewObject silently append a numeric suffix.
            MorphTarget = FindObject<UMorphTarget>(&Mesh, *MorphName.ToString());
        }
        if (!MorphTarget)
        {
            MorphTarget = NewObject<UMorphTarget>(&Mesh, MorphName, RF_Public | RF_Standalone);
        }
        if (!MorphTarget) continue;
        MorphTarget->SetFlags(RF_Public | RF_Standalone);
        MorphTarget->BaseSkelMesh = &Mesh;
        MorphTarget->PopulateDeltas(Deltas, 0, LODModel.Sections);

        // PopulateDeltas normally fills the editor model, but it intentionally
        // filters tiny deltas and does not repair a placeholder created by the
        // prior MeshDescription commit.  Write the complete LOD0 model used by
        // the importer so HasDataForLOD/HasValidData and save/reload are stable.
        TArray<FMorphTargetLODModel>& MorphLODModels = MorphTarget->GetMorphLODModels();
        MorphLODModels.SetNum(1);
        FMorphTargetLODModel& MorphLODModel = MorphLODModels[0];
        MorphLODModel.Reset();
        MorphLODModel.NumBaseMeshVerts = static_cast<int32>(LODModel.NumVertices);
        MorphLODModel.Vertices = Deltas;
        MorphLODModel.NumVertices = Deltas.Num();
        MorphLODModel.bGeneratedByEngine = false;
        for (int32 SectionIndex = 0; SectionIndex < LODModel.Sections.Num(); ++SectionIndex)
        {
            const FSkelMeshSection& Section = LODModel.Sections[SectionIndex];
            const uint32 SectionBegin = static_cast<uint32>(Section.GetVertexBufferIndex());
            const uint32 SectionEnd = SectionBegin + static_cast<uint32>(Section.GetNumVertices());
            for (const FMorphTargetDelta& Delta : Deltas)
            {
                if (Delta.SourceIdx >= SectionBegin && Delta.SourceIdx < SectionEnd)
                {
                    MorphLODModel.SectionIndices.AddUnique(SectionIndex);
                    break;
                }
            }
        }
        if (!MorphTarget->HasDataForLOD(0) || !MorphTarget->HasValidData())
        {
            Warnings.Add(FString::Printf(
                TEXT("PMX morph '%s' could not materialize valid LOD0 data"), *SourceMorphName));
            continue;
        }
        ValidMorphTargets.Add(MorphTarget);
    }

    // This is the UE5.8 ordering used by VRM4U. RegisterMorphTarget with
    // bInvalidateRenderData=false installs the real UMorphTarget objects
    // without starting a build for every entry; InitMorphTargets rebuilds the
    // lookup table and SetMorphTargets makes the final UObject array explicit.
    // After the final UE5.8 Build, however, the render buffers already exist;
    // in that phase we must only restore the CPU/editor LOD data and list.
    if (bRebuildRenderData)
    {
        Mesh.UnregisterAllMorphTarget();
        for (UMorphTarget* MorphTarget : ValidMorphTargets)
        {
            Mesh.RegisterMorphTarget(MorphTarget, false);
        }
    }
    Mesh.InitMorphTargets(true);
    Mesh.SetMorphTargets(ValidMorphTargets);
    Mesh.MarkPackageDirty();
    for (UMorphTarget* MorphTarget : ValidMorphTargets)
    {
        if (MorphTarget) MorphTarget->MarkPackageDirty();
    }
    for (UMorphTarget* MorphTarget : ValidMorphTargets)
    {
        if (Skeleton)
        {
            Skeleton->AccumulateCurveMetaData(MorphTarget->GetFName(), false, true);
            if (FCurveMetaData* Metadata = Skeleton->GetCurveMetaData(MorphTarget->GetFName()))
            {
                Metadata->Type.bMorphtarget = true;
            }
        }
    }

    if (ValidMorphTargets.Num() == 0)
    {
        Warnings.Add(FString::Printf(
            TEXT("PMX contained %d prepared morph entries, but none contains valid LOD0 deltas"), PreparedMorphs.Num()));
    }
    return ValidMorphTargets.Num();
}

// UE5.8 rebuilds MorphTarget UObjects from the committed MeshDescription during
// Build(). Populate the MeshDescription from the already-materialized LOD0
// deltas, matching VRM4U's >=5.8 path, instead of asking the engine to infer
// PMX vertex-to-render-vertex seams from the raw PMX offsets a second time.
void PopulateUe58MorphMeshDescriptionFromTargets(USkeletalMesh& Mesh,
    TArray<FString>& Warnings)
{
    FMeshDescription* MeshDescription = Mesh.GetMeshDescription(0);
    FSkeletalMeshModel* ImportedModel = Mesh.GetImportedModel();
    if (!MeshDescription || !ImportedModel || !ImportedModel->LODModels.IsValidIndex(0))
    {
        Warnings.Add(TEXT("UE5.8 morph MeshDescription sync skipped because LOD0 is unavailable"));
        return;
    }

    FSkeletalMeshLODModel& LODModel = ImportedModel->LODModels[0];
    const TArray<uint32>& RawPointIndices = LODModel.GetRawPointIndices();

    FSkeletalMeshAttributes MeshAttributes(*MeshDescription);
    MeshAttributes.Register();
    const TArray<FName> ExistingMorphNames = MeshAttributes.GetMorphTargetNames();
    for (const FName MorphName : ExistingMorphNames)
    {
        MeshAttributes.UnregisterMorphTargetAttribute(MorphName);
    }

    int32 WrittenMorphCount = 0;
    int32 WrittenDeltaCount = 0;
    for (UMorphTarget* MorphTarget : Mesh.GetMorphTargets())
    {
        if (!MorphTarget || !MorphTarget->GetMorphLODModels().IsValidIndex(0))
        {
            continue;
        }

        const FMorphTargetLODModel& MorphLODModel = MorphTarget->GetMorphLODModels()[0];
        if (MorphLODModel.Vertices.IsEmpty() ||
            !MeshAttributes.RegisterMorphTargetAttribute(MorphTarget->GetFName(), false))
        {
            continue;
        }

        TVertexAttributesRef<FVector3f> PositionDeltas =
            MeshAttributes.GetVertexMorphPositionDelta(MorphTarget->GetFName());
        int32 MorphDeltaCount = 0;
        for (const FMorphTargetDelta& Delta : MorphLODModel.Vertices)
        {
            if (!RawPointIndices.IsValidIndex(static_cast<int32>(Delta.SourceIdx)))
            {
                continue;
            }

            // UE5.8 RawPointIndices2 maps each rendered soft vertex directly
            // back to the source MeshDescription FVertexID.  Treating this as
            // an FVertexInstanceID and resolving it through
            // GetVertexInstanceVertex() writes morph deltas to unrelated
            // vertices, leaving the runtime MorphTarget present but visually
            // ineffective.
            const FVertexID SourceVertexId(
                static_cast<int32>(RawPointIndices[Delta.SourceIdx]));
            if (!MeshDescription->Vertices().IsValid(SourceVertexId))
            {
                continue;
            }

            PositionDeltas[SourceVertexId] = Delta.PositionDelta;
            ++MorphDeltaCount;
        }

        if (MorphDeltaCount > 0)
        {
            ++WrittenMorphCount;
            WrittenDeltaCount += MorphDeltaCount;
        }
    }

    if (!Mesh.CommitMeshDescription(0))
    {
        Warnings.Add(TEXT("Failed to commit UE5.8 MorphTarget MeshDescription data"));
    }
    UE_LOG(LogMMD2Unreal, Display,
        TEXT("[MorphDiag] UE5.8 target sync: targets=%d deltas=%d rawPointIndices=%d"),
        WrittenMorphCount, WrittenDeltaCount, RawPointIndices.Num());
}

#endif

// -------------------------------------------------------------------------
// PMX morph materialization, following AMAP5's explicit-ownership recipe.
//
// Lessons from the retired passes below and from AMAP5's working importer:
// - Never trust implicit engine-side expansion alone. Author every
//   UMorphTarget explicitly against the built LOD0 render-vertex order,
//   exactly like AMAP5 feeds PopulateDeltas from its own PMX->render map.
// - Every candidate render-to-source mapping is validated against rendered
//   base positions before use. Wrong-space mappings are what historically
//   produced "morphs drive but vertices explode".
// - The committed MeshDescription remains the serialized source of truth,
//   keyed by FVertexID, while the explicit objects own final render-index
//   deltas for editor/runtime evaluation.
// -------------------------------------------------------------------------

#if 0 // Retired MeshDescription-builder mapping; direct LOD construction owns PMX -> final indices.
struct FMMDMorphRenderMapping
{
    TArray<int32> RenderToPmx;
    FString Method;
};

// A mapping is accepted only when every rendered soft vertex sits at the
// converted PMX base position it claims. Morph SourceIdx addresses this exact
// array, so accepting even a small number of mismatches can explode vertices.
static bool ValidateRenderToPmxMapping(const TArray<FSoftSkinVertex>& FinalVertices,
    const FMMDPmxModel& Model, const FMMDCoordinateConverter& Converter,
    const TArray<int32>& RenderToPmx)
{
    if (RenderToPmx.Num() != FinalVertices.Num())
    {
        return false;
    }

    constexpr float PositionTolerance = 0.01f;
    for (int32 RenderIndex = 0; RenderIndex < RenderToPmx.Num(); ++RenderIndex)
    {
        const int32 PmxIndex = RenderToPmx[RenderIndex];
        if (!Model.Vertices.IsValidIndex(PmxIndex))
        {
            return false;
        }
        if (!FinalVertices[RenderIndex].Position.Equals(
            FVector3f(Converter.ToUnrealPosition(Model.Vertices[PmxIndex].Position)),
            PositionTolerance))
        {
            return false;
        }
    }
    return !RenderToPmx.IsEmpty();
}

static bool BuildRenderToPmxVertexMapping(USkeletalMesh& Mesh, const FMMDPmxModel& Model,
    const FMMDCoordinateConverter& Converter, FMMDMorphRenderMapping& OutMapping,
    TArray<FString>& Warnings)
{
    FSkeletalMeshModel* ImportedModel = Mesh.GetImportedModel();
    if (!ImportedModel || !ImportedModel->LODModels.IsValidIndex(0))
    {
        Warnings.Add(TEXT("PMX morph application found no imported skeletal LOD"));
        return false;
    }
    FSkeletalMeshLODModel& LODModel = ImportedModel->LODModels[0];
    const int32 NumRenderVertices = static_cast<int32>(LODModel.NumVertices);

    TArray<FSoftSkinVertex> FinalVertices;
    LODModel.GetVertices(FinalVertices);

    const FMeshDescription* SourceDescription = Mesh.GetMeshDescription(0);
    TVertexAttributesConstRef<int32> ImportPointIndices;
    const bool bHasImportPointIndices = SourceDescription != nullptr &&
        SourceDescription->VertexAttributes().GetAttributesRef<int32>(
            MeshAttribute::Vertex::ImportPointIndex).IsValid();
    if (bHasImportPointIndices)
    {
        ImportPointIndices = SourceDescription->VertexAttributes().GetAttributesRef<int32>(
            MeshAttribute::Vertex::ImportPointIndex);
    }

    if (!bHasImportPointIndices)
    {
        Warnings.Add(TEXT("PMX morph targets were skipped because LOD0 has no ImportPointIndex source mapping"));
        return false;
    }

    // UE documents MeshToImportVertexMap as render vertex -> source FVertexID,
    // while the skeletal builder may preserve our custom ImportPointIndex in
    // the same array. Both are explicit mappings; accept either only after an
    // all-vertex base-position validation.
    auto ResolveSourceVertex =
        [SourceDescription, &ImportPointIndices, &Model](int32 SourceVertexIndex) -> int32
    {
        const FVertexID SourceVertexId(SourceVertexIndex);
        if (!SourceDescription->Vertices().IsValid(SourceVertexId))
        {
            return INDEX_NONE;
        }
        const int32 PmxIndex = ImportPointIndices[SourceVertexId];
        return Model.Vertices.IsValidIndex(PmxIndex) ? PmxIndex : INDEX_NONE;
    };

    auto AcceptCandidate = [&](TArray<int32>&& Candidate, const TCHAR* Method) -> bool
    {
        if (Candidate.Num() != NumRenderVertices ||
            !ValidateRenderToPmxMapping(FinalVertices, Model, Converter, Candidate))
        {
            return false;
        }
        OutMapping.RenderToPmx = MoveTemp(Candidate);
        OutMapping.Method = Method;
        return true;
    };

    // AMAP5 records PMX vertex -> final vertex while assembling its LOD. Our
    // MeshDescription path reaches the same relation through the builder's
    // retained ImportPointIndex.
    TArray<int32> Candidate;
    bool bCandidateValid = LODModel.MeshToImportVertexMap.Num() == NumRenderVertices;
    if (bCandidateValid)
    {
        Candidate.Reset(NumRenderVertices);
        for (int32 RenderIndex = 0; RenderIndex < NumRenderVertices; ++RenderIndex)
        {
            const int32 PmxIndex = LODModel.MeshToImportVertexMap[RenderIndex];
            if (!Model.Vertices.IsValidIndex(PmxIndex))
            {
                bCandidateValid = false;
                break;
            }
            Candidate.Add(PmxIndex);
        }
    }
    if (bCandidateValid && AcceptCandidate(
        MoveTemp(Candidate), TEXT("MeshToImportVertexMap.ImportPointIndex")))
    {
        return true;
    }

    bCandidateValid = LODModel.MeshToImportVertexMap.Num() == NumRenderVertices;
    if (bCandidateValid)
    {
        Candidate.Reset(NumRenderVertices);
        for (int32 RenderIndex = 0; RenderIndex < NumRenderVertices; ++RenderIndex)
        {
            const int32 PmxIndex = ResolveSourceVertex(
                LODModel.MeshToImportVertexMap[RenderIndex]);
            if (PmxIndex == INDEX_NONE)
            {
                bCandidateValid = false;
                break;
            }
            Candidate.Add(PmxIndex);
        }
    }
    if (bCandidateValid && AcceptCandidate(
        MoveTemp(Candidate), TEXT("MeshToImportVertexMap.FVertexID")))
    {
        return true;
    }

    // Older builder fallback. RawPointIndices is accepted only when every
    // entry is a valid source FVertexID and the complete base-position check
    // agrees; it is never interpreted directly as a PMX vertex index.
    const TArray<uint32>& RawPointIndices = LODModel.GetRawPointIndices();
    if (RawPointIndices.Num() == NumRenderVertices)
    {
        Candidate.Reset(NumRenderVertices);
        bool bValid = true;
        for (int32 RenderIndex = 0; RenderIndex < NumRenderVertices; ++RenderIndex)
        {
            const int32 PmxIndex = ResolveSourceVertex(
                static_cast<int32>(RawPointIndices[RenderIndex]));
            if (PmxIndex == INDEX_NONE)
            {
                bValid = false;
                break;
            }
            Candidate.Add(PmxIndex);
        }
        if (bValid && AcceptCandidate(MoveTemp(Candidate), TEXT("RawPointIndices")))
        {
            return true;
        }
    }

    Warnings.Add(TEXT("PMX morph targets were skipped because neither explicit LOD0 vertex-map meaning matched every PMX base position"));
    return false;
}
#endif

static int32 MaterializePmxMorphTargets(USkeletalMesh& Mesh, const FMMDPmxModel& Model,
    const FMMDCoordinateConverter& Converter, const FMMDPreparedMorphs& PreparedMorphs,
    const TArray<TArray<int32>>& PmxToRenderVertices, TArray<FString>& Warnings)
{
    if (PmxToRenderVertices.Num() != Model.Vertices.Num())
    {
        Warnings.Add(TEXT("PMX morph targets were skipped because the direct LOD vertex map is incomplete"));
        return INDEX_NONE;
    }

    FSkeletalMeshModel* ImportedModel = Mesh.GetImportedModel();
    if (!ImportedModel || !ImportedModel->LODModels.IsValidIndex(0))
    {
        Warnings.Add(TEXT("PMX morph targets were skipped because the direct LOD0 is unavailable"));
        return INDEX_NONE;
    }
    FSkeletalMeshLODModel& LODModel = ImportedModel->LODModels[0];

    const float Scale = static_cast<float>(Converter.GetSettings().CentimetersPerMmdUnit);
    TArray<UMorphTarget*> ValidMorphTargets;
    ValidMorphTargets.Reserve(PreparedMorphs.Num());

    for (const FMMDPreparedMorph& PreparedMorph : PreparedMorphs)
    {
        const FName MorphName = PreparedMorph.AssetName;
        TArray<FMorphTargetDelta> Deltas;
        for (const TPair<int32, FVector3f>& Offset : PreparedMorph.VertexOffsets)
        {
            if (!PmxToRenderVertices.IsValidIndex(Offset.Key))
            {
                continue;
            }
            const FVector3f PositionDelta(Converter.ToUnrealDirection(Offset.Value) * Scale);
            if (PositionDelta.IsNearlyZero())
            {
                continue;
            }
            for (const int32 RenderIndex : PmxToRenderVertices[Offset.Key])
            {
                FMorphTargetDelta& Delta = Deltas.AddDefaulted_GetRef();
                Delta.SourceIdx = static_cast<uint32>(RenderIndex);
                Delta.PositionDelta = PositionDelta;
                Delta.TangentZDelta = FVector3f::ZeroVector;
            }
        }
        if (Deltas.IsEmpty())
        {
            Warnings.Add(FString::Printf(
                TEXT("PMX morph '%s' has no rendered LOD0 vertices"), *PreparedMorph.SourceNameJP));
            continue;
        }
        Deltas.Sort([](const FMorphTargetDelta& A, const FMorphTargetDelta& B)
        {
            return A.SourceIdx < B.SourceIdx;
        });

        // Reuse any mesh-owned object left by the earlier commit/build pass so
        // NewObject cannot silently append numeric suffixes behind the
        // persisted source-name mapping.
        UMorphTarget* MorphTarget = Mesh.FindMorphTarget(MorphName);
        if (!MorphTarget)
        {
            MorphTarget = FindObject<UMorphTarget>(&Mesh, *MorphName.ToString());
        }
        if (!MorphTarget)
        {
            MorphTarget = NewObject<UMorphTarget>(&Mesh, MorphName);
        }
        if (!MorphTarget)
        {
            continue;
        }

        MorphTarget->BaseSkelMesh = &Mesh;
        // PMX facial morphs commonly contain sub-millimeter offsets. UE's
        // default 0.015 cm threshold drops those valid source deltas.
        MorphTarget->PopulateDeltas(Deltas, 0, LODModel.Sections, false, false, 0.0f);
        if (!MorphTarget->HasDataForLOD(0) || !MorphTarget->HasValidData())
        {
            Warnings.Add(FString::Printf(
                TEXT("PMX morph '%s' could not materialize valid LOD0 data"), *PreparedMorph.SourceNameJP));
            continue;
        }
        MorphTarget->MarkPackageDirty();
        ValidMorphTargets.Add(MorphTarget);
    }

    if (ValidMorphTargets.IsEmpty())
    {
        Warnings.Add(FString::Printf(
            TEXT("PMX contained %d prepared morph entries, but none produced valid LOD0 deltas"),
            PreparedMorphs.Num()));
        return 0;
    }

    // BaseSkelMesh is already set for every target. Install the list and
    // lookup without UnregisterAllMorphTarget's implicit PostEditChange build,
    // which can reload stale DDC models while this list is being assembled.
    Mesh.SetMorphTargets(ValidMorphTargets);
    Mesh.InitMorphTargets();
    Mesh.MarkPackageDirty();

    UE_LOG(LogMMD2Unreal, Display,
        TEXT("[MorphDiag] Manual morph materialization: prepared=%d applied=%d mapping=%s renderVerts=%d"),
        PreparedMorphs.Num(), ValidMorphTargets.Num(), TEXT("DirectLOD"), LODModel.NumVertices);
    return ValidMorphTargets.Num();
}

bool InitializeDirectMorphRenderData(USkeletalMesh& Mesh, TArray<FString>& Warnings)
{
    FSkeletalMeshRenderData* RenderData = Mesh.GetResourceForRendering();
    if (!RenderData || !RenderData->LODRenderData.IsValidIndex(0))
    {
        Warnings.Add(TEXT("PMX morph GPU initialization found no LOD0 render data"));
        return false;
    }

    Mesh.ReleaseResources();
    FlushRenderingCommands();

    FSkeletalMeshLODRenderData& RenderLOD = RenderData->LODRenderData[0];
    TArray<const FMorphTargetLODModel*> MorphLODModels;
    MorphLODModels.Reserve(Mesh.GetMorphTargets().Num());
    for (const UMorphTarget* MorphTarget : Mesh.GetMorphTargets())
    {
        MorphLODModels.Add(MorphTarget && MorphTarget->GetMorphLODModels().IsValidIndex(0)
            ? &MorphTarget->GetMorphLODModels()[0]
            : nullptr);
    }
    const FSkeletalMeshLODInfo* LODInfo = Mesh.GetLODInfo(0);
    RenderLOD.MorphTargetVertexInfoBuffers.InitMorphResourcesStreaming(
        GMaxRHIShaderPlatform,
        RenderLOD.RenderSections,
        MorphLODModels,
        RenderLOD.StaticVertexBuffers.StaticMeshVertexBuffer.GetNumVertices(),
        LODInfo ? LODInfo->MorphTargetPositionErrorTolerance : 0.01f);
    Mesh.InitResources();

    const int32 GpuMorphCount = RenderLOD.MorphTargetVertexInfoBuffers.GetNumMorphs();
    if (GpuMorphCount != Mesh.GetMorphTargets().Num())
    {
        Warnings.Add(FString::Printf(
            TEXT("PMX direct morph GPU count mismatch: objects=%d gpu=%d"),
            Mesh.GetMorphTargets().Num(), GpuMorphCount));
        return false;
    }
    return true;
}

void FillImportData(UMMDPmxImportData& ImportData, const FString& Filename, const FMMDPmxModel& Model,
    const FMMDNormalizedSkeleton& Skeleton, double Scale, const FMMDPreparedMorphs& PreparedMorphs,
    bool bImportMorphTargets,
    TArray<FString>& Warnings)
{
    ImportData.Update(Filename);
    ImportData.SourceHash = LexToString(FMD5Hash::HashFile(*Filename));
    ImportData.ModelNameJP = Model.NameJP;
    ImportData.PmxVersion = Model.Header.Version;
    ImportData.CentimetersPerMmdUnit = Scale;
    ImportData.bGeneratedRoot = Skeleton.bGeneratedRoot;
    ImportData.Bones.SetNum(Skeleton.Bones.Num());
    for (int32 Index = 0; Index < Skeleton.Bones.Num(); ++Index)
    {
        const FMMDNormalizedBone& Source = Skeleton.Bones[Index];
        FMMDImportedBone& Target = ImportData.Bones[Index];
        Target.SourceIndex = Source.SourceIndex;
        Target.SourceNameJP = Source.SourceNameJP;
        Target.SourceNameEN = Source.SourceNameEN;
        Target.AssetName = Source.AssetName;
        Target.ParentIndex = Source.ParentIndex;
        Target.SourcePosition = Source.SourcePosition;
        Target.RefLocalTranslation = Source.RefLocalTranslation;
        Target.TransformLayer = Source.TransformLayer;
        Target.BoneFlags = static_cast<uint16>(Source.Flags);
        Target.AppendParentIndex = Source.AppendParentIndex;
        Target.AppendRatio = Source.AppendRatio;
        Target.FixedAxis = Source.FixedAxis;
        Target.IkTargetIndex = Source.IkTargetIndex;
        Target.IkLoopCount = Source.IkLoopCount;
        Target.IkAngleLimit = Source.IkAngleLimit;
        Target.SemanticMapping = Source.SemanticMapping;
        Target.IkLinks.SetNum(Source.IkLinks.Num());
        for (int32 LinkIndex = 0; LinkIndex < Source.IkLinks.Num(); ++LinkIndex)
        {
            Target.IkLinks[LinkIndex].BoneIndex = Source.IkLinks[LinkIndex].BoneIndex;
            Target.IkLinks[LinkIndex].bHasLimit = Source.IkLinks[LinkIndex].bHasLimit;
            Target.IkLinks[LinkIndex].LimitMin = Source.IkLinks[LinkIndex].LimitMin;
            Target.IkLinks[LinkIndex].LimitMax = Source.IkLinks[LinkIndex].LimitMax;
        }
    }
    ImportData.SetSourceDeformationMetadata(Model);
    ImportData.Morphs.Reset();
    if (!bImportMorphTargets) return;
    TSet<FName> UsedNames;
    for (int32 Index = 0; Index < Model.Morphs.Num(); ++Index)
    {
        const FMMDPmxMorph& Source = Model.Morphs[Index];
        FMMDImportedMorph& Target = ImportData.Morphs.AddDefaulted_GetRef();
        Target.SourceNameJP = Source.NameJP;
        Target.AssetName = MMDImportNames::MakeUniqueMorphAssetName(Source.NameJP, Index, UsedNames);
        Target.SourceType = static_cast<uint8>(Source.Type);
        Target.Panel = Source.Panel;
    }
}

// UE5.8 still consumes the legacy imported-data morph-name list during
// skeletal-mesh build/reload.  Keep that list in sync with the
// MeshDescription attributes, following VRM4U's UE5.8 path instead of
// inventing a second morph representation in ImportedData.
#if 0 // Retired legacy ImportedData bridge. Never rewrite PointToRawMap for PMX morphs.
void PersistUe58MorphImportData(USkeletalMesh& Mesh,
    const FMMDPreparedMorphs& /*PreparedMorphs*/,
    const FMMDCoordinateConverter& /*Converter*/,
    TArray<FString>& Warnings)
{
    // The MeshDescription attribute list is not a stable name source on UE5.8:
    // SaveLODImportedData/CommitMeshDescription can rebuild that bridge and
    // normalize or drop entries before ImportedData is consumed again.  At
    // this point the manual VRM4U-style pass already owns the authoritative
    // LOD0 MorphTarget objects, so derive the legacy name list from those
    // actual objects and only keep targets with usable LOD0 data.
    TArray<FString> MorphNameList;
    for (const UMorphTarget* MorphTarget : Mesh.GetMorphTargets())
    {
        if (MorphTarget && MorphTarget->HasValidData() && MorphTarget->HasDataForLOD(0) &&
            MorphTarget->GetMorphLODModels().IsValidIndex(0) &&
            !MorphTarget->GetMorphLODModels()[0].Vertices.IsEmpty())
        {
            MorphNameList.Add(MorphTarget->GetFName().ToString());
        }
    }
    const int32 ImportedMorphNameCount = MorphNameList.Num();

    // UE5.8 requires the skeletal attributes to be registered and committed
    // before the imported-data snapshot is regenerated.  This is the same
    // first step used by VRM4U.
    FMeshDescription* MeshDescription = Mesh.GetMeshDescription(0);
    if (MeshDescription)
    {
        FSkeletalMeshAttributes MeshAttributes(*MeshDescription);
        MeshAttributes.Register();
        if (!Mesh.CommitMeshDescription(0))
        {
            Warnings.Add(TEXT("Failed to commit UE5.8 skeletal mesh attributes before morph import-data sync"));
        }
    }
    else
    {
        Warnings.Add(TEXT("Unable to sync UE5.8 morph import data because LOD0 has no MeshDescription"));
        return;
    }

    FSkeletalMeshImportData RawMesh;
    Mesh.LoadLODImportedData(0, RawMesh);

    int32 RawMorphPointValueCount = 0;
    int32 RawModifiedPointCount = 0;
    int32 RawNonEmptyMorphCount = 0;
    int32 RawModifiedPointMin = MAX_int32;
    int32 RawModifiedPointMax = INDEX_NONE;
    for (int32 MorphIndex = 0; MorphIndex < RawMesh.MorphTargets.Num(); ++MorphIndex)
    {
        if (RawMesh.MorphTargets[MorphIndex].Points.Num() > 0)
        {
            ++RawNonEmptyMorphCount;
        }
        RawMorphPointValueCount += RawMesh.MorphTargets[MorphIndex].Points.Num();
        if (RawMesh.MorphTargetModifiedPoints.IsValidIndex(MorphIndex))
        {
            RawModifiedPointCount += RawMesh.MorphTargetModifiedPoints[MorphIndex].Num();
            for (const uint32 PointIndex : RawMesh.MorphTargetModifiedPoints[MorphIndex])
            {
                RawModifiedPointMin = FMath::Min(RawModifiedPointMin, static_cast<int32>(PointIndex));
                RawModifiedPointMax = FMath::Max(RawModifiedPointMax, static_cast<int32>(PointIndex));
            }
        }
    }

    // LoadLODImportedData gives us the UE5.8 source snapshot, but the bridge
    // can preserve names while losing the exact render-to-source delta mapping
    // needed by the final skeletal build. Rebuild the legacy ImportedData
    // morph arrays from the already-normalized manual LOD0 targets, matching
    // VRM4U's rule that ImportedData remains authoritative for the build.
    const FSkeletalMeshLODModel* ImportedLOD = nullptr;
    if (const FSkeletalMeshModel* ImportedModel = Mesh.GetImportedModel();
        ImportedModel && ImportedModel->LODModels.IsValidIndex(0))
    {
        ImportedLOD = &ImportedModel->LODModels[0];
    }
    const TArray<uint32>* RawPointIndices = ImportedLOD
        ? &ImportedLOD->GetRawPointIndices()
        : nullptr;
    TMap<FName, const UMorphTarget*> LiveMorphTargets;
    for (const UMorphTarget* MorphTarget : Mesh.GetMorphTargets())
    {
        if (MorphTarget)
        {
            LiveMorphTargets.Add(MorphTarget->GetFName(), MorphTarget);
        }
    }
    int32 ManualRawMorphCount = 0;
    int32 ManualRawMorphPointCount = 0;
    RawMesh.MorphTargets.SetNum(MorphNameList.Num());
    RawMesh.MorphTargetModifiedPoints.SetNum(MorphNameList.Num());
    for (int32 MorphIndex = 0; MorphIndex < MorphNameList.Num(); ++MorphIndex)
    {
        // SetNum() preserves the arrays loaded from the previous bridge
        // snapshot. Clear each entry before rebuilding it, otherwise the new
        // point values are appended to the old values while the modified-point
        // set still contains the old keys; UE5.8 then rejects the pair as a
        // mismatched morph and emits an empty final LOD model.
        RawMesh.MorphTargets[MorphIndex].Points.Reset();
        RawMesh.MorphTargetModifiedPoints[MorphIndex].Reset();

        const FName MorphName(*MorphNameList[MorphIndex]);
        const UMorphTarget* const* MorphTargetPtr = LiveMorphTargets.Find(MorphName);
        const UMorphTarget* MorphTarget = MorphTargetPtr ? *MorphTargetPtr : nullptr;
        if (!MorphTarget || !MorphTarget->GetMorphLODModels().IsValidIndex(0) ||
            !RawPointIndices)
        {
            continue;
        }

        const FMorphTargetLODModel& MorphLODModel = MorphTarget->GetMorphLODModels()[0];
        TMap<uint32, FVector3f> SourcePointDeltas;
        for (const FMorphTargetDelta& Delta : MorphLODModel.Vertices)
        {
            if (!RawPointIndices->IsValidIndex(static_cast<int32>(Delta.SourceIdx)))
            {
                continue;
            }
            const uint32 SourcePointIndex = (*RawPointIndices)[Delta.SourceIdx];
            if (RawMesh.Points.IsValidIndex(static_cast<int32>(SourcePointIndex)))
            {
                SourcePointDeltas.FindOrAdd(SourcePointIndex) = Delta.PositionDelta;
            }
        }

        TSet<uint32>& ModifiedPoints = RawMesh.MorphTargetModifiedPoints[MorphIndex];
        for (const TPair<uint32, FVector3f>& SourcePointDelta : SourcePointDeltas)
        {
            ModifiedPoints.Add(SourcePointDelta.Key);
        }
        // TSet iteration order is the order consumed by UE5.8's morph build;
        // append Points in that same order instead of assuming insertion order.
        for (const uint32 SourcePointIndex : ModifiedPoints)
        {
            const FVector3f* PositionDelta = SourcePointDeltas.Find(SourcePointIndex);
            if (!PositionDelta)
            {
                continue;
            }
            RawMesh.MorphTargets[MorphIndex].Points.Add(
                RawMesh.Points[SourcePointIndex] + *PositionDelta);
        }
        if (!RawMesh.MorphTargets[MorphIndex].Points.IsEmpty() &&
            RawMesh.MorphTargets[MorphIndex].Points.Num() == ModifiedPoints.Num())
        {
            ++ManualRawMorphCount;
            ManualRawMorphPointCount += ModifiedPoints.Num();
        }
    }

    RawMesh.MorphTargetNames = MoveTemp(MorphNameList);
    if (RawMesh.MorphTargets.Num() != RawMesh.MorphTargetNames.Num() ||
        RawMesh.MorphTargetModifiedPoints.Num() != RawMesh.MorphTargetNames.Num())
    {
        Warnings.Add(FString::Printf(
            TEXT("UE5.8 morph import-data snapshot count mismatch: names=%d targets=%d modified=%d"),
            RawMesh.MorphTargetNames.Num(), RawMesh.MorphTargets.Num(),
            RawMesh.MorphTargetModifiedPoints.Num()));
        return;
    }

    // UE5.8's skeletal builder consumes MorphTargetModifiedPoints in the
    // local MeshDescription point space. Keep PointToRawMap local and
    // contiguous while the final skeletal build runs; restoring PMX source
    // indices here makes the builder compare morph points against the wrong
    // base vertices and produces empty MorphTarget LOD models.
    RawMesh.PointToRawMap.SetNum(RawMesh.Points.Num());
    for (int32 PointIndex = 0; PointIndex < RawMesh.PointToRawMap.Num(); ++PointIndex)
    {
        RawMesh.PointToRawMap[PointIndex] = PointIndex;
    }

    Mesh.SaveLODImportedData(0, RawMesh);
    Mesh.SetLODImportedDataVersions(
        0,
        ESkeletalMeshGeoImportVersions::Before_Versionning,
        ESkeletalMeshSkinningImportVersions::Before_Versionning);

    UE_LOG(LogMMD2Unreal, Display,
        TEXT("[MorphDiag] UE5.8 source sync: importedMorphNames=%d manualRawMorphs=%d manualRawPoints=%d rawPoints=%d rawWedges=%d rawFaces=%d rawMorphs=%d rawNonEmpty=%d rawPointValues=%d rawModifiedPointValues=%d rawModifiedRange=%d..%d meshDescriptionMorphs=%d"),
        ImportedMorphNameCount,
        ManualRawMorphCount,
        ManualRawMorphPointCount,
        RawMesh.Points.Num(),
        RawMesh.Wedges.Num(),
        RawMesh.Faces.Num(),
        RawMesh.MorphTargets.Num(),
        RawNonEmptyMorphCount,
        RawMorphPointValueCount,
        RawModifiedPointCount,
        RawModifiedPointMin == MAX_int32 ? INDEX_NONE : RawModifiedPointMin,
        RawModifiedPointMax,
        Mesh.GetMeshDescription(0)
            ? FSkeletalMeshConstAttributes(*Mesh.GetMeshDescription(0)).GetMorphTargetNames().Num()
        : 0);
}

#endif

int32 CountValidMorphTargets(const USkeletalMesh& Mesh)
{
    int32 Count = 0;
    for (const UMorphTarget* MorphTarget : Mesh.GetMorphTargets())
    {
        if (MorphTarget && MorphTarget->HasValidData() && MorphTarget->HasDataForLOD(0))
        {
            ++Count;
        }
    }
    return Count;
}

#if 0 // Retired diagnostics for legacy ImportedData/manual morph paths.
bool HasValidPreparedMorphTargets(const USkeletalMesh& Mesh, const TArray<FName>& MorphNames)
{
    if (MorphNames.IsEmpty()) return true;
    if (Mesh.GetMorphTargets().Num() != MorphNames.Num()) return false;
    for (const FName MorphName : MorphNames)
    {
        const UMorphTarget* MorphTarget = Mesh.FindMorphTarget(MorphName);
        if (!MorphTarget || !MorphTarget->HasValidData() || !MorphTarget->HasDataForLOD(0) ||
            !MorphTarget->GetMorphLODModels().IsValidIndex(0) ||
            MorphTarget->GetMorphLODModels()[0].Vertices.IsEmpty())
        {
            return false;
        }
    }
    return true;
}

void LogMorphDiagnostics(USkeletalMesh& Mesh, const TArray<FName>& ExpectedMorphNames,
    const TCHAR* Phase, TArray<FString>& Warnings)
{
    int32 MeshDescriptionMorphCount = 0;
    if (const FMeshDescription* MeshDescription = Mesh.GetMeshDescription(0))
    {
        const FSkeletalMeshConstAttributes Attributes(*MeshDescription);
        MeshDescriptionMorphCount = Attributes.GetMorphTargetNames().Num();
    }

    FSkeletalMeshImportData RawMesh;
    Mesh.LoadLODImportedData(0, RawMesh);
    const int32 ImportedDataMorphCount = RawMesh.MorphTargetNames.Num();
    const int32 RegisteredMorphCount = Mesh.GetMorphTargets().Num();
    const int32 ValidMorphCount = CountValidMorphTargets(Mesh);

    UE_LOG(LogMMD2Unreal, Display,
        TEXT("[MorphDiag] phase='%s' pmxPrepared=%d meshDescription=%d importedData=%d registered=%d validLOD0=%d"),
        Phase, ExpectedMorphNames.Num(), MeshDescriptionMorphCount, ImportedDataMorphCount,
        RegisteredMorphCount, ValidMorphCount);

    if (MeshDescriptionMorphCount != ExpectedMorphNames.Num() ||
        ImportedDataMorphCount != ExpectedMorphNames.Num())
    {
        Warnings.AddUnique(FString::Printf(
            TEXT("Morph source count mismatch at %s: expected %d, MeshDescription %d, ImportedData %d"),
            Phase, ExpectedMorphNames.Num(), MeshDescriptionMorphCount, ImportedDataMorphCount));
    }

    for (const FName MorphName : ExpectedMorphNames)
    {
        const UMorphTarget* MorphTarget = Mesh.FindMorphTarget(MorphName);
        const bool bHasValidData = MorphTarget && MorphTarget->HasValidData();
        const bool bHasDataForLOD0 = MorphTarget && MorphTarget->HasDataForLOD(0);
        const int32 DeltaCount = MorphTarget && MorphTarget->GetMorphLODModels().IsValidIndex(0)
            ? MorphTarget->GetMorphLODModels()[0].Vertices.Num() : 0;
        UE_LOG(LogMMD2Unreal, Display,
            TEXT("[MorphDiag] phase='%s' name='%s' valid=%d hasLOD0=%d deltaCount=%d"),
            Phase, *MorphName.ToString(), bHasValidData ? 1 : 0, bHasDataForLOD0 ? 1 : 0, DeltaCount);
    }
}

#endif

FQuat ConvertMmdEulerToUnreal(const FMMDCoordinateConverter& Converter, const FVector3f& EulerRadians)
{
    // PMX rigid/joint rotations use MMD axes. Make the PMX quaternion first,
    // then apply the same basis conversion used by mesh, bones and VMD data.
    const FQuat Qx(FVector::XAxisVector, EulerRadians.X);
    const FQuat Qy(FVector::YAxisVector, EulerRadians.Y);
    const FQuat Qz(FVector::ZAxisVector, EulerRadians.Z);
    FQuat MmdRotation = Qz * Qx * Qy;
    MmdRotation.Normalize();
    return Converter.ToUnrealRotation(FQuat4f(MmdRotation.X, MmdRotation.Y, MmdRotation.Z, MmdRotation.W));
}

void CreateIKRigAsset(USkeletalMesh& Mesh, const FMMDNormalizedSkeleton& SemanticSkeleton,
    const FString& BasePath, const FString& MeshName, TArray<FString>& Warnings)
{
    const FReferenceSkeleton& RefSkeleton = Mesh.GetRefSkeleton();
    auto FindSemantic = [&SemanticSkeleton](EMMDBoneSemantic Semantic,
        EMMDSide Side = EMMDSide::Center, EMMDBoneRole Role = EMMDBoneRole::Deform) -> FName
    {
        const int32 Index = SemanticSkeleton.FindBySemantic(Semantic, Side, Role);
        return SemanticSkeleton.Bones.IsValidIndex(Index)
            ? SemanticSkeleton.Bones[Index].AssetName : NAME_None;
    };
    auto FindFinger = [&SemanticSkeleton](EMMDSide Side, EMMDFinger Finger, bool bLast) -> FName
    {
        int32 BestIndex = INDEX_NONE;
        int32 BestSegment = bLast ? MIN_int32 : MAX_int32;
        for (int32 Index = 0; Index < SemanticSkeleton.Bones.Num(); ++Index)
        {
            const FMMDBoneSemanticInfo& Info = SemanticSkeleton.Bones[Index].SemanticMapping.Semantic;
            if (Info.Semantic != EMMDBoneSemantic::Finger || Info.Role != EMMDBoneRole::Deform ||
                Info.Side != Side || Info.Finger != Finger)
            {
                continue;
            }
            if ((bLast && Info.SegmentIndex > BestSegment) || (!bLast && Info.SegmentIndex < BestSegment))
            {
                BestIndex = Index;
                BestSegment = Info.SegmentIndex;
            }
        }
        return SemanticSkeleton.Bones.IsValidIndex(BestIndex)
            ? SemanticSkeleton.Bones[BestIndex].AssetName : NAME_None;
    };
    auto IsDescendantOrSelf = [&RefSkeleton](FName Start, FName End) -> bool
    {
        const int32 StartIndex = RefSkeleton.FindBoneIndex(Start);
        int32 EndIndex = RefSkeleton.FindBoneIndex(End);
        if (StartIndex == INDEX_NONE || EndIndex == INDEX_NONE) return false;
        while (EndIndex != INDEX_NONE)
        {
            if (EndIndex == StartIndex) return true;
            EndIndex = RefSkeleton.GetParentIndex(EndIndex);
        }
        return false;
    };

    const FString IKRigName = TEXT("IKR_") + MeshName;
    UIKRigDefinition* IKRig = LoadObject<UIKRigDefinition>(nullptr,
        *(BasePath / IKRigName + TEXT(".") + IKRigName), nullptr, LOAD_NoWarn);
    if (!IKRig)
    {
        IKRig = UIKRigDefinitionFactory::CreateNewIKRigAsset(BasePath, IKRigName);
    }
    if (IKRig)
    {
        IKRig->SetFlags(RF_Public | RF_Standalone);
        if (UIKRigController* Controller = UIKRigController::GetController(IKRig))
        {
            if (!Controller->SetSkeletalMesh(&Mesh))
            {
                Warnings.Add(TEXT("IK Rig was created but could not initialize its skeletal mesh"));
            }

            // MMD twist bones distribute deformation along a limb and must not
            // participate in any IK Rig solver. Match the source naming contract
            // exactly: every imported bone whose actual name contains "捩" is
            // excluded globally, while all other exclusion choices are preserved.
            for (int32 BoneIndex = 0; BoneIndex < RefSkeleton.GetNum(); ++BoneIndex)
            {
                const FName BoneName = RefSkeleton.GetBoneName(BoneIndex);
                if (BoneName.ToString().Contains(TEXT("捩")))
                {
                    Controller->SetBoneExcluded(BoneName, true);
                }
            }

            // UE pelvis motion needs the anatomical hip height, not MMD's floor-level center control.
            FName Root = FindSemantic(EMMDBoneSemantic::Pelvis);
            if (Root == NAME_None) Root = FindSemantic(EMMDBoneSemantic::Center);
            if (Root != NAME_None)
            {
                Controller->SetRetargetRoot(Root);
            }
            else
            {
                Warnings.Add(TEXT("IK Rig has no center/pelvis retarget root; motion controls were not used as a fallback"));
            }

            struct FChainSpec { const TCHAR* Name; FName Start; FName End; };
            FName RootChain = FindSemantic(EMMDBoneSemantic::Root);
            if (RootChain == NAME_None) RootChain = FindSemantic(EMMDBoneSemantic::Pelvis);
            if (!RootChain.IsNone()) Controller->SetRootMotionBone(RootChain);
            FName SpineEnd = FindSemantic(EMMDBoneSemantic::UpperChest);
            if (SpineEnd == NAME_None) SpineEnd = FindSemantic(EMMDBoneSemantic::Chest);
            if (SpineEnd == NAME_None) SpineEnd = FindSemantic(EMMDBoneSemantic::Spine);
            const FChainSpec Chains[] = {
                {TEXT("Root"), RootChain, RootChain},
                {TEXT("Spine"), FindSemantic(EMMDBoneSemantic::Spine), SpineEnd},
                {TEXT("Neck"), FindSemantic(EMMDBoneSemantic::Neck), FindSemantic(EMMDBoneSemantic::Neck)},
                {TEXT("Head"), FindSemantic(EMMDBoneSemantic::Head), FindSemantic(EMMDBoneSemantic::Head)},
                {TEXT("LeftClavicle"), FindSemantic(EMMDBoneSemantic::Shoulder, EMMDSide::Left), FindSemantic(EMMDBoneSemantic::Shoulder, EMMDSide::Left)},
                {TEXT("RightClavicle"), FindSemantic(EMMDBoneSemantic::Shoulder, EMMDSide::Right), FindSemantic(EMMDBoneSemantic::Shoulder, EMMDSide::Right)},
                {TEXT("LeftArm"), FindSemantic(EMMDBoneSemantic::UpperArm, EMMDSide::Left), FindSemantic(EMMDBoneSemantic::Hand, EMMDSide::Left)},
                {TEXT("RightArm"), FindSemantic(EMMDBoneSemantic::UpperArm, EMMDSide::Right), FindSemantic(EMMDBoneSemantic::Hand, EMMDSide::Right)},
                {TEXT("LeftThumb"), FindFinger(EMMDSide::Left, EMMDFinger::Thumb, false), FindFinger(EMMDSide::Left, EMMDFinger::Thumb, true)},
                {TEXT("LeftIndex"), FindFinger(EMMDSide::Left, EMMDFinger::Index, false), FindFinger(EMMDSide::Left, EMMDFinger::Index, true)},
                {TEXT("LeftMiddle"), FindFinger(EMMDSide::Left, EMMDFinger::Middle, false), FindFinger(EMMDSide::Left, EMMDFinger::Middle, true)},
                {TEXT("LeftRing"), FindFinger(EMMDSide::Left, EMMDFinger::Ring, false), FindFinger(EMMDSide::Left, EMMDFinger::Ring, true)},
                {TEXT("LeftPinky"), FindFinger(EMMDSide::Left, EMMDFinger::Pinky, false), FindFinger(EMMDSide::Left, EMMDFinger::Pinky, true)},
                {TEXT("RightThumb"), FindFinger(EMMDSide::Right, EMMDFinger::Thumb, false), FindFinger(EMMDSide::Right, EMMDFinger::Thumb, true)},
                {TEXT("RightIndex"), FindFinger(EMMDSide::Right, EMMDFinger::Index, false), FindFinger(EMMDSide::Right, EMMDFinger::Index, true)},
                {TEXT("RightMiddle"), FindFinger(EMMDSide::Right, EMMDFinger::Middle, false), FindFinger(EMMDSide::Right, EMMDFinger::Middle, true)},
                {TEXT("RightRing"), FindFinger(EMMDSide::Right, EMMDFinger::Ring, false), FindFinger(EMMDSide::Right, EMMDFinger::Ring, true)},
                {TEXT("RightPinky"), FindFinger(EMMDSide::Right, EMMDFinger::Pinky, false), FindFinger(EMMDSide::Right, EMMDFinger::Pinky, true)},
                {TEXT("LeftLeg"), FindSemantic(EMMDBoneSemantic::UpperLeg, EMMDSide::Left), FindSemantic(EMMDBoneSemantic::Foot, EMMDSide::Left)},
                {TEXT("RightLeg"), FindSemantic(EMMDBoneSemantic::UpperLeg, EMMDSide::Right), FindSemantic(EMMDBoneSemantic::Foot, EMMDSide::Right)},
                {TEXT("LeftFoot"), FindSemantic(EMMDBoneSemantic::Toe, EMMDSide::Left), FindSemantic(EMMDBoneSemantic::Toe, EMMDSide::Left)},
                {TEXT("RightFoot"), FindSemantic(EMMDBoneSemantic::Toe, EMMDSide::Right), FindSemantic(EMMDBoneSemantic::Toe, EMMDSide::Right)}
            };
            if (IKRig->GetRetargetChainByName(TEXT("Spine2")))
            {
                Controller->RemoveRetargetChain(TEXT("Spine2"));
            }
            for (const FChainSpec& Spec : Chains)
            {
                const FName Start = Spec.Start;
                const FName End = Spec.End;
                if (Start == NAME_None || End == NAME_None) continue;
                const FName ChainName(Spec.Name);
                if (!IsDescendantOrSelf(Start, End))
                {
                    Warnings.Add(FString::Printf(
                        TEXT("IK Rig skipped retarget chain '%s': end bone '%s' is not a child of '%s'"),
                        Spec.Name, *End.ToString(), *Start.ToString()));
                    Controller->RemoveRetargetChain(ChainName);
                    continue;
                }
                if (IKRig->GetRetargetChainByName(ChainName))
                {
                    Controller->SetRetargetChainStartBone(ChainName, Start);
                    Controller->SetRetargetChainEndBone(ChainName, End);
                    Controller->SetRetargetChainGoal(ChainName, NAME_None);
                }
                else if (Controller->AddRetargetChain(ChainName, Start, End, NAME_None) == NAME_None)
                {
                    Warnings.Add(FString::Printf(TEXT("IK Rig skipped invalid retarget chain '%s'"), Spec.Name));
                }
            }

            // Full-body IK solver stack -------------------------------------------------
            // Mirrors what Epic's FAutoFBIKCreator generates for the mannequins (and
            // VRM4U reproduces for VRM rigs): a single FBIK solver whose goals sit on
            // the limb ends, so retargeting and full-body IK can actually drive the pose.
            // Without this the IK Rig only carries retarget chains and stays inert.
            const FName RetargetRoot = Controller->GetRetargetRoot();
            auto FindFBIKSolver = [&]() -> int32
            {
                for (int32 SolverIdx = 0; SolverIdx < Controller->GetNumSolvers(); ++SolverIdx)
                {
                    const FInstancedStruct* SolverStruct = Controller->GetSolverStructAtIndex(SolverIdx);
                    if (SolverStruct && SolverStruct->GetScriptStruct() == FIKRigFullBodyIKSolver::StaticStruct())
                    {
                        return SolverIdx;
                    }
                }
                return INDEX_NONE;
            };

            int32 FBIKIndex = FindFBIKSolver();
            if (FBIKIndex == INDEX_NONE)
            {
                FBIKIndex = Controller->AddSolver(FIKRigFullBodyIKSolver::StaticStruct());
            }

            if (FBIKIndex != INDEX_NONE)
            {
                if (RetargetRoot != NAME_None)
                {
                    // PMX lower-body/pelvis can be a sibling of the upper body.
                    // FBIK must start at their common ancestor to reach all four goals.
                    FName SolverRoot = RetargetRoot;
                    for (EMMDSide Side : {EMMDSide::Left, EMMDSide::Right})
                        for (EMMDBoneSemantic End : {EMMDBoneSemantic::Hand, EMMDBoneSemantic::Foot})
                        {
                            const FName Tip = FindSemantic(End, Side);
                            while (!Tip.IsNone() && !IsDescendantOrSelf(SolverRoot, Tip))
                            {
                                const int32 Parent = RefSkeleton.GetParentIndex(RefSkeleton.FindBoneIndex(SolverRoot));
                                if (Parent == INDEX_NONE) break;
                                SolverRoot = RefSkeleton.GetBoneName(Parent);
                            }
                        }
                    Controller->SetStartBone(SolverRoot, FBIKIndex);
                }

                // Goals live on the limb-end chain bones; names follow AMAP5's
                // PMX rig convention (four goals, no toe pullers).
                struct FGoalSpec { const TCHAR* Name; const TCHAR* ChainName; FName BoneName; };
                const FGoalSpec GoalSpecs[] = {
                    {TEXT("LeftHandIK"),  TEXT("LeftArm"), FindSemantic(EMMDBoneSemantic::Hand, EMMDSide::Left)},
                    {TEXT("RightHandIK"), TEXT("RightArm"), FindSemantic(EMMDBoneSemantic::Hand, EMMDSide::Right)},
                    {TEXT("LeftFootIK"),  TEXT("LeftLeg"), FindSemantic(EMMDBoneSemantic::Foot, EMMDSide::Left)},
                    {TEXT("RightFootIK"), TEXT("RightLeg"), FindSemantic(EMMDBoneSemantic::Foot, EMMDSide::Right)}
                };
                for (const FGoalSpec& GoalSpec : GoalSpecs)
                {
                    const FName ChainName(GoalSpec.ChainName);
                    if (!IKRig->GetRetargetChainByName(ChainName)) continue;
                    const FName BoneName = GoalSpec.BoneName;
                    if (BoneName == NAME_None) continue;

                    FName GoalName(GoalSpec.Name);
                    if (Controller->GetGoalIndex(GoalName) == INDEX_NONE)
                    {
                        GoalName = Controller->AddNewGoal(GoalName, BoneName);
                        if (GoalName == NAME_None) continue;
                    }
                    else
                    {
                        Controller->SetGoalBone(GoalName, BoneName);
                    }
                    Controller->ConnectGoalToSolver(GoalName, FBIKIndex);
                    Controller->SetRetargetChainGoal(ChainName, GoalName);
                }

                // Solver behavior mirrors AMAP5's PMX rig generation: the root is
                // pinned to its input pose, the global pull-chain is calmed, and
                // everything else keeps engine defaults.
                if (FIKRigSolverBase* SolverBase = Controller->GetSolverAtIndex(FBIKIndex))
                {
                    FIKRigFullBodyIKSolver* FBIK = static_cast<FIKRigFullBodyIKSolver*>(SolverBase);
                    FBIK->Settings.RootBehavior = EPBIKRootBehavior::PinToInput;
                    FBIK->Settings.GlobalPullChainAlpha = 0.0f;

                    // Per-bone bindings mirrored from AMAP5's PMX rig generation:
                    // stiffen the root and shoulder anchors, give the knees their
                    // natural preferred bend directions and lock the leg axes so
                    // full-body IK cannot invert the joints.
                    if (UIKRigFBIKController* SolverController = Cast<UIKRigFBIKController>(Controller->GetSolverController(FBIKIndex)))
                    {
                        auto ApplyRotationStiffness = [&](const FName BoneName, float RotationStiffness)
                        {
                            if (BoneName == NAME_None) return;
                            SolverBase->AddSettingsToBone(BoneName);
                            FIKRigFBIKBoneSettings Settings = SolverController->GetBoneSettings(BoneName);
                            Settings.RotationStiffness = RotationStiffness;
                            SolverController->SetBoneSettings(BoneName, Settings);
                        };
                        auto ApplyPreferredAngle = [&](const FName BoneName, float Angle)
                        {
                            if (BoneName == NAME_None) return;
                            SolverBase->AddSettingsToBone(BoneName);
                            FIKRigFBIKBoneSettings Settings = SolverController->GetBoneSettings(BoneName);
                            Settings.bUsePreferredAngles = true;
                            Settings.PreferredAngles.Set(Angle, 0.0f, 0.0f);
                            SolverController->SetBoneSettings(BoneName, Settings);
                        };
                        auto ApplyLegLimits = [&](const FName BoneName)
                        {
                            if (BoneName == NAME_None) return;
                            SolverBase->AddSettingsToBone(BoneName);
                            FIKRigFBIKBoneSettings Settings = SolverController->GetBoneSettings(BoneName);
                            Settings.Y = EPBIKLimitType::Locked;
                            Settings.Z = EPBIKLimitType::Locked;
                            SolverController->SetBoneSettings(BoneName, Settings);
                        };

                        ApplyRotationStiffness(RetargetRoot, 1.0f);
                        ApplyRotationStiffness(FindSemantic(EMMDBoneSemantic::Shoulder, EMMDSide::Left), 0.95f);
                        ApplyRotationStiffness(FindSemantic(EMMDBoneSemantic::Shoulder, EMMDSide::Right), 0.95f);
                        const FName LeftKnee = FindSemantic(EMMDBoneSemantic::LowerLeg, EMMDSide::Left);
                        const FName RightKnee = FindSemantic(EMMDBoneSemantic::LowerLeg, EMMDSide::Right);
                        // Both PMX knees bend around the same converted X axis.
                        // 180 degrees is a folded-back leg, not a bend hint.
                        ApplyPreferredAngle(LeftKnee, -45.0f);
                        ApplyPreferredAngle(RightKnee, -45.0f);
                        ApplyLegLimits(LeftKnee);
                        ApplyLegLimits(RightKnee);
                        ApplyRotationStiffness(FindSemantic(EMMDBoneSemantic::Foot, EMMDSide::Left), 0.85f);
                        ApplyRotationStiffness(FindSemantic(EMMDBoneSemantic::Foot, EMMDSide::Right), 0.85f);
                    }

                    for (FIKRigFBIKGoalSettings& GoalSettings : FBIK->AllGoalSettings)
                    {
                        GoalSettings.PullChainAlpha = 0.0f;
                    }
                }
            }
            else
            {
                Warnings.Add(TEXT("Unable to add a Full Body IK solver to the PMX IK Rig"));
            }

            IKRig->MarkPackageDirty();
            FAssetRegistryModule::AssetCreated(IKRig);
        }
        else
        {
            Warnings.Add(TEXT("IK Rig asset created but its public controller was unavailable"));
        }
    }
    else
    {
        Warnings.Add(TEXT("Unable to create PMX IK Rig; PMX import continues without an IK Rig"));
    }
}

}

void FMMDPmxAssetImporter::UpdateModelNotes(USkeletalMesh& Mesh, const MMD::FMMDPmxModel& Model,
    TArray<FString>& OutWarnings)
{
    CreateOrUpdatePmxCommentAsset(Model,
        FPackageName::GetLongPackagePath(Mesh.GetOutermost()->GetName()),
        Mesh.GetName(), OutWarnings);
}

USkeletalMesh* FMMDPmxAssetImporter::ReimportSelectedCompanionAssets(
    const FString& Filename, USkeletalMesh& Mesh, const UMMDPmxImportOptions& Options,
    const bool bOverwritePhysicsAsset, const bool bOverwritePostProcessAnimBlueprint,
    const bool bOverwriteIKRig, const bool bOverwriteControlRigs,
    FText& OutError, TArray<FString>& OutWarnings)
{
    if (!Mesh.GetSkeleton())
    {
        OutError = FText::FromString(
            TEXT("PMX companion reimport requires the existing Skeletal Mesh to have a Skeleton"));
        return nullptr;
    }

    FMMDPmxModel Model;
    FMMDParseResult ParseResult = FMMDPmxParser::ParseFile(Filename, Model);
    OutWarnings.Append(ParseResult.Warnings);
    if (!ParseResult.bSuccess)
    {
        OutError = FText::FromString(FString::Printf(
            TEXT("PMX parse failed at byte %lld: %s"),
            ParseResult.ErrorOffset, *ParseResult.Error));
        return nullptr;
    }

    FMMDNormalizedSkeleton NormalizedSkeleton;
    FMMDParseResult SkeletonResult = FMMDNormalizedSkeleton::Build(Model, NormalizedSkeleton);
    OutWarnings.Append(SkeletonResult.Warnings);
    if (!SkeletonResult.bSuccess)
    {
        OutError = FText::FromString(SkeletonResult.Error);
        return nullptr;
    }

    const FString BasePath = FPackageName::GetLongPackagePath(Mesh.GetOutermost()->GetName());
    const FString RigPath = BasePath / TEXT("Rig");
    const FString MeshName = Mesh.GetName();
    const FMMDCoordinateConverter Converter;

    UE_LOG(LogMMD2Unreal, Display,
        TEXT("[ReimportBoundary] Direct companion rebuild on '%s': Physics=%d Post=%d IKR_RTG=%d CR=%d WorldCollision=%d Skeleton='%s'"),
        *Mesh.GetPathName(), bOverwritePhysicsAsset, bOverwritePostProcessAnimBlueprint,
        bOverwriteIKRig, bOverwriteControlRigs, Options.bAllowWorldCollision,
        *Mesh.GetSkeleton()->GetPathName());

    if (bOverwriteIKRig)
    {
        CreateIKRigAsset(Mesh, NormalizedSkeleton, RigPath, MeshName, OutWarnings);
        MMDPmxIKRigFixup::FixupGeneratedIKRig(Mesh, OutWarnings);
    }
    if (bOverwriteControlRigs)
    {
        FMMDControlRigBuilder::BuildIncrementally(
            NormalizedSkeleton, Mesh, RigPath, MeshName);
    }

    if (bOverwritePhysicsAsset || bOverwritePostProcessAnimBlueprint)
    {
        UAnimBlueprint* RebuiltPostProcess =
            FMMDPmxPostProcessBuilder::Build(
                Model,
                NormalizedSkeleton,
                Converter,
                Mesh,
                RigPath,
                BasePath,
                MeshName,
                Options.bEnablePhysics,
                Options.bAllowWorldCollision,
                OutWarnings);
        if (bOverwritePostProcessAnimBlueprint &&
            !RebuiltPostProcess)
        {
            OutError = FText::FromString(TEXT(
                "PMX companion Reimport could not rebuild a usable Post Process AnimBlueprint"));
            return nullptr;
        }
        if (bOverwritePostProcessAnimBlueprint &&
            !MMDArmConstraintCorrectionFinalizer::FinalizeNow(
                Mesh,
                TOptional<bool>(Options.bEnableArmAntiClipping),
                OutWarnings))
        {
            OutError = FText::FromString(TEXT(
                "PMX companion Reimport could not restore Arm Constraint Correction in the rebuilt Post Process AnimBlueprint"));
            return nullptr;
        }
    }

    return &Mesh;
}

USkeletalMesh* FMMDPmxAssetImporter::Import(const FString& Filename, UObject* InParent, FName InName, EObjectFlags Flags,
    const UMMDPmxImportOptions& Options, FText& OutError, TArray<FString>& OutWarnings)
{
    if (!IsValid(InParent))
    {
        OutError = FText::FromString(TEXT("PMX import destination is invalid"));
        return nullptr;
    }

    FScopedPmxImportAntiAliasingOverride AntiAliasingOverride;

    const bool bShowImportProgress = IsInGameThread()
        && !GIsAutomationTesting
        && !IsRunningCommandlet()
        && !FApp::IsUnattended();
    constexpr float ImportTotalWork = 10.0f;
    FScopedSlowTask ImportProgress(
        ImportTotalWork,
        FText::Format(
            MMDLoc::Text(TEXT("PmxImportProgress")),
            FText::FromName(InName)),
        bShowImportProgress);
    if (bShowImportProgress)
    {
        // Short imports stay unobtrusive; long imports surface their current
        // stage without changing the synchronous asset-lifecycle contract.
        ImportProgress.MakeDialogDelayed(0.75f, false);
    }

    // Texture import re-enters AssetTools and may run garbage collection before the mesh exists.
    // Keep the otherwise-empty destination package alive until it owns the imported mesh.
    TStrongObjectPtr<UObject> ParentGuard(InParent);
    const bool bImportTextures = Options.bImportTextures;
    const bool bCreateMaterials = Options.bCreateMaterials;
    const bool bImportMorphTargets = Options.bImportMorphTargets;
    const bool bCreateIKAsset = Options.bCreateIKAsset;
    const bool bCreateRigBinding = Options.bCreateRigBinding;

    ImportProgress.EnterProgressFrame(
        1.0f,
        MMDLoc::Text(TEXT("PmxImportParsing")));
    FMMDPmxModel Model;
    FMMDParseResult ParseResult = FMMDPmxParser::ParseFile(Filename, Model);
    OutWarnings.Append(ParseResult.Warnings);
    if (!ParseResult.bSuccess)
    {
        OutError = FText::FromString(FString::Printf(TEXT("PMX parse failed at byte %lld: %s"), ParseResult.ErrorOffset, *ParseResult.Error));
        return nullptr;
    }

    const bool bHasSdef = Model.Vertices.ContainsByPredicate(
        [](const FMMDPmxVertex& Vertex)
        {
            return Vertex.WeightType == EPmxWeightType::Sdef;
        });
    ImportProgress.EnterProgressFrame(
        1.0f,
        MMDLoc::Text(TEXT("PmxImportSkeleton")));
    FMMDNormalizedSkeleton NormalizedSkeleton;
    FMMDParseResult SkeletonResult = FMMDNormalizedSkeleton::Build(Model, NormalizedSkeleton);
    OutWarnings.Append(SkeletonResult.Warnings);
    if (!SkeletonResult.bSuccess)
    {
        OutError = FText::FromString(SkeletonResult.Error);
        return nullptr;
    }

    const FString BasePath = FPackageName::GetLongPackagePath(ParentGuard->GetOutermost()->GetName());
    const FString RigPath = BasePath / TEXT("Rig");
    const FString MeshName = InName.ToString();
    const FString SkeletonName = MeshName + TEXT("_Skeleton");
    UPackage* SkeletonPackage = CreateAssetPackage(RigPath, SkeletonName);
    USkeleton* SkeletonAsset = NewObject<USkeleton>(SkeletonPackage, *SkeletonName, RF_Public | RF_Standalone);

    ImportProgress.EnterProgressFrame(
        1.0f,
        MMDLoc::Text(TEXT("PmxImportTextures")));
    TArray<UTexture2D*> Textures;
    if (bImportTextures) Textures = ImportTextures(Model, Filename, BasePath, OutWarnings);
    else Textures.Init(nullptr, Model.Textures.Num());

    ImportProgress.EnterProgressFrame(
        1.0f,
        MMDLoc::Text(TEXT("PmxImportMaterials")));
    TArray<FName> SlotNames;
    TArray<UMaterialInterface*> Materials;
    if (bCreateMaterials) Materials = CreateMaterials(Model, BasePath, MeshName, Textures, SlotNames, OutWarnings);
    else
    {
        const int32 Count = FMath::Max(Model.Materials.Num(), 1);
        for (int32 Index = 0; Index < Count; ++Index)
        {
            SlotNames.Add(FName(*FString::Printf(TEXT("Material_%d"), Index)));
            Materials.Add(UMaterial::GetDefaultMaterial(MD_Surface));
        }
    }

    const FMMDCoordinateConverter Converter;
    const double CentimetersPerMmdUnit = Converter.GetSettings().CentimetersPerMmdUnit;
    ImportProgress.EnterProgressFrame(
        0.5f,
        MMDLoc::Text(TEXT("PmxImportPrepareMorphs")));
    FMMDPreparedMorphs PreparedMorphs;
    if (bImportMorphTargets)
    {
        BuildPreparedMorphs(Model, static_cast<float>(CentimetersPerMmdUnit), PreparedMorphs, OutWarnings);
    }
    TArray<FName> PreparedMorphNames;
    PreparedMorphNames.Reserve(PreparedMorphs.Num());
    for (const FMMDPreparedMorph& PreparedMorph : PreparedMorphs)
    {
        PreparedMorphNames.Add(PreparedMorph.AssetName);
    }

    ImportProgress.EnterProgressFrame(
        2.5f,
        MMDLoc::Text(TEXT("PmxImportBuildMesh")));
    // Materialize the already-final Parent/Child container directly into the
    // USkeleton before any USkeletalMesh is created. The topology becomes
    // immutable at the end of this scope.
    {
        FReferenceSkeletonModifier Modifier(SkeletonAsset);
        for (const FMMDNormalizedBone& Bone : NormalizedSkeleton.Bones)
        {
            const FTransform LocalTransform(FQuat::Identity,
                Converter.ToUnrealDirection(Bone.RefLocalTranslation) * CentimetersPerMmdUnit, FVector::OneVector);
            Modifier.Add(FMeshBoneInfo(Bone.AssetName, Bone.SourceNameJP, Bone.ParentIndex), LocalTransform);
        }
    }
    const FReferenceSkeleton ReferenceSkeleton = SkeletonAsset->GetReferenceSkeleton();

    USkeletalMesh* Mesh = NewObject<USkeletalMesh>(ParentGuard.Get(), InName, Flags);
    Mesh->SetRefSkeleton(ReferenceSkeleton);
    Mesh->SetSkeleton(SkeletonAsset);
    for (int32 Index = 0; Index < Materials.Num(); ++Index)
    {
        Mesh->GetMaterials().Add(FSkeletalMaterial(Materials[Index], SlotNames[Index], SlotNames[Index]));
    }

    FSkeletalMeshLODInfo& LODInfo = Mesh->AddLODInfo();
    LODInfo.BuildSettings.bRecomputeNormals = false;
    LODInfo.BuildSettings.bRecomputeTangents = false;
    LODInfo.BuildSettings.MorphThresholdPosition = 0.0f;
    LODInfo.MorphTargetPositionErrorTolerance = 0.01f;
    TArray<TArray<int32>> PmxToFinalVertices;
    FBox MeshBounds(ForceInit);
    if (!BuildDirectSkeletalMeshLODModel(Model, NormalizedSkeleton, Converter,
        *Mesh, PmxToFinalVertices, MeshBounds, OutWarnings))
    {
        OutError = FText::FromString(TEXT("PMX produced no valid triangles"));
        return nullptr;
    }
    Mesh->SetImportedBounds(FBoxSphereBounds(MeshBounds));

    UMMDPmxImportData* ImportData = NewObject<UMMDPmxImportData>(Mesh, TEXT("MMDPmxImportData"));
    FillImportData(*ImportData, Filename, Model, NormalizedSkeleton, CentimetersPerMmdUnit,
        PreparedMorphs, bImportMorphTargets, OutWarnings);
    Mesh->SetAssetImportData(ImportData);
    if (bImportMorphTargets)
    {
        UMMDPmxExpressionData* Expressions = NewObject<UMMDPmxExpressionData>(SkeletonAsset, TEXT("PMXExpressions"), RF_Public);
        for (int32 Index = 0; Index < Model.Morphs.Num(); ++Index)
        {
            const FMMDPmxMorph& Source = Model.Morphs[Index];
            FMMDExpression& Target = Expressions->Expressions.AddDefaulted_GetRef();
            Target.NameJP = Source.NameJP;
            Target.NameEN = Source.NameEN;
            Target.Curve = ImportData->Morphs[Index].AssetName;
            Target.Panel = Source.Panel;
            Target.Type = static_cast<uint8>(Source.Type);
            SkeletonAsset->AddCurveMetaData(Target.Curve);
            for (const FMMDPmxBoneMorphOffset& Offset : Source.BoneOffsets)
            {
                if (!NormalizedSkeleton.SourceToNormalized.IsValidIndex(Offset.BoneIndex)) continue;
                const int32 BoneIndex = NormalizedSkeleton.SourceToNormalized[Offset.BoneIndex];
                if (!NormalizedSkeleton.Bones.IsValidIndex(BoneIndex)) continue;
                FMMDExpressionBoneOffset& Bone = Target.Bones.AddDefaulted_GetRef();
                Bone.Bone = NormalizedSkeleton.Bones[BoneIndex].AssetName;
                Bone.Translation = Converter.ToUnrealDirection(Offset.Translation) * CentimetersPerMmdUnit;
                Bone.Rotation = Converter.ToUnrealRotation(Offset.Rotation).GetNormalized();
            }
            for (const FMMDPmxGroupMorphOffset& Ref : Source.GroupOffsets)
            {
                FMMDExpressionReference& Reference = Target.References.AddDefaulted_GetRef();
                Reference.Index = Ref.MorphIndex;
                Reference.Weight = Ref.Weight;
            }
        }
        SkeletonAsset->AddAssetUserData(Expressions);
    }

    Mesh->CalculateInvRefMatrices();
    const bool bMorphTargetsActive = bImportMorphTargets && !PreparedMorphNames.IsEmpty();
    // The factory performs exactly one skeletal build for the immutable final
    // skeleton and direct LOD. Morph objects are deliberately created only
    // after this build so UE5.8 cannot reconstruct or clear them.
    Mesh->PostEditChange();
    FSkinnedAssetCompilingManager::Get().FinishCompilation({ Mesh });

    ImportProgress.EnterProgressFrame(
        1.0f,
        MMDLoc::Text(TEXT("PmxImportMorphs")));
    const int32 AppliedMorphCount = bMorphTargetsActive
        ? MaterializePmxMorphTargets(
            *Mesh, Model, Converter, PreparedMorphs, PmxToFinalVertices, OutWarnings)
        : 0;
    if (AppliedMorphCount > 0)
    {
        InitializeDirectMorphRenderData(*Mesh, OutWarnings);
    }
    bool bNativeSdefStaged = false;
    if (bHasSdef)
    {
        FMMDPreparedSdef PreparedSdef;
        FSkeletalMeshModel* ImportedModel = Mesh->GetImportedModel();
        TArray<FName> ProtectedMorphNames;
        for (const UMorphTarget* MorphTarget : Mesh->GetMorphTargets())
        {
            if (MorphTarget)
            {
                ProtectedMorphNames.Add(MorphTarget->GetFName());
            }
        }

        const bool bPrepared =
            ImportedModel && ImportedModel->LODModels.IsValidIndex(0) &&
            MMDPmxSdefBuilder::Prepare(
                Model,
                NormalizedSkeleton,
                Converter,
                ImportedModel->LODModels[0],
                PmxToFinalVertices,
                PreparedSdef,
                OutWarnings);
        const bool bComplete = bPrepared && MMDPmxSdefBuilder::IsCompleteCandidate(PreparedSdef);
        if (bComplete && PreparedSdef.RenderSdefVertexCount > 0)
        {
            bNativeSdefStaged = MMDPmxSdefBuilder::ApplyNative(
                *Mesh,
                PreparedSdef,
                ImportData->SourceHash,
                ImportData->CoordinateConversionVersion,
                ProtectedMorphNames,
                OutWarnings,
                false);
        }

        if (!bComplete || (PreparedSdef.RenderSdefVertexCount > 0 && !bNativeSdefStaged))
        {
            MMDPmxSdefBuilder::DiscardStagedNative(
                *Mesh,
                OutWarnings);
            OutError = FText::FromString(TEXT(
                "Native SDEF preparation failed. The import is aborted."));
            return nullptr;
        }
    }

    Mesh->CalculateExtendedBounds();

    ImportProgress.EnterProgressFrame(
        0.5f,
        MMDLoc::Text(TEXT("PmxImportRigAssets")));
    if (bCreateIKAsset)
    {
        CreateIKRigAsset(*Mesh, NormalizedSkeleton, RigPath, MeshName, OutWarnings);
        MMDPmxIKRigFixup::FixupGeneratedIKRig(*Mesh, OutWarnings);
    }
    if (bCreateRigBinding)
    {
        FMMDControlRigBuilder::BuildIncrementally(NormalizedSkeleton, *Mesh, RigPath, MeshName);
    }

    ImportProgress.EnterProgressFrame(
        1.0f,
        MMDLoc::Text(TEXT("PmxImportPostProcess")));
    UAnimBlueprint* GeneratedPostProcess =
        FMMDPmxPostProcessBuilder::Build(
            Model,
            NormalizedSkeleton,
            Converter,
            *Mesh,
            RigPath,
            BasePath,
            MeshName,
            Options.bEnablePhysics,
            Options.bAllowWorldCollision,
            OutWarnings);

    if (!GeneratedPostProcess)
    {
        OutError = FText::FromString(TEXT(
            "PMX import could not build a usable Post Process AnimBlueprint."));
        return nullptr;
    }

    if (!MMDArmConstraintCorrectionFinalizer::FinalizeNow(
        *Mesh,
        TOptional<bool>(Options.bEnableArmAntiClipping),
        OutWarnings))
    {
        OutError = FText::FromString(TEXT(
            "PMX import could not restore Arm Constraint Correction in the generated Post Process AnimBlueprint."));
        return nullptr;
    }

    if (bNativeSdefStaged)
    {
        if (!MMDPmxSdefBuilder::FinalizeNative(*Mesh, OutWarnings))
        {
            MMDPmxSdefBuilder::DiscardStagedNative(
                *Mesh,
                OutWarnings);
            OutError = FText::FromString(TEXT(
                "Native SDEF finalization failed. The import is aborted."));
            return nullptr;
        }
    }
    if (bMorphTargetsActive)
    {
        TSet<FName> BuiltMorphNames;
        BuiltMorphNames.Reserve(Mesh->GetMorphTargets().Num());
        for (const UMorphTarget* MorphTarget : Mesh->GetMorphTargets())
        {
            if (MorphTarget && MorphTarget->HasValidData() && MorphTarget->HasDataForLOD(0))
            {
                BuiltMorphNames.Add(MorphTarget->GetFName());
            }
        }

        PreparedMorphNames.RemoveAll([&BuiltMorphNames](const FName MorphName)
        {
            return !BuiltMorphNames.Contains(MorphName);
        });

        int32 RenderMorphCount = 0;
        if (const FSkeletalMeshRenderData* RenderData = Mesh->GetResourceForRendering();
            RenderData && RenderData->LODRenderData.IsValidIndex(0))
        {
            RenderMorphCount = RenderData->LODRenderData[0].MorphTargetVertexInfoBuffers.GetNumMorphs();
        }
        if (RenderMorphCount != Mesh->GetMorphTargets().Num())
        {
            OutWarnings.Add(FString::Printf(
                TEXT("PMX morph object/render count mismatch after import: objects=%d render=%d"),
                Mesh->GetMorphTargets().Num(), RenderMorphCount));
        }
        UE_LOG(LogMMD2Unreal, Display,
            TEXT("[MorphDiag] Final morph state: objects=%d gpuMorphs=%d applied=%d"),
            Mesh->GetMorphTargets().Num(), RenderMorphCount, FMath::Max(AppliedMorphCount, 0));
    }

    // The initial skeletal build cached the direct LOD before PMX and native
    // SDEF morphs were registered. Material edits rebuild render data and can
    // load that zero-morph DDC entry, replacing the live MorphTargets array.
    // Cache the completed direct LOD under a fresh key before exposing it to
    // editor operations. With no MeshDescription, Build preserves the direct
    // LOD vertex order and serializes the authored PMX/SDEF morph models.
    if (!Mesh->GetMorphTargets().IsEmpty())
    {
        Mesh->InvalidateDeriveDataCacheGUID();
        Mesh->Build();
        FSkinnedAssetCompilingManager::Get().FinishCompilation({ Mesh });
        UE_LOG(LogMMD2Unreal, Display,
            TEXT("[MorphDiag] Completed direct morph cache: objects=%d"),
            Mesh->GetMorphTargets().Num());
    }

#if 0 // Retired build-after-build/manual/GPU synchronization path.
    bool bLegacyAppliedUe58MorphPath = false;
    if (bImportMorphTargets && !PreparedMorphNames.IsEmpty())
    {
        // UE5.8's Build creates empty mesh-owned placeholders from the source
        // morph names.  Always replace those placeholders with the explicit
        // VRM4U-style MorphTarget objects before the one final rebuild; using
        // the old "only fallback when invalid" branch leaves a seemingly
        // populated but non-persistent morph list on this engine version.
        FinalizeMorphTargets(*Mesh, Model, Converter, PreparedMorphs, true, OutWarnings);
        bLegacyAppliedUe58MorphPath = true;

        // Keep the plugin import metadata and skeleton curve list aligned with
        // the actual renderable MorphTarget objects. PMX may contain valid
        // expression records whose vertices are not referenced by any mesh
        // triangle; UE5.8 must not receive those names as empty morph targets.
        TSet<FName> RegisteredMorphNames;
        for (const UMorphTarget* MorphTarget : Mesh->GetMorphTargets())
        {
            if (MorphTarget && MorphTarget->HasValidData() && MorphTarget->HasDataForLOD(0))
            {
                RegisteredMorphNames.Add(MorphTarget->GetFName());
            }
        }
        ImportData->Morphs.RemoveAll([&RegisteredMorphNames](const FMMDImportedMorph& Morph)
        {
            return !RegisteredMorphNames.Contains(Morph.AssetName);
        });
        PreparedMorphNames.RemoveAll([&RegisteredMorphNames](const FName MorphName)
        {
            return !RegisteredMorphNames.Contains(MorphName);
        });

        // VRM4U writes the completed UMorphTarget LOD0 deltas into the
        // MeshDescription before the final UE5.8 build. This is essential:
        // the final build owns the serialized MorphTarget list and drops
        // manually registered targets that are absent from derived morph data.
        PopulateUe58MorphMeshDescriptionFromTargets(*Mesh, OutWarnings);
        PersistUe58MorphImportData(*Mesh, PreparedMorphs, Converter, OutWarnings);
        // SaveLODImportedData reconstructs a MeshDescription through the
        // deprecated TSet-based ImportedData bridge. Restore the authoritative
        // VRM4U-style LOD0 deltas once more after that bridge so no unordered
        // legacy point list can replace the committed UE5.8 morph attributes.
        PopulateUe58MorphMeshDescriptionFromTargets(*Mesh, OutWarnings);

        // The first UE5.8 Build() above only built the base LOD.  The source
        // morph attributes were committed afterwards, so the render-side
        // MorphTargetVertexInfoBuffers are still stale at this point.  A
        // final Build() is required to compress the authored MorphTarget LOD
        // data for GPU skinning; otherwise the UObject list and the render
        // buffer have different morph counts and SkeletalRenderGPUSkin.cpp
        // asserts as soon as a component evaluates its curves.
        // CommitMeshDescription normally hashes the source model, but UE5.8
        // can retain a derived skeletal build generated before the morph
        // attributes were committed. Force a fresh derived-data key here so
        // the final render build cannot reuse a zero-batch morph cache entry.
        Mesh->InvalidateDeriveDataCacheGUID();
        Mesh->Build();
        FSkinnedAssetCompilingManager::Get().FinishCompilation({ Mesh });

        int32 FinalBuildNonEmptyMorphs = 0;
        int32 FinalBuildMorphDeltaCount = 0;
        for (UMorphTarget* MorphTarget : Mesh->GetMorphTargets())
        {
            if (!MorphTarget || !MorphTarget->GetMorphLODModels().IsValidIndex(0))
            {
                continue;
            }
            const FMorphTargetLODModel& MorphLODModel = MorphTarget->GetMorphLODModels()[0];
            if (!MorphLODModel.Vertices.IsEmpty())
            {
                ++FinalBuildNonEmptyMorphs;
                FinalBuildMorphDeltaCount += MorphLODModel.Vertices.Num();
            }
        }
        UE_LOG(LogMMD2Unreal, Display,
            TEXT("[MorphDiag] UE5.8 final build CPU morphs: objects=%d nonEmpty=%d deltas=%d"),
            Mesh->GetMorphTargets().Num(), FinalBuildNonEmptyMorphs, FinalBuildMorphDeltaCount);

        // UE5.8's final Build may correctly generate the render-side morph
        // buffers but leave the mesh-owned MorphTargets array empty.  The
        // runtime sizes DynamicData->MorphTargetWeights from that array, so
        // an apparently imported asset still fails in SkeletalRenderGPUSkin
        // when its curves are evaluated.  Reattach the exact objects created
        // by Build in the same order as the committed MorphTarget attributes.
        // SetMorphTargets does not invalidate render data; do not call
        // RegisterMorphTarget here because its default path would start a
        // second rebuild and can reproduce the UE5.8 list/buffer split.
        TArray<UMorphTarget*> FinalMorphTargets;
        FinalMorphTargets.Reserve(PreparedMorphNames.Num());
        for (const FName MorphName : PreparedMorphNames)
        {
            UMorphTarget* MorphTarget = FindObject<UMorphTarget>(Mesh, *MorphName.ToString());
            if (!MorphTarget)
            {
                OutWarnings.Add(FString::Printf(
                    TEXT("UE5.8 final morph build did not create MorphTarget '%s'"),
                    *MorphName.ToString()));
                continue;
            }
            FinalMorphTargets.Add(MorphTarget);
        }
        Mesh->SetMorphTargets(FinalMorphTargets);

        // The engine build owns the GPU-side compressed buffers, but its
        // UE5.8 path can leave the editor MorphTarget LOD models empty after
        // that build completes. Reapply the already-normalized PMX deltas to
        // those same objects without invalidating/rebuilding render data.
        const int32 ReappliedMorphCount = ApplyManualPmxMorphTargets(
            *Mesh, Model, Converter, PreparedMorphs, false, OutWarnings);
        UE_LOG(LogMMD2Unreal, Display,
            TEXT("[MorphDiag] UE5.8 CPU morph restore: reapplied=%d objects=%d"),
            FMath::Max(ReappliedMorphCount, 0), Mesh->GetMorphTargets().Num());
        // InitMorphTargets(true) only refreshes the UObject lookup map.  The
        // final UE5.8 Build may already have initialized a zero-batch
        // MorphTargetVertexInfoBuffers resource. Rebuild that resource
        // directly from the restored LOD0 targets without entering another
        // PostEditChange/Build cycle, which would discard those targets again.
        Mesh->InitMorphTargets(true);
        Mesh->ReleaseResources();
        FlushRenderingCommands();
        if (FSkeletalMeshRenderData* RenderData = Mesh->GetResourceForRendering();
            RenderData && RenderData->LODRenderData.IsValidIndex(0))
        {
            FSkeletalMeshLODRenderData& RenderLOD = RenderData->LODRenderData[0];
            TArray<const FMorphTargetLODModel*> MorphTargetLODs;
            MorphTargetLODs.Reserve(Mesh->GetMorphTargets().Num());
            for (UMorphTarget* MorphTarget : Mesh->GetMorphTargets())
            {
                MorphTargetLODs.Add(
                    MorphTarget && MorphTarget->GetMorphLODModels().IsValidIndex(0)
                        ? &MorphTarget->GetMorphLODModels()[0] : nullptr);
            }
            const FSkeletalMeshLODInfo* RenderLODInfo = Mesh->GetLODInfo(0);
            RenderLOD.MorphTargetVertexInfoBuffers.InitMorphResourcesStreaming(
                GMaxRHIShaderPlatform,
                RenderLOD.RenderSections,
                MorphTargetLODs,
                RenderLOD.StaticVertexBuffers.StaticMeshVertexBuffer.GetNumVertices(),
                RenderLODInfo ? RenderLODInfo->MorphTargetPositionErrorTolerance : 0.01f);
            Mesh->InitResources();
        }

        int32 RenderMorphCount = 0;
        uint32 RenderTotalBatches = 0;
        uint32 RenderNonEmptyMorphs = 0;
        FVector4f RenderFirstMaximum(0.0f, 0.0f, 0.0f, 0.0f);
        if (const FSkeletalMeshRenderData* RenderData = Mesh->GetResourceForRendering();
            RenderData && RenderData->LODRenderData.IsValidIndex(0))
        {
            const FMorphTargetVertexInfoBuffers& MorphBuffers =
                RenderData->LODRenderData[0].MorphTargetVertexInfoBuffers;
            RenderMorphCount = MorphBuffers.GetNumMorphs();
            RenderTotalBatches = MorphBuffers.GetNumBatches();
            for (uint32 MorphIndex = 0; MorphIndex < static_cast<uint32>(MorphBuffers.GetNumMorphs()); ++MorphIndex)
            {
                if (MorphBuffers.GetNumBatches(MorphIndex) > 0) ++RenderNonEmptyMorphs;
            }
            if (RenderMorphCount > 0)
            {
                RenderFirstMaximum = MorphBuffers.GetMaximumMorphScale(0);
            }
        }
        UE_LOG(LogMMD2Unreal, Display,
            TEXT("[MorphDiag] UE5.8 render sync: objectMorphs=%d renderMorphs=%d totalBatches=%u nonEmptyMorphs=%u firstMax=(%.6f,%.6f,%.6f,%.6f)"),
            Mesh->GetMorphTargets().Num(), RenderMorphCount, RenderTotalBatches, RenderNonEmptyMorphs,
            RenderFirstMaximum.X, RenderFirstMaximum.Y, RenderFirstMaximum.Z, RenderFirstMaximum.W);
    }

#endif

    ImportProgress.EnterProgressFrame(
        0.5f,
        MMDLoc::Text(TEXT("PmxImportFinalize")));
    // Skeleton curve metadata uses the same prepared UE-safe names as the
    // MeshDescription, ImportedData and MorphTarget objects.
    if (USkeleton* SkeletonOwner = Mesh->GetSkeleton())
    {
        TArray<FName> ExistingCurveNames;
        SkeletonOwner->GetCurveMetaDataNames(ExistingCurveNames);
        TSet<FName> CurrentMorphNames;
        for (const UMorphTarget* Morph : Mesh->GetMorphTargets())
            if (Morph && Morph->HasValidData()) CurrentMorphNames.Add(Morph->GetFName());
        for (const FName CurveName : ExistingCurveNames)
        {
            if (const FCurveMetaData* Metadata = SkeletonOwner->GetCurveMetaData(CurveName);
                Metadata && Metadata->Type.bMorphtarget && !CurrentMorphNames.Contains(CurveName))
            {
                SkeletonOwner->RemoveCurveMetaData(CurveName);
            }
        }
        for (const FName MorphName : CurrentMorphNames)
        {
            const FCurveMetaData* Metadata = SkeletonOwner->GetCurveMetaData(MorphName);
            if (!Metadata || !Metadata->Type.bMorphtarget)
                SkeletonOwner->AccumulateCurveMetaData(MorphName, false, true);
        }
    }
    UE_LOG(LogMMD2Unreal, Display,
        TEXT("[MorphDiag] Import end: mesh '%s' preparedMorphs=%d reports %d morph targets (%d valid) explicitMaterialization=%d"),
        *MeshName, PreparedMorphNames.Num(), Mesh->GetMorphTargets().Num(), CountValidMorphTargets(*Mesh),
        bMorphTargetsActive ? 1 : 0);
    {
        // Decisive probe: verify the lookup path works on the exact object the
        // factory will return, using names straight from the live array.
        const TArray<TObjectPtr<UMorphTarget>>& RegisteredList = Mesh->GetMorphTargets();
        int32 ProbeFailures = 0;
        int32 ProbedCount = 0;
        for (int32 ProbeIndex = 0; ProbeIndex < RegisteredList.Num() && ProbedCount < 5; ++ProbeIndex)
        {
            const UMorphTarget* ProbeTarget = RegisteredList[ProbeIndex];
            if (!ProbeTarget || !ProbeTarget->HasValidData()) continue;
            ++ProbedCount;
            const bool bFound = Mesh->FindMorphTarget(ProbeTarget->GetFName()) != nullptr;
            if (!bFound) ++ProbeFailures;
            UE_LOG(LogMMD2Unreal, Display,
                TEXT("[MorphDiag] Probe[%d] name='%s' valid=%d findable=%d"),
                ProbeIndex, *ProbeTarget->GetFName().ToString(),
                ProbeTarget->HasValidData() ? 1 : 0, bFound ? 1 : 0);
        }
        UE_LOG(LogMMD2Unreal, Display,
            TEXT("[MorphDiag] Lookup probe done: probed=%d failures=%d indexMapEntries=%d"),
            ProbedCount, ProbeFailures, Mesh->GetMorphTargetIndexMap().Num());
    }
    Mesh->MarkPackageDirty();
    SkeletonAsset->MarkPackageDirty();
    FAssetRegistryModule::AssetCreated(SkeletonAsset);
    UpdateModelNotes(*Mesh, Model, OutWarnings);

    // Do not sleep or manually pump the slow-task UI here. The factory is still
    // running inside the Content Browser import callback, and forcing Slate to
    // paint while SAssetView is applying the newly imported assets can change
    // child visibility during Paint. The asynchronous finalize coordinator owns
    // the remaining user-visible progress after this function returns.
    return Mesh;
}
