#include "Semantic/MMDBodyDisplacementBones.h"

#include "Semantic/MMDBoneSemanticRegistry.h"

namespace MMD
{
namespace
{
bool IsSpineSemantic(EMMDBoneSemantic Semantic)
{
    return Semantic == EMMDBoneSemantic::Spine ||
        Semantic == EMMDBoneSemantic::Chest ||
        Semantic == EMMDBoneSemantic::UpperChest;
}

void ResolveSemantics(const MMD::FMMDBodyDisplacementBone& Bone, FMMDBoneSemanticMapping& OutMapping)
{
    // PMX Japanese name is the asset identity; English and asset names are fallbacks.
    OutMapping = FMMDBoneSemanticRegistry::ResolveJapaneseName(Bone.SourceNameJP);
    if (!OutMapping.IsKnown())
    {
        OutMapping = FMMDBoneSemanticRegistry::ResolveEnglishName(Bone.SourceNameEN);
    }
    if (!OutMapping.IsKnown())
    {
        OutMapping = FMMDBoneSemanticRegistry::ResolveJapaneseName(Bone.AssetName.ToString());
    }
}
}

void FMMDBodyDisplacementBones::Collect(
    TConstArrayView<FMMDBodyDisplacementBone> Bones, TArray<FName>& OutAssetNames)
{
    OutAssetNames.Reset();
    if (Bones.IsEmpty()) return;

    TMap<FName, int32> IndexByAssetName;
    IndexByAssetName.Reserve(Bones.Num());
    TArray<FMMDBoneSemanticMapping> Mappings;
    Mappings.SetNum(Bones.Num());
    for (int32 Index = 0; Index < Bones.Num(); ++Index)
    {
        IndexByAssetName.Add(Bones[Index].AssetName, Index);
        ResolveSemantics(Bones[Index], Mappings[Index]);
    }

    // Mark every ancestor of a spine bone. A Pelvis bone that is not on such a
    // path (for example `下半身`) only owns the leg branch and cannot move the
    // whole character.
    TArray<bool> bContainsSpine;
    bContainsSpine.Init(false, Bones.Num());
    for (int32 Index = 0; Index < Bones.Num(); ++Index)
    {
        if (!IsSpineSemantic(Mappings[Index].Semantic.Semantic)) continue;
        const int32* ParentIndex = IndexByAssetName.Find(Bones[Index].ParentAssetName);
        int32 Cursor = ParentIndex ? *ParentIndex : INDEX_NONE;
        int32 Guard = 0;
        while (Cursor != INDEX_NONE && Guard++ <= Bones.Num())
        {
            if (bContainsSpine[Cursor]) break;
            bContainsSpine[Cursor] = true;
            const int32* NextParentIndex =
                IndexByAssetName.Find(Bones[Cursor].ParentAssetName);
            Cursor = NextParentIndex ? *NextParentIndex : INDEX_NONE;
        }
    }

    for (int32 Index = 0; Index < Bones.Num(); ++Index)
    {
        const FMMDBoneSemanticInfo& Semantic = Mappings[Index].Semantic;
        if (Semantic.Side != EMMDSide::Center) continue;
        switch (Semantic.Semantic)
        {
        case EMMDBoneSemantic::Root:
            OutAssetNames.Add(Bones[Index].AssetName);
            break;
        case EMMDBoneSemantic::Center:
        case EMMDBoneSemantic::Groove:
            if (Semantic.Role == EMMDBoneRole::Deform)
            {
                OutAssetNames.Add(Bones[Index].AssetName);
            }
            break;
        case EMMDBoneSemantic::Pelvis:
            if (Semantic.Role == EMMDBoneRole::Deform && bContainsSpine[Index])
            {
                OutAssetNames.Add(Bones[Index].AssetName);
            }
            break;
        default:
            break;
        }
    }
}
}
