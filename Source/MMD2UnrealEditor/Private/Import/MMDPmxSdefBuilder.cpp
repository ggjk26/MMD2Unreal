#include "Import/MMDPmxSdefBuilder.h"
#include "UObject/Package.h"

#include "Animation/MorphTarget.h"
#include "Animation/Skeleton.h"
#include "Engine/SkeletalMesh.h"
#include "Components/SkinnedMeshComponent.h"
#include "UObject/UObjectIterator.h"
#include "Evaluation/MMDNormalizedSkeleton.h"
#include "Import/MMDImportNames.h"
#include "Math/MMDCoordinateConverter.h"
#include "PMX/MMDPmxSdefRuntime.h"
#include "PMX/MMDPmxTypes.h"
#include "Rendering/MorphTargetVertexInfoBuffers.h"
#include "Rendering/SkeletalMeshLODModel.h"
#include "Rendering/SkeletalMeshLODRenderData.h"
#include "Rendering/SkeletalMeshModel.h"
#include "Rendering/SkeletalMeshRenderData.h"
#include "RenderingThread.h"
#include "ReferenceSkeleton.h"
#include "SceneUtils.h"

namespace
{
uint32 MixHash(uint32 Seed, uint32 Value)
{
    return HashCombineFast(Seed, Value);
}

void BuildLodHashes(
    const FSkeletalMeshLODModel& LOD,
    TConstArrayView<TArray<int32>> SourceToRender,
    uint32& OutTopologyHash,
    uint32& OutWeightHash)
{
    uint32 Topology = 0;
    uint32 Weights = 0;
    for (int32 SourceIndex = 0; SourceIndex < SourceToRender.Num(); ++SourceIndex)
    {
        Topology = MixHash(Topology, GetTypeHash(SourceIndex));
        for (const int32 RenderIndex : SourceToRender[SourceIndex])
        {
            Topology = MixHash(Topology, GetTypeHash(RenderIndex));
        }
        Topology = MixHash(Topology, 0x9e3779b9u);
    }

    TArray<FSoftSkinVertex> Vertices;
    LOD.GetVertices(Vertices);
    for (int32 SectionIndex = 0; SectionIndex < LOD.Sections.Num(); ++SectionIndex)
    {
        const FSkelMeshSection& Section = LOD.Sections[SectionIndex];
        Topology = MixHash(Topology, GetTypeHash(SectionIndex));
        Topology = MixHash(Topology, GetTypeHash(Section.BaseVertexIndex));
        Topology = MixHash(Topology, GetTypeHash(Section.SoftVertices.Num()));
        for (const FBoneIndexType Bone : Section.BoneMap)
        {
            Topology = MixHash(Topology, GetTypeHash(static_cast<uint32>(Bone)));
        }
    }
    for (int32 VertexIndex = 0; VertexIndex < Vertices.Num(); ++VertexIndex)
    {
        const FSoftSkinVertex& Vertex = Vertices[VertexIndex];
        Weights = MixHash(Weights, GetTypeHash(VertexIndex));
        for (int32 Slot = 0; Slot < MAX_TOTAL_INFLUENCES; ++Slot)
        {
            Weights = MixHash(
                Weights,
                GetTypeHash(static_cast<uint32>(Vertex.InfluenceBones[Slot])));
            Weights = MixHash(
                Weights,
                GetTypeHash(static_cast<uint32>(Vertex.InfluenceWeights[Slot])));
        }
    }
    OutTopologyHash = Topology;
    OutWeightHash = Weights;
}

uint32 BuildReferencePoseHash(const FReferenceSkeleton& Skeleton)
{
    uint32 Hash = 0;
    const TArray<FTransform>& Pose = Skeleton.GetRefBonePose();
    for (int32 Index = 0; Index < Skeleton.GetNum(); ++Index)
    {
        Hash = MixHash(Hash, GetTypeHash(Skeleton.GetBoneName(Index)));
        Hash = MixHash(Hash, GetTypeHash(Skeleton.GetParentIndex(Index)));
        if (!Pose.IsValidIndex(Index))
        {
            continue;
        }
        const FVector Translation = Pose[Index].GetTranslation();
        const FQuat Rotation = Pose[Index].GetRotation();
        const FVector Scale = Pose[Index].GetScale3D();
        for (const double Value : {
            Translation.X, Translation.Y, Translation.Z,
            Rotation.X, Rotation.Y, Rotation.Z, Rotation.W,
            Scale.X, Scale.Y, Scale.Z })
        {
            Hash = MixHash(Hash, GetTypeHash(static_cast<float>(Value)));
        }
    }
    return Hash;
}

bool BuildReferenceComponentPose(
    const FReferenceSkeleton& Skeleton,
    TArray<FTransform>& OutComponent)
{
    const TArray<FTransform>& LocalPose = Skeleton.GetRefBonePose();
    if (LocalPose.Num() != Skeleton.GetNum())
    {
        return false;
    }
    OutComponent.SetNum(Skeleton.GetNum());
    for (int32 Index = 0; Index < Skeleton.GetNum(); ++Index)
    {
        const int32 Parent = Skeleton.GetParentIndex(Index);
        if (Parent != INDEX_NONE &&
            (Parent < 0 || Parent >= Index))
        {
            return false;
        }
        OutComponent[Index] = Parent == INDEX_NONE
            ? LocalPose[Index]
            : LocalPose[Index] * OutComponent[Parent];
        if (OutComponent[Index].ContainsNaN())
        {
            return false;
        }
    }
    return true;
}

bool RefreshMorphRenderData(USkeletalMesh& Mesh, TArray<FString>& Warnings)
{
    FSkeletalMeshRenderData* RenderData = Mesh.GetResourceForRendering();
    if (!RenderData || !RenderData->LODRenderData.IsValidIndex(0))
    {
        Warnings.Add(TEXT("SDEF native Morph GPU refresh found no LOD0 render data."));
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

    const int32 GpuMorphs =
        RenderLOD.MorphTargetVertexInfoBuffers.GetNumMorphs();
    if (GpuMorphs != Mesh.GetMorphTargets().Num())
    {
        Warnings.Add(FString::Printf(
            TEXT("SDEF native Morph GPU count mismatch: objects=%d gpu=%d."),
            Mesh.GetMorphTargets().Num(), GpuMorphs));
        return false;
    }
    return true;
}

void CollectProtectedNames(
    TConstArrayView<FName> ProtectedMorphNames,
    TSet<FName>& Out)
{
    for (const FName Name : ProtectedMorphNames)
    {
        if (!Name.IsNone())
        {
            Out.Add(Name);
        }
    }
}

struct FPreparedNativeMorph
{
    FName Name = NAME_None;
    TArray<FMorphTargetDelta> Deltas;
};

void RefreshLiveComponents(USkeletalMesh& Mesh)
{
    for (TObjectIterator<USkinnedMeshComponent> It; It; ++It)
    {
        USkinnedMeshComponent* Component = *It;
        if (!Component ||
            Component->IsTemplate() ||
            Component->GetSkinnedAsset() != &Mesh)
        {
            continue;
        }

        Component->SetSkinnedAssetAndUpdate(&Mesh, true);
        Component->MarkRenderStateDirty();
    }
}

bool BuildRuntimeRecipe(
    USkeletalMesh& Mesh,
    const FMMDPreparedSdef& Prepared,
    UMMDPmxSdefRuntimeData& OutData,
    TArray<FString>& Warnings)
{
    const FReferenceSkeleton& Reference = Mesh.GetRefSkeleton();
    TArray<FTransform> ReferenceComponent;
    if (!BuildReferenceComponentPose(Reference, ReferenceComponent))
    {
        Warnings.Add(TEXT("SDEF native recipe could not build a finite reference component pose."));
        return false;
    }

    OutData.Pairs.Reset();
    for (int32 SampleIndex = 0;
        SampleIndex < Prepared.Bake.Samples.Num();
        ++SampleIndex)
    {
        const MMD::FMMDPmxSdefCorrectiveSample& Sample =
            Prepared.Bake.Samples[SampleIndex];
        if (!ReferenceComponent.IsValidIndex(Sample.Bones.X) ||
            !ReferenceComponent.IsValidIndex(Sample.Bones.Y))
        {
            Warnings.Add(TEXT("SDEF native recipe contains an invalid sample-to-bone mapping."));
            return false;
        }

        const FName Bone0 = Reference.GetBoneName(Sample.Bones.X);
        const FName Bone1 = Reference.GetBoneName(Sample.Bones.Y);
        FMMDPmxSdefRuntimePair* Pair = OutData.Pairs.FindByPredicate(
            [Bone0, Bone1](const FMMDPmxSdefRuntimePair& Existing)
            {
                return Existing.Bone0 == Bone0 &&
                    Existing.Bone1 == Bone1;
            });
        if (!Pair)
        {
            FMMDPmxSdefRuntimePair& NewPair =
                OutData.Pairs.AddDefaulted_GetRef();
            NewPair.Bone0 = Bone0;
            NewPair.Bone1 = Bone1;
            NewPair.ReferenceComponentRotation0 =
                ReferenceComponent[Sample.Bones.X]
                    .GetRotation().GetNormalized();
            NewPair.ReferenceComponentRotation1 =
                ReferenceComponent[Sample.Bones.Y]
                    .GetRotation().GetNormalized();
            Pair = &NewPair;
        }

        FMMDPmxSdefRuntimeSample& RuntimeSample =
            Pair->Samples.AddDefaulted_GetRef();
        RuntimeSample.Rotation = Sample.Rotation.GetNormalized();
        RuntimeSample.BasisWeights = Sample.BasisWeights;
    }

    for (int32 Index = 0; Index < Prepared.Bake.BasisMorphs.Num(); ++Index)
    {
        const auto& Basis = Prepared.Bake.BasisMorphs[Index];
        if (!ReferenceComponent.IsValidIndex(Basis.Bones.X) ||
            !ReferenceComponent.IsValidIndex(Basis.Bones.Y)) return false;
        const FName Bone0 = Reference.GetBoneName(Basis.Bones.X);
        const FName Bone1 = Reference.GetBoneName(Basis.Bones.Y);
        auto* Pair = OutData.Pairs.FindByPredicate([Bone0, Bone1](const auto& Existing)
            { return Existing.Bone0 == Bone0 && Existing.Bone1 == Bone1; });
        if (!Pair || !Prepared.CurveNames.IsValidIndex(Index)) return false;
        Pair->BasisCurves.Add(Prepared.CurveNames[Index]);
    }
    for (const auto& Pair : OutData.Pairs)
        for (const auto& Sample : Pair.Samples)
            if (Sample.BasisWeights.Num() != Pair.BasisCurves.Num()) return false;

    return true;
}
}

bool MMDPmxSdefBuilder::Prepare(
    const MMD::FMMDPmxModel& Model,
    const MMD::FMMDNormalizedSkeleton& Skeleton,
    const MMD::FMMDCoordinateConverter& Converter,
    const FSkeletalMeshLODModel& LOD,
    const TArray<TArray<int32>>& PmxToRender,
    FMMDPreparedSdef& Out,
    TArray<FString>& Warnings)
{
    Out = FMMDPreparedSdef();
    FMMDPreparedSdef Candidate;
    Candidate.BakeOptions = MMD::FMMDPmxSdefBakeOptions();

    if (PmxToRender.Num() != Model.Vertices.Num())
    {
        Warnings.Add(TEXT("SDEF candidate source-to-render map does not match the PMX vertex count."));
        return false;
    }

    TArray<FSoftSkinVertex> RenderVertices;
    LOD.GetVertices(RenderVertices);
    // Direct LOD construction records the PMX owner of every surviving corner.
    // Use that reverse map to distinguish culled vertices from lost mappings.
    if (LOD.MeshToImportVertexMap.Num() != RenderVertices.Num() ||
        LOD.NumVertices != static_cast<uint32>(RenderVertices.Num()))
    {
        Warnings.Add(TEXT("SDEF requires a complete LOD0 render-to-PMX vertex map."));
        return false;
    }
    int32 ExpectedSdefCorners = 0;
    for (const int32 SourceIndex : LOD.MeshToImportVertexMap)
    {
        if (!Model.Vertices.IsValidIndex(SourceIndex))
        {
            Warnings.Add(TEXT("SDEF found an invalid PMX source index in the LOD0 vertex map."));
            return false;
        }
        if (Model.Vertices[SourceIndex].WeightType == MMD::EPmxWeightType::Sdef)
        {
            ++ExpectedSdefCorners;
        }
    }
    TArray<MMD::FMMDPmxSdefBakeVertex> Inputs;
    const double Scale =
        Converter.GetSettings().CentimetersPerMmdUnit;
    if (!FMath::IsFinite(Scale) || Scale <= 0)
    {
        Warnings.Add(TEXT("SDEF candidate requires a finite positive coordinate scale."));
        return false;
    }

    auto Position = [&Converter](const FVector3f& Value)
    {
        return FVector3f(Converter.ToUnrealPosition(Value));
    };

    TSet<int32> SeenRenderVertices;
    for (int32 Index = 0; Index < Model.Vertices.Num(); ++Index)
    {
        const MMD::FMMDPmxVertex& Vertex = Model.Vertices[Index];
        if (Vertex.WeightType == MMD::EPmxWeightType::Qdef)
        {
            FMMDPmxQdefVertexMetadata& Q =
                Candidate.QdefMetadata.AddDefaulted_GetRef();
            Q.VertexIndex = Index;
            Q.Position = Vertex.Position;
            Q.Normal = Vertex.Normal;
            for (int32 Slot = 0; Slot < 4; ++Slot)
            {
                Q.Bones[Slot] = Vertex.BoneIndices[Slot];
                Q.Weights[Slot] = Vertex.BoneWeights[Slot];
            }
        }
        if (Vertex.WeightType != MMD::EPmxWeightType::Sdef)
        {
            continue;
        }

        FMMDPmxSdefVertexMetadata& Raw =
            Candidate.Metadata.Vertices.AddDefaulted_GetRef();
        Raw.VertexIndex = Index;
        Raw.Position = Vertex.Position;
        Raw.Normal = Vertex.Normal;
        Raw.Bone0 = Vertex.BoneIndices[0];
        Raw.Bone1 = Vertex.BoneIndices[1];
        Raw.Bone0Weight = Vertex.BoneWeights[0];
        Raw.C = Vertex.SdefC;
        Raw.R0 = Vertex.SdefR0;
        Raw.R1 = Vertex.SdefR1;

        if (PmxToRender[Index].IsEmpty())
        {
            ++Candidate.CulledSourceVertices;
            continue;
        }
        if (!Skeleton.SourceToNormalized.IsValidIndex(Raw.Bone0) ||
            !Skeleton.SourceToNormalized.IsValidIndex(Raw.Bone1) ||
            !Model.Bones.IsValidIndex(Raw.Bone0) ||
            !Model.Bones.IsValidIndex(Raw.Bone1) ||
            !FMath::IsFinite(Raw.Bone0Weight) ||
            Raw.Bone0Weight < 0 || Raw.Bone0Weight > 1 ||
            Raw.Position.ContainsNaN() || Raw.Normal.ContainsNaN() ||
            Raw.C.ContainsNaN() || Raw.R0.ContainsNaN() ||
            Raw.R1.ContainsNaN())
        {
            Warnings.Add(FString::Printf(TEXT("Invalid SDEF data on rendered PMX vertex %d."), Index));
            return false;
        }

        const int32 Bone0 =
            Skeleton.SourceToNormalized[Raw.Bone0];
        const int32 Bone1 =
            Skeleton.SourceToNormalized[Raw.Bone1];
        if (!Skeleton.Bones.IsValidIndex(Bone0) ||
            !Skeleton.Bones.IsValidIndex(Bone1))
        {
            Warnings.Add(FString::Printf(TEXT("Invalid normalized SDEF bones on rendered PMX vertex %d."), Index));
            return false;
        }

        for (const int32 RenderIndex : PmxToRender[Index])
        {
            if (!RenderVertices.IsValidIndex(RenderIndex) ||
                LOD.MeshToImportVertexMap[RenderIndex] != Index ||
                SeenRenderVertices.Contains(RenderIndex))
            {
                Warnings.Add(TEXT("SDEF render mapping is invalid or ambiguous; no candidate was produced."));
                return false;
            }
            SeenRenderVertices.Add(RenderIndex);

            const FSoftSkinVertex& FinalVertex =
                RenderVertices[RenderIndex];
            const FSkelMeshSection* Section =
                LOD.Sections.FindByPredicate(
                    [RenderIndex](const FSkelMeshSection& CandidateSection)
                    {
                        return RenderIndex >=
                                static_cast<int32>(
                                    CandidateSection.BaseVertexIndex) &&
                            RenderIndex <
                                static_cast<int32>(
                                    CandidateSection.BaseVertexIndex) +
                                    CandidateSection.SoftVertices.Num();
                    });
            if (!Section)
            {
                Warnings.Add(TEXT("SDEF candidate render corner has no owning LOD section."));
                return false;
            }

            uint32 Weight0 = 0;
            uint32 Total = 0;
            for (int32 Slot = 0;
                Slot < MAX_TOTAL_INFLUENCES;
                ++Slot)
            {
                if (FinalVertex.InfluenceWeights[Slot] == 0)
                {
                    continue;
                }
                if (!Section->BoneMap.IsValidIndex(
                    FinalVertex.InfluenceBones[Slot]))
                {
                    Warnings.Add(TEXT("SDEF candidate contains an invalid section-local bone index."));
                    return false;
                }
                const int32 Bone =
                    Section->BoneMap[
                        FinalVertex.InfluenceBones[Slot]];
                if (Bone != Bone0 && Bone != Bone1)
                {
                    Warnings.Add(TEXT("SDEF candidate skin influences do not match its source bone pair."));
                    return false;
                }
                Total += FinalVertex.InfluenceWeights[Slot];
                if (Bone == Bone0)
                {
                    Weight0 += FinalVertex.InfluenceWeights[Slot];
                }
            }
            if (Total != 65535)
            {
                Warnings.Add(TEXT("SDEF candidate requires normalized 16-bit imported skin weights; no implicit renormalization was performed."));
                return false;
            }

            MMD::FMMDPmxSdefBakeVertex& Input =
                Inputs.AddDefaulted_GetRef();
            Input.RenderVertexIndex = RenderIndex;
            Input.Bone0 = Bone0;
            Input.Bone1 = Bone1;
            Input.SourceWeight = Raw.Bone0Weight;
            Input.Position = FinalVertex.Position;
            Input.Normal = FVector3f(FinalVertex.TangentZ);
            Input.C = Position(Raw.C);
            Input.R0 = Position(Raw.R0);
            Input.R1 = Position(Raw.R1);
            Input.NativeWeight =
                static_cast<float>(Weight0) / Total;
            Input.Bone1Pivot =
                Converter.ToUnrealPosition(
                    Model.Bones[Raw.Bone1].Position);
        }
    }

    if (Inputs.Num() != ExpectedSdefCorners)
    {
        Warnings.Add(FString::Printf(
            TEXT("SDEF covered %d of %d LOD0 render corners. Check the vertex mapping and source records."),
            Inputs.Num(), ExpectedSdefCorners));
        return false;
    }

    Candidate.Metadata.bHasSdefData =
        !Candidate.Metadata.Vertices.IsEmpty();
    Candidate.RenderSdefVertexCount = Inputs.Num();
    BuildLodHashes(
        LOD,
        PmxToRender,
        Candidate.TopologyHash,
        Candidate.WeightHash);

    Candidate.Bake = MMD::BakeSdefToNativeDeformation(
        Inputs,
        Candidate.BakeOptions);
    Warnings.Append(Candidate.Bake.Warnings);
    if (!Candidate.Bake.bSuccess)
    {
        return false;
    }
    if (!MMD::CompressSdefCorrectiveSamples(Candidate.Bake))
    {
        Warnings.Add(TEXT("SDEF basis compression failed; no native recipe was prepared."));
        return false;
    }
    UE_LOG(LogTemp, Display,
        TEXT("[SdefBasis] samples=%d basisMorphs=%d maxPositionResidual=%.6f cm maxNormalResidual=%.6f"),
        Candidate.Bake.Samples.Num(), Candidate.Bake.BasisMorphs.Num(),
        Candidate.Bake.MaxCompressionPositionError, Candidate.Bake.MaxCompressionNormalError);

    TSet<FName> UsedNames;
    for (int32 Index = 0; Index < Model.Morphs.Num(); ++Index)
    {
        MMDImportNames::MakeUniqueMorphAssetName(
            Model.Morphs[Index].NameJP,
            Index,
            UsedNames);
    }
    for (int32 Index = 0;
        Index < Candidate.Bake.BasisMorphs.Num();
        ++Index)
    {
        const MMD::FMMDPmxSdefCorrectiveSample& Sample =
            Candidate.Bake.BasisMorphs[Index];
        if (Sample.Deltas.IsEmpty())
        {
            Candidate.CurveNames.Add(NAME_None);
            continue;
        }

        const FString Base = FString::Printf(
            TEXT("M2U_SDEF_Basis_%d_%d_%d"),
            Sample.Bones.X,
            Sample.Bones.Y,
            Index);
        FName Name(*Base);
        for (int32 Suffix = 1;
            UsedNames.Contains(Name);
            ++Suffix)
        {
            Name = FName(*(
                Base +
                FString::Printf(TEXT("_%d"), Suffix)));
        }
        UsedNames.Add(Name);
        Candidate.CurveNames.Add(Name);
    }

    if (Candidate.CulledSourceVertices)
    {
        Warnings.Add(FString::Printf(
            TEXT("Skipped corrections for %d SDEF source vertices unused by LOD0. Source metadata was retained."),
            Candidate.CulledSourceVertices));
    }
    if (!Candidate.QdefMetadata.IsEmpty())
    {
        Warnings.Add(FString::Printf(
            TEXT("%d QDEF source records retained; the mesh uses BDEF4 linear skinning for those vertices."),
            Candidate.QdefMetadata.Num()));
    }
    if (!Inputs.IsEmpty())
    {
        Warnings.Add(FString::Printf(
            TEXT("Experimental SDEF candidate uses sampled native corrective morphs (LOD0, rigid bone rotations up to %.0f degrees); between-sample poses and morph combinations are approximations. Bake sample maximum position error: %.6f cm."),
            Candidate.BakeOptions.MaxRotationDegrees,
            Candidate.Bake.MaxSamplePositionError));
    }

    Candidate.SourceToRender = PmxToRender;
    Out = MoveTemp(Candidate);
    return true;
}

bool MMDPmxSdefBuilder::IsCompleteCandidate(
    const FMMDPreparedSdef& Prepared)
{
    if (!Prepared.Metadata.bHasSdefData)
    {
        return true;
    }
    if (!Prepared.Bake.bSuccess || !Prepared.Bake.bCompressed ||
        Prepared.Bake.CorrectiveSampleCount != Prepared.Bake.Samples.Num() ||
        Prepared.CurveNames.Num() !=
            Prepared.Bake.BasisMorphs.Num())
    {
        return false;
    }
    TMap<FIntPoint, int32> BasisCounts;
    for (int32 Index = 0; Index < Prepared.Bake.BasisMorphs.Num(); ++Index)
    {
        const auto& Basis = Prepared.Bake.BasisMorphs[Index];
        if (Basis.Deltas.IsEmpty() || Prepared.CurveNames[Index].IsNone()) return false;
        ++BasisCounts.FindOrAdd(Basis.Bones);
    }
    for (const auto& Sample : Prepared.Bake.Samples)
    {
        if (Sample.BasisWeights.Num() != BasisCounts.FindRef(Sample.Bones)) return false;
        for (const float Weight : Sample.BasisWeights)
            if (!FMath::IsFinite(Weight)) return false;
    }

    int32 ExpectedCorners = 0;
    int32 CulledVertices = 0;
    for (const FMMDPmxSdefVertexMetadata& Vertex :
        Prepared.Metadata.Vertices)
    {
        if (!Prepared.SourceToRender.IsValidIndex(
            Vertex.VertexIndex))
        {
            return false;
        }
        const auto& Corners = Prepared.SourceToRender[Vertex.VertexIndex];
        ExpectedCorners += Corners.Num();
        if (Corners.IsEmpty())
        {
            ++CulledVertices;
        }
    }
    return CulledVertices == Prepared.CulledSourceVertices &&
        ExpectedCorners ==
            Prepared.RenderSdefVertexCount &&
        Prepared.Bake.ValidatedVertexCount ==
            Prepared.RenderSdefVertexCount;
}

bool MMDPmxSdefBuilder::ApplyNative(
    USkeletalMesh& Mesh,
    const FMMDPreparedSdef& Prepared,
    const FString& SourceHash,
    int32 CoordinateConversionVersion,
    TConstArrayView<FName> ProtectedMorphNames,
    TArray<FString>& Warnings,
    bool bEnableRuntime)
{
    if (!Prepared.Metadata.bHasSdefData)
    {
        return ClearNative(
            Mesh,
            ProtectedMorphNames,
            Warnings);
    }
    if (!IsCompleteCandidate(Prepared))
    {
        Warnings.Add(TEXT("SDEF native migration refused an incomplete candidate."));
        return false;
    }

    FSkeletalMeshModel* ImportedModel =
        Mesh.GetImportedModel();
    USkeleton* Skeleton = Mesh.GetSkeleton();
    if (!ImportedModel ||
        !ImportedModel->LODModels.IsValidIndex(0) ||
        !Skeleton)
    {
        Warnings.Add(TEXT("SDEF native migration requires LOD0 and a canonical Skeleton."));
        return false;
    }
    FSkeletalMeshLODModel& LOD =
        ImportedModel->LODModels[0];

    const UMMDPmxSdefRuntimeData* ExistingData =
        Cast<UMMDPmxSdefRuntimeData>(
            Mesh.GetAssetUserDataOfClass(
                UMMDPmxSdefRuntimeData::StaticClass()));
    TSet<FName> OldOwned;
    if (ExistingData)
    {
        for (const FName Name : ExistingData->OwnedMorphs)
        {
            OldOwned.Add(Name);
        }
    }
    TSet<FName> Protected;
    CollectProtectedNames(ProtectedMorphNames, Protected);

    TArray<FPreparedNativeMorph> PreparedMorphs;
    TSet<FName> NewOwned;
    for (int32 SampleIndex = 0;
        SampleIndex < Prepared.Bake.BasisMorphs.Num();
        ++SampleIndex)
    {
        const FName Name =
            Prepared.CurveNames[SampleIndex];
        if (Name.IsNone())
        {
            continue;
        }
        if (NewOwned.Contains(Name))
        {
            Warnings.Add(TEXT("SDEF native migration produced a duplicate generated Morph name."));
            return false;
        }

        const MMD::FMMDPmxSdefCorrectiveSample& Sample =
            Prepared.Bake.BasisMorphs[SampleIndex];
        if (Sample.Deltas.IsEmpty())
        {
            Warnings.Add(TEXT("SDEF native migration found a named sample with no deltas."));
            return false;
        }

        FPreparedNativeMorph& NativeMorph =
            PreparedMorphs.AddDefaulted_GetRef();
        NativeMorph.Name = Name;
        NativeMorph.Deltas.Reserve(Sample.Deltas.Num());
        for (const MMD::FMMDPmxSdefCorrectiveDelta& SourceDelta :
            Sample.Deltas)
        {
            if (SourceDelta.VertexIndex < 0 ||
                SourceDelta.VertexIndex >=
                    static_cast<int32>(LOD.NumVertices) ||
                SourceDelta.Position.ContainsNaN() ||
                SourceDelta.Normal.ContainsNaN())
            {
                Warnings.Add(TEXT("SDEF native migration found a non-finite or out-of-range corrective delta."));
                return false;
            }

            FMorphTargetDelta& Delta =
                NativeMorph.Deltas.AddDefaulted_GetRef();
            Delta.SourceIdx =
                static_cast<uint32>(
                    SourceDelta.VertexIndex);
            Delta.PositionDelta = SourceDelta.Position;
            Delta.TangentZDelta = SourceDelta.Normal;
        }
        NativeMorph.Deltas.Sort(
            [](const FMorphTargetDelta& A,
                const FMorphTargetDelta& B)
            {
                return A.SourceIdx < B.SourceIdx;
            });
        NewOwned.Add(Name);
    }

    for (const UMorphTarget* MorphTarget :
        Mesh.GetMorphTargets())
    {
        if (!MorphTarget)
        {
            continue;
        }
        const FName Name = MorphTarget->GetFName();
        if (NewOwned.Contains(Name) &&
            (!OldOwned.Contains(Name) ||
                Protected.Contains(Name)))
        {
            Warnings.Add(FString::Printf(
                TEXT("SDEF native migration refused Morph name '%s' because it is not exclusively owned by the previous SDEF recipe."),
                *Name.ToString()));
            return false;
        }
    }

    UMMDPmxSdefRuntimeData* NewData =
        NewObject<UMMDPmxSdefRuntimeData>(
            GetTransientPackage());
    if (!NewData)
    {
        return false;
    }
    NewData->SchemaVersion =
        UMMDPmxSdefRuntimeData::CurrentSchemaVersion;
    NewData->AlgorithmVersion =
        UMMDPmxSdefRuntimeData::CurrentAlgorithmVersion;
    NewData->SourceHash = SourceHash;
    NewData->CoordinateConversionVersion =
        CoordinateConversionVersion;
    NewData->LODIndex = 0;
    NewData->SourceSdefVertexCount =
        Prepared.Metadata.Vertices.Num();
    NewData->RenderSdefVertexCount =
        Prepared.RenderSdefVertexCount;
    NewData->CorrectiveSampleCount =
        Prepared.Bake.Samples.Num();
    NewData->SampleRotationStep =
        Prepared.BakeOptions.SampleRotationStep;
    NewData->MaxRotationDegrees =
        Prepared.BakeOptions.MaxRotationDegrees;
    NewData->MaxSamplePositionError =
        Prepared.Bake.MaxSamplePositionError;
    NewData->MaxCompressionPositionError = Prepared.Bake.MaxCompressionPositionError;
    NewData->MaxCompressionNormalError = Prepared.Bake.MaxCompressionNormalError;
    NewData->TopologyHash = Prepared.TopologyHash;
    NewData->WeightHash = Prepared.WeightHash;
    NewData->ReferencePoseHash =
        BuildReferencePoseHash(Mesh.GetRefSkeleton());
    NewData->OwnedMorphs = NewOwned.Array();
    NewData->OwnedMorphs.Sort(
        [](const FName A, const FName B)
        {
            return A.LexicalLess(B);
        });
    NewData->bEnabled = bEnableRuntime;
    if (!BuildRuntimeRecipe(
        Mesh,
        Prepared,
        *NewData,
        Warnings))
    {
        return false;
    }

    TArray<UMorphTarget*> FinalMorphs;
    FinalMorphs.Reserve(
        Mesh.GetMorphTargets().Num() +
        PreparedMorphs.Num());
    TSet<FName> FinalNames;
    for (UMorphTarget* MorphTarget :
        Mesh.GetMorphTargets())
    {
        if (!MorphTarget)
        {
            continue;
        }
        const FName Name = MorphTarget->GetFName();
        if (OldOwned.Contains(Name) &&
            !Protected.Contains(Name))
        {
            continue;
        }
        FinalMorphs.Add(MorphTarget);
        FinalNames.Add(Name);
    }

    Mesh.Modify();
    Skeleton->Modify();
    for (FPreparedNativeMorph& NativeMorph :
        PreparedMorphs)
    {
        UMorphTarget* MorphTarget =
            Mesh.FindMorphTarget(NativeMorph.Name);
        if (!MorphTarget)
        {
            MorphTarget = FindObject<UMorphTarget>(
                &Mesh,
                *NativeMorph.Name.ToString());
        }
        if (!MorphTarget)
        {
            MorphTarget = NewObject<UMorphTarget>(
                &Mesh,
                NativeMorph.Name);
        }
        if (!MorphTarget)
        {
            Warnings.Add(FString::Printf(
                TEXT("SDEF native migration could not create Morph '%s'."),
                *NativeMorph.Name.ToString()));
            return false;
        }

        MorphTarget->Modify();
        MorphTarget->BaseSkelMesh = &Mesh;
        // PopulateDeltas drops normal-only entries below its fixed normal
        // threshold. Basis vectors must retain their full verified data.
        auto& MorphLODs = MorphTarget->GetMorphLODModels();
        MorphLODs.SetNum(1);
        FMorphTargetLODModel& MorphLOD = MorphLODs[0];
        MorphLOD.Vertices = MoveTemp(NativeMorph.Deltas);
        MorphLOD.NumVertices = MorphLOD.Vertices.Num();
        MorphLOD.NumBaseMeshVerts = LOD.NumVertices;
        MorphLOD.bGeneratedByEngine = false;
        MorphLOD.SectionIndices.Reset();
        for (int32 SectionIndex = 0; SectionIndex < LOD.Sections.Num(); ++SectionIndex)
        {
            const auto& Section = LOD.Sections[SectionIndex];
            if (MorphLOD.Vertices.ContainsByPredicate([&Section](const auto& Delta)
                { return Delta.SourceIdx >= Section.BaseVertexIndex &&
                    Delta.SourceIdx < Section.BaseVertexIndex + static_cast<uint32>(Section.SoftVertices.Num()); }))
                MorphLOD.SectionIndices.Add(SectionIndex);
        }
        if (!MorphTarget->HasDataForLOD(0) ||
            !MorphTarget->HasValidData())
        {
            Warnings.Add(FString::Printf(
                TEXT("SDEF native Morph '%s' did not retain valid LOD0 deltas."),
                *NativeMorph.Name.ToString()));
            return false;
        }
        MorphTarget->MarkPackageDirty();
        if (!FinalNames.Contains(NativeMorph.Name))
        {
            FinalMorphs.Add(MorphTarget);
            FinalNames.Add(NativeMorph.Name);
        }
    }

    Mesh.SetMorphTargets(FinalMorphs);
    Mesh.InitMorphTargets();

    for (const FName OldName : OldOwned)
    {
        if (!NewOwned.Contains(OldName) &&
            !Protected.Contains(OldName))
        {
            Skeleton->RemoveCurveMetaData(OldName);
        }
    }
    for (const FName Name : NewData->OwnedMorphs)
    {
        Skeleton->AccumulateCurveMetaData(
            Name,
            false,
            true);
    }

    UMMDPmxSdefRuntimeData* RuntimeData =
        Cast<UMMDPmxSdefRuntimeData>(
            Mesh.GetAssetUserDataOfClass(
                UMMDPmxSdefRuntimeData::StaticClass()));
    if (!RuntimeData)
    {
        RuntimeData = NewObject<UMMDPmxSdefRuntimeData>(
            &Mesh,
            TEXT("MMDNativeSdef"),
            RF_Public);
        if (!RuntimeData)
        {
            return false;
        }
        Mesh.AddAssetUserData(RuntimeData);
    }
    RuntimeData->Modify();
    RuntimeData->SchemaVersion = NewData->SchemaVersion;
    RuntimeData->AlgorithmVersion =
        NewData->AlgorithmVersion;
    RuntimeData->SourceHash = NewData->SourceHash;
    RuntimeData->CoordinateConversionVersion =
        NewData->CoordinateConversionVersion;
    RuntimeData->LODIndex = NewData->LODIndex;
    RuntimeData->SourceSdefVertexCount =
        NewData->SourceSdefVertexCount;
    RuntimeData->RenderSdefVertexCount =
        NewData->RenderSdefVertexCount;
    RuntimeData->CorrectiveSampleCount =
        NewData->CorrectiveSampleCount;
    RuntimeData->SampleRotationStep =
        NewData->SampleRotationStep;
    RuntimeData->MaxRotationDegrees =
        NewData->MaxRotationDegrees;
    RuntimeData->MaxSamplePositionError =
        NewData->MaxSamplePositionError;
    RuntimeData->MaxCompressionPositionError = NewData->MaxCompressionPositionError;
    RuntimeData->MaxCompressionNormalError = NewData->MaxCompressionNormalError;
    RuntimeData->TopologyHash = NewData->TopologyHash;
    RuntimeData->WeightHash = NewData->WeightHash;
    RuntimeData->ReferencePoseHash =
        NewData->ReferencePoseHash;
    RuntimeData->OwnedMorphs =
        MoveTemp(NewData->OwnedMorphs);
    RuntimeData->Pairs = MoveTemp(NewData->Pairs);
    RuntimeData->bEnabled = bEnableRuntime;

    Mesh.MarkPackageDirty();
    Skeleton->MarkPackageDirty();
    const bool bGpuReady =
        RefreshMorphRenderData(Mesh, Warnings);
    if (!bGpuReady)
    {
        RuntimeData->bEnabled = false;
        Warnings.Add(TEXT("SDEF native recipe was authored but disabled because its LOD0 Morph render buffer did not validate."));
        return false;
    }

    return true;
}

bool MMDPmxSdefBuilder::FinalizeNative(
    USkeletalMesh& Mesh,
    TArray<FString>& Warnings)
{
    UMMDPmxSdefRuntimeData* RuntimeData =
        Cast<UMMDPmxSdefRuntimeData>(
            Mesh.GetAssetUserDataOfClass(
                UMMDPmxSdefRuntimeData::StaticClass()));
    if (!RuntimeData)
    {
        return true;
    }
    if (RuntimeData->SchemaVersion !=
            UMMDPmxSdefRuntimeData::CurrentSchemaVersion ||
        RuntimeData->AlgorithmVersion !=
            UMMDPmxSdefRuntimeData::CurrentAlgorithmVersion ||
        RuntimeData->LODIndex != 0)
    {
        Warnings.Add(TEXT(
            "SDEF native finalization refused an incompatible staged recipe."));
        return false;
    }

    TSet<FName> ExistingMorphs;
    for (const UMorphTarget* MorphTarget :
        Mesh.GetMorphTargets())
    {
        if (MorphTarget)
        {
            ExistingMorphs.Add(MorphTarget->GetFName());
        }
    }
    for (const FName Name : RuntimeData->OwnedMorphs)
    {
        if (!ExistingMorphs.Contains(Name))
        {
            Warnings.Add(FString::Printf(
                TEXT("SDEF native finalization is missing generated Morph '%s'."),
                *Name.ToString()));
            return false;
        }
    }

    RuntimeData->Modify();
    RuntimeData->bEnabled = true;
    RuntimeData->MarkPackageDirty();
    Mesh.MarkPackageDirty();

    // Reinitialize live components so the current Editor session cannot keep
    // a staged/pass-through SDEF node cache after finalization.
    RefreshLiveComponents(Mesh);
    return true;
}

bool MMDPmxSdefBuilder::DiscardStagedNative(
    USkeletalMesh& Mesh,
    TArray<FString>& Warnings)
{
    const UMMDPmxSdefRuntimeData* RuntimeData =
        Cast<UMMDPmxSdefRuntimeData>(
            Mesh.GetAssetUserDataOfClass(
                UMMDPmxSdefRuntimeData::StaticClass()));
    if (!RuntimeData || RuntimeData->bEnabled)
    {
        return true;
    }

    TSet<FName> Owned;
    for (const FName Name : RuntimeData->OwnedMorphs)
    {
        Owned.Add(Name);
    }

    TArray<FName> Protected;
    for (const UMorphTarget* MorphTarget :
        Mesh.GetMorphTargets())
    {
        if (MorphTarget &&
            !Owned.Contains(MorphTarget->GetFName()))
        {
            Protected.Add(MorphTarget->GetFName());
        }
    }

    return ClearNative(Mesh, Protected, Warnings);
}

bool MMDPmxSdefBuilder::ClearNative(
    USkeletalMesh& Mesh,
    TConstArrayView<FName> ProtectedMorphNames,
    TArray<FString>& Warnings)
{
    UMMDPmxSdefRuntimeData* RuntimeData =
        Cast<UMMDPmxSdefRuntimeData>(
            Mesh.GetAssetUserDataOfClass(
                UMMDPmxSdefRuntimeData::StaticClass()));
    if (!RuntimeData)
    {
        return true;
    }

    TSet<FName> Protected;
    CollectProtectedNames(ProtectedMorphNames, Protected);
    TSet<FName> Owned;
    for (const FName Name : RuntimeData->OwnedMorphs)
    {
        Owned.Add(Name);
    }

    TArray<UMorphTarget*> FinalMorphs;
    for (UMorphTarget* MorphTarget :
        Mesh.GetMorphTargets())
    {
        if (!MorphTarget)
        {
            continue;
        }
        const FName Name = MorphTarget->GetFName();
        if (Owned.Contains(Name) &&
            !Protected.Contains(Name))
        {
            continue;
        }
        FinalMorphs.Add(MorphTarget);
    }

    Mesh.Modify();
    if (USkeleton* Skeleton = Mesh.GetSkeleton())
    {
        Skeleton->Modify();
        for (const FName Name : Owned)
        {
            if (!Protected.Contains(Name))
            {
                Skeleton->RemoveCurveMetaData(Name);
            }
        }
        Skeleton->MarkPackageDirty();
    }

    Mesh.SetMorphTargets(FinalMorphs);
    Mesh.InitMorphTargets();
    Mesh.RemoveUserDataOfClass(
        UMMDPmxSdefRuntimeData::StaticClass());
    Mesh.MarkPackageDirty();

    if (!RefreshMorphRenderData(Mesh, Warnings))
    {
        Warnings.Add(TEXT("SDEF native cleanup completed at the asset layer, but the LOD0 Morph render buffer refresh was incomplete."));
        return false;
    }

    RefreshLiveComponents(Mesh);
    return true;
}

bool MMDPmxSdefBuilder::HasNativeRecipe(
    const USkeletalMesh& Mesh)
{
    UMMDPmxSdefRuntimeData* Data =
        Cast<UMMDPmxSdefRuntimeData>(
            const_cast<USkeletalMesh&>(Mesh)
                .GetAssetUserDataOfClass(
                    UMMDPmxSdefRuntimeData::StaticClass()));
    return Data && Data->IsCompatible();
}
