#pragma once

#include "AnimGraphNode_Base.h"
#include "AnimGraphNode_SkeletalControlBase.h"
#include "Animation/MMDArmAntiClippingAnimNode.h"
#include "PMX/MMDPmxConstraintAnimNode.h"
#include "PMX/MMDPmxSdefRuntime.h"
#include "MMDPmxAnimGraphNodes.generated.h"

UCLASS()
class MMD2UNREALEDITOR_API UMMDPmxConstraintAnimGraphNode : public UAnimGraphNode_Base
{
    GENERATED_BODY()

public:
    UPROPERTY(EditAnywhere, Category = Settings)
    FAnimNode_MMDPmxConstraint Node;

    virtual void ReconstructNode() override
    {
        // IKAlpha is a generated dynamic array. When a chain is removed or
        // moved to the downstream dependency resolver, its old graph pin must
        // be discarded instead of surviving as an orphaned red pin.
        bDisableOrphanPinSaving = true;
        Super::ReconstructNode();
    }

    virtual FText GetNodeTitle(ENodeTitleType::Type TitleType) const override;
    virtual FText GetTooltipText() const override;
    virtual FText GetMenuCategory() const override;
    virtual FString GetNodeCategory() const override;
    virtual FLinearColor GetNodeTitleColor() const override;
    virtual void GetMenuActions(FBlueprintActionDatabaseRegistrar& ActionRegistrar) const override;
    virtual void CustomizePinData(UEdGraphPin* Pin, FName SourcePropertyName, int32 ArrayIndex) const override;
};


UCLASS()
class MMD2UNREALEDITOR_API UMMDSdefCorrectiveAnimGraphNode : public UAnimGraphNode_Base
{
    GENERATED_BODY()

public:
    UPROPERTY(EditAnywhere, Category = Settings)
    FAnimNode_MMDSdefCorrective Node;

    virtual FText GetNodeTitle(ENodeTitleType::Type TitleType) const override;
    virtual FText GetTooltipText() const override;
    virtual FText GetMenuCategory() const override;
    virtual FString GetNodeCategory() const override;
    virtual FLinearColor GetNodeTitleColor() const override;
    virtual void GetMenuActions(FBlueprintActionDatabaseRegistrar& ActionRegistrar) const override;
};

UCLASS()
class MMD2UNREALEDITOR_API UMMDArmAntiClippingAnimGraphNode : public UAnimGraphNode_SkeletalControlBase
{
    GENERATED_BODY()

public:
    UPROPERTY(EditAnywhere, Category = Settings)
    FAnimNode_MMDArmAntiClipping Node;

    virtual FText GetNodeTitle(ENodeTitleType::Type TitleType) const override;
    virtual FText GetTooltipText() const override;
    virtual FText GetMenuCategory() const override;
    virtual FString GetNodeCategory() const override;
    virtual FLinearColor GetNodeTitleColor() const override;
    virtual void GetMenuActions(FBlueprintActionDatabaseRegistrar& ActionRegistrar) const override;

protected:
    virtual FText GetControllerDescription() const override;
    virtual const FAnimNode_SkeletalControlBase* GetNode() const override { return &Node; }
};
