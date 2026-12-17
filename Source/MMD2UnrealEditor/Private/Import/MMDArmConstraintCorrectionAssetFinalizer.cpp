#include "Import/MMDArmConstraintCorrectionAssetFinalizer.h"
#include "Import/MMDArmAntiClippingBuilder.h"
#include "Import/MMDArmConstraintCorrectionRequest.h"

#include "Animation/AnimBlueprint.h"
#include "Animation/AnimInstance.h"
#include "Animation/AnimBlueprintGeneratedClass.h"
#include "Animation/MMDPmxAnimGraphNodes.h"
#include "AnimationGraphSchema.h"
#include "AnimGraphNode_ComponentToLocalSpace.h"
#include "AnimGraphNode_KawaiiPhysics.h"
#include "AnimGraphNode_LocalToComponentSpace.h"
#include "AssetRegistry/AssetData.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "AssetRegistry/IAssetRegistry.h"
#include "Async/Async.h"
#include "Containers/Ticker.h"
#include "EdGraph/EdGraph.h"
#include "EdGraph/EdGraphNode.h"
#include "EdGraph/EdGraphPin.h"
#include "EdGraphUtilities.h"
#include "Engine/SkeletalMesh.h"
#include "Import/MMDImportData.h"
#include "Import/MMDPmxFactory.h"
#include "Import/MMDPmxPostProcessRepair.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "MMD2UnrealCoreModule.h"
#include "Modules/ModuleManager.h"
#include "UObject/UObjectGlobals.h"

namespace
{
constexpr const TCHAR* GeneratedKawaiiNodeCommentPrefix = TEXT("PMX Kawaii Chain | ");
constexpr const TCHAR* GeneratedPostPrefix = TEXT("ABP_Post_");
constexpr const TCHAR* ArmDependencyResolveComment =
    TEXT("MMD Arm Dependency Resolve | MMD2Unreal Generated");
constexpr const TCHAR* ArmCorrectionToLocalComment =
    TEXT("MMD Arm Correction To Local | MMD2Unreal Generated");
constexpr const TCHAR* ArmDependencyToComponentComment =
    TEXT("MMD Arm Dependency To Component | MMD2Unreal Generated");
constexpr int32 MaxFinalizeAttempts = 8;

struct FPendingAssetFinalization
{
    FString MeshObjectPath;
    TOptional<bool> EnabledOverride;
    int32 WaitTicks = 1;
    int32 Attempts = 0;
};

struct FArmDependencySplitPlan
{
    TSet<int32> DeferredGrantIndices;
    TSet<int32> DeferredIkIndices;

    bool IsEmpty() const
    {
        return DeferredGrantIndices.IsEmpty() && DeferredIkIndices.IsEmpty();
    }
};

TArray<FPendingAssetFinalization> GPendingAssetFinalizations;
FTSTicker::FDelegateHandle GAssetFinalizeTickerHandle;
FDelegateHandle GAssetAddedHandle;
FDelegateHandle GAssetUpdatedHandle;
FDelegateHandle GObjectModifiedHandle;

void EnsureAssetFinalizeTicker();

UEdGraphPin* FindPosePin(UEdGraphNode& Node, EEdGraphPinDirection Direction)
{
    for (UEdGraphPin* Pin : Node.Pins)
    {
        if (Pin && Pin->Direction == Direction &&
            UAnimationGraphSchema::IsPosePin(Pin->PinType))
        {
            return Pin;
        }
    }
    return nullptr;
}

UEdGraph* FindAnimGraph(UAnimBlueprint& Blueprint)
{
    TArray<UEdGraph*> Graphs;
    Blueprint.GetAllGraphs(Graphs);
    for (UEdGraph* Graph : Graphs)
    {
        if (Graph && Graph->GetFName() == TEXT("AnimGraph"))
        {
            return Graph;
        }
    }
    return nullptr;
}

UAnimBlueprint* FindPostProcessBlueprint(USkeletalMesh& Mesh)
{
    UClass* PostClass = Mesh.GetPostProcessAnimBlueprint().Get();
    return PostClass ? Cast<UAnimBlueprint>(PostClass->ClassGeneratedBy) : nullptr;
}

UMMDArmAntiClippingAnimGraphNode* FindCorrectionNode(UEdGraph& Graph)
{
    for (UEdGraphNode* Node : Graph.Nodes)
    {
        if (UMMDArmAntiClippingAnimGraphNode* Correction =
            Cast<UMMDArmAntiClippingAnimGraphNode>(Node))
        {
            return Correction;
        }
    }
    return nullptr;
}

UMMDPmxConstraintAnimGraphNode* FindDependencyResolveNode(UEdGraph& Graph)
{
    for (UEdGraphNode* Node : Graph.Nodes)
    {
        UMMDPmxConstraintAnimGraphNode* Constraint =
            Cast<UMMDPmxConstraintAnimGraphNode>(Node);
        if (Constraint && Constraint->NodeComment == ArmDependencyResolveComment)
        {
            return Constraint;
        }
    }
    return nullptr;
}

UMMDPmxConstraintAnimGraphNode* FindPrimaryConstraintNode(UEdGraph& Graph)
{
    for (UEdGraphNode* Node : Graph.Nodes)
    {
        UMMDPmxConstraintAnimGraphNode* Constraint =
            Cast<UMMDPmxConstraintAnimGraphNode>(Node);
        if (Constraint && Constraint->NodeComment != ArmDependencyResolveComment)
        {
            return Constraint;
        }
    }
    return nullptr;
}

UAnimGraphNode_KawaiiPhysics* FindFirstGeneratedKawaiiNode(UEdGraph& Graph)
{
    TArray<UAnimGraphNode_KawaiiPhysics*> Nodes;
    for (UEdGraphNode* Node : Graph.Nodes)
    {
        UAnimGraphNode_KawaiiPhysics* Kawaii = Cast<UAnimGraphNode_KawaiiPhysics>(Node);
        if (Kawaii && Kawaii->NodeComment.StartsWith(
            GeneratedKawaiiNodeCommentPrefix, ESearchCase::CaseSensitive))
        {
            Nodes.Add(Kawaii);
        }
    }
    Nodes.Sort([](const UAnimGraphNode_KawaiiPhysics& A,
        const UAnimGraphNode_KawaiiPhysics& B)
    {
        if (A.NodePosX != B.NodePosX)
        {
            return A.NodePosX < B.NodePosX;
        }
        return A.NodePosY < B.NodePosY;
    });
    return Nodes.IsEmpty() ? nullptr : Nodes[0];
}

void PlaceCorrectionOutsideKawaiiGroup(
    UMMDArmAntiClippingAnimGraphNode& Correction,
    const UAnimGraphNode_KawaiiPhysics& FirstKawaii)
{
    // Generated Kawaii comments use roughly 90 px horizontal / 80 px vertical
    // padding. Keep this node decisively outside that visual group so it reads
    // as its own pose-correction stage rather than part of Kawaii physics.
    Correction.NodePosX = FirstKawaii.NodePosX - 360;
    Correction.NodePosY = FirstKawaii.NodePosY - 220;
}

int32 FindImportedBoneIndex(const UMMDPmxImportData& ImportData, FName BoneName)
{
    if (BoneName.IsNone())
    {
        return INDEX_NONE;
    }
    return ImportData.Bones.IndexOfByPredicate([BoneName](const FMMDImportedBone& Bone)
    {
        return Bone.AssetName == BoneName;
    });
}

bool IsMainArmSemantic(const FMMDImportedBone& Bone)
{
    const FMMDBoneSemanticInfo& Semantic = Bone.SemanticMapping.Semantic;
    if (Semantic.Role != EMMDBoneRole::Deform ||
        (Semantic.Side != EMMDSide::Left && Semantic.Side != EMMDSide::Right))
    {
        return false;
    }
    return Semantic.Semantic == EMMDBoneSemantic::Shoulder ||
        Semantic.Semantic == EMMDBoneSemantic::UpperArm ||
        Semantic.Semantic == EMMDBoneSemantic::LowerArm ||
        Semantic.Semantic == EMMDBoneSemantic::Hand;
}

bool IsArmCorrectionSeed(const FMMDImportedBone& Bone)
{
    const FMMDBoneSemanticInfo& Semantic = Bone.SemanticMapping.Semantic;
    if (Semantic.Role != EMMDBoneRole::Deform ||
        (Semantic.Side != EMMDSide::Left && Semantic.Side != EMMDSide::Right))
    {
        return false;
    }
    // Shoulder itself is not moved by the collision solver. Seeding from it
    // would incorrectly classify sibling sleeve/accessory branches as changed.
    return Semantic.Semantic == EMMDBoneSemantic::UpperArm ||
        Semantic.Semantic == EMMDBoneSemantic::LowerArm ||
        Semantic.Semantic == EMMDBoneSemantic::Hand;
}

bool ExpandHierarchyDescendants(
    const UMMDPmxImportData& ImportData,
    TSet<int32>& AffectedBones)
{
    bool bChanged = false;
    for (int32 CandidateIndex = 0;
        CandidateIndex < ImportData.Bones.Num();
        ++CandidateIndex)
    {
        if (AffectedBones.Contains(CandidateIndex))
        {
            continue;
        }

        TSet<int32> Visited;
        int32 Current = CandidateIndex;
        while (ImportData.Bones.IsValidIndex(Current) && !Visited.Contains(Current))
        {
            if (AffectedBones.Contains(Current))
            {
                AffectedBones.Add(CandidateIndex);
                bChanged = true;
                break;
            }
            Visited.Add(Current);
            Current = ImportData.Bones[Current].ParentIndex;
        }
    }
    return bChanged;
}

FArmDependencySplitPlan BuildArmDependencySplitPlan(
    const UMMDPmxImportData& ImportData,
    const FAnimNode_MMDPmxConstraint& Constraint)
{
    FArmDependencySplitPlan Plan;
    TSet<int32> AffectedBones;
    TSet<int32> ProtectedBones;

    for (int32 BoneIndex = 0; BoneIndex < ImportData.Bones.Num(); ++BoneIndex)
    {
        const FMMDImportedBone& Bone = ImportData.Bones[BoneIndex];
        if (IsMainArmSemantic(Bone))
        {
            ProtectedBones.Add(BoneIndex);
        }
        if (IsArmCorrectionSeed(Bone))
        {
            AffectedBones.Add(BoneIndex);
        }
    }
    ExpandHierarchyDescendants(ImportData, AffectedBones);

    bool bChanged = true;
    int32 PassCount = 0;
    const int32 MaxPasses = FMath::Max(8, ImportData.Bones.Num() + 2);
    while (bChanged && PassCount++ < MaxPasses)
    {
        bChanged = ExpandHierarchyDescendants(ImportData, AffectedBones);

        for (int32 GrantIndex = 0;
            GrantIndex < Constraint.Grants.Num();
            ++GrantIndex)
        {
            if (Plan.DeferredGrantIndices.Contains(GrantIndex))
            {
                continue;
            }
            const FMMDPmxGrantEntry& Grant = Constraint.Grants[GrantIndex];
            const int32 TargetIndex = ImportData.Bones.IsValidIndex(Grant.BoneIndex)
                ? Grant.BoneIndex
                : FindImportedBoneIndex(ImportData, Grant.BoneName.BoneName);
            const int32 SourceIndex = FindImportedBoneIndex(
                ImportData, Grant.GrantBoneName.BoneName);
            if (!AffectedBones.Contains(SourceIndex) ||
                !ImportData.Bones.IsValidIndex(TargetIndex) ||
                ProtectedBones.Contains(TargetIndex))
            {
                continue;
            }

            // Move, never copy, an append/grant whose driver has changed.
            // The primary node therefore cannot apply the old Grant delta and
            // the resolver applies the corrected delta exactly once.
            Plan.DeferredGrantIndices.Add(GrantIndex);
            if (!AffectedBones.Contains(TargetIndex))
            {
                AffectedBones.Add(TargetIndex);
                bChanged = true;
            }
        }

        if (ExpandHierarchyDescendants(ImportData, AffectedBones))
        {
            bChanged = true;
        }

        for (int32 ChainIndex = 0;
            ChainIndex < Constraint.IKChains.Num();
            ++ChainIndex)
        {
            if (Plan.DeferredIkIndices.Contains(ChainIndex))
            {
                continue;
            }
            const FMMDPmxIKChain& Chain = Constraint.IKChains[ChainIndex];
            const int32 IkIndex = ImportData.Bones.IsValidIndex(Chain.BoneIndex)
                ? Chain.BoneIndex
                : FindImportedBoneIndex(ImportData, Chain.IkBone.BoneName);
            const int32 TargetIndex = FindImportedBoneIndex(
                ImportData, Chain.TargetBone.BoneName);

            bool bConsumesAffected = AffectedBones.Contains(IkIndex) ||
                AffectedBones.Contains(TargetIndex);
            bool bWritesProtected = ProtectedBones.Contains(TargetIndex);
            TArray<int32> LinkIndices;
            LinkIndices.Reserve(Chain.Links.Num());
            for (const FMMDPmxIKLink& Link : Chain.Links)
            {
                const int32 LinkIndex = FindImportedBoneIndex(
                    ImportData, Link.LinkBone.BoneName);
                LinkIndices.Add(LinkIndex);
                bConsumesAffected |= AffectedBones.Contains(LinkIndex);
                bWritesProtected |= ProtectedBones.Contains(LinkIndex);
            }

            // An IK chain that directly writes shoulder/arm/elbow/hand must
            // stay before collision correction: those semantic bones are the
            // solver input. Only downstream/helper IK is postponed.
            if (!bConsumesAffected || bWritesProtected)
            {
                continue;
            }

            Plan.DeferredIkIndices.Add(ChainIndex);
            if (ImportData.Bones.IsValidIndex(TargetIndex) &&
                !AffectedBones.Contains(TargetIndex))
            {
                AffectedBones.Add(TargetIndex);
                bChanged = true;
            }
            for (const int32 LinkIndex : LinkIndices)
            {
                if (ImportData.Bones.IsValidIndex(LinkIndex) &&
                    !AffectedBones.Contains(LinkIndex))
                {
                    AffectedBones.Add(LinkIndex);
                    bChanged = true;
                }
            }
        }
    }

    return Plan;
}

void MergeResolverBackIntoPrimary(
    UMMDPmxConstraintAnimGraphNode& Primary,
    UMMDPmxConstraintAnimGraphNode& Resolver)
{
    Primary.Modify();
    Resolver.Modify();

    Primary.Node.Grants.Append(Resolver.Node.Grants);
    for (int32 ChainIndex = 0;
        ChainIndex < Resolver.Node.IKChains.Num();
        ++ChainIndex)
    {
        Primary.Node.IKChains.Add(Resolver.Node.IKChains[ChainIndex]);
        Primary.Node.IKAlpha.Add(Resolver.Node.IKAlpha.IsValidIndex(ChainIndex)
            ? Resolver.Node.IKAlpha[ChainIndex]
            : 1.0f);
    }
    Resolver.Node.Grants.Reset();
    Resolver.Node.IKChains.Reset();
    Resolver.Node.IKAlpha.Reset();
    Primary.ReconstructNode();
}

bool RestoreDeferredDependencySplit(
    UAnimBlueprint& Blueprint,
    UEdGraph& Graph,
    UAnimGraphNode_KawaiiPhysics& FirstKawaii,
    TArray<FString>& Warnings)
{
    UMMDPmxConstraintAnimGraphNode* Resolver = FindDependencyResolveNode(Graph);
    UMMDPmxConstraintAnimGraphNode* Primary = FindPrimaryConstraintNode(Graph);
    UMMDArmAntiClippingAnimGraphNode* Correction = FindCorrectionNode(Graph);

    if (Resolver && Primary)
    {
        MergeResolverBackIntoPrimary(*Primary, *Resolver);
    }

    TArray<UEdGraphNode*> NodesToRemove;
    for (UEdGraphNode* Node : Graph.Nodes)
    {
        if (!Node)
        {
            continue;
        }
        if (Node == Resolver ||
            Node->NodeComment == ArmCorrectionToLocalComment ||
            Node->NodeComment == ArmDependencyToComponentComment)
        {
            NodesToRemove.Add(Node);
        }
    }
    for (UEdGraphNode* Node : NodesToRemove)
    {
        if (Node)
        {
            FBlueprintEditorUtils::RemoveNode(&Blueprint, Node, true);
        }
    }

    if (!Correction)
    {
        return true;
    }

    Correction->ReconstructNode();
    FirstKawaii.ReconstructNode();
    UEdGraphPin* CorrectionOutput = FindPosePin(*Correction, EGPD_Output);
    UEdGraphPin* KawaiiInput = FindPosePin(FirstKawaii, EGPD_Input);
    const UEdGraphSchema* Schema = Graph.GetSchema();
    if (!CorrectionOutput || !KawaiiInput || !Schema)
    {
        Warnings.Add(TEXT("ArmConstraintCorrection.DependencyRestorePinsUnavailable"));
        return false;
    }

    KawaiiInput->BreakAllPinLinks();
    CorrectionOutput->BreakAllPinLinks();
    if (!Schema->TryCreateConnection(CorrectionOutput, KawaiiInput))
    {
        Warnings.Add(TEXT("ArmConstraintCorrection.DependencyRestoreConnectionFailed"));
        return false;
    }

    FBlueprintEditorUtils::MarkBlueprintAsStructurallyModified(&Blueprint);
    return true;
}

void ClearLegacyWeightedFollowerOverrides(
    UMMDArmAntiClippingAnimGraphNode& Correction)
{
    // Weighted follower rigid transforms were a useful compatibility probe,
    // but they can double-transform D/axis bones once their real PMX
    // Grant/IK dependency is solved after the collision correction. Parent FK
    // propagation plus the deferred PMX dependency pass is now authoritative.
    Correction.Modify();
    Correction.Node.LeftArm.UpperDeformFollowers.Reset();
    Correction.Node.LeftArm.LowerDeformFollowers.Reset();
    Correction.Node.LeftArm.HandDeformFollowers.Reset();
    Correction.Node.RightArm.UpperDeformFollowers.Reset();
    Correction.Node.RightArm.LowerDeformFollowers.Reset();
    Correction.Node.RightArm.HandDeformFollowers.Reset();
}

bool ConfigureDeferredArmDependencies(
    USkeletalMesh& Mesh,
    bool bEnabled,
    TArray<FString>& Warnings)
{
    UAnimBlueprint* Blueprint = FindPostProcessBlueprint(Mesh);
    const UMMDPmxImportData* ImportData =
        Cast<UMMDPmxImportData>(Mesh.GetAssetImportData());
    if (!Blueprint || !ImportData)
    {
        Warnings.Add(TEXT("ArmConstraintCorrection.DependencyResolveImportDataUnavailable"));
        return false;
    }

    UEdGraph* Graph = FindAnimGraph(*Blueprint);
    if (!Graph)
    {
        Warnings.Add(TEXT("ArmConstraintCorrection.DependencyResolveGraphUnavailable"));
        return false;
    }

    UMMDArmAntiClippingAnimGraphNode* Correction = FindCorrectionNode(*Graph);
    UMMDPmxConstraintAnimGraphNode* Primary = FindPrimaryConstraintNode(*Graph);
    UAnimGraphNode_KawaiiPhysics* FirstKawaii = FindFirstGeneratedKawaiiNode(*Graph);
    if (!Correction || !Primary)
    {
        Warnings.Add(TEXT("ArmConstraintCorrection.DependencyResolveNodesUnavailable"));
        return false;
    }

    // Do not keep the old rigid weighted-bone compensation in parallel with a
    // PMX dependency solve. That is precisely the double-correction path this
    // split is intended to remove.
    ClearLegacyWeightedFollowerOverrides(*Correction);

    if (!bEnabled || !FirstKawaii)
    {
        // Physics-disabled graphs retain the existing correction topology for
        // now; importantly, no Grant/IK is duplicated. Kawaii graphs receive
        // the deterministic split below.
        FKismetEditorUtilities::CompileBlueprint(Blueprint);
        Blueprint->MarkPackageDirty();
        return Blueprint->Status != BS_Error;
    }

    const FArmDependencySplitPlan Plan = BuildArmDependencySplitPlan(
        *ImportData, Primary->Node);
    if (Plan.IsEmpty())
    {
        FKismetEditorUtilities::CompileBlueprint(Blueprint);
        Blueprint->MarkPackageDirty();
        return Blueprint->Status != BS_Error;
    }

    bool bResolverCreated = false;
    UMMDPmxConstraintAnimGraphNode* Resolver = FindDependencyResolveNode(*Graph);
    if (!Resolver)
    {
        FGraphNodeCreator<UMMDPmxConstraintAnimGraphNode> Creator(*Graph);
        Resolver = Creator.CreateNode();
        Creator.Finalize();
        bResolverCreated = Resolver != nullptr;
    }
    if (!Resolver)
    {
        Warnings.Add(TEXT("ArmConstraintCorrection.DependencyResolverCreationFailed"));
        return false;
    }

    Primary->Modify();
    Resolver->Modify();
    Resolver->NodeComment = ArmDependencyResolveComment;
    Resolver->bCommentBubbleVisible = true;
    Resolver->Node.Alpha = Primary->Node.Alpha;
    Resolver->Node.Expressions = nullptr;
    Resolver->Node.PreserveComponentSpaceBones.Reset();
    Resolver->Node.Grants.Reset();
    Resolver->Node.IKChains.Reset();
    Resolver->Node.IKAlpha.Reset();

    TArray<FMMDPmxGrantEntry> PrimaryGrants;
    TArray<FMMDPmxGrantEntry> DeferredGrants;
    PrimaryGrants.Reserve(Primary->Node.Grants.Num());
    DeferredGrants.Reserve(Plan.DeferredGrantIndices.Num());
    for (int32 GrantIndex = 0;
        GrantIndex < Primary->Node.Grants.Num();
        ++GrantIndex)
    {
        if (Plan.DeferredGrantIndices.Contains(GrantIndex))
        {
            DeferredGrants.Add(Primary->Node.Grants[GrantIndex]);
        }
        else
        {
            PrimaryGrants.Add(Primary->Node.Grants[GrantIndex]);
        }
    }

    TArray<FMMDPmxIKChain> PrimaryIkChains;
    TArray<float> PrimaryIkAlpha;
    TArray<FMMDPmxIKChain> DeferredIkChains;
    TArray<float> DeferredIkAlpha;
    PrimaryIkChains.Reserve(Primary->Node.IKChains.Num());
    PrimaryIkAlpha.Reserve(Primary->Node.IKChains.Num());
    DeferredIkChains.Reserve(Plan.DeferredIkIndices.Num());
    DeferredIkAlpha.Reserve(Plan.DeferredIkIndices.Num());
    for (int32 ChainIndex = 0;
        ChainIndex < Primary->Node.IKChains.Num();
        ++ChainIndex)
    {
        const float ChainAlpha = Primary->Node.IKAlpha.IsValidIndex(ChainIndex)
            ? Primary->Node.IKAlpha[ChainIndex]
            : 1.0f;
        if (Plan.DeferredIkIndices.Contains(ChainIndex))
        {
            DeferredIkChains.Add(Primary->Node.IKChains[ChainIndex]);
            DeferredIkAlpha.Add(ChainAlpha);
        }
        else
        {
            PrimaryIkChains.Add(Primary->Node.IKChains[ChainIndex]);
            PrimaryIkAlpha.Add(ChainAlpha);
        }
    }

    Primary->Node.Grants = MoveTemp(PrimaryGrants);
    Primary->Node.IKChains = MoveTemp(PrimaryIkChains);
    Primary->Node.IKAlpha = MoveTemp(PrimaryIkAlpha);
    Resolver->Node.Grants = MoveTemp(DeferredGrants);
    Resolver->Node.IKChains = MoveTemp(DeferredIkChains);
    Resolver->Node.IKAlpha = MoveTemp(DeferredIkAlpha);
    Primary->ReconstructNode();
    Resolver->ReconstructNode();
    Correction->ReconstructNode();
    FirstKawaii->ReconstructNode();

    FGraphNodeCreator<UAnimGraphNode_ComponentToLocalSpace> ToLocalCreator(*Graph);
    UAnimGraphNode_ComponentToLocalSpace* ToLocal = ToLocalCreator.CreateNode();
    ToLocalCreator.Finalize();
    FGraphNodeCreator<UAnimGraphNode_LocalToComponentSpace> ToComponentCreator(*Graph);
    UAnimGraphNode_LocalToComponentSpace* ToComponent = ToComponentCreator.CreateNode();
    ToComponentCreator.Finalize();
    if (!ToLocal || !ToComponent)
    {
        Warnings.Add(TEXT("ArmConstraintCorrection.DependencyConversionCreationFailed"));
        RestoreDeferredDependencySplit(*Blueprint, *Graph, *FirstKawaii, Warnings);
        return false;
    }
    ToLocal->NodeComment = ArmCorrectionToLocalComment;
    ToComponent->NodeComment = ArmDependencyToComponentComment;

    UEdGraphPin* CorrectionOutput = FindPosePin(*Correction, EGPD_Output);
    UEdGraphPin* ToLocalInput = FindPosePin(*ToLocal, EGPD_Input);
    UEdGraphPin* ToLocalOutput = FindPosePin(*ToLocal, EGPD_Output);
    UEdGraphPin* ResolverInput = FindPosePin(*Resolver, EGPD_Input);
    UEdGraphPin* ResolverOutput = FindPosePin(*Resolver, EGPD_Output);
    UEdGraphPin* ToComponentInput = FindPosePin(*ToComponent, EGPD_Input);
    UEdGraphPin* ToComponentOutput = FindPosePin(*ToComponent, EGPD_Output);
    UEdGraphPin* KawaiiInput = FindPosePin(*FirstKawaii, EGPD_Input);
    const UEdGraphSchema* Schema = Graph->GetSchema();
    if (!CorrectionOutput || !ToLocalInput || !ToLocalOutput ||
        !ResolverInput || !ResolverOutput || !ToComponentInput ||
        !ToComponentOutput || !KawaiiInput || !Schema)
    {
        Warnings.Add(TEXT("ArmConstraintCorrection.DependencyResolvePinsUnavailable"));
        RestoreDeferredDependencySplit(*Blueprint, *Graph, *FirstKawaii, Warnings);
        return false;
    }

    CorrectionOutput->BreakAllPinLinks();
    KawaiiInput->BreakAllPinLinks();
    const bool bConnected =
        Schema->TryCreateConnection(CorrectionOutput, ToLocalInput) &&
        Schema->TryCreateConnection(ToLocalOutput, ResolverInput) &&
        Schema->TryCreateConnection(ResolverOutput, ToComponentInput) &&
        Schema->TryCreateConnection(ToComponentOutput, KawaiiInput);
    if (!bConnected)
    {
        Warnings.Add(TEXT("ArmConstraintCorrection.DependencyResolveConnectionFailed"));
        RestoreDeferredDependencySplit(*Blueprint, *Graph, *FirstKawaii, Warnings);
        return false;
    }

    const int32 Y = FirstKawaii->NodePosY - 220;
    Correction->NodePosX = FirstKawaii->NodePosX - 1040;
    Correction->NodePosY = Y;
    ToLocal->NodePosX = FirstKawaii->NodePosX - 780;
    ToLocal->NodePosY = Y;
    Resolver->NodePosX = FirstKawaii->NodePosX - 520;
    Resolver->NodePosY = Y;
    ToComponent->NodePosX = FirstKawaii->NodePosX - 260;
    ToComponent->NodePosY = Y;

    FBlueprintEditorUtils::MarkBlueprintAsStructurallyModified(Blueprint);
    FKismetEditorUtilities::CompileBlueprint(Blueprint);
    Blueprint->MarkPackageDirty();
    Mesh.MarkPackageDirty();

    UAnimBlueprintGeneratedClass* GeneratedClass =
        Cast<UAnimBlueprintGeneratedClass>(Blueprint->GeneratedClass);
    if (!GeneratedClass || Blueprint->Status == BS_Error)
    {
        Warnings.Add(TEXT("ArmConstraintCorrection.DependencyResolveCompileFailed"));
        return false;
    }
    if (Mesh.GetPostProcessAnimBlueprint().Get() != GeneratedClass)
    {
        Mesh.SetPostProcessAnimBlueprint(GeneratedClass);
        Mesh.MarkPackageDirty();
    }

    UE_LOG(LogMMD2Unreal, Display,
        TEXT("[ArmConstraintCorrection] deferred PMX arm dependencies: grants=%d ik=%d%s"),
        Plan.DeferredGrantIndices.Num(),
        Plan.DeferredIkIndices.Num(),
        bResolverCreated ? TEXT(" (resolver created)") : TEXT(""));
    return true;
}

bool EnsureGeneratedComponentSpaceSlot(
    USkeletalMesh& Mesh,
    TArray<FString>& Warnings)
{
    UAnimBlueprint* Blueprint = FindPostProcessBlueprint(Mesh);
    if (!Blueprint)
    {
        Warnings.Add(TEXT("ArmConstraintCorrection.PostProcessNotBoundYet"));
        return false;
    }

    UEdGraph* Graph = FindAnimGraph(*Blueprint);
    if (!Graph)
    {
        Warnings.Add(TEXT("ArmConstraintCorrection.AnimGraphUnavailable"));
        return false;
    }

    UAnimGraphNode_KawaiiPhysics* FirstKawaii = FindFirstGeneratedKawaiiNode(*Graph);
    if (!FirstKawaii)
    {
        // Physics-disabled graphs remain on Builder::Apply's normal schema
        // insertion path. The explicit splice is required for the generated
        // Kawaii component-space chain.
        return true;
    }

    // Every finalization begins from the canonical one-pass PMX graph. If a
    // previous import already split downstream arm dependencies, merge them
    // back before Builder::Apply refreshes collision settings. This makes the
    // operation idempotent and prevents a second resolver from being stacked.
    if (!RestoreDeferredDependencySplit(
        *Blueprint, *Graph, *FirstKawaii, Warnings))
    {
        return false;
    }

    UEdGraphPin* KawaiiInput = FindPosePin(*FirstKawaii, EGPD_Input);
    if (!KawaiiInput)
    {
        Warnings.Add(TEXT("ArmConstraintCorrection.KawaiiInputUnavailable"));
        return false;
    }

    UMMDArmAntiClippingAnimGraphNode* Correction = FindCorrectionNode(*Graph);
    bool bCreated = false;
    if (!Correction)
    {
        FGraphNodeCreator<UMMDArmAntiClippingAnimGraphNode> Creator(*Graph);
        Correction = Creator.CreateNode();
        Creator.Finalize();
        bCreated = Correction != nullptr;
    }
    if (!Correction)
    {
        Warnings.Add(TEXT("ArmConstraintCorrection.NodeCreationFailed"));
        return false;
    }

    Correction->ReconstructNode();
    UEdGraphPin* CorrectionInput = FindPosePin(*Correction, EGPD_Input);
    UEdGraphPin* CorrectionOutput = FindPosePin(*Correction, EGPD_Output);
    if (!CorrectionInput || !CorrectionOutput)
    {
        if (bCreated)
        {
            FBlueprintEditorUtils::RemoveNode(Blueprint, Correction, true);
        }
        Warnings.Add(TEXT("ArmConstraintCorrection.PosePinsUnavailable"));
        return false;
    }

    if (KawaiiInput->LinkedTo.Contains(CorrectionOutput) &&
        !CorrectionInput->LinkedTo.IsEmpty())
    {
        PlaceCorrectionOutsideKawaiiGroup(*Correction, *FirstKawaii);
        FBlueprintEditorUtils::MarkBlueprintAsStructurallyModified(Blueprint);
        return true;
    }

    UAnimGraphNode_LocalToComponentSpace* LocalToComponent = nullptr;
    UEdGraphPin* ComponentOutput = nullptr;

    for (UEdGraphPin* LinkedPin : KawaiiInput->LinkedTo)
    {
        if (!LinkedPin)
        {
            continue;
        }
        if (UAnimGraphNode_LocalToComponentSpace* Candidate =
            Cast<UAnimGraphNode_LocalToComponentSpace>(LinkedPin->GetOwningNode()))
        {
            LocalToComponent = Candidate;
            ComponentOutput = LinkedPin;
            break;
        }
    }

    // Recover from a previous failed splice only from a conversion whose local
    // input is still connected to the authoritative PMX constraint chain.
    if (!ComponentOutput)
    {
        for (UEdGraphNode* Node : Graph->Nodes)
        {
            UAnimGraphNode_LocalToComponentSpace* Candidate =
                Cast<UAnimGraphNode_LocalToComponentSpace>(Node);
            if (!Candidate || Candidate->NodeComment == ArmDependencyToComponentComment)
            {
                continue;
            }
            UEdGraphPin* Input = FindPosePin(*Candidate, EGPD_Input);
            UEdGraphPin* Output = FindPosePin(*Candidate, EGPD_Output);
            if (Input && Output && !Input->LinkedTo.IsEmpty())
            {
                LocalToComponent = Candidate;
                ComponentOutput = Output;
                break;
            }
        }
    }

    if (!LocalToComponent || !ComponentOutput)
    {
        if (bCreated)
        {
            FBlueprintEditorUtils::RemoveNode(Blueprint, Correction, true);
        }
        Warnings.Add(TEXT("ArmConstraintCorrection.LocalToComponentUnavailable"));
        return false;
    }

    const UEdGraphSchema* Schema = Graph->GetSchema();
    if (!Schema)
    {
        if (bCreated)
        {
            FBlueprintEditorUtils::RemoveNode(Blueprint, Correction, true);
        }
        Warnings.Add(TEXT("ArmConstraintCorrection.SchemaUnavailable"));
        return false;
    }

    UEdGraphPin* PreviousKawaiiSource = KawaiiInput->LinkedTo.IsEmpty()
        ? nullptr : KawaiiInput->LinkedTo[0];

    KawaiiInput->BreakAllPinLinks();
    CorrectionInput->BreakAllPinLinks();
    CorrectionOutput->BreakAllPinLinks();

    const bool bConnected =
        Schema->TryCreateConnection(ComponentOutput, CorrectionInput) &&
        Schema->TryCreateConnection(CorrectionOutput, KawaiiInput);
    if (!bConnected)
    {
        CorrectionInput->BreakAllPinLinks();
        CorrectionOutput->BreakAllPinLinks();
        KawaiiInput->BreakAllPinLinks();
        if (PreviousKawaiiSource)
        {
            Schema->TryCreateConnection(PreviousKawaiiSource, KawaiiInput);
        }
        if (bCreated)
        {
            FBlueprintEditorUtils::RemoveNode(Blueprint, Correction, true);
        }
        Warnings.Add(TEXT("ArmConstraintCorrection.ComponentSpaceConnectionFailed"));
        return false;
    }

    PlaceCorrectionOutsideKawaiiGroup(*Correction, *FirstKawaii);
    FBlueprintEditorUtils::MarkBlueprintAsStructurallyModified(Blueprint);
    return true;
}

void QueueAssetFinalization(
    const FString& MeshObjectPath,
    const TOptional<bool>& EnabledOverride,
    int32 WaitTicks = 1,
    int32 Attempts = 0)
{
    if (MeshObjectPath.IsEmpty() ||
        FMMDPmxPostProcessRepair::IsReimportRepairSuppressed(MeshObjectPath))
    {
        return;
    }

    for (FPendingAssetFinalization& Pending : GPendingAssetFinalizations)
    {
        if (Pending.MeshObjectPath != MeshObjectPath)
        {
            continue;
        }
        if (EnabledOverride.IsSet())
        {
            Pending.EnabledOverride = EnabledOverride;
        }
        Pending.WaitTicks = FMath::Max(Pending.WaitTicks, WaitTicks);
        Pending.Attempts = FMath::Max(Pending.Attempts, Attempts);
        EnsureAssetFinalizeTicker();
        return;
    }

    FPendingAssetFinalization& Pending =
        GPendingAssetFinalizations.AddDefaulted_GetRef();
    Pending.MeshObjectPath = MeshObjectPath;
    Pending.EnabledOverride = EnabledOverride;
    Pending.WaitTicks = WaitTicks;
    Pending.Attempts = Attempts;
    EnsureAssetFinalizeTicker();
}

bool TickAssetFinalizations(float /*DeltaTime*/)
{
    GAssetFinalizeTickerHandle.Reset();
    TArray<FPendingAssetFinalization> Batch = MoveTemp(GPendingAssetFinalizations);
    GPendingAssetFinalizations.Reset();

    for (FPendingAssetFinalization& Pending : Batch)
    {
        bool bOverwritePhysics = true;
        bool bOverwritePost = true;
        if (UMMDPmxFactory::GetActiveReimportAssetSelection(
            bOverwritePhysics, bOverwritePost) && !bOverwritePost)
        {
            // A synchronous selective Reimport can overlap a previously queued
            // finalizer. Defer rather than discard it so unrelated meshes are
            // not affected by another model's temporary write boundary.
            QueueAssetFinalization(
                Pending.MeshObjectPath,
                Pending.EnabledOverride,
                1,
                Pending.Attempts);
            continue;
        }

        if (FMMDPmxPostProcessRepair::IsReimportRepairSuppressed(
            Pending.MeshObjectPath))
        {
            continue;
        }

        if (Pending.WaitTicks > 0)
        {
            --Pending.WaitTicks;
            QueueAssetFinalization(
                Pending.MeshObjectPath,
                Pending.EnabledOverride,
                Pending.WaitTicks,
                Pending.Attempts);
            continue;
        }

        USkeletalMesh* Mesh = LoadObject<USkeletalMesh>(
            nullptr, *Pending.MeshObjectPath, nullptr, LOAD_NoWarn);
        const UMMDPmxImportData* ImportData = Mesh
            ? Cast<UMMDPmxImportData>(Mesh->GetAssetImportData()) : nullptr;
        if (!Mesh || !ImportData)
        {
            if (Pending.Attempts < MaxFinalizeAttempts)
            {
                QueueAssetFinalization(
                    Pending.MeshObjectPath,
                    Pending.EnabledOverride,
                    1,
                    Pending.Attempts + 1);
            }
            continue;
        }

        TArray<FString> Warnings;
        const bool bDependenciesReady =
            MMDArmConstraintCorrectionFinalizer::FinalizeNow(
                *Mesh,
                Pending.EnabledOverride,
                Warnings);
        if (bDependenciesReady)
        {
            UE_LOG(LogMMD2Unreal, Display,
                TEXT("[ArmConstraintCorrection/AssetRegistry] generated, dependency-split and wired for '%s'"),
                *Pending.MeshObjectPath);
            for (const FString& Warning : Warnings)
            {
                UE_LOG(LogMMD2Unreal, Warning,
                    TEXT("[ArmConstraintCorrection/AssetRegistry] %s"), *Warning);
            }
            continue;
        }

        if (Pending.Attempts < MaxFinalizeAttempts)
        {
            QueueAssetFinalization(
                Pending.MeshObjectPath,
                Pending.EnabledOverride,
                1,
                Pending.Attempts + 1);
            continue;
        }

        for (const FString& Warning : Warnings)
        {
            UE_LOG(LogMMD2Unreal, Warning,
                TEXT("[ArmConstraintCorrection/AssetRegistry] %s"), *Warning);
        }
        UE_LOG(LogMMD2Unreal, Error,
            TEXT("[ArmConstraintCorrection/AssetRegistry] failed for '%s' after %d retries"),
            *Pending.MeshObjectPath, MaxFinalizeAttempts);
    }

    if (!GPendingAssetFinalizations.IsEmpty())
    {
        EnsureAssetFinalizeTicker();
    }
    return false;
}

void EnsureAssetFinalizeTicker()
{
    if (!GAssetFinalizeTickerHandle.IsValid())
    {
        GAssetFinalizeTickerHandle = FTSTicker::GetCoreTicker().AddTicker(
            FTickerDelegate::CreateStatic(&TickAssetFinalizations), 0.0f);
    }
}

FString MeshPathFromGeneratedPost(const FAssetData& AssetData)
{
    const FString AssetName = AssetData.AssetName.ToString();
    if (!AssetName.StartsWith(GeneratedPostPrefix, ESearchCase::CaseSensitive))
    {
        return FString();
    }

    FString PackagePath = AssetData.PackagePath.ToString();
    if (!PackagePath.EndsWith(TEXT("/Rig"), ESearchCase::CaseSensitive))
    {
        return FString();
    }

    PackagePath = PackagePath.LeftChop(4); // remove /Rig
    const FString MeshName = AssetName.RightChop(
        FString(GeneratedPostPrefix).Len());
    return PackagePath / MeshName + TEXT(".") + MeshName;
}

bool IsCurrentLoadedMmdImport(const FString& MeshObjectPath)
{
    USkeletalMesh* Mesh = FindObject<USkeletalMesh>(nullptr, *MeshObjectPath);
    return Mesh &&
        Cast<UMMDPmxImportData>(Mesh->GetAssetImportData()) &&
        Mesh->GetOutermost() && Mesh->GetOutermost()->IsDirty();
}

bool CaptureRequestForEvent(bool bAllowUnattendedImport, TOptional<bool>& OutEnabled)
{
    bool bOverwritePhysics = true;
    bool bOverwritePost = true;
    if (UMMDPmxFactory::GetActiveReimportAssetSelection(
        bOverwritePhysics, bOverwritePost))
    {
        if (!bOverwritePost)
        {
            MMDArmConstraintCorrectionRequest::ClearReimport();
            return false;
        }
        OutEnabled = MMDArmConstraintCorrectionRequest::TakeReimport();
        return true;
    }

    TOptional<bool> ReimportRequest =
        MMDArmConstraintCorrectionRequest::TakeReimport();
    if (ReimportRequest.IsSet())
    {
        OutEnabled = ReimportRequest;
        return true;
    }

    TOptional<bool> ImportRequest =
        MMDArmConstraintCorrectionRequest::TakeImport();
    if (ImportRequest.IsSet())
    {
        OutEnabled = ImportRequest;
        return true;
    }

    // Only AssetAdded may use the no-dialog fallback, and the caller has
    // already verified this is a currently loaded, dirty MMD import. This
    // avoids treating the Asset Registry's startup discovery pass as imports.
    return bAllowUnattendedImport;
}

void HandleGeneratedAssetEvent(const FAssetData& AssetData, bool bAllowUnattendedImport)
{
    FString MeshObjectPath;
    if (AssetData.AssetClassPath == USkeletalMesh::StaticClass()->GetClassPathName())
    {
        MeshObjectPath = AssetData.GetObjectPathString();
    }
    else if (AssetData.AssetClassPath == UAnimBlueprint::StaticClass()->GetClassPathName())
    {
        MeshObjectPath = MeshPathFromGeneratedPost(AssetData);
    }
    else
    {
        return;
    }

    if (MeshObjectPath.IsEmpty())
    {
        return;
    }

    // OnAssetAdded also fires while the registry discovers existing packages.
    // A real current PMX import has a live mesh UObject, MMD ImportData and a
    // dirty package; discovery-only records do not satisfy all three checks.
    if (bAllowUnattendedImport && !IsCurrentLoadedMmdImport(MeshObjectPath))
    {
        return;
    }

    TOptional<bool> EnabledOverride;
    if (!CaptureRequestForEvent(bAllowUnattendedImport, EnabledOverride))
    {
        return;
    }

    QueueAssetFinalization(MeshObjectPath, EnabledOverride, 1, 0);
}

void DispatchGeneratedAssetEvent(FAssetData AssetData, bool bAllowUnattendedImport)
{
    if (IsInGameThread())
    {
        HandleGeneratedAssetEvent(AssetData, bAllowUnattendedImport);
        return;
    }

    AsyncTask(ENamedThreads::GameThread,
        [AssetData = MoveTemp(AssetData), bAllowUnattendedImport]()
        {
            HandleGeneratedAssetEvent(AssetData, bAllowUnattendedImport);
        });
}

void OnAssetAdded(const FAssetData& AssetData)
{
    DispatchGeneratedAssetEvent(AssetData, true);
}

void OnAssetUpdated(const FAssetData& AssetData)
{
    DispatchGeneratedAssetEvent(AssetData, false);
}

void OnObjectModified(UObject* Object)
{
    if (!Object ||
        (!Object->IsA<USkeletalMesh>() && !Object->IsA<UAnimBlueprint>()))
    {
        return;
    }

    // This path exists specifically for in-place companion Reimport. It never
    // takes the unattended/new-import fallback, so ordinary user edits cannot
    // silently create or reconfigure the generated correction node.
    DispatchGeneratedAssetEvent(FAssetData(Object), false);
}

class FMMDArmConstraintCorrectionAssetFinalizer
{
public:
    FMMDArmConstraintCorrectionAssetFinalizer()
    {
        FAssetRegistryModule& Module =
            FModuleManager::LoadModuleChecked<FAssetRegistryModule>(TEXT("AssetRegistry"));
        IAssetRegistry& Registry = Module.Get();
        GAssetAddedHandle = Registry.OnAssetAdded().AddStatic(&OnAssetAdded);
        GAssetUpdatedHandle = Registry.OnAssetUpdated().AddStatic(&OnAssetUpdated);
        GObjectModifiedHandle =
            FCoreUObjectDelegates::OnObjectModified.AddStatic(&OnObjectModified);
    }

    ~FMMDArmConstraintCorrectionAssetFinalizer()
    {
        if (GObjectModifiedHandle.IsValid())
        {
            FCoreUObjectDelegates::OnObjectModified.Remove(GObjectModifiedHandle);
            GObjectModifiedHandle.Reset();
        }
        if (FModuleManager::Get().IsModuleLoaded(TEXT("AssetRegistry")))
        {
            FAssetRegistryModule& Module =
                FModuleManager::GetModuleChecked<FAssetRegistryModule>(TEXT("AssetRegistry"));
            IAssetRegistry& Registry = Module.Get();
            if (GAssetAddedHandle.IsValid())
            {
                Registry.OnAssetAdded().Remove(GAssetAddedHandle);
                GAssetAddedHandle.Reset();
            }
            if (GAssetUpdatedHandle.IsValid())
            {
                Registry.OnAssetUpdated().Remove(GAssetUpdatedHandle);
                GAssetUpdatedHandle.Reset();
            }
        }
        if (GAssetFinalizeTickerHandle.IsValid())
        {
            FTSTicker::GetCoreTicker().RemoveTicker(GAssetFinalizeTickerHandle);
            GAssetFinalizeTickerHandle.Reset();
        }
        GPendingAssetFinalizations.Reset();
    }
};

FMMDArmConstraintCorrectionAssetFinalizer GArmConstraintCorrectionAssetFinalizer;
}

bool MMDArmConstraintCorrectionFinalizer::FinalizeNow(
    USkeletalMesh& Mesh,
    TOptional<bool> EnabledOverride,
    TArray<FString>& Warnings)
{
    const UMMDPmxImportData* ImportData =
        Cast<UMMDPmxImportData>(Mesh.GetAssetImportData());
    if (!ImportData)
    {
        Warnings.Add(TEXT(
            "ArmConstraintCorrection.FinalizeImportDataUnavailable"));
        return false;
    }

    const bool bEnabled = EnabledOverride.IsSet()
        ? EnabledOverride.GetValue()
        : ImportData->bEnableArmAntiClipping;

    if (!EnsureGeneratedComponentSpaceSlot(Mesh, Warnings))
    {
        return false;
    }
    if (!FMMDArmAntiClippingBuilder::Apply(
        Mesh,
        bEnabled,
        true,
        Warnings))
    {
        return false;
    }
    return ConfigureDeferredArmDependencies(
        Mesh,
        bEnabled,
        Warnings);
}
