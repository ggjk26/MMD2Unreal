#include "Export/MMDVmdExportTool.h"

#include "Animation/AnimSequence.h"
#include "Camera/CameraActor.h"
#include "Components/SceneComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "ContentBrowserMenuContexts.h"
#include "DesktopPlatformModule.h"
#include "Engine/SkeletalMesh.h"
#include "Export/MMDCharacterVmdExporter.h"
#include "Export/MMDVmdCameraExportTool.h"
#include "Framework/Application/SlateApplication.h"
#include "Framework/MultiBox/MultiBoxBuilder.h"
#include "GameFramework/Actor.h"
#include "IDesktopPlatform.h"
#include "Import/MMDLocalization.h"
#include "ISequencerModule.h"
#include "LevelSequence.h"
#include "LevelSequenceEditorBlueprintLibrary.h"
#include "Misc/MessageDialog.h"
#include "Misc/Paths.h"
#include "Model/MMDModelData.h"
#include "Modules/ModuleManager.h"
#include "MovieScene.h"
#include "MovieSceneBinding.h"
#include "MovieSceneObjectBindingID.h"
#include "MovieScenePossessable.h"
#include "MovieSceneSequenceID.h"
#include "MovieSceneSpawnable.h"
#include "Styling/SlateIconFinder.h"
#include "Styling/SlateColor.h"
#include "ToolMenus.h"
#include "ToolMenuSection.h"
#include "Toolkits/AssetEditorToolkit.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Input/SCheckBox.h"
#include "Widgets/Input/SComboBox.h"
#include "Widgets/Input/SEditableTextBox.h"
#include "Widgets/Input/SNumericEntryBox.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/Layout/SExpandableArea.h"
#include "Widgets/Layout/SScrollBox.h"
#include "Widgets/Layout/SSeparator.h"
#include "Widgets/Layout/SUniformGridPanel.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/SWindow.h"
#include "Widgets/Text/STextBlock.h"

DEFINE_LOG_CATEGORY_STATIC(LogMMD2UnrealVmdExport, Log, All);

namespace
{
FMovieSceneObjectBindingID MakeRootBindingId(const FGuid& Guid)
{
    return FMovieSceneObjectBindingID(UE::MovieScene::FFixedObjectBindingID(Guid, MovieSceneSequenceID::Root));
}

USkeletalMeshComponent* ResolveSkeletalComponent(const TArray<UObject*>& BoundObjects)
{
    for (UObject* Object : BoundObjects)
    {
        if (USkeletalMeshComponent* Skeletal = Cast<USkeletalMeshComponent>(Object)) return Skeletal;
        if (AActor* Actor = Cast<AActor>(Object))
        {
            if (USkeletalMeshComponent* Skeletal = Actor->FindComponentByClass<USkeletalMeshComponent>()) return Skeletal;
        }
        if (USceneComponent* Component = Cast<USceneComponent>(Object))
        {
            if (AActor* Owner = Component->GetOwner())
            {
                if (USkeletalMeshComponent* Skeletal = Owner->FindComponentByClass<USkeletalMeshComponent>()) return Skeletal;
            }
        }
    }
    return nullptr;
}

bool ResolveActorBindingName(UMovieScene& MovieScene, const FGuid& Guid, FString& OutName)
{
    const TArray<UObject*> BoundObjects = ULevelSequenceEditorBlueprintLibrary::GetBoundObjects(MakeRootBindingId(Guid));
    for (UObject* Object : BoundObjects)
    {
        if (const AActor* Actor = Cast<AActor>(Object))
        {
            OutName = Actor->GetActorLabel();
            return true;
        }
        if (const USceneComponent* Component = Cast<USceneComponent>(Object))
        {
            if (const AActor* Owner = Component->GetOwner())
            {
                OutName = Owner->GetActorLabel();
                return true;
            }
        }
    }
    if (FMovieSceneSpawnable* Spawnable = MovieScene.FindSpawnable(Guid))
    {
        if (Cast<AActor>(Spawnable->GetObjectTemplate()))
        {
            OutName = Spawnable->GetName();
            return true;
        }
    }
    if (FMovieScenePossessable* Possessable = MovieScene.FindPossessable(Guid))
    {
        if (const UClass* PossessedClass = Possessable->GetPossessedObjectClass(); PossessedClass && PossessedClass->IsChildOf(AActor::StaticClass()))
        {
            OutName = Possessable->GetName();
            return true;
        }
    }
    return false;
}

USkeletalMesh* ResolveBindingMesh(UMovieScene& MovieScene, const FGuid& Guid)
{
    const TArray<UObject*> BoundObjects = ULevelSequenceEditorBlueprintLibrary::GetBoundObjects(MakeRootBindingId(Guid));
    if (USkeletalMeshComponent* Skeletal = ResolveSkeletalComponent(BoundObjects)) return Skeletal->GetSkeletalMeshAsset();
    if (FMovieSceneSpawnable* Spawnable = MovieScene.FindSpawnable(Guid))
    {
        if (AActor* Actor = Cast<AActor>(Spawnable->GetObjectTemplate()))
        {
            if (USkeletalMeshComponent* Skeletal = Actor->FindComponentByClass<USkeletalMeshComponent>()) return Skeletal->GetSkeletalMeshAsset();
        }
    }
    return nullptr;
}

struct FBindingOption
{
    FGuid Guid;
    FString Label;
    TWeakObjectPtr<USkeletalMesh> SkeletalMesh;
};

struct FReferenceSourceOption { EMMDCharacterReferenceSource Value; FText Label; };
struct FReferenceEvaluationOption { EMMDCharacterReferenceEvaluation Value; FText Label; };
struct FFrameRangeOption { EMMDCharacterFrameRangeMode Value; FText Label; };
struct FKeyGenerationOption
{
    EMMDCharacterKeyGenerationAlgorithm Value;
    FText Label;
    double EstimateMultiplier = 1.0;
};
struct FBoneGroupOption { FText Label; TArray<FName> BoneNames; bool bChecked = true; };

bool ShouldDefaultSelectBoneGroup(const FString& GroupName)
{
    static const TCHAR* DefaultExcludedTexts[] = {
        TEXT("发"),
        TEXT("髪"),
        TEXT("skirt"),
        TEXT("物理"),
        TEXT("スカート"),
        TEXT("ダミー"),
        TEXT("physic")
    };
    for (const TCHAR* ExcludedText : DefaultExcludedTexts)
    {
        if (GroupName.Contains(ExcludedText, ESearchCase::IgnoreCase)) return false;
    }
    return true;
}

class SMMDCharacterVmdExportDialog final : public SCompoundWidget
{
public:
    SLATE_BEGIN_ARGS(SMMDCharacterVmdExportDialog) {}
    SLATE_END_ARGS()

    void Construct(const FArguments&, ULevelSequence* InLevelSequence, UAnimSequence* InAnimationSequence, TSharedRef<SWindow> InParentWindow)
    {
        LevelSequence = InLevelSequence;
        AnimationSequence = InAnimationSequence;
        ParentWindow = InParentWindow;
        BuildSourceOptions();
        ChildSlot
        [
            SNew(SBorder).Padding(14.0f)
            [
                SNew(SVerticalBox)
                + SVerticalBox::Slot().AutoHeight().Padding(0.0f, 0.0f, 0.0f, 8.0f)
                [
                    SNew(STextBlock)
                    .Text_Lambda([this]()
                    {
                        return LevelSequence.IsValid()
                            ? MMDLoc::Text(TEXT("VmdCharacterExport_SequencerDescription"))
                            : MMDLoc::Text(TEXT("VmdCharacterExport_AnimationDescription"));
                    }).AutoWrapText(true)
                ]
                + SVerticalBox::Slot().AutoHeight()[SNew(SSeparator)]
                + SVerticalBox::Slot().FillHeight(1.0f).Padding(0.0f, 10.0f)
                [SNew(SScrollBox) + SScrollBox::Slot()[BuildSettingsPanel()]]
                + SVerticalBox::Slot().AutoHeight().Padding(0.0f, 8.0f, 0.0f, 0.0f)
                [
                    SNew(SUniformGridPanel).SlotPadding(FMargin(4.0f, 0.0f))
                    + SUniformGridPanel::Slot(0, 0)[SNew(SButton).Text(MMDLoc::Text(TEXT("CancelButton"))).OnClicked(this, &SMMDCharacterVmdExportDialog::OnCancel)]
                    + SUniformGridPanel::Slot(1, 0)[SNew(SButton).Text(MMDLoc::Text(TEXT("VmdExport_ExportButton"))).OnClicked(this, &SMMDCharacterVmdExportDialog::OnExport)]
                ]
            ]
        ];
        if (CharacterCombo.IsValid() && SelectedCharacter.IsValid()) CharacterCombo->SetSelectedItem(SelectedCharacter);
        if (ReferenceCombo.IsValid() && SelectedReference.IsValid()) ReferenceCombo->SetSelectedItem(SelectedReference);
        if (ReferenceSourceCombo.IsValid() && SelectedReferenceSource.IsValid()) ReferenceSourceCombo->SetSelectedItem(SelectedReferenceSource);
        if (ReferenceEvaluationCombo.IsValid() && SelectedReferenceEvaluation.IsValid()) ReferenceEvaluationCombo->SetSelectedItem(SelectedReferenceEvaluation);
        if (FrameRangeCombo.IsValid() && SelectedFrameRange.IsValid()) FrameRangeCombo->SetSelectedItem(SelectedFrameRange);
        if (KeyGenerationCombo.IsValid() && SelectedKeyGeneration.IsValid()) KeyGenerationCombo->SetSelectedItem(SelectedKeyGeneration);
        RefreshGroupHost();
    }

private:
    bool IsSequencerSource() const { return LevelSequence.IsValid(); }

    void BuildSourceOptions()
    {
        ReferenceSourceOptions = {
            MakeShared<FReferenceSourceOption>(FReferenceSourceOption{ EMMDCharacterReferenceSource::ActorTransform, MMDLoc::Text(TEXT("VmdExport_ActorTransform")) }),
            MakeShared<FReferenceSourceOption>(FReferenceSourceOption{ EMMDCharacterReferenceSource::ComponentTransform, MMDLoc::Text(TEXT("VmdExport_ComponentTransform")) }),
            MakeShared<FReferenceSourceOption>(FReferenceSourceOption{ EMMDCharacterReferenceSource::BoneOrSocketTransform, MMDLoc::Text(TEXT("VmdExport_BoneSocketTransform")) }) };
        SelectedReferenceSource = ReferenceSourceOptions[0];
        ReferenceEvaluationOptions = {
            MakeShared<FReferenceEvaluationOption>(FReferenceEvaluationOption{ EMMDCharacterReferenceEvaluation::LockAtExportStart, MMDLoc::Text(TEXT("VmdExport_LockAtExportStart")) }),
            MakeShared<FReferenceEvaluationOption>(FReferenceEvaluationOption{ EMMDCharacterReferenceEvaluation::FollowEveryFrame, MMDLoc::Text(TEXT("VmdExport_FollowEveryFrame")) }) };
        SelectedReferenceEvaluation = ReferenceEvaluationOptions[0];
        FrameRangeOptions = {
            MakeShared<FFrameRangeOption>(FFrameRangeOption{ EMMDCharacterFrameRangeMode::SequencerPlaybackRange, MMDLoc::Text(TEXT("VmdExport_CurrentSequencerRange")) }),
            MakeShared<FFrameRangeOption>(FFrameRangeOption{ EMMDCharacterFrameRangeMode::CustomRange, MMDLoc::Text(TEXT("VmdExport_CustomRange")) }) };
        SelectedFrameRange = FrameRangeOptions[0];
        KeyGenerationOptions = {
            MakeShared<FKeyGenerationOption>(FKeyGenerationOption{
                EMMDCharacterKeyGenerationAlgorithm::RedialCFit,
                MMDLoc::Text(TEXT("VmdCharacterExport_CurveFittingSolver")), 5.0 }),
            MakeShared<FKeyGenerationOption>(FKeyGenerationOption{
                EMMDCharacterKeyGenerationAlgorithm::StandardInterpolation,
                MMDLoc::Text(TEXT("VmdCharacterExport_FastLinearInterpolation")), 1.0 }),
            MakeShared<FKeyGenerationOption>(FKeyGenerationOption{
                EMMDCharacterKeyGenerationAlgorithm::FullFrames,
                MMDLoc::Text(TEXT("VmdCharacterExport_CompletePerFrameBaking")), 3.0 }) };
        SelectedKeyGeneration = IsSequencerSource()
            ? KeyGenerationOptions[0]
            : KeyGenerationOptions[1];
        if (LevelSequence.IsValid() && LevelSequence->GetMovieScene())
        {
            UMovieScene& MovieScene = *LevelSequence->GetMovieScene();
            for (const FMovieSceneBinding& Binding : static_cast<const UMovieScene&>(MovieScene).GetBindings())
            {
                FString Name;
                if (!ResolveActorBindingName(MovieScene, Binding.GetObjectGuid(), Name)) continue;
                TSharedPtr<FBindingOption> Reference = MakeShared<FBindingOption>();
                Reference->Guid = Binding.GetObjectGuid();
                Reference->Label = Name;
                ReferenceOptions.Add(Reference);
                if (USkeletalMesh* Mesh = ResolveBindingMesh(MovieScene, Binding.GetObjectGuid()))
                {
                    TSharedPtr<FBindingOption> Character = MakeShared<FBindingOption>();
                    Character->Guid = Binding.GetObjectGuid();
                    Character->Label = Name;
                    Character->SkeletalMesh = Mesh;
                    CharacterOptions.Add(Character);
                }
            }
            if (!CharacterOptions.IsEmpty())
            {
                SelectedCharacter = CharacterOptions[0];
                for (const TSharedPtr<FBindingOption>& Reference : ReferenceOptions)
                {
                    if (Reference.IsValid() && Reference->Guid == SelectedCharacter->Guid)
                    {
                        SelectedReference = Reference;
                        break;
                    }
                }
                ResolveModelDataForCurrentSource();
            }
        }
        else if (AnimationSequence.IsValid())
        {
            if (USkeletalMesh* Mesh = AnimationSequence->GetPreviewMesh())
            {
                AnimationMesh = Mesh;
                ResolveModelDataForCurrentSource();
            }
        }
    }

    void ResolveModelDataForCurrentSource()
    {
        ModelData.Reset();
        ModelDataWarnings.Reset();
        USkeletalMesh* Mesh = IsSequencerSource() ? (SelectedCharacter.IsValid() ? SelectedCharacter->SkeletalMesh.Get() : nullptr) : AnimationMesh.Get();
        if (Mesh) ModelData = FMMDModelDataUtils::FindOrCreateForMesh(*Mesh, ModelDataWarnings);
        RebuildGroupOptions();
        RefreshGroupHost();
    }

    void RebuildGroupOptions()
    {
        GroupOptions.Reset();
        UMMDModelData* Data = ModelData.Get();
        if (!Data) return;
        for (const FMMDModelBoneGroup& Group : Data->SourceDisplayFrames)
        {
            if (Group.BoneNames.IsEmpty()) continue;
            TSharedPtr<FBoneGroupOption> Option = MakeShared<FBoneGroupOption>();
            const FString DisplayName = Group.GroupNameJP.IsEmpty() ? Group.GroupNameEN : Group.GroupNameJP;
            Option->Label = FText::FromString(TEXT("[PMX] ") + DisplayName);
            Option->BoneNames = Group.BoneNames;
            Option->bChecked =
                !Group.GroupNameJP.Equals(TEXT("その他"), ESearchCase::CaseSensitive) &&
                !Group.GroupNameEN.Equals(TEXT("Other"), ESearchCase::IgnoreCase) &&
                !Group.GroupNameEN.Equals(TEXT("Others"), ESearchCase::IgnoreCase) &&
                ShouldDefaultSelectBoneGroup(Group.GroupNameJP + TEXT(" ") + Group.GroupNameEN);
            GroupOptions.Add(Option);
        }
        for (const FMMDUserBoneGroup& Group : Data->UserBoneGroups)
        {
            if (Group.BoneNames.IsEmpty()) continue;
            TSharedPtr<FBoneGroupOption> Option = MakeShared<FBoneGroupOption>();
            Option->Label = FText::FromString(TEXT("[User] ") + (Group.GroupName.IsNone() ? MMDLoc::String(TEXT("VmdCharacterExport_Unnamed")) : Group.GroupName.ToString()));
            Option->BoneNames = Group.BoneNames;
            Option->bChecked = ShouldDefaultSelectBoneGroup(Group.GroupName.ToString());
            GroupOptions.Add(Option);
        }
        TSet<FName> Unclassified;
        Data->GetUnclassifiedBones(Unclassified);
        if (!Unclassified.IsEmpty())
        {
            TSharedPtr<FBoneGroupOption> Option = MakeShared<FBoneGroupOption>();
            Option->Label = MMDLoc::Text(TEXT("VmdCharacterExport_Unclassified"));
            for (const FMMDModelBoneData& Bone : Data->Bones) if (Unclassified.Contains(Bone.AssetName)) Option->BoneNames.Add(Bone.AssetName);
            Option->bChecked = false;
            GroupOptions.Add(Option);
        }
        if (GroupOptions.IsEmpty() && !Data->Bones.IsEmpty())
        {
            TSharedPtr<FBoneGroupOption> Option = MakeShared<FBoneGroupOption>();
            Option->Label = MMDLoc::Text(TEXT("VmdCharacterExport_AllBones"));
            for (const FMMDModelBoneData& Bone : Data->Bones) Option->BoneNames.Add(Bone.AssetName);
            GroupOptions.Add(Option);
        }
    }

    void RefreshGroupHost()
    {
        if (GroupHost.IsValid()) GroupHost->SetContent(BuildGroupList());
    }

    TSharedRef<SWidget> BuildGroupList()
    {
        TSharedRef<SVerticalBox> Box = SNew(SVerticalBox);
        if (GroupOptions.IsEmpty())
        {
            Box->AddSlot().AutoHeight()[SNew(STextBlock).Text(MMDLoc::Text(TEXT("VmdCharacterExport_NoGroupData"))).AutoWrapText(true)];
            return Box;
        }
        for (const TSharedPtr<FBoneGroupOption>& Option : GroupOptions)
        {
            Box->AddSlot().AutoHeight().Padding(0.0f, 2.0f)
            [
                SNew(SCheckBox)
                .IsChecked_Lambda([Option]() { return Option.IsValid() && Option->bChecked ? ECheckBoxState::Checked : ECheckBoxState::Unchecked; })
                .OnCheckStateChanged_Lambda([Option](ECheckBoxState State) { if (Option.IsValid()) Option->bChecked = State == ECheckBoxState::Checked; })
                [SNew(STextBlock).Text(Option.IsValid() ? Option->Label : FText::GetEmpty())]
            ];
        }
        return Box;
    }

    TSharedRef<SWidget> BuildSettingsPanel()
    {
        TSharedRef<SVerticalBox> Panel = SNew(SVerticalBox);
        if (IsSequencerSource())
        {
            Panel->AddSlot().AutoHeight().Padding(0.0f, 3.0f)[MakeRow(MMDLoc::Text(TEXT("VmdCharacterExport_Character")), SAssignNew(CharacterCombo, SComboBox<TSharedPtr<FBindingOption>>).OptionsSource(&CharacterOptions).OnGenerateWidget_Lambda([](TSharedPtr<FBindingOption> Item) { return SNew(STextBlock).Text(Item.IsValid() ? FText::FromString(Item->Label) : FText::GetEmpty()); }).OnSelectionChanged_Lambda([this](TSharedPtr<FBindingOption> Item, ESelectInfo::Type) { SelectedCharacter = Item; if (Item.IsValid()) { for (const TSharedPtr<FBindingOption>& Reference : ReferenceOptions) { if (Reference.IsValid() && Reference->Guid == Item->Guid) { SelectedReference = Reference; if (ReferenceCombo.IsValid()) ReferenceCombo->SetSelectedItem(Reference); break; } } } ResolveModelDataForCurrentSource(); })[SNew(STextBlock).Text_Lambda([this]() { return SelectedCharacter.IsValid() ? FText::FromString(SelectedCharacter->Label) : MMDLoc::Text(TEXT("VmdCharacterExport_SelectCharacter")); })])];
            Panel->AddSlot().AutoHeight().Padding(0.0f, 3.0f)[MakeRow(MMDLoc::Text(TEXT("VmdCharacterExport_ReferenceActor")), SAssignNew(ReferenceCombo, SComboBox<TSharedPtr<FBindingOption>>).OptionsSource(&ReferenceOptions).OnGenerateWidget_Lambda([](TSharedPtr<FBindingOption> Item) { return SNew(STextBlock).Text(Item.IsValid() ? FText::FromString(Item->Label) : FText::GetEmpty()); }).OnSelectionChanged_Lambda([this](TSharedPtr<FBindingOption> Item, ESelectInfo::Type) { SelectedReference = Item; })[SNew(STextBlock).Text_Lambda([this]() { return SelectedReference.IsValid() ? FText::FromString(SelectedReference->Label) : FText::GetEmpty(); })])];
            Panel->AddSlot().AutoHeight().Padding(0.0f, 3.0f)[MakeRow(MMDLoc::Text(TEXT("VmdCharacterExport_ReferenceSource")), SAssignNew(ReferenceSourceCombo, SComboBox<TSharedPtr<FReferenceSourceOption>>).OptionsSource(&ReferenceSourceOptions).OnGenerateWidget_Lambda([](TSharedPtr<FReferenceSourceOption> Item) { return SNew(STextBlock).Text(Item.IsValid() ? Item->Label : FText::GetEmpty()); }).OnSelectionChanged_Lambda([this](TSharedPtr<FReferenceSourceOption> Item, ESelectInfo::Type) { SelectedReferenceSource = Item; })[SNew(STextBlock).Text_Lambda([this]() { return SelectedReferenceSource.IsValid() ? SelectedReferenceSource->Label : FText::GetEmpty(); })])];
            Panel->AddSlot().AutoHeight().Padding(0.0f, 3.0f)[SNew(SBox).Visibility_Lambda([this]() { return SelectedReferenceSource.IsValid() && SelectedReferenceSource->Value != EMMDCharacterReferenceSource::ActorTransform ? EVisibility::Visible : EVisibility::Collapsed; })[MakeRow(MMDLoc::Text(TEXT("VmdExport_ComponentBoneSocket")), SNew(SEditableTextBox).Text(FText::FromString(ReferenceComponentOrBoneName)).OnTextChanged_Lambda([this](const FText& Text) { ReferenceComponentOrBoneName = Text.ToString(); }))]];
            Panel->AddSlot().AutoHeight().Padding(0.0f, 3.0f)[MakeRow(MMDLoc::Text(TEXT("VmdCharacterExport_ReferenceEvaluation")), SAssignNew(ReferenceEvaluationCombo, SComboBox<TSharedPtr<FReferenceEvaluationOption>>).OptionsSource(&ReferenceEvaluationOptions).OnGenerateWidget_Lambda([](TSharedPtr<FReferenceEvaluationOption> Item) { return SNew(STextBlock).Text(Item.IsValid() ? Item->Label : FText::GetEmpty()); }).OnSelectionChanged_Lambda([this](TSharedPtr<FReferenceEvaluationOption> Item, ESelectInfo::Type) { SelectedReferenceEvaluation = Item; })[SNew(STextBlock).Text_Lambda([this]() { return SelectedReferenceEvaluation.IsValid() ? SelectedReferenceEvaluation->Label : FText::GetEmpty(); })])];
            Panel->AddSlot().AutoHeight().Padding(0.0f, 3.0f)[MakeRow(MMDLoc::Text(TEXT("VmdExport_FrameRange")), SAssignNew(FrameRangeCombo, SComboBox<TSharedPtr<FFrameRangeOption>>).OptionsSource(&FrameRangeOptions).OnGenerateWidget_Lambda([](TSharedPtr<FFrameRangeOption> Item) { return SNew(STextBlock).Text(Item.IsValid() ? Item->Label : FText::GetEmpty()); }).OnSelectionChanged_Lambda([this](TSharedPtr<FFrameRangeOption> Item, ESelectInfo::Type) { SelectedFrameRange = Item; })[SNew(STextBlock).Text_Lambda([this]() { return SelectedFrameRange.IsValid() ? SelectedFrameRange->Label : FText::GetEmpty(); })])];
            Panel->AddSlot().AutoHeight().Padding(0.0f, 3.0f)[SNew(SBox).Visibility_Lambda([this]() { return SelectedFrameRange.IsValid() && SelectedFrameRange->Value == EMMDCharacterFrameRangeMode::CustomRange ? EVisibility::Visible : EVisibility::Collapsed; })[MakeRow(MMDLoc::Text(TEXT("VmdExport_CustomFrameRange")), BuildCustomFrameRangeInput())]];
        }
        else
        {
            Panel->AddSlot().AutoHeight().Padding(0.0f, 3.0f)[MakeRow(MMDLoc::Text(TEXT("VmdCharacterExport_Animation")), SNew(STextBlock).Text(AnimationSequence.IsValid() ? FText::FromString(AnimationSequence->GetName()) : FText::GetEmpty()))];
        }
        Panel->AddSlot().AutoHeight().Padding(0.0f, 3.0f)
        [
            MakeRow(
                MMDLoc::Text(TEXT("VmdCharacterExport_KeyGenerationAlgorithm")),
                SAssignNew(KeyGenerationCombo, SComboBox<TSharedPtr<FKeyGenerationOption>>)
                .OptionsSource(&KeyGenerationOptions)
                .OnGenerateWidget_Lambda([](TSharedPtr<FKeyGenerationOption> Item)
                {
                    return SNew(STextBlock).Text(Item.IsValid() ? Item->Label : FText::GetEmpty());
                })
                .OnSelectionChanged_Lambda([this](TSharedPtr<FKeyGenerationOption> Item, ESelectInfo::Type)
                {
                    SelectedKeyGeneration = Item;
                })
                [
                    SNew(STextBlock).Text_Lambda([this]()
                    {
                        return SelectedKeyGeneration.IsValid()
                            ? SelectedKeyGeneration->Label
                            : FText::GetEmpty();
                    })
                ])
        ];
        Panel->AddSlot().AutoHeight().Padding(0.0f, 8.0f, 0.0f, 3.0f)
        [
            SNew(SBox)
            .Visibility_Lambda([this]()
            {
                return SelectedKeyGeneration.IsValid() &&
                    SelectedKeyGeneration->Value == EMMDCharacterKeyGenerationAlgorithm::RedialCFit
                    ? EVisibility::Visible
                    : EVisibility::Collapsed;
            })
            [
                SNew(SExpandableArea)
                .InitiallyCollapsed(true)
                .AreaTitle(MMDLoc::Text(TEXT("VmdCharacterExport_Advanced")))
                .Padding(FMargin(4.0f, 2.0f))
                .BodyContent()
                [
                    BuildAdvancedSettings()
                ]
            ]
        ];
        Panel->AddSlot().AutoHeight().Padding(0.0f, 10.0f, 0.0f, 3.0f)
        [
            SNew(SBorder).Padding(8.0f)
            [
                SNew(SVerticalBox)
                + SVerticalBox::Slot().AutoHeight()
                [
                    SNew(STextBlock)
                    .Text_Lambda([this]() { return BuildWorkEstimateText(); })
                    .AutoWrapText(true)
                ]
                + SVerticalBox::Slot().AutoHeight().Padding(0.0f, 4.0f, 0.0f, 0.0f)
                [
                    SNew(STextBlock)
                    .Visibility_Lambda([this]()
                    {
                        return SelectedKeyGeneration.IsValid() &&
                            SelectedKeyGeneration->Value == EMMDCharacterKeyGenerationAlgorithm::RedialCFit
                            ? EVisibility::Visible
                            : EVisibility::Collapsed;
                    })
                    .Text_Lambda([this]() { return BuildEstimatedDeviationText(); })
                    .ColorAndOpacity_Lambda([this]()
                    {
                        return EstimateMaximumDeviationPercent() > 5.0
                            ? FSlateColor(FLinearColor(0.90f, 0.05f, 0.05f))
                            : FSlateColor::UseForeground();
                    })
                ]
            ]
        ];
        Panel->AddSlot().AutoHeight().Padding(0.0f, 8.0f, 0.0f, 3.0f)[SNew(STextBlock).Text(MMDLoc::Text(TEXT("VmdCharacterExport_BoneGroups")))];
        Panel->AddSlot().AutoHeight().Padding(8.0f, 0.0f, 0.0f, 6.0f)[SAssignNew(GroupHost, SBox)[BuildGroupList()]];
        Panel->AddSlot().AutoHeight().Padding(0.0f, 3.0f)[SNew(SCheckBox).IsChecked_Lambda([this]() { return bIncludePhysicsBones ? ECheckBoxState::Checked : ECheckBoxState::Unchecked; }).OnCheckStateChanged_Lambda([this](ECheckBoxState State) { bIncludePhysicsBones = State == ECheckBoxState::Checked; })[SNew(STextBlock).Text(MMDLoc::Text(TEXT("VmdCharacterExport_IncludePhysicsBones"))).ToolTipText(MMDLoc::Text(TEXT("VmdCharacterExport_ExcludePhysicsBonesTooltip")))]];
        Panel->AddSlot().AutoHeight().Padding(0.0f, 3.0f)[SNew(SCheckBox).IsChecked_Lambda([this]() { return bIncludeMorphs ? ECheckBoxState::Checked : ECheckBoxState::Unchecked; }).OnCheckStateChanged_Lambda([this](ECheckBoxState State) { bIncludeMorphs = State == ECheckBoxState::Checked; })[SNew(STextBlock).Text(MMDLoc::Text(TEXT("VmdCharacterExport_IncludeMorphMotion")))]];

        Panel->AddSlot().AutoHeight().Padding(0.0f, 3.0f)[SNew(SCheckBox).IsChecked_Lambda([this]() { return bIncludeBodyDisplacementBones ? ECheckBoxState::Checked : ECheckBoxState::Unchecked; }).OnCheckStateChanged_Lambda([this](ECheckBoxState State) { bIncludeBodyDisplacementBones = State == ECheckBoxState::Checked; })[SNew(STextBlock).Text(MMDLoc::Text(TEXT("VmdCharacterExport_IncludeDisplacementBones"))).ToolTipText(MMDLoc::Text(TEXT("VmdCharacterExport_IncludeDisplacementBonesTooltip")))]];
        Panel->AddSlot().AutoHeight().Padding(0.0f, 8.0f, 0.0f, 3.0f)[SNew(STextBlock).Text_Lambda([this]() { if (ModelData.IsValid()) return FText::Format(MMDLoc::Text(TEXT("VmdCharacterExport_ModelData")), FText::FromString(ModelData->GetName())); return MMDLoc::Text(TEXT("VmdCharacterExport_ModelDataUnavailable")); }).AutoWrapText(true)];
        return Panel;
    }

    TSharedRef<SWidget> BuildAdvancedSettings()
    {
        return SNew(SVerticalBox)
            + SVerticalBox::Slot().AutoHeight().Padding(0.0f, 3.0f)[MakeRow(
                MMDLoc::Text(TEXT("VmdCharacterExport_PositionTolerance")),
                SNew(SNumericEntryBox<double>)
                .MinValue(0.01).MaxValue(10.0)
                .Value_Lambda([this]() -> TOptional<double> { return PositionToleranceCm; })
                .OnValueChanged_Lambda([this](double Value) { PositionToleranceCm = FMath::Clamp(Value, 0.01, 10.0); }))]
            + SVerticalBox::Slot().AutoHeight().Padding(0.0f, 3.0f)[MakeRow(
                MMDLoc::Text(TEXT("VmdCharacterExport_RotationTolerance")),
                SNew(SNumericEntryBox<double>)
                .MinValue(0.01).MaxValue(10.0)
                .Value_Lambda([this]() -> TOptional<double> { return RotationToleranceDegrees; })
                .OnValueChanged_Lambda([this](double Value) { RotationToleranceDegrees = FMath::Clamp(Value, 0.01, 10.0); }))]
            + SVerticalBox::Slot().AutoHeight().Padding(0.0f, 3.0f)[MakeRow(
                MMDLoc::Text(TEXT("VmdCharacterExport_MorphTolerance")),
                SNew(SNumericEntryBox<double>)
                .MinValue(0.0001).MaxValue(0.25)
                .Value_Lambda([this]() -> TOptional<double> { return MorphTolerance; })
                .OnValueChanged_Lambda([this](double Value) { MorphTolerance = FMath::Clamp(Value, 0.0001, 0.25); }))]
            + SVerticalBox::Slot().AutoHeight().Padding(0.0f, 3.0f)[MakeRow(
                MMDLoc::Text(TEXT("VmdCharacterExport_MorphZeroThreshold")),
                SNew(SNumericEntryBox<double>)
                .MinValue(0.0).MaxValue(0.10)
                .Value_Lambda([this]() -> TOptional<double> { return MorphZeroThreshold; })
                .OnValueChanged_Lambda([this](double Value) { MorphZeroThreshold = FMath::Clamp(Value, 0.0, 0.10); }))];
    }

    TSharedRef<SWidget> BuildCustomFrameRangeInput()
    {
        return SNew(SHorizontalBox)
            + SHorizontalBox::Slot().FillWidth(1.0f)[SNew(SNumericEntryBox<int32>).AllowSpin(true).Value_Lambda([this]() -> TOptional<int32> { return CustomStartFrame; }).OnValueChanged_Lambda([this](int32 Value) { CustomStartFrame = Value; })]
            + SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(8.0f, 0.0f)[SNew(STextBlock).Text(FText::FromString(TEXT("-")))]
            + SHorizontalBox::Slot().FillWidth(1.0f)[SNew(SNumericEntryBox<int32>).AllowSpin(true).Value_Lambda([this]() -> TOptional<int32> { return CustomEndFrame; }).OnValueChanged_Lambda([this](int32 Value) { CustomEndFrame = Value; })];
    }

    TSharedRef<SWidget> MakeRow(const FText& Label, TSharedRef<SWidget> ValueWidget)
    {
        return SNew(SHorizontalBox)
            + SHorizontalBox::Slot().FillWidth(0.42f).VAlign(VAlign_Center).Padding(0.0f, 0.0f, 10.0f, 0.0f)[SNew(STextBlock).Text(Label)]
            + SHorizontalBox::Slot().FillWidth(0.58f)[ValueWidget];
    }

    TArray<FName> BuildCandidateBoneNames() const
    {
        TSet<FName> Unique;
        for (const TSharedPtr<FBoneGroupOption>& Group : GroupOptions)
        {
            if (!Group.IsValid() || !Group->bChecked) continue;
            for (const FName BoneName : Group->BoneNames) Unique.Add(BoneName);
        }
        TArray<FName> Result;
        if (UMMDModelData* Data = ModelData.Get())
        {
            Result.Reserve(Unique.Num());
            for (const FMMDModelBoneData& Bone : Data->Bones) if (Unique.Contains(Bone.AssetName)) Result.Add(Bone.AssetName);
        }
        return Result;
    }

    int32 EstimateFrameCount() const
    {
        if (AnimationSequence.IsValid())
        {
            return FMath::Max(0, FMath::RoundToInt(AnimationSequence->GetPlayLength() * 30.0)) + 1;
        }
        if (!LevelSequence.IsValid() || !LevelSequence->GetMovieScene()) return 0;
        const UMovieScene& MovieScene = *LevelSequence->GetMovieScene();
        const TRange<FFrameNumber> PlaybackRange = MovieScene.GetPlaybackRange();
        if (!PlaybackRange.HasLowerBound() || !PlaybackRange.HasUpperBound()) return 0;
        const FFrameRate TickResolution = MovieScene.GetTickResolution();
        double StartSeconds = TickResolution.AsSeconds(PlaybackRange.GetLowerBoundValue());
        double EndSeconds = TickResolution.AsSeconds(PlaybackRange.GetUpperBoundValue());
        if (SelectedFrameRange.IsValid() &&
            SelectedFrameRange->Value == EMMDCharacterFrameRangeMode::CustomRange)
        {
            const FFrameRate DisplayRate = MovieScene.GetDisplayRate();
            const FFrameTime DisplayEnd = FFrameRate::TransformTime(
                FFrameTime(PlaybackRange.GetUpperBoundValue()), TickResolution, DisplayRate);
            const int32 LastReadableFrame = DisplayEnd.CeilToFrame().Value - 1;
            const int32 EffectiveEndFrame = CustomEndFrame == -1 ? LastReadableFrame : CustomEndFrame;
            StartSeconds = DisplayRate.AsSeconds(FFrameTime(FFrameNumber(CustomStartFrame)));
            EndSeconds = FMath::Min(
                DisplayRate.AsSeconds(FFrameTime(FFrameNumber(EffectiveEndFrame + 1))), EndSeconds);
        }
        return EndSeconds > StartSeconds
            ? FMath::Max(1, FMath::CeilToInt((EndSeconds - StartSeconds) * 30.0 - 1.0e-9))
            : 0;
    }

    int32 EstimateBoneCount() const
    {
        UMMDModelData* Data = ModelData.Get();
        USkeletalMesh* Mesh = IsSequencerSource()
            ? (SelectedCharacter.IsValid() ? SelectedCharacter->SkeletalMesh.Get() : nullptr)
            : AnimationMesh.Get();
        if (!Data || !Mesh) return 0;
        FMMDCharacterVmdExportSettings Settings;
        Settings.CandidateBoneNames = BuildCandidateBoneNames();
        Settings.bIncludePhysicsBones = bIncludePhysicsBones;
        Settings.bIncludeMorphs = bIncludeMorphs;
        Settings.bIncludeBodyDisplacementBones = bIncludeBodyDisplacementBones;
        return FMMDCharacterVmdExporter::EstimateParticipatingBoneCount(*Mesh, *Data, Settings);
    }

    FText BuildWorkEstimateText() const
    {
        const int32 BoneCount = EstimateBoneCount();
        const int32 FrameCount = EstimateFrameCount();
        const double EstimateMultiplier = SelectedKeyGeneration.IsValid()
            ? SelectedKeyGeneration->EstimateMultiplier
            : 1.0;
        const double EstimatedMinutes =
            static_cast<double>(BoneCount) * static_cast<double>(FrameCount) /
            650000.0 * EstimateMultiplier;
        FNumberFormattingOptions NumberOptions;
        NumberOptions.SetMinimumFractionalDigits(1);
        NumberOptions.SetMaximumFractionalDigits(1);
        FText ExportNote = FText::GetEmpty();
        if (SelectedKeyGeneration.IsValid())
        {
            switch (SelectedKeyGeneration->Value)
            {
            case EMMDCharacterKeyGenerationAlgorithm::RedialCFit:
                ExportNote = MMDLoc::Text(TEXT("VmdCharacterExport_RedialCFitNote"));
                break;
            case EMMDCharacterKeyGenerationAlgorithm::StandardInterpolation:
                ExportNote = MMDLoc::Text(TEXT("VmdCharacterExport_StandardInterpolationNote"));
                break;
            case EMMDCharacterKeyGenerationAlgorithm::FullFrames:
                ExportNote = MMDLoc::Text(TEXT("VmdCharacterExport_FullFramesNote"));
                break;
            }
        }
        return FText::Format(
            MMDLoc::Text(TEXT("VmdCharacterExport_WorkEstimate")),
            FText::AsNumber(BoneCount), FText::AsNumber(FrameCount),
            FText::AsNumber(EstimatedMinutes, &NumberOptions),
            ExportNote);
    }

    double EstimateMaximumDeviationPercent() const
    {
        // This is a deliberately conservative preview, not a result measured from
        // the exported motion. Each tolerance is normalized against a typical
        // perceptual range, then scaled by the expected curve-fit utilization.
        constexpr double TypicalPositionRangeCm = 10.0;
        constexpr double TypicalRotationRangeDegrees = 45.0;
        constexpr double ExpectedToleranceUtilization = 0.8;
        double MaximumNormalizedDeviation = FMath::Max(
            PositionToleranceCm / TypicalPositionRangeCm,
            RotationToleranceDegrees / TypicalRotationRangeDegrees);
        if (bIncludeMorphs)
        {
            MaximumNormalizedDeviation = FMath::Max3(
                MaximumNormalizedDeviation, MorphTolerance, MorphZeroThreshold);
        }
        return MaximumNormalizedDeviation * 100.0 * ExpectedToleranceUtilization;
    }

    FText BuildEstimatedDeviationText() const
    {
        FNumberFormattingOptions NumberOptions;
        NumberOptions.SetMinimumFractionalDigits(2);
        NumberOptions.SetMaximumFractionalDigits(2);
        return FText::Format(
            MMDLoc::Text(TEXT("VmdCharacterExport_EstimatedMaximumDeviation")),
            FText::AsNumber(EstimateMaximumDeviationPercent(), &NumberOptions));
    }

    FReply OnCancel()
    {
        if (TSharedPtr<SWindow> Window = ParentWindow.Pin()) Window->RequestDestroyWindow();
        return FReply::Handled();
    }

    FReply OnExport()
    {
        UMMDModelData* Data = ModelData.Get();
        if (!Data)
        {
            FString Detail;
            for (const FString& Warning : ModelDataWarnings) Detail += TEXT("\n- ") + Warning;
            FMessageDialog::Open(EAppMsgType::Ok, FText::FromString(MMDLoc::String(TEXT("VmdCharacterExport_ModelDataRequired")) + Detail));
            return FReply::Handled();
        }
        const TArray<FName> CandidateBones = BuildCandidateBoneNames();
        if (CandidateBones.IsEmpty())
        {
            FMessageDialog::Open(EAppMsgType::Ok, MMDLoc::Text(TEXT("VmdCharacterExport_SelectBoneGroup")));
            return FReply::Handled();
        }
        if (IsSequencerSource() && (!SelectedCharacter.IsValid() || !SelectedReference.IsValid() || !SelectedReferenceSource.IsValid() || !SelectedReferenceEvaluation.IsValid() || !SelectedFrameRange.IsValid()))
        {
            FMessageDialog::Open(EAppMsgType::Ok, MMDLoc::Text(TEXT("VmdCharacterExport_SelectCharacterSettings")));
            return FReply::Handled();
        }
        IDesktopPlatform* DesktopPlatform = FDesktopPlatformModule::Get();
        if (!DesktopPlatform) return FReply::Handled();
        const FString SourceName = IsSequencerSource() ? (SelectedCharacter.IsValid() ? SelectedCharacter->Label : TEXT("Character")) : (AnimationSequence.IsValid() ? AnimationSequence->GetName() : TEXT("Animation"));
        TArray<FString> Filenames;
        const void* ParentHandle = FSlateApplication::Get().FindBestParentWindowHandleForDialogs(ParentWindow.Pin());
        if (!DesktopPlatform->SaveFileDialog(ParentHandle, MMDLoc::String(TEXT("VmdCharacterExport_FileDialogTitle")), FPaths::ProjectSavedDir(), SourceName + TEXT(".vmd"), TEXT("VMD Motion (*.vmd)|*.vmd"), EFileDialogFlags::None, Filenames) || Filenames.IsEmpty()) return FReply::Handled();
        FMMDCharacterVmdExportSettings Settings;
        Settings.ModelData = Data;
        Settings.CandidateBoneNames = CandidateBones;
        Settings.bIncludePhysicsBones = bIncludePhysicsBones;
        Settings.bIncludeMorphs = bIncludeMorphs;
        Settings.bIncludeBodyDisplacementBones = bIncludeBodyDisplacementBones;
        Settings.KeyGenerationAlgorithm = SelectedKeyGeneration.IsValid()
            ? SelectedKeyGeneration->Value
            : EMMDCharacterKeyGenerationAlgorithm::StandardInterpolation;
        Settings.PositionToleranceCm = PositionToleranceCm;
        Settings.RotationToleranceDegrees = RotationToleranceDegrees;
        Settings.MorphTolerance = MorphTolerance;
        Settings.MorphZeroThreshold = MorphZeroThreshold;
        Settings.OutputFilename = Filenames[0];
        if (IsSequencerSource())
        {
            Settings.CharacterBinding = SelectedCharacter->Guid;
            Settings.ReferenceBinding = SelectedReference->Guid;
            Settings.ReferenceSource = SelectedReferenceSource->Value;
            Settings.ComponentOrBoneName = FName(*ReferenceComponentOrBoneName);
            Settings.ReferenceEvaluation = SelectedReferenceEvaluation->Value;
            Settings.FrameRangeMode = SelectedFrameRange->Value;
            Settings.CustomStartFrame = CustomStartFrame;
            Settings.CustomEndFrame = CustomEndFrame;
        }
        FMMDCharacterVmdExportReport Report;
        FString Error;
        const bool bSuccess = IsSequencerSource() ? FMMDCharacterVmdExporter::ExportSequencer(*LevelSequence.Get(), Settings, Report, Error) : FMMDCharacterVmdExporter::ExportAnimationSequence(*AnimationSequence.Get(), Settings, Report, Error);
        if (!bSuccess)
        {
            FMessageDialog::Open(EAppMsgType::Ok, FText::Format(MMDLoc::Text(TEXT("VmdCharacterExport_ExportFailed")), FText::FromString(Error)));
            return FReply::Handled();
        }
        for (const FString& Warning : Report.Warnings)
        {
            UE_LOG(LogMMD2UnrealVmdExport, Display, TEXT("Character VMD export information: %s"), *Warning);
        }
        UE_LOG(LogMMD2UnrealVmdExport, Display,
            TEXT("Character VMD export timings: samples=%.3fs reduction=%.3fs write=%.3fs total=%.3fs"),
            Report.SamplingSeconds, Report.ReductionSeconds, Report.WriteSeconds, Report.TotalSeconds);
        UE_LOG(LogMMD2UnrealVmdExport, Display,
            TEXT("Character VMD export diagnostics: displacementBones=%d addedDisplacementBones=%d excludedDisplacementBones=%d bonesWithoutTrack=%d staticIkControllers=%d"),
            Report.BodyDisplacementBoneCount, Report.AddedBodyDisplacementBoneCount,
            Report.ExcludedBodyDisplacementBoneCount, Report.NoTrackBoneCount, Report.StaticIkControllerCount);
        FString WarningList;
        if (!Report.Warnings.IsEmpty())
        {
            constexpr int32 MaxWarningsShown = 5;
            TArray<FString> Lines;
            for (int32 Index = 0; Index < FMath::Min(Report.Warnings.Num(), MaxWarningsShown); ++Index)
            {
                Lines.Add(TEXT("- ") + Report.Warnings[Index]);
            }
            if (Report.Warnings.Num() > MaxWarningsShown) Lines.Add(TEXT("- ..."));
            WarningList = FText::Format(
                MMDLoc::Text(TEXT("VmdCharacterExport_WarningList")),
                FText::FromString(FString::Join(Lines, TEXT("\n")))).ToString();
        }
        const FText InformationText = Report.Warnings.IsEmpty()
            ? FText::GetEmpty()
            : FText::FromString(FText::Format(
                MMDLoc::Text(TEXT("VmdCharacterExport_Warnings")),
                FText::AsNumber(Report.Warnings.Num())).ToString() + WarningList);
        const FString Summary = FText::Format(
            MMDLoc::Text(TEXT("VmdCharacterExport_Summary")),
            FText::FromString(Settings.OutputFilename),
            FText::AsNumber(Report.SampleCount),
            FText::AsNumber(Report.CandidateBoneCount),
            FText::AsNumber(Report.ExcludedPhysicsBoneCount),
            FText::AsNumber(Report.ExportedBoneCount),
            FText::AsNumber(Report.BoneKeyCount),
            FText::AsNumber(Report.MorphKeyCount),
            InformationText).ToString();
        FMessageDialog::Open(EAppMsgCategory::Success, EAppMsgType::Ok, FText::Format(MMDLoc::Text(TEXT("VmdCharacterExport_Success")), FText::FromString(Summary)));
        if (TSharedPtr<SWindow> Window = ParentWindow.Pin()) Window->RequestDestroyWindow();
        return FReply::Handled();
    }

private:
    TWeakObjectPtr<ULevelSequence> LevelSequence;
    TWeakObjectPtr<UAnimSequence> AnimationSequence;
    TWeakObjectPtr<USkeletalMesh> AnimationMesh;
    TWeakPtr<SWindow> ParentWindow;
    TWeakObjectPtr<UMMDModelData> ModelData;
    TArray<FString> ModelDataWarnings;
    TArray<TSharedPtr<FBindingOption>> CharacterOptions;
    TSharedPtr<FBindingOption> SelectedCharacter;
    TSharedPtr<SComboBox<TSharedPtr<FBindingOption>>> CharacterCombo;
    TArray<TSharedPtr<FBindingOption>> ReferenceOptions;
    TSharedPtr<FBindingOption> SelectedReference;
    TSharedPtr<SComboBox<TSharedPtr<FBindingOption>>> ReferenceCombo;
    TArray<TSharedPtr<FReferenceSourceOption>> ReferenceSourceOptions;
    TSharedPtr<FReferenceSourceOption> SelectedReferenceSource;
    TSharedPtr<SComboBox<TSharedPtr<FReferenceSourceOption>>> ReferenceSourceCombo;
    TArray<TSharedPtr<FReferenceEvaluationOption>> ReferenceEvaluationOptions;
    TSharedPtr<FReferenceEvaluationOption> SelectedReferenceEvaluation;
    TSharedPtr<SComboBox<TSharedPtr<FReferenceEvaluationOption>>> ReferenceEvaluationCombo;
    TArray<TSharedPtr<FFrameRangeOption>> FrameRangeOptions;
    TSharedPtr<FFrameRangeOption> SelectedFrameRange;
    TSharedPtr<SComboBox<TSharedPtr<FFrameRangeOption>>> FrameRangeCombo;
    TArray<TSharedPtr<FKeyGenerationOption>> KeyGenerationOptions;
    TSharedPtr<FKeyGenerationOption> SelectedKeyGeneration;
    TSharedPtr<SComboBox<TSharedPtr<FKeyGenerationOption>>> KeyGenerationCombo;
    TArray<TSharedPtr<FBoneGroupOption>> GroupOptions;
    TSharedPtr<SBox> GroupHost;
    FString ReferenceComponentOrBoneName = TEXT("全ての親");
    int32 CustomStartFrame = 0;
    int32 CustomEndFrame = -1;
    bool bIncludePhysicsBones = false;
    bool bIncludeMorphs = true;
    bool bIncludeBodyDisplacementBones = true;
    double PositionToleranceCm = 0.10;
    double RotationToleranceDegrees = 0.20;
    double MorphTolerance = 0.01;
    double MorphZeroThreshold = 0.005;
};
}

FMMDVmdExportTool& FMMDVmdExportTool::Get()
{
    static FMMDVmdExportTool Instance;
    return Instance;
}

void FMMDVmdExportTool::Startup()
{
    FMMDVmdCameraExportTool::Get().RegisterStyle();
    ISequencerModule& SequencerModule = FModuleManager::LoadModuleChecked<ISequencerModule>(TEXT("Sequencer"));
    SequencerToolbarExtender = MakeShared<FExtender>();
    SequencerToolbarExtender->AddToolBarExtension(TEXT("RenderMovie"), EExtensionHook::After, nullptr, FToolBarExtensionDelegate::CreateRaw(this, &FMMDVmdExportTool::ExtendSequencerToolbar));
    SequencerModule.GetToolBarExtensibilityManager()->AddExtender(SequencerToolbarExtender);
    UToolMenus::RegisterStartupCallback(FSimpleMulticastDelegate::FDelegate::CreateRaw(this, &FMMDVmdExportTool::RegisterContentBrowserMenus));
}

void FMMDVmdExportTool::Shutdown()
{
    if (SequencerToolbarExtender.IsValid() && FModuleManager::Get().IsModuleLoaded(TEXT("Sequencer")))
    {
        ISequencerModule& SequencerModule = FModuleManager::GetModuleChecked<ISequencerModule>(TEXT("Sequencer"));
        SequencerModule.GetToolBarExtensibilityManager()->RemoveExtender(SequencerToolbarExtender);
    }
    SequencerToolbarExtender.Reset();
    UToolMenus::UnRegisterStartupCallback(this);
    UToolMenus::UnregisterOwner(this);
    FMMDVmdCameraExportTool::Get().UnregisterStyle();
}

void FMMDVmdExportTool::ExtendSequencerToolbar(FToolBarBuilder& ToolbarBuilder)
{
    ToolbarBuilder.AddComboButton(FUIAction(), FOnGetContent::CreateRaw(this, &FMMDVmdExportTool::BuildSequencerExportMenu), FText::FromString(TEXT("M2U")), MMDLoc::Text(TEXT("VmdCharacterExport_ToolbarTooltip")), FMMDVmdCameraExportTool::Get().GetToolbarIcon(), false);
}

TSharedRef<SWidget> FMMDVmdExportTool::BuildSequencerExportMenu()
{
    FMenuBuilder MenuBuilder(true, nullptr);
    MenuBuilder.BeginSection(TEXT("MMD2UnrealVmdOutput"), MMDLoc::Text(TEXT("VmdExport_VmdOutput")));
    MenuBuilder.AddMenuEntry(MMDLoc::Text(TEXT("VmdExport_CameraMotionMenu")), MMDLoc::Text(TEXT("VmdExport_CameraMotionTooltip")), FSlateIconFinder::FindIconForClass(ACameraActor::StaticClass()), FUIAction(FExecuteAction::CreateLambda([]() { FMMDVmdCameraExportTool::Get().OpenExportDialog(); })));
    MenuBuilder.AddMenuEntry(MMDLoc::Text(TEXT("VmdExport_CharacterMotionMenu")), MMDLoc::Text(TEXT("VmdExport_CharacterMotionTooltip")), FSlateIconFinder::FindIconForClass(UAnimSequence::StaticClass()), FUIAction(FExecuteAction::CreateRaw(this, &FMMDVmdExportTool::OpenCharacterSequencerDialog)));
    MenuBuilder.EndSection();
    return MenuBuilder.MakeWidget();
}

void FMMDVmdExportTool::OpenCharacterSequencerDialog()
{
    ULevelSequence* Sequence = ULevelSequenceEditorBlueprintLibrary::GetCurrentLevelSequence();
    if (!Sequence)
    {
        FMessageDialog::Open(EAppMsgType::Ok, MMDLoc::Text(TEXT("VmdCharacterExport_OpenSequence")));
        return;
    }
    TSharedRef<SWindow> Window = SNew(SWindow).Title(MMDLoc::Text(TEXT("VmdCharacterExport_WindowTitle"))).ClientSize(FVector2D(700.0f, 720.0f)).SupportsMaximize(false).SupportsMinimize(false);
    Window->SetContent(SNew(SMMDCharacterVmdExportDialog, Sequence, nullptr, Window));
    FSlateApplication::Get().AddModalWindow(Window, FSlateApplication::Get().GetActiveTopLevelWindow());
}

void FMMDVmdExportTool::OpenAnimationSequenceDialog(UAnimSequence& Sequence)
{
    if (!Sequence.GetPreviewMesh())
    {
        FMessageDialog::Open(EAppMsgType::Ok, MMDLoc::Text(TEXT("VmdCharacterExport_PreviewMeshRequired")));
        return;
    }
    TSharedRef<SWindow> Window = SNew(SWindow).Title(MMDLoc::Text(TEXT("VmdCharacterExport_AnimationWindowTitle"))).ClientSize(FVector2D(680.0f, 620.0f)).SupportsMaximize(false).SupportsMinimize(false);
    Window->SetContent(SNew(SMMDCharacterVmdExportDialog, nullptr, &Sequence, Window));
    FSlateApplication::Get().AddModalWindow(Window, FSlateApplication::Get().GetActiveTopLevelWindow());
}

void FMMDVmdExportTool::RegisterContentBrowserMenus()
{
    FToolMenuOwnerScoped OwnerScoped(this);
    UToolMenu* Menu = UE::ContentBrowser::ExtendToolMenu_AssetContextMenu(UAnimSequence::StaticClass());
    if (!Menu) return;
    FToolMenuSection& Section = Menu->FindOrAddSection(TEXT("GetAssetActions"));
    FToolUIAction Action;
    Action.ExecuteAction = FToolMenuExecuteAction::CreateRaw(this, &FMMDVmdExportTool::ExecuteAnimationSequenceExport);
    Section.AddMenuEntry(TEXT("MMD2Unreal.ExportAnimationSequenceVmd"), MMDLoc::Text(TEXT("VmdCharacterExport_ContentMenuLabel")), MMDLoc::Text(TEXT("VmdCharacterExport_ContentMenuTooltip")), FSlateIconFinder::FindIconForClass(UAnimSequence::StaticClass()), Action);
}

void FMMDVmdExportTool::ExecuteAnimationSequenceExport(const FToolMenuContext& Context)
{
    UAnimSequence* Sequence = UContentBrowserAssetContextMenuContext::LoadSingleSelectedAsset<UAnimSequence>(Context);
    if (!Sequence)
    {
        FMessageDialog::Open(EAppMsgType::Ok, MMDLoc::Text(TEXT("VmdCharacterExport_SelectOneAnimationSequence")));
        return;
    }
    OpenAnimationSequenceDialog(*Sequence);
}
