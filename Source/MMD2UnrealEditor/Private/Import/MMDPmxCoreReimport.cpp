#include "Import/MMDPmxCoreReimport.h"
#include "Import/MMDPmxAssetImporter.h"

#include "Animation/AnimInstance.h"
#include "Animation/MorphTarget.h"
#include "Animation/Skeleton.h"
#include "Engine/SkeletalMesh.h"
#include "Evaluation/MMDNormalizedSkeleton.h"
#include "Import/MMDImportData.h"
#include "Import/MMDImportNames.h"
#include "Import/MMDImportOptions.h"
#include "Import/MMDPmxPostProcessRepair.h"
#include "Import/MMDPmxFactory.h"
#include "Import/MMDPmxSdefBuilder.h"
#include "Math/MMDCoordinateConverter.h"
#include "MMD2UnrealCoreModule.h"
#include "Misc/ScopeExit.h"
#include "Misc/SecureHash.h"
#include "PMX/MMDPmxParser.h"
#include "PMX/MMDPmxSdefRuntime.h"
#include "ReferenceSkeleton.h"
#include "Rendering/MorphTargetVertexInfoBuffers.h"
#include "Rendering/SkeletalMeshLODModel.h"
#include "Rendering/SkeletalMeshLODRenderData.h"
#include "Rendering/SkeletalMeshModel.h"
#include "Rendering/SkeletalMeshRenderData.h"
#include "RenderingThread.h"
#include "SceneUtils.h"
#include "SkinnedAssetCompiler.h"
#include "UObject/StrongObjectPtr.h"
#include "UObject/UObjectGlobals.h"

namespace
{
using namespace MMD;

struct FMMDPreparedMorph
{
    int32 SourceIndex = INDEX_NONE;
    FString SourceNameJP;
    FName AssetName = NAME_None;
    TMap<int32, FVector3f> VertexOffsets;
};

using FMMDPreparedMorphs = TArray<FMMDPreparedMorph>;

struct FMMDCoreSkeletonPlan
{
    FReferenceSkeleton SourceReference;
    int32 AddedBoneCount = 0;
    bool bReferencePoseChanged = false;

    bool NeedsCanonicalSkeletonWrite() const
    {
        return AddedBoneCount > 0 || bReferencePoseChanged;
    }
};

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
            if (!Model.Vertices.IsValidIndex(Offset.VertexIndex))
            {
                continue;
            }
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
    return AccumulateVertexMorphOffsets(
        Model, MorphIndex, 1.0f, OutOffsets, ActiveMorphs, Warnings) &&
        !OutOffsets.IsEmpty();
}

bool HasRenderableVertexMorphOffsets(const TMap<int32, FVector3f>& MorphOffsets,
    const TArray<bool>& ReferencedVertices, float PositionScale)
{
    for (const TPair<int32, FVector3f>& Offset : MorphOffsets)
    {
        if (ReferencedVertices.IsValidIndex(Offset.Key) &&
            ReferencedVertices[Offset.Key] &&
            !(Offset.Value * PositionScale).IsNearlyZero())
        {
            return true;
        }
    }
    return false;
}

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
        if (!BuildFlattenedVertexMorph(Model, MorphIndex, Prepared.VertexOffsets, Warnings) ||
            !HasRenderableVertexMorphOffsets(
                Prepared.VertexOffsets, ReferencedVertices, PositionScale))
        {
            continue;
        }

        Prepared.SourceIndex = MorphIndex;
        Prepared.SourceNameJP = SourceMorph.NameJP;
        Prepared.AssetName = ExpressionName;
        OutMorphs.Add(MoveTemp(Prepared));
    }
}

FName GetParentBoneName(const FReferenceSkeleton& Skeleton, int32 BoneIndex)
{
    if (BoneIndex == INDEX_NONE)
    {
        return NAME_None;
    }
    const int32 ParentIndex = Skeleton.GetParentIndex(BoneIndex);
    return ParentIndex != INDEX_NONE ? Skeleton.GetBoneName(ParentIndex) : NAME_None;
}

bool BuildCoreSkeletonPlan(
    const USkeletalMesh& Mesh,
    const FMMDNormalizedSkeleton& NormalizedSkeleton,
    const FMMDCoordinateConverter& Converter,
    FMMDCoreSkeletonPlan& OutPlan,
    FString& OutReason)
{
    const USkeleton* CanonicalSkeleton = Mesh.GetSkeleton();
    if (!CanonicalSkeleton)
    {
        OutReason = TEXT("the existing Skeletal Mesh has no canonical Skeleton");
        return false;
    }

    OutPlan = FMMDCoreSkeletonPlan();
    {
        FReferenceSkeletonModifier Modifier(OutPlan.SourceReference, CanonicalSkeleton);
        const double Scale = Converter.GetSettings().CentimetersPerMmdUnit;
        for (const FMMDNormalizedBone& Bone : NormalizedSkeleton.Bones)
        {
            const FTransform LocalTransform(
                FQuat::Identity,
                Converter.ToUnrealDirection(Bone.RefLocalTranslation) * Scale,
                FVector::OneVector);
            Modifier.Add(
                FMeshBoneInfo(Bone.AssetName, Bone.SourceNameJP, Bone.ParentIndex),
                LocalTransform);
        }
    }

    const FReferenceSkeleton& Existing = CanonicalSkeleton->GetReferenceSkeleton();
    const TArray<FTransform>& ExistingPose = Existing.GetRefBonePose();
    const TArray<FTransform>& SourcePose = OutPlan.SourceReference.GetRefBonePose();
    constexpr float TransformTolerance = 0.001f;
    int32 MatchedExistingBones = 0;

    for (int32 ExistingIndex = 0; ExistingIndex < Existing.GetNum(); ++ExistingIndex)
    {
        const FName BoneName = Existing.GetBoneName(ExistingIndex);
        const int32 SourceIndex = OutPlan.SourceReference.FindBoneIndex(BoneName);
        if (SourceIndex == INDEX_NONE)
        {
            OutReason = FString::Printf(
                TEXT("existing Skeleton bone '%s' was removed or renamed"),
                *BoneName.ToString());
            return false;
        }

        const FName ExistingParent = GetParentBoneName(Existing, ExistingIndex);
        const FName SourceParent = GetParentBoneName(OutPlan.SourceReference, SourceIndex);
        if (ExistingParent != SourceParent)
        {
            OutReason = FString::Printf(
                TEXT("existing Skeleton bone '%s' changed parent from '%s' to '%s'"),
                *BoneName.ToString(),
                *ExistingParent.ToString(),
                *SourceParent.ToString());
            return false;
        }

        if (!ExistingPose.IsValidIndex(ExistingIndex) ||
            !SourcePose.IsValidIndex(SourceIndex))
        {
            OutReason = FString::Printf(
                TEXT("reference pose data is missing for existing Skeleton bone '%s'"),
                *BoneName.ToString());
            return false;
        }
        if (!ExistingPose[ExistingIndex].Equals(
            SourcePose[SourceIndex], TransformTolerance))
        {
            OutPlan.bReferencePoseChanged = true;
        }
        ++MatchedExistingBones;
    }

    OutPlan.AddedBoneCount =
        FMath::Max(OutPlan.SourceReference.GetNum() - MatchedExistingBones, 0);
    return true;
}

bool ValidateMorphSchema(const USkeletalMesh& Mesh, const FMMDPmxModel& Model,
    bool bImportMorphTargets, FString& OutReason)
{
    const UMMDPmxImportData* ImportData =
        Cast<UMMDPmxImportData>(Mesh.GetAssetImportData());
    if (!ImportData)
    {
        OutReason = TEXT("the existing mesh has no MMD PMX import metadata");
        return false;
    }

    if (!bImportMorphTargets)
    {
        TSet<FName> NativeOwnedMorphs;
        if (const UMMDPmxSdefRuntimeData* RuntimeData =
            Cast<UMMDPmxSdefRuntimeData>(
                const_cast<USkeletalMesh&>(Mesh)
                    .GetAssetUserDataOfClass(
                        UMMDPmxSdefRuntimeData::StaticClass())))
        {
            for (const FName Name : RuntimeData->OwnedMorphs)
            {
                NativeOwnedMorphs.Add(Name);
            }
        }

        for (const UMorphTarget* MorphTarget : Mesh.GetMorphTargets())
        {
            if (MorphTarget &&
                !NativeOwnedMorphs.Contains(MorphTarget->GetFName()))
            {
                OutReason = TEXT(
                    "Morph Target import is disabled while the existing mesh owns non-SDEF Morph Targets");
                return false;
            }
        }
        return true;
    }

    if (ImportData->Morphs.Num() != Model.Morphs.Num())
    {
        OutReason = FString::Printf(
            TEXT("morph schema count changed (source=%d existing=%d)"),
            Model.Morphs.Num(), ImportData->Morphs.Num());
        return false;
    }

    TSet<FName> UsedNames;
    for (int32 MorphIndex = 0; MorphIndex < Model.Morphs.Num(); ++MorphIndex)
    {
        const FMMDPmxMorph& Source = Model.Morphs[MorphIndex];
        const FMMDImportedMorph& Existing = ImportData->Morphs[MorphIndex];
        const FName ExpectedName = MMDImportNames::MakeUniqueMorphAssetName(
            Source.NameJP, MorphIndex, UsedNames);
        if (Existing.AssetName != ExpectedName ||
            Existing.SourceType != static_cast<uint8>(Source.Type))
        {
            OutReason = FString::Printf(
                TEXT("morph schema changed at index %d ('%s')"),
                MorphIndex, *Source.NameJP);
            return false;
        }
    }
    return true;
}

bool ValidatePreservedMaterialSlots(const USkeletalMesh& Mesh,
    const FMMDPmxModel& Model, FString& OutReason)
{
    const int32 RequiredSlotCount = FMath::Max(Model.Materials.Num(), 1);
    if (Mesh.GetMaterials().Num() < RequiredSlotCount)
    {
        OutReason = FString::Printf(
            TEXT("source requires %d material slots but the preserved mesh has only %d"),
            RequiredSlotCount, Mesh.GetMaterials().Num());
        return false;
    }
    return true;
}

bool BuildDirectLod(const FMMDPmxModel& Model,
    const FMMDNormalizedSkeleton& Skeleton,
    const FMMDCoordinateConverter& Converter,
    const FReferenceSkeleton& ReferenceSkeleton,
    TUniquePtr<FSkeletalMeshLODModel>& OutLod,
    TArray<TArray<int32>>& OutPmxToFinalVertices,
    FBox& OutBounds,
    TArray<FString>& Warnings)
{
    if (Model.Vertices.IsEmpty() || Model.Indices.Num() < 3)
    {
        return false;
    }

    TUniquePtr<FSkeletalMeshLODModel> LODModel = MakeUnique<FSkeletalMeshLODModel>();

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
        // QDEF is imported through the native BDEF4 four-bone linear path.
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
            const int32 CorrectedWeight = static_cast<int32>(SoftVertex.InfluenceWeights[0]) +
                (MaxQuantizedWeight - QuantizedWeightSum);
            SoftVertex.InfluenceWeights[0] = static_cast<uint16>(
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
        if (Source.WeightType == EPmxWeightType::Sdef)
        {
            ++SdefCount;
        }
        if (Source.WeightType == EPmxWeightType::Qdef)
        {
            ++QdefCount;
        }
        return LocalVertexIndex;
    };

    auto AddTriangle = [&](FSectionBuild& Section, const int32 A, const int32 B, const int32 C)
    {
        if (!Model.Vertices.IsValidIndex(A) ||
            !Model.Vertices.IsValidIndex(B) ||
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
            AddTriangle(
                Section,
                Model.Indices[IndexCursor],
                Model.Indices[IndexCursor + 1],
                Model.Indices[IndexCursor + 2]);
            IndexCursor += 3;
        }
        IndexCursor = MaterialEnd;
    }
    while (IndexCursor + 2 < Model.Indices.Num())
    {
        AddTriangle(
            SectionBuilds[0],
            Model.Indices[IndexCursor],
            Model.Indices[IndexCursor + 1],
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
            if (Normal.IsNearlyZero())
            {
                Normal = FVector3f::UpVector;
            }
            Normal.Normalize();
            FVector3f Tangent = SectionBuild.TangentAccum[VertexIndex] -
                Normal * FVector3f::DotProduct(
                    Normal, SectionBuild.TangentAccum[VertexIndex]);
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
            LocalVertexIndex < SectionBuild.LocalSourcePmx.Num();
            ++LocalVertexIndex)
        {
            const int32 PmxIndex = SectionBuild.LocalSourcePmx[LocalVertexIndex];
            const int32 FinalVertexIndex = RunningVertex + LocalVertexIndex;
            OutPmxToFinalVertices[PmxIndex].Add(FinalVertexIndex);
            LODModel->MeshToImportVertexMap.Add(PmxIndex);
            LODModel->GetRawPointIndices().Add(static_cast<uint32>(PmxIndex));
        }
        for (const uint32 LocalIndex : SectionBuild.LocalIndices)
        {
            GlobalIndices.Add(static_cast<uint32>(RunningVertex) + LocalIndex);
        }

        RunningVertex += Section.NumVertices;
        RunningIndex += SectionBuild.LocalIndices.Num();
        LODModel->Sections.Add(MoveTemp(Section));
        ++UsedSectionCount;
    }

    if (LODModel->Sections.IsEmpty())
    {
        return false;
    }

    LODModel->NumVertices = RunningVertex;
    LODModel->NumTexCoords = 1;
    LODModel->IndexBuffer = MoveTemp(GlobalIndices);
    LODModel->MaxImportVertex = Model.Vertices.Num() - 1;
    LODModel->RequiredBones.Reset(Skeleton.Bones.Num());
    for (int32 BoneIndex = 0; BoneIndex < Skeleton.Bones.Num(); ++BoneIndex)
    {
        LODModel->RequiredBones.Add(static_cast<FBoneIndexType>(BoneIndex));
    }

    for (const int32 ActiveBoneIndex : ActiveBoneIndices.Array())
    {
        int32 ParentIndex = ReferenceSkeleton.GetParentIndex(ActiveBoneIndex);
        while (ParentIndex != INDEX_NONE)
        {
            ActiveBoneIndices.Add(ParentIndex);
            ParentIndex = ReferenceSkeleton.GetParentIndex(ParentIndex);
        }
    }
    TArray<int32> SortedActiveBones = ActiveBoneIndices.Array();
    SortedActiveBones.Sort();
    for (const int32 BoneIndex : SortedActiveBones)
    {
        LODModel->ActiveBoneIndices.Add(static_cast<FBoneIndexType>(BoneIndex));
    }

    const int32 UnreferencedVertexCount =
        Model.Vertices.Num() - ReferencedPmxVertices.Num();
    if (UnreferencedVertexCount > 0)
    {
        Warnings.Add(FString::Printf(
            TEXT("Dropped %d unreferenced PMX vertices before direct LOD build"),
            UnreferencedVertexCount));
    }
    if (InvalidTriangleCount > 0)
    {
        Warnings.Add(FString::Printf(
            TEXT("Skipped %d PMX triangles with invalid indices"), InvalidTriangleCount));
    }
    if (DegenerateTriangleCount > 0)
    {
        Warnings.Add(FString::Printf(
            TEXT("Skipped %d degenerate PMX triangles"), DegenerateTriangleCount));
    }
    if (SdefCount > 0)
    {
        Warnings.Add(FString::Printf(
            TEXT("%d SDEF render corners retain source parameters for native corrective generation"),
            SdefCount));
    }
    if (QdefCount > 0)
    {
        Warnings.Add(FString::Printf(
            TEXT("%d QDEF render corners use BDEF4 linear skinning approximation; twisting and bending may lose volume compared with MMD"),
            QdefCount));
    }
    if (RepairedWeights > 0)
    {
        Warnings.Add(FString::Printf(
            TEXT("Repaired empty/invalid weights on %d rendered corners"),
            RepairedWeights));
    }

    OutBounds = bHasBounds
        ? FBox(FVector(BoundsMin), FVector(BoundsMax))
        : FBox(FVector(-1.0), FVector(1.0));
    OutLod = MoveTemp(LODModel);
    return true;
}

void FillImportData(UMMDPmxImportData& ImportData,
    const FString& Filename,
    const FMMDPmxModel& Model,
    const FMMDNormalizedSkeleton& Skeleton,
    double Scale,
    bool bImportMorphTargets)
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
    if (!bImportMorphTargets)
    {
        return;
    }

    TSet<FName> UsedNames;
    for (int32 Index = 0; Index < Model.Morphs.Num(); ++Index)
    {
        const FMMDPmxMorph& Source = Model.Morphs[Index];
        FMMDImportedMorph& Target = ImportData.Morphs.AddDefaulted_GetRef();
        Target.SourceNameJP = Source.NameJP;
        Target.AssetName = MMDImportNames::MakeUniqueMorphAssetName(
            Source.NameJP, Index, UsedNames);
        Target.SourceType = static_cast<uint8>(Source.Type);
        Target.Panel = Source.Panel;
    }
}

int32 MaterializeMorphTargets(USkeletalMesh& Mesh,
    const FMMDPmxModel& Model,
    const FMMDCoordinateConverter& Converter,
    const FMMDPreparedMorphs& PreparedMorphs,
    const TArray<TArray<int32>>& PmxToRenderVertices,
    TArray<FString>& Warnings)
{
    if (PmxToRenderVertices.Num() != Model.Vertices.Num())
    {
        Warnings.Add(TEXT(
            "PMX morph targets were skipped because the direct LOD vertex map is incomplete"));
        return INDEX_NONE;
    }

    FSkeletalMeshModel* ImportedModel = Mesh.GetImportedModel();
    if (!ImportedModel || !ImportedModel->LODModels.IsValidIndex(0))
    {
        Warnings.Add(TEXT(
            "PMX morph targets were skipped because the direct LOD0 is unavailable"));
        return INDEX_NONE;
    }
    FSkeletalMeshLODModel& LODModel = ImportedModel->LODModels[0];

    const float Scale = static_cast<float>(Converter.GetSettings().CentimetersPerMmdUnit);
    TArray<UMorphTarget*> ValidMorphTargets;
    ValidMorphTargets.Reserve(PreparedMorphs.Num());

    for (const FMMDPreparedMorph& PreparedMorph : PreparedMorphs)
    {
        TArray<FMorphTargetDelta> Deltas;
        for (const TPair<int32, FVector3f>& Offset : PreparedMorph.VertexOffsets)
        {
            if (!PmxToRenderVertices.IsValidIndex(Offset.Key))
            {
                continue;
            }
            const FVector3f PositionDelta(
                Converter.ToUnrealDirection(Offset.Value) * Scale);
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
                TEXT("PMX morph '%s' has no rendered LOD0 vertices"),
                *PreparedMorph.SourceNameJP));
            continue;
        }
        Deltas.Sort([](const FMorphTargetDelta& A, const FMorphTargetDelta& B)
        {
            return A.SourceIdx < B.SourceIdx;
        });

        UMorphTarget* MorphTarget = FindObject<UMorphTarget>(
            &Mesh, *PreparedMorph.AssetName.ToString());
        if (!MorphTarget)
        {
            MorphTarget = NewObject<UMorphTarget>(&Mesh, PreparedMorph.AssetName);
        }
        if (!MorphTarget)
        {
            continue;
        }

        MorphTarget->BaseSkelMesh = &Mesh;
        MorphTarget->PopulateDeltas(
            Deltas, 0, LODModel.Sections, false, false, 0.0f);
        if (!MorphTarget->HasDataForLOD(0) || !MorphTarget->HasValidData())
        {
            Warnings.Add(FString::Printf(
                TEXT("PMX morph '%s' could not materialize valid LOD0 data"),
                *PreparedMorph.SourceNameJP));
            continue;
        }
        MorphTarget->MarkPackageDirty();
        ValidMorphTargets.Add(MorphTarget);
    }

    // All targets already own this mesh. Publish the list and lookup together;
    // UnregisterAllMorphTarget would start an implicit PostEditChange build.
    Mesh.SetMorphTargets(ValidMorphTargets);
    Mesh.InitMorphTargets();
    Mesh.MarkPackageDirty();
    return ValidMorphTargets.Num();
}

bool InitializeMorphRenderData(USkeletalMesh& Mesh, TArray<FString>& Warnings)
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
        MorphLODModels.Add(
            MorphTarget && MorphTarget->GetMorphLODModels().IsValidIndex(0)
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

    if (RenderLOD.MorphTargetVertexInfoBuffers.GetNumMorphs() !=
        Mesh.GetMorphTargets().Num())
    {
        Warnings.Add(FString::Printf(
            TEXT("PMX direct morph GPU count mismatch: objects=%d gpu=%d"),
            Mesh.GetMorphTargets().Num(),
            RenderLOD.MorphTargetVertexInfoBuffers.GetNumMorphs()));
        return false;
    }
    return true;
}

}

USkeletalMesh* FMMDPmxCoreReimport::Reimport(
    const FString& Filename,
    USkeletalMesh& Mesh,
    const UMMDPmxImportOptions& Options,
    FText& OutError,
    TArray<FString>& OutWarnings,
    FString* OutSkeletonCompatibilityReason)
{
    if (OutSkeletonCompatibilityReason)
    {
        OutSkeletonCompatibilityReason->Reset();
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

    const bool bHasSdef = Model.Vertices.ContainsByPredicate(
        [](const FMMDPmxVertex& Vertex)
        {
            return Vertex.WeightType == EPmxWeightType::Sdef;
        });
    FMMDNormalizedSkeleton NormalizedSkeleton;
    FMMDParseResult SkeletonResult =
        FMMDNormalizedSkeleton::Build(Model, NormalizedSkeleton);
    OutWarnings.Append(SkeletonResult.Warnings);
    if (!SkeletonResult.bSuccess)
    {
        OutError = FText::FromString(SkeletonResult.Error);
        return nullptr;
    }

    const FMMDCoordinateConverter Converter;
    FString BoundaryReason;
    FMMDCoreSkeletonPlan SkeletonPlan;
    if (!BuildCoreSkeletonPlan(
        Mesh, NormalizedSkeleton, Converter, SkeletonPlan, BoundaryReason))
    {
        if (OutSkeletonCompatibilityReason)
        {
            *OutSkeletonCompatibilityReason = BoundaryReason;
        }
        OutError = FText::FromString(FString::Printf(
            TEXT("Core Reimport refused a destructive Skeleton migration before writing assets: %s. Removing, renaming or reparenting existing bones requires an explicit migration workflow."),
            *BoundaryReason));
        return nullptr;
    }
    if (!ValidateMorphSchema(
        Mesh, Model, Options.bImportMorphTargets, BoundaryReason))
    {
        OutError = FText::FromString(FString::Printf(
            TEXT("Selective core Reimport was aborted before mutating the Skeletal Mesh because the morph schema changed: %s. This prevents the preserved Skeleton and animation assets from receiving stale curve metadata."),
            *BoundaryReason));
        return nullptr;
    }
    if (!ValidatePreservedMaterialSlots(Mesh, Model, BoundaryReason))
    {
        OutError = FText::FromString(FString::Printf(
            TEXT("Selective core Reimport was aborted before mutating the Skeletal Mesh because preserved material slots are incompatible: %s"),
            *BoundaryReason));
        return nullptr;
    }

    FSkeletalMeshModel* ImportedModel = Mesh.GetImportedModel();
    UMMDPmxImportData* ImportData =
        Cast<UMMDPmxImportData>(Mesh.GetAssetImportData());
    USkeleton* CanonicalSkeleton = Mesh.GetSkeleton();
    if (!ImportedModel || !ImportData || !CanonicalSkeleton)
    {
        OutError = FText::FromString(TEXT(
            "Core Reimport requires the existing MMD Skeletal Mesh, canonical Skeleton and PMX metadata"));
        return nullptr;
    }

    const bool bHadNativeSdef =
        MMDPmxSdefBuilder::HasNativeRecipe(Mesh);
    bool bOverwritePhysicsAsset = true;
    bool bOverwritePostProcessAnimBlueprint = true;
    const bool bSelectiveReimport =
        UMMDPmxFactory::GetActiveReimportAssetSelection(
            bOverwritePhysicsAsset,
            bOverwritePostProcessAnimBlueprint);

    const double Scale = Converter.GetSettings().CentimetersPerMmdUnit;
    FMMDPreparedMorphs PreparedMorphs;
    if (Options.bImportMorphTargets)
    {
        BuildPreparedMorphs(
            Model, static_cast<float>(Scale), PreparedMorphs, OutWarnings);
    }

    TUniquePtr<FSkeletalMeshLODModel> NewLod;
    TArray<TArray<int32>> PmxToFinalVertices;
    FBox MeshBounds(ForceInit);
    if (!BuildDirectLod(
        Model,
        NormalizedSkeleton,
        Converter,
        SkeletonPlan.SourceReference,
        NewLod,
        PmxToFinalVertices,
        MeshBounds,
        OutWarnings))
    {
        OutError = FText::FromString(TEXT(
            "PMX produced no valid triangles for core Reimport"));
        return nullptr;
    }

    FMMDPreparedSdef PreparedSdef;
    if (bHasSdef)
    {
        const bool bPrepared =
            NewLod != nullptr &&
            MMDPmxSdefBuilder::Prepare(
                Model,
                NormalizedSkeleton,
                Converter,
                *NewLod,
                PmxToFinalVertices,
                PreparedSdef,
                OutWarnings);
        if (!bPrepared ||
            !MMDPmxSdefBuilder::IsCompleteCandidate(PreparedSdef))
        {
            OutError = FText::FromString(TEXT(
                "Native SDEF preflight failed before Reimport mutation. The operation was aborted."));
            return nullptr;
        }
    }

    const bool bNeedsNativeSdef = PreparedSdef.RenderSdefVertexCount > 0;
    if (bNeedsNativeSdef && !bHadNativeSdef &&
        bSelectiveReimport &&
        !bOverwritePostProcessAnimBlueprint)
    {
        OutError = FText::FromString(TEXT(
            "This mesh contains SDEF and has not yet been migrated to the native SDEF recipe. Select Post Process AnimBP overwrite once so the required SDEF driver can be installed."));
        return nullptr;
    }

    UClass* ExistingPostProcessClass = Mesh.GetPostProcessAnimBlueprint().Get();
    TStrongObjectPtr<UClass> PreservedPostProcessClass(ExistingPostProcessClass);
    FMMDPmxPostProcessRepair::SuppressNextReimportRepair(Mesh);
    if (ExistingPostProcessClass)
    {
        Mesh.SetPostProcessAnimBlueprint(TSubclassOf<UAnimInstance>());
    }
    ON_SCOPE_EXIT
    {
        TSubclassOf<UAnimInstance> RestoredClass;
        if (PreservedPostProcessClass.IsValid())
        {
            RestoredClass = TSubclassOf<UAnimInstance>(PreservedPostProcessClass.Get());
        }
        Mesh.SetPostProcessAnimBlueprint(RestoredClass);
        Mesh.MarkPackageDirty();
    };

    UE_LOG(LogMMD2Unreal, Display,
        TEXT("[ReimportBoundary] Core Mesh/Skeleton transaction started for '%s'; canonical Skeleton '%s' identity is preserved"),
        *Mesh.GetPathName(), *CanonicalSkeleton->GetPathName());

    Mesh.ReleaseResources();
    FlushRenderingCommands();
    TArray<UMorphTarget*> EmptyMorphTargets;
    Mesh.SetMorphTargets(EmptyMorphTargets);
    // The setter can finish a pending build before replacing the array. Clear
    // the corresponding lookup immediately, before any Persona mesh-change
    // callback can use an old name/index against the now-empty array.
    Mesh.InitMorphTargets();

    Mesh.Modify();
    Mesh.SetRefSkeleton(SkeletonPlan.SourceReference);
    Mesh.SetSkeleton(CanonicalSkeleton);

    if (SkeletonPlan.NeedsCanonicalSkeletonWrite())
    {
        CanonicalSkeleton->Modify();
        if (SkeletonPlan.AddedBoneCount > 0 &&
            !CanonicalSkeleton->MergeAllBonesToBoneTree(&Mesh, false))
        {
            OutError = FText::FromString(TEXT(
                "Core Reimport could not merge additive PMX bones into the existing Skeleton without replacing its asset identity"));
            return nullptr;
        }
        CanonicalSkeleton->UpdateReferencePoseFromMesh(&Mesh);
        CanonicalSkeleton->MarkPackageDirty();
        OutWarnings.Add(FString::Printf(
            TEXT("Synchronized canonical Skeleton in place: addedBones=%d referencePoseChanged=%d"),
            SkeletonPlan.AddedBoneCount,
            SkeletonPlan.bReferencePoseChanged ? 1 : 0));
    }

    ImportedModel->LODModels.Empty();
    ImportedModel->LODModels.Add(NewLod.Release());
    ImportedModel->GenerateNewGUID();
    Mesh.SetImportedBounds(FBoxSphereBounds(MeshBounds));

    FSkeletalMeshLODInfo* LODInfo = Mesh.GetLODInfo(0);
    if (!LODInfo)
    {
        LODInfo = &Mesh.AddLODInfo();
    }
    LODInfo->BuildSettings.bRecomputeNormals = false;
    LODInfo->BuildSettings.bRecomputeTangents = false;
    LODInfo->BuildSettings.MorphThresholdPosition = 0.0f;
    LODInfo->MorphTargetPositionErrorTolerance = 0.01f;

    FillImportData(
        *ImportData,
        Filename,
        Model,
        NormalizedSkeleton,
        Scale,
        Options.bImportMorphTargets);

    Mesh.CalculateInvRefMatrices();
    Mesh.PostEditChange();
    FSkinnedAssetCompilingManager::Get().FinishCompilation({ &Mesh });
    CanonicalSkeleton->RebuildLinkup(&Mesh);

    const int32 AppliedMorphCount = Options.bImportMorphTargets
        ? MaterializeMorphTargets(
            Mesh,
            Model,
            Converter,
            PreparedMorphs,
            PmxToFinalVertices,
            OutWarnings)
        : 0;
    if (AppliedMorphCount > 0)
    {
        InitializeMorphRenderData(Mesh, OutWarnings);
    }

    TArray<FName> ProtectedMorphNames;
    ProtectedMorphNames.Reserve(Mesh.GetMorphTargets().Num());
    for (const UMorphTarget* MorphTarget :
        Mesh.GetMorphTargets())
    {
        if (MorphTarget)
        {
            ProtectedMorphNames.Add(
                MorphTarget->GetFName());
        }
    }

    if (bNeedsNativeSdef)
    {
        const bool bEnableImmediately = bHadNativeSdef;
        const bool bAppliedNative =
            MMDPmxSdefBuilder::ApplyNative(
                Mesh,
                PreparedSdef,
                ImportData->SourceHash,
                ImportData->CoordinateConversionVersion,
                ProtectedMorphNames,
                OutWarnings,
                bEnableImmediately);
        if (!bAppliedNative)
        {
            MMDPmxSdefBuilder::ClearNative(
                Mesh,
                ProtectedMorphNames,
                OutWarnings);
            OutError = FText::FromString(TEXT(
                "Native SDEF application failed during Reimport. The operation is failed explicitly."));
            return nullptr;
        }
        if (!bEnableImmediately)
        {
            OutWarnings.Add(TEXT(
                "Native SDEF recipe is staged until the selected Post Process AnimBP rebuild succeeds. The recipe remains disabled until finalization."));
        }
    }
    else if (bHadNativeSdef)
    {
        MMDPmxSdefBuilder::ClearNative(
            Mesh,
            ProtectedMorphNames,
            OutWarnings);
    }

    Mesh.CalculateExtendedBounds();
    // The base build above cached an empty MorphTargets list. Reimport must
    // publish the completed PMX/SDEF models just like a fresh direct import.
    if (!Mesh.GetMorphTargets().IsEmpty())
    {
        Mesh.InvalidateDeriveDataCacheGUID();
        Mesh.Build();
        FSkinnedAssetCompilingManager::Get().FinishCompilation({ &Mesh });
        UE_LOG(LogMMD2Unreal, Display,
            TEXT("[MorphDiag] Reimport completed direct morph cache: objects=%d"),
            Mesh.GetMorphTargets().Num());
    }
    FMMDPmxAssetImporter::UpdateModelNotes(Mesh, Model, OutWarnings);
    Mesh.MarkPackageDirty();

    UE_LOG(LogMMD2Unreal, Display,
        TEXT("[ReimportBoundary] Core Mesh/Skeleton transaction finished for '%s': bones=%d addedSkeletonBones=%d refPoseChanged=%d morphs=%d renderVerts=%d; Skeleton UObject/path preserved"),
        *Mesh.GetPathName(),
        NormalizedSkeleton.Bones.Num(),
        SkeletonPlan.AddedBoneCount,
        SkeletonPlan.bReferencePoseChanged ? 1 : 0,
        Mesh.GetMorphTargets().Num(),
        ImportedModel->LODModels.IsValidIndex(0)
            ? static_cast<int32>(ImportedModel->LODModels[0].NumVertices)
            : 0);

    return &Mesh;
}
