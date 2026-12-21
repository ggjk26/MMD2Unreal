#include "Editor/MMDFaceControlPanelVisualizer.h"

#include "Components/PrimitiveComponent.h"
#include "Components/WidgetComponent.h"
#include "Containers/Ticker.h"
#include "ControlRig.h"
#include "ControlRigGizmoActor.h"
#include "Fonts/SlateFontInfo.h"
#include "Misc/PackageName.h"
#include "Rigs/RigHierarchy.h"
#include "Styling/AppStyle.h"
#include "UObject/UObjectIterator.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/Text/STextBlock.h"

FTSTicker::FDelegateHandle FMMDFaceControlPanelVisualizer::TickerHandle;

namespace
{
const FString FaceLabelPrefix = TEXT("CTRL_FaceLabel_");
const FName FaceLabelComponentName = TEXT("MMD_FaceExpressionLabel");
const FName LegacyFaceLabelTextComponentName = TEXT("MMD_FaceExpressionLabelText");
constexpr float FaceLabelWorldScale = 0.0245f;
constexpr float FaceLabelWorldZRotationDegrees = 7.5f;
const FVector FaceLabelLocation(0.0f, 1.0f, 0.2f);
const FVector2D FaceLabelDrawSize(420.0f, 80.0f);
constexpr int32 FaceRowWidths[] = { 7, 7, 8, 8, 6, 2 };

struct FProcessedShapeState
{
    TWeakObjectPtr<UControlRig> ControlRig;
    FName ControlName = NAME_None;
};

// Shape actors are transient editor objects. Cache the generated-rig identity
// and control name after configuring an actor so the 0.5 s ticker does not
// repeatedly enumerate primitive components or rebuild label widgets. Shape
// actors may be reused by the Control Rig editor, so a changed rig/control is
// deliberately processed again.
TMap<TWeakObjectPtr<AControlRigShapeActor>, FProcessedShapeState> ProcessedShapeActors;

bool IsMmdGeneratedControlRig(const AControlRigShapeActor& Actor)
{
    const UControlRig* Rig = Actor.ControlRig.Get();
    if (!Rig || !Rig->GetClass())
    {
        return false;
    }
    const UPackage* Package = Rig->GetClass()->GetOutermost();
    const FString ShortName = Package
        ? FPackageName::GetShortName(Package->GetName())
        : Rig->GetClass()->GetName();
    return ShortName.StartsWith(TEXT("CR_")) || ShortName.StartsWith(TEXT("CRMMD_"));
}

void DisableMmdShapeShadows(AControlRigShapeActor& ShapeActor)
{
    TInlineComponentArray<UPrimitiveComponent*> PrimitiveComponents(&ShapeActor);
    for (UPrimitiveComponent* Primitive : PrimitiveComponents)
    {
        if (Primitive && Primitive->CastShadow)
        {
            Primitive->SetCastShadow(false);
        }
    }
}

int32 FaceLabelColumnFromControlName(const AControlRigShapeActor& Actor)
{
    const FName ControlName = Actor.ControlName;
    if (const UControlRig* Rig = Actor.ControlRig.Get())
        if (const URigHierarchy* Hierarchy = Rig->GetHierarchy())
        {
            const int32 Column = Hierarchy->GetInt32Metadata(
                FRigElementKey(ControlName, ERigElementType::Control), TEXT("PMXColumn"), INDEX_NONE);
            if (Column != INDEX_NONE) return Column;
        }
    // Legacy rigs created before V2 retain the original fixed-grid fallback.
    const FString Name = ControlName.ToString();
    if (!Name.StartsWith(FaceLabelPrefix))
    {
        return INDEX_NONE;
    }

    int32 RemainingIndex = FCString::Atoi(*Name.RightChop(FaceLabelPrefix.Len()));
    if (RemainingIndex < 0)
    {
        return INDEX_NONE;
    }
    for (const int32 RowWidth : FaceRowWidths)
    {
        if (RemainingIndex < RowWidth)
        {
            return RemainingIndex;
        }
        RemainingIndex -= RowWidth;
    }
    return INDEX_NONE;
}

FVector FaceLabelTextLocation(int32 Column)
{
    // Column zero is the first column from the left, i.e. odd when counted
    // for display. Keep the text stagger independent from the label anchor.
    const float YOffset = Column == INDEX_NONE ? 0.0f :
        ((Column % 2) == 0 ? 0.15f : 0.1f);
    return FaceLabelLocation + FVector(0.0f, YOffset, 0.0f);
}

bool ExtractFaceLabel(const AControlRigShapeActor& ShapeActor, FString& OutLabel)
{
    if (!ShapeActor.ControlName.ToString().StartsWith(FaceLabelPrefix))
    {
        return false;
    }

    if (const UControlRig* ControlRig = ShapeActor.ControlRig.Get())
    {
        if (const URigHierarchy* Hierarchy = ControlRig->GetHierarchy())
        {
            const FRigControlElement* Control = Hierarchy->Find<FRigControlElement>(
                FRigElementKey(ShapeActor.ControlName, ERigElementType::Control));
            const FName DisplayName = Control ? Hierarchy->MakeControlSettings(Control).DisplayName : NAME_None;
            if (!DisplayName.IsNone())
            {
                OutLabel = DisplayName.ToString();
                return !OutLabel.IsEmpty();
            }
        }
    }

    OutLabel = ShapeActor.ControlName.ToString().RightChop(FaceLabelPrefix.Len());
    return !OutLabel.IsEmpty();
}

void SetFaceLabelComponentVisible(AControlRigShapeActor& ShapeActor, bool bVisible)
{
    if (UWidgetComponent* Component = FindObjectFast<UWidgetComponent>(
        &ShapeActor, FaceLabelComponentName))
    {
        Component->SetVisibility(bVisible, true);
        Component->SetHiddenInGame(!bVisible, true);
    }
}

void EnsureFaceLabel(AControlRigShapeActor& ShapeActor, const FString& Label,
    const FVector& TextLocation)
{
    // Remove the previous two-render-target implementation. Keeping the old
    // text plane around can cover or compete with the replacement widget.
    if (UWidgetComponent* LegacyTextComponent = FindObjectFast<UWidgetComponent>(
        &ShapeActor, LegacyFaceLabelTextComponentName); IsValid(LegacyTextComponent))
    {
        LegacyTextComponent->DestroyComponent();
    }

    USceneComponent* AttachParent = ShapeActor.ActorRootComponent
        ? ShapeActor.ActorRootComponent.Get() : ShapeActor.GetRootComponent();
    if (!AttachParent)
    {
        return;
    }

    UWidgetComponent* LabelComponent = FindObjectFast<UWidgetComponent>(
        &ShapeActor, FaceLabelComponentName);
    const bool bComponentCreated = LabelComponent == nullptr;
    if (!LabelComponent)
    {
        LabelComponent = NewObject<UWidgetComponent>(
            &ShapeActor, FaceLabelComponentName, RF_Transient);
        if (!LabelComponent)
        {
            return;
        }
        ShapeActor.AddInstanceComponent(LabelComponent);
        LabelComponent->SetupAttachment(AttachParent);
    }

    const bool bComponentChanged =
        !LabelComponent->GetDrawSize().Equals(FaceLabelDrawSize, 0.01f) ||
        !LabelComponent->GetRelativeScale3D().Equals(FVector(FaceLabelWorldScale), 0.0001f) ||
        !LabelComponent->GetRelativeLocation().Equals(TextLocation, 0.0001f);

    LabelComponent->SetWidgetSpace(EWidgetSpace::World);
    LabelComponent->SetDrawAtDesiredSize(false);
    LabelComponent->SetDrawSize(FaceLabelDrawSize);
    LabelComponent->SetPivot(FVector2D(0.5f, 0.5f));
    LabelComponent->SetTwoSided(true);
    LabelComponent->SetBlendMode(EWidgetBlendMode::Transparent);
    LabelComponent->SetCollisionEnabled(ECollisionEnabled::NoCollision);
    LabelComponent->SetGenerateOverlapEvents(false);
    LabelComponent->SetWindowFocusable(false);
    LabelComponent->SetEditTimeUsable(true);
    LabelComponent->SetTickMode(ETickMode::Disabled);
    LabelComponent->SetTickWhenOffscreen(false);
    LabelComponent->SetManuallyRedraw(true);
    LabelComponent->SetRedrawTime(0.0f);
    LabelComponent->SetCastShadow(false);
    LabelComponent->SetVisibility(true, true);
    LabelComponent->SetHiddenInGame(false, true);
    LabelComponent->SetRelativeLocation(TextLocation);
    LabelComponent->SetRelativeRotation(FRotator(0.0f, 90.0f, 0.0f));
    LabelComponent->SetRelativeScale3D(FVector(FaceLabelWorldScale));
    LabelComponent->SetTranslucentSortPriority(1000);

    if (!LabelComponent->IsRegistered())
    {
        LabelComponent->RegisterComponent();
    }

    // Keep the existing local facing direction, then tilt the complete widget
    // around UE world Z. AddWorldRotation makes the 7.5 degree offset
    // independent from the transient Control Rig shape actor's parent rotation.
    LabelComponent->AddWorldRotation(
        FRotator(0.0f, FaceLabelWorldZRotationDegrees, 0.0f));

    const bool bRefreshWidget = bComponentCreated || bComponentChanged ||
        !LabelComponent->GetSlateWidget().IsValid();
    if (bRefreshWidget)
    {
        FSlateFontInfo LabelFont = FAppStyle::GetFontStyle(TEXT("NormalFont"));
        LabelFont.Size = 30;
        LabelComponent->SetSlateWidget(
            SNew(SBox)
            .HAlign(HAlign_Center)
            .VAlign(VAlign_Center)
            [
                SNew(STextBlock)
                .Text(FText::FromString(Label))
                .Font(LabelFont)
                .ColorAndOpacity(FSlateColor(FLinearColor::White))
                .ShadowOffset(FVector2D(1.0f, 1.0f))
                .ShadowColorAndOpacity(FLinearColor(0.0f, 0.0f, 0.0f, 0.9f))
                .Justification(ETextJustify::Center)
            ]);
        LabelComponent->UpdateWidget();
        // UE5.8 still services RequestRenderUpdate when tick is disabled. The
        // label therefore renders once when created/reflowed instead of owning
        // a world-space Slate redraw every editor frame.
        LabelComponent->RequestRenderUpdate();
        LabelComponent->MarkRenderStateDirty();
    }
}
}

void FMMDFaceControlPanelVisualizer::Startup()
{
    if (TickerHandle.IsValid())
    {
        return;
    }
    ProcessedShapeActors.Reset();
    TickerHandle = FTSTicker::GetCoreTicker().AddTicker(
        FTickerDelegate::CreateStatic(&FMMDFaceControlPanelVisualizer::Tick), 0.5f);
}

void FMMDFaceControlPanelVisualizer::Shutdown()
{
    if (TickerHandle.IsValid())
    {
        FTSTicker::GetCoreTicker().RemoveTicker(TickerHandle);
        TickerHandle.Reset();
    }
    ProcessedShapeActors.Reset();
}

bool FMMDFaceControlPanelVisualizer::Tick(float /*DeltaTime*/)
{
    for (auto It = ProcessedShapeActors.CreateIterator(); It; ++It)
    {
        if (!It.Key().IsValid())
        {
            It.RemoveCurrent();
        }
    }

    for (TObjectIterator<AControlRigShapeActor> It; It; ++It)
    {
        AControlRigShapeActor* ShapeActor = *It;
        if (!IsValid(ShapeActor) || ShapeActor->HasAnyFlags(RF_ClassDefaultObject))
        {
            continue;
        }
        if (!IsMmdGeneratedControlRig(*ShapeActor))
        {
            // A shape actor may exist before ControlRig has been assigned. Do
            // not cache it until the generated-rig identity can be resolved.
            continue;
        }

        const TWeakObjectPtr<AControlRigShapeActor> WeakShapeActor(ShapeActor);
        const FProcessedShapeState* CachedState = ProcessedShapeActors.Find(WeakShapeActor);
        if (CachedState && CachedState->ControlRig.Get() == ShapeActor->ControlRig.Get() &&
            CachedState->ControlName == ShapeActor->ControlName)
        {
            continue;
        }

        // M2U editor controls are visualization geometry, not scene geometry.
        // Keeping them out of VSM/RT shadow passes avoids thousands of
        // non-Nanite shadow-marking jobs when a large expression panel is open.
        DisableMmdShapeShadows(*ShapeActor);

        FString Label;
        if (ExtractFaceLabel(*ShapeActor, Label))
        {
            const int32 Column = FaceLabelColumnFromControlName(*ShapeActor);
            EnsureFaceLabel(*ShapeActor, Label, FaceLabelTextLocation(Column));
            SetFaceLabelComponentVisible(*ShapeActor, true);
        }

        FProcessedShapeState& State = ProcessedShapeActors.FindOrAdd(WeakShapeActor);
        State.ControlRig = ShapeActor->ControlRig.Get();
        State.ControlName = ShapeActor->ControlName;
    }
    return true;
}
