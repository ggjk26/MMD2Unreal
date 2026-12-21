#if WITH_DEV_AUTOMATION_TESTS

#include "Misc/AutomationTest.h"

#include "Animation/AnimSequence.h"
#include "Animation/AnimBlueprint.h"
#include "Animation/AnimInstance.h"
#include "Animation/AnimEnums.h"
#include "Animation/AnimTypes.h"
#include "Animation/AnimNode_LinkedInputPose.h"
#include "Animation/MorphTarget.h"
#include "Animation/Skeleton.h"
#include "AnimationGraphSchema.h"
#include "AnimGraphNode_ComponentToLocalSpace.h"
#include "AnimGraphNode_LinkedInputPose.h"
#include "AnimGraphNode_LocalToComponentSpace.h"
#include "AnimGraphNode_Root.h"
#include "Animation/MMDPmxAnimGraphNodes.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "Bindings/MovieSceneSpawnableActorBinding.h"
#include "Camera/MMDCineCameraActor.h"
#include "Channels/MovieSceneDoubleChannel.h"
#include "Channels/MovieSceneFloatChannel.h"
#include "ControlRigBlueprintLegacy.h"
#include "Engine/SkeletalMesh.h"
#include "EdGraph/EdGraph.h"
#include "EdGraph/EdGraphNode.h"
#include "EdGraph/EdGraphPin.h"
#include "ExtensionLibraries/MovieSceneSequenceExtensions.h"
#include "HAL/FileManager.h"
#include "Import/MMDImportData.h"
#include "Import/MMDImportNames.h"
#include "Import/MMDImportOptions.h"
#include "Import/MMDLocalization.h"
#include "Import/MMDPmxAssetImporter.h"
#include "Import/MMDPmxCoreReimport.h"
#include "Import/MMDPmxFactory.h"
#include "Import/MMDVmdAssetImporter.h"
#include "Model/MMDTextAsset.h"
#include "Math/MMDCoordinateConverter.h"
#include "MeshDescription.h"
#include "PMX/MMDPmxParser.h"
#include "PMX/MMDPmxTypes.h"
#include "Evaluation/MMDNormalizedSkeleton.h"
#include "VMD/MMDVmdParser.h"
#include "VMD/MMDVmdCameraEvaluator.h"
#include "Materials/Material.h"
#include "MaterialDomain.h"
#include "Materials/MaterialExpression.h"
#include "Materials/MaterialExpressionFunctionInput.h"
#include "Materials/MaterialExpressionFunctionOutput.h"
#include "Materials/MaterialExpressionMaterialFunctionCall.h"
#include "Materials/MaterialExpressionScalarParameter.h"
#include "Materials/MaterialExpressionTextureSampleParameter2D.h"
#include "Materials/MaterialExpressionVectorParameter.h"
#include "Materials/MaterialFunction.h"
#include "Materials/MaterialInstance.h"
#include "Materials/MaterialInstanceConstant.h"
#include "LevelSequence.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Misc/PackageName.h"
#include "Misc/Paths.h"
#include "MovieScene.h"
#include "MovieSceneBindingProxy.h"
#include "MovieSceneBindingReferences.h"
#include "MovieScenePossessable.h"
#include "Sections/MovieScene3DTransformSection.h"
#include "Sections/MovieSceneCameraCutSection.h"
#include "Sections/MovieSceneFloatSection.h"
#include "Tracks/MovieScene3DTransformTrack.h"
#include "Tracks/MovieSceneCameraCutTrack.h"
#include "Tracks/MovieSceneFloatTrack.h"
#include "Tracks/MovieScenePropertyTrack.h"
#include "Rendering/SkeletalMeshRenderData.h"
#include "Rendering/SkeletalMeshLODModel.h"
#include "Rendering/SkeletalMeshModel.h"
#include "ReferenceSkeleton.h"
#include "RigEditor/IKRigController.h"
#include "Rig/IKRigDefinition.h"
#include "RigVMModel/RigVMGraph.h"
#include "RigVMModel/Nodes/RigVMCommentNode.h"
#include "RigVMModel/RigVMPin.h"
#include "RigVMModel/Nodes/RigVMUnitNode.h"
#include "Rigs/RigHierarchy.h"
#include "Retargeter/IKRetargeter.h"
#include "TrackInstancePropertyBindings.h"
#include "CineCameraComponent.h"
#include "UObject/Package.h"
#include "UObject/SavePackage.h"
#include "UObject/UObjectHash.h"
#include "SkeletalMeshAttributes.h"
#include "SkinnedAssetCompiler.h"
#include "Units/Hierarchy/RigUnit_SetTransform.h"
#include "Units/Highlevel/Hierarchy/RigUnit_TwoBoneIKSimple.h"
#include "Units/Execution/RigUnit_InverseExecution.h"
#include "Units/Hierarchy/RigUnit_GetRelativeTransform.h"

namespace
{
bool FindEditorSampleFile(const FString& SampleRoot, const TCHAR* Subdirectory, const TCHAR* Extension, FString& OutFile,
    const TCHAR* PreferredFileName = nullptr)
{
    TArray<FString> Files;
    IFileManager::Get().FindFilesRecursive(
        Files,
        *FPaths::Combine(SampleRoot, Subdirectory),
        *FString::Printf(TEXT("*.%s"), Extension),
        true,
        false);
    Files.Sort();
    if (PreferredFileName)
    {
        for (const FString& File : Files)
        {
            if (FPaths::GetCleanFilename(File).Equals(PreferredFileName, ESearchCase::CaseSensitive))
            {
                OutFile = File;
                return true;
            }
        }
        return false;
    }
    if (Files.Num() != 1) return false;
    OutFile = Files[0];
    return true;
}

bool GetFaceGridCoordinates(const MMD::FMMDPmxModel& Model, int32 SpecIndex, int32& OutColumn, int32& OutRow)
{
    int32 BaseRow = 0;
    for (uint8 Panel : {1, 2, 3, 4, 0})
    {
        int32 Count = 0;
        for (const MMD::FMMDPmxMorph& Morph : Model.Morphs)
            if ((Morph.Panel <= 4 ? Morph.Panel : 0) == Panel) ++Count;
        if (SpecIndex < Count)
        {
            OutColumn = SpecIndex % 8; OutRow = BaseRow + SpecIndex / 8;
            return SpecIndex >= 0;
        }
        SpecIndex -= Count;
        BaseRow += FMath::DivideAndRoundUp(Count, 8);
    }
    return false;
}

bool TestPosePathExists(UEdGraphNode* Source, UEdGraphNode* Target)
{
    if (!Source || !Target) return false;
    TArray<UEdGraphNode*> Pending{Source};
    TSet<UEdGraphNode*> Visited;
    while (!Pending.IsEmpty())
    {
        UEdGraphNode* Node = Pending.Pop(EAllowShrinking::No);
        if (!Node || Visited.Contains(Node)) continue;
        if (Node == Target) return true;
        Visited.Add(Node);
        for (UEdGraphPin* Pin : Node->Pins)
        {
            if (!Pin || Pin->Direction != EGPD_Output) continue;
            for (UEdGraphPin* LinkedPin : Pin->LinkedTo)
            {
                if (LinkedPin && LinkedPin->GetOwningNode()) Pending.Add(LinkedPin->GetOwningNode());
            }
        }
    }
    return false;
}

void CountGeneratedPoseConversions(UAnimBlueprint* Blueprint, int32& OutCount, int32& OutOrphanCount)
{
    OutCount = 0;
    OutOrphanCount = 0;
    if (!Blueprint) return;

    TArray<UEdGraph*> Graphs;
    Blueprint->GetAllGraphs(Graphs);
    for (UEdGraph* Graph : Graphs)
    {
        if (!Graph || Graph->GetFName() != TEXT("AnimGraph")) continue;
        for (UEdGraphNode* Node : Graph->Nodes)
        {
            if (!Node || (!Node->IsA<UAnimGraphNode_LocalToComponentSpace>() &&
                !Node->IsA<UAnimGraphNode_ComponentToLocalSpace>()))
            {
                continue;
            }
            ++OutCount;
            bool bHasLinkedPosePin = false;
            for (UEdGraphPin* Pin : Node->Pins)
            {
                if (Pin && UAnimationGraphSchema::IsPosePin(Pin->PinType) && !Pin->LinkedTo.IsEmpty())
                {
                    bHasLinkedPosePin = true;
                    break;
                }
            }
            if (!bHasLinkedPosePin) ++OutOrphanCount;
        }
    }
}

bool ValidateImportedMorphSpatialMapping(FAutomationTestBase& Test, const FString& Phase,
    const USkeletalMesh& Mesh, const MMD::FMMDPmxModel& Model, const UMMDPmxImportData& ImportData)
{
    const FSkeletalMeshModel* ImportedModel = Mesh.GetImportedModel();
    if (!Test.TestNotNull(*FString::Printf(TEXT("%s spatial model"), *Phase), ImportedModel) ||
        !Test.TestTrue(*FString::Printf(TEXT("%s spatial LOD0"), *Phase),
            ImportedModel->LODModels.IsValidIndex(0)))
    {
        return false;
    }
    TArray<FSoftSkinVertex> FinalVertices;
    const FSkeletalMeshLODModel& LODModel = ImportedModel->LODModels[0];
    LODModel.GetVertices(FinalVertices);
    if (!Test.TestEqual(*FString::Printf(TEXT("%s direct PMX map covers final vertices"), *Phase),
        LODModel.MeshToImportVertexMap.Num(), FinalVertices.Num()))
    {
        return false;
    }
    TArray<bool> Referenced;
    Referenced.Init(false, Model.Vertices.Num());
    for (const int32 PmxIndex : LODModel.MeshToImportVertexMap)
    {
        if (Referenced.IsValidIndex(PmxIndex)) Referenced[PmxIndex] = true;
    }

    struct FExpectedSpatialVertex
    {
        FVector3f Base;
        FVector3f Delta;
    };
    const MMD::FMMDCoordinateConverter Converter;
    const float Scale = static_cast<float>(Converter.GetSettings().CentimetersPerMmdUnit);
    int32 ValidatedMorphs = 0;
    bool bAllMapped = true;
    for (const FMMDImportedMorph& ImportedMorph : ImportData.Morphs)
    {
        const MMD::FMMDPmxMorph* SourceMorph = Model.Morphs.FindByPredicate(
            [&ImportedMorph](const MMD::FMMDPmxMorph& Candidate)
            {
                return Candidate.NameJP == ImportedMorph.SourceNameJP &&
                    Candidate.Type == MMD::EPmxMorphType::Vertex;
            });
        if (!SourceMorph) continue;

        TMap<int32, FExpectedSpatialVertex> Expected;
        for (const MMD::FMMDPmxVertexMorphOffset& Offset : SourceMorph->VertexOffsets)
        {
            if (!Model.Vertices.IsValidIndex(Offset.VertexIndex) ||
                !Referenced.IsValidIndex(Offset.VertexIndex) || !Referenced[Offset.VertexIndex]) continue;
            const FVector3f Delta(Converter.ToUnrealDirection(Offset.Offset) * Scale);
            if (Delta.IsNearlyZero()) continue;
            Expected.Add(Offset.VertexIndex, {
                FVector3f(Converter.ToUnrealPosition(Model.Vertices[Offset.VertexIndex].Position)), Delta });
        }
        if (Expected.IsEmpty()) continue;

        const UMorphTarget* MorphTarget = Mesh.FindMorphTarget(ImportedMorph.AssetName);
        if (!Test.TestNotNull(*FString::Printf(TEXT("%s spatial morph %s"),
            *Phase, *ImportedMorph.AssetName.ToString()), MorphTarget) ||
            !MorphTarget->GetMorphLODModels().IsValidIndex(0))
        {
            bAllMapped = false;
            continue;
        }
        TSet<int32> MatchedPmxVertices;
        for (const FMorphTargetDelta& Actual : MorphTarget->GetMorphLODModels()[0].Vertices)
        {
            bool bMatched = false;
            if (FinalVertices.IsValidIndex(static_cast<int32>(Actual.SourceIdx)))
            {
                const int32 PmxIndex = LODModel.MeshToImportVertexMap[Actual.SourceIdx];
                const FVector3f Base = FinalVertices[Actual.SourceIdx].Position;
                if (const FExpectedSpatialVertex* ExpectedVertex = Expected.Find(PmxIndex))
                {
                    if (Base.Equals(ExpectedVertex->Base, 0.01f) &&
                        Actual.PositionDelta.Equals(ExpectedVertex->Delta, 0.001f))
                    {
                        MatchedPmxVertices.Add(PmxIndex);
                        bMatched = true;
                    }
                }
            }
            bAllMapped &= Test.TestTrue(*FString::Printf(
                TEXT("%s %s SourceIdx base position matches PMX source"),
                *Phase, *ImportedMorph.AssetName.ToString()), bMatched);
        }
        for (const TPair<int32, FExpectedSpatialVertex>& Pair : Expected)
        {
            bAllMapped &= Test.TestTrue(*FString::Printf(
                TEXT("%s %s PMX vertex %d reaches final SourceIdx"),
                *Phase, *ImportedMorph.AssetName.ToString(), Pair.Key), MatchedPmxVertices.Contains(Pair.Key));
        }
        if (++ValidatedMorphs == 3) break;
    }
    Test.AddInfo(FString::Printf(TEXT("MMD_MORPH_SPATIAL_SUMMARY phase=%s morphs=%d final_vertices=%d"),
        *Phase, ValidatedMorphs, FinalVertices.Num()));
    return bAllMapped && Test.TestTrue(
        *FString::Printf(TEXT("%s checks at least two PMX vertex morphs"), *Phase), ValidatedMorphs >= 2);
}

bool ValidateImmutableSkeletonTopology(FAutomationTestBase& Test, const FString& Phase,
    const USkeletalMesh& Mesh, const MMD::FMMDPmxModel& Model)
{
    MMD::FMMDNormalizedSkeleton ExpectedSkeleton;
    const MMD::FMMDParseResult BuildResult =
        MMD::FMMDNormalizedSkeleton::Build(Model, ExpectedSkeleton);
    if (!Test.TestTrue(*FString::Printf(TEXT("%s builds final skeleton container"), *Phase),
        BuildResult.bSuccess) ||
        !Test.TestNotNull(*FString::Printf(TEXT("%s has immutable USkeleton"), *Phase),
            Mesh.GetSkeleton()))
    {
        return false;
    }

    const FReferenceSkeleton& MeshRef = Mesh.GetRefSkeleton();
    const FReferenceSkeleton& SkeletonRef = Mesh.GetSkeleton()->GetReferenceSkeleton();
    bool bMatches = true;
    bMatches &= Test.TestEqual(*FString::Printf(TEXT("%s mesh final bone count"), *Phase),
        MeshRef.GetRawBoneNum(), ExpectedSkeleton.Bones.Num());
    bMatches &= Test.TestEqual(*FString::Printf(TEXT("%s skeleton final bone count"), *Phase),
        SkeletonRef.GetRawBoneNum(), ExpectedSkeleton.Bones.Num());
    if (!bMatches)
    {
        return false;
    }

    const MMD::FMMDCoordinateConverter Converter;
    const double Scale = Converter.GetSettings().CentimetersPerMmdUnit;
    for (int32 BoneIndex = 0; BoneIndex < ExpectedSkeleton.Bones.Num(); ++BoneIndex)
    {
        const MMD::FMMDNormalizedBone& ExpectedBone = ExpectedSkeleton.Bones[BoneIndex];
        const FTransform ExpectedLocal(FQuat::Identity,
            Converter.ToUnrealDirection(ExpectedBone.RefLocalTranslation) * Scale,
            FVector::OneVector);
        bMatches &= Test.TestEqual(*FString::Printf(TEXT("%s mesh bone %d name"), *Phase, BoneIndex),
            MeshRef.GetBoneName(BoneIndex), ExpectedBone.AssetName);
        bMatches &= Test.TestEqual(*FString::Printf(TEXT("%s mesh bone %d parent"), *Phase, BoneIndex),
            MeshRef.GetParentIndex(BoneIndex), ExpectedBone.ParentIndex);
        bMatches &= Test.TestTrue(*FString::Printf(TEXT("%s mesh bone %d pose"), *Phase, BoneIndex),
            MeshRef.GetRawRefBonePose()[BoneIndex].Equals(ExpectedLocal, 0.001));
        bMatches &= Test.TestEqual(*FString::Printf(TEXT("%s skeleton bone %d name"), *Phase, BoneIndex),
            SkeletonRef.GetBoneName(BoneIndex), ExpectedBone.AssetName);
        bMatches &= Test.TestEqual(*FString::Printf(TEXT("%s skeleton bone %d parent"), *Phase, BoneIndex),
            SkeletonRef.GetParentIndex(BoneIndex), ExpectedBone.ParentIndex);
        bMatches &= Test.TestTrue(*FString::Printf(TEXT("%s skeleton bone %d pose"), *Phase, BoneIndex),
            SkeletonRef.GetRawRefBonePose()[BoneIndex].Equals(ExpectedLocal, 0.001));
    }

    const int32 RootIndex = MeshRef.FindRawBoneIndex(FName(TEXT("全ての親")));
    bMatches &= Test.TestTrue(*FString::Printf(TEXT("%s keeps canonical root"), *Phase),
        RootIndex != INDEX_NONE);
    if (RootIndex != INDEX_NONE)
    {
        bMatches &= Test.TestEqual(*FString::Printf(TEXT("%s root parent is immutable"), *Phase),
            MeshRef.GetParentIndex(RootIndex), INDEX_NONE);
    }
    return bMatches;
}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FMMDMorphSpatialMappingTest,
    "MMD2Unreal.Editor.PMX.MorphSpatialMapping",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FMMDMorphSpatialMappingTest::RunTest(const FString& Parameters)
{
    FMeshDescription Description;
    FSkeletalMeshAttributes Attributes(Description);
    Attributes.Register();
    Attributes.RegisterImportPointIndexAttribute();

    auto Positions = Attributes.GetVertexPositions();
    auto ImportPointIndices = Description.VertexAttributes().GetAttributesRef<int32>(
        MeshAttribute::Vertex::ImportPointIndex);
    auto SkinWeights = Attributes.GetVertexSkinWeights();
    auto Normals = Attributes.GetVertexInstanceNormals();
    auto Tangents = Attributes.GetVertexInstanceTangents();
    auto BinormalSigns = Attributes.GetVertexInstanceBinormalSigns();
    auto UVs = Attributes.GetVertexInstanceUVs();
    UVs.SetNumChannels(1);
    auto MaterialSlotNames = Attributes.GetPolygonGroupMaterialSlotNames();

    // PMX vertex 1 is deliberately unreferenced. MeshDescription FVertexID 1
    // therefore belongs to PMX vertex 2, proving PMX indices cannot be cast.
    const TArray<int32> ReferencedPmxIndices = { 0, 2, 3, 4 };
    const TMap<int32, FVector3f> PmxPositions = {
        { 0, FVector3f(0.0f, 0.0f, 0.0f) },
        { 2, FVector3f(10.0f, 0.0f, 0.0f) },
        { 3, FVector3f(0.0f, 10.0f, 0.0f) },
        { 4, FVector3f(10.0f, 10.0f, 0.0f) }
    };
    TMap<int32, FVertexID> PmxToVertex;
    for (const int32 PmxIndex : ReferencedPmxIndices)
    {
        const FVertexID VertexId = Description.CreateVertex();
        PmxToVertex.Add(PmxIndex, VertexId);
        Positions[VertexId] = PmxPositions[PmxIndex];
        ImportPointIndices[VertexId] = PmxIndex;
        TArray<UE::AnimationCore::FBoneWeight, TInlineAllocator<1>> Weights;
        Weights.Emplace(static_cast<FBoneIndexType>(0), 1.0f);
        SkinWeights.Set(VertexId, MakeArrayView(Weights));
    }
    TestEqual(TEXT("Index gap separates PMX index from MeshDescription VertexID"),
        PmxToVertex[2].GetValue(), 1);
    TestEqual(TEXT("ImportPointIndex preserves original PMX index across gap"),
        ImportPointIndices[PmxToVertex[2]], 2);

    Attributes.ReserveNewBones(1);
    const FBoneID BoneId = Attributes.CreateBone();
    Attributes.GetBoneNames()[BoneId] = TEXT("Root");
    Attributes.GetBoneParentIndices()[BoneId] = INDEX_NONE;
    Attributes.GetBonePoses()[BoneId] = FTransform::Identity;

    const FPolygonGroupID Group0 = Description.CreatePolygonGroup();
    const FPolygonGroupID Group1 = Description.CreatePolygonGroup();
    MaterialSlotNames[Group0] = TEXT("Section0");
    MaterialSlotNames[Group1] = TEXT("Section1");
    auto AddTriangle = [&](const FPolygonGroupID Group, const int32 A, const int32 B, const int32 C)
    {
        TArray<FVertexInstanceID, TInlineAllocator<3>> Instances;
        for (const int32 PmxIndex : { A, B, C })
        {
            const FVertexInstanceID Instance = Description.CreateVertexInstance(PmxToVertex[PmxIndex]);
            Instances.Add(Instance);
            Normals[Instance] = FVector3f(0.0f, 0.0f, 1.0f);
            Tangents[Instance] = FVector3f(1.0f, 0.0f, 0.0f);
            BinormalSigns[Instance] = 1.0f;
            UVs.Set(Instance, 0, FVector2f::ZeroVector);
        }
        Description.CreatePolygon(Group, Instances);
    };
    AddTriangle(Group0, 0, 2, 3);
    AddTriangle(Group1, 2, 4, 3); // PMX 2/3 split into a second final section vertex.

    struct FSpatialMorphCase
    {
        FName Name;
        int32 PmxIndex;
        FVector3f Delta;
        int32 MinimumFinalVertices;
    };
    const TArray<FSpatialMorphCase> MorphCases = {
        { TEXT("GapSeamA"), 2, FVector3f(1.0f, 0.0f, 0.0f), 2 },
        { TEXT("GapSeamB"), 3, FVector3f(0.0f, 2.0f, 0.0f), 2 },
        { TEXT("SingleSection"), 4, FVector3f(0.0f, 0.0f, 3.0f), 1 }
    };
    for (const FSpatialMorphCase& MorphCase : MorphCases)
    {
        TestTrue(TEXT("Register source-space morph attribute"),
            Attributes.RegisterMorphTargetAttribute(MorphCase.Name, false));
        Attributes.GetVertexMorphPositionDelta(MorphCase.Name).Set(
            PmxToVertex[MorphCase.PmxIndex], MorphCase.Delta);
    }

    USkeleton* Skeleton = NewObject<USkeleton>(GetTransientPackage());
    USkeletalMesh* Mesh = NewObject<USkeletalMesh>(GetTransientPackage(), NAME_None, RF_Transient);
    FReferenceSkeleton ReferenceSkeleton;
    {
        FReferenceSkeletonModifier Modifier(ReferenceSkeleton, Skeleton);
        Modifier.Add(FMeshBoneInfo(TEXT("Root"), TEXT("Root"), INDEX_NONE), FTransform::Identity);
    }
    Mesh->SetRefSkeleton(ReferenceSkeleton);
    Mesh->SetSkeleton(Skeleton);
    Mesh->GetMaterials().Add(FSkeletalMaterial(
        UMaterial::GetDefaultMaterial(MD_Surface), FName(TEXT("Section0")), FName(TEXT("Section0"))));
    Mesh->GetMaterials().Add(FSkeletalMaterial(
        UMaterial::GetDefaultMaterial(MD_Surface), FName(TEXT("Section1")), FName(TEXT("Section1"))));
    Mesh->GetImportedModel()->LODModels.Add(new FSkeletalMeshLODModel());
    FSkeletalMeshLODInfo& LODInfo = Mesh->AddLODInfo();
    LODInfo.BuildSettings.bRecomputeNormals = false;
    LODInfo.BuildSettings.bRecomputeTangents = false;
    Mesh->CalculateInvRefMatrices();

    FSkeletalMeshLODModel& DirectLOD = Mesh->GetImportedModel()->LODModels[0];
    TArray<int32> RenderToPmx;
    auto AddDirectSection = [&](const int32 MaterialIndex, const TArray<int32>& PmxOrder)
    {
        FSkelMeshSection Section;
        Section.MaterialIndex = static_cast<uint16>(MaterialIndex);
        Section.BaseVertexIndex = DirectLOD.NumVertices;
        Section.BaseIndex = DirectLOD.IndexBuffer.Num();
        Section.NumTriangles = 1;
        Section.NumVertices = PmxOrder.Num();
        Section.MaxBoneInfluences = 1;
        Section.OriginalDataSectionIndex = DirectLOD.Sections.Num();
        Section.BoneMap.Add(static_cast<FBoneIndexType>(0));
        for (const int32 PmxIndex : PmxOrder)
        {
            FSoftSkinVertex Vertex =
            {
                FVector3f::ZeroVector,
                FVector3f::ForwardVector,
                FVector3f::RightVector,
                FVector4f(0.0f, 0.0f, 1.0f, 1.0f)
            };
            Vertex.Position = PmxPositions[PmxIndex];
            Vertex.Color = FColor::White;
            Vertex.InfluenceBones[0] = 0;
            Vertex.InfluenceWeights[0] = TNumericLimits<uint16>::Max();
            Section.SoftVertices.Add(Vertex);
            DirectLOD.IndexBuffer.Add(DirectLOD.NumVertices + RenderToPmx.Num() - Section.BaseVertexIndex);
            DirectLOD.MeshToImportVertexMap.Add(PmxIndex);
            DirectLOD.GetRawPointIndices().Add(static_cast<uint32>(PmxIndex));
            RenderToPmx.Add(PmxIndex);
        }
        DirectLOD.NumVertices += Section.NumVertices;
        DirectLOD.Sections.Add(MoveTemp(Section));
    };
    AddDirectSection(0, { 0, 3, 2 });
    AddDirectSection(1, { 2, 3, 4 });
    DirectLOD.NumTexCoords = 1;
    DirectLOD.MaxImportVertex = 4;
    DirectLOD.RequiredBones.Add(static_cast<FBoneIndexType>(0));
    DirectLOD.ActiveBoneIndices.Add(static_cast<FBoneIndexType>(0));

    const FSkeletalMeshModel* ImportedModel = Mesh->GetImportedModel();
    if (!TestNotNull(TEXT("Spatial fixture has imported model"), ImportedModel) ||
        !TestTrue(TEXT("Spatial fixture has built LOD0"), ImportedModel->LODModels.IsValidIndex(0)))
    {
        return false;
    }
    TArray<FSoftSkinVertex> FinalVertices;
    ImportedModel->LODModels[0].GetVertices(FinalVertices);
    const FSkeletalMeshLODModel& BuiltLOD = ImportedModel->LODModels[0];
    TestEqual(TEXT("Synthetic AMAP map covers every final vertex"),
        RenderToPmx.Num(), FinalVertices.Num());

    // Mirror AMAP5: expand each PMX offset to every final soft vertex first,
    // then PopulateDeltas and batch-register only valid mesh-owned targets.
    TArray<UMorphTarget*> MaterializedMorphTargets;
    for (const FSpatialMorphCase& MorphCase : MorphCases)
    {
        TArray<FMorphTargetDelta> Deltas;
        for (int32 RenderIndex = 0; RenderIndex < RenderToPmx.Num(); ++RenderIndex)
        {
            if (RenderToPmx[RenderIndex] != MorphCase.PmxIndex)
            {
                continue;
            }
            FMorphTargetDelta& Delta = Deltas.AddDefaulted_GetRef();
            Delta.SourceIdx = static_cast<uint32>(RenderIndex);
            Delta.PositionDelta = MorphCase.Delta;
            Delta.TangentZDelta = FVector3f::ZeroVector;
        }
        UMorphTarget* MorphTarget = Mesh->FindMorphTarget(MorphCase.Name);
        if (!MorphTarget)
        {
            MorphTarget = FindObject<UMorphTarget>(Mesh, *MorphCase.Name.ToString());
        }
        if (!MorphTarget)
        {
            MorphTarget = NewObject<UMorphTarget>(Mesh, MorphCase.Name, RF_Transient);
        }
        if (TestNotNull(TEXT("Create mesh-owned AMAP-style morph"), MorphTarget))
        {
            MorphTarget->BaseSkelMesh = Mesh;
            MorphTarget->PopulateDeltas(Deltas, 0, BuiltLOD.Sections);
            if (TestTrue(TEXT("AMAP-style morph has valid populated data"),
                MorphTarget->HasDataForLOD(0) && MorphTarget->HasValidData()))
            {
                MaterializedMorphTargets.Add(MorphTarget);
            }
        }
    }
    Mesh->UnregisterAllMorphTarget();
    for (UMorphTarget* MorphTarget : MaterializedMorphTargets)
    {
        Mesh->RegisterMorphTarget(MorphTarget, false);
    }
    Mesh->InitMorphTargets(true);
    Mesh->SetMorphTargets(MaterializedMorphTargets);

    for (const FSpatialMorphCase& MorphCase : MorphCases)
    {
        const UMorphTarget* MorphTarget = Mesh->FindMorphTarget(MorphCase.Name);
        if (!TestNotNull(*FString::Printf(TEXT("Built morph %s"), *MorphCase.Name.ToString()), MorphTarget) ||
            !TestTrue(TEXT("Built morph has LOD0"), MorphTarget->GetMorphLODModels().IsValidIndex(0)))
        {
            continue;
        }
        const TArray<FMorphTargetDelta>& Deltas = MorphTarget->GetMorphLODModels()[0].Vertices;
        TestTrue(*FString::Printf(TEXT("%s expands to all final vertices"), *MorphCase.Name.ToString()),
            Deltas.Num() >= MorphCase.MinimumFinalVertices);
        for (const FMorphTargetDelta& Delta : Deltas)
        {
            if (!TestTrue(TEXT("Morph SourceIdx addresses final base vertex"),
                FinalVertices.IsValidIndex(static_cast<int32>(Delta.SourceIdx))))
            {
                continue;
            }
            TestTrue(*FString::Printf(TEXT("%s SourceIdx stays at PMX base position"), *MorphCase.Name.ToString()),
                FinalVertices[Delta.SourceIdx].Position.Equals(PmxPositions[MorphCase.PmxIndex], 0.001f));
        }
    }

    FString SpatialPmxFile;
    if (!FParse::Value(FCommandLine::Get(), TEXT("MMDPmxSpatialSample="), SpatialPmxFile))
    {
        AddWarning(TEXT("MMDPmxSpatialSample was not supplied; real PMX save/reload/reimport spatial check skipped"));
        return true;
    }
    FPaths::NormalizeFilename(SpatialPmxFile);
    MMD::FMMDPmxModel SpatialModel;
    const MMD::FMMDParseResult SpatialParse = MMD::FMMDPmxParser::ParseFile(SpatialPmxFile, SpatialModel);
    if (!TestTrue(TEXT("Parse real PMX spatial sample"), SpatialParse.bSuccess)) return false;

    auto ImportSpatialPmx = [&](UPackage* Package, const FName Name) -> USkeletalMesh*
    {
        UMMDPmxImportOptions* Options = NewObject<UMMDPmxImportOptions>();
        Options->bImportTextures = false;
        Options->bCreateMaterials = false;
        Options->bEnablePhysics = false;
        FText Error;
        TArray<FString> Warnings;
        USkeletalMesh* ImportedMesh = FMMDPmxAssetImporter::Import(
            SpatialPmxFile, Package, Name, RF_Public | RF_Standalone,
            *Options, Error, Warnings);
        TestNotNull(*FString::Printf(TEXT("Import real PMX spatial sample: %s"), *Error.ToString()), ImportedMesh);
        if (ImportedMesh)
        {
            ValidateImmutableSkeletonTopology(
                *this, Name.ToString(), *ImportedMesh, SpatialModel);
            const UMMDPmxImportData* Data = Cast<UMMDPmxImportData>(ImportedMesh->GetAssetImportData());
            if (TestNotNull(TEXT("Real PMX spatial metadata"), Data))
            {
                ValidateImportedMorphSpatialMapping(*this, Name.ToString(), *ImportedMesh, SpatialModel, *Data);
            }
        }
        return ImportedMesh;
    };

    UPackage* RealPackage = CreatePackage(TEXT("/Game/MMD2UnrealAutomation/SK_RealMorphSpatial"));
    USkeletalMesh* RealMesh = ImportSpatialPmx(RealPackage, TEXT("SK_RealMorphSpatial"));
    if (!RealMesh) return false;
    const FString RealFilename = FPackageName::LongPackageNameToFilename(
        RealPackage->GetName(), FPackageName::GetAssetPackageExtension());
    FSavePackageArgs SaveArgs;
    SaveArgs.TopLevelFlags = RF_Public | RF_Standalone;
    RealPackage->MarkAsFullyLoaded();
    if (USkeleton* RealSkeleton = RealMesh->GetSkeleton())
    {
        RealSkeleton->GetOutermost()->MarkAsFullyLoaded();
        const FString SkeletonFilename = FPackageName::LongPackageNameToFilename(
            RealSkeleton->GetOutermost()->GetName(), FPackageName::GetAssetPackageExtension());
        TestTrue(TEXT("Save real PMX spatial skeleton"), UPackage::SavePackage(
            RealSkeleton->GetOutermost(), RealSkeleton, *SkeletonFilename, SaveArgs));
    }
    const bool bSaved = UPackage::SavePackage(RealPackage, RealMesh, *RealFilename, SaveArgs);
    TestTrue(TEXT("Save real PMX spatial mesh"), bSaved);
    if (bSaved)
    {
        RealPackage->MarkAsGarbage();
        RealPackage = nullptr;
        RealMesh = nullptr;
        CollectGarbage(GARBAGE_COLLECTION_KEEPFLAGS);
        UPackage* ReloadedPackage = LoadPackage(nullptr, *RealFilename, LOAD_None);
        USkeletalMesh* ReloadedMesh = ReloadedPackage
            ? FindObject<USkeletalMesh>(ReloadedPackage, TEXT("SK_RealMorphSpatial")) : nullptr;
        if (TestNotNull(TEXT("Reload real PMX spatial mesh"), ReloadedMesh))
        {
            ValidateImmutableSkeletonTopology(
                *this, TEXT("Saved reload"), *ReloadedMesh, SpatialModel);
            const UMMDPmxImportData* ReloadedData =
                Cast<UMMDPmxImportData>(ReloadedMesh->GetAssetImportData());
            if (TestNotNull(TEXT("Reloaded real PMX spatial metadata"), ReloadedData))
            {
                ValidateImportedMorphSpatialMapping(
                    *this, TEXT("Saved reload"), *ReloadedMesh, SpatialModel, *ReloadedData);
            }
        }
    }

    UPackage* ReimportPackage = CreatePackage(TEXT("/Game/MMD2UnrealAutomation/SK_RealMorphSpatialReimport"));
    ImportSpatialPmx(ReimportPackage, TEXT("SK_RealMorphSpatialReimport"));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FMMDEditorRedialCFunctionOutputTest,
    "MMD2Unreal.Editor.Material.FunctionContract",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FMMDEditorRedialCFunctionOutputTest::RunTest(const FString& Parameters)
{
    UMaterialFunction* RedialCFunction = LoadObject<UMaterialFunction>(
        nullptr, TEXT("/MMD2Unreal/Materials/MF_MMD_RedialC.MF_MMD_RedialC"), nullptr, LOAD_NoWarn);
    if (!TestNotNull(TEXT("MF_MMD_RedialC is available"), RedialCFunction)) return false;

    const TSet<FName> ExpectedOutputs = {
        TEXT("BaseColor"), TEXT("Metallic"), TEXT("Roughness"), TEXT("Specular"),
        TEXT("Emissive"), TEXT("Normal"), TEXT("Anisotropy"), TEXT("Opacity"), TEXT("WPO")
    };
    const TSet<FName> ExpectedTextureParameters = {
        TEXT("Diffuse"), TEXT("Sphere"), TEXT("Emissive"), TEXT("Normal")
    };
    const TMap<FName, float> ExpectedScalarParameters = {
        { TEXT("SphereAddStrength"), 0.0f }, { TEXT("SphereMulStrength"), 0.0f },
        { TEXT("Metallic"), 0.0f }, { TEXT("Roughness"), 0.5f },
        { TEXT("Specular"), 0.15f }, { TEXT("EmissiveStrength"), 1.0f },
        { TEXT("Anisotropy"), 0.0f }, { TEXT("Opacity"), 1.0f }
    };
    TSet<FName> FoundOutputs;
    TSet<FName> FoundTextureParameters;
    TSet<FName> FoundScalarParameters;
    bool bFoundDiffuseColor = false;
    bool bFoundNormalTexture = false;
    for (UMaterialExpression* Expression : RedialCFunction->GetExpressions())
    {
        FString ConnectedInputs;
        int32 InputIndex = 0;
        for (FExpressionInputIterator InputIt(Expression); InputIt; ++InputIt, ++InputIndex)
        {
            if (InputIt->Expression)
            {
                ConnectedInputs += FString::Printf(TEXT(" input%d=%s"), InputIndex, *InputIt->Expression->GetClass()->GetName());
            }
        }
        AddInfo(FString::Printf(TEXT("MF_MMD_RedialC expression=%s pos=(%d,%d)%s"),
            *Expression->GetClass()->GetName(), Expression->MaterialExpressionEditorX,
            Expression->MaterialExpressionEditorY, *ConnectedInputs));
        TestFalse(TEXT("MF_MMD_RedialC exposes no function inputs"),
            Expression && Expression->IsA<UMaterialExpressionFunctionInput>());
        if (const UMaterialExpressionFunctionOutput* Output = Cast<UMaterialExpressionFunctionOutput>(Expression))
        {
            FoundOutputs.Add(Output->OutputName);
            TestTrue(*FString::Printf(TEXT("MF_MMD_RedialC output %s is connected"), *Output->OutputName.ToString()),
                Output->A.Expression != nullptr);
        }
        if (const UMaterialExpressionTextureSampleParameter2D* Texture =
            Cast<UMaterialExpressionTextureSampleParameter2D>(Expression))
        {
            FoundTextureParameters.Add(Texture->ParameterName);
            TestTrue(*FString::Printf(TEXT("MF_MMD_RedialC texture %s has a default"), *Texture->ParameterName.ToString()),
                Texture->Texture != nullptr);
            if (Texture->ParameterName == TEXT("Normal"))
            {
                bFoundNormalTexture = Texture->SamplerType == SAMPLERTYPE_Normal;
            }
        }
        if (const UMaterialExpressionScalarParameter* Scalar = Cast<UMaterialExpressionScalarParameter>(Expression))
        {
            FoundScalarParameters.Add(Scalar->ParameterName);
            if (const float* ExpectedDefault = ExpectedScalarParameters.Find(Scalar->ParameterName))
            {
                TestTrue(*FString::Printf(TEXT("MF_MMD_RedialC scalar %s has its stable default"),
                    *Scalar->ParameterName.ToString()), FMath::IsNearlyEqual(Scalar->DefaultValue, *ExpectedDefault));
            }
        }
        if (const UMaterialExpressionVectorParameter* Vector = Cast<UMaterialExpressionVectorParameter>(Expression))
        {
            if (Vector->ParameterName == TEXT("DiffuseColor"))
            {
                bFoundDiffuseColor = Vector->DefaultValue.Equals(FLinearColor::White);
            }
        }
    }
    TestEqual(TEXT("MF_MMD_RedialC output count"), FoundOutputs.Num(), ExpectedOutputs.Num());
    for (const FName OutputName : ExpectedOutputs)
    {
        TestTrue(*FString::Printf(TEXT("MF_MMD_RedialC exposes %s"), *OutputName.ToString()),
            FoundOutputs.Contains(OutputName));
    }
    TestEqual(TEXT("MF_MMD_RedialC texture-parameter count"),
        FoundTextureParameters.Num(), ExpectedTextureParameters.Num());
    for (const FName ParameterName : ExpectedTextureParameters)
    {
        TestTrue(*FString::Printf(TEXT("MF_MMD_RedialC owns texture %s"), *ParameterName.ToString()),
            FoundTextureParameters.Contains(ParameterName));
    }
    TestEqual(TEXT("MF_MMD_RedialC scalar-parameter count"),
        FoundScalarParameters.Num(), ExpectedScalarParameters.Num());
    TestTrue(TEXT("MF_MMD_RedialC owns white DiffuseColor"), bFoundDiffuseColor);
    TestTrue(TEXT("MF_MMD_RedialC Normal uses the normal sampler"), bFoundNormalTexture);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FMMDEditorMaterialNativeImportContractTest,
    "MMD2Unreal.Editor.Material.NativeImportContract",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FMMDEditorMaterialNativeImportContractTest::RunTest(const FString& Parameters)
{
    FString SampleRoot;
    if (!FParse::Value(FCommandLine::Get(), TEXT("MMDSampleRoot="), SampleRoot))
    {
        AddError(TEXT("MMDSampleRoot is required for the native material import contract"));
        return false;
    }
    FPaths::NormalizeDirectoryName(SampleRoot);

    FString PmxFile;
    if (!TestTrue(TEXT("Find sample PMX for material contract"),
        FindEditorSampleFile(SampleRoot, TEXT("model"), TEXT("pmx"), PmxFile)))
    {
        return false;
    }

    UMMDPmxImportOptions* Options = NewObject<UMMDPmxImportOptions>();
    Options->bEnablePhysics = false;
    Options->bCreateIKAsset = false;
    Options->bCreateRigBinding = false;
    Options->bImportMorphTargets = false;
    Options->bImportTextures = false;
    Options->bCreateMaterials = true;

    UPackage* Package = CreatePackage(TEXT("/Game/MMD2UnrealAutomation/SK_MaterialContract"));
    FText Error;
    TArray<FString> Warnings;
    USkeletalMesh* Mesh = FMMDPmxAssetImporter::Import(
        PmxFile, Package, TEXT("SK_MaterialContract"), RF_Public | RF_Standalone | RF_Transient,
        *Options, Error, Warnings);
    if (!TestNotNull(*FString::Printf(TEXT("Native material import succeeds: %s"), *Error.ToString()), Mesh))
    {
        return false;
    }
    if (!TestTrue(TEXT("Native material import creates at least one slot"), Mesh->GetMaterials().Num() > 0))
    {
        return false;
    }

    UMaterialInstanceConstant* SlotInstance =
        Cast<UMaterialInstanceConstant>(Mesh->GetMaterials()[0].MaterialInterface);
    if (!TestNotNull(TEXT("Native material slot uses Mi_ instance"), SlotInstance)) return false;
    TestTrue(TEXT("Mi_ remains directly under Materials"),
        SlotInstance->GetPathName().Contains(TEXT("/Materials/")) &&
        !SlotInstance->GetPathName().Contains(TEXT("/Materials/MotherMat/")));

    UMaterialInstanceConstant* ModelInstance = Cast<UMaterialInstanceConstant>(SlotInstance->Parent);
    if (!TestNotNull(TEXT("Mi_ is parented to MSi_"), ModelInstance)) return false;
    TestTrue(TEXT("MSi_ is stored under Materials/MotherMat"),
        ModelInstance->GetPathName().Contains(TEXT("/Materials/MotherMat/MSi_")));

    UMaterial* Master = ModelInstance->GetMaterial();
    if (!TestNotNull(TEXT("MSi_ resolves its MS_ master"), Master)) return false;
    TestTrue(TEXT("MS_ is stored under Materials/MotherMat"),
        Master->GetPathName().Contains(TEXT("/Materials/MotherMat/MS_")));
    TestEqual(TEXT("MS_ contains only one function-call expression"), Master->GetExpressions().Num(), 1);

    const FExpressionInput* BaseColor = Master->GetExpressionInputForProperty(MP_BaseColor);
    const UMaterialExpressionMaterialFunctionCall* FunctionCall = BaseColor
        ? Cast<UMaterialExpressionMaterialFunctionCall>(BaseColor->Expression)
        : nullptr;
    if (!TestNotNull(TEXT("MS_ is driven by MF_MMD_RedialC"), FunctionCall)) return false;
    TestTrue(TEXT("MS_ references MF_MMD_RedialC"),
        FunctionCall->MaterialFunction && FunctionCall->MaterialFunction->GetPathName() ==
            TEXT("/MMD2Unreal/Materials/MF_MMD_RedialC.MF_MMD_RedialC"));

    const TArray<EMaterialProperty> ForwardedProperties = {
        MP_BaseColor, MP_Metallic, MP_Roughness, MP_Specular, MP_EmissiveColor,
        MP_Normal, MP_Anisotropy, MP_Opacity, MP_OpacityMask, MP_WorldPositionOffset
    };
    for (const EMaterialProperty Property : ForwardedProperties)
    {
        const FExpressionInput* Input = Master->GetExpressionInputForProperty(Property);
        TestTrue(*FString::Printf(TEXT("MS_ property %d is forwarded from MF_MMD_RedialC"),
            static_cast<int32>(Property)), Input && Input->Expression == FunctionCall);
    }
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FMMDEditorNativeAssetImportTest,
    "MMD2Unreal.Editor.SampleNativeAssets",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FMMDEditorNativeAssetImportTest::RunTest(const FString& Parameters)
{
    // Keep the UE5EA/VRM4U naming contract executable even when the optional
    // sample tree is not supplied to the automation command line.
    {
        TSet<FName> UsedMorphNames;
        const FName UnsafeFirst = MMDImportNames::MakeUniqueMorphAssetName(TEXT("123"), 17, UsedMorphNames);
        TestEqual(TEXT("VRM4U unsafe morph starts patch counter at one"),
            UnsafeFirst, FName(TEXT("UE5EA_patch_123_1")));

        const FName DuplicateFirst = MMDImportNames::MakeUniqueMorphAssetName(TEXT("Smile"), 2, UsedMorphNames);
        const FName DuplicateSecond = MMDImportNames::MakeUniqueMorphAssetName(TEXT("Smile"), 3, UsedMorphNames);
        TestEqual(TEXT("VRM4U duplicate first keeps sanitized base"), DuplicateFirst, FName(TEXT("Smile")));
        TestEqual(TEXT("VRM4U duplicate second uses patch counter one"),
            DuplicateSecond, FName(TEXT("UE5EA_patch_Smile_1")));

        const FName ControlRigFirst = MMDImportNames::MakeUniqueMorphAssetName(TEXT("Smile+"), 5, UsedMorphNames);
        const FName ControlRigCollision = MMDImportNames::MakeUniqueMorphAssetName(TEXT("smile*"), 6, UsedMorphNames);
        TestEqual(TEXT("Control Rig-safe symbol morph keeps its source name"),
            ControlRigFirst, FName(TEXT("Smile+")));
        TestEqual(TEXT("Control Rig case-folded symbol collision uses a patch name"),
            ControlRigCollision, FName(TEXT("UE5EA_patch_smile*_1")));

        const FName ControlRigUnsafe = MMDImportNames::MakeUniqueMorphAssetName(TEXT("+"), 7, UsedMorphNames);
        TestEqual(TEXT("Control Rig-only unsafe symbol morph uses a patch name"),
            ControlRigUnsafe, FName(TEXT("UE5EA_patch_+_1")));

        const FString LongMorphSource = FString::ChrN(128, TEXT('A'));
        TSet<FName> LongMorphNames;
        const FName LongMorphFirst = MMDImportNames::MakeUniqueMorphAssetName(LongMorphSource, 10, LongMorphNames);
        const FName LongMorphSecond = MMDImportNames::MakeUniqueMorphAssetName(LongMorphSource, 10, LongMorphNames);
        const FName LongMorphThird = MMDImportNames::MakeUniqueMorphAssetName(LongMorphSource, 10, LongMorphNames);
        TestTrue(TEXT("Long repeated morph asset names remain unique"),
            LongMorphFirst != LongMorphSecond && LongMorphFirst != LongMorphThird && LongMorphSecond != LongMorphThird);
        TSet<FName> LongControlRigNames;
        LongControlRigNames.Add(FName(*MMDImportNames::SanitizeControlRigName(LongMorphFirst.ToString())));
        LongControlRigNames.Add(FName(*MMDImportNames::SanitizeControlRigName(LongMorphSecond.ToString())));
        LongControlRigNames.Add(FName(*MMDImportNames::SanitizeControlRigName(LongMorphThird.ToString())));
        TestEqual(TEXT("Long repeated morph Control Rig names remain unique"), LongControlRigNames.Num(), 3);
        TestTrue(TEXT("Long repeated morph patch candidates stay within Control Rig length"),
            LongMorphSecond.ToString().Len() <= 100 && LongMorphThird.ToString().Len() <= 100);

        const FString UnicodeSource = TEXT("表情_笑");
        const FString UnicodeSanitized = MMDImportNames::SanitizeMorphName(UnicodeSource);
        TestEqual(TEXT("UE5.8 sanitizer preserves Unicode morph source"), UnicodeSanitized, UnicodeSource);
        const FName UnicodeMorph = MMDImportNames::MakeUniqueMorphAssetName(UnicodeSource, 4, UsedMorphNames);
        TestEqual(TEXT("Unicode morph asset name remains source-compatible"), UnicodeMorph, FName(*UnicodeSource));

        const FName EmptyMorph = MMDImportNames::MakeUniqueMorphAssetName(TEXT(""), 9, UsedMorphNames);
        TestEqual(TEXT("Empty morph source uses indexed Morph fallback"), EmptyMorph, FName(TEXT("Morph_9")));

        TestEqual(TEXT("Diffuse texture assets use the T_ prefix"),
            MMDImportNames::MakeImportedTextureAssetName(TEXT("body"), TEXT("body.png")), FString(TEXT("T_body")));
        TestEqual(TEXT("SPA texture assets use the Ts_ prefix"),
            MMDImportNames::MakeImportedTextureAssetName(TEXT("sphere"), TEXT("sphere.spa")), FString(TEXT("Ts_sphere")));
        TestEqual(TEXT("SPH texture assets use the Ts_ prefix case-insensitively"),
            MMDImportNames::MakeImportedTextureAssetName(TEXT("sphere"), TEXT("sphere.SPH")), FString(TEXT("Ts_sphere")));
        TestEqual(TEXT("PNG sphere references use the Ts_ prefix"),
            MMDImportNames::MakeImportedTextureAssetName(TEXT("sphere"), TEXT("sphere.png"), true), FString(TEXT("Ts_sphere")));
        TestEqual(TEXT("Existing texture prefixes are not duplicated"),
            MMDImportNames::MakeImportedTextureAssetName(TEXT("Ts_sphere"), TEXT("sphere.sph")), FString(TEXT("Ts_sphere")));
    }

    UMMDVmdImportOptions* DefaultOptions = NewObject<UMMDVmdImportOptions>();
    TestEqual(TEXT("VMD character default rate is 30 FPS"), DefaultOptions->CharacterBakeRate, EMMDSequencerFrameRate::Fps30);
    TestEqual(TEXT("VMD camera default rate is 60 FPS"), DefaultOptions->CameraFrameRate, EMMDSequencerFrameRate::Fps60);
    TestTrue(TEXT("VMD camera defaults to keyframe mode"), DefaultOptions->bCameraKeyframesOnly);
    TestFalse(TEXT("VMD expression split is disabled by default"), DefaultOptions->bSeparateMotionAndExpression);
    UMMDPmxImportOptions* DefaultPmxOptions = NewObject<UMMDPmxImportOptions>();
    TestEqual(TEXT("PMX asset type defaults to Character"), DefaultPmxOptions->AssetType, EMMDPmxAssetType::Character);
    TestTrue(TEXT("PMX morph import is enabled by default"), DefaultPmxOptions->bImportMorphTargets);
    TestTrue(TEXT("PMX IK asset creation is enabled by default"), DefaultPmxOptions->bCreateIKAsset);
    TestTrue(TEXT("PMX Rig binding creation is enabled by default"), DefaultPmxOptions->bCreateRigBinding);
    FString SampleRoot;
    if (!FParse::Value(FCommandLine::Get(), TEXT("MMDSampleRoot="), SampleRoot))
    {
        AddWarning(TEXT("MMDSampleRoot was not supplied; native asset integration check skipped"));
        return true;
    }
    FPaths::NormalizeDirectoryName(SampleRoot);

    FString PmxFile;
    FString MotionFile;
    FString CameraFile;
    if (!TestTrue(TEXT("Find sample PMX"), FindEditorSampleFile(SampleRoot, TEXT("model"), TEXT("pmx"), PmxFile)) ||
        !TestTrue(TEXT("Find deterministic IK sample motion VMD"), FindEditorSampleFile(SampleRoot, TEXT("motion"), TEXT("vmd"), MotionFile, TEXT("IK_モーション.vmd"))) ||
        !TestTrue(TEXT("Find sample camera VMD"), FindEditorSampleFile(SampleRoot, TEXT("camera"), TEXT("vmd"), CameraFile)))
    {
        return false;
    }

    FText Error;
    TArray<FString> Warnings;
    const double FixedCentimetersPerMmdUnit = MMD::FMMDCoordinateConverter{}.
        GetSettings().CentimetersPerMmdUnit;
    UPackage* MeshPackage = CreatePackage(TEXT("/Game/MMD2UnrealAutomation/SK_Sample"));
    UMMDPmxFactory* PmxFactory = NewObject<UMMDPmxFactory>();
    bool bFactoryCanceled = false;
    USkeletalMesh* Mesh = Cast<USkeletalMesh>(PmxFactory->ImportObject(
        USkeletalMesh::StaticClass(),
        MeshPackage,
        TEXT("SK_Sample"),
        RF_Public | RF_Standalone | RF_Transient,
        PmxFile,
        nullptr,
        bFactoryCanceled));
    if (!TestNotNull(*FString::Printf(TEXT("PMX creates USkeletalMesh: %s"), *Error.ToString()), Mesh))
    {
        return false;
    }
    // Validate the scale against the source model rather than a fixture-specific
    // world-space constant. PMX positions are in MMD units; the importer maps
    // source Y (up) to UE Z and multiplies it by the fixed converter scale.
    // Keeping this check tied to the parsed source catches a real converter
    // regression while allowing the sample model to change its authored pose.
    MMD::FMMDPmxModel ParsedPmx;
    const MMD::FMMDParseResult ParsedPmxResult = MMD::FMMDPmxParser::ParseFile(PmxFile, ParsedPmx);
    TestTrue(TEXT("Post-process validation reparses PMX metadata"), ParsedPmxResult.bSuccess);
    const FString CommentAssetName = TEXT("RM_") + Mesh->GetName();
    const FString CommentAssetPath = FPackageName::GetLongPackagePath(Mesh->GetOutermost()->GetName()) /
        CommentAssetName + TEXT(".") + CommentAssetName;
    UMMDTextAsset* CommentAsset = LoadObject<UMMDTextAsset>(nullptr, *CommentAssetPath, nullptr, LOAD_NoWarn);
    TestNotNull(TEXT("PMX creates RM_ comment text asset"), CommentAsset);
    if (CommentAsset && ParsedPmxResult.bSuccess)
    {
        FString ExpectedComment = ParsedPmx.CommentJP;
        if (!ParsedPmx.CommentEN.IsEmpty() && ParsedPmx.CommentEN != ParsedPmx.CommentJP)
        {
            if (!ExpectedComment.IsEmpty()) ExpectedComment += TEXT("\n\n");
            ExpectedComment += ParsedPmx.CommentEN;
        }
        TestEqual(TEXT("RM_ asset preserves author comments"), CommentAsset->Text, ExpectedComment);
    }
    MMD::FMMDNormalizedSkeleton ParsedSkeleton;
    const MMD::FMMDParseResult SkeletonResult = ParsedPmxResult.bSuccess
        ? MMD::FMMDNormalizedSkeleton::Build(ParsedPmx, ParsedSkeleton)
        : MMD::FMMDParseResult();
    TestTrue(TEXT("Post-process validation builds normalized skeleton"), SkeletonResult.bSuccess);
    double SourceMinUp = TNumericLimits<double>::Max();
    double SourceMaxUp = TNumericLimits<double>::Lowest();
    if (ParsedPmxResult.bSuccess && !ParsedPmx.Vertices.IsEmpty())
    {
        for (const MMD::FMMDPmxVertex& Vertex : ParsedPmx.Vertices)
        {
            const double SourceUp = static_cast<double>(Vertex.Position.Y);
            // A malformed optional vertex must not turn the semantic scale
            // check into NaN; the importer itself ignores non-finite source
            // positions when constructing render data.
            if (!FMath::IsFinite(SourceUp)) continue;
            SourceMinUp = FMath::Min(SourceMinUp, SourceUp);
            SourceMaxUp = FMath::Max(SourceMaxUp, SourceUp);
        }
    }
    const bool bHasSourceHeight = SourceMinUp <= SourceMaxUp;
    const double ExpectedHeightCm = bHasSourceHeight
        ? (SourceMaxUp - SourceMinUp) * FixedCentimetersPerMmdUnit
        : 0.0;
    const double ImportedHeightCm = Mesh->GetBounds().BoxExtent.Z * 2.0;
    AddInfo(FString::Printf(TEXT("MMD_HEIGHT_CHECK source_up=%.6f source_height_cm=%.6f imported_height_cm=%.6f scale_cm_per_mmd=%.6f"),
        SourceMinUp, ExpectedHeightCm, ImportedHeightCm, FixedCentimetersPerMmdUnit));
    TestTrue(TEXT("PMX import uses the fixed 8 cm per MMD unit scale"),
        FMath::IsNearlyEqual(FixedCentimetersPerMmdUnit, 8.0, KINDA_SMALL_NUMBER));
    const int32 PmxWarningCount = Warnings.Num();
    for (const FString& Warning : Warnings)
    {
        if (Warning.Contains(TEXT("morph"), ESearchCase::IgnoreCase))
        {
            AddInfo(FString::Printf(TEXT("MMD_MORPH_WARNING %s"), *Warning));
        }
    }
    TestNotNull(TEXT("PMX creates USkeleton"), Mesh->GetSkeleton());
    if (USkeleton* ImportedSkeleton = Mesh->GetSkeleton())
    {
        const FString ExpectedSkeletonPackage =
            FPackageName::GetLongPackagePath(Mesh->GetOutermost()->GetName()) /
            TEXT("Rig") / TEXT("SK_Sample_Skeleton");
        TestEqual(TEXT("PMX stores Skeleton in Rig folder"),
            ImportedSkeleton->GetOutermost()->GetName(), ExpectedSkeletonPackage);
    }
    TestTrue(TEXT("Skeletal mesh has renderable LOD"), Mesh->GetLODNum() > 0);
    TestTrue(TEXT("Skeletal mesh keeps materials"), Mesh->GetMaterials().Num() > 0);
    const FReferenceSkeleton& RefSkeleton = Mesh->GetRefSkeleton();
    TestEqual(TEXT("Imported root name"), RefSkeleton.GetBoneName(0), FName(TEXT("全ての親")));
    TestEqual(TEXT("Imported root parent"), RefSkeleton.GetParentIndex(0), INDEX_NONE);
    TestTrue(TEXT("Imported model height matches PMX source after 8 cm/MMD conversion"),
        bHasSourceHeight && FMath::IsNearlyEqual(ImportedHeightCm, ExpectedHeightCm, 1.0));
    const UMMDPmxImportData* ImportData = Cast<UMMDPmxImportData>(Mesh->GetAssetImportData());
    if (!TestNotNull(TEXT("PMX import metadata exists"), ImportData))
    {
        return false;
    }
    TestEqual(TEXT("PMX metadata scale"), ImportData->CentimetersPerMmdUnit, 8.0);
    TestEqual(TEXT("PMX metadata and UE bone counts agree"), ImportData->Bones.Num(), RefSkeleton.GetNum());

    const FSkeletalMeshLODModel* ImportedMorphLOD = nullptr;
    if (const FSkeletalMeshModel* ImportedModel = Mesh->GetImportedModel();
        ImportedModel && ImportedModel->LODModels.IsValidIndex(0))
    {
        ImportedMorphLOD = &ImportedModel->LODModels[0];
    }
    auto IsValidMorphTargetLOD0 = [ImportedMorphLOD](const UMorphTarget* MorphTarget)
    {
        if (!MorphTarget || !MorphTarget->HasDataForLOD(0) ||
            !MorphTarget->GetMorphLODModels().IsValidIndex(0) || !ImportedMorphLOD)
        {
            return false;
        }
        const FMorphTargetLODModel& MorphLOD = MorphTarget->GetMorphLODModels()[0];
        // UE5.8 PopulateDeltas stores the morph's input-delta count in
        // NumBaseMeshVerts, not the full base LOD vertex count.
        if (MorphLOD.Vertices.IsEmpty() || MorphLOD.SectionIndices.IsEmpty())
        {
            return false;
        }
        for (const int32 SectionIndex : MorphLOD.SectionIndices)
        {
            if (!ImportedMorphLOD->Sections.IsValidIndex(SectionIndex)) return false;
        }
        for (const FMorphTargetDelta& Delta : MorphLOD.Vertices)
        {
            if (Delta.SourceIdx >= static_cast<uint32>(ImportedMorphLOD->NumVertices))
            {
                return false;
            }
            bool bDeltaHasSection = false;
            for (const int32 SectionIndex : MorphLOD.SectionIndices)
            {
                const FSkelMeshSection& Section = ImportedMorphLOD->Sections[SectionIndex];
                const uint32 SectionBegin = static_cast<uint32>(Section.GetVertexBufferIndex());
                const uint32 SectionEnd = SectionBegin + static_cast<uint32>(Section.GetNumVertices());
                if (Delta.SourceIdx >= SectionBegin && Delta.SourceIdx < SectionEnd)
                {
                    bDeltaHasSection = true;
                    break;
                }
            }
            if (!bDeltaHasSection) return false;
        }
        return true;
    };

    TestTrue(TEXT("PMX creates morph target objects"), Mesh->GetMorphTargets().Num() > 0);
    int32 JapaneseMorphCount = 0;
    int32 MappedMorphCount = 0;
    int32 VertexMorphMetadataCount = 0;
    int32 PopulatedMorphCount = 0;
    bool bAllMorphObjectsAreValid = true;
    for (UMorphTarget* MorphTarget : Mesh->GetMorphTargets())
    {
        const bool bValid = IsValidMorphTargetLOD0(MorphTarget);
        TestTrue(TEXT("PMX vertex morph has valid non-empty LOD0 data"), bValid);
        bAllMorphObjectsAreValid &= bValid;
        if (bValid) ++PopulatedMorphCount;
        if (MorphTarget)
        {
            TestTrue(TEXT("PMX morph target is visible through FindMorphTarget"),
                Mesh->FindMorphTarget(MorphTarget->GetFName()) == MorphTarget);
        }
    }
    bool bAllMetadataMorphsAreVertex = true;
    for (const FMMDImportedMorph& Morph : ImportData->Morphs)
    {
        if (!Morph.SourceNameJP.IsEmpty()) ++JapaneseMorphCount;
        if (Morph.SourceType == static_cast<uint8>(MMD::EPmxMorphType::Vertex))
        {
            ++VertexMorphMetadataCount;
        }
        else
        {
            bAllMetadataMorphsAreVertex = false;
        }
        if (!Morph.SourceNameJP.IsEmpty() && Mesh->FindMorphTarget(Morph.AssetName)) ++MappedMorphCount;
    }
    AddInfo(FString::Printf(TEXT("MMD_MORPH_IMPORT_SUMMARY metadata=%d vertex_metadata=%d objects=%d populated=%d mapped=%d"),
        ImportData->Morphs.Num(), VertexMorphMetadataCount, Mesh->GetMorphTargets().Num(), PopulatedMorphCount, MappedMorphCount));
    int32 RenderMorphCount = 0;
    if (const FSkeletalMeshRenderData* RenderData = Mesh->GetResourceForRendering();
        RenderData && RenderData->LODRenderData.IsValidIndex(0))
    {
        RenderMorphCount = RenderData->LODRenderData[0].MorphTargetVertexInfoBuffers.GetNumMorphs();
    }
    AddInfo(FString::Printf(TEXT("MMD_MORPH_RENDER_SUMMARY objects=%d render_buffers=%d"),
        Mesh->GetMorphTargets().Num(), RenderMorphCount));
    TestEqual(TEXT("PMX render morph buffer count matches registered morph targets"),
        RenderMorphCount, Mesh->GetMorphTargets().Num());
    TestTrue(TEXT("PMX morph metadata has Japanese source names"), JapaneseMorphCount > 0);
    TestTrue(TEXT("PMX morph metadata contains only native Vertex morphs"), bAllMetadataMorphsAreVertex);
    TestEqual(TEXT("PMX metadata count matches registered morph target count"),
        ImportData->Morphs.Num(), Mesh->GetMorphTargets().Num());
    TestEqual(TEXT("PMX metadata count matches Vertex morph metadata count"),
        ImportData->Morphs.Num(), VertexMorphMetadataCount);
    TestTrue(TEXT("PMX every morph target has valid populated LOD0 data"), bAllMorphObjectsAreValid);
    TestTrue(TEXT("PMX morph target data is populated"), PopulatedMorphCount > 0);
    TestTrue(TEXT("PMX morph metadata maps to UE morph targets"), MappedMorphCount == ImportData->Morphs.Num());
    ValidateImportedMorphSpatialMapping(*this, TEXT("Initial import"), *Mesh, ParsedPmx, *ImportData);

    // Verify the actual serialized representation, not only the transient
    // registration list. This catches UE 5.8 builds that drop sparse morph
    // LOD data while saving or reloading a hand-built skeletal mesh.
    // Keep package name and filename aligned. UE custom skeletal-mesh
    // serialization uses the long package name for object references; loading
    // a /Game package from an unrelated /Temp filename drops derived links.
    UMMDPmxImportOptions* MorphRoundTripOptions = NewObject<UMMDPmxImportOptions>();
    MorphRoundTripOptions->bImportTextures = false;
    MorphRoundTripOptions->bCreateMaterials = false;
    MorphRoundTripOptions->bEnablePhysics = false;
    UPackage* MorphRoundTripPackage = CreatePackage(TEXT("/Game/MMD2UnrealAutomation/SK_MorphRoundTrip"));
    FText MorphRoundTripError;
    TArray<FString> MorphRoundTripWarnings;
    USkeletalMesh* MorphRoundTripMesh = FMMDPmxAssetImporter::Import(
        PmxFile, MorphRoundTripPackage, TEXT("SK_MorphRoundTrip"),
        RF_Public | RF_Standalone, *MorphRoundTripOptions, MorphRoundTripError, MorphRoundTripWarnings);
    TestNotNull(*FString::Printf(TEXT("PMX morph round-trip import: %s"), *MorphRoundTripError.ToString()), MorphRoundTripMesh);
    if (!MorphRoundTripMesh) return false;
    // Exercise both the first rebuild and reuse of its DDC entry before saving.
    // A freshly imported direct LOD previously reused the initial zero-morph
    // cache when the skeletal mesh editor changed a material slot.
    const int32 MorphCountBeforeMaterialEdit = MorphRoundTripMesh->GetMorphTargets().Num();
    TestTrue(TEXT("Material edit regression starts with morphs"), MorphCountBeforeMaterialEdit > 0);
    if (!TestTrue(TEXT("Material edit regression has a material slot"),
        !MorphRoundTripMesh->GetMaterials().IsEmpty())) return false;
    UMaterialInterface* OriginalMaterial = MorphRoundTripMesh->GetMaterials()[0].MaterialInterface;
    for (int32 EditIndex = 0; EditIndex < 2; ++EditIndex)
    {
        MorphRoundTripMesh->PreEditChange(nullptr);
        MorphRoundTripMesh->GetMaterials()[0].MaterialInterface = EditIndex == 0
            ? UMaterial::GetDefaultMaterial(MD_Surface) : OriginalMaterial;
        FPropertyChangedEvent MaterialChanged(
            FindFProperty<FProperty>(USkeletalMesh::StaticClass(), TEXT("Materials")),
            EPropertyChangeType::ValueSet);
        MorphRoundTripMesh->PostEditChangeProperty(MaterialChanged);
        FSkinnedAssetCompilingManager::Get().FinishCompilation({ MorphRoundTripMesh });
        TestEqual(TEXT("Material replacement preserves all morphs"),
            MorphRoundTripMesh->GetMorphTargets().Num(), MorphCountBeforeMaterialEdit);
        for (const UMorphTarget* Morph : MorphRoundTripMesh->GetMorphTargets())
        {
            TestTrue(TEXT("Material replacement preserves valid LOD0 morph data"),
                Morph && Morph->HasValidData() && Morph->HasDataForLOD(0));
        }
        if (const UMMDPmxImportData* RoundTripImportData =
            Cast<UMMDPmxImportData>(MorphRoundTripMesh->GetAssetImportData()))
        {
            ValidateImportedMorphSpatialMapping(*this, TEXT("Material replacement"),
                *MorphRoundTripMesh, ParsedPmx, *RoundTripImportData);
        }
    }
    // Persona wraps even a cancelled rename dialog in this scope and rebuilds
    // the mesh when it closes. Match that path rather than only RenameMorphTarget.
    {
        FScopedSkeletalMeshPostEditChange RenameDialogScope(MorphRoundTripMesh);
    }
    TestEqual(TEXT("Cancelled rename preserves all morphs"),
        MorphRoundTripMesh->GetMorphTargets().Num(), MorphCountBeforeMaterialEdit);
    if (MorphRoundTripMesh->GetMorphTargets().IsEmpty()) return false;
    UMorphTarget* RenamedMorph = MorphRoundTripMesh->GetMorphTargets()[0];
    const FName OriginalMorphName = RenamedMorph->GetFName();
    const FName RegressionMorphName(TEXT("MMD_MaterialRenameRegression"));
    for (int32 RenameIndex = 0; RenameIndex < 2; ++RenameIndex)
    {
        const FName TargetName = RenameIndex == 0 ? RegressionMorphName : OriginalMorphName;
        {
            FScopedSkeletalMeshPostEditChange RenameDialogScope(MorphRoundTripMesh);
            TestTrue(TEXT("Persona-style morph rename succeeds"),
                RenamedMorph->Rename(*TargetName.ToString(), nullptr));
        }
        TestEqual(TEXT("Morph rename preserves all morphs"),
            MorphRoundTripMesh->GetMorphTargets().Num(), MorphCountBeforeMaterialEdit);
        TestTrue(TEXT("Morph rename remains findable after rebuild"),
            MorphRoundTripMesh->FindMorphTarget(TargetName) == RenamedMorph);
        for (const UMorphTarget* Morph : MorphRoundTripMesh->GetMorphTargets())
        {
            TestTrue(TEXT("Morph rename preserves valid LOD0 data"),
                Morph && Morph->HasValidData() && Morph->HasDataForLOD(0));
        }
    }
    // Model Persona's live mesh-change listener during in-place Reimport.
    // Every published name index must refer to the current array, including
    // the temporary empty state before the new PMX morphs are materialized.
    int32 ReimportMeshChangeCallbacks = 0;
    const FDelegateHandle ReimportMeshChangedHandle =
        MorphRoundTripMesh->GetOnMeshChanged().AddLambda([&]()
        {
            ++ReimportMeshChangeCallbacks;
            const TArray<TObjectPtr<UMorphTarget>>& Morphs = MorphRoundTripMesh->GetMorphTargets();
            for (const TPair<FName, int32>& Entry : MorphRoundTripMesh->GetMorphTargetIndexMap())
            {
                const bool bValidIndex = Morphs.IsValidIndex(Entry.Value);
                TestTrue(TEXT("Reimport mesh-change callback has valid morph indices"), bValidIndex);
                if (bValidIndex)
                {
                    TestTrue(TEXT("Reimport morph index resolves the correct name"),
                        Morphs[Entry.Value] && Morphs[Entry.Value]->GetFName() == Entry.Key);
                }
            }
        });
    FText CoreReimportError;
    TArray<FString> CoreReimportWarnings;
    USkeletalMesh* CoreReimportResult = FMMDPmxCoreReimport::Reimport(
        PmxFile, *MorphRoundTripMesh, *MorphRoundTripOptions, CoreReimportError, CoreReimportWarnings);
    MorphRoundTripMesh->GetOnMeshChanged().Remove(ReimportMeshChangedHandle);
    if (!TestNotNull(*FString::Printf(TEXT("In-place core Reimport: %s"),
        *CoreReimportError.ToString()), CoreReimportResult)) return false;
    TestTrue(TEXT("Reimport exercised the live mesh-change callback"), ReimportMeshChangeCallbacks > 0);
    TestEqual(TEXT("In-place Reimport preserves PMX and SDEF morph count"),
        MorphRoundTripMesh->GetMorphTargets().Num(), MorphCountBeforeMaterialEdit);

    const FString MorphRoundTripFilename = FPackageName::LongPackageNameToFilename(
        MorphRoundTripPackage->GetName(), FPackageName::GetAssetPackageExtension());
    // Import creates this package in memory. Mark it fully loaded before the
    // explicit package save; otherwise a stale package file from an earlier
    // automation run can make UE reject the new asset as partially loaded.
    MorphRoundTripPackage->MarkAsFullyLoaded();
    MorphRoundTripMesh->ClearFlags(RF_Transient);
    for (UMorphTarget* MorphTarget : MorphRoundTripMesh->GetMorphTargets())
    {
        if (MorphTarget) MorphTarget->ClearFlags(RF_Transient);
    }
    FSavePackageArgs MorphSaveArgs;
    MorphSaveArgs.TopLevelFlags = RF_Public | RF_Standalone;
    if (USkeleton* MeshSkeleton = MorphRoundTripMesh->GetSkeleton())
    {
        const FString MorphSkeletonFilename = FPackageName::LongPackageNameToFilename(
            MeshSkeleton->GetOutermost()->GetName(), FPackageName::GetAssetPackageExtension());
        MeshSkeleton->ClearFlags(RF_Transient);
        MeshSkeleton->GetOutermost()->MarkAsFullyLoaded();
        TestTrue(TEXT("PMX skeleton package saves for morph round-trip"), UPackage::SavePackage(
            MeshSkeleton->GetOutermost(), MeshSkeleton, *MorphSkeletonFilename, MorphSaveArgs));
    }
    const bool bMorphSaved = UPackage::SavePackage(
        MorphRoundTripPackage, MorphRoundTripMesh, *MorphRoundTripFilename, MorphSaveArgs);
    TestTrue(TEXT("PMX morph package saves"), bMorphSaved);
    if (bMorphSaved)
    {
        MorphRoundTripPackage->MarkAsGarbage();
        MorphRoundTripMesh = nullptr;
        MorphRoundTripPackage = nullptr;
        CollectGarbage(GARBAGE_COLLECTION_KEEPFLAGS);
        if (UPackage* ReloadedPackage = LoadPackage(nullptr, *MorphRoundTripFilename, LOAD_None))
        {
            USkeletalMesh* ReloadedMesh = FindObject<USkeletalMesh>(ReloadedPackage, TEXT("SK_MorphRoundTrip"));
            TestNotNull(TEXT("PMX morph package reloads skeletal mesh"), ReloadedMesh);
            if (ReloadedMesh)
            {
                if (const UMMDPmxImportData* ReloadedImportData =
                    Cast<UMMDPmxImportData>(ReloadedMesh->GetAssetImportData()))
                {
                    ValidateImportedMorphSpatialMapping(
                        *this, TEXT("Saved reload"), *ReloadedMesh, ParsedPmx, *ReloadedImportData);
                }
                int32 ReloadedMorphObjects = 0;
                ForEachObjectWithOuter(ReloadedMesh, [&ReloadedMorphObjects](UObject* Object)
                {
                    if (Object && Object->IsA<UMorphTarget>()) ++ReloadedMorphObjects;
                });
                AddInfo(FString::Printf(TEXT("MMD_MORPH_RELOAD objects=%d list=%d"),
                    ReloadedMorphObjects, ReloadedMesh->GetMorphTargets().Num()));
                TestTrue(TEXT("Reloaded PMX mesh keeps morph targets"), ReloadedMesh->GetMorphTargets().Num() > 0);
                const FSkeletalMeshLODModel* ReloadedMorphLOD = nullptr;
                if (const FSkeletalMeshModel* ReloadedModel = ReloadedMesh->GetImportedModel();
                    ReloadedModel && ReloadedModel->LODModels.IsValidIndex(0))
                {
                    ReloadedMorphLOD = &ReloadedModel->LODModels[0];
                }
                auto IsValidReloadedMorphLOD0 = [ReloadedMorphLOD](const UMorphTarget* MorphTarget)
                {
                    if (!MorphTarget || !MorphTarget->HasDataForLOD(0) ||
                        !MorphTarget->GetMorphLODModels().IsValidIndex(0) || !ReloadedMorphLOD)
                    {
                        return false;
                    }
                    const FMorphTargetLODModel& MorphLOD = MorphTarget->GetMorphLODModels()[0];
                    // Validate against the persisted LOD bounds; NumBaseMeshVerts
                    // is PopulateDeltas' input-delta count in UE5.8.
                    if (MorphLOD.Vertices.IsEmpty() || MorphLOD.SectionIndices.IsEmpty())
                    {
                        return false;
                    }
                    for (const int32 SectionIndex : MorphLOD.SectionIndices)
                    {
                        if (!ReloadedMorphLOD->Sections.IsValidIndex(SectionIndex)) return false;
                    }
                    for (const FMorphTargetDelta& Delta : MorphLOD.Vertices)
                    {
                        if (Delta.SourceIdx >= static_cast<uint32>(ReloadedMorphLOD->NumVertices)) return false;
                        bool bDeltaHasSection = false;
                        for (const int32 SectionIndex : MorphLOD.SectionIndices)
                        {
                            const FSkelMeshSection& Section = ReloadedMorphLOD->Sections[SectionIndex];
                            const uint32 SectionBegin = static_cast<uint32>(Section.GetVertexBufferIndex());
                            const uint32 SectionEnd = SectionBegin + static_cast<uint32>(Section.GetNumVertices());
                            if (Delta.SourceIdx >= SectionBegin && Delta.SourceIdx < SectionEnd)
                            {
                                bDeltaHasSection = true;
                                break;
                            }
                        }
                        if (!bDeltaHasSection) return false;
                    }
                    return true;
                };
                TestEqual(TEXT("Reloaded PMX morph UObject count matches registered list"),
                    ReloadedMorphObjects, ReloadedMesh->GetMorphTargets().Num());
                bool bAllReloadedMorphsAreValid = true;
                for (UMorphTarget* MorphTarget : ReloadedMesh->GetMorphTargets())
                {
                    const bool bValid = IsValidReloadedMorphLOD0(MorphTarget);
                    TestTrue(TEXT("Reloaded PMX morph keeps valid non-empty LOD0 data"), bValid);
                    bAllReloadedMorphsAreValid &= bValid;
                    if (MorphTarget)
                    {
                        TestTrue(TEXT("Reloaded PMX morph remains visible through FindMorphTarget"),
                            ReloadedMesh->FindMorphTarget(MorphTarget->GetFName()) == MorphTarget);
                    }
                }
                TestTrue(TEXT("Every reloaded PMX morph retains valid LOD0 data"), bAllReloadedMorphsAreValid);
                TestEqual(TEXT("Reloaded PMX morph target count matches imported mesh"),
                    ReloadedMesh->GetMorphTargets().Num(), Mesh->GetMorphTargets().Num());
            }
        }
        else
        {
            AddError(TEXT("Saved PMX morph package could not be reloaded"));
        }
    }

    UMMDPmxImportOptions* NoMorphOptions = NewObject<UMMDPmxImportOptions>();
    NoMorphOptions->bImportTextures = false;
    NoMorphOptions->bCreateMaterials = false;
    NoMorphOptions->bImportMorphTargets = false;
    NoMorphOptions->bEnablePhysics = false;
    UPackage* NoMorphPackage = CreatePackage(TEXT("/Game/MMD2UnrealAutomation/SK_NoMorph"));
    FText NoMorphError;
    TArray<FString> NoMorphWarnings;
    USkeletalMesh* NoMorphMesh = FMMDPmxAssetImporter::Import(
        PmxFile, NoMorphPackage, TEXT("SK_NoMorph"), RF_Public | RF_Standalone | RF_Transient,
        *NoMorphOptions, NoMorphError, NoMorphWarnings);
    if (TestNotNull(*FString::Printf(TEXT("Disabled morph PMX import: %s"), *NoMorphError.ToString()), NoMorphMesh))
    {
        TestEqual(TEXT("Disabled morph import creates no UE MorphTargets"), NoMorphMesh->GetMorphTargets().Num(), 0);
        if (const UMMDPmxImportData* NoMorphData = Cast<UMMDPmxImportData>(NoMorphMesh->GetAssetImportData()))
        {
            TestEqual(TEXT("Disabled morph import writes no imported morph metadata"), NoMorphData->Morphs.Num(), 0);
        }
    }

    UMaterial* CanonicalMaster = nullptr;
    UMaterialInstanceConstant* ModelMaterialInstance = nullptr;
    bool bCheckedCanonicalMaterialGraph = false;
    for (int32 MaterialIndex = 0; MaterialIndex < Mesh->GetMaterials().Num(); ++MaterialIndex)
    {
        const FSkeletalMaterial& SkeletalMaterial = Mesh->GetMaterials()[MaterialIndex];
        UMaterialInterface* MaterialInterface = SkeletalMaterial.MaterialInterface;
        if (!TestNotNull(TEXT("PMX material slot is valid"), MaterialInterface)) continue;
        TestTrue(TEXT("PMX material instance is in Materials folder"),
            MaterialInterface->GetPathName().Contains(TEXT("/Materials/")));
        TestFalse(TEXT("PMX slot material instance stays outside MotherMat"),
            MaterialInterface->GetPathName().Contains(TEXT("/Materials/MotherMat/")));
        UMaterial* Master = MaterialInterface->GetMaterial();
        if (!TestNotNull(TEXT("PMX material has a master material"), Master)) continue;
        TestTrue(TEXT("PMX master material is in Materials/MotherMat"),
            Master->GetPathName().Contains(TEXT("/Materials/MotherMat/")));
        TestEqual(TEXT("PMX master material uses the MS_ prefix"), Master->GetName(),
            FString(TEXT("MS_") + Mesh->GetName()));
        TestEqual(TEXT("PMX master material uses masked blend"), Master->BlendMode, BLEND_Masked);
        TestTrue(TEXT("PMX master enables UE dither opacity mask"), Master->DitherOpacityMask);
        TestFalse(TEXT("PMX master material defaults to single-sided"), Master->TwoSided);
        if (!CanonicalMaster)
        {
            CanonicalMaster = Master;
        }
        else
        {
            TestTrue(TEXT("All PMX slots share one unique MS_ master material"), CanonicalMaster == Master);
        }
        if (UMaterialInstanceConstant* MaterialInstance = Cast<UMaterialInstanceConstant>(MaterialInterface))
        {
            TestTrue(TEXT("PMX material instance uses the Mi_ prefix"),
                MaterialInstance->GetName().StartsWith(TEXT("Mi_")));
            TestEqual(TEXT("PMX material instance name contains model and slot"), MaterialInstance->GetName(),
                FString(TEXT("Mi_") + Mesh->GetName() + TEXT("_") + SkeletalMaterial.MaterialSlotName.ToString()));
            UMaterialInstanceConstant* ParentInstance = Cast<UMaterialInstanceConstant>(MaterialInstance->Parent);
            TestNotNull(TEXT("PMX material instance has an MSi_ parent instance"), ParentInstance);
            if (ParentInstance)
            {
                TestTrue(TEXT("PMX model material instance uses the MSi_ prefix"),
                    ParentInstance->GetName().StartsWith(TEXT("MSi_")));
                TestEqual(TEXT("PMX model material instance name contains the model name"),
                    ParentInstance->GetName(), FString(TEXT("MSi_") + Mesh->GetName()));
                TestTrue(TEXT("PMX model material instance is in Materials/MotherMat"),
                    ParentInstance->GetPathName().Contains(TEXT("/Materials/MotherMat/")));
                TestTrue(TEXT("PMX model material instance is based directly on the MS_ master"),
                    ParentInstance->Parent == Master);
                TestFalse(TEXT("PMX model material instance does not override TwoSided"),
                    ParentInstance->BasePropertyOverrides.bOverride_TwoSided);
                TestFalse(TEXT("PMX model material instance remains single-sided"),
                    ParentInstance->IsTwoSided());
                if (!ModelMaterialInstance)
                {
                    ModelMaterialInstance = ParentInstance;
                }
                else
                {
                    TestTrue(TEXT("All PMX slots share one MSi_ model instance"),
                        ModelMaterialInstance == ParentInstance);
                }
            }
            const bool bExpectedTwoSided = ParsedPmx.Materials.IsValidIndex(MaterialIndex) &&
                ((ParsedPmx.Materials[MaterialIndex].DrawFlags & 0x01u) != 0);
            TestEqual(TEXT("PMX child TwoSided override flag matches DrawFlag::DoubleSided"),
                MaterialInstance->BasePropertyOverrides.bOverride_TwoSided, bExpectedTwoSided);
            TestEqual(TEXT("PMX child TwoSided value matches DrawFlag::DoubleSided"),
                MaterialInstance->BasePropertyOverrides.TwoSided, bExpectedTwoSided);
            TestEqual(TEXT("PMX child effective TwoSided state matches DrawFlag::DoubleSided"),
                MaterialInstance->IsTwoSided(), bExpectedTwoSided);
        }
        else
        {
            AddError(TEXT("PMX material slot is not a constant material instance"));
        }
        if (!bCheckedCanonicalMaterialGraph)
        {
            const FExpressionInput* BaseColorInput = Master->GetExpressionInputForProperty(MP_BaseColor);
            const FExpressionInput* OpacityInput = Master->GetExpressionInputForProperty(MP_Opacity);
            const FExpressionInput* OpacityMaskInput = Master->GetExpressionInputForProperty(MP_OpacityMask);
            TestNotNull(TEXT("PMX master base color is connected"), BaseColorInput);
            TestTrue(TEXT("PMX master base color uses generated graph"), BaseColorInput && BaseColorInput->Expression != nullptr);
            TestNotNull(TEXT("PMX master opacity input exists"), OpacityInput);
            TestTrue(TEXT("PMX master opacity is connected"), OpacityInput && OpacityInput->Expression != nullptr);
            TestNotNull(TEXT("PMX master opacity mask is connected"), OpacityMaskInput);
            TestTrue(TEXT("PMX master opacity mask uses generated graph"), OpacityMaskInput && OpacityMaskInput->Expression != nullptr);
            const UMaterialExpressionMaterialFunctionCall* FunctionCall = BaseColorInput
                ? Cast<UMaterialExpressionMaterialFunctionCall>(BaseColorInput->Expression)
                : nullptr;
            TestNotNull(TEXT("PMX master is driven by its material function"), FunctionCall);
            TestEqual(TEXT("PMX master contains only the material-function call"), Master->GetExpressions().Num(), 1);
            TestTrue(TEXT("PMX master opacity and opacity mask share the function call"),
                FunctionCall && OpacityInput && OpacityMaskInput &&
                OpacityInput->Expression == FunctionCall && OpacityMaskInput->Expression == FunctionCall);
            const FExpressionInput* SpecularInput = Master->GetExpressionInputForProperty(MP_Specular);
            TestNotNull(TEXT("PMX master specular input exists"), SpecularInput);
            const TArray<EMaterialProperty> ForwardedProperties = {
                MP_BaseColor, MP_Metallic, MP_Roughness, MP_Specular, MP_EmissiveColor,
                MP_Normal, MP_Anisotropy, MP_Opacity, MP_OpacityMask, MP_WorldPositionOffset
            };
            for (const EMaterialProperty Property : ForwardedProperties)
            {
                const FExpressionInput* Input = Master->GetExpressionInputForProperty(Property);
                TestTrue(*FString::Printf(TEXT("PMX master property %d is forwarded by the function call"),
                    static_cast<int32>(Property)), Input && Input->Expression == FunctionCall);
            }
            const FExpressionInput* WPOInput = Master->GetExpressionInputForProperty(MP_WorldPositionOffset);
            TestNotNull(TEXT("PMX master WPO input exists"), WPOInput);
            TestTrue(TEXT("PMX master WPO is driven by generated graph"),
                WPOInput && WPOInput->Expression != nullptr);
            bCheckedCanonicalMaterialGraph = true;
        }
        for (UMaterialExpression* Expression : Master->GetExpressions())
        {
            TestFalse(TEXT("PMX material graph has no DitherTemporalAA expression dependency"),
                Expression && Expression->GetClass()->GetName().Contains(TEXT("DitherTemporalAA")));
        }
    }
    TestNotNull(TEXT("PMX creates one unique MS_ master material"), CanonicalMaster);
    TestNotNull(TEXT("PMX creates one model-level MSi_ instance"), ModelMaterialInstance);

    const FSkeletalMeshRenderData* RenderData = Mesh->GetResourceForRendering();
    bool bFoundFrontFacingTriangle = false;
    if (RenderData && RenderData->LODRenderData.Num() > 0)
    {
        const FSkeletalMeshLODRenderData& LOD = RenderData->LODRenderData[0];
        const FRawStaticIndexBuffer16or32Interface* IndexBuffer = LOD.MultiSizeIndexContainer.GetIndexBuffer();
        const uint32 VertexCount = LOD.StaticVertexBuffers.PositionVertexBuffer.GetNumVertices();
        if (IndexBuffer && IndexBuffer->Num() >= 3)
        {
            for (int32 Index = 0; Index + 2 < IndexBuffer->Num(); Index += 3)
            {
                const uint32 A = IndexBuffer->Get(Index);
                const uint32 B = IndexBuffer->Get(Index + 1);
                const uint32 C = IndexBuffer->Get(Index + 2);
                if (A >= VertexCount || B >= VertexCount || C >= VertexCount) continue;
                const FVector3f P0 = LOD.StaticVertexBuffers.PositionVertexBuffer.VertexPosition(A);
                const FVector3f P1 = LOD.StaticVertexBuffers.PositionVertexBuffer.VertexPosition(B);
                const FVector3f P2 = LOD.StaticVertexBuffers.PositionVertexBuffer.VertexPosition(C);
                const FVector3f Cross = FVector3f::CrossProduct(P1 - P0, P2 - P0);
                if (Cross.SizeSquared() < KINDA_SMALL_NUMBER) continue;
                const FVector4f TangentZ = LOD.StaticVertexBuffers.StaticMeshVertexBuffer.VertexTangentZ(A);
                const FVector3f Normal(TangentZ.X, TangentZ.Y, TangentZ.Z);
                if (FVector3f::DotProduct(Cross.GetSafeNormal(), Normal.GetSafeNormal()) > 0.0f)
                {
                    bFoundFrontFacingTriangle = true;
                    break;
                }
            }
        }
    }
    TestTrue(TEXT("PMX rendered triangle winding agrees with imported normals"), bFoundFrontFacingTriangle);

    const FString RetargetBasePath = FPackageName::GetLongPackagePath(Mesh->GetOutermost()->GetName());
    const FString RigBasePath = RetargetBasePath / TEXT("Rig");
    const FString IKRigPath = RigBasePath / TEXT("IKR_SK_Sample.IKR_SK_Sample");
    UIKRigDefinition* IKRig = LoadObject<UIKRigDefinition>(nullptr, *IKRigPath, nullptr, LOAD_NoWarn);
    TestNotNull(TEXT("PMX creates exact-path IK Rig"), IKRig);
    if (IKRig)
    {
        TestEqual(TEXT("IK Rig is stored in Rig folder"), IKRig->GetOutermost()->GetName(), RigBasePath / TEXT("IKR_SK_Sample"));
        if (UIKRigController* IKRigController = UIKRigController::GetController(IKRig))
        {
            TestEqual(TEXT("IK Rig references imported mesh"), IKRigController->GetSkeletalMesh(), Mesh);
            TestTrue(TEXT("IK Rig has retarget root"), IKRigController->GetRetargetRoot() != NAME_None);
            const FName RetargetRoot = IKRigController->GetRetargetRoot();
            const int32 Hip = ParsedSkeleton.FindBySemantic(EMMDBoneSemantic::Pelvis);
            const int32 Center = ParsedSkeleton.FindBySemantic(EMMDBoneSemantic::Center);
            const int32 ExpectedHip = Hip != INDEX_NONE ? Hip : Center;
            TestEqual(TEXT("IK Rig uses anatomical pelvis with center fallback"), RetargetRoot,
                ParsedSkeleton.Bones[ExpectedHip].AssetName);
            if (RetargetRoot != NAME_None)
            {
                const FReferenceSkeleton& RetargetSkeleton = Mesh->GetRefSkeleton();
                const int32 RootIndex = RetargetSkeleton.FindBoneIndex(RetargetRoot);
                TArray<FTransform> ComponentPose;
                ComponentPose.SetNum(RetargetSkeleton.GetNum());
                for (int32 BoneIndex = 0; BoneIndex < RetargetSkeleton.GetNum(); ++BoneIndex)
                {
                    const int32 ParentIndex = RetargetSkeleton.GetParentIndex(BoneIndex);
                    ComponentPose[BoneIndex] = ParentIndex == INDEX_NONE
                        ? RetargetSkeleton.GetRefBonePose()[BoneIndex]
                        : RetargetSkeleton.GetRefBonePose()[BoneIndex] * ComponentPose[ParentIndex];
                }
                TestTrue(TEXT("IK Rig retarget root is visibly above ground"),
                    RootIndex != INDEX_NONE && ComponentPose.IsValidIndex(RootIndex) && ComponentPose[RootIndex].GetLocation().Z > 1.0f);
            }
            TestTrue(TEXT("IK Rig has common humanoid chain"), IKRigController->GetRetargetChains().Num() > 0);
            const FReferenceSkeleton& RetargetSkeleton = Mesh->GetRefSkeleton();
            int32 TwistBoneCount = 0;
            for (int32 BoneIndex = 0; BoneIndex < RetargetSkeleton.GetNum(); ++BoneIndex)
            {
                const FName BoneName = RetargetSkeleton.GetBoneName(BoneIndex);
                if (!BoneName.ToString().Contains(TEXT("捩"))) continue;

                ++TwistBoneCount;
                TestTrue(FString::Printf(TEXT("IK Rig excludes twist bone '%s' from every solver"),
                    *BoneName.ToString()), IKRigController->GetBoneExcluded(BoneName));
            }
            AddInfo(FString::Printf(TEXT("IK Rig verified %d twist bones whose names contain 捩"), TwistBoneCount));
            for (const FBoneChain& Chain : IKRigController->GetRetargetChains())
            {
                const int32 StartIndex = RetargetSkeleton.FindBoneIndex(Chain.StartBone.BoneName);
                int32 EndIndex = RetargetSkeleton.FindBoneIndex(Chain.EndBone.BoneName);
                bool bEndDescendsFromStart = StartIndex != INDEX_NONE && EndIndex != INDEX_NONE;
                while (bEndDescendsFromStart && EndIndex != StartIndex && EndIndex != INDEX_NONE)
                {
                    EndIndex = RetargetSkeleton.GetParentIndex(EndIndex);
                }
                bEndDescendsFromStart &= EndIndex == StartIndex;
                TestTrue(FString::Printf(TEXT("IK Rig chain %s end descends from start"), *Chain.ChainName.ToString()),
                    bEndDescendsFromStart);
            }
        }
    }
    const FString RetargeterPath = RetargetBasePath / TEXT("RTG_SK_Sample.RTG_SK_Sample");
    const UIKRetargeter* Retargeter = LoadObject<UIKRetargeter>(nullptr, *RetargeterPath, nullptr, LOAD_NoWarn);
    TestNull(TEXT("PMX import does not create an IK Retargeter"), Retargeter);
    const FString ControlRigPath = RigBasePath / TEXT("CR_SK_Sample.CR_SK_Sample");
    UControlRigBlueprint* ControlRig = LoadObject<UControlRigBlueprint>(
        nullptr, *ControlRigPath, nullptr, LOAD_NoWarn);
    TestNotNull(TEXT("PMX creates exact-path Control Rig"), ControlRig);
    if (ControlRig)
    {
        int32 HierarchyFingerControlCount = 0;
        TestEqual(TEXT("Control Rig preview mesh is the imported mesh"), ControlRig->GetPreviewMesh(), Mesh);
        URigHierarchy* RigHierarchy = ControlRig->GetHierarchy();
        TestNotNull(TEXT("Control Rig owns a hierarchy"), RigHierarchy);
        if (RigHierarchy)
        {
            const TArray<FRigElementKey> Controls = RigHierarchy->GetAllKeys(true, ERigElementType::Control);
            TestTrue(TEXT("Control Rig exposes semantic animation controls"), Controls.Num() > 0);
            TestTrue(TEXT("Control Rig exposes CTRL_Center"),
                RigHierarchy->Contains(FRigElementKey(TEXT("CTRL_Center"), ERigElementType::Control)));
            TestTrue(TEXT("Control Rig exposes left leg IK"),
                RigHierarchy->Contains(FRigElementKey(TEXT("CTRL_LegIK_L"), ERigElementType::Control)));
            TestTrue(TEXT("Control Rig exposes right leg IK"),
                RigHierarchy->Contains(FRigElementKey(TEXT("CTRL_LegIK_R"), ERigElementType::Control)));
            TestTrue(TEXT("Control Rig exposes left leg angle"),
                RigHierarchy->Contains(FRigElementKey(TEXT("CTRL_LegAngle_L"), ERigElementType::Control)));
            TestTrue(TEXT("Control Rig exposes right leg angle"),
                RigHierarchy->Contains(FRigElementKey(TEXT("CTRL_LegAngle_R"), ERigElementType::Control)));
            TestTrue(TEXT("Control Rig exposes left toe rotation control"),
                RigHierarchy->Contains(FRigElementKey(TEXT("CTRL_Toe_L"), ERigElementType::Control)));
            TestTrue(TEXT("Control Rig exposes right toe rotation control"),
                RigHierarchy->Contains(FRigElementKey(TEXT("CTRL_Toe_R"), ERigElementType::Control)));
            TestFalse(TEXT("Control Rig removes left knee pole"),
                RigHierarchy->Contains(FRigElementKey(TEXT("CTRL_KneePole_L"), ERigElementType::Control)));
            TestFalse(TEXT("Control Rig removes right knee pole"),
                RigHierarchy->Contains(FRigElementKey(TEXT("CTRL_KneePole_R"), ERigElementType::Control)));
            TestTrue(TEXT("Control Rig exposes the MMD face panel"),
                RigHierarchy->Contains(FRigElementKey(TEXT("CTRL_FacePanel"), ERigElementType::Control)));
            TestTrue(TEXT("Control Rig exposes the first face expression curve"),
                RigHierarchy->Contains(FRigElementKey(TEXT("まばたき"), ERigElementType::Curve)));

            auto TestControlShape = [&](const FName& ControlName, const TCHAR* ExpectedShape,
                const FVector& ExpectedScale, const FRotator& ExpectedRotation,
                const FVector& ExpectedTranslation)
            {
                const FRigElementKey Key(ControlName, ERigElementType::Control);
                const bool bExists = !ControlName.IsNone() && RigHierarchy->Contains(Key);
                TestTrue(FString::Printf(TEXT("Control Rig contains shape control '%s'"), *ControlName.ToString()), bExists);
                if (!bExists) return;

                const FRigControlSettings Settings = RigHierarchy->MakeControlSettings(RigHierarchy->Find<FRigControlElement>(Key));
                TestTrue(FString::Printf(TEXT("Control Rig '%s' uses shape '%s'"),
                    *ControlName.ToString(), ExpectedShape), Settings.ShapeName == FName(ExpectedShape));
                const FTransform ShapeTransform = RigHierarchy->GetLocalControlShapeTransform(Key, true);
                TestTrue(FString::Printf(TEXT("Control Rig '%s' shape scale matches"), *ControlName.ToString()),
                    ShapeTransform.GetScale3D().Equals(ExpectedScale, 0.01f));
                TestTrue(FString::Printf(TEXT("Control Rig '%s' shape rotation matches"), *ControlName.ToString()),
                    ShapeTransform.GetRotation().Equals(ExpectedRotation.Quaternion(), 0.001f));
                TestTrue(FString::Printf(TEXT("Control Rig '%s' shape translation matches"), *ControlName.ToString()),
                    ShapeTransform.GetTranslation().Equals(ExpectedTranslation, 0.01f));
            };

            auto TestControlColor = [&](const FName& ControlName, const FLinearColor& ExpectedColor)
            {
                const FRigElementKey Key(ControlName, ERigElementType::Control);
                const FRigControlElement* Control = RigHierarchy->Find<FRigControlElement>(Key);
                TestTrue(FString::Printf(TEXT("Control Rig contains color control '%s'"), *ControlName.ToString()),
                    Control != nullptr);
                if (!Control) return;
                TestTrue(FString::Printf(TEXT("Control Rig '%s' shape color matches"), *ControlName.ToString()),
                    RigHierarchy->MakeControlSettings(Control).ShapeColor.Equals(ExpectedColor, 0.001f));
            };

            auto TestControlParent = [&](const FName& ControlName, const FName& ExpectedParent)
            {
                const FRigElementKey Key(ControlName, ERigElementType::Control);
                const FRigControlElement* Control = RigHierarchy->Find<FRigControlElement>(Key);
                TestTrue(FString::Printf(TEXT("Control Rig contains parent-check control '%s'"), *ControlName.ToString()),
                    Control != nullptr);
                if (!Control) return;
                TestEqual(FString::Printf(TEXT("Control Rig '%s' parent matches"), *ControlName.ToString()),
                    RigHierarchy->GetFirstParent(Key).Name, ExpectedParent);
            };

            auto TestRotationOnlyControl = [&](const FName& ControlName)
            {
                const FRigElementKey Key(ControlName, ERigElementType::Control);
                const FRigControlElement* Control = RigHierarchy->Find<FRigControlElement>(Key);
                TestTrue(FString::Printf(TEXT("Control Rig contains rotation-only control '%s'"), *ControlName.ToString()),
                    Control != nullptr);
                if (!Control) return;
                TestEqual(FString::Printf(TEXT("Control Rig '%s' exposes rotation only"), *ControlName.ToString()),
                    RigHierarchy->MakeControlSettings(Control).ControlType, ERigControlType::Rotator);
            };

            auto TestTransformControl = [&](const FName& ControlName)
            {
                const FRigElementKey Key(ControlName, ERigElementType::Control);
                const FRigControlElement* Control = RigHierarchy->Find<FRigControlElement>(Key);
                TestTrue(FString::Printf(TEXT("Control Rig contains transform control '%s'"), *ControlName.ToString()),
                    Control != nullptr);
                if (!Control) return;
                TestEqual(FString::Printf(TEXT("Control Rig '%s' exposes a movable transform"), *ControlName.ToString()),
                    RigHierarchy->MakeControlSettings(Control).ControlType, ERigControlType::EulerTransform);
            };

            auto TestEyeRotationLimits = [&](const FName& ControlName)
            {
                const FRigElementKey Key(ControlName, ERigElementType::Control);
                const FRigControlElement* Control = RigHierarchy->Find<FRigControlElement>(Key);
                TestTrue(FString::Printf(TEXT("Control Rig contains eye-rotation control '%s'"), *ControlName.ToString()),
                    Control != nullptr);
                if (!Control) return;

                const FRigControlSettings Settings = RigHierarchy->MakeControlSettings(Control);
                TestEqual(FString::Printf(TEXT("Control Rig '%s' uses a rotation-only control"), *ControlName.ToString()),
                    Settings.ControlType, ERigControlType::Rotator);
                TestEqual(FString::Printf(TEXT("Control Rig '%s' has three local rotation limit channels"), *ControlName.ToString()),
                    Settings.LimitEnabled.Num(), 3);
                if (Settings.LimitEnabled.Num() != 3) return;

                TestTrue(FString::Printf(TEXT("Control Rig '%s' leaves local rotation X free"), *ControlName.ToString()),
                    Settings.LimitEnabled[0].IsOff());
                TestTrue(FString::Printf(TEXT("Control Rig '%s' locks local rotation Y"), *ControlName.ToString()),
                    Settings.LimitEnabled[1].bMinimum && Settings.LimitEnabled[1].bMaximum);
                TestTrue(FString::Printf(TEXT("Control Rig '%s' leaves local rotation Z free"), *ControlName.ToString()),
                    Settings.LimitEnabled[2].IsOff());

                const FTransform Minimum = Settings.MinimumValue.GetAsTransform(
                    Settings.ControlType, Settings.PrimaryAxis);
                const FTransform Maximum = Settings.MaximumValue.GetAsTransform(
                    Settings.ControlType, Settings.PrimaryAxis);
                TestTrue(FString::Printf(TEXT("Control Rig '%s' locks local rotation Y to zero"), *ControlName.ToString()),
                    FMath::IsNearlyZero(Minimum.GetRotation().Rotator().Yaw) &&
                    FMath::IsNearlyZero(Maximum.GetRotation().Rotator().Yaw));
            };

            const float ExpectedShapeScale = FMath::Clamp(
                static_cast<float>(Mesh->GetImportedBounds().SphereRadius * 0.035), 1.5f, 8.0f);
            TestControlShape(FName(TEXT("CTRL_Root")), TEXT("Arrow4_Thick"), FVector(12.0f, 12.0f, 1.0f),
                FRotator::ZeroRotator, FVector::ZeroVector);
            TestControlShape(FName(TEXT("CTRL_Center")), TEXT("Arrow4_Thick"), FVector(6.0f),
                FRotator::ZeroRotator, FVector::ZeroVector);
            TestControlShape(FName(TEXT("CTRL_Groove")), TEXT("Star4_Thick"), FVector(6.0f),
                FRotator::ZeroRotator, FVector(0.0f, 0.0f, 8.0f));
            TestControlColor(FName(TEXT("CTRL_Groove")), FLinearColor(FColor::Purple));
            TestControlShape(FName(TEXT("CTRL_Pelvis")), TEXT("Circle_Thick"), FVector(4.0f),
                FRotator::ZeroRotator, FVector(0.0f, 0.0f, -5.0f));
            TestControlColor(FName(TEXT("CTRL_Pelvis")), FLinearColor::Green);
            TestControlShape(FName(TEXT("CTRL_Eye_L")), TEXT("Arrow_Thick"), FVector(0.5f, 1.0f, 1.0f),
                FRotator::MakeFromEuler(FVector(0.0f, 0.0f, 180.0f)), FVector(0.0f, 12.0f, 0.0f));
            TestControlShape(FName(TEXT("CTRL_Eye_R")), TEXT("Arrow_Thick"), FVector(0.5f, 1.0f, 1.0f),
                FRotator::MakeFromEuler(FVector(0.0f, 0.0f, 180.0f)), FVector(0.0f, 12.0f, 0.0f));
            TestControlShape(FName(TEXT("CTRL_Head")), TEXT("Sphere_Thick"), FVector(3.0f),
                FRotator::ZeroRotator, FVector(0.0f, 0.0f, 10.0f));
            TestControlColor(FName(TEXT("CTRL_Head")), FLinearColor(FColor::Purple));
            TestControlShape(FName(TEXT("CTRL_Shoulder_L")), TEXT("Circle_Thick"), FVector(1.5f),
                FRotator::MakeFromEuler(FVector(0.0f, 90.0f, 0.0f)), FVector(5.0f, 0.0f, 0.0f));
            TestControlShape(FName(TEXT("CTRL_Shoulder_R")), TEXT("Circle_Thick"), FVector(1.5f),
                FRotator::MakeFromEuler(FVector(0.0f, 90.0f, 0.0f)), FVector(-5.0f, 0.0f, 0.0f));
            TestControlShape(FName(TEXT("CTRL_HandIK_L")), TEXT("Box_Thick"), FVector(ExpectedShapeScale * 0.5f),
                FRotator::ZeroRotator, FVector::ZeroVector);
            TestControlShape(FName(TEXT("CTRL_HandIK_R")), TEXT("Box_Thick"), FVector(ExpectedShapeScale * 0.5f),
                FRotator::ZeroRotator, FVector::ZeroVector);
            TestControlShape(FName(TEXT("CTRL_LegIK_L")), TEXT("Box_Thick"), FVector(ExpectedShapeScale * 0.5f),
                FRotator::ZeroRotator, FVector::ZeroVector);
            TestControlShape(FName(TEXT("CTRL_LegIK_R")), TEXT("Box_Thick"), FVector(ExpectedShapeScale * 0.5f),
                FRotator::ZeroRotator, FVector::ZeroVector);
            TestControlShape(FName(TEXT("CTRL_LegAngle_L")), TEXT("Arrow_Solid"), FVector(1.0f, 3.0f, 3.0f),
                FRotator::MakeFromEuler(FVector(-100.0f, 0.0f, 0.0f)), FVector(0.0f, 10.0f, -20.0f));
            TestControlShape(FName(TEXT("CTRL_LegAngle_R")), TEXT("Arrow_Solid"), FVector(1.0f, 3.0f, 3.0f),
                FRotator::MakeFromEuler(FVector(-100.0f, 0.0f, 0.0f)), FVector(0.0f, 10.0f, -20.0f));
            TestControlShape(FName(TEXT("CTRL_Toe_L")), TEXT("Circle_Solid"), FVector(0.8f),
                FRotator::ZeroRotator, FVector::ZeroVector);
            TestControlShape(FName(TEXT("CTRL_Toe_R")), TEXT("Circle_Solid"), FVector(0.8f),
                FRotator::ZeroRotator, FVector::ZeroVector);
            TestControlShape(FName(TEXT("CTRL_ElbowPole_L")), TEXT("Diamond_Thick"), FVector(1.0f),
                FRotator::ZeroRotator, FVector::ZeroVector);
            TestControlShape(FName(TEXT("CTRL_ElbowPole_R")), TEXT("Diamond_Thick"), FVector(1.0f),
                FRotator::ZeroRotator, FVector::ZeroVector);

            auto TestControlInitialTransformPosition = [&](const FName& ControlName, const FVector& ExpectedPosition)
            {
                const FRigElementKey Key(ControlName, ERigElementType::Control);
                const FRigControlElement* Control = RigHierarchy->Find<FRigControlElement>(Key);
                TestTrue(FString::Printf(TEXT("Control Rig contains initial-value control '%s'"), *ControlName.ToString()),
                    Control != nullptr);
                if (!Control) return;
                const FRigControlSettings InitialSettings = RigHierarchy->MakeControlSettings(Control);
                const FTransform InitialTransform = RigHierarchy->GetInitialControlValue(RigHierarchy->GetIndex(Key)).GetAsTransform(
                    InitialSettings.ControlType, InitialSettings.PrimaryAxis);
                TestTrue(FString::Printf(TEXT("Control Rig '%s' initial position matches"), *ControlName.ToString()),
                    InitialTransform.GetLocation().Equals(ExpectedPosition, 0.01f));
            };
            TestControlInitialTransformPosition(FName(TEXT("CTRL_ElbowPole_L")), FVector(0.0f, 30.0f, 5.0f));
            TestControlInitialTransformPosition(FName(TEXT("CTRL_ElbowPole_R")), FVector(0.0f, 30.0f, 5.0f));
            TestControlParent(FName(TEXT("CTRL_HandIK_L")), FName(TEXT("CTRL_UpperChest")));
            TestControlParent(FName(TEXT("CTRL_HandIK_R")), FName(TEXT("CTRL_UpperChest")));
            TestControlParent(FName(TEXT("CTRL_ElbowPole_L")), FName(TEXT("CTRL_Shoulder_L")));
            TestControlParent(FName(TEXT("CTRL_ElbowPole_R")), FName(TEXT("CTRL_Shoulder_R")));
            TestControlParent(FName(TEXT("CTRL_Toe_L")), FName(TEXT("CTRL_LegIK_L")));
            TestControlParent(FName(TEXT("CTRL_Toe_R")), FName(TEXT("CTRL_LegIK_R")));
            TestRotationOnlyControl(FName(TEXT("CTRL_Shoulder_L")));
            TestRotationOnlyControl(FName(TEXT("CTRL_Shoulder_R")));
            TestTransformControl(FName(TEXT("CTRL_HandIK_L")));
            TestTransformControl(FName(TEXT("CTRL_HandIK_R")));
            TestRotationOnlyControl(FName(TEXT("CTRL_Toe_L")));
            TestRotationOnlyControl(FName(TEXT("CTRL_Toe_R")));

            FName LeftFingerControl;
            FName RightFingerControl;
            int32 FaceSliderCount = 0;
            int32 FaceLabelCount = 0;
            bool bAllFaceSlidersValid = true;
            bool bAllFaceLabelsValid = true;
            bool bAllFaceLabelLayoutsValid = true;
            bool bAllFaceSliderLayoutsValid = true;
            for (const FRigElementKey& Control : Controls)
            {
                const FString Name = Control.Name.ToString();
                HierarchyFingerControlCount += Name.StartsWith(TEXT("CTRL_Thumb_")) ||
                    Name.StartsWith(TEXT("CTRL_Index_")) || Name.StartsWith(TEXT("CTRL_Middle_")) ||
                    Name.StartsWith(TEXT("CTRL_Ring_")) || Name.StartsWith(TEXT("CTRL_Pinky_")) ? 1 : 0;
                if (Name.Contains(TEXT("Thumb_")) && Name.EndsWith(TEXT("_L")) && LeftFingerControl.IsNone())
                {
                    LeftFingerControl = Control.Name;
                }
                if (Name.Contains(TEXT("Thumb_")) && Name.EndsWith(TEXT("_R")) && RightFingerControl.IsNone())
                {
                    RightFingerControl = Control.Name;
                }
                if (Name.StartsWith(TEXT("CTRL_Face_")))
                {
                    ++FaceSliderCount;
                    const FRigControlElement* FaceControl = RigHierarchy->Find<FRigControlElement>(Control);
                    const FRigControlSettings FaceControlSettings = FaceControl
                        ? RigHierarchy->MakeControlSettings(FaceControl) : FRigControlSettings();
                    bAllFaceSlidersValid &= FaceControl &&
                        FaceControlSettings.ControlType == ERigControlType::Float &&
                        FaceControlSettings.PrimaryAxis == ERigControlAxis::Z &&
                        FaceControlSettings.ShapeName == FName(TEXT("Sphere_Solid")) &&
                        FaceControlSettings.bDrawLimits &&
                        FaceControlSettings.LimitEnabled.Num() == 1 &&
                        FaceControlSettings.LimitEnabled[0].bMinimum &&
                        FaceControlSettings.LimitEnabled[0].bMaximum &&
                        FMath::IsNearlyEqual(FaceControlSettings.MinimumValue.Get<float>(), -1.0f) &&
                        FMath::IsNearlyEqual(FaceControlSettings.MaximumValue.Get<float>(), 1.0f);
                    const FRigElementKey ParentKey = RigHierarchy->GetFirstParent(Control);
                    bAllFaceSlidersValid &= ParentKey.Type == ERigElementType::Null &&
                        RigHierarchy->GetInitialLocalTransform(ParentKey).GetScale3D().Equals(
                            FVector(1.0f, 1.0f, 1.5f), 0.001f) &&
                        RigHierarchy->GetLocalControlShapeTransform(Control, true).GetScale3D().Equals(
                            FVector(0.1f, 0.1f, 0.0667f), 0.001f);
                }
                if (Name.StartsWith(TEXT("CTRL_FaceLabel_")))
                {
                    ++FaceLabelCount;
                    const FRigControlElement* LabelControl = RigHierarchy->Find<FRigControlElement>(Control);
                    const FRigControlSettings LabelControlSettings = LabelControl
                        ? RigHierarchy->MakeControlSettings(LabelControl) : FRigControlSettings();
                    bAllFaceLabelsValid &= LabelControl &&
                        LabelControlSettings.AnimationType == ERigControlAnimationType::VisualCue &&
                        !LabelControlSettings.DisplayName.IsNone();
                    if (LabelControl)
                    {
                        const FRigElementKey ParentKey = RigHierarchy->GetFirstParent(Control);
                        const FTransform LabelOffset = RigHierarchy->GetGlobalControlOffsetTransform(
                            Control, true).GetRelativeTransform(
                                RigHierarchy->GetGlobalControlOffsetTransform(ParentKey, true));
                        bAllFaceLabelsValid &= LabelOffset.GetLocation().Z < 0.0f;

                        const int32 SpecIndex = FCString::Atoi(*Name.RightChop(
                            FString(TEXT("CTRL_FaceLabel_")).Len()));
                        int32 ExpectedColumn = INDEX_NONE;
                        int32 ExpectedRow = INDEX_NONE;
                        if (GetFaceGridCoordinates(ParsedPmx, SpecIndex, ExpectedColumn, ExpectedRow))
                        {
                            const float ExpectedBackgroundY = (ExpectedColumn % 2) == 0 ? -0.25f : -0.33f;
                            const FVector ExpectedLabelLocation(
                                static_cast<float>(ExpectedColumn) * 4.14f,
                                ExpectedBackgroundY,
                                -static_cast<float>(ExpectedRow) * 8.0f - 2.7f);
                            bAllFaceLabelLayoutsValid &= LabelOffset.GetLocation().Equals(
                                ExpectedLabelLocation, 0.01f);

                            const FRigElementKey SliderRootKey(FName(*FString::Printf(
                                TEXT("NULL_FaceSlider_%02d"), SpecIndex)), ERigElementType::Null);
                            if (RigHierarchy->Contains(SliderRootKey))
                            {
                                const FRigElementKey SliderParentKey = RigHierarchy->GetFirstParent(SliderRootKey);
                                const FTransform SliderOffset = RigHierarchy->GetGlobalControlOffsetTransform(
                                    SliderRootKey, true).GetRelativeTransform(
                                        RigHierarchy->GetGlobalControlOffsetTransform(SliderParentKey, true));
                                const FVector ExpectedSliderLocation(
                                    static_cast<float>(ExpectedColumn) * 4.14f,
                                    0.0f,
                                    -static_cast<float>(ExpectedRow) * 8.0f);
                                bAllFaceSliderLayoutsValid &= SliderOffset.GetLocation().Equals(
                                    ExpectedSliderLocation, 0.01f);
                            }
                            else
                            {
                                bAllFaceSliderLayoutsValid = false;
                            }
                        }
                        else
                        {
                            bAllFaceLabelLayoutsValid = false;
                            bAllFaceSliderLayoutsValid = false;
                        }
                    }
                }
            }
            TestEqual(TEXT("Control Rig creates all MMD face sliders"), FaceSliderCount, ParsedPmx.Morphs.Num());
            TestEqual(TEXT("Control Rig creates one Japanese label anchor per face slider"),
                FaceLabelCount, ParsedPmx.Morphs.Num());
            TestTrue(TEXT("Control Rig face sliders use -1..1 Float/Z controls with 3 cm travel and solid spheres"),
                bAllFaceSlidersValid);
            TestTrue(TEXT("Control Rig face labels preserve display names"), bAllFaceLabelsValid);
            TestTrue(TEXT("Control Rig staggers face label backgrounds by odd/even column"),
                bAllFaceLabelLayoutsValid);
            TestTrue(TEXT("Control Rig increases face slider column spacing by 15%"),
                bAllFaceSliderLayoutsValid);
            TestRotationOnlyControl(LeftFingerControl);
            TestRotationOnlyControl(RightFingerControl);
            TestControlParent(FName(TEXT("CTRL_FacePanel")), FName(TEXT("CTRL_Neck")));
            const FRigElementKey FacePanelKey(TEXT("CTRL_FacePanel"), ERigElementType::Control);
            const FRigElementKey FacePanelParentKey = RigHierarchy->GetFirstParent(FacePanelKey);
            const FTransform FacePanelOffset = RigHierarchy->GetGlobalControlOffsetTransform(
                FacePanelKey, true).GetRelativeTransform(
                    RigHierarchy->GetGlobalControlOffsetTransform(FacePanelParentKey, true));
            TestTrue(TEXT("Control Rig places the face panel at X25 Y15 Z50"),
                FacePanelOffset.GetLocation().Equals(
                    FVector(25.0f, 15.0f, 50.0f), 0.01f));
            TestControlShape(LeftFingerControl, TEXT("Pyramid_Thick"), FVector(0.5f, 0.2f, 0.2f),
                FRotator::MakeFromEuler(FVector(0.0f, -45.0f, 40.0f)), FVector::ZeroVector);
            TestControlShape(RightFingerControl, TEXT("Pyramid_Thick"), FVector(0.5f, 0.2f, 0.2f),
                FRotator::MakeFromEuler(FVector(-180.0f, -45.0f, 140.0f)), FVector::ZeroVector);
            TestEyeRotationLimits(FName(TEXT("CTRL_Eye_L")));
            TestEyeRotationLimits(FName(TEXT("CTRL_Eye_R")));

            struct FFingerExpectation
            {
                EMMDFinger Finger;
                const TCHAR* Token;
            };
            const FFingerExpectation FingerExpectations[] = {
                { EMMDFinger::Thumb, TEXT("Thumb") },
                { EMMDFinger::Index, TEXT("Index") },
                { EMMDFinger::Middle, TEXT("Middle") },
                { EMMDFinger::Ring, TEXT("Ring") },
                { EMMDFinger::Pinky, TEXT("Pinky") }
            };
            const TCHAR* SideTokens[] = { TEXT("L"), TEXT("R") };
            const EMMDSide Sides[] = { EMMDSide::Left, EMMDSide::Right };
            for (const FFingerExpectation& FingerExpectation : FingerExpectations)
            {
                for (int32 SideIndex = 0; SideIndex < UE_ARRAY_COUNT(Sides); ++SideIndex)
                {
                    int32 LastSegmentIndex = INDEX_NONE;
                    for (const MMD::FMMDNormalizedBone& Bone : ParsedSkeleton.Bones)
                    {
                        const FMMDBoneSemanticInfo& Semantic = Bone.SemanticMapping.Semantic;
                        if (Semantic.Semantic == EMMDBoneSemantic::Finger &&
                            Semantic.Role == EMMDBoneRole::Deform &&
                            Semantic.Side == Sides[SideIndex] &&
                            Semantic.Finger == FingerExpectation.Finger)
                        {
                            LastSegmentIndex = FMath::Max(LastSegmentIndex, Semantic.SegmentIndex);
                        }
                    }
                    if (LastSegmentIndex == INDEX_NONE)
                    {
                        continue;
                    }
                    const FName RemovedLastSegment(*FString::Printf(
                        TEXT("CTRL_%s_%d_%s"), FingerExpectation.Token,
                        LastSegmentIndex, SideTokens[SideIndex]));
                    TestFalse(FString::Printf(TEXT("Control Rig removes %s last finger segment %s"),
                        FingerExpectation.Token, SideTokens[SideIndex]),
                        RigHierarchy->Contains(FRigElementKey(RemovedLastSegment, ERigElementType::Control)));
                }
            }
        }
        int32 TwoBoneIkCount = 0;
        int32 ArmIkPropagationChecks = 0;
        bool bAllArmIkPropagate = true;
        int32 SetRotationCount = 0;
        bool bHasLegBasicIk = false;
        int32 BackwardsSolveEventCount = 0;
        int32 BackwardControlSetCount = 0;
        int32 BackwardPoleSetCount = 0;
        int32 BackwardFingerDeltaCount = 0;
        int32 BackwardFingerSetCount = 0;
        int32 FaceForwardGetCount = 0;
        int32 FaceForwardSetCount = 0;
        int32 FaceBackwardGetCount = 0;
        int32 FaceBackwardSetCount = 0;
        bool bAllBackwardFingerSetsAreLocal = true;
        bool bHasLegacyGlobalFingerSet = false;
        bool bBackwardsSolveIsConnected = false;
        bool bHasBackwardCenter = false;
        bool bHasBackwardLeftHandIk = false;
        bool bHasBackwardRightHandIk = false;
        bool bHasBackwardFinger = false;
        bool bHasBackwardToe = false;
        bool bHasBackwardPoleLocation = false;
        TSet<FString> BodyGroupComments;
        if (URigVMGraph* RigModel = ControlRig->GetDefaultModel())
        {
            for (URigVMNode* Node : RigModel->GetNodes())
            {
                if (const URigVMCommentNode* CommentNode = Cast<URigVMCommentNode>(Node))
                {
                    const FString Comment = CommentNode->GetCommentText();
                    if (!Comment.StartsWith(TEXT("Face ")) && !Comment.StartsWith(TEXT("Backward ")))
                    {
                        BodyGroupComments.Add(Comment);
                    }
                }
                if (const URigVMUnitNode* UnitNode = Cast<URigVMUnitNode>(Node);
                    UnitNode && UnitNode->GetScriptStruct() == FRigUnit_TwoBoneIKSimplePerItem::StaticStruct())
                {
                    ++TwoBoneIkCount;
                    if (const URigVMPin* PropagatePin = UnitNode->FindPin(TEXT("bPropagateToChildren")))
                    {
                        ++ArmIkPropagationChecks;
                        bAllArmIkPropagate &= PropagatePin->GetDefaultValue().Equals(TEXT("True"), ESearchCase::IgnoreCase);
                    }
                }
                if (const URigVMUnitNode* UnitNode = Cast<URigVMUnitNode>(Node))
                {
                    SetRotationCount += UnitNode->GetScriptStruct() == FRigUnit_SetRotation::StaticStruct() &&
                        UnitNode->GetName().StartsWith(TEXT("MMD_SetRotation_")) ? 1 : 0;
                    bHasLegBasicIk |= UnitNode->GetName().Contains(TEXT("MMD_BasicIK_Leg"));
                    if (UnitNode->GetScriptStruct() == FRigUnit_InverseExecution::StaticStruct())
                    {
                        ++BackwardsSolveEventCount;
                        if (const URigVMPin* ExecutePin = UnitNode->FindPin(TEXT("ExecuteContext")))
                        {
                            bBackwardsSolveIsConnected |= !ExecutePin->GetLinkedTargetPins().IsEmpty();
                        }
                    }
                    const bool bBackwardSet = UnitNode->GetName().StartsWith(TEXT("MMD_Backward_SetControl_")) ||
                        UnitNode->GetName().StartsWith(TEXT("MMD_Backward_SetRotation_")) ||
                        UnitNode->GetName().StartsWith(TEXT("MMD_Backward_SetFinger_"));
                    BackwardControlSetCount += bBackwardSet ? 1 : 0;
                    BackwardPoleSetCount += UnitNode->GetName().StartsWith(TEXT("MMD_Backward_SetPole_")) ? 1 : 0;
                    bHasBackwardCenter |= UnitNode->GetName() == TEXT("MMD_Backward_SetControl_CTRL_Center");
                    bHasBackwardLeftHandIk |= UnitNode->GetName() == TEXT("MMD_Backward_SetControl_CTRL_HandIK_L");
                    bHasBackwardRightHandIk |= UnitNode->GetName() == TEXT("MMD_Backward_SetControl_CTRL_HandIK_R");
                    FaceForwardGetCount += UnitNode->GetName().StartsWith(TEXT("MMD_Face_Forward_GetControl_")) ? 1 : 0;
                    FaceForwardSetCount += UnitNode->GetName().StartsWith(TEXT("MMD_Face_Forward_SetCurve_")) ? 1 : 0;
                    FaceBackwardGetCount += UnitNode->GetName().StartsWith(TEXT("MMD_Face_Backward_GetCurve_")) ? 1 : 0;
                    FaceBackwardSetCount += UnitNode->GetName().StartsWith(TEXT("MMD_Face_Backward_SetControl_")) ? 1 : 0;
                    bHasBackwardFinger |= UnitNode->GetName().StartsWith(TEXT("MMD_Backward_SetFinger_")) &&
                        UnitNode->GetName().Contains(TEXT("_Thumb_"));
                    bHasBackwardToe |= UnitNode->GetName().StartsWith(TEXT("MMD_Backward_SetRotation_CTRL_Toe_"));
                    bHasBackwardPoleLocation |= UnitNode->GetName().StartsWith(TEXT("MMD_Backward_PoleLocation_"));
                    BackwardFingerDeltaCount +=
                        UnitNode->GetScriptStruct() == FRigUnit_GetRelativeTransformForItem::StaticStruct() &&
                        UnitNode->GetName().StartsWith(TEXT("MMD_Backward_FingerDelta_")) ? 1 : 0;
                    if (UnitNode->GetName().StartsWith(TEXT("MMD_Backward_SetFinger_")))
                    {
                        ++BackwardFingerSetCount;
                        const URigVMPin* SpacePin = UnitNode->FindPin(TEXT("Space"));
                        bAllBackwardFingerSetsAreLocal &= SpacePin &&
                            SpacePin->GetDefaultValue().Equals(TEXT("LocalSpace"), ESearchCase::IgnoreCase);
                    }
                    bHasLegacyGlobalFingerSet |= UnitNode->GetName().StartsWith(
                        TEXT("MMD_Backward_SetControl_CTRL_Thumb_")) ||
                        UnitNode->GetName().StartsWith(TEXT("MMD_Backward_SetControl_CTRL_Index_")) ||
                        UnitNode->GetName().StartsWith(TEXT("MMD_Backward_SetControl_CTRL_Middle_")) ||
                        UnitNode->GetName().StartsWith(TEXT("MMD_Backward_SetControl_CTRL_Ring_")) ||
                        UnitNode->GetName().StartsWith(TEXT("MMD_Backward_SetControl_CTRL_Pinky_"));
                }
            }
        }
        TestEqual(TEXT("Control Rig keeps only the two arm Basic IK nodes"), TwoBoneIkCount, 2);
        TestTrue(TEXT("Control Rig arm Basic IK propagates to children"),
            ArmIkPropagationChecks == 2 && bAllArmIkPropagate);
        TestEqual(TEXT("Control Rig uses rotation-only nodes for shoulders, eyes, leg angles, toes and fingers"),
            SetRotationCount, 8 + HierarchyFingerControlCount);
        TestFalse(TEXT("Control Rig removes leg Basic IK nodes"), bHasLegBasicIk);
        TestEqual(TEXT("Control Rig owns exactly one Backwards Solve event"), BackwardsSolveEventCount, 1);
        TestTrue(TEXT("Control Rig connects the Backwards Solve execution chain"), bBackwardsSolveIsConnected);
        TestTrue(TEXT("Control Rig Backwards Solve writes direct and rotation-only controls"),
            BackwardControlSetCount > 10);
        TestEqual(TEXT("Control Rig Backwards Solve reconstructs both arm pole controls"),
            BackwardPoleSetCount, 2);
        TestTrue(TEXT("Control Rig Backwards Solve writes the center control"), bHasBackwardCenter);
        TestTrue(TEXT("Control Rig Backwards Solve writes the left hand IK control"), bHasBackwardLeftHandIk);
        TestTrue(TEXT("Control Rig Backwards Solve writes the right hand IK control"), bHasBackwardRightHandIk);
        TestEqual(TEXT("Control Rig creates one forward face control reader per slider"), FaceForwardGetCount, ParsedPmx.Morphs.Num());
        TestEqual(TEXT("Control Rig creates one forward face curve writer per slider"), FaceForwardSetCount, ParsedPmx.Morphs.Num());
        TestEqual(TEXT("Control Rig creates one backward face curve reader per slider"), FaceBackwardGetCount, ParsedPmx.Morphs.Num());
        TestEqual(TEXT("Control Rig creates one backward face control writer per slider"), FaceBackwardSetCount, ParsedPmx.Morphs.Num());
        TestTrue(TEXT("Control Rig Backwards Solve writes finger controls"), bHasBackwardFinger);
        TestEqual(TEXT("Control Rig Backwards Solve creates one bone delta per finger control"),
            BackwardFingerDeltaCount, HierarchyFingerControlCount);
        TestEqual(TEXT("Control Rig Backwards Solve creates one local setter per finger control"),
            BackwardFingerSetCount, HierarchyFingerControlCount);
        TestTrue(TEXT("Control Rig Backwards Solve keeps every finger setter in local space"),
            bAllBackwardFingerSetsAreLocal);
        TestFalse(TEXT("Control Rig Backwards Solve removes legacy global finger setters"),
            bHasLegacyGlobalFingerSet);
        TestTrue(TEXT("Control Rig Backwards Solve writes toe controls"), bHasBackwardToe);
        TestTrue(TEXT("Control Rig Backwards Solve builds world-space arm pole locations"),
            bHasBackwardPoleLocation);
        const TCHAR* ExpectedBodyGroups[] = {
            TEXT("Torso"), TEXT("Head / Face"), TEXT("Left Arm"), TEXT("Right Arm"),
            TEXT("Left Hand / Fingers"), TEXT("Right Hand / Fingers"),
            TEXT("Left Leg / Foot"), TEXT("Right Leg / Foot")
        };
        TestEqual(TEXT("Control Rig applies all eight EMT body-template graph groups"),
            BodyGroupComments.Num(), static_cast<int32>(UE_ARRAY_COUNT(ExpectedBodyGroups)));
        for (const TCHAR* ExpectedGroup : ExpectedBodyGroups)
        {
            TestTrue(FString::Printf(TEXT("Control Rig body template contains group '%s'"), ExpectedGroup),
                BodyGroupComments.Contains(ExpectedGroup));
        }
    }

    const FString MmdControlRigPath = RigBasePath / TEXT("CRMMD_SK_Sample.CRMMD_SK_Sample");
    UControlRigBlueprint* MmdControlRig = LoadObject<UControlRigBlueprint>(
        nullptr, *MmdControlRigPath, nullptr, LOAD_NoWarn);
    TestNotNull(TEXT("PMX creates exact-path MMD FK Control Rig"), MmdControlRig);
    if (MmdControlRig)
    {
        TestEqual(TEXT("MMD FK Control Rig preview mesh is the imported mesh"),
            MmdControlRig->GetPreviewMesh(), Mesh);
        URigHierarchy* MmdRigHierarchy = MmdControlRig->GetHierarchy();
        TestNotNull(TEXT("MMD FK Control Rig owns a hierarchy"), MmdRigHierarchy);
        if (MmdRigHierarchy)
        {
            bool bMmdFaceLabelLayoutValid = true;
            bool bMmdFaceSliderLayoutValid = true;
            for (int32 SpecIndex = 0; SpecIndex < ParsedPmx.Morphs.Num(); ++SpecIndex)
            {
                const FName LabelName(*FString::Printf(TEXT("CTRL_FaceLabel_%02d"), SpecIndex));
                const FRigElementKey LabelKey(LabelName, ERigElementType::Control);
                const FRigControlElement* LabelControl = MmdRigHierarchy->Find<FRigControlElement>(LabelKey);
                int32 ExpectedColumn = INDEX_NONE;
                int32 ExpectedRow = INDEX_NONE;
                bMmdFaceLabelLayoutValid &= LabelControl &&
                    GetFaceGridCoordinates(ParsedPmx, SpecIndex, ExpectedColumn, ExpectedRow);
                if (!LabelControl || ExpectedColumn == INDEX_NONE || ExpectedRow == INDEX_NONE)
                {
                    continue;
                }

                const FRigElementKey LabelParentKey = MmdRigHierarchy->GetFirstParent(LabelKey);
                const FTransform LabelOffset = MmdRigHierarchy->GetGlobalControlOffsetTransform(
                    LabelKey, true).GetRelativeTransform(
                        MmdRigHierarchy->GetGlobalControlOffsetTransform(LabelParentKey, true));
                const float ExpectedBackgroundY = (ExpectedColumn % 2) == 0 ? -0.25f : -0.33f;
                bMmdFaceLabelLayoutValid &= LabelOffset.GetLocation().Equals(
                    FVector(static_cast<float>(ExpectedColumn) * 4.14f, ExpectedBackgroundY,
                        -static_cast<float>(ExpectedRow) * 8.0f - 2.7f), 0.01f);

                const FRigElementKey SliderRootKey(FName(*FString::Printf(
                    TEXT("NULL_FaceSlider_%02d"), SpecIndex)), ERigElementType::Null);
                bMmdFaceSliderLayoutValid &= MmdRigHierarchy->Contains(SliderRootKey);
                if (MmdRigHierarchy->Contains(SliderRootKey))
                {
                    const FRigElementKey SliderParentKey = MmdRigHierarchy->GetFirstParent(SliderRootKey);
                    const FTransform SliderOffset = MmdRigHierarchy->GetGlobalControlOffsetTransform(
                        SliderRootKey, true).GetRelativeTransform(
                            MmdRigHierarchy->GetGlobalControlOffsetTransform(SliderParentKey, true));
                    bMmdFaceSliderLayoutValid &= SliderOffset.GetLocation().Equals(
                        FVector(static_cast<float>(ExpectedColumn) * 4.14f, 0.0f,
                            -static_cast<float>(ExpectedRow) * 8.0f), 0.01f);
                }
            }
            TestTrue(TEXT("MMD FK Control Rig applies odd/even face label background offsets"),
                bMmdFaceLabelLayoutValid);
            TestTrue(TEXT("MMD FK Control Rig applies the 15% face column spacing increase"),
                bMmdFaceSliderLayoutValid);

            const FName ArmFkControls[] =
            {
                TEXT("CTRL_UpperArm_L"), TEXT("CTRL_LowerArm_L"), TEXT("CTRL_Hand_L"),
                TEXT("CTRL_UpperArm_R"), TEXT("CTRL_LowerArm_R"), TEXT("CTRL_Hand_R")
            };
            for (const FName& ControlName : ArmFkControls)
            {
                const FRigElementKey ControlKey(ControlName, ERigElementType::Control);
                const FRigControlElement* Control = MmdRigHierarchy->Find<FRigControlElement>(ControlKey);
                TestNotNull(FString::Printf(TEXT("MMD FK Control Rig contains '%s'"),
                    *ControlName.ToString()), Control);
                if (Control)
                {
                    const FRigControlSettings ArmSettings = MmdRigHierarchy->MakeControlSettings(Control);
                    TestEqual(FString::Printf(TEXT("MMD FK control '%s' is a Rotator"),
                        *ControlName.ToString()), ArmSettings.ControlType, ERigControlType::Rotator);
                    TestEqual(FString::Printf(TEXT("MMD FK control '%s' uses Arrow_Solid"),
                        *ControlName.ToString()), ArmSettings.ShapeName, FName(TEXT("Arrow_Solid")));
                }
            }

            auto TestMmdFkArmShape = [&](const FName& ControlName, const FVector& ExpectedTranslation,
                const FRotator& ExpectedRotation, const FVector& ExpectedScale)
            {
                const FRigElementKey ControlKey(ControlName, ERigElementType::Control);
                const FRigControlElement* Control = MmdRigHierarchy->Find<FRigControlElement>(ControlKey);
                TestNotNull(FString::Printf(TEXT("MMD FK arm shape control '%s' exists"),
                    *ControlName.ToString()), Control);
                if (!Control) return;

                const FTransform ShapeTransform = MmdRigHierarchy->GetLocalControlShapeTransform(ControlKey, true);
                TestTrue(FString::Printf(TEXT("MMD FK control '%s' shape translation matches"),
                    *ControlName.ToString()), ShapeTransform.GetTranslation().Equals(ExpectedTranslation, 0.01f));
                TestTrue(FString::Printf(TEXT("MMD FK control '%s' shape rotation matches"),
                    *ControlName.ToString()), ShapeTransform.GetRotation().Equals(ExpectedRotation.Quaternion(), 0.001f));
                TestTrue(FString::Printf(TEXT("MMD FK control '%s' shape scale matches"),
                    *ControlName.ToString()), ShapeTransform.GetScale3D().Equals(ExpectedScale, 0.01f));
            };

            auto TestMmdFkArmColorProgression = [&](const FName& UpperArmName,
                const FName& LowerArmName, const FName& HandName, const FLinearColor& BaseColor)
            {
                const FRigControlElement* UpperArm = MmdRigHierarchy->Find<FRigControlElement>(
                    FRigElementKey(UpperArmName, ERigElementType::Control));
                const FRigControlElement* LowerArm = MmdRigHierarchy->Find<FRigControlElement>(
                    FRigElementKey(LowerArmName, ERigElementType::Control));
                const FRigControlElement* Hand = MmdRigHierarchy->Find<FRigControlElement>(
                    FRigElementKey(HandName, ERigElementType::Control));
                TestNotNull(FString::Printf(TEXT("MMD FK color chain '%s' exists"), *UpperArmName.ToString()), UpperArm);
                TestNotNull(FString::Printf(TEXT("MMD FK color chain '%s' exists"), *LowerArmName.ToString()), LowerArm);
                TestNotNull(FString::Printf(TEXT("MMD FK color chain '%s' exists"), *HandName.ToString()), Hand);
                if (!UpperArm || !LowerArm || !Hand) return;

                const FLinearColor UpperArmColor = MmdRigHierarchy->MakeControlSettings(UpperArm).ShapeColor;
                const FLinearColor LowerArmColor = MmdRigHierarchy->MakeControlSettings(LowerArm).ShapeColor;
                const FLinearColor HandColor = MmdRigHierarchy->MakeControlSettings(Hand).ShapeColor;
                TestTrue(FString::Printf(TEXT("MMD FK control '%s' keeps the side base color"),
                    *UpperArmName.ToString()), UpperArmColor.Equals(BaseColor, 0.001f));
                TestTrue(FString::Printf(TEXT("MMD FK control '%s' is 10%% darker than upperarm"),
                    *LowerArmName.ToString()), LowerArmColor.Equals(UpperArmColor * 0.9f, 0.001f));
                TestTrue(FString::Printf(TEXT("MMD FK control '%s' is 10%% darker than lowerarm"),
                    *HandName.ToString()), HandColor.Equals(LowerArmColor * 0.9f, 0.001f));
            };

            const FRotator LeftArmShapeRotation = FRotator::MakeFromEuler(FVector(-30.0f, 0.0f, 90.0f));
            const FRotator RightArmShapeRotation = FRotator::MakeFromEuler(FVector(-30.0f, 0.0f, -90.0f));
            TestMmdFkArmShape(TEXT("CTRL_UpperArm_L"), FVector(10.0f, 0.0f, 0.0f), LeftArmShapeRotation,
                FVector(1.0f, 3.0f, 3.0f));
            TestMmdFkArmShape(TEXT("CTRL_LowerArm_L"), FVector(10.0f, 0.0f, 0.0f), LeftArmShapeRotation,
                FVector(1.0f, 2.0f, 3.0f));
            TestMmdFkArmShape(TEXT("CTRL_Hand_L"), FVector(10.0f, 0.0f, 0.0f), LeftArmShapeRotation,
                FVector(1.0f, 1.5f, 3.0f));
            TestMmdFkArmShape(TEXT("CTRL_UpperArm_R"), FVector(-10.0f, 0.0f, 0.0f), RightArmShapeRotation,
                FVector(1.0f, 3.0f, 3.0f));
            TestMmdFkArmShape(TEXT("CTRL_LowerArm_R"), FVector(-10.0f, 0.0f, 0.0f), RightArmShapeRotation,
                FVector(1.0f, 2.0f, 3.0f));
            TestMmdFkArmShape(TEXT("CTRL_Hand_R"), FVector(-10.0f, 0.0f, 0.0f), RightArmShapeRotation,
                FVector(1.0f, 1.5f, 3.0f));
            TestMmdFkArmColorProgression(TEXT("CTRL_UpperArm_L"), TEXT("CTRL_LowerArm_L"), TEXT("CTRL_Hand_L"),
                FLinearColor(0.05f, 0.35f, 1.0f));
            TestMmdFkArmColorProgression(TEXT("CTRL_UpperArm_R"), TEXT("CTRL_LowerArm_R"), TEXT("CTRL_Hand_R"),
                FLinearColor(1.0f, 0.12f, 0.08f));

            auto TestMmdFkParent = [&](const FName& ControlName, const FName& ParentName)
            {
                const FRigElementKey ControlKey(ControlName, ERigElementType::Control);
                TestEqual(FString::Printf(TEXT("MMD FK control '%s' parent matches"),
                    *ControlName.ToString()), MmdRigHierarchy->GetFirstParent(ControlKey).Name, ParentName);
            };
            TestMmdFkParent(TEXT("CTRL_UpperArm_L"), TEXT("CTRL_Shoulder_L"));
            TestMmdFkParent(TEXT("CTRL_LowerArm_L"), TEXT("CTRL_UpperArm_L"));
            TestMmdFkParent(TEXT("CTRL_Hand_L"), TEXT("CTRL_LowerArm_L"));
            TestMmdFkParent(TEXT("CTRL_UpperArm_R"), TEXT("CTRL_Shoulder_R"));
            TestMmdFkParent(TEXT("CTRL_LowerArm_R"), TEXT("CTRL_UpperArm_R"));
            TestMmdFkParent(TEXT("CTRL_Hand_R"), TEXT("CTRL_LowerArm_R"));

            TestFalse(TEXT("MMD FK Control Rig removes left HandIK"),
                MmdRigHierarchy->Contains(FRigElementKey(TEXT("CTRL_HandIK_L"), ERigElementType::Control)));
            TestFalse(TEXT("MMD FK Control Rig removes right HandIK"),
                MmdRigHierarchy->Contains(FRigElementKey(TEXT("CTRL_HandIK_R"), ERigElementType::Control)));
            TestFalse(TEXT("MMD FK Control Rig removes left ElbowPole"),
                MmdRigHierarchy->Contains(FRigElementKey(TEXT("CTRL_ElbowPole_L"), ERigElementType::Control)));
            TestFalse(TEXT("MMD FK Control Rig removes right ElbowPole"),
                MmdRigHierarchy->Contains(FRigElementKey(TEXT("CTRL_ElbowPole_R"), ERigElementType::Control)));
            TestTrue(TEXT("MMD FK Control Rig keeps the MMD face panel"),
                MmdRigHierarchy->Contains(FRigElementKey(TEXT("CTRL_FacePanel"), ERigElementType::Control)));
        }

        int32 ArmIkNodeCount = 0;
        int32 ForwardArmFkSetCount = 0;
        int32 BackwardArmFkSetCount = 0;
        int32 BackwardPoleNodeCount = 0;
        if (URigVMGraph* MmdRigModel = MmdControlRig->GetDefaultModel())
        {
            for (URigVMNode* Node : MmdRigModel->GetNodes())
            {
                const URigVMUnitNode* UnitNode = Cast<URigVMUnitNode>(Node);
                if (!UnitNode) continue;

                ArmIkNodeCount += UnitNode->GetScriptStruct() ==
                    FRigUnit_TwoBoneIKSimplePerItem::StaticStruct() ? 1 : 0;
                const FString NodeName = UnitNode->GetName();
                const bool bArmFkControl = NodeName.Contains(TEXT("CTRL_UpperArm_")) ||
                    NodeName.Contains(TEXT("CTRL_LowerArm_")) ||
                    NodeName.Contains(TEXT("CTRL_Hand_"));
                ForwardArmFkSetCount += bArmFkControl &&
                    NodeName.StartsWith(TEXT("MMD_SetRotation_")) ? 1 : 0;
                BackwardArmFkSetCount += bArmFkControl &&
                    NodeName.StartsWith(TEXT("MMD_Backward_SetRotation_")) ? 1 : 0;
                BackwardPoleNodeCount += NodeName.StartsWith(TEXT("MMD_Backward_Pole")) ||
                    NodeName.StartsWith(TEXT("MMD_Backward_SetPole_")) ? 1 : 0;
            }
        }
        TestEqual(TEXT("MMD FK Control Rig contains no arm IK solver nodes"), ArmIkNodeCount, 0);
        TestEqual(TEXT("MMD FK Control Rig forwards all six arm FK rotations"), ForwardArmFkSetCount, 6);
        TestEqual(TEXT("MMD FK Control Rig backwards-solves all six arm FK rotations"), BackwardArmFkSetCount, 6);
        TestEqual(TEXT("MMD FK Control Rig contains no backward pole reconstruction nodes"),
            BackwardPoleNodeCount, 0);
    }
    const FString PostProcessPath = RigBasePath / TEXT("ABP_Post_SK_Sample.ABP_Post_SK_Sample");
    UAnimBlueprint* PostProcessBlueprint = LoadObject<UAnimBlueprint>(
        nullptr, *PostProcessPath, nullptr, LOAD_NoWarn);
    TestNotNull(TEXT("PMX creates exact-path post-process AnimBlueprint"), PostProcessBlueprint);
    TestNotNull(TEXT("PMX binds a post-process AnimBlueprint class to the mesh"),
        Mesh->GetPostProcessAnimBlueprint().Get());

    // Keep this smoke test focused on importer output, Control Rig, and the
    // stable PMX IK / Grant post-process path.
    auto ValidateNativePostProcess = [this](
        UAnimBlueprint* CandidateBlueprint, USkeletalMesh* CandidateMesh,
        const TCHAR* Label, int32 ExpectedIkChains)
    {
        TestNotNull(FString::Printf(TEXT("%s post-process blueprint exists"), Label), CandidateBlueprint);
        if (!CandidateBlueprint || !CandidateMesh) return;
        TestTrue(FString::Printf(TEXT("%s blueprint has GeneratedClass"), Label),
            CandidateBlueprint->GeneratedClass != nullptr);
        TestTrue(FString::Printf(TEXT("%s mesh binds GeneratedClass"), Label),
            CandidateBlueprint->GeneratedClass && CandidateMesh->GetPostProcessAnimBlueprint().Get() == CandidateBlueprint->GeneratedClass);

        UAnimGraphNode_LinkedInputPose* InputPose = nullptr;
        UAnimGraphNode_Root* OutputPose = nullptr;
        UMMDPmxConstraintAnimGraphNode* ConstraintNode = nullptr;
        int32 InputCount = 0;
        int32 OutputCount = 0;
        int32 ConstraintCount = 0;
        TArray<UEdGraph*> Graphs;
        CandidateBlueprint->GetAllGraphs(Graphs);
        for (UEdGraph* Graph : Graphs)
        {
            if (!Graph || Graph->GetFName() != TEXT("AnimGraph")) continue;
            for (UEdGraphNode* Node : Graph->Nodes)
            {
                if (UAnimGraphNode_LinkedInputPose* Candidate = Cast<UAnimGraphNode_LinkedInputPose>(Node))
                {
                    InputPose = InputPose ? InputPose : Candidate;
                    ++InputCount;
                }
                if (UAnimGraphNode_Root* Candidate = Cast<UAnimGraphNode_Root>(Node))
                {
                    OutputPose = OutputPose ? OutputPose : Candidate;
                    ++OutputCount;
                }
                if (UMMDPmxConstraintAnimGraphNode* Candidate = Cast<UMMDPmxConstraintAnimGraphNode>(Node))
                {
                    ConstraintNode = ConstraintNode ? ConstraintNode : Candidate;
                    ++ConstraintCount;
                }
            }
        }
        TestEqual(FString::Printf(TEXT("%s keeps one Input Pose"), Label), InputCount, 1);
        TestEqual(FString::Printf(TEXT("%s keeps one Output Pose"), Label), OutputCount, 1);
        TestEqual(FString::Printf(TEXT("%s keeps one native PMX IK/Grant node"), Label), ConstraintCount, 1);
        int32 OrphanPoseConversionCount = 0;
        int32 PoseConversionCount = 0;
        CountGeneratedPoseConversions(CandidateBlueprint, PoseConversionCount, OrphanPoseConversionCount);
        AddInfo(FString::Printf(TEXT("%s schema pose conversion nodes: %d"), Label, PoseConversionCount));
        TestEqual(FString::Printf(TEXT("%s has no orphan schema pose conversion nodes"), Label),
            OrphanPoseConversionCount, 0);
        TestNotNull(FString::Printf(TEXT("%s has native IK/Grant node"), Label), ConstraintNode);
        TestTrue(FString::Printf(TEXT("%s uses UE default linked input pose name InPose"), Label),
            InputPose && InputPose->Node.Name == FAnimNode_LinkedInputPose::DefaultInputPoseName);
        if (ConstraintNode)
        {
            TestEqual(FString::Printf(TEXT("%s IK chain count matches PMX"), Label),
                ConstraintNode->Node.IKChains.Num(), ExpectedIkChains);
            TestTrue(FString::Printf(TEXT("%s IK/Grant chain data is populated"), Label),
                ExpectedIkChains == 0 || ConstraintNode->Node.IKChains.Num() > 0);
        }
        TestTrue(FString::Printf(TEXT("%s Input -> IK/Grant path"), Label),
            TestPosePathExists(InputPose, ConstraintNode));
        TestTrue(FString::Printf(TEXT("%s IK/Grant -> Output path"), Label),
            TestPosePathExists(ConstraintNode, OutputPose));
    };

    int32 ExpectedIkChains = 0;
    for (const MMD::FMMDNormalizedBone& Bone : ParsedSkeleton.Bones)
    {
        if (EnumHasAnyFlags(Bone.Flags, MMD::EPmxBoneFlags::IK) &&
            ParsedSkeleton.Bones.IsValidIndex(Bone.IkTargetIndex) && !Bone.IkLinks.IsEmpty())
        {
            ++ExpectedIkChains;
        }
    }
    ValidateNativePostProcess(PostProcessBlueprint, Mesh, TEXT("First import"), ExpectedIkChains);

    // Reconcile the same material packages through a second PMX
    // import. This exercises existing-asset repair, not only first creation.
    UMMDPmxImportOptions* RepeatOptions = NewObject<UMMDPmxImportOptions>();
    RepeatOptions->bEnablePhysics = false;
    RepeatOptions->bImportTextures = false;
    RepeatOptions->bCreateMaterials = true;
    UPackage* RepeatPackage = CreatePackage(TEXT("/Game/MMD2UnrealAutomation/SK_SampleRepeat"));
    FText RepeatError;
    TArray<FString> RepeatWarnings;
    USkeletalMesh* RepeatMesh = FMMDPmxAssetImporter::Import(
        PmxFile, RepeatPackage, TEXT("SK_Sample"), RF_Public | RF_Standalone | RF_Transient,
        *RepeatOptions, RepeatError, RepeatWarnings);
    if (TestNotNull(*FString::Printf(TEXT("Repeated PMX import: %s"), *RepeatError.ToString()), RepeatMesh))
    {
        UMaterial* RepeatMaster = RepeatMesh->GetMaterials().Num() > 0 && RepeatMesh->GetMaterials()[0].MaterialInterface
            ? RepeatMesh->GetMaterials()[0].MaterialInterface->GetMaterial() : nullptr;
        TestNotNull(TEXT("Repeated PMX import keeps material master"), RepeatMaster);
        if (RepeatMaster)
        {
            const FExpressionInput* RepeatOpacity = RepeatMaster->GetExpressionInputForProperty(MP_Opacity);
            const FExpressionInput* RepeatOpacityMask = RepeatMaster->GetExpressionInputForProperty(MP_OpacityMask);
            TestTrue(TEXT("Repeated PMX import leaves opacity connected"), RepeatOpacity && RepeatOpacity->Expression != nullptr);
            TestTrue(TEXT("Repeated PMX import leaves opacity mask connected"), RepeatOpacityMask && RepeatOpacityMask->Expression != nullptr);
        }
        TestEqual(TEXT("Reimport round-trip preserves morph target count"),
            RepeatMesh->GetMorphTargets().Num(), Mesh->GetMorphTargets().Num());
        for (UMorphTarget* OriginalMorph : Mesh->GetMorphTargets())
        {
            if (!OriginalMorph) continue;
            UMorphTarget* RoundTripMorph = RepeatMesh->FindMorphTarget(OriginalMorph->GetFName());
            TestNotNull(TEXT("Reimport round-trip preserves named morph target"), RoundTripMorph);
            if (RoundTripMorph)
            {
                TestTrue(TEXT("Reimport round-trip preserves populated LOD0 morph data"), RoundTripMorph->HasDataForLOD(0));
            }
        }
        if (const UMMDPmxImportData* RepeatImportData =
            Cast<UMMDPmxImportData>(RepeatMesh->GetAssetImportData()))
        {
            ValidateImportedMorphSpatialMapping(
                *this, TEXT("Repeated import"), *RepeatMesh, ParsedPmx, *RepeatImportData);
        }

        ValidateNativePostProcess(PostProcessBlueprint, RepeatMesh, TEXT("Repeated import"), ExpectedIkChains);
    }

    UMMDVmdImportOptions* MotionOptions = NewObject<UMMDVmdImportOptions>();
    MotionOptions->ImportType = EMMDVmdImportType::CharacterMotion;
    MotionOptions->TargetSkeletalMesh = Mesh;
    MotionOptions->CharacterBakeRate = EMMDSequencerFrameRate::Fps30;
    UPackage* MotionPackage = CreatePackage(TEXT("/Game/MMD2UnrealAutomation/A_Sample"));
    Error = FText::GetEmpty();
    Warnings.Reset();
    UAnimSequence* Animation = Cast<UAnimSequence>(FMMDVmdAssetImporter::Import(
        MotionFile,
        MotionPackage,
        TEXT("A_Sample"),
        RF_Public | RF_Standalone | RF_Transient,
        *MotionOptions,
        Error,
        Warnings));
    if (!TestNotNull(*FString::Printf(TEXT("Motion VMD creates UAnimSequence: %s"), *Error.ToString()), Animation))
    {
        return false;
    }
    TestEqual(TEXT("Animation uses imported skeleton"), Animation->GetSkeleton(), Mesh->GetSkeleton());
    TestTrue(TEXT("VMD writes bone animation tracks"), Animation->GetDataModel()->GetNumBoneTracks() > 0);
    TArray<FName> BoneTrackNames;
    Animation->GetDataModel()->GetBoneTrackNames(BoneTrackNames);
    MMD::FMMDVmdMotion ParsedMotion;
    const MMD::FMMDParseResult MotionParse = MMD::FMMDVmdParser::ParseFile(MotionFile, ParsedMotion);
    TestTrue(TEXT("Deterministic IK VMD reparses for track assertions"), MotionParse.bSuccess);
    TSet<FString> SeenMotionBoneNames;
    TSet<FName> ExpectedMotionTrackNames;
    if (MotionParse.bSuccess)
    {
        for (const MMD::FMMDVmdBoneKey& Key : ParsedMotion.BoneKeys)
        {
            if (SeenMotionBoneNames.Contains(Key.BoneNameJP)) continue;
            SeenMotionBoneNames.Add(Key.BoneNameJP);
            int32 BoneIndex = ParsedSkeleton.FindBySourceName(Key.BoneNameJP);
            if (BoneIndex == INDEX_NONE && ParsedSkeleton.bGeneratedRoot &&
                (Key.BoneNameJP == TEXT("全ての親") || Key.BoneNameJP.Equals(TEXT("root"), ESearchCase::IgnoreCase)))
            {
                BoneIndex = 0;
            }
            if (ParsedSkeleton.Bones.IsValidIndex(BoneIndex))
            {
                ExpectedMotionTrackNames.Add(ParsedSkeleton.Bones[BoneIndex].AssetName);
            }
        }
    }
    TestEqual(TEXT("VMD writes only distinct PMX-matched bone tracks"), BoneTrackNames.Num(), ExpectedMotionTrackNames.Num());
    bool bBoneTrackHasKeys = false;
    bool bBoneTrackChanges = false;
    for (const FName& BoneTrackName : BoneTrackNames)
    {
        const int32 ExpectedMotionFrames = static_cast<int32>(ParsedMotion.GetLastFrame()) + 1;
        TArray<FTransform> TrackTransforms;
        Animation->GetDataModel()->GetBoneTrackTransforms(BoneTrackName, TrackTransforms);
        TestEqual(FString::Printf(TEXT("VMD '%s' transform samples cover every source frame"), *BoneTrackName.ToString()),
            TrackTransforms.Num(), ExpectedMotionFrames);
        bBoneTrackHasKeys |= !TrackTransforms.IsEmpty();
        if (TrackTransforms.Num() > 1)
        {
            const FTransform& FirstSample = TrackTransforms[0];
            for (int32 SampleIndex = 1; SampleIndex < TrackTransforms.Num(); ++SampleIndex)
            {
                if (!TrackTransforms[SampleIndex].Equals(FirstSample, KINDA_SMALL_NUMBER))
                {
                    bBoneTrackChanges = true;
                    break;
                }
            }
        }

        const int32 SkeletonBoneIndex = RefSkeleton.FindBoneIndex(BoneTrackName);
        TestTrue(FString::Printf(TEXT("VMD track uses normalized asset bone name '%s'"), *BoneTrackName.ToString()),
            SkeletonBoneIndex != INDEX_NONE);
        if (SkeletonBoneIndex != INDEX_NONE)
        {
            FTransform FirstTransform;
            FTransform LastTransform;
            Animation->GetBoneTransform(
                FirstTransform,
                FSkeletonPoseBoneIndex(SkeletonBoneIndex),
                FAnimExtractContext(0.0),
                false);
            Animation->GetBoneTransform(
                LastTransform,
                FSkeletonPoseBoneIndex(SkeletonBoneIndex),
                FAnimExtractContext(Animation->GetPlayLength()),
                false);
            bBoneTrackChanges |= !FirstTransform.Equals(LastTransform, KINDA_SMALL_NUMBER);
        }
    }
    TestTrue(TEXT("VMD bone tracks contain keys or sampled pose data"), bBoneTrackHasKeys || bBoneTrackChanges);
    TestTrue(TEXT("VMD bone track contains non-reference motion"), bBoneTrackChanges);
    TestTrue(TEXT("Combined VMD animation contains morph curves"), Animation->GetDataModel()->GetNumberOfFloatCurves() > 0);
    int32 CurvesWithMorphTargets = 0;
    int32 CurvesWithMorphMetadata = 0;
    for (const FFloatCurve& Curve : Animation->GetDataModel()->GetFloatCurves())
    {
        const FName CurveName = Curve.GetName();
        // Internal FK/control curves are keyless.  Every VMD morph track has
        // at least one key, so this preserves expression tracks even when
        // their morph is absent from the target mesh.
        if (CurveName.IsNone() || CurveName == FName(TEXT("__CURVE_CONTROL")) ||
            Curve.FloatCurve.GetNumKeys() == 0)
        {
            continue;
        }
        if (Mesh->FindMorphTarget(CurveName)) ++CurvesWithMorphTargets;
        if (const FCurveMetaData* Metadata = Mesh->GetSkeleton()
            ? Mesh->GetSkeleton()->GetCurveMetaData(CurveName) : nullptr;
            Metadata && Metadata->Type.bMorphtarget)
        {
            ++CurvesWithMorphMetadata;
        }
    }
    TestTrue(TEXT("VMD morph curves resolve to imported MorphTargets"), CurvesWithMorphTargets > 0);
    // Every expression curve emitted from the VMD is source animation data,
    // including tracks authored for morphs absent from the target mesh.  The
    // animation model may also contain UE's reserved internal control curve;
    // that curve is not an imported expression and is excluded here.
    TestTrue(TEXT("VMD morph metadata covers all imported MorphTargets"),
        CurvesWithMorphMetadata >= CurvesWithMorphTargets);
    TestTrue(TEXT("VMD morph metadata includes curves without target MorphTargets"),
        CurvesWithMorphMetadata > CurvesWithMorphTargets);
    const int32 ExpectedMotionFrames = static_cast<int32>(ParsedMotion.GetLastFrame()) + 1;
    const FFrameRate MotionFrameRate = Animation->GetDataModel()->GetFrameRate();
    TestEqual(TEXT("VMD animation frame rate numerator is 30"), MotionFrameRate.Numerator, 30);
    TestEqual(TEXT("VMD animation frame rate denominator is one"), MotionFrameRate.Denominator, 1);
    // UAnimDataModel stores the inclusive source last frame as its play
    // length and derives NumberOfKeys as Length + 1.  This is the UE5.8
    // representation of AMAP5's samples 0..lastFrame.
    TestEqual(TEXT("VMD animation stores the inclusive source last frame as UE play length"),
        Animation->GetDataModel()->GetNumberOfFrames(), ExpectedMotionFrames - 1);
    TestEqual(TEXT("VMD animation key count equals source frame count"),
        Animation->GetDataModel()->GetNumberOfKeys(), ExpectedMotionFrames);
    const double ExpectedMotionSeconds = static_cast<double>(ExpectedMotionFrames - 1) / 30.0;
    TestTrue(TEXT("Animation duration follows source VMD"),
        FMath::IsNearlyEqual(Animation->GetPlayLength(), ExpectedMotionSeconds, 1.0e-4));
    TestNotNull(TEXT("Animation preserves original VMD data"), Animation->GetAssetUserData<UMMDVmdAssetUserData>());
    for (const FString& Warning : Warnings)
    {
        AddInfo(FString::Printf(TEXT("MMD_MOTION_IMPORT_WARNING %s"), *Warning));
    }

    // Expression curves are source animation data, not a filtered view of
    // the target mesh's current MorphTarget list.  Importing the same VMD
    // against the deliberately no-morph mesh must still retain keyed curves.
    if (NoMorphMesh)
    {
        UMMDVmdImportOptions* NoTargetMorphOptions = NewObject<UMMDVmdImportOptions>();
        NoTargetMorphOptions->ImportType = EMMDVmdImportType::CharacterMotion;
        NoTargetMorphOptions->TargetSkeletalMesh = NoMorphMesh;
        NoTargetMorphOptions->CharacterBakeRate = EMMDSequencerFrameRate::Fps30;
        UPackage* NoTargetMorphPackage = CreatePackage(
            TEXT("/Game/MMD2UnrealAutomation/A_Sample_NoMorphTarget"));
        FText NoTargetMorphError;
        TArray<FString> NoTargetMorphWarnings;
        UAnimSequence* NoTargetMorphAnimation = Cast<UAnimSequence>(FMMDVmdAssetImporter::Import(
            MotionFile,
            NoTargetMorphPackage,
            TEXT("A_Sample_NoMorphTarget"),
            RF_Public | RF_Standalone | RF_Transient,
            *NoTargetMorphOptions,
            NoTargetMorphError,
            NoTargetMorphWarnings));
        TestNotNull(*FString::Printf(TEXT("VMD imports against mesh without morph targets: %s"),
            *NoTargetMorphError.ToString()), NoTargetMorphAnimation);
        if (NoTargetMorphAnimation)
        {
            TestTrue(TEXT("VMD retains morph curves without matching MorphTargets"),
                NoTargetMorphAnimation->GetDataModel()->GetNumberOfFloatCurves() > 0);
            int32 NoTargetMorphCurvesWithKeys = 0;
            for (const FFloatCurve& Curve : NoTargetMorphAnimation->GetDataModel()->GetFloatCurves())
            {
                if (Curve.FloatCurve.GetNumKeys() > 0) ++NoTargetMorphCurvesWithKeys;
            }
            TestTrue(TEXT("VMD retained morph curves contain keyframes"), NoTargetMorphCurvesWithKeys > 0);
        }
        for (const FString& Warning : NoTargetMorphWarnings)
        {
            AddInfo(FString::Printf(TEXT("MMD_NO_TARGET_MOTION_IMPORT_WARNING %s"), *Warning));
            TestFalse(TEXT("VMD does not drop curves because a MorphTarget is missing"),
                Warning.Contains(TEXT("target mesh has no matching imported Morph Target")));
        }
    }

    UMMDVmdImportOptions* SplitMotionOptions = NewObject<UMMDVmdImportOptions>();
    SplitMotionOptions->ImportType = EMMDVmdImportType::CharacterMotion;
    SplitMotionOptions->TargetSkeletalMesh = Mesh;
    SplitMotionOptions->CharacterBakeRate = EMMDSequencerFrameRate::Fps30;
    SplitMotionOptions->bSeparateMotionAndExpression = true;
    UPackage* SplitMotionPackage = CreatePackage(TEXT("/Game/MMD2UnrealAutomation/A_Sample_Split"));
    Error = FText::GetEmpty();
    Warnings.Reset();
    UAnimSequence* SplitAnimation = Cast<UAnimSequence>(FMMDVmdAssetImporter::Import(
        MotionFile,
        SplitMotionPackage,
        TEXT("A_Sample_Split"),
        RF_Public | RF_Standalone | RF_Transient,
        *SplitMotionOptions,
        Error,
        Warnings));
    if (!TestNotNull(*FString::Printf(TEXT("Split VMD creates main sequence: %s"), *Error.ToString()), SplitAnimation))
    {
        return false;
    }
    TestTrue(TEXT("Split VMD main sequence contains bone tracks"), SplitAnimation->GetDataModel()->GetNumBoneTracks() > 0);
    TestEqual(TEXT("Split VMD main sequence has no morph curves"), SplitAnimation->GetDataModel()->GetNumberOfFloatCurves(), 0);
    const FString ExpressionPath = TEXT("/Game/MMD2UnrealAutomation/A_Sample_Split_Expression.A_Sample_Split_Expression");
    UAnimSequence* ExpressionSequence = LoadObject<UAnimSequence>(nullptr, *ExpressionPath, nullptr, LOAD_NoWarn);
    TestNotNull(TEXT("Split VMD creates exact-path expression sequence"), ExpressionSequence);
    if (ExpressionSequence)
    {
        TestEqual(TEXT("Expression sequence outer package is independent"),
            ExpressionSequence->GetOutermost()->GetName(),
            TEXT("/Game/MMD2UnrealAutomation/A_Sample_Split_Expression"));
        TestEqual(TEXT("Expression sequence asset name is stable"),
            ExpressionSequence->GetFName(), FName(TEXT("A_Sample_Split_Expression")));
        TestEqual(TEXT("Expression sequence has no bone tracks"),
            ExpressionSequence->GetDataModel()->GetNumBoneTracks(), 0);
        TestTrue(TEXT("Expression sequence contains morph curves"),
            ExpressionSequence->GetDataModel()->GetNumberOfFloatCurves() > 0);
        TestEqual(TEXT("Expression sequence additive type is Local Space Base"),
            ExpressionSequence->AdditiveAnimType, AAT_LocalSpaceBase);
        TestEqual(TEXT("Expression sequence uses reference pose"),
            ExpressionSequence->RefPoseType, ABPT_RefPose);
        TestNotNull(TEXT("Expression sequence preserves VMD metadata"),
            ExpressionSequence->GetAssetUserData<UMMDVmdAssetUserData>());
    }

    MMD::FMMDVmdMotion ParsedCameraMotion;
    const MMD::FMMDParseResult CameraMotionParse = MMD::FMMDVmdParser::ParseFile(CameraFile, ParsedCameraMotion);
    TestTrue(TEXT("Camera VMD reparses for camera-track assertions"), CameraMotionParse.bSuccess);
    MMD::FMMDVmdCameraEvaluator CameraEvaluator(ParsedCameraMotion.CameraKeys, 60);
    const int32 ExpectedDenseCameraKeys = CameraEvaluator.GetLastOutputFrame() + 1;

    UMMDVmdImportOptions* CameraOptions = NewObject<UMMDVmdImportOptions>();
    CameraOptions->ImportType = EMMDVmdImportType::Camera;
    CameraOptions->CameraFrameRate = EMMDSequencerFrameRate::Fps60;
    CameraOptions->bCameraKeyframesOnly = false;
    UPackage* CameraPackage = CreatePackage(TEXT("/Game/MMD2UnrealAutomation/LS_Sample"));
    Error = FText::GetEmpty();
    Warnings.Reset();
    ULevelSequence* LevelSequence = Cast<ULevelSequence>(FMMDVmdAssetImporter::Import(
        CameraFile,
        CameraPackage,
        TEXT("LS_Sample"),
        RF_Public | RF_Standalone | RF_Transient,
        *CameraOptions,
        Error,
        Warnings));
    if (!TestNotNull(*FString::Printf(TEXT("Camera VMD creates ULevelSequence: %s"), *Error.ToString()), LevelSequence))
    {
        return false;
    }
    UMovieScene* MovieScene = LevelSequence->GetMovieScene();
    if (!TestNotNull(TEXT("Level Sequence owns Movie Scene"), MovieScene))
    {
        return false;
    }
    TestEqual(TEXT("Camera display rate numerator"), MovieScene->GetDisplayRate().Numerator, 60);
    TestEqual(TEXT("Camera display rate denominator"), MovieScene->GetDisplayRate().Denominator, 1);
    TestEqual(TEXT("Camera tick rate numerator"), MovieScene->GetTickResolution().Numerator, 60);
    TestEqual(TEXT("Camera playback end is exclusive after the last retimed source frame"),
        MovieScene->GetPlaybackRange().GetUpperBoundValue().Value, ExpectedDenseCameraKeys);
    int32 BindingTrackCount = 0;
    const UMovieScene* ConstMovieScene = MovieScene;
    for (const FMovieSceneBinding& Binding : ConstMovieScene->GetBindings())
    {
        BindingTrackCount += Binding.GetTracks().Num();
    }
    TestTrue(TEXT("Camera sequence contains actor transform and component lens tracks"), BindingTrackCount >= 2);
    UMovieSceneCameraCutTrack* CameraCutTrack = Cast<UMovieSceneCameraCutTrack>(MovieScene->GetCameraCutTrack());
    TestNotNull(TEXT("Camera sequence contains camera cut track"), CameraCutTrack);

    const TArray<FMovieSceneBindingProxy> CameraSpawnables = UMovieSceneSequenceExtensions::GetSpawnables(LevelSequence);
    TestEqual(TEXT("Camera sequence exposes one UE5.8 spawnable binding"), CameraSpawnables.Num(), 1);
    TestEqual(TEXT("Camera sequence does not rely on legacy FMovieSceneSpawnable data"), MovieScene->GetSpawnableCount(), 0);
    if (CameraSpawnables.Num() == 1)
    {
        const FGuid CameraGuid = CameraSpawnables[0].BindingID;
        TestTrue(TEXT("Camera spawnable GUID is valid"), CameraGuid.IsValid());

        const FMovieSceneBindingReferences* BindingReferences = LevelSequence->GetBindingReferences();
        const UMovieSceneSpawnableActorBinding* CameraCustomBinding = BindingReferences
            ? Cast<const UMovieSceneSpawnableActorBinding>(BindingReferences->GetCustomBinding(CameraGuid, 0))
            : nullptr;
        TestNotNull(TEXT("Camera actor uses UMovieSceneSpawnableActorBinding"), CameraCustomBinding);

        const AMMDCineCameraActor* CameraTemplate = CameraCustomBinding
            ? Cast<const AMMDCineCameraActor>(const_cast<UMovieSceneSpawnableActorBinding*>(CameraCustomBinding)->GetObjectTemplate())
            : nullptr;
        TestNotNull(TEXT("Camera spawnable owns an MMD two-node camera template"), CameraTemplate);
        TestTrue(TEXT("Camera spawnable class is AMMDCineCameraActor"),
            CameraTemplate && CameraTemplate->GetClass() == AMMDCineCameraActor::StaticClass());

        const FMovieScenePossessable* CameraComponentPossessable = nullptr;
        for (int32 Index = 0; Index < MovieScene->GetPossessableCount(); ++Index)
        {
            const FMovieScenePossessable& Candidate = MovieScene->GetPossessable(Index);
            if (Candidate.GetParent() == CameraGuid &&
                Candidate.GetPossessedObjectClass() == UCineCameraComponent::StaticClass())
            {
                CameraComponentPossessable = &Candidate;
                break;
            }
        }
        TestNotNull(TEXT("Camera spawnable has a child CineCameraComponent possessable"), CameraComponentPossessable);
        if (CameraComponentPossessable)
        {
            const FGuid CameraComponentGuid = CameraComponentPossessable->GetGuid();
            TestTrue(TEXT("Camera component possessable GUID is valid"), CameraComponentGuid.IsValid());
            TestEqual(TEXT("Camera component binding is parented to camera actor"),
                CameraComponentPossessable->GetParent(), CameraGuid);
            TestFalse(TEXT("Camera component relies on ParentGuid instead of a broken relative spawnable binding"),
                CameraComponentPossessable->GetSpawnableObjectBindingID().GetGuid().IsValid());

            const FMovieSceneBinding* CameraBinding = MovieScene->FindBinding(CameraGuid);
            const FMovieSceneBinding* CameraComponentBinding = MovieScene->FindBinding(CameraComponentGuid);
            TestNotNull(TEXT("Camera actor binding exists"), CameraBinding);
            TestNotNull(TEXT("Camera component binding exists"), CameraComponentBinding);
            if (CameraBinding)
            {
                bool bActorHasComponentPropertyTrack = false;
                bool bActorHasTransformTrack = false;
                bool bActorTransformIsPerFrame = false;
                bool bActorWorldPositionMatches = false;
                bool bActorWorldPositionIncludesDistance = false;
                for (UMovieSceneTrack* Track : CameraBinding->GetTracks())
                {
                    if (const UMovieScene3DTransformTrack* ActorTransformTrack = Cast<UMovieScene3DTransformTrack>(Track))
                    {
                        bActorHasTransformTrack = true;
                        for (UMovieSceneSection* Section : ActorTransformTrack->GetAllSections())
                        {
                            if (const UMovieScene3DTransformSection* TransformSection = Cast<UMovieScene3DTransformSection>(Section))
                            {
                                const TArrayView<FMovieSceneDoubleChannel*> Channels =
                                    TransformSection->GetChannelProxy().GetChannels<FMovieSceneDoubleChannel>();
                                if (Channels.Num() >= 9)
                                {
                                    bActorTransformIsPerFrame = true;
                                    for (int32 ChannelIndex = 0; ChannelIndex < 9; ++ChannelIndex)
                                    {
                                        const TArrayView<const FFrameNumber> Times = Channels[ChannelIndex]->GetTimes();
                                        bActorTransformIsPerFrame &= Times.Num() == ExpectedDenseCameraKeys;
                                        for (int32 KeyIndex = 0; bActorTransformIsPerFrame && KeyIndex < Times.Num(); ++KeyIndex)
                                        {
                                            bActorTransformIsPerFrame &= Times[KeyIndex].Value == KeyIndex;
                                        }
                                    }

                                    const TArrayView<const FMovieSceneDoubleValue> XValues = Channels[0]->GetValues();
                                    const TArrayView<const FMovieSceneDoubleValue> YValues = Channels[1]->GetValues();
                                    const TArrayView<const FMovieSceneDoubleValue> ZValues = Channels[2]->GetValues();
                                    if (XValues.Num() == ExpectedDenseCameraKeys &&
                                        YValues.Num() == ExpectedDenseCameraKeys &&
                                        ZValues.Num() == ExpectedDenseCameraKeys)
                                    {
                                        const MMD::FMMDCoordinateConverter Converter;
                                        const MMD::FMMDUnrealCameraPose FirstPose = CameraEvaluator.EvaluateUnreal(0, Converter);
                                        const MMD::FMMDUnrealCameraPose LastPose = CameraEvaluator.EvaluateUnreal(
                                            CameraEvaluator.GetLastOutputFrame(), Converter);
                                        const FVector FirstImported(XValues[0].Value, YValues[0].Value, ZValues[0].Value);
                                        const FVector LastImported(XValues.Last().Value, YValues.Last().Value, ZValues.Last().Value);
                                        bActorWorldPositionMatches = FirstImported.Equals(FirstPose.Transform.GetLocation(), 0.01) &&
                                            LastImported.Equals(LastPose.Transform.GetLocation(), 0.01);
                                        bActorWorldPositionIncludesDistance =
                                            !FirstImported.Equals(FirstPose.TargetTransform.GetLocation(), 0.01) &&
                                            FMath::Abs(FirstPose.CameraLocalX) > KINDA_SMALL_NUMBER;
                                    }
                                }
                            }
                        }
                    }
                    // The actor's required 3D transform track derives from
                    // UMovieScenePropertyTrack too; only component-property
                    // tracks belong on the child CineCameraComponent binding.
                    if (Cast<UMovieScenePropertyTrack>(Track) &&
                        !Cast<UMovieScene3DTransformTrack>(Track))
                    {
                        bActorHasComponentPropertyTrack = true;
                    }
                }
                TestFalse(TEXT("Camera actor binding does not own component property tracks"), bActorHasComponentPropertyTrack);
                TestTrue(TEXT("Camera actor owns the world transform track"), bActorHasTransformTrack);
                TestTrue(TEXT("Full-frame camera actor transform is keyed on every output frame"), bActorTransformIsPerFrame);
                TestTrue(TEXT("Full-frame camera actor keys match evaluated world coordinates"), bActorWorldPositionMatches);
                TestTrue(TEXT("Full-frame camera actor world position includes signed distance"),
                    bActorWorldPositionIncludesDistance);
            }
            if (CameraComponentBinding)
            {
                bool bHasFocalTrack = false;
                bool bHasOrthoTrack = false;
                bool bHasProjectionTrack = false;
                bool bHasComponentTransformTrack = false;
                for (UMovieSceneTrack* Track : CameraComponentBinding->GetTracks())
                {
                    if (const UMovieScenePropertyTrack* PropertyTrack = Cast<UMovieScenePropertyTrack>(Track))
                    {
                        bHasFocalTrack |= PropertyTrack->GetPropertyPath() == FName(TEXT("CurrentFocalLength"));
                        bHasOrthoTrack |= PropertyTrack->GetPropertyPath() == FName(TEXT("OrthoWidth"));
                        bHasProjectionTrack |= PropertyTrack->GetPropertyPath() == FName(TEXT("ProjectionMode"));
                    }
                    if (const UMovieScene3DTransformTrack* ComponentTransformTrack = Cast<UMovieScene3DTransformTrack>(Track))
                    {
                        bHasComponentTransformTrack = true;
                    }
                }
                TestTrue(TEXT("Camera component has focal length track"), bHasFocalTrack);
                TestFalse(TEXT("Camera component does not serialize invalid orthographic width track"), bHasOrthoTrack);
                TestFalse(TEXT("Camera component does not serialize invalid projection mode track"), bHasProjectionTrack);
                TestFalse(TEXT("Camera component has no distance transform track"), bHasComponentTransformTrack);
            }
        }

        if (CameraTemplate)
        {
            UCineCameraComponent* TemplateCameraComponent = CameraTemplate->GetCineCameraComponent();
            TestNotNull(TEXT("Camera spawnable owns CineCameraComponent"), TemplateCameraComponent);
            TestTrue(TEXT("MMD Tools vertical filmback uses 32mm sensor height"),
                TemplateCameraComponent && FMath::IsNearlyEqual(TemplateCameraComponent->Filmback.SensorHeight, 32.0f));
            TestEqual(TEXT("MMD CineCamera focus defaults to Disable"),
                TemplateCameraComponent ? TemplateCameraComponent->FocusSettings.FocusMethod : ECameraFocusMethod::Disable,
                ECameraFocusMethod::Disable);
            if (TemplateCameraComponent)
            {
                FTrackInstancePropertyBindings FocalBindings(FName(TEXT("CurrentFocalLength")), TEXT("CurrentFocalLength"));
                TestTrue(TEXT("Camera focal property resolves on component template"), FocalBindings.HasValidBinding(*TemplateCameraComponent));
            }
            TestTrue(TEXT("CineCamera component is offset child of MMD target root"),
                CameraTemplate->GetRootComponent() != CameraTemplate->GetCineCameraComponent());
        }
        if (CameraCutTrack && CameraCutTrack->GetAllSections().Num() > 0)
        {
            const UMovieSceneCameraCutSection* CutSection = Cast<UMovieSceneCameraCutSection>(CameraCutTrack->GetAllSections()[0]);
            TestNotNull(TEXT("Camera cut section exists"), CutSection);
            if (CutSection)
            {
                TestEqual(TEXT("Camera cut targets actor spawnable"), CutSection->GetCameraBindingID().GetGuid(), CameraGuid);
            }
        }
    }
    TestNotNull(TEXT("Camera preserves original VMD data"), LevelSequence->GetAssetUserData<UMMDVmdAssetUserData>());

    // Sparse camera mode must retain the source key count and VMD curve
    // tangents while using the same 30->60 retime as dense mode.
    const int32 ExpectedSparseCameraKeys = CameraEvaluator.GetKeys().Num();
    UMMDVmdImportOptions* SparseCameraOptions = NewObject<UMMDVmdImportOptions>();
    SparseCameraOptions->ImportType = EMMDVmdImportType::Camera;
    SparseCameraOptions->CameraFrameRate = EMMDSequencerFrameRate::Fps60;
    SparseCameraOptions->bCameraKeyframesOnly = true;
    UPackage* SparseCameraPackage = CreatePackage(TEXT("/Game/MMD2UnrealAutomation/LS_Sample_Sparse"));
    Error = FText::GetEmpty();
    TArray<FString> SparseWarnings;
    ULevelSequence* SparseLevelSequence = Cast<ULevelSequence>(FMMDVmdAssetImporter::Import(
        CameraFile,
        SparseCameraPackage,
        TEXT("LS_Sample_Sparse"),
        RF_Public | RF_Standalone | RF_Transient,
        *SparseCameraOptions,
        Error,
        SparseWarnings));
    TestNotNull(*FString::Printf(TEXT("Sparse camera VMD creates ULevelSequence: %s"), *Error.ToString()), SparseLevelSequence);
    if (SparseLevelSequence && ExpectedSparseCameraKeys > 0)
    {
        UMovieScene* SparseMovieScene = SparseLevelSequence->GetMovieScene();
        TestNotNull(TEXT("Sparse camera sequence owns Movie Scene"), SparseMovieScene);
        const TArray<FMovieSceneBindingProxy> SparseSpawnables = UMovieSceneSequenceExtensions::GetSpawnables(SparseLevelSequence);
        TestEqual(TEXT("Sparse camera exposes one spawnable"), SparseSpawnables.Num(), 1);
        if (SparseMovieScene && SparseSpawnables.Num() == 1)
        {
            const FGuid SparseCameraGuid = SparseSpawnables[0].BindingID;
            const FMovieSceneBindingReferences* SparseBindingReferences = SparseLevelSequence->GetBindingReferences();
            const UMovieSceneSpawnableActorBinding* SparseCustomBinding = SparseBindingReferences
                ? Cast<const UMovieSceneSpawnableActorBinding>(
                    SparseBindingReferences->GetCustomBinding(SparseCameraGuid, 0))
                : nullptr;
            const AMMDCineCameraActor* SparseCameraTemplate = SparseCustomBinding
                ? Cast<const AMMDCineCameraActor>(
                    const_cast<UMovieSceneSpawnableActorBinding*>(SparseCustomBinding)->GetObjectTemplate())
                : nullptr;
            TestNotNull(TEXT("Sparse camera uses AMMDCineCameraActor spawnable"), SparseCameraTemplate);
            TestTrue(TEXT("Sparse camera spawnable class is AMMDCineCameraActor"),
                SparseCameraTemplate && SparseCameraTemplate->GetClass() == AMMDCineCameraActor::StaticClass());

            const FMovieSceneBinding* SparseCameraBinding = SparseMovieScene->FindBinding(SparseCameraGuid);
            FGuid SparseComponentGuid;
            for (int32 PossessableIndex = 0; PossessableIndex < SparseMovieScene->GetPossessableCount(); ++PossessableIndex)
            {
                const FMovieScenePossessable& Possessable = SparseMovieScene->GetPossessable(PossessableIndex);
                if (Possessable.GetParent() == SparseCameraGuid &&
                    Possessable.GetPossessedObjectClass() == UCineCameraComponent::StaticClass())
                {
                    SparseComponentGuid = Possessable.GetGuid();
                    break;
                }
            }
            const FMovieSceneBinding* SparseComponentBinding = SparseMovieScene->FindBinding(SparseComponentGuid);
            TestTrue(TEXT("Sparse camera has component possessable"), SparseComponentGuid.IsValid());
            TestNotNull(TEXT("Sparse camera component binding exists"), SparseComponentBinding);
            if (SparseCameraBinding)
            {
                bool bHasSparseActorTransform = false;
                bool bSparseActorStoresOnlySixSourceChannels = false;
                bool bSparseActorUsesTargetNotWorldCamera = false;
                bool bSparseActorUsesCorrectMmdEulerChannels = false;
                for (UMovieSceneTrack* Track : SparseCameraBinding->GetTracks())
                {
                    if (UMovieScene3DTransformTrack* TransformTrack = Cast<UMovieScene3DTransformTrack>(Track))
                    {
                        bHasSparseActorTransform = true;
                        for (UMovieSceneSection* Section : TransformTrack->GetAllSections())
                        {
                            if (UMovieScene3DTransformSection* TransformSection = Cast<UMovieScene3DTransformSection>(Section))
                            {
                                const TArrayView<FMovieSceneDoubleChannel*> Channels = TransformSection->GetChannelProxy().GetChannels<FMovieSceneDoubleChannel>();
                                TestTrue(TEXT("Sparse camera transform exposes six source channels"), Channels.Num() >= 6);
                                if (Channels.Num() >= 6)
                                {
                                    int32 SourceKeyedChannelCount = 0;
                                    for (int32 ChannelIndex = 0; ChannelIndex < 6; ++ChannelIndex)
                                    {
                                        TestEqual(TEXT("Sparse transform channel keeps VMD key count"),
                                            Channels[ChannelIndex]->GetNumKeys(), ExpectedSparseCameraKeys);
                                        SourceKeyedChannelCount +=
                                            Channels[ChannelIndex]->GetNumKeys() == ExpectedSparseCameraKeys ? 1 : 0;
                                    }
                                    if (Channels.Num() >= 9)
                                    {
                                        for (int32 ChannelIndex = 6; ChannelIndex < 9; ++ChannelIndex)
                                        {
                                            TestEqual(TEXT("Sparse camera scale has only one identity key"),
                                                Channels[ChannelIndex]->GetNumKeys(), 1);
                                            SourceKeyedChannelCount +=
                                                Channels[ChannelIndex]->GetNumKeys() == ExpectedSparseCameraKeys ? 1 : 0;
                                        }
                                    }
                                    bSparseActorStoresOnlySixSourceChannels = SourceKeyedChannelCount == 6;

                                    const TArrayView<const FMovieSceneDoubleValue> XValues = Channels[0]->GetValues();
                                    const TArrayView<const FMovieSceneDoubleValue> YValues = Channels[1]->GetValues();
                                    const TArrayView<const FMovieSceneDoubleValue> ZValues = Channels[2]->GetValues();
                                    const TArrayView<const FMovieSceneDoubleValue> RollValues = Channels[3]->GetValues();
                                    const TArrayView<const FMovieSceneDoubleValue> PitchValues = Channels[4]->GetValues();
                                    const TArrayView<const FMovieSceneDoubleValue> YawValues = Channels[5]->GetValues();
                                    if (XValues.Num() > 0 && YValues.Num() > 0 && ZValues.Num() > 0 &&
                                        RollValues.Num() > 0 && PitchValues.Num() > 0 && YawValues.Num() > 0)
                                    {
                                        const MMD::FMMDCoordinateConverter Converter;
                                        const MMD::FMMDVmdCameraKey& FirstKey = CameraEvaluator.GetKeys()[0];
                                        const MMD::FMMDUnrealCameraPose FirstPose = Converter.ToUnrealCamera(
                                            FirstKey.TargetPosition, FirstKey.Rotation, FirstKey.Distance,
                                            FirstKey.ViewAngle, FirstKey.bPerspective);
                                        const FVector ImportedTarget(
                                            XValues[0].Value, YValues[0].Value, ZValues[0].Value);
                                        bSparseActorUsesTargetNotWorldCamera =
                                            ImportedTarget.Equals(FirstPose.TargetTransform.GetLocation(), 0.01) &&
                                            !ImportedTarget.Equals(FirstPose.Transform.GetLocation(), 0.01);
                                        const FRotator ExpectedRigRotation =
                                            Converter.ToUnrealCameraRigRotator(FirstKey.Rotation);
                                        bSparseActorUsesCorrectMmdEulerChannels =
                                            FMath::IsNearlyEqual(RollValues[0].Value, ExpectedRigRotation.Roll, 1.0e-3) &&
                                            FMath::IsNearlyEqual(PitchValues[0].Value, ExpectedRigRotation.Pitch, 1.0e-3) &&
                                            FMath::IsNearlyEqual(YawValues[0].Value, ExpectedRigRotation.Yaw, 1.0e-3);
                                    }
                                }
                            }
                        }
                    }
                }
                TestTrue(TEXT("Sparse camera actor owns a target/rotation transform track"),
                    bHasSparseActorTransform);
                TestTrue(TEXT("Sparse camera actor has exactly six source-keyed target/rotation channels"),
                    bSparseActorStoresOnlySixSourceChannels);
                TestTrue(TEXT("Sparse camera actor excludes distance from its target position"),
                    bSparseActorUsesTargetNotWorldCamera);
                TestTrue(TEXT("Sparse camera actor maps VMD Z/X/-Y to Roll/Pitch/Yaw"),
                    bSparseActorUsesCorrectMmdEulerChannels);
            }
            if (SparseComponentBinding)
            {
                int32 DistanceTransformTrackCount = 0;
                bool bDistanceMaskIsTranslationXOnly = false;
                bool bOnlyDistanceXHasKeys = false;
                bool bDistanceTimesMatchRetimedSource = false;
                bool bDistancePreservesSignedNegativeX = false;
                bool bDistanceUsesVmdCubicTangent = false;
                for (UMovieSceneTrack* Track : SparseComponentBinding->GetTracks())
                {
                    if (UMovieScene3DTransformTrack* TransformTrack = Cast<UMovieScene3DTransformTrack>(Track))
                    {
                        ++DistanceTransformTrackCount;
                        for (UMovieSceneSection* Section : TransformTrack->GetAllSections())
                        {
                            if (UMovieScene3DTransformSection* TransformSection = Cast<UMovieScene3DTransformSection>(Section))
                            {
                                const TArrayView<FMovieSceneDoubleChannel*> Channels = TransformSection->GetChannelProxy().GetChannels<FMovieSceneDoubleChannel>();
                                bDistanceMaskIsTranslationXOnly =
                                    TransformSection->GetMask().GetChannels() == EMovieSceneTransformChannel::TranslationX;
                                if (Channels.Num() >= 9)
                                {
                                    TestEqual(TEXT("Sparse distance channel keeps VMD key count"),
                                        Channels[0]->GetNumKeys(), ExpectedSparseCameraKeys);
                                    bOnlyDistanceXHasKeys = true;
                                    for (int32 ChannelIndex = 1; ChannelIndex < 9; ++ChannelIndex)
                                    {
                                        bOnlyDistanceXHasKeys &= Channels[ChannelIndex]->GetNumKeys() == 0;
                                    }

                                    const TArrayView<const FFrameNumber> DistanceTimes = Channels[0]->GetTimes();
                                    const TArrayView<const FMovieSceneDoubleValue> DistanceValues = Channels[0]->GetValues();
                                    const TArray<int32>& ExpectedTimes = CameraEvaluator.GetOutputKeyFrames();
                                    bDistanceTimesMatchRetimedSource = DistanceTimes.Num() == ExpectedTimes.Num();
                                    for (int32 KeyIndex = 0;
                                         bDistanceTimesMatchRetimedSource && KeyIndex < DistanceTimes.Num(); ++KeyIndex)
                                    {
                                        bDistanceTimesMatchRetimedSource &=
                                            DistanceTimes[KeyIndex].Value == ExpectedTimes[KeyIndex];
                                    }

                                    const TArray<MMD::FMMDVmdCameraKey>& SourceKeys = CameraEvaluator.GetKeys();
                                    if (DistanceValues.Num() > 0 && !SourceKeys.IsEmpty())
                                    {
                                        const double ExpectedFirstDistance = static_cast<double>(SourceKeys[0].Distance) *
                                            MMD::FMMDCoordinateConverter{}.GetSettings().CentimetersPerMmdUnit;
                                        bDistancePreservesSignedNegativeX = ExpectedFirstDistance < 0.0 &&
                                            FMath::IsNearlyEqual(DistanceValues[0].Value, ExpectedFirstDistance, 0.01);
                                    }

                                    int32 CubicKeyIndex = INDEX_NONE;
                                    for (int32 KeyIndex = 0; KeyIndex + 1 < SourceKeys.Num(); ++KeyIndex)
                                    {
                                        if (SourceKeys[KeyIndex + 1].FrameNumber > SourceKeys[KeyIndex].FrameNumber + 1 &&
                                            SourceKeys[KeyIndex + 1].Distance != SourceKeys[KeyIndex].Distance &&
                                            SourceKeys[KeyIndex + 1].DistanceCurve.X1 > 0)
                                        {
                                            CubicKeyIndex = KeyIndex;
                                            break;
                                        }
                                    }
                                    if (DistanceValues.IsValidIndex(CubicKeyIndex))
                                    {
                                        const MMD::FMMDVmdCameraKey& CurrentKey = SourceKeys[CubicKeyIndex];
                                        const MMD::FMMDVmdCameraKey& NextKey = SourceKeys[CubicKeyIndex + 1];
                                        const double Scale = MMD::FMMDCoordinateConverter{}.
                                            GetSettings().CentimetersPerMmdUnit;
                                        const double SegmentSeconds = static_cast<double>(
                                            ExpectedTimes[CubicKeyIndex + 1] - ExpectedTimes[CubicKeyIndex]) / 60.0;
                                        const double HandleTime = SegmentSeconds *
                                            static_cast<double>(NextKey.DistanceCurve.X1) / 127.0;
                                        const double HandleValue =
                                            (static_cast<double>(NextKey.Distance) - CurrentKey.Distance) * Scale *
                                            static_cast<double>(NextKey.DistanceCurve.Y1) / 127.0;
                                        const double ExpectedLeaveTangent = HandleValue / (HandleTime * 60.0);
                                        const double ExpectedLeaveWeight = FMath::Sqrt(
                                            HandleTime * HandleTime + HandleValue * HandleValue);
                                        const FMovieSceneDoubleValue& ImportedValue = DistanceValues[CubicKeyIndex];
                                        const double TangentTolerance = FMath::Max(
                                            1.0e-4, FMath::Abs(ExpectedLeaveTangent) * 1.0e-4);
                                        const double WeightTolerance = FMath::Max(
                                            1.0e-4, FMath::Abs(ExpectedLeaveWeight) * 1.0e-4);
                                        bDistanceUsesVmdCubicTangent =
                                            ImportedValue.InterpMode == RCIM_Cubic &&
                                            ImportedValue.TangentMode == RCTM_Break &&
                                            (ImportedValue.Tangent.TangentWeightMode == RCTWM_WeightedLeave ||
                                             ImportedValue.Tangent.TangentWeightMode == RCTWM_WeightedBoth) &&
                                            FMath::IsNearlyEqual(
                                                static_cast<double>(ImportedValue.Tangent.LeaveTangent),
                                                ExpectedLeaveTangent, TangentTolerance) &&
                                            FMath::IsNearlyEqual(
                                                static_cast<double>(ImportedValue.Tangent.LeaveTangentWeight),
                                                ExpectedLeaveWeight, WeightTolerance);
                                    }
                                }
                            }
                        }
                    }
                    if (UMovieSceneFloatTrack* FloatTrack = Cast<UMovieSceneFloatTrack>(Track))
                    {
                        if (FloatTrack->GetPropertyPath() == FName(TEXT("CurrentFocalLength")))
                        {
                            for (UMovieSceneSection* Section : FloatTrack->GetAllSections())
                            {
                                if (UMovieSceneFloatSection* FloatSection = Cast<UMovieSceneFloatSection>(Section))
                                {
                                    FMovieSceneFloatChannel& Channel = FloatSection->GetChannel();
                                    TestEqual(TEXT("Sparse focal channel keeps VMD key count"),
                                        Channel.GetNumKeys(), ExpectedSparseCameraKeys);
                                    if (Channel.GetNumKeys() > 0)
                                    {
                                        TestEqual(TEXT("Sparse focal keys use cubic interpolation"),
                                            static_cast<ERichCurveInterpMode>(Channel.GetValues()[0].InterpMode), RCIM_Cubic);
                                        TestEqual(TEXT("Sparse focal keys use explicit VMD tangents"),
                                            static_cast<ERichCurveTangentMode>(Channel.GetValues()[0].TangentMode), RCTM_Break);
                                    }
                                }
                            }
                        }
                    }
                }
                TestEqual(TEXT("Sparse camera component has exactly one distance transform track"),
                    DistanceTransformTrackCount, 1);
                TestTrue(TEXT("Sparse distance section enables only TranslationX"),
                    bDistanceMaskIsTranslationXOnly);
                TestTrue(TEXT("Sparse component stores keys only on local TranslationX"),
                    bOnlyDistanceXHasKeys);
                TestTrue(TEXT("Sparse distance keys use exact retimed source frames"),
                    bDistanceTimesMatchRetimedSource);
                TestTrue(TEXT("Sparse VMD negative distance remains negative local X"),
                    bDistancePreservesSignedNegativeX);
                TestTrue(TEXT("Sparse local-X distance uses the VMD DistanceCurve cubic tangent"),
                    bDistanceUsesVmdCubicTangent);
            }
        }
    }

    AddInfo(FString::Printf(
        TEXT("MMD_NATIVE_ASSET_SUMMARY mesh_bones=%d mesh_lods=%d animation_seconds=%.6f camera_rate=%d/%d camera_end=%d pmx_warnings=%d"),
        RefSkeleton.GetNum(),
        Mesh->GetLODNum(),
        Animation->GetPlayLength(),
        MovieScene->GetDisplayRate().Numerator,
        MovieScene->GetDisplayRate().Denominator,
        MovieScene->GetPlaybackRange().GetUpperBoundValue().Value,
        PmxWarningCount));
    return true;
}

#endif
