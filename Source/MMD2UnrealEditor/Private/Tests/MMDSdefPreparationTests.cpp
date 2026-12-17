#if WITH_DEV_AUTOMATION_TESTS
#include "Misc/AutomationTest.h"
#include "Import/MMDPmxSdefBuilder.h"
#include "Evaluation/MMDNormalizedSkeleton.h"
#include "Math/MMDCoordinateConverter.h"
#include "Rendering/SkeletalMeshLODModel.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMMDSdefPreparationTest,
    "MMD2Unreal.V3.Sdef.Preparation", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FMMDSdefPreparationTest::RunTest(const FString&)
{
    MMD::FMMDPmxModel Model;
    Model.Bones.SetNum(2);
    Model.Bones[1].Position = FVector3f(0, 1, 0);
    auto& Source = Model.Vertices.AddDefaulted_GetRef();
    Source.WeightType = MMD::EPmxWeightType::Sdef;
    Source.Position = FVector3f(1, 0, 1); Source.Normal = FVector3f(0, 1, 0);
    Source.BoneIndices[0] = 0; Source.BoneIndices[1] = 1;
    Source.BoneWeights[0] = 0.35f; Source.BoneWeights[1] = 0.65f;
    Source.SdefC = FVector3f(0.5f, 0, 0);
    Model.Morphs.AddDefaulted_GetRef().NameJP = TEXT("M2U_SDEF_Basis_1_2_0");
    MMD::FMMDNormalizedSkeleton Skeleton;
    Skeleton.Bones.SetNum(3); Skeleton.SourceToNormalized = {1, 2};
    const MMD::FMMDCoordinateConverter Converter;
    FSkeletalMeshLODModel LOD;
    LOD.NumVertices = 2;
    LOD.MeshToImportVertexMap = {0, 0};
    LOD.Sections.SetNum(2);
    for (int32 Index = 0; Index < 2; ++Index)
    {
        auto& Section = LOD.Sections[Index];
        Section.BaseVertexIndex = Index; Section.NumVertices = 1;
        // Deliberately reversed section-local mapping, with split render corners.
        Section.BoneMap = {2, 1};
        FSoftSkinVertex Vertex{
            FVector3f::ZeroVector,
            FVector3f::ZeroVector,
            FVector3f::ZeroVector,
            FVector4f(0.0f, 0.0f, 1.0f, 1.0f),
            {},
            FColor::White,
            {},
            {}};
        Vertex.Position = FVector3f(Converter.ToUnrealPosition(Source.Position));
        Vertex.TangentZ = FVector4f(0, 0, 1, 1);
        Vertex.InfluenceBones[0] = 0; Vertex.InfluenceBones[1] = 1;
        Vertex.InfluenceWeights[0] = 42598; Vertex.InfluenceWeights[1] = 22937;
        Section.SoftVertices.Add(Vertex);
    }
    TArray<TArray<int32>> Mapping; Mapping.Add({0, 1});
    FMMDPreparedSdef Candidate;
    TArray<FString> Warnings;
    if (!TestTrue(TEXT("Candidate preparation succeeds"),
        MMDPmxSdefBuilder::Prepare(Model, Skeleton, Converter, LOD, Mapping, Candidate, Warnings))) return false;
    TestEqual(TEXT("Source record is not duplicated at seams"), Candidate.Metadata.Vertices.Num(), 1);
    TestTrue(TEXT("Original source units survive"), Candidate.Metadata.Vertices[0].C == Source.SdefC);
    TestEqual(TEXT("Original source bone survives"), Candidate.Metadata.Vertices[0].Bone0, 0);
    TestFalse(TEXT("Candidate is never marked as an applied asset"), Candidate.Metadata.bNativeSkinBaked);
    TestEqual(TEXT("Every split render corner is represented"), Candidate.Bake.ValidatedVertexCount, 2);
    TestTrue(TEXT("Derived mapping stays separate"), Candidate.SourceToRender == Mapping);
    TestTrue(TEXT("Sample bones use normalized mesh indices"), Candidate.Bake.Samples[0].Bones == FIntPoint(1, 2));
    TestTrue(TEXT("Generated curve does not collide with a source morph"), Candidate.CurveNames[0] != FName(TEXT("M2U_SDEF_Basis_1_2_0")));
    TestTrue(TEXT("Candidate uses compressed bases"), Candidate.Bake.bCompressed);
    TestEqual(TEXT("Both seam corners receive basis deltas"), Candidate.Bake.BasisMorphs[0].Deltas.Num(), 2);
    TestEqual(TEXT("All pose anchors are retained"), Candidate.Bake.Samples.Num(), 130);
    TestTrue(TEXT("Compression reduces Morph count"), Candidate.Bake.BasisMorphs.Num() < Candidate.Bake.Samples.Num());
    TestTrue(TEXT("Fully covered candidate is migration-complete"),
        MMDPmxSdefBuilder::IsCompleteCandidate(Candidate));
    {
        FMMDPreparedSdef Incomplete = Candidate;
        Incomplete.CulledSourceVertices = 1;
        TestFalse(TEXT("Unverified culling cannot excuse missing coverage"),
            MMDPmxSdefBuilder::IsCompleteCandidate(Incomplete));
        Incomplete = Candidate;
        Incomplete.CurveNames.Pop();
        TestFalse(TEXT("Incomplete sample-to-curve ownership blocks migration"),
            MMDPmxSdefBuilder::IsCompleteCandidate(Incomplete));
    }
    // Issue #6: the LOD drops unused PMX vertices and vertices only on degenerate faces.
    {
        MMD::FMMDPmxModel WithUnused = Model;
        WithUnused.Vertices.Add(Source);
        TArray<TArray<int32>> WithUnusedMapping = Mapping;
        WithUnusedMapping.AddDefaulted();
        FMMDPreparedSdef Mixed;
        if (!TestTrue(TEXT("Culled SDEF vertices do not block rendered corrections"),
            MMDPmxSdefBuilder::Prepare(WithUnused, Skeleton, Converter, LOD, WithUnusedMapping, Mixed, Warnings)))
            return false;
        TestTrue(TEXT("Rendered SDEF coverage is complete"), MMDPmxSdefBuilder::IsCompleteCandidate(Mixed));
        TestEqual(TEXT("Culled metadata survives"), Mixed.Metadata.Vertices.Num(), 2);
        TestEqual(TEXT("Only one source vertex was culled"), Mixed.CulledSourceVertices, 1);
        TestEqual(TEXT("Both seam corners still receive corrections"), Mixed.Bake.ValidatedVertexCount, 2);

        LOD.MeshToImportVertexMap = {0, 1};
        TestFalse(TEXT("A corner assigned to the wrong source is rejected"),
            MMDPmxSdefBuilder::Prepare(WithUnused, Skeleton, Converter, LOD, WithUnusedMapping, Mixed, Warnings));
        WithUnusedMapping[0] = {0};
        TestFalse(TEXT("An empty mapping for a surviving SDEF vertex is rejected"),
            MMDPmxSdefBuilder::Prepare(WithUnused, Skeleton, Converter, LOD, WithUnusedMapping, Mixed, Warnings));

        WithUnused.Vertices[0].WeightType = MMD::EPmxWeightType::Bdef2;
        LOD.MeshToImportVertexMap = {0, 0};
        WithUnusedMapping[0] = {0, 1};
        TestTrue(TEXT("A mesh with only culled SDEF records needs no native recipe"),
            MMDPmxSdefBuilder::Prepare(WithUnused, Skeleton, Converter, LOD, WithUnusedMapping, Mixed, Warnings) &&
            MMDPmxSdefBuilder::IsCompleteCandidate(Mixed) && Mixed.RenderSdefVertexCount == 0 &&
            Mixed.Bake.BasisMorphs.IsEmpty());
    }
    Source.BoneIndices[0] = INDEX_NONE;
    TestFalse(TEXT("Invalid rendered SDEF source data is rejected"),
        MMDPmxSdefBuilder::Prepare(Model, Skeleton, Converter, LOD, Mapping, Candidate, Warnings));
    Source.BoneIndices[0] = 0;
    Mapping[0] = {0};
    TestFalse(TEXT("A missing split corner is rejected"),
        MMDPmxSdefBuilder::Prepare(Model, Skeleton, Converter, LOD, Mapping, Candidate, Warnings));
    Mapping[0] = {0, 0};
    TestFalse(TEXT("Ambiguous render mapping is rejected"),
        MMDPmxSdefBuilder::Prepare(Model, Skeleton, Converter, LOD, Mapping, Candidate, Warnings));
    TestTrue(TEXT("Failure cannot expose a previous candidate"), Candidate.Bake.Samples.IsEmpty() && Candidate.Metadata.Vertices.IsEmpty());
    Mapping[0] = {0, 1};
    LOD.Sections[0].SoftVertices[0].InfluenceWeights[0] = 1;
    TestFalse(TEXT("Non-normalized imported weights are rejected"),
        MMDPmxSdefBuilder::Prepare(Model, Skeleton, Converter, LOD, Mapping, Candidate, Warnings));
    TestTrue(TEXT("Preparation leaves source geometry unchanged"), Source.Position == FVector3f(1, 0, 1));
    return true;
}
#endif
