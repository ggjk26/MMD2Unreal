#include "Model/MMDModelData.h"

#include "AssetRegistry/AssetRegistryModule.h"
#include "Engine/SkeletalMesh.h"
#include "Import/MMDImportData.h"
#include "Misc/PackageName.h"
#include "Misc/Paths.h"
#include "PMX/MMDPmxParser.h"
#include "PMX/MMDPmxTypes.h"
#include "UObject/Package.h"

namespace
{
EMMDBonePhysicsRole PhysicsRoleFromMode(uint8 PhysicsMode)
{
    switch (PhysicsMode)
    {
    case 0: return EMMDBonePhysicsRole::KinematicDriver;
    case 1: return EMMDBonePhysicsRole::Dynamic;
    case 2: return EMMDBonePhysicsRole::DynamicWithBone;
    default: return EMMDBonePhysicsRole::None;
    }
}

int32 PhysicsRoleRank(EMMDBonePhysicsRole Role)
{
    switch (Role)
    {
    case EMMDBonePhysicsRole::DynamicWithBone: return 3;
    case EMMDBonePhysicsRole::Dynamic: return 2;
    case EMMDBonePhysicsRole::KinematicDriver: return 1;
    default: return 0;
    }
}

EMMDBonePhysicsRole MergePhysicsRole(EMMDBonePhysicsRole A, EMMDBonePhysicsRole B)
{
    return PhysicsRoleRank(B) > PhysicsRoleRank(A) ? B : A;
}

FString GetModelDataPackagePath(const USkeletalMesh& Mesh)
{
    const FString BasePath = FPackageName::GetLongPackagePath(Mesh.GetOutermost()->GetName());
    return BasePath / TEXT("Rig");
}
}

const FMMDModelBoneData* UMMDModelData::FindBone(FName AssetName) const
{
    return Bones.FindByPredicate([AssetName](const FMMDModelBoneData& Bone)
    {
        return Bone.AssetName == AssetName;
    });
}

bool UMMDModelData::IsEffectivePhysicsBone(FName AssetName) const
{
    const FMMDModelBoneData* Bone = FindBone(AssetName);
    if (!Bone) return false;

    switch (Bone->PhysicsOverride)
    {
    case EMMDBonePhysicsOverride::Animation:
        return false;
    case EMMDBonePhysicsOverride::Physics:
        return true;
    default:
        return Bone->ImportedPhysicsRole == EMMDBonePhysicsRole::Dynamic ||
            Bone->ImportedPhysicsRole == EMMDBonePhysicsRole::DynamicWithBone;
    }
}

void UMMDModelData::GetEffectivePhysicsBones(TSet<FName>& OutBoneNames) const
{
    OutBoneNames.Reset();
    for (const FMMDModelBoneData& Bone : Bones)
    {
        if (IsEffectivePhysicsBone(Bone.AssetName))
        {
            OutBoneNames.Add(Bone.AssetName);
        }
    }
}

void UMMDModelData::GetUnclassifiedBones(TSet<FName>& OutBoneNames) const
{
    TSet<FName> Classified;
    for (const FMMDModelBoneGroup& Group : SourceDisplayFrames)
    {
        for (const FName BoneName : Group.BoneNames)
        {
            Classified.Add(BoneName);
        }
    }
    for (const FMMDUserBoneGroup& Group : UserBoneGroups)
    {
        for (const FName BoneName : Group.BoneNames)
        {
            Classified.Add(BoneName);
        }
    }

    OutBoneNames.Reset();
    for (const FMMDModelBoneData& Bone : Bones)
    {
        if (!Classified.Contains(Bone.AssetName))
        {
            OutBoneNames.Add(Bone.AssetName);
        }
    }
}

FString FMMDModelDataUtils::GetExpectedAssetName(const USkeletalMesh& Mesh)
{
    return TEXT("DA_MMD_") + Mesh.GetName();
}

FString FMMDModelDataUtils::GetExpectedObjectPath(const USkeletalMesh& Mesh)
{
    const FString BasePath = GetModelDataPackagePath(Mesh);
    const FString AssetName = GetExpectedAssetName(Mesh);
    return BasePath / AssetName + TEXT(".") + AssetName;
}

UMMDModelData* FMMDModelDataUtils::FindForMesh(const USkeletalMesh& Mesh)
{
    UMMDModelData* Data = LoadObject<UMMDModelData>(
        nullptr, *GetExpectedObjectPath(Mesh), nullptr, LOAD_NoWarn);
    if (!Data) return nullptr;

    USkeletalMesh* StoredMesh = Data->SkeletalMesh.LoadSynchronous();
    return StoredMesh == &Mesh ? Data : nullptr;
}

UMMDModelData* FMMDModelDataUtils::FindOrCreateForMesh(USkeletalMesh& Mesh, TArray<FString>& OutWarnings)
{
    if (UMMDModelData* Existing = FindForMesh(Mesh))
    {
        return Existing;
    }

    const UMMDPmxImportData* ImportData = Cast<UMMDPmxImportData>(Mesh.GetAssetImportData());
    if (!ImportData)
    {
        OutWarnings.Add(FString::Printf(
            TEXT("Skeletal mesh '%s' has no MMD PMX import metadata; Model Data cannot be generated."),
            *Mesh.GetName()));
        return nullptr;
    }

    const FString SourceFilename = ImportData->GetFirstFilename();
    if (SourceFilename.IsEmpty() || !FPaths::FileExists(SourceFilename))
    {
        OutWarnings.Add(FString::Printf(
            TEXT("Source PMX for '%s' is unavailable; expected '%s'."),
            *Mesh.GetName(), *SourceFilename));
        return nullptr;
    }

    return SyncFromPmxFile(Mesh, SourceFilename, OutWarnings);
}

UMMDModelData* FMMDModelDataUtils::SyncFromPmxFile(
    USkeletalMesh& Mesh, const FString& PmxFilename, TArray<FString>& OutWarnings)
{
    using namespace MMD;

    FMMDPmxModel Model;
    const FMMDParseResult ParseResult = FMMDPmxParser::ParseFile(PmxFilename, Model);
    OutWarnings.Append(ParseResult.Warnings);
    if (!ParseResult.bSuccess)
    {
        OutWarnings.Add(FString::Printf(
            TEXT("Unable to build MMD Model Data because PMX parsing failed at byte %lld: %s"),
            ParseResult.ErrorOffset, *ParseResult.Error));
        return nullptr;
    }

    const UMMDPmxImportData* ImportData = Cast<UMMDPmxImportData>(Mesh.GetAssetImportData());
    if (!ImportData)
    {
        OutWarnings.Add(TEXT("Unable to build MMD Model Data because the mesh has no UMMDPmxImportData."));
        return nullptr;
    }

    const FString BasePath = GetModelDataPackagePath(Mesh);
    const FString AssetName = GetExpectedAssetName(Mesh);
    const FString PackageName = BasePath / AssetName;
    const FString ObjectPath = PackageName + TEXT(".") + AssetName;

    UMMDModelData* Data = LoadObject<UMMDModelData>(nullptr, *ObjectPath, nullptr, LOAD_NoWarn);
    const bool bCreated = Data == nullptr;
    if (bCreated)
    {
        UPackage* Package = CreatePackage(*PackageName);
        Data = NewObject<UMMDModelData>(Package, *AssetName, RF_Public | RF_Standalone);
    }
    else
    {
        Data->Modify();
    }
    if (!Data) return nullptr;

    TMap<FName, EMMDBonePhysicsOverride> ExistingOverrides;
    for (const FMMDModelBoneData& Bone : Data->Bones)
    {
        ExistingOverrides.Add(Bone.AssetName, Bone.PhysicsOverride);
    }

    TMap<int32, EMMDBonePhysicsRole> SourcePhysicsRoles;
    for (const FMMDPmxRigidBody& Body : Model.RigidBodies)
    {
        if (!Model.Bones.IsValidIndex(Body.BoneIndex)) continue;
        const EMMDBonePhysicsRole CurrentRole = SourcePhysicsRoles.FindRef(Body.BoneIndex);
        SourcePhysicsRoles.Add(
            Body.BoneIndex, MergePhysicsRole(CurrentRole, PhysicsRoleFromMode(Body.PhysicsMode)));
    }

    Data->SkeletalMesh = &Mesh;
    Data->SourcePmxFile = FPaths::ConvertRelativePathToFull(PmxFilename);
    Data->SourceHash = ImportData->SourceHash;
    Data->ModelNameJP = ImportData->ModelNameJP.IsEmpty() ? Model.NameJP : ImportData->ModelNameJP;
    Data->CentimetersPerMmdUnit = ImportData->CentimetersPerMmdUnit;

    Data->Bones.Reset(ImportData->Bones.Num());
    TMap<int32, FName> SourceIndexToAssetName;
    for (const FMMDImportedBone& ImportedBone : ImportData->Bones)
    {
        FMMDModelBoneData& Bone = Data->Bones.AddDefaulted_GetRef();
        Bone.SourceIndex = ImportedBone.SourceIndex;
        Bone.SourceNameJP = ImportedBone.SourceNameJP;
        Bone.SourceNameEN = ImportedBone.SourceNameEN;
        Bone.AssetName = ImportedBone.AssetName;
        Bone.RefLocalTranslationMmd = ImportedBone.RefLocalTranslation;
        Bone.ImportedPhysicsRole = SourcePhysicsRoles.FindRef(ImportedBone.SourceIndex);
        Bone.PhysicsOverride = ExistingOverrides.FindRef(ImportedBone.AssetName);
        if (!ExistingOverrides.Contains(ImportedBone.AssetName))
        {
            Bone.PhysicsOverride = EMMDBonePhysicsOverride::Auto;
        }
        if (ImportedBone.SourceIndex != INDEX_NONE)
        {
            SourceIndexToAssetName.Add(ImportedBone.SourceIndex, ImportedBone.AssetName);
        }
    }

    Data->SourceDisplayFrames.Reset();
    for (const FMMDPmxDisplayFrame& SourceFrame : Model.DisplayFrames)
    {
        FMMDModelBoneGroup Group;
        Group.GroupNameJP = SourceFrame.NameJP;
        Group.GroupNameEN = SourceFrame.NameEN;
        Group.bSpecial = SourceFrame.bSpecial;

        for (const FMMDPmxDisplayElement& Element : SourceFrame.Elements)
        {
            if (Element.bMorph) continue;
            if (const FName* BoneName = SourceIndexToAssetName.Find(Element.Index))
            {
                Group.BoneNames.Add(*BoneName);
            }
        }

        if (!Group.BoneNames.IsEmpty())
        {
            Data->SourceDisplayFrames.Add(MoveTemp(Group));
        }
    }

    Data->Morphs.Reset(ImportData->Morphs.Num());
    for (const FMMDImportedMorph& ImportedMorph : ImportData->Morphs)
    {
        FMMDModelMorphData& Morph = Data->Morphs.AddDefaulted_GetRef();
        Morph.SourceNameJP = ImportedMorph.SourceNameJP;
        Morph.AssetName = ImportedMorph.AssetName;
    }

    Data->MarkPackageDirty();
    Data->GetOutermost()->MarkPackageDirty();
    if (bCreated)
    {
        FAssetRegistryModule::AssetCreated(Data);
    }

    return Data;
}
