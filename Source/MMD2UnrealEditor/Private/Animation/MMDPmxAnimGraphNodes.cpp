#include "Animation/MMDPmxAnimGraphNodes.h"

#include "BlueprintActionDatabaseRegistrar.h"
#include "BlueprintNodeSpawner.h"
#include "Internationalization/Text.h"

#define LOCTEXT_NAMESPACE "MMDPmxAnimGraphNodes"

FText UMMDPmxConstraintAnimGraphNode::GetNodeTitle(ENodeTitleType::Type) const
{
    return LOCTEXT("ConstraintTitle", "M2U IK RetargetRC");
}

FText UMMDPmxConstraintAnimGraphNode::GetTooltipText() const
{
    return LOCTEXT("ConstraintTooltip", "Evaluates PMX append/grant transforms and CCD IK.");
}

FText UMMDPmxConstraintAnimGraphNode::GetMenuCategory() const
{
    return LOCTEXT("ConstraintCategory", "MMD2Unreal|PMX");
}

FString UMMDPmxConstraintAnimGraphNode::GetNodeCategory() const
{
    return TEXT("MMD2Unreal|PMX");
}

FLinearColor UMMDPmxConstraintAnimGraphNode::GetNodeTitleColor() const
{
    return FLinearColor(0.75f, 0.75f, 0.10f);
}

void UMMDPmxConstraintAnimGraphNode::GetMenuActions(FBlueprintActionDatabaseRegistrar& ActionRegistrar) const
{
    if (ActionRegistrar.IsOpenForRegistration(GetClass()))
    {
        ActionRegistrar.AddBlueprintAction(GetClass(), UBlueprintNodeSpawner::Create(GetClass()));
    }
}

void UMMDPmxConstraintAnimGraphNode::CustomizePinData(UEdGraphPin* Pin, FName SourcePropertyName, int32 ArrayIndex) const
{
    Super::CustomizePinData(Pin, SourcePropertyName, ArrayIndex);
    if (SourcePropertyName == GET_MEMBER_NAME_CHECKED(FAnimNode_MMDPmxConstraint, IKAlpha) &&
        Node.IKChains.IsValidIndex(ArrayIndex))
    {
        Pin->PinFriendlyName = FText::FromName(Node.IKChains[ArrayIndex].IkBone.BoneName);
    }
}


FText UMMDSdefCorrectiveAnimGraphNode::GetNodeTitle(ENodeTitleType::Type) const
{
    return LOCTEXT("SdefCorrectiveTitle", "M2U Native SDEF Corrective");
}

FText UMMDSdefCorrectiveAnimGraphNode::GetTooltipText() const
{
    return LOCTEXT("SdefCorrectiveTooltip", "Drives mesh-owned native SDEF corrective Morph curves from the final component-space pose.");
}

FText UMMDSdefCorrectiveAnimGraphNode::GetMenuCategory() const
{
    return LOCTEXT("SdefCorrectiveCategory", "MMD2Unreal|PMX");
}

FString UMMDSdefCorrectiveAnimGraphNode::GetNodeCategory() const
{
    return TEXT("MMD2Unreal|PMX");
}

FLinearColor UMMDSdefCorrectiveAnimGraphNode::GetNodeTitleColor() const
{
    return FLinearColor(0.55f, 0.30f, 0.85f);
}

void UMMDSdefCorrectiveAnimGraphNode::GetMenuActions(
    FBlueprintActionDatabaseRegistrar& ActionRegistrar) const
{
    if (ActionRegistrar.IsOpenForRegistration(GetClass()))
    {
        ActionRegistrar.AddBlueprintAction(
            GetClass(),
            UBlueprintNodeSpawner::Create(GetClass()));
    }
}

FText UMMDArmAntiClippingAnimGraphNode::GetNodeTitle(ENodeTitleType::Type) const
{
    return LOCTEXT("ArmAntiClippingTitle", "M2U Arm Constraint Correction");
}

FText UMMDArmAntiClippingAnimGraphNode::GetTooltipText() const
{
    return LOCTEXT("ArmAntiClippingTooltip", "Corrects arm pose constraints to reduce penetration into the character torso, neck, head, legs, or the opposite arm.");
}

FText UMMDArmAntiClippingAnimGraphNode::GetMenuCategory() const
{
    return LOCTEXT("ArmAntiClippingCategory", "MMD2Unreal|PMX");
}

FString UMMDArmAntiClippingAnimGraphNode::GetNodeCategory() const
{
    return TEXT("MMD2Unreal|PMX");
}

FLinearColor UMMDArmAntiClippingAnimGraphNode::GetNodeTitleColor() const
{
    return FLinearColor(0.15f, 0.70f, 0.85f);
}

void UMMDArmAntiClippingAnimGraphNode::GetMenuActions(FBlueprintActionDatabaseRegistrar& ActionRegistrar) const
{
    if (ActionRegistrar.IsOpenForRegistration(GetClass()))
    {
        ActionRegistrar.AddBlueprintAction(GetClass(), UBlueprintNodeSpawner::Create(GetClass()));
    }
}

FText UMMDArmAntiClippingAnimGraphNode::GetControllerDescription() const
{
    return LOCTEXT("ArmAntiClippingControllerDescription", "M2U Arm Constraint Correction");
}

#undef LOCTEXT_NAMESPACE
