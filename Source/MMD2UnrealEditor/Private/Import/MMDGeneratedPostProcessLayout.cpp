#include "Animation/AnimBlueprint.h"
#include "Animation/MMDPmxAnimGraphNodes.h"
#include "AnimationGraphSchema.h"
#include "AnimGraphNode_ComponentToLocalSpace.h"
#include "AnimGraphNode_KawaiiPhysics.h"
#include "AnimGraphNode_LinkedInputPose.h"
#include "AnimGraphNode_LocalToComponentSpace.h"
#include "Containers/Ticker.h"
#include "EdGraph/EdGraph.h"
#include "EdGraph/EdGraphNode.h"
#include "EdGraph/EdGraphPin.h"
#include "UObject/UObjectGlobals.h"

namespace
{
constexpr const TCHAR* GeneratedPostPrefix = TEXT("ABP_Post_");
constexpr const TCHAR* GeneratedKawaiiNodeCommentPrefix = TEXT("PMX Kawaii Chain | ");
constexpr int32 HorizontalGap = 120;
constexpr int32 KawaiiGroupClearance = 240;
constexpr int32 MaxPoseChainNodes = 32;

TSet<TWeakObjectPtr<UAnimBlueprint>> GPendingGeneratedPostLayouts;
FTSTicker::FDelegateHandle GGeneratedPostLayoutTicker;
FDelegateHandle GGeneratedPostModifiedHandle;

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

int32 EstimatedNodeWidth(const UEdGraphNode& Node)
{
    if (Node.NodeWidth > 0)
    {
        return FMath::Max(Node.NodeWidth, 160);
    }

    // Before the graph has been opened, generated nodes often have no cached
    // Slate size. Use deliberately conservative widths so large PMX constraint
    // nodes never overlap their neighbours on first import/reimport.
    if (Node.IsA<UMMDPmxConstraintAnimGraphNode>())
    {
        return 360;
    }
    if (Node.IsA<UMMDArmAntiClippingAnimGraphNode>())
    {
        return 280;
    }
    if (Node.IsA<UAnimGraphNode_LocalToComponentSpace>() ||
        Node.IsA<UAnimGraphNode_ComponentToLocalSpace>())
    {
        return 230;
    }
    if (Node.IsA<UAnimGraphNode_LinkedInputPose>())
    {
        return 190;
    }
    return 260;
}

UEdGraphNode* PoseSourceNode(UEdGraphNode& Node)
{
    UEdGraphPin* Input = FindPosePin(Node, EGPD_Input);
    if (!Input || Input->LinkedTo.Num() != 1 || !Input->LinkedTo[0])
    {
        return nullptr;
    }
    return Input->LinkedTo[0]->GetOwningNode();
}

bool IsGeneratedPreKawaiiPoseNode(const UEdGraphNode& Node)
{
    return Node.IsA<UAnimGraphNode_LinkedInputPose>() ||
        Node.IsA<UMMDPmxConstraintAnimGraphNode>() ||
        Node.IsA<UMMDArmAntiClippingAnimGraphNode>() ||
        Node.IsA<UAnimGraphNode_LocalToComponentSpace>() ||
        Node.IsA<UAnimGraphNode_ComponentToLocalSpace>();
}

void ArrangeGeneratedPreKawaiiChain(UAnimBlueprint& Blueprint)
{
    UEdGraph* Graph = FindAnimGraph(Blueprint);
    if (!Graph)
    {
        return;
    }

    UAnimGraphNode_KawaiiPhysics* FirstKawaii = FindFirstGeneratedKawaiiNode(*Graph);
    if (!FirstKawaii)
    {
        return;
    }

    TArray<UEdGraphNode*> RightToLeft;
    TSet<UEdGraphNode*> Visited;
    UEdGraphNode* Current = PoseSourceNode(*FirstKawaii);
    while (Current &&
        RightToLeft.Num() < MaxPoseChainNodes &&
        !Visited.Contains(Current) &&
        IsGeneratedPreKawaiiPoseNode(*Current))
    {
        Visited.Add(Current);
        RightToLeft.Add(Current);
        if (Current->IsA<UAnimGraphNode_LinkedInputPose>())
        {
            break;
        }
        Current = PoseSourceNode(*Current);
    }

    if (RightToLeft.IsEmpty())
    {
        return;
    }

    // Use the first Kawaii node as the visual baseline. The generated Kawaii
    // comment has about 90 px of left padding; 240 px clearance keeps the last
    // conversion node visibly outside that group even before Slate measures it.
    const int32 BaselineY = FirstKawaii->NodePosY;
    int32 RightEdge = FirstKawaii->NodePosX - KawaiiGroupClearance;

    for (UEdGraphNode* Node : RightToLeft)
    {
        if (!Node)
        {
            continue;
        }
        const int32 Width = EstimatedNodeWidth(*Node);
        Node->NodePosX = RightEdge - Width;
        Node->NodePosY = BaselineY;
        RightEdge = Node->NodePosX - HorizontalGap;
    }

    // Layout is editor-only presentation state. The functional finalizer has
    // already marked this generated asset dirty; deliberately avoid Modify(),
    // structural-change notifications or compilation here so layout cannot
    // feed back into import/reimport or pose evaluation.
}

bool TickGeneratedPostLayouts(float /*DeltaTime*/)
{
    GGeneratedPostLayoutTicker.Reset();
    TSet<TWeakObjectPtr<UAnimBlueprint>> Batch = MoveTemp(GPendingGeneratedPostLayouts);
    GPendingGeneratedPostLayouts.Reset();

    for (const TWeakObjectPtr<UAnimBlueprint>& WeakBlueprint : Batch)
    {
        if (UAnimBlueprint* Blueprint = WeakBlueprint.Get())
        {
            ArrangeGeneratedPreKawaiiChain(*Blueprint);
        }
    }
    return false;
}

void EnsureGeneratedPostLayoutTicker()
{
    if (!GGeneratedPostLayoutTicker.IsValid())
    {
        GGeneratedPostLayoutTicker = FTSTicker::GetCoreTicker().AddTicker(
            FTickerDelegate::CreateStatic(&TickGeneratedPostLayouts), 0.0f);
    }
}

void OnGeneratedPostModified(UObject* Object)
{
    UAnimBlueprint* Blueprint = Cast<UAnimBlueprint>(Object);
    if (!Blueprint || !Blueprint->GetName().StartsWith(
        GeneratedPostPrefix, ESearchCase::CaseSensitive))
    {
        return;
    }

    GPendingGeneratedPostLayouts.Add(Blueprint);
    EnsureGeneratedPostLayoutTicker();
}

class FMMDGeneratedPostProcessLayout final
{
public:
    FMMDGeneratedPostProcessLayout()
    {
        GGeneratedPostModifiedHandle =
            FCoreUObjectDelegates::OnObjectModified.AddStatic(&OnGeneratedPostModified);
    }

    ~FMMDGeneratedPostProcessLayout()
    {
        if (GGeneratedPostModifiedHandle.IsValid())
        {
            FCoreUObjectDelegates::OnObjectModified.Remove(GGeneratedPostModifiedHandle);
            GGeneratedPostModifiedHandle.Reset();
        }
        if (GGeneratedPostLayoutTicker.IsValid())
        {
            FTSTicker::GetCoreTicker().RemoveTicker(GGeneratedPostLayoutTicker);
            GGeneratedPostLayoutTicker.Reset();
        }
        GPendingGeneratedPostLayouts.Reset();
    }
};

FMMDGeneratedPostProcessLayout GGeneratedPostProcessLayout;
}
