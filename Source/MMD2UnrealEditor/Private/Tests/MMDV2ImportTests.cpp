#if WITH_DEV_AUTOMATION_TESTS
#include "Misc/AutomationTest.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Misc/PackageName.h"
#include "Animation/AnimBlueprint.h"
#include "Animation/Skeleton.h"
#include "Animation/AnimSequence.h"
#include "Animation/AnimData/IAnimationDataController.h"
#include "Animation/AnimInstance.h"
#include "Import/MMDKawaiiNodeView.h"
#include "Components/SkeletalMeshComponent.h"
#include "Editor.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "RigEditor/IKRigController.h"
#include "RetargetEditor/IKRetargeterController.h"
#include "Retargeter/IKRetargetProcessor.h"
#include "Retargeter/RetargetOps/PelvisMotionOp.h"
#include "Retargeter/RetargetOps/RunIKRigOp.h"
#include "Rig/IKRigDefinition.h"
#include "Animation/MMDPmxAnimGraphNodes.h"
#include "ControlRigBlueprintLegacy.h"
#include "Engine/SkeletalMesh.h"
#include "EdGraph/EdGraph.h"
#include "Import/MMDImportOptions.h"
#include "Import/MMDImportData.h"
#include "Import/MMDPmxAssetImporter.h"
#include "Import/MMDPmxFactory.h"
#include "Import/MMDPmxIKRigFixup.h"
#include "PMX/MMDPmxSdefRuntime.h"
#include "PMX/MMDPmxExpressionData.h"
#include "PMX/MMDPmxAuthoringIkTargetsOp.h"
#include "PMX/MMDPmxRetargetLocalFollowOp.h"
#include "PMX/MMDPmxTypes.h"
#include "UObject/UnrealType.h"
#include "Rendering/SkeletalMeshRenderData.h"
#include "Rendering/SkeletalMeshModel.h"
#include "Rendering/SkeletalMeshLODModel.h"
#include "Rigs/RigHierarchy.h"
#include "UObject/SavePackage.h"
#include "UObject/StrongObjectPtr.h"
#include "UObject/UObjectIterator.h"

namespace
{
struct FPmxFixture
{
    TArray<uint8> Bytes;
    template<typename T> void Put(T V) { Bytes.Append(reinterpret_cast<const uint8*>(&V), sizeof(T)); }
    void Text(const TCHAR* V)
    { FTCHARToUTF8 Utf8(V); Put<int32>(Utf8.Length()); Bytes.Append(reinterpret_cast<const uint8*>(Utf8.Get()), Utf8.Length()); }
    void Vec(float X, float Y, float Z) { Put(X); Put(Y); Put(Z); }
    void Write(bool bUpdated = false, bool bPureNativeSdef = false, bool bMixedSdefQdef = false, bool bFourBoneQdef = false)
    {
        for (uint8 V : {'P', 'M', 'X', ' '}) Put(V);
        Put(2.1f); Put<uint8>(8);
        for (uint8 V : {1, 0, 4, 4, 4, 4, 4, 4}) Put(V);
        Text(TEXT("V2 Fixture")); Text(TEXT("V2 Fixture")); Text(TEXT("")); Text(TEXT(""));
        Put<int32>(3);
        for (int32 I = 0; I < 3; ++I)
        {
            Vec(I == 1 ? 1.f : bUpdated ? 0.25f : 0.f, I == 2 ? 1.f : 0.f, 0);
            Vec(0, 0, -1); Put(I == 1 ? 1.f : 0.f); Put(I == 2 ? 1.f : 0.f);
            if ((bPureNativeSdef || bMixedSdefQdef) && I == 0)
            {
                Put<uint8>(3); // SDEF
                Put<int32>(0); Put<int32>(1); Put(0.35f);
                Vec(0, 0.3f, 0); Vec(0.1f, 0, 0); Vec(0, 0.2f, 0);
            }
            else if (bPureNativeSdef)
            {
                Put<uint8>(1); // BDEF2
                Put<int32>(0); Put<int32>(1); Put(0.35f);
            }
            else
            {
                Put<uint8>(4); // QDEF
                Put<int32>(0); Put<int32>(1); Put<int32>(bFourBoneQdef ? 2 : -1); Put<int32>(bFourBoneQdef ? 3 : -1);
                Put(bFourBoneQdef ? 0.1f : 0.35f); Put(bFourBoneQdef ? 0.2f : 0.65f);
                Put(bFourBoneQdef ? 0.3f : 0.f); Put(bFourBoneQdef ? 0.4f : 0.f);
            }
            Put(1.f);
        }
        Put<int32>(3); Put<int32>(0); Put<int32>(1); Put<int32>(2);
        Put<int32>(0); // textures
        Put<int32>(bUpdated ? 2 : 1);
        for (int32 Material = 0; Material < (bUpdated ? 2 : 1); ++Material)
        {
        Text(Material == 0 ? TEXT("Material") : TEXT("AddedMaterial")); Text(TEXT("Material"));
        Vec(1, 1, 1); Put(1.f); Vec(0, 0, 0); Put(0.f); Vec(0.5f, 0.5f, 0.5f);
        Put<uint8>(0); Vec(0, 0, 0); Put(0.f); Put(0.f);
        Put<int32>(-1); Put<int32>(-1); Put<uint8>(0); Put<uint8>(1); Put<uint8>(0); Text(TEXT("")); Put<int32>(Material == 0 ? 3 : 0);
        }
        Put<int32>((bUpdated ? 3 : 2) + (bFourBoneQdef ? 2 : 0));
        for (int32 I = 0; I < (bUpdated ? 3 : 2) + (bFourBoneQdef ? 2 : 0); ++I)
        {
            Text(I == 0 ? TEXT("センター") : I == 1 ? TEXT("頭") : bFourBoneQdef && I == 2 ? TEXT("Joint2") : bFourBoneQdef && I == 3 ? TEXT("Joint3") : TEXT("Jaw")); Text(I == 0 ? TEXT("center") : TEXT("head"));
            Vec(0, static_cast<float>(I), 0); Put<int32>(I - 1); Put<int32>(0); Put<uint16>(0x001e); Vec(0, 1, 0);
        }
        Put<int32>(bUpdated ? 8 : 7);
        // Bone, group, nested group, vertex, duplicate name, empty name, material.
        const uint8 Types[] = {2, 0, 0, 1, 2, 2, 8, 2};
        const uint8 Panels[] = {1, 2, 3, 4, 0, 1, 4, 2};
        for (int32 I = 0; I < (bUpdated ? 8 : 7); ++I)
        {
            Text(I == 4 ? TEXT("Bone") : I == 5 ? TEXT("") : I == 0 ? TEXT("Bone") :
                I == 1 ? TEXT("Group") : I == 2 ? TEXT("Nested") : I == 3 ? TEXT("Vertex") : I == 6 ? TEXT("Material") : TEXT("AddedExpression"));
            Text(TEXT("")); Put(Panels[I]); Put(Types[I]); Put<int32>(I == 6 ? 0 : 1);
            if (Types[I] == 2) { Put<int32>(1); Vec(0.1f, 0.2f, 0.3f); Vec(0, 0, 0.38268343f); Put(0.9238795f); }
            else if (Types[I] == 0) { Put<int32>(I - 1); Put(0.5f); }
            else if (Types[I] == 1) { Put<int32>(0); Vec(0, 0.1f, 0); }
        }
        Put<int32>(0); Put<int32>(0); Put<int32>(0); Put<int32>(0);
    }
};

bool CheckV2Assets(FAutomationTestBase& Test, USkeletalMesh* Mesh)
{
    if (!Test.TestNotNull(TEXT("V2 skeletal mesh"), Mesh)) return false;
    Test.TestNull(TEXT("QDEF uses native linear skinning without a default deformer"), Mesh->GetDefaultMeshDeformer());
    const UMMDPmxExpressionData* Expressions = Cast<UMMDPmxExpressionData>(
        Mesh->GetSkeleton()->GetAssetUserDataOfClass(UMMDPmxExpressionData::StaticClass()));
    if (!Test.TestNotNull(TEXT("Skeleton owns expression definitions"), Expressions)) return false;
    Test.TestEqual(TEXT("All expressions retained including nonvertex and empty names"), Expressions->Expressions.Num(), 7);
    Test.TestNull(TEXT("QDEF-only fixture owns no native SDEF recipe"),
        Cast<UMMDPmxSdefRuntimeData>(
            Mesh->GetAssetUserDataOfClass(
                UMMDPmxSdefRuntimeData::StaticClass())));
    Test.TestTrue(TEXT("Native MorphTargets persist on the SkeletalMesh"),
        !Mesh->GetMorphTargets().IsEmpty());
    TSet<FName> Curves;
    TSet<FName> VertexCurves;
    for (const FMMDExpression& E : Expressions->Expressions)
    {
        Test.TestFalse(TEXT("Unique curve names"), Curves.Contains(E.Curve));
        Curves.Add(E.Curve);
        if (E.Type == static_cast<uint8>(MMD::EPmxMorphType::Vertex))
        {
            VertexCurves.Add(E.Curve);
        }
        Test.TestNotNull(TEXT("Skeleton exposes curve metadata"), Mesh->GetSkeleton()->GetCurveMetaData(E.Curve));
    }
    Test.TestEqual(TEXT("Fixture contains one vertex expression"), VertexCurves.Num(), 1);
    Test.TestTrue(TEXT("Bone expression converts translation to UE centimeters"),
        Expressions->Expressions[0].Bones[0].Translation.Size() > 2.9);
    const FString Base = TEXT("/Game/MMD2UnrealV2/Rig/");
    for (const TCHAR* Prefix : {TEXT("CR_"), TEXT("CRMMD_")})
    {
        const FString Name = FString(Prefix) + TEXT("SK_V2");
        UControlRigBlueprint* Rig = LoadObject<UControlRigBlueprint>(nullptr, *(Base + Name + TEXT(".") + Name));
        if (!Test.TestNotNull(TEXT("Generated Control Rig"), Rig)) return false;
        int32 Count = 0;
        for (const FRigElementKey& Key : Rig->GetHierarchy()->GetAllKeys(true, ERigElementType::Control))
            if (Key.Name.ToString().StartsWith(TEXT("CTRL_Face_"))) ++Count;
        Test.TestEqual(TEXT("Only PMX vertex expressions have sliders"), Count, VertexCurves.Num());
        for (const TCHAR* Group : {TEXT("Brow"), TEXT("Eyes"), TEXT("Mouth"), TEXT("Other"), TEXT("Unclassified")})
            Test.TestTrue(TEXT("PMX panel group exists"), Rig->GetHierarchy()->Contains(FRigElementKey(
                FName(*(FString(TEXT("CTRL_FaceGroup_")) + Group)), ERigElementType::Control)));
        for (const FMMDExpression& E : Expressions->Expressions)
        {
            const bool bRigHasCurve = Rig->GetHierarchy()->Contains(
                FRigElementKey(E.Curve, ERigElementType::Curve));
            const bool bShouldHaveCurve = E.Type == static_cast<uint8>(MMD::EPmxMorphType::Vertex);
            Test.TestEqual(TEXT("Control Rig only contains vertex expression curves"), bRigHasCurve, bShouldHaveCurve);
        }
    }
    UAnimBlueprint* Post = LoadObject<UAnimBlueprint>(nullptr, *(Base + TEXT("ABP_Post_SK_V2.ABP_Post_SK_V2")));
    if (!Test.TestNotNull(TEXT("Post process graph"), Post)) return false;
    bool bBound = false;
    int32 ArmCorrectionNodes = 0;
    int32 SdefDriverNodes = 0;
    TArray<UEdGraph*> Graphs; Post->GetAllGraphs(Graphs);
    for (UEdGraph* Graph : Graphs)
    {
        if (!Graph) continue;
        for (UEdGraphNode* Node : Graph->Nodes)
        {
            if (const UMMDPmxConstraintAnimGraphNode* Constraint =
                Cast<UMMDPmxConstraintAnimGraphNode>(Node))
            {
                bBound |= Constraint->Node.Expressions == Expressions;
            }
            ArmCorrectionNodes +=
                Cast<UMMDArmAntiClippingAnimGraphNode>(Node) ? 1 : 0;
            SdefDriverNodes +=
                Cast<UMMDSdefCorrectiveAnimGraphNode>(Node) ? 1 : 0;
        }
    }
    Test.TestTrue(TEXT("Post process applies skeleton expressions"), bBound);
    Test.TestEqual(TEXT("Post process keeps exactly one Arm Constraint Correction node"),
        ArmCorrectionNodes, 1);
    Test.TestEqual(TEXT("Post process keeps exactly one Native SDEF driver"),
        SdefDriverNodes, 1);
    return true;
}

FName FindImportedBoneBySemantic(const UMMDPmxImportData& ImportData,
    EMMDBoneSemantic Semantic, EMMDSide Side, EMMDBoneRole Role)
{
    for (const FMMDImportedBone& Bone : ImportData.Bones)
    {
        const FMMDBoneSemanticInfo& Info = Bone.SemanticMapping.Semantic;
        if (Info.Semantic == Semantic && Info.Side == Side && Info.Role == Role)
        {
            return Bone.AssetName;
        }
    }
    return NAME_None;
}

bool IsFiniteTransform(const FTransform& Transform)
{
    return !Transform.GetTranslation().ContainsNaN() &&
        !Transform.GetRotation().ContainsNaN() &&
        !Transform.GetScale3D().ContainsNaN();
}

void ApplyPostProcessIsolationFromCommandLine(UAnimInstance* PostInstance)
{
    if (!PostInstance) return;
    const bool bDisableKawaii = FParse::Param(FCommandLine::Get(), TEXT("MMDDisablePostKawaii"));
    const bool bDisableGrants = FParse::Param(FCommandLine::Get(), TEXT("MMDDisablePostGrants"));
    const bool bDisableIk = FParse::Param(FCommandLine::Get(), TEXT("MMDDisablePostIK"));
    const bool bDisableExpressions = FParse::Param(FCommandLine::Get(), TEXT("MMDDisablePostExpressions"));
    for (TFieldIterator<FStructProperty> It(PostInstance->GetClass(), EFieldIterationFlags::IncludeSuper); It; ++It)
    {
        FStructProperty* Property = *It;
        if (Property->Struct == FAnimNode_MMDPmxConstraint::StaticStruct())
        {
            FAnimNode_MMDPmxConstraint* Node = Property->ContainerPtrToValuePtr<FAnimNode_MMDPmxConstraint>(PostInstance);
            if (bDisableGrants)
            {
                for (FMMDPmxGrantEntry& Grant : Node->Grants)
                {
                    Grant.bGrantRotation = false;
                    Grant.bGrantTranslation = false;
                }
            }
            if (bDisableIk)
            {
                Node->IKAlpha.Init(0.0f, Node->IKChains.Num());
            }
            if (bDisableExpressions)
            {
                Node->Expressions = nullptr;
            }
        }
        else if (Property->Struct == FAnimNode_KawaiiPhysics::StaticStruct())
        {
            FAnimNode_KawaiiPhysics* Node = Property->ContainerPtrToValuePtr<FAnimNode_KawaiiPhysics>(PostInstance);
            if (bDisableKawaii)
            {
                Node->Alpha = 0.0f;
            }
        }
    }
}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMMDV2ImportTest, "MMD2Unreal.V2.Import",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FMMDV2ImportTest::RunTest(const FString&)
{
    FPmxFixture Fixture; Fixture.Write();
    const FString File = FPaths::ProjectSavedDir() / TEXT("MMD_V2_fixture.pmx");
    if (!TestTrue(TEXT("Write fixture"), FFileHelper::SaveArrayToFile(Fixture.Bytes, *File))) return false;
    UMMDPmxImportOptions* Options = NewObject<UMMDPmxImportOptions>();
    Options->bImportTextures = false; Options->bCreateMaterials = false; Options->bEnablePhysics = false;
    Options->bCreateIKAsset = true; Options->bCreateRigBinding = true;
    FText Error; TArray<FString> Warnings;
    USkeletalMesh* Mesh = FMMDPmxAssetImporter::Import(File, CreatePackage(TEXT("/Game/MMD2UnrealV2/SK_V2")),
        TEXT("SK_V2"), RF_Public | RF_Standalone, *Options, Error, Warnings);
    if (!CheckV2Assets(*this, Mesh)) { AddError(Error.ToString()); return false; }
    for (TObjectIterator<UPackage> It; It; ++It)
    {
        if (!It->GetName().StartsWith(TEXT("/Game/MMD2UnrealV2/"))) continue;
        const FString Filename = FPackageName::LongPackageNameToFilename(It->GetName(), FPackageName::GetAssetPackageExtension());
        FSavePackageArgs Args; Args.TopLevelFlags = RF_Public | RF_Standalone; Args.SaveFlags = SAVE_NoError;
        TestTrue(TEXT("Save generated V2 package"), UPackage::SavePackage(*It, nullptr, *Filename, Args));
    }
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FMMDNativeSdefImportArchitectureTest,
    "MMD2Unreal.V3.Sdef.NativeImportNoDeformer",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FMMDNativeSdefImportArchitectureTest::RunTest(const FString&)
{
    FPmxFixture Fixture;
    Fixture.Write(false, true);
    const FString File =
        FPaths::ProjectSavedDir() / TEXT("MMD_V3_native_sdef_fixture.pmx");
    if (!TestTrue(TEXT("Write pure native-SDEF fixture"),
        FFileHelper::SaveArrayToFile(Fixture.Bytes, *File)))
    {
        return false;
    }

    UMMDPmxImportOptions* Options = NewObject<UMMDPmxImportOptions>();
    Options->bImportTextures = false;
    Options->bCreateMaterials = false;
    Options->bEnablePhysics = false;
    Options->bCreateIKAsset = false;
    Options->bCreateRigBinding = false;
    Options->bEnableArmAntiClipping = false;

    FText Error;
    TArray<FString> Warnings;
    USkeletalMesh* Mesh = FMMDPmxAssetImporter::Import(
        File,
        CreatePackage(TEXT("/Game/MMD2UnrealV3NativeSdef/SK_NativeSdef")),
        TEXT("SK_NativeSdef"),
        RF_Public | RF_Standalone,
        *Options,
        Error,
        Warnings);
    if (!TestNotNull(TEXT("Pure SDEF import succeeds through native recipe"), Mesh))
    {
        AddError(Error.ToString());
        return false;
    }

    TestNull(TEXT("Pure SDEF import has no default mesh deformer"),
        Mesh->GetDefaultMeshDeformer());

    const UMMDPmxSdefRuntimeData* RuntimeData =
        Cast<UMMDPmxSdefRuntimeData>(
            Mesh->GetAssetUserDataOfClass(
                UMMDPmxSdefRuntimeData::StaticClass()));
    if (!TestNotNull(TEXT("Pure SDEF import owns native runtime recipe"), RuntimeData))
    {
        return false;
    }
    TestTrue(TEXT("Native SDEF runtime recipe is enabled"),
        RuntimeData->IsCompatible());
    TestTrue(TEXT("Native SDEF recipe owns corrective Morph data"),
        !RuntimeData->OwnedMorphs.IsEmpty());

    UClass* PostClass = Mesh->GetPostProcessAnimBlueprint().Get();
    UAnimBlueprint* Post = PostClass
        ? Cast<UAnimBlueprint>(PostClass->ClassGeneratedBy)
        : nullptr;
    if (!TestNotNull(TEXT("Pure SDEF import binds generated Post Process"), Post))
    {
        return false;
    }

    int32 SdefNodeCount = 0;
    int32 ArmNodeCount = 0;
    TArray<UEdGraph*> Graphs;
    Post->GetAllGraphs(Graphs);
    for (UEdGraph* Graph : Graphs)
    {
        if (!Graph || Graph->GetFName() != TEXT("AnimGraph"))
        {
            continue;
        }
        for (UEdGraphNode* Node : Graph->Nodes)
        {
            SdefNodeCount += Cast<UMMDSdefCorrectiveAnimGraphNode>(Node) ? 1 : 0;
            ArmNodeCount += Cast<UMMDArmAntiClippingAnimGraphNode>(Node) ? 1 : 0;
        }
    }
    TestEqual(TEXT("Generated Post owns exactly one Native SDEF driver"),
        SdefNodeCount, 1);
    TestEqual(TEXT("Generated Post keeps exactly one Arm Constraint Correction node"),
        ArmNodeCount, 1);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FMMDMixedSdefQdefImportTest,
    "MMD2Unreal.V3.Sdef.MixedQdefNativeImport",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FMMDMixedSdefQdefImportTest::RunTest(const FString&)
{
    FPmxFixture Fixture;
    Fixture.Write(false, false, true, true);
    const FString File =
        FPaths::ProjectSavedDir() / TEXT("MMD_V3_mixed_sdef_qdef_fixture.pmx");
    if (!TestTrue(TEXT("Write mixed SDEF/QDEF fixture"),
        FFileHelper::SaveArrayToFile(Fixture.Bytes, *File)))
    {
        return false;
    }

    UMMDPmxImportOptions* Options = NewObject<UMMDPmxImportOptions>();
    Options->bImportTextures = false;
    Options->bCreateMaterials = false;
    Options->bEnablePhysics = false;
    Options->bCreateIKAsset = false;
    Options->bCreateRigBinding = false;

    FText Error;
    TArray<FString> Warnings;
    USkeletalMesh* Mesh = FMMDPmxAssetImporter::Import(
        File,
        CreatePackage(TEXT("/Game/MMD2UnrealV3MixedBoundary/SK_Mixed")),
        TEXT("SK_Mixed"),
        RF_Public | RF_Standalone,
        *Options,
        Error,
        Warnings);
    if (!TestNotNull(TEXT("Mixed SDEF/QDEF import succeeds"), Mesh))
    {
        AddError(Error.ToString());
        return false;
    }
    TestNull(TEXT("Mixed mesh uses native skinning without a default deformer"), Mesh->GetDefaultMeshDeformer());
    const UMMDPmxSdefRuntimeData* Recipe = Cast<UMMDPmxSdefRuntimeData>(
        Mesh->GetAssetUserDataOfClass(UMMDPmxSdefRuntimeData::StaticClass()));
    TestTrue(TEXT("Mixed mesh keeps an enabled native SDEF recipe"), Recipe && Recipe->IsCompatible());
    const UMMDPmxImportData* Metadata = Cast<UMMDPmxImportData>(Mesh->GetAssetImportData());
    if (!TestNotNull(TEXT("Mixed mesh retains source metadata"), Metadata)) return false;
    TestEqual(TEXT("QDEF source records remain available"), Metadata->QdefMetadata.Num(), 2);
    bool bFoundFourInfluences = false;
    for (const FSkelMeshSection& Section : Mesh->GetImportedModel()->LODModels[0].Sections)
    {
        for (const FSoftSkinVertex& Vertex : Section.SoftVertices)
        {
            int32 Count = 0;
            int32 Sum = 0;
            for (int32 Slot = 0; Slot < 4; ++Slot)
            {
                Count += Vertex.InfluenceWeights[Slot] > 0 ? 1 : 0;
                Sum += Vertex.InfluenceWeights[Slot];
            }
            if (Count == 4)
            {
                bFoundFourInfluences = true;
                TestEqual(TEXT("BDEF4 native weights sum to 65535"), Sum, 65535);
            }
        }
    }
    TestTrue(TEXT("QDEF keeps all four nonzero native bone influences"), bFoundFourInfluences);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMMDV2ReimportTest, "MMD2Unreal.V2.Reimport",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FMMDV2ReimportTest::RunTest(const FString&)
{
    const FString File = FPaths::ProjectSavedDir() / TEXT("MMD_V2_reimport.pmx");
    FPmxFixture Original; Original.Write();
    if (!FFileHelper::SaveArrayToFile(Original.Bytes, *File)) return false;
    UMMDPmxImportOptions* Options = NewObject<UMMDPmxImportOptions>();
    Options->bImportTextures = false; Options->bCreateMaterials = false; Options->bEnablePhysics = false;
    FText Error; TArray<FString> Warnings;
    USkeletalMesh* Mesh = FMMDPmxAssetImporter::Import(File, CreatePackage(TEXT("/Game/MMD2UnrealV2Reimport/SK_Reimport")),
        TEXT("SK_Reimport"), RF_Public | RF_Standalone, *Options, Error, Warnings);
    if (!TestNotNull(TEXT("Initial reimport fixture"), Mesh)) return false;
    USkeleton* OriginalSkeleton = Mesh->GetSkeleton();
    const int32 OriginalBones = Mesh->GetRefSkeleton().GetNum();
    // Reimport compiles generated blueprints and can collect transient test objects.
    TStrongObjectPtr<UAnimSequence> ReferencingAnimation(NewObject<UAnimSequence>());
    ReferencingAnimation->SetSkeleton(OriginalSkeleton);
    FPmxFixture Updated; Updated.Write(true);
    if (!FFileHelper::SaveArrayToFile(Updated.Bytes, *File)) return false;
    TStrongObjectPtr<UMMDPmxFactory> Factory(NewObject<UMMDPmxFactory>());
    TestEqual(TEXT("Explicit reimport succeeds despite existing destination"), Factory->Reimport(Mesh), EReimportResult::Succeeded);
    USkeletalMesh* Reloaded = LoadObject<USkeletalMesh>(nullptr, TEXT("/Game/MMD2UnrealV2Reimport/SK_Reimport.SK_Reimport"));
    TestEqual(TEXT("External mesh reference remains stable"), Reloaded, Mesh);
    TestEqual(TEXT("Existing animation still references current skeleton"), ReferencingAnimation->GetSkeleton(), Mesh->GetSkeleton());
    TestEqual(TEXT("Reimport adds new bone"), Mesh->GetRefSkeleton().GetNum(), OriginalBones + 1);
    TestEqual(TEXT("Reimport adds new material slot"), Mesh->GetMaterials().Num(), 2);
    const UMMDPmxExpressionData* Expressions = Cast<UMMDPmxExpressionData>(Mesh->GetSkeleton()->GetAssetUserDataOfClass(UMMDPmxExpressionData::StaticClass()));
    if (TestNotNull(TEXT("Reimport expressions"), Expressions)) TestEqual(TEXT("Reimport adds expression"), Expressions->Expressions.Num(), 8);
    TestNull(TEXT("Reimport QDEF uses native skinning without a default deformer"), Mesh->GetDefaultMeshDeformer());
    const UMMDPmxImportData* ReimportMetadata = Cast<UMMDPmxImportData>(Mesh->GetAssetImportData());
    if (TestNotNull(TEXT("Reimport source metadata"), ReimportMetadata))
    {
        TestEqual(TEXT("Reimport retains all three QDEF source records"), ReimportMetadata->QdefMetadata.Num(), 3);
    }
    bool bHasUpdatedPosition = false;
    for (const FSkelMeshSection& Section : Mesh->GetImportedModel()->LODModels[0].Sections)
    {
        bHasUpdatedPosition |= Section.SoftVertices.ContainsByPredicate([](const FSoftSkinVertex& V)
            { return FMath::IsNearlyEqual(V.Position.Size(), 2.0f, KINDA_SMALL_NUMBER); });
    }
    TestTrue(TEXT("Reimport updates native mesh vertex positions"), bHasUpdatedPosition);

    UClass* ReimportPostClass = Mesh->GetPostProcessAnimBlueprint().Get();
    UAnimBlueprint* ReimportPost = ReimportPostClass
        ? Cast<UAnimBlueprint>(ReimportPostClass->ClassGeneratedBy)
        : nullptr;
    if (!TestNotNull(TEXT("Reimport keeps generated Post Process bound"), ReimportPost))
    {
        return false;
    }
    int32 ReimportArmNodes = 0;
    int32 ReimportSdefNodes = 0;
    TArray<UEdGraph*> ReimportGraphs;
    ReimportPost->GetAllGraphs(ReimportGraphs);
    for (UEdGraph* Graph : ReimportGraphs)
    {
        if (!Graph || Graph->GetFName() != TEXT("AnimGraph"))
        {
            continue;
        }
        for (UEdGraphNode* Node : Graph->Nodes)
        {
            ReimportArmNodes +=
                Cast<UMMDArmAntiClippingAnimGraphNode>(Node) ? 1 : 0;
            ReimportSdefNodes +=
                Cast<UMMDSdefCorrectiveAnimGraphNode>(Node) ? 1 : 0;
        }
    }
    TestEqual(TEXT("Reimport restores exactly one Arm Constraint Correction node"),
        ReimportArmNodes, 1);
    TestEqual(TEXT("Reimport keeps exactly one Native SDEF driver"),
        ReimportSdefNodes, 1);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMMDV2ReloadTest, "MMD2Unreal.V2.Reload",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FMMDV2ReloadTest::RunTest(const FString&)
{
    return CheckV2Assets(*this, LoadObject<USkeletalMesh>(nullptr, TEXT("/Game/MMD2UnrealV2/SK_V2.SK_V2")));
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMMDV2BonePlaybackTest, "MMD2Unreal.V2.Playback",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FMMDV2BonePlaybackTest::RunTest(const FString&)
{
    USkeletalMesh* Mesh = LoadObject<USkeletalMesh>(nullptr, TEXT("/Game/MMD2UnrealV2/SK_V2.SK_V2"));
    if (!TestNotNull(TEXT("Imported fixture"), Mesh)) return false;
    const UMMDPmxExpressionData* Data = Cast<UMMDPmxExpressionData>(Mesh->GetSkeleton()->GetAssetUserDataOfClass(UMMDPmxExpressionData::StaticClass()));
    if (!Data) return false;
    UAnimSequence* Sequence = NewObject<UAnimSequence>();
    Sequence->SetSkeleton(Mesh->GetSkeleton());
    IAnimationDataController& Controller = Sequence->GetController();
    Controller.InitializeModel();
    Controller.SetFrameRate(FFrameRate(30, 1), false);
    Controller.SetNumberOfFrames(1, false);
    const FAnimationCurveIdentifier Curve(Data->Expressions[2].Curve, ERawCurveTrackTypes::RCT_Float);
    Controller.AddCurve(Curve, AACF_Editable, false);
    Controller.SetCurveKeys(Curve, {FRichCurveKey(0, 0.8f)}, false);
    Controller.NotifyPopulated();
    USkeletalMeshComponent* Component = NewObject<USkeletalMeshComponent>(GetTransientPackage());
    Component->SetSkeletalMesh(Mesh);
    Component->SetAnimationMode(EAnimationMode::AnimationSingleNode);
    Component->RegisterComponentWithWorld(GEditor->GetEditorWorldContext().World());
    Component->SetAnimation(Sequence);
    Component->TickAnimation(0, false);
    Component->RefreshBoneTransforms();
    const FMMDExpressionBoneOffset& Offset = Data->Expressions[0].Bones[0];
    const int32 Head = Mesh->GetRefSkeleton().FindBoneIndex(Offset.Bone);
    const FTransform Actual = Component->GetBoneTransform(Head, FTransform::Identity);
    const FVector Expected = Mesh->GetRefSkeleton().GetRefBonePose()[Head].GetTranslation() + Offset.Translation * 0.2;
    TestTrue(TEXT("Nested group curve drives bone translation through post process"), Actual.GetTranslation().Equals(Expected, 0.001));
    TestTrue(TEXT("Bone expression rotation reaches evaluated pose"),
        Actual.GetRotation().Equals(FQuat::Slerp(FQuat::Identity, Offset.Rotation, 0.2), 0.001));
    Component->TickAnimation(0, false); Component->RefreshBoneTransforms();
    TestTrue(TEXT("Repeated evaluation does not accumulate expression offsets"),
        Component->GetBoneTransform(Head, FTransform::Identity).Equals(Actual, 0.001));
    Component->DestroyComponent();
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMMDV2MannequinTest, "MMD2Unreal.V2.Mannequin",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FMMDV2MannequinTest::RunTest(const FString&)
{
    FString File;
    if (!FParse::Value(FCommandLine::Get(), TEXT("MMDV2SamplePmx="), File))
    { AddWarning(TEXT("Mannequin validation requires -MMDV2SamplePmx and template content")); return true; }
    FString FixtureRoot = TEXT("/Game/MMD2UnrealV2");
    FString FixtureName = TEXT("SK_Retarget");
    FParse::Value(FCommandLine::Get(), TEXT("MMDV2FixtureRoot="), FixtureRoot);
    FParse::Value(FCommandLine::Get(), TEXT("MMDV2FixtureName="), FixtureName);
    FixtureRoot.RemoveFromEnd(TEXT("/"));
    USkeletalMesh* Manny = LoadObject<USkeletalMesh>(nullptr, TEXT("/Game/Characters/Mannequins/Meshes/SKM_Manny_Simple.SKM_Manny_Simple"));
    if (!TestNotNull(TEXT("UE default mannequin"), Manny)) return false;

    UMMDPmxImportOptions* Options = NewObject<UMMDPmxImportOptions>();
    const bool bVisualFixture = FParse::Param(FCommandLine::Get(), TEXT("MMDV2VisualFixture"));
    Options->bImportTextures = bVisualFixture; Options->bCreateMaterials = bVisualFixture;
    Options->bEnablePhysics = FParse::Param(FCommandLine::Get(), TEXT("MMDV2EnablePhysics"));
    Options->bCreateRigBinding = false; Options->bCreateIKAsset = true; Options->bImportMorphTargets = false;
    FText Error; TArray<FString> Warnings;
    const FString MeshPackage = FixtureRoot / FixtureName;
    USkeletalMesh* Mesh = FMMDPmxAssetImporter::Import(File, CreatePackage(*MeshPackage),
        FName(*FixtureName), RF_Public | RF_Standalone, *Options, Error, Warnings);
    if (!TestNotNull(TEXT("PMX retarget fixture"), Mesh)) return false;

    const FString RigBase = FixtureRoot / TEXT("Rig/");
    const FString RigName = TEXT("IKR_") + FixtureName;
    const FString RetargeterName = TEXT("RTG_") + FixtureName;
    UIKRigDefinition* PmxRig = LoadObject<UIKRigDefinition>(nullptr,
        *(RigBase + RigName + TEXT(".") + RigName));
    UIKRetargeter* Retargeter = LoadObject<UIKRetargeter>(nullptr,
        *(RigBase + RetargeterName + TEXT(".") + RetargeterName));
    if (!TestNotNull(TEXT("Import directly creates PMX IK Rig"), PmxRig) ||
        !TestNotNull(TEXT("Import directly creates Manny-to-PMX IK Retargeter"), Retargeter))
    {
        return false;
    }

    // UE5.8 stores RootMotionBone independently from retarget chains. A
    // zero-length Root chain triggers chain normalization warnings and can
    // invalidate the retarget pose, so generated PMX IKR intentionally omits it.
    TestNull(TEXT("PMX IKR omits zero-length Root retarget chain"),
        PmxRig->GetRetargetChainByName(TEXT("Root")));
    for (const TCHAR* Chain : {
        TEXT("Spine"), TEXT("Head"),
        TEXT("LeftArm"), TEXT("RightArm"), TEXT("LeftLeg"), TEXT("RightLeg")})
    {
        TestNotNull(TEXT("Standard PMX chain exists"), PmxRig->GetRetargetChainByName(FName(Chain)));
    }
    TestNotNull(TEXT("Left toe uses independent chain naming"), PmxRig->GetRetargetChainByName(TEXT("LeftToe")));
    TestNotNull(TEXT("Right toe uses independent chain naming"), PmxRig->GetRetargetChainByName(TEXT("RightToe")));
    TestNull(TEXT("Legacy LeftFoot toe alias is absent"), PmxRig->GetRetargetChainByName(TEXT("LeftFoot")));
    TestNull(TEXT("Legacy RightFoot toe alias is absent"), PmxRig->GetRetargetChainByName(TEXT("RightFoot")));

    UIKRetargeterController* Controller = UIKRetargeterController::GetController(Retargeter);
    if (!TestNotNull(TEXT("Generated RTG controller"), Controller)) return false;
    TestNotNull(TEXT("Generated RTG has Manny source rig"),
        Controller->GetIKRigWriteable(ERetargetSourceOrTarget::Source));
    TestEqual(TEXT("Generated RTG targets imported PMX rig"),
        Controller->GetIKRigWriteable(ERetargetSourceOrTarget::Target), PmxRig);
    TestEqual(TEXT("Generated RTG target preview is imported PMX"),
        Controller->GetPreviewMesh(ERetargetSourceOrTarget::Target), Mesh);
    TestTrue(TEXT("UE5.8 default retarget operation stack is populated"), Controller->GetNumRetargetOps() > 0);
    TestEqual(TEXT("Legacy MMD IK bridge is absent"),
        Controller->GetIndexOfOpByName(TEXT("MMD IK Bridge")), INDEX_NONE);
    TestEqual(TEXT("Legacy MMD pole alignment op is absent"),
        Controller->GetIndexOfOpByName(TEXT("MMD Leg Pole Alignment")), INDEX_NONE);

    const UMMDPmxImportData* ImportData = Cast<UMMDPmxImportData>(Mesh->GetAssetImportData());
    if (!TestNotNull(TEXT("Generated RTG has PMX import metadata"), ImportData)) return false;
    TMap<FName, FName> ExpectedIkChains;
    TMap<FName, FName> ExpectedIkAnchorChains;
    TMap<FName, FName> ExpectedIkEffectors;
    for (const FMMDImportedBone& Bone : ImportData->Bones)
    {
        const FMMDBoneSemanticInfo& Info = Bone.SemanticMapping.Semantic;
        if (Info.Role != EMMDBoneRole::IK ||
            (Info.Semantic != EMMDBoneSemantic::Foot && Info.Semantic != EMMDBoneSemantic::Toe) ||
            (Info.Side != EMMDSide::Left && Info.Side != EMMDSide::Right) ||
            !EnumHasAnyFlags(static_cast<MMD::EPmxBoneFlags>(Bone.BoneFlags), MMD::EPmxBoneFlags::IK)) continue;
        if (!TestTrue(TEXT("Generated authoring target has a valid PMX constraint target"),
            ImportData->Bones.IsValidIndex(Bone.IkTargetIndex))) return false;
        const FString Side = Info.Side == EMMDSide::Left ? TEXT("Left") : TEXT("Right");
        ExpectedIkChains.Add(Bone.AssetName,
            FName(*(Side + (Info.Semantic == EMMDBoneSemantic::Foot ? TEXT("Leg") : TEXT("Toe")))));
        ExpectedIkAnchorChains.Add(Bone.AssetName, FName(*(Side + TEXT("Leg"))));
        ExpectedIkEffectors.Add(
            Bone.AssetName, ImportData->Bones[Bone.IkTargetIndex].AssetName);
    }

    const int32 AuthoringIkIndex =
        Controller->GetIndexOfOpByName(TEXT("MMD Authoring IK Targets"));
    TestEqual(TEXT("Legacy target-to-controller Post IK pin op is absent"),
        Controller->GetIndexOfOpByName(TEXT("MMD Post IK Targets")), INDEX_NONE);
    if (!ExpectedIkChains.IsEmpty())
    {
        TestEqual(TEXT("MMD authoring IK targets is the final retarget operation"),
            AuthoringIkIndex, Controller->GetNumRetargetOps() - 1);
        const FIKRetargetOpBase* AuthoringBase = AuthoringIkIndex != INDEX_NONE
            ? Controller->GetRetargetOpByIndex(AuthoringIkIndex) : nullptr;
        if (TestNotNull(TEXT("MMD authoring IK target op exists"), AuthoringBase) &&
            TestTrue(TEXT("MMD authoring IK targets use the dedicated source-driven op"),
                AuthoringBase->GetType() == FMMDPmxAuthoringIkTargetsOp::StaticStruct()))
        {
            const auto* AuthoringOp =
                static_cast<const FMMDPmxAuthoringIkTargetsOp*>(AuthoringBase);
            TestEqual(TEXT("Authoring IK binding count matches actual foot/toe PMX constraints"),
                AuthoringOp->Settings.Targets.Num(), ExpectedIkChains.Num());

            TMap<FName, FMMDPmxAuthoringIkTargetBinding> ActualBindings;
            for (const FMMDPmxAuthoringIkTargetBinding& Binding : AuthoringOp->Settings.Targets)
            {
                ActualBindings.Add(Binding.TargetController, Binding);
            }

            for (const TPair<FName, FName>& Pair : ExpectedIkChains)
            {
                const FMMDPmxAuthoringIkTargetBinding* Binding =
                    ActualBindings.Find(Pair.Key);
                if (!TestNotNull(*FString::Printf(
                        TEXT("Controller %s has an authoring IK binding"), *Pair.Key.ToString()), Binding))
                {
                    return false;
                }

                const FName AnchorChainName = ExpectedIkAnchorChains.FindRef(Pair.Key);
                TestEqual(*FString::Printf(
                    TEXT("Controller %s stores only its semantic target chain"), *Pair.Key.ToString()),
                    Binding->TargetChainName, Pair.Value);
                TestEqual(*FString::Printf(
                    TEXT("Controller %s stores only its target-side anchor chain"), *Pair.Key.ToString()),
                    Binding->AnchorTargetChainName, AnchorChainName);
                TestEqual(*FString::Printf(
                    TEXT("Controller %s uses the actual PMX IK effector"), *Pair.Key.ToString()),
                    Binding->TargetEffector, ExpectedIkEffectors.FindRef(Pair.Key));
            }

            // Source bone names are deliberately not serialized in the custom op.
            // They are resolved at processor initialization from the current FK
            // Chains mapping, so replacing the source IKR does not leave stale
            // Manny thigh/foot/ball names in the operation settings.
            const FProperty* SourceStartProperty =
                FMMDPmxAuthoringIkTargetBinding::StaticStruct()->FindPropertyByName(
                    TEXT("SourceChainStart"));
            const FProperty* SourceEffectorProperty =
                FMMDPmxAuthoringIkTargetBinding::StaticStruct()->FindPropertyByName(
                    TEXT("SourceEffector"));
            const FProperty* TargetStartProperty =
                FMMDPmxAuthoringIkTargetBinding::StaticStruct()->FindPropertyByName(
                    TEXT("TargetChainStart"));
            TestNull(TEXT("Authoring IK binding does not serialize source chain start"), SourceStartProperty);
            TestNull(TEXT("Authoring IK binding does not serialize source effector"), SourceEffectorProperty);
            TestNull(TEXT("Authoring IK binding does not serialize target chain start"), TargetStartProperty);
        }
    }
    else
    {
        TestEqual(TEXT("Models without actual foot/toe PMX IK do not receive the authoring IK op"),
            AuthoringIkIndex, INDEX_NONE);
    }

    for (const TCHAR* Chain : {
        TEXT("Spine"), TEXT("Head"), TEXT("LeftArm"), TEXT("RightArm"),
        TEXT("LeftLeg"), TEXT("RightLeg")})
    {
        TestEqual(TEXT("Generated RTG maps core chains exactly"),
            Controller->GetSourceChain(FName(Chain)), FName(Chain));
    }

    const FName DefaultPose = UIKRetargeter::GetDefaultPoseName();
    TestEqual(TEXT("Generated RTG uses default source pose"),
        Controller->GetCurrentRetargetPoseName(ERetargetSourceOrTarget::Source), DefaultPose);
    TestEqual(TEXT("Generated RTG uses default target pose"),
        Controller->GetCurrentRetargetPoseName(ERetargetSourceOrTarget::Target), DefaultPose);

    // The same builder is used by reimport. Deliberately corrupt the generated
    // operation stack and verify a rebuild restores it without replacing the asset.
    Controller->RemoveAllOps();
    TestEqual(TEXT("Test mutation clears generated RTG operations"), Controller->GetNumRetargetOps(), 0);
    UIKRetargeter* StableRetargeter = Retargeter;
    TestTrue(TEXT("Retarget asset rebuild restores generated state"),
        MMDPmxIKRigFixup::RebuildGeneratedRetargetAssets(*Mesh, Warnings));
    Retargeter = LoadObject<UIKRetargeter>(nullptr,
        *(RigBase + RetargeterName + TEXT(".") + RetargeterName));
    TestEqual(TEXT("Retarget rebuild preserves asset identity"), Retargeter, StableRetargeter);
    Controller = UIKRetargeterController::GetController(Retargeter);
    TestTrue(TEXT("Retarget rebuild restores default operations"),
        Controller && Controller->GetNumRetargetOps() > 0);
    if (!ExpectedIkChains.IsEmpty() && Controller)
    {
        TestEqual(TEXT("Retarget rebuild restores source-driven authoring IK targets as the last operation"),
            Controller->GetIndexOfOpByName(TEXT("MMD Authoring IK Targets")),
            Controller->GetNumRetargetOps() - 1);
        TestEqual(TEXT("Retarget rebuild does not restore legacy Post IK pinning"),
            Controller->GetIndexOfOpByName(TEXT("MMD Post IK Targets")), INDEX_NONE);
    }
    if (!HasAnyErrors() && FParse::Param(FCommandLine::Get(), TEXT("MMDV2SaveFixture")))
    {
        for (TObjectIterator<UPackage> It; It; ++It)
        {
            if (!It->GetName().StartsWith(FixtureRoot + TEXT("/"))) continue;
            const FString Filename = FPackageName::LongPackageNameToFilename(
                It->GetName(), FPackageName::GetAssetPackageExtension());
            FSavePackageArgs Args;
            Args.TopLevelFlags = RF_Public | RF_Standalone;
            Args.SaveFlags = SAVE_NoError;
            TestTrue(TEXT("Save PMX retarget fixture package"),
                UPackage::SavePackage(*It, nullptr, *Filename, Args));
        }
    }
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMMDDefaultRetargetPlaybackTest, "MMD2Unreal.V2.DefaultRetargetPlayback",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FMMDDefaultRetargetPlaybackTest::RunTest(const FString&)
{
    FString MeshPath;
    if (!FParse::Value(FCommandLine::Get(), TEXT("MMDRetargetMesh="), MeshPath))
    { AddWarning(TEXT("Requires -MMDRetargetMesh=/Game/... and UE5 mannequin content")); return true; }

    USkeletalMesh* Mesh = LoadObject<USkeletalMesh>(nullptr, *MeshPath);
    if (!TestNotNull(TEXT("PMX retarget playback mesh"), Mesh)) return false;
    TArray<FString> Warnings;
    if (!TestTrue(TEXT("Rebuild generated retarget assets"),
        MMDPmxIKRigFixup::RebuildGeneratedRetargetAssets(*Mesh, Warnings)))
    {
        return false;
    }

    const FString BasePath = FPackageName::GetLongPackagePath(Mesh->GetOutermost()->GetName()) / TEXT("Rig");
    const FString RigName = TEXT("IKR_") + Mesh->GetName();
    const FString RetargeterName = TEXT("RTG_") + Mesh->GetName();
    UIKRigDefinition* PmxRig = LoadObject<UIKRigDefinition>(nullptr,
        *(BasePath / RigName + TEXT(".") + RigName));
    UIKRetargeter* Retargeter = LoadObject<UIKRetargeter>(nullptr,
        *(BasePath / RetargeterName + TEXT(".") + RetargeterName));
    if (!TestNotNull(TEXT("Playback PMX IKR"), PmxRig) ||
        !TestNotNull(TEXT("Playback generated RTG"), Retargeter))
    {
        return false;
    }

    UIKRetargeterController* Controller = UIKRetargeterController::GetController(Retargeter);
    if (!TestNotNull(TEXT("Playback RTG controller"), Controller)) return false;
    UIKRigDefinition* SourceRig = Controller->GetIKRigWriteable(ERetargetSourceOrTarget::Source);
    USkeletalMesh* SourceMesh = Controller->GetPreviewMesh(ERetargetSourceOrTarget::Source);
    if (!TestNotNull(TEXT("Playback source Manny IKR"), SourceRig) ||
        !TestNotNull(TEXT("Playback source Manny mesh"), SourceMesh))
    {
        return false;
    }
    TestEqual(TEXT("Playback RTG target rig is generated PMX rig"),
        Controller->GetIKRigWriteable(ERetargetSourceOrTarget::Target), PmxRig);
    TestEqual(TEXT("Playback RTG has no legacy bridge"),
        Controller->GetIndexOfOpByName(TEXT("MMD IK Bridge")), INDEX_NONE);

    FIKRetargetPelvisMotionOp* PelvisOp =
        Controller->GetFirstRetargetOpOfType<FIKRetargetPelvisMotionOp>();
    const int32 PelvisOpIndex = PelvisOp
        ? Controller->GetIndexOfRetargetOp(PelvisOp)
        : INDEX_NONE;
    UIKRetargetPelvisMotionController* PelvisController = PelvisOpIndex != INDEX_NONE
        ? Cast<UIKRetargetPelvisMotionController>(Controller->GetOpController(PelvisOpIndex))
        : nullptr;
    if (!TestNotNull(TEXT("Playback shared pelvis controller"), PelvisController))
    {
        return false;
    }

    // Simulate an RTG saved by the previous schema. Such an asset has the
    // target chain/effector/controller fields but no AnchorTargetChainName.
    // Runtime initialization must infer the anchor from the current FK mapping
    // instead of requiring the generated asset to be rebuilt first.
    const int32 LegacyAuthoringIndex =
        Controller->GetIndexOfOpByName(TEXT("MMD Authoring IK Targets"));
    FMMDPmxAuthoringIkTargetsOp* LegacyAuthoringOp =
        LegacyAuthoringIndex != INDEX_NONE
            ? static_cast<FMMDPmxAuthoringIkTargetsOp*>(
                Controller->GetRetargetOpByIndex(LegacyAuthoringIndex))
            : nullptr;
    if (!TestNotNull(TEXT("Playback authoring IK op exists before processor init"),
        LegacyAuthoringOp))
    {
        return false;
    }
    TArray<FName> SavedAuthoringAnchors;
    SavedAuthoringAnchors.Reserve(LegacyAuthoringOp->Settings.Targets.Num());
    for (FMMDPmxAuthoringIkTargetBinding& Binding : LegacyAuthoringOp->Settings.Targets)
    {
        SavedAuthoringAnchors.Add(Binding.AnchorTargetChainName);
        Binding.AnchorTargetChainName = NAME_None;
    }

    FIKRetargetProcessor Processor;
    FRetargetInitParameters Init;
    Init.SourceSkeletalMesh = SourceMesh;
    Init.TargetSkeletalMesh = Mesh;
    Init.RetargeterAsset = Retargeter;
    Processor.Initialize(Init);
    for (int32 Index = 0;
        Index < LegacyAuthoringOp->Settings.Targets.Num() &&
        SavedAuthoringAnchors.IsValidIndex(Index);
        ++Index)
    {
        LegacyAuthoringOp->Settings.Targets[Index].AnchorTargetChainName =
            SavedAuthoringAnchors[Index];
    }
    if (!TestTrue(TEXT("Generated retargeter initializes"), Processor.IsInitialized()))
    {
        return false;
    }

    const UMMDPmxImportData* ImportData = Cast<UMMDPmxImportData>(Mesh->GetAssetImportData());
    if (!TestNotNull(TEXT("Playback PMX import metadata"), ImportData)) return false;
    const FName LeftUpperLeg = FindImportedBoneBySemantic(
        *ImportData, EMMDBoneSemantic::UpperLeg, EMMDSide::Left, EMMDBoneRole::Deform);
    const FName LeftLowerLeg = FindImportedBoneBySemantic(
        *ImportData, EMMDBoneSemantic::LowerLeg, EMMDSide::Left, EMMDBoneRole::Deform);
    const FName LeftFoot = FindImportedBoneBySemantic(
        *ImportData, EMMDBoneSemantic::Foot, EMMDSide::Left, EMMDBoneRole::Deform);
    const FName Spine = FindImportedBoneBySemantic(
        *ImportData, EMMDBoneSemantic::Spine, EMMDSide::Center, EMMDBoneRole::Deform);
    const FReferenceSkeleton& TargetBones = Mesh->GetRefSkeleton();
    const int32 UpperLegIndex = TargetBones.FindBoneIndex(LeftUpperLeg);
    const int32 LowerLegIndex = TargetBones.FindBoneIndex(LeftLowerLeg);
    const int32 FootIndex = TargetBones.FindBoneIndex(LeftFoot);
    if (!TestTrue(TEXT("Playback PMX left leg semantics are complete"),
        UpperLegIndex != INDEX_NONE && LowerLegIndex != INDEX_NONE && FootIndex != INDEX_NONE))
    {
        return false;
    }

    const int32 SharedBodyRootIndex =
        TargetBones.FindBoneIndex(PelvisController->GetTargetPelvisBone());
    if (!TestTrue(TEXT("Playback shared body root exists"), SharedBodyRootIndex != INDEX_NONE))
    {
        return false;
    }

    TArray<int32> AuthoringIkControllerIndices;
    const FMMDPmxAuthoringIkTargetsOp* PlaybackAuthoringIk =
        static_cast<const FMMDPmxAuthoringIkTargetsOp*>(
            Processor.GetRetargetOpByName(TEXT("MMD Authoring IK Targets")));
    if (!TestNotNull(TEXT("Playback source-driven authoring IK operation"), PlaybackAuthoringIk))
    {
        return false;
    }
    for (const FMMDPmxAuthoringIkTargetBinding& Binding : PlaybackAuthoringIk->Settings.Targets)
    {
        const int32 ControllerIndex = TargetBones.FindBoneIndex(Binding.TargetController);
        if (!TestTrue(*FString::Printf(TEXT("Authoring IK controller %s exists"),
                *Binding.TargetController.ToString()), ControllerIndex != INDEX_NONE))
        {
            return false;
        }
        AuthoringIkControllerIndices.AddUnique(ControllerIndex);
    }
    if (!TestTrue(TEXT("Playback authoring IK contains foot/toe controllers"),
        !AuthoringIkControllerIndices.IsEmpty()))
    {
        return false;
    }

    // Check every connector from each anatomical branch to Center, not just
    // Center's immediate children (Center -> Groove -> waist may have one).
    TSet<int32> BodyBranchSet;
    for (const FName Descendant : {Spine, LeftUpperLeg,
        FindImportedBoneBySemantic(*ImportData, EMMDBoneSemantic::UpperLeg,
            EMMDSide::Right, EMMDBoneRole::Deform)})
    {
        int32 Current = TargetBones.FindBoneIndex(Descendant);
        const bool bFound = Current != INDEX_NONE;
        while (Current != INDEX_NONE && Current != SharedBodyRootIndex)
        {
            BodyBranchSet.Add(Current);
            Current = TargetBones.GetParentIndex(Current);
        }
        if (!TestTrue(TEXT("Anatomical body branch connects to the shared root"),
            bFound && Current == SharedBodyRootIndex)) return false;
    }
    const TArray<int32> BodyBranches = BodyBranchSet.Array();

    TArray<int32> ArmSegments;
    for (const EMMDSide Side : {EMMDSide::Left, EMMDSide::Right})
    {
        const FName UpperArm = FindImportedBoneBySemantic(
            *ImportData, EMMDBoneSemantic::UpperArm, Side, EMMDBoneRole::Deform);
        const FName Hand = FindImportedBoneBySemantic(
            *ImportData, EMMDBoneSemantic::Hand, Side, EMMDBoneRole::Deform);
        const int32 UpperArmIndex = TargetBones.FindBoneIndex(UpperArm);
        int32 Current = TargetBones.FindBoneIndex(Hand);
        while (Current != INDEX_NONE && Current != UpperArmIndex)
        {
            ArmSegments.Add(Current);
            Current = TargetBones.GetParentIndex(Current);
        }
        TestTrue(TEXT("Playback PMX anatomical arm hierarchy is complete"),
            UpperArmIndex != INDEX_NONE && Current == UpperArmIndex);
    }

    const FReferenceSkeleton& SourceBones = SourceMesh->GetRefSkeleton();
    const int32 PelvisIndex = SourceBones.FindBoneIndex(TEXT("pelvis"));
    const int32 ThighIndex = SourceBones.FindBoneIndex(TEXT("thigh_l"));
    const int32 CalfIndex = SourceBones.FindBoneIndex(TEXT("calf_l"));
    if (!TestTrue(TEXT("Playback Manny source has expected leg bones"),
        PelvisIndex != INDEX_NONE && ThighIndex != INDEX_NONE && CalfIndex != INDEX_NONE))
    {
        return false;
    }

    TArray<FTransform> BaselineResult;
    TArray<TArray<FTransform>> RetargetFrames;
    FString AnimationPath;
    FParse::Value(FCommandLine::Get(), TEXT("MMDRetargetAnimation="), AnimationPath);
    TStrongObjectPtr<UAnimSequence> SourceAnimation(AnimationPath.IsEmpty() ? nullptr : LoadObject<UAnimSequence>(nullptr, *AnimationPath));
    if (!AnimationPath.IsEmpty() && !TestNotNull(TEXT("Requested Manny animation"), SourceAnimation.Get())) return false;
    TStrongObjectPtr<USkeletalMeshComponent> SourceComponent(NewObject<USkeletalMeshComponent>());
    if (SourceAnimation)
    {
        SourceComponent->SetSkeletalMesh(SourceMesh);
        SourceComponent->SetDisablePostProcessBlueprint(true);
        SourceComponent->SetAnimationMode(EAnimationMode::AnimationSingleNode);
        SourceComponent->RegisterComponentWithWorld(GEditor->GetEditorWorldContext().World());
        SourceComponent->SetAnimation(SourceAnimation.Get());
    }
    bool bLeftLegResponded = false;
    TMap<int32, FVector> InitialBodyBranchTranslations;
    TMap<int32, double> MaxBodyBranchDrifts;
    double MaxBodyBranchTranslationError = 0.0;
    double MaxArmSegmentTranslationError = 0.0;
    double MaxAuxiliaryTranslationError = 0.0;
    TMap<int32, FVector> InitialAuthoringIkLocations;
    TMap<int32, double> MaxAuthoringIkMotion;
    const int32 FrameCount = SourceAnimation ? 31 : 5;
    for (int32 Frame = 0; Frame < FrameCount; ++Frame)
    {
        TArray<FTransform> SourcePose = SourceBones.GetRefBonePose();
        SourcePose[PelvisIndex].AddToTranslation(FVector(0.0, 0.0, -Frame * 3.0));
        SourcePose[ThighIndex].ConcatenateRotation(FQuat(FVector::ZAxisVector, Frame * 0.08));
        SourcePose[CalfIndex].ConcatenateRotation(FQuat(FVector::ZAxisVector, -Frame * 0.16));
        for (int32 BoneIndex = 0; BoneIndex < SourcePose.Num(); ++BoneIndex)
        {
            const int32 ParentIndex = SourceBones.GetParentIndex(BoneIndex);
            if (ParentIndex != INDEX_NONE)
            {
                SourcePose[BoneIndex] *= SourcePose[ParentIndex];
            }
        }

        if (SourceAnimation)
        {
            SourceComponent->SetPosition(SourceAnimation->GetPlayLength() * Frame / (FrameCount - 1), false);
            SourceComponent->TickAnimation(0.0f, false);
            SourceComponent->RefreshBoneTransforms();
            SourcePose = SourceComponent->GetComponentSpaceTransforms();
        }
        Processor.ApplySourceScaleToPose(SourcePose);
        FRetargetRunParameters Run;
        Run.SourceGlobalPose = &SourcePose;
        Run.DeltaTime = 1.0f / 30.0f;
        const TArray<FTransform> Result = Processor.RunRetargeter(Run);
        if (!TestEqual(TEXT("Generated RTG outputs one transform per target bone"),
            Result.Num(), TargetBones.GetNum()))
        {
            return false;
        }
        if (const FMMDPmxRetargetLocalFollowOp* FollowOp = static_cast<const FMMDPmxRetargetLocalFollowOp*>(
                Processor.GetRetargetOpByName(TEXT("MMD Auxiliary Bone Follow"))))
        {
            TSet<FName> FinalIkTargets;
            if (const FMMDPmxAuthoringIkTargetsOp* AuthoringOp =
                    static_cast<const FMMDPmxAuthoringIkTargetsOp*>(
                        Processor.GetRetargetOpByName(TEXT("MMD Authoring IK Targets"))))
            {
                for (const FMMDPmxAuthoringIkTargetBinding& Binding : AuthoringOp->Settings.Targets)
                {
                    FinalIkTargets.Add(Binding.TargetController);
                }
            }
            for (const FBoneReference& FollowBone : FollowOp->Settings.Bones)
            {
                if (FinalIkTargets.Contains(FollowBone.BoneName)) continue;
                const int32 Bone = TargetBones.FindBoneIndex(FollowBone.BoneName);
                if (Bone == INDEX_NONE) continue;
                const int32 Parent = TargetBones.GetParentIndex(Bone);
                if (Parent == INDEX_NONE) continue;
                const FTransform Local = Result[Bone].GetRelativeTransform(Result[Parent]);
                const double Error = FVector::Distance(Local.GetTranslation(),
                    TargetBones.GetRefBonePose()[Bone].GetTranslation());
                MaxAuxiliaryTranslationError = FMath::Max(MaxAuxiliaryTranslationError, Error);
            }
        }
        RetargetFrames.Add(Result);

        for (const int32 ControllerIndex : AuthoringIkControllerIndices)
        {
            if (!Result.IsValidIndex(ControllerIndex)) continue;
            const int32 ParentIndex = TargetBones.GetParentIndex(ControllerIndex);
            if (!Result.IsValidIndex(ParentIndex)) continue;
            const FVector LocalLocation =
                Result[ControllerIndex].GetRelativeTransform(
                    Result[ParentIndex]).GetLocation();
            if (Frame == 0)
            {
                InitialAuthoringIkLocations.Add(ControllerIndex, LocalLocation);
            }
            else if (const FVector* Initial =
                InitialAuthoringIkLocations.Find(ControllerIndex))
            {
                double& MaxMotion = MaxAuthoringIkMotion.FindOrAdd(ControllerIndex);
                MaxMotion = FMath::Max(MaxMotion,
                    FVector::Distance(LocalLocation, *Initial));
            }
        }

        bool bAllFinite = true;
        for (const FTransform& Transform : Result)
        {
            bAllFinite &= IsFiniteTransform(Transform);
        }
        TestTrue(TEXT("Generated RTG output remains finite"), bAllFinite);

        for (const int32 Branch : BodyBranches)
        {
            const FTransform Local = Result[Branch].GetRelativeTransform(Result[TargetBones.GetParentIndex(Branch)]);
            if (Frame == 0)
            {
                InitialBodyBranchTranslations.Add(Branch, Local.GetTranslation());
            }
            else if (const FVector* InitialTranslation =
                InitialBodyBranchTranslations.Find(Branch))
            {
                const double Drift =
                    FVector::Distance(Local.GetTranslation(), *InitialTranslation);
                MaxBodyBranchTranslationError =
                    FMath::Max(MaxBodyBranchTranslationError, Drift);
                double& BranchMax = MaxBodyBranchDrifts.FindOrAdd(Branch);
                BranchMax = FMath::Max(BranchMax, Drift);
            }
        }
        for (const int32 Bone : ArmSegments)
        {
            const int32 Parent = TargetBones.GetParentIndex(Bone);
            const FTransform Local = Result[Bone].GetRelativeTransform(Result[Parent]);
            MaxArmSegmentTranslationError = FMath::Max(MaxArmSegmentTranslationError,
                FVector::Distance(Local.GetTranslation(),
                    TargetBones.GetRefBonePose()[Bone].GetTranslation()));
        }

        if (Frame == 0)
        {
            BaselineResult = Result;
        }
        else if (BaselineResult.Num() == Result.Num())
        {
            bLeftLegResponded |= !Result[UpperLegIndex].Equals(BaselineResult[UpperLegIndex], 0.001) ||
                !Result[LowerLegIndex].Equals(BaselineResult[LowerLegIndex], 0.001) ||
                !Result[FootIndex].Equals(BaselineResult[FootIndex], 0.001);
        }
    }

    TestTrue(TEXT("Manny lower-body motion reaches the PMX deform leg chain"), bLeftLegResponded);
    if (!SourceAnimation)
    {
        for (const int32 ControllerIndex : AuthoringIkControllerIndices)
        {
            const double Motion = MaxAuthoringIkMotion.FindRef(ControllerIndex);
            AddInfo(FString::Printf(TEXT("Authoring IK controller %s synthetic local motion: %.6f cm"),
                *TargetBones.GetBoneName(ControllerIndex).ToString(), Motion));
            TestTrue(*FString::Printf(
                TEXT("Authoring IK controller %s is not left at its auxiliary/reference pose"),
                *TargetBones.GetBoneName(ControllerIndex).ToString()),
                Motion > 0.01);
        }
    }
    AddInfo(FString::Printf(TEXT("Maximum animated shared-body branch drift: %.6f cm"),
        MaxBodyBranchTranslationError));
    for (const TPair<int32, double>& Pair : MaxBodyBranchDrifts)
    {
        AddInfo(FString::Printf(TEXT("Shared-body branch %s drift: %.6f cm"),
            *TargetBones.GetBoneName(Pair.Key).ToString(), Pair.Value));
    }
    TestTrue(TEXT("Upper and lower body remain synchronized to the shared driver"),
        MaxBodyBranchTranslationError < 0.01);
    AddInfo(FString::Printf(TEXT("Maximum PMX arm segment translation error: %.6f cm"),
        MaxArmSegmentTranslationError));
    TestTrue(TEXT("Manny retargeting preserves every PMX arm segment length"),
        MaxArmSegmentTranslationError < 0.01);
    AddInfo(FString::Printf(TEXT("Maximum auxiliary reference-local translation error: %.6f cm"),
        MaxAuxiliaryTranslationError));
    TestTrue(TEXT("Unmapped PMX helpers keep their reference-local translations"),
        MaxAuxiliaryTranslationError < 0.01);
    SourceComponent->DestroyComponent();

    // Evaluate the real mesh's existing Post ABP with the retargeted local tracks.
    // Merely checking that RTG transforms move cannot detect stale IK controls,
    // or grant/CCD changes that pull the skinned legs away afterwards.
    TStrongObjectPtr<UAnimSequence> OutputAnimation(NewObject<UAnimSequence>());
    OutputAnimation->SetSkeleton(Mesh->GetSkeleton());
    IAnimationDataController& AnimationController = OutputAnimation->GetController();
    AnimationController.InitializeModel();
    AnimationController.SetFrameRate(FFrameRate(30, 1), false);
    AnimationController.SetNumberOfFrames(RetargetFrames.Num() - 1, false);
    for (int32 Bone = 0; Bone < TargetBones.GetNum(); ++Bone)
    {
        TArray<FVector3f> Positions, Scales;
        TArray<FQuat4f> Rotations;
        for (const TArray<FTransform>& Frame : RetargetFrames)
        {
            const int32 Parent = TargetBones.GetParentIndex(Bone);
            const FTransform Local = Parent == INDEX_NONE ? Frame[Bone] : Frame[Bone].GetRelativeTransform(Frame[Parent]);
            Positions.Add(FVector3f(Local.GetTranslation()));
            Rotations.Add(FQuat4f(Local.GetRotation()));
            Scales.Add(FVector3f(Local.GetScale3D()));
        }
        AnimationController.AddBoneCurve(TargetBones.GetBoneName(Bone), false);
        AnimationController.SetBoneTrackKeys(TargetBones.GetBoneName(Bone), Positions, Rotations, Scales, false);
    }
    AnimationController.NotifyPopulated();
    TStrongObjectPtr<USkeletalMeshComponent> Component(NewObject<USkeletalMeshComponent>());
    Component->SetSkeletalMesh(Mesh);
    Component->SetAnimationMode(EAnimationMode::AnimationSingleNode);
    Component->RegisterComponentWithWorld(GEditor->GetEditorWorldContext().World());
    Component->SetAnimation(OutputAnimation.Get());
    TStrongObjectPtr<USkeletalMeshComponent> PrePostComponent(NewObject<USkeletalMeshComponent>());
    PrePostComponent->SetSkeletalMesh(Mesh);
    PrePostComponent->SetDisablePostProcessBlueprint(true);
    PrePostComponent->SetAnimationMode(EAnimationMode::AnimationSingleNode);
    PrePostComponent->RegisterComponentWithWorld(GEditor->GetEditorWorldContext().World());
    PrePostComponent->SetAnimation(OutputAnimation.Get());
    TestNotNull(TEXT("Existing Post ABP is active"), Component->GetPostProcessInstance());
    ApplyPostProcessIsolationFromCommandLine(Component->GetPostProcessInstance());
    double MaxPostIkEffectorError = 0.0;
    double MaxPostBoneDisplacement = 0.0;
    double MaxPostSegmentLengthError = 0.0;
    double MaxPostArmDisplacement = 0.0;
    int32 MaxPostSegmentBone = INDEX_NONE;
    int32 MaxPostSegmentParent = INDEX_NONE;
    int32 MaxPostSegmentFrame = INDEX_NONE;
    double MaxPostSegmentLength = 0.0;
    double MaxPrePostSegmentLength = 0.0;
    FVector MaxPostSegmentBoneLocation = FVector::ZeroVector;
    FVector MaxPostSegmentParentLocation = FVector::ZeroVector;
    FVector MaxPrePostSegmentBoneLocation = FVector::ZeroVector;
    FVector MaxPrePostSegmentParentLocation = FVector::ZeroVector;
    TArray<int32> ArmValidationBones;
    for (const EMMDSide Side : {EMMDSide::Left, EMMDSide::Right})
    {
        const int32 ShoulderIndex = TargetBones.FindBoneIndex(
            FindImportedBoneBySemantic(*ImportData, EMMDBoneSemantic::Shoulder,
                Side, EMMDBoneRole::Deform));
        if (ShoulderIndex == INDEX_NONE) continue;
        for (int32 CandidateIndex = 0; CandidateIndex < TargetBones.GetNum(); ++CandidateIndex)
        {
            for (int32 BoneIndex = CandidateIndex; BoneIndex != INDEX_NONE;
                BoneIndex = TargetBones.GetParentIndex(BoneIndex))
            {
                if (BoneIndex == ShoulderIndex)
                {
                    ArmValidationBones.AddUnique(CandidateIndex);
                    break;
                }
            }
        }
    }
    TMap<int32, double> MaxPostBoneDisplacements;
    TMap<int32, double> MaxPostSegmentLengthErrors;
    constexpr float PlaybackDeltaSeconds = 1.0f / 30.0f;
    for (int32 Frame = 0; Frame < RetargetFrames.Num(); ++Frame)
    {
        Component->SetPosition(Frame / 30.0f, false);
        PrePostComponent->SetPosition(Frame / 30.0f, false);
        // Kawaii deliberately skips simulation for a zero delta. Sampling the
        // post graph with TickAnimation(0) therefore compares a fresh pose to
        // stale physics particles and reports artificial stretching. Advance
        // both components with the same real playback step instead.
        Component->TickAnimation(PlaybackDeltaSeconds, false);
        PrePostComponent->TickAnimation(PlaybackDeltaSeconds, false);
        Component->RefreshBoneTransforms();
        PrePostComponent->RefreshBoneTransforms();
        const TArray<FTransform>& PostPose = Component->GetComponentSpaceTransforms();
        const TArray<FTransform>& PrePostPose = PrePostComponent->GetComponentSpaceTransforms();
        if (!TestEqual(TEXT("Post and pre-Post poses cover the target skeleton"),
            PostPose.Num(), PrePostPose.Num()))
        {
            return false;
        }
        for (int32 Bone = 0; Bone < PostPose.Num(); ++Bone)
        {
            const double Displacement = FVector::Distance(
                PostPose[Bone].GetLocation(), PrePostPose[Bone].GetLocation());
            MaxPostBoneDisplacement = FMath::Max(MaxPostBoneDisplacement, Displacement);
            double& BoneMaxDisplacement = MaxPostBoneDisplacements.FindOrAdd(Bone);
            BoneMaxDisplacement = FMath::Max(BoneMaxDisplacement, Displacement);

            const int32 Parent = TargetBones.GetParentIndex(Bone);
            if (Parent == INDEX_NONE) continue;
            const double PostLength = FVector::Distance(
                PostPose[Bone].GetLocation(), PostPose[Parent].GetLocation());
            const double PrePostLength = FVector::Distance(
                PrePostPose[Bone].GetLocation(), PrePostPose[Parent].GetLocation());
            const double LengthError = FMath::Abs(PostLength - PrePostLength);
            if (LengthError > MaxPostSegmentLengthError)
            {
                MaxPostSegmentLengthError = LengthError;
                MaxPostSegmentBone = Bone;
                MaxPostSegmentParent = Parent;
                MaxPostSegmentFrame = Frame;
                MaxPostSegmentLength = PostLength;
                MaxPrePostSegmentLength = PrePostLength;
                MaxPostSegmentBoneLocation = PostPose[Bone].GetLocation();
                MaxPostSegmentParentLocation = PostPose[Parent].GetLocation();
                MaxPrePostSegmentBoneLocation = PrePostPose[Bone].GetLocation();
                MaxPrePostSegmentParentLocation = PrePostPose[Parent].GetLocation();
            }
            double& BoneMaxLengthError = MaxPostSegmentLengthErrors.FindOrAdd(Bone);
            BoneMaxLengthError = FMath::Max(BoneMaxLengthError, LengthError);
        }
        for (const int32 Bone : ArmValidationBones)
        {
            MaxPostArmDisplacement = FMath::Max(MaxPostArmDisplacement,
                FVector::Distance(PostPose[Bone].GetLocation(),
                    PrePostPose[Bone].GetLocation()));
        }
        for (const EMMDSide Side : {EMMDSide::Left, EMMDSide::Right})
        {
            for (const EMMDBoneSemantic Semantic : {
                EMMDBoneSemantic::Foot, EMMDBoneSemantic::Toe})
            {
                const FName Name = FindImportedBoneBySemantic(*ImportData, Semantic, Side, EMMDBoneRole::Deform);
                const int32 Bone = TargetBones.FindBoneIndex(Name);
                if (Bone == INDEX_NONE) continue;
                const FTransform Actual = Component->GetBoneTransform(Bone, FTransform::Identity);
                const double Error = FVector::Distance(
                    Actual.GetLocation(), PrePostPose[Bone].GetLocation());
                MaxPostIkEffectorError = FMath::Max(MaxPostIkEffectorError, Error);
                if (Error > 1.0)
                    AddInfo(FString::Printf(TEXT("Post IK effector frame=%d bone=%s error=%.3f before=%s after=%s"), Frame, *Name.ToString(), Error,
                        *PrePostPose[Bone].GetLocation().ToString(), *Actual.GetLocation().ToString()));
            }
        }
    }
    TArray<TPair<int32, double>> RankedPostDisplacements;
    for (const TPair<int32, double>& Pair : MaxPostBoneDisplacements)
    {
        RankedPostDisplacements.Add(Pair);
    }
    RankedPostDisplacements.Sort([](const TPair<int32, double>& A, const TPair<int32, double>& B)
    {
        return A.Value > B.Value;
    });
    for (int32 Rank = 0; Rank < FMath::Min(20, RankedPostDisplacements.Num()); ++Rank)
    {
        const TPair<int32, double>& Pair = RankedPostDisplacements[Rank];
        AddInfo(FString::Printf(TEXT("Post ABP displacement rank=%d bone=%s displacement=%.3f cm segment_error=%.3f cm"),
            Rank + 1, *TargetBones.GetBoneName(Pair.Key).ToString(), Pair.Value,
            MaxPostSegmentLengthErrors.FindRef(Pair.Key)));
    }
    if (TargetBones.IsValidIndex(MaxPostSegmentBone) &&
        TargetBones.IsValidIndex(MaxPostSegmentParent))
    {
        const FName SegmentBoneName = TargetBones.GetBoneName(MaxPostSegmentBone);
        const FName SegmentParentName = TargetBones.GetBoneName(MaxPostSegmentParent);
        AddInfo(FString::Printf(
            TEXT("Maximum Post ABP segment detail: frame=%d parent=%s bone=%s pre_length=%.6f post_length=%.6f pre_parent=%s pre_bone=%s post_parent=%s post_bone=%s"),
            MaxPostSegmentFrame, *SegmentParentName.ToString(), *SegmentBoneName.ToString(),
            MaxPrePostSegmentLength, MaxPostSegmentLength,
            *MaxPrePostSegmentParentLocation.ToString(), *MaxPrePostSegmentBoneLocation.ToString(),
            *MaxPostSegmentParentLocation.ToString(), *MaxPostSegmentBoneLocation.ToString()));

        UAnimInstance* PostInstance = Component->GetPostProcessInstance();
        int32 KawaiiNodeIndex = 0;
        for (TFieldIterator<FStructProperty> It(PostInstance->GetClass(),
            EFieldIterationFlags::IncludeSuper); It; ++It)
        {
            FStructProperty* Property = *It;
            if (Property->Struct != FAnimNode_KawaiiPhysics::StaticStruct()) continue;
            MMD::FKawaiiNodeView View;
            if (!View.Bind(Property->ContainerPtrToValuePtr<void>(PostInstance)))
            {
                AddError(FString::Printf(TEXT("Incompatible KawaiiPhysics field: %s"), *View.InvalidField.ToString()));
                continue;
            }
            FString Roots = View.RootBone->BoneName.ToString();
            TArray<FName> RootBoneNames{View.RootBone->BoneName};
            for (const FKawaiiPhysicsRootBoneSetting& Additional : *View.AdditionalRootBones)
            {
                Roots += TEXT(",") + Additional.RootBone.BoneName.ToString();
                RootBoneNames.Add(Additional.RootBone.BoneName);
            }
            TestTrue(TEXT("Generated Kawaii node follows its animated parent in Base Bone Space"),
                *View.SimulationSpace == EKawaiiPhysicsSimulationSpace::BaseBoneSpace &&
                View.SimulationBaseBone->BoneName != NAME_None);
            const int32 SimulationBaseIndex =
                TargetBones.FindBoneIndex(View.SimulationBaseBone->BoneName);
            TestTrue(TEXT("Generated Kawaii simulation base exists"),
                SimulationBaseIndex != INDEX_NONE);
            for (const FName RootBoneName : RootBoneNames)
            {
                const int32 RootBoneIndex = TargetBones.FindBoneIndex(RootBoneName);
                TestEqual(TEXT("Grouped Kawaii roots share the same direct animated parent"),
                    RootBoneIndex == INDEX_NONE
                        ? INDEX_NONE : TargetBones.GetParentIndex(RootBoneIndex),
                    SimulationBaseIndex);
                bool bIsRetargetDrivenAnatomicalBone = false;
                for (const FMMDImportedBone& ImportedBone : ImportData->Bones)
                {
                    if (ImportedBone.AssetName == RootBoneName)
                    {
                        bIsRetargetDrivenAnatomicalBone =
                            ImportedBone.SemanticMapping.IsKnown();
                        break;
                    }
                }
                TestFalse(TEXT("Kawaii never simulates a retarget-driven anatomical root"),
                    bIsRetargetDrivenAnatomicalBone);
            }
            FString Excludes;
            for (const FBoneReference& Exclude : *View.ExcludeBones)
            {
                if (!Excludes.IsEmpty()) Excludes += TEXT(",");
                Excludes += Exclude.BoneName.ToString();
            }
            FString MatchingConstraints;
            for (const FModifyBoneConstraint& Constraint : *View.BoneConstraints)
            {
                if (Constraint.Bone1.BoneName != SegmentBoneName &&
                    Constraint.Bone2.BoneName != SegmentBoneName &&
                    Constraint.Bone1.BoneName != SegmentParentName &&
                    Constraint.Bone2.BoneName != SegmentParentName) continue;
                if (!MatchingConstraints.IsEmpty()) MatchingConstraints += TEXT(",");
                MatchingConstraints += FString::Printf(TEXT("%s<->%s"),
                    *Constraint.Bone1.BoneName.ToString(),
                    *Constraint.Bone2.BoneName.ToString());
            }
            AddInfo(FString::Printf(
                TEXT("Kawaii node %d roots=[%s] base=[%s] space=%d excludes=[%s] constraints=%d matching=[%s]"),
                ++KawaiiNodeIndex, *Roots, *View.SimulationBaseBone->BoneName.ToString(),
                static_cast<int32>(*View.SimulationSpace), *Excludes, View.BoneConstraints->Num(),
                *MatchingConstraints));
        }
        for (TFieldIterator<FStructProperty> It(PostInstance->GetClass(),
            EFieldIterationFlags::IncludeSuper); It; ++It)
        {
            FStructProperty* Property = *It;
            if (Property->Struct != FAnimNode_MMDPmxConstraint::StaticStruct()) continue;
            const FAnimNode_MMDPmxConstraint* Node =
                Property->ContainerPtrToValuePtr<FAnimNode_MMDPmxConstraint>(PostInstance);
            for (const FMMDPmxGrantEntry& Grant : Node->Grants)
            {
                if (Grant.BoneName.BoneName != SegmentBoneName) continue;
                AddInfo(FString::Printf(
                    TEXT("Maximum segment grant: target=%s source=%s weight=%.6f rotation=%d translation=%d local=%d layer=%d order=%d"),
                    *Grant.BoneName.BoneName.ToString(), *Grant.GrantBoneName.BoneName.ToString(),
                    Grant.GrantWeight, Grant.bGrantRotation ? 1 : 0,
                    Grant.bGrantTranslation ? 1 : 0, Grant.bLocal ? 1 : 0, Grant.BoneClass,
                    Grant.BoneIndex));
                const int32 SourceIndex = TargetBones.FindBoneIndex(
                    Grant.GrantBoneName.BoneName);
                if (RetargetFrames.IsValidIndex(MaxPostSegmentFrame) &&
                    TargetBones.IsValidIndex(SourceIndex))
                {
                    const int32 SourceParentIndex = TargetBones.GetParentIndex(SourceIndex);
                    const FTransform SourceLocal = SourceParentIndex == INDEX_NONE
                        ? RetargetFrames[MaxPostSegmentFrame][SourceIndex]
                        : RetargetFrames[MaxPostSegmentFrame][SourceIndex].GetRelativeTransform(
                            RetargetFrames[MaxPostSegmentFrame][SourceParentIndex]);
                    const FTransform& SourceReferenceLocal =
                        TargetBones.GetRefBonePose()[SourceIndex];
                    AddInfo(FString::Printf(
                        TEXT("Maximum segment grant source input: source=%s parent=%s local=%s reference=%s translation_delta=%s rotation_delta_deg=%.6f"),
                        *Grant.GrantBoneName.BoneName.ToString(),
                        SourceParentIndex == INDEX_NONE
                            ? TEXT("<none>")
                            : *TargetBones.GetBoneName(SourceParentIndex).ToString(),
                        *SourceLocal.ToHumanReadableString(),
                        *SourceReferenceLocal.ToHumanReadableString(),
                        *(SourceLocal.GetTranslation() -
                            SourceReferenceLocal.GetTranslation()).ToString(),
                        FMath::RadiansToDegrees(SourceLocal.GetRotation().AngularDistance(
                            SourceReferenceLocal.GetRotation()))));
                }
            }
        }
    }
    PrePostComponent->DestroyComponent();
    Component->DestroyComponent();
    AddInfo(FString::Printf(TEXT("Maximum Post ABP bone displacement: %.6f cm; segment-length error: %.6f cm"),
        MaxPostBoneDisplacement, MaxPostSegmentLengthError));
    TestTrue(TEXT("Post ABP avoids catastrophic skeleton segment stretching"),
        MaxPostSegmentLengthError < 5.0);
    AddInfo(FString::Printf(TEXT("Maximum Post ABP complete arm-subtree displacement: %.6f cm"),
        MaxPostArmDisplacement));
    TestTrue(TEXT("Post constraints preserve the complete retargeted arm subtree"),
        MaxPostArmDisplacement < 0.1);
    AddInfo(FString::Printf(TEXT("Maximum Post ABP foot/toe effector error: %.6f cm. Source rig: %s"),
        MaxPostIkEffectorError, *SourceRig->GetPathName()));
    // PMX CCD may legitimately settle a foot by a small amount after the
    // retarget pass. Both regression models stay below 1.5 cm while the broken
    // lower-body paths diverge much farther, so keep a bounded 2 cm allowance.
    TestTrue(TEXT("Post ABP keeps retargeted foot/toe effectors within 2 cm"),
        MaxPostIkEffectorError < 2.0);
    if (!HasAnyErrors() && FParse::Param(FCommandLine::Get(), TEXT("MMDSaveRetargetAssets")))
    {
        for (UObject* Asset : {static_cast<UObject*>(PmxRig), static_cast<UObject*>(Retargeter)})
        {
            FSavePackageArgs Args;
            Args.TopLevelFlags = RF_Public | RF_Standalone;
            const FString Filename = FPackageName::LongPackageNameToFilename(Asset->GetOutermost()->GetName(), FPackageName::GetAssetPackageExtension());
            TestTrue(TEXT("Save validated retarget asset"), UPackage::SavePackage(Asset->GetOutermost(), Asset, *Filename, Args));
        }
    }
    return true;
}
#endif
