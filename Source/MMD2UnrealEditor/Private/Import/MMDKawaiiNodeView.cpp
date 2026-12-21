#include "Import/MMDKawaiiNodeView.h"

#include "Animation/Skeleton.h"
#include "EdGraph/EdGraph.h"
#include "UObject/UObjectGlobals.h"
#include <type_traits>

namespace MMD
{
UClass* KawaiiGraphClass()
{
    UClass* Type = FindObject<UClass>(nullptr, TEXT("/Script/KawaiiPhysicsEd.AnimGraphNode_KawaiiPhysics"));
    return Type && Type->IsChildOf(UEdGraphNode::StaticClass()) ? Type : nullptr;
}

UScriptStruct* KawaiiRuntimeStruct()
{
    return FindObject<UScriptStruct>(nullptr, TEXT("/Script/KawaiiPhysics.AnimNode_KawaiiPhysics"));
}

bool IsKawaiiGraphNode(const UEdGraphNode* Node)
{
    UClass* Class = KawaiiGraphClass();
    return Node && Class && Node->IsA(Class);
}

UEdGraphNode* CreateKawaiiGraphNode(UEdGraph& Graph)
{
    UClass* Class = KawaiiGraphClass();
    if (!Class) return nullptr;
    FGraphNodeCreator<UEdGraphNode> Creator(Graph);
    UEdGraphNode* Node = Creator.CreateNode(false, Class);
    Creator.Finalize();
    return Node;
}

namespace
{
const FStructProperty* BoneField(const UStruct* Owner, FName Name)
{
    const auto* Field = FindFProperty<FStructProperty>(Owner, Name);
    return Field && Field->ArrayDim == 1 && Field->Struct == FBoneReference::StaticStruct() ? Field : nullptr;
}

const FArrayProperty* StructArray(const UStruct* Owner, FName Name, FName ElementName)
{
    const auto* Array = FindFProperty<FArrayProperty>(Owner, Name);
    const auto* Inner = Array ? CastField<FStructProperty>(Array->Inner) : nullptr;
    return Inner && Array->ArrayDim == 1 && Inner->Struct && Inner->Struct->GetFName() == ElementName ? Array : nullptr;
}

const UScriptStruct* ElementType(const FArrayProperty* Array)
{
    return CastFieldChecked<FStructProperty>(Array->Inner)->Struct;
}

template<typename T>
FScriptArrayHelper ArrayAt(const FArrayProperty* Array, T* Container)
{
    return FScriptArrayHelper(Array, Array->ContainerPtrToValuePtr<void>(Container));
}

int64 EnumValue(const FEnumProperty* Field, FName Name)
{
    return Field && Field->GetEnum() ? Field->GetEnum()->GetValueByNameString(Name.ToString()) : INDEX_NONE;
}

void WriteEnum(const FEnumProperty* Field, void* Container, int64 Value)
{
    Field->GetUnderlyingProperty()->SetIntPropertyValue(
        Field->ContainerPtrToValuePtr<void>(Container), Value);
}
}

template<typename T>
bool FKawaiiNodeView::BindField(const UStruct* Owner, void* Container, FName Name, T*& Out, FName StructName)
{
    const FProperty* Field = FindFProperty<FProperty>(Owner, Name);
    bool bMatch = false;
    if (Field && Field->ArrayDim == 1 && Field->GetSize() == sizeof(T))
    {
        if constexpr (std::is_same_v<T, float>) bMatch = Field->IsA<FFloatProperty>();
        else if constexpr (std::is_same_v<T, int32>) bMatch = Field->IsA<FIntProperty>();
        else if constexpr (std::is_same_v<T, bool>)
        {
            const auto* Bool = CastField<FBoolProperty>(Field);
            bMatch = Bool && Bool->IsNativeBool();
        }
        else if constexpr (std::is_same_v<T, TArray<FBoneReference>>)
        {
            const auto* Array = CastField<FArrayProperty>(Field);
            const auto* Inner = Array ? CastField<FStructProperty>(Array->Inner) : nullptr;
            bMatch = Inner && Inner->Struct == FBoneReference::StaticStruct();
        }
        else if constexpr (std::is_same_v<T, TObjectPtr<UPhysicsAsset>>)
        {
            const auto* Object = CastField<FObjectProperty>(Field);
            bMatch = Object && Object->PropertyClass == UPhysicsAsset::StaticClass();
        }
        else
        {
            const auto* Struct = CastField<FStructProperty>(Field);
            bMatch = Struct && Struct->Struct && Struct->Struct->GetFName() == StructName;
        }
    }
    if (!bMatch)
    {
        InvalidField = Name;
        return false;
    }
    Out = Field->ContainerPtrToValuePtr<T>(Container);
    return true;
}

bool FKawaiiNodeView::Bind(UEdGraphNode& GraphNode)
{
    const auto* Property = FindFProperty<FStructProperty>(GraphNode.GetClass(), TEXT("Node"));
    return Bind(Property && Property->Struct == KawaiiRuntimeStruct()
        ? Property->ContainerPtrToValuePtr<void>(&GraphNode) : nullptr);
}

bool FKawaiiNodeView::Bind(void* InNode)
{
    *this = FKawaiiNodeView{};
    Type = KawaiiRuntimeStruct();
    if (!Type || !InNode) { InvalidField = TEXT("Node"); return false; }
    const auto* Settings = FindFProperty<FStructProperty>(Type, TEXT("PhysicsSettings"));
    if (!Settings || !Settings->Struct || Settings->Struct->GetFName() != TEXT("KawaiiPhysicsSettings"))
    {
        InvalidField = TEXT("PhysicsSettings");
        return false;
    }
    Roots = StructArray(Type, TEXT("AdditionalRootBones"), TEXT("KawaiiPhysicsRootBoneSetting"));
    AdditionalBone = Roots ? BoneField(ElementType(Roots), TEXT("RootBone")) : nullptr;
    if (!AdditionalBone) { InvalidField = TEXT("AdditionalRootBones.RootBone"); return false; }
    Constraints = StructArray(Type, TEXT("BoneConstraints"), TEXT("ModifyBoneConstraint"));
    Cached = StructArray(Type, TEXT("BoneConstraintsData"), TEXT("ModifyBoneConstraint"));
    if (!Constraints || !Cached || !Constraints->SameType(Cached))
    {
        InvalidField = TEXT("BoneConstraints/BoneConstraintsData");
        return false;
    }
    const UScriptStruct* Pair = ElementType(Constraints);
    Bone1 = BoneField(Pair, TEXT("Bone1"));
    Bone2 = BoneField(Pair, TEXT("Bone2"));
    OverrideCompliance = FindFProperty<FBoolProperty>(Pair, TEXT("bOverrideCompliance"));
    Compliance = FindFProperty<FEnumProperty>(Pair, TEXT("ComplianceType"));
    Leather = EnumValue(Compliance, TEXT("Leather"));
    if (!Bone1 || !Bone2 || !OverrideCompliance || Leather == INDEX_NONE)
    {
        InvalidField = TEXT("ModifyBoneConstraint");
        return false;
    }
    Space = FindFProperty<FEnumProperty>(Type, TEXT("SimulationSpace"));
    BaseSpace = EnumValue(Space, TEXT("BaseBoneSpace"));
    ComponentSpace = EnumValue(Space, TEXT("ComponentSpace"));
    if (BaseSpace == INDEX_NONE || ComponentSpace == INDEX_NONE)
    {
        InvalidField = TEXT("SimulationSpace");
        return false;
    }
    AssetField = FindFProperty<FObjectProperty>(Type, TEXT("BoneConstraintsDataAsset"));
    if (!AssetField || !AssetField->PropertyClass || AssetField->PropertyClass->GetPathName() !=
        TEXT("/Script/KawaiiPhysics.KawaiiPhysicsBoneConstraintsDataAsset"))
    {
        InvalidField = TEXT("BoneConstraintsDataAsset");
        return false;
    }
    void* Values = Settings->ContainerPtrToValuePtr<void>(InNode);
    const bool bValid = BindField(Type, InNode, TEXT("RootBone"), RootBone, TEXT("BoneReference")) &&
        BindField(Type, InNode, TEXT("ExcludeBones"), ExcludeBones, TEXT("BoneReference")) &&
        BindField(Type, InNode, TEXT("PhysicsAssetForLimits"), PhysicsAssetForLimits) &&
        BindField(Type, InNode, TEXT("RadiusCurveData"), RadiusCurveData, TEXT("RuntimeFloatCurve")) &&
        BindField(Type, InNode, TEXT("SimulationBaseBone"), SimulationBaseBone, TEXT("BoneReference")) &&
        BindField(Type, InNode, TEXT("Gravity"), Gravity, TEXT("Vector")) &&
        BindField(Type, InNode, TEXT("bUseLegacyGravity"), bUseLegacyGravity) &&
        BindField(Type, InNode, TEXT("bUseWorldSpaceGravity"), bUseWorldSpaceGravity) &&
        BindField(Type, InNode, TEXT("bAllowWorldCollision"), bAllowWorldCollision) &&
        BindField(Type, InNode, TEXT("TargetFramerate"), TargetFramerate) &&
        BindField(Settings->Struct, Values, TEXT("Radius"), Radius) &&
        BindField(Settings->Struct, Values, TEXT("Damping"), Damping) &&
        BindField(Settings->Struct, Values, TEXT("WorldDampingLocation"), WorldDampingLocation) &&
        BindField(Settings->Struct, Values, TEXT("WorldDampingRotation"), WorldDampingRotation) &&
        BindField(Settings->Struct, Values, TEXT("Stiffness"), Stiffness) &&
        BindField(Settings->Struct, Values, TEXT("LimitAngle"), LimitAngle);
    if (bValid) Node = InNode;
    return bValid;
}

void FKawaiiNodeView::ResetInlineLimits() const
{
    if (!Node) return;
    for (const TCHAR* Name : { TEXT("SphericalLimits"), TEXT("CapsuleLimits"),
        TEXT("TaperedCapsuleLimits"), TEXT("BoxLimits"), TEXT("PlanarLimits") })
    {
        if (const auto* Array = FindFProperty<FArrayProperty>(Type, Name))
            ArrayAt(Array, Node).EmptyValues();
    }
}

void FKawaiiNodeView::ResetRootsAndConstraints() const
{
    ArrayAt(Roots, Node).EmptyValues();
    ArrayAt(Constraints, Node).EmptyValues();
    ArrayAt(Cached, Node).EmptyValues();
    AssetField->SetObjectPropertyValue_InContainer(Node, nullptr);
}

void FKawaiiNodeView::AddRoot(FName Name) const
{
    auto Array = ArrayAt(Roots, Node);
    uint8* Entry = Array.GetRawPtr(Array.AddValue());
    AdditionalBone->ContainerPtrToValuePtr<FBoneReference>(Entry)->BoneName = Name;
}

TArray<FName> FKawaiiNodeView::AdditionalRootNames() const
{
    TArray<FName> Names;
    auto Array = ArrayAt(Roots, Node);
    for (int32 Index = 0; Index < Array.Num(); ++Index)
        Names.Add(AdditionalBone->ContainerPtrToValuePtr<FBoneReference>(Array.GetRawPtr(Index))->BoneName);
    return Names;
}

void FKawaiiNodeView::SetBaseBoneSpace(bool bUseBase) const
{
    WriteEnum(Space, Node, bUseBase ? BaseSpace : ComponentSpace);
}

int64 FKawaiiNodeView::SimulationSpaceValue() const
{
    return static_cast<int64>(Space->GetUnderlyingProperty()->GetUnsignedIntPropertyValue(
        Space->ContainerPtrToValuePtr<void>(Node)));
}

bool FKawaiiNodeView::IsBaseBoneSpace() const { return SimulationSpaceValue() == BaseSpace; }

void FKawaiiNodeView::AddConstraint(FName First, FName Second) const
{
    auto Array = ArrayAt(Constraints, Node);
    uint8* Entry = Array.GetRawPtr(Array.AddValue());
    Bone1->ContainerPtrToValuePtr<FBoneReference>(Entry)->BoneName = First;
    Bone2->ContainerPtrToValuePtr<FBoneReference>(Entry)->BoneName = Second;
    OverrideCompliance->SetPropertyValue_InContainer(Entry, true);
    WriteEnum(Compliance, Entry, Leather);
}

int32 FKawaiiNodeView::ConstraintCount() const { return ArrayAt(Constraints, Node).Num(); }
int32 FKawaiiNodeView::CachedConstraintCount() const { return ArrayAt(Cached, Node).Num(); }

TPair<FName, FName> FKawaiiNodeView::ConstraintNames(int32 Index) const
{
    uint8* Entry = ArrayAt(Constraints, Node).GetRawPtr(Index);
    return TPair<FName, FName>(Bone1->ContainerPtrToValuePtr<FBoneReference>(Entry)->BoneName,
        Bone2->ContainerPtrToValuePtr<FBoneReference>(Entry)->BoneName);
}

UClass* FKawaiiNodeView::ConstraintAssetClass() const { return AssetField->PropertyClass; }
UObject* FKawaiiNodeView::ConstraintAsset() const { return AssetField->GetObjectPropertyValue_InContainer(Node); }

int32 FKawaiiNodeView::AssetConstraintCount() const
{
    UObject* Asset = ConstraintAsset();
    const auto* Array = StructArray(ConstraintAssetClass(), TEXT("BoneConstraintsData"), TEXT("ModifyBoneConstraintData"));
    return Asset && Array ? ArrayAt(Array, Asset).Num() : 0;
}

bool FKawaiiNodeView::WriteConstraintAsset(UObject& Asset, USkeleton* Skeleton) const
{
    if (!Asset.IsA(ConstraintAssetClass())) return false;
    const auto* Data = StructArray(Asset.GetClass(), TEXT("BoneConstraintsData"), TEXT("ModifyBoneConstraintData"));
    auto* Preview = FindFProperty<FSoftObjectProperty>(Asset.GetClass(), TEXT("PreviewSkeleton"));
    if (!Data || !Preview || Preview->PropertyClass != USkeleton::StaticClass()) return false;

    // Kawaii's persistent asset uses different names for the two bone fields.
    // Validate the entire mapping before modifying an existing asset.
    const UScriptStruct* From = ElementType(Constraints);
    const UScriptStruct* To = ElementType(Data);
    const FProperty* Sources[] = { Bone1, Bone2, OverrideCompliance, Compliance,
        FindFProperty<FBoolProperty>(From, TEXT("bExcludeFromSubdivision")) };
    const FProperty* Destinations[] = { BoneField(To, TEXT("BoneReference1")), BoneField(To, TEXT("BoneReference2")),
        FindFProperty<FBoolProperty>(To, TEXT("bOverrideCompliance")), FindFProperty<FEnumProperty>(To, TEXT("ComplianceType")),
        FindFProperty<FBoolProperty>(To, TEXT("bExcludeFromSubdivision")) };
    for (SIZE_T I = 0; I < UE_ARRAY_COUNT(Sources); ++I)
    {
        if (!Sources[I] || !Destinations[I] || !Sources[I]->SameType(Destinations[I]) ||
            Sources[I]->ArrayDim != 1 || Destinations[I]->ArrayDim != 1) return false;
    }

    Asset.Modify();
    auto Inline = ArrayAt(Constraints, Node);
    auto Persistent = ArrayAt(Data, &Asset);
    Persistent.EmptyValues();
    for (int32 Index = 0; Index < Inline.Num(); ++Index)
    {
        uint8* Src = Inline.GetRawPtr(Index);
        uint8* Dst = Persistent.GetRawPtr(Persistent.AddValue());
        for (SIZE_T I = 0; I < UE_ARRAY_COUNT(Sources); ++I)
            Destinations[I]->CopyCompleteValue(Destinations[I]->ContainerPtrToValuePtr<void>(Dst),
                Sources[I]->ContainerPtrToValuePtr<void>(Src));
    }
    Preview->SetObjectPropertyValue_InContainer(&Asset, Skeleton);
    FPropertyChangedEvent Changed(Preview, EPropertyChangeType::ValueSet);
    Changed.SetActiveMemberProperty(Preview);
    Asset.PostEditChangeProperty(Changed);
    AssetField->SetObjectPropertyValue_InContainer(Node, &Asset);
    Cached->CopyCompleteValue(Cached->ContainerPtrToValuePtr<void>(Node),
        Constraints->ContainerPtrToValuePtr<void>(Node));
    Inline.EmptyValues();
    return true;
}
}
