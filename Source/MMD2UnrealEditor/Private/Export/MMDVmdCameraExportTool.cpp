#include "Export/MMDVmdCameraExportTool.h"

#include "DesktopPlatformModule.h"
#include "Export/MMDSequencerCameraVmdExporter.h"
#include "Framework/Application/SlateApplication.h"
#include "Framework/MultiBox/MultiBoxBuilder.h"
#include "Framework/MultiBox/MultiBoxExtender.h"
#include "GameFramework/Actor.h"
#include "IDesktopPlatform.h"
#include "Import/MMDLocalization.h"
#include "ISequencerModule.h"
#include "Interfaces/IPluginManager.h"
#include "LevelSequence.h"
#include "LevelSequenceEditorBlueprintLibrary.h"
#include "MMD2UnrealCoreModule.h"
#include "Math/MMDCoordinateConverter.h"
#include "Misc/MessageDialog.h"
#include "Misc/Paths.h"
#include "Modules/ModuleManager.h"
#include "MovieScene.h"
#include "MovieSceneBinding.h"
#include "MovieSceneObjectBindingID.h"
#include "MovieScenePossessable.h"
#include "MovieSceneSequenceID.h"
#include "MovieSceneSpawnable.h"
#include "Brushes/SlateImageBrush.h"
#include "Styling/AppStyle.h"
#include "Styling/SlateStyle.h"
#include "Styling/SlateStyleRegistry.h"
#include "Toolkits/AssetEditorToolkit.h"
#include "Widgets/Input/SButton.h"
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

namespace
{
const FName MMD2UnrealStyleSetName(TEXT("MMD2UnrealEditorStyle"));
const FName MMD2UnrealMikuCameraIconName(TEXT("MMD2Unreal.MikuCamera"));
TSharedPtr<FSlateStyleSet> MMD2UnrealStyle;
TSharedPtr<FExtender> MMD2UnrealSequencerToolbarExtender;

bool RegisterMMD2UnrealStyle()
{
    if (MMD2UnrealStyle.IsValid()) return true;

    const TSharedPtr<IPlugin> Plugin = IPluginManager::Get().FindPlugin(TEXT("MMD2Unreal"));
    if (!Plugin.IsValid()) return false;

    const FString IconPath = FPaths::Combine(
        Plugin->GetBaseDir(), TEXT("Resources"), TEXT("Icon128.png"));
    if (!FPaths::FileExists(IconPath))
    {
        UE_LOG(LogMMD2Unreal, Warning, TEXT("MMD2Unreal toolbar icon was not found: %s"), *IconPath);
        return false;
    }

    MMD2UnrealStyle = MakeShared<FSlateStyleSet>(MMD2UnrealStyleSetName);
    MMD2UnrealStyle->Set(
        MMD2UnrealMikuCameraIconName,
        new FSlateImageBrush(IconPath, FVector2D(20.0f, 20.0f)));
    FSlateStyleRegistry::RegisterSlateStyle(*MMD2UnrealStyle);
    return true;
}

void UnregisterMMD2UnrealStyle()
{
    if (!MMD2UnrealStyle.IsValid()) return;
    FSlateStyleRegistry::UnRegisterSlateStyle(*MMD2UnrealStyle);
    MMD2UnrealStyle.Reset();
}

FSlateIcon GetMMD2UnrealCameraIcon()
{
    return MMD2UnrealStyle.IsValid()
        ? FSlateIcon(MMD2UnrealStyleSetName, MMD2UnrealMikuCameraIconName)
        : FSlateIcon(FAppStyle::GetAppStyleSetName(), TEXT("Icons.Export"));
}

FMovieSceneObjectBindingID MakeRootBindingId(const FGuid& Guid)
{
    return FMovieSceneObjectBindingID(
        UE::MovieScene::FFixedObjectBindingID(Guid, MovieSceneSequenceID::Root));
}

bool TryGetActorBindingName(UMovieScene& MovieScene, const FGuid& Guid, FString& OutName)
{
    if (FMovieSceneSpawnable* Spawnable = MovieScene.FindSpawnable(Guid))
    {
        if (!Cast<AActor>(Spawnable->GetObjectTemplate())) return false;
        OutName = Spawnable->GetName();
        return true;
    }

    if (FMovieScenePossessable* Possessable = MovieScene.FindPossessable(Guid))
    {
        if (const UClass* PossessedClass = Possessable->GetPossessedObjectClass())
        {
            if (!PossessedClass->IsChildOf(AActor::StaticClass())) return false;
            OutName = Possessable->GetName();
            return true;
        }
    }

    const TArray<UObject*> BoundObjects = ULevelSequenceEditorBlueprintLibrary::GetBoundObjects(
        MakeRootBindingId(Guid));
    for (UObject* BoundObject : BoundObjects)
    {
        if (const AActor* Actor = Cast<AActor>(BoundObject))
        {
            OutName = Actor->GetActorLabel();
            return true;
        }
    }

    return false;
}

struct FBindingOption
{
    FGuid Guid;
    FString Name;
};

struct FOriginSourceOption
{
    EMMDVmdCameraOriginSource Value;
    FText Label;
};

struct FOriginEvaluationOption
{
    EMMDVmdCameraOriginEvaluation Value;
    FText Label;
};

struct FFrameRangeOption
{
    EMMDVmdCameraFrameRangeMode Value;
    FText Label;
};

class SMMDVmdCameraExportDialog final : public SCompoundWidget
{
public:
    SLATE_BEGIN_ARGS(SMMDVmdCameraExportDialog) {}
    SLATE_END_ARGS()

    void Construct(const FArguments&, ULevelSequence* InSequence, TSharedRef<SWindow> InParentWindow)
    {
        Sequence = InSequence;
        ParentWindow = InParentWindow;
        BuildOptions();

        ChildSlot
        [
            SNew(SBorder)
            .Padding(14.0f)
            [
                SNew(SVerticalBox)
                + SVerticalBox::Slot().AutoHeight().Padding(0.0f, 0.0f, 0.0f, 8.0f)
                [
                    SNew(STextBlock)
                    .Text(MMDLoc::Text(TEXT("VmdCameraExport_Description")))
                    .AutoWrapText(true)
                ]
                + SVerticalBox::Slot().AutoHeight()[SNew(SSeparator)]
                + SVerticalBox::Slot().FillHeight(1.0f).Padding(0.0f, 10.0f)
                [
                    SNew(SScrollBox)
                    + SScrollBox::Slot()[BuildSettingsPanel()]
                ]
                + SVerticalBox::Slot().AutoHeight().Padding(0.0f, 8.0f, 0.0f, 0.0f)
                [
                    SNew(SUniformGridPanel)
                    .SlotPadding(FMargin(4.0f, 0.0f))
                    + SUniformGridPanel::Slot(0, 0)
                    [
                        SNew(SButton)
                        .Text(MMDLoc::Text(TEXT("CancelButton")))
                        .OnClicked(this, &SMMDVmdCameraExportDialog::OnCancel)
                    ]
                    + SUniformGridPanel::Slot(1, 0)
                    [
                        SNew(SButton)
                        .Text(MMDLoc::Text(TEXT("VmdExport_ExportButton")))
                        .OnClicked(this, &SMMDVmdCameraExportDialog::OnExport)
                    ]
                ]
            ]
        ];

        if (BindingCombo.IsValid() && SelectedBinding.IsValid()) BindingCombo->SetSelectedItem(SelectedBinding);
        if (OriginSourceCombo.IsValid() && SelectedOriginSource.IsValid()) OriginSourceCombo->SetSelectedItem(SelectedOriginSource);
        if (OriginEvaluationCombo.IsValid() && SelectedOriginEvaluation.IsValid()) OriginEvaluationCombo->SetSelectedItem(SelectedOriginEvaluation);
        if (FrameRangeCombo.IsValid() && SelectedFrameRange.IsValid()) FrameRangeCombo->SetSelectedItem(SelectedFrameRange);
    }

private:
    void BuildOptions()
    {
        BindingOptions.Reset();
        TSharedPtr<FBindingOption> ManualOption = MakeShared<FBindingOption>();
        ManualOption->Name = MMDLoc::String(TEXT("VmdCameraExport_NoneManual"));
        BindingOptions.Add(ManualOption);
        SelectedBinding = ManualOption;

        if (Sequence.IsValid() && Sequence->GetMovieScene())
        {
            UMovieScene& MovieScene = *Sequence->GetMovieScene();
            for (const FMovieSceneBinding& Binding : static_cast<const UMovieScene&>(MovieScene).GetBindings())
            {
                FString ActorName;
                if (!TryGetActorBindingName(MovieScene, Binding.GetObjectGuid(), ActorName)) continue;

                TSharedPtr<FBindingOption> Option = MakeShared<FBindingOption>();
                Option->Guid = Binding.GetObjectGuid();
                Option->Name = MoveTemp(ActorName);
                BindingOptions.Add(Option);
            }
        }

        OriginSourceOptions = {
            MakeShared<FOriginSourceOption>(FOriginSourceOption{ EMMDVmdCameraOriginSource::ActorTransform,
                MMDLoc::Text(TEXT("VmdExport_ActorTransform")) }),
            MakeShared<FOriginSourceOption>(FOriginSourceOption{ EMMDVmdCameraOriginSource::ComponentTransform,
                MMDLoc::Text(TEXT("VmdExport_ComponentTransform")) }),
            MakeShared<FOriginSourceOption>(FOriginSourceOption{ EMMDVmdCameraOriginSource::BoneOrSocketTransform,
                MMDLoc::Text(TEXT("VmdExport_BoneSocketTransform")) })
        };
        SelectedOriginSource = OriginSourceOptions[0];

        OriginEvaluationOptions = {
            MakeShared<FOriginEvaluationOption>(FOriginEvaluationOption{ EMMDVmdCameraOriginEvaluation::LockAtExportStart,
                MMDLoc::Text(TEXT("VmdExport_LockAtExportStart")) }),
            MakeShared<FOriginEvaluationOption>(FOriginEvaluationOption{ EMMDVmdCameraOriginEvaluation::FollowEveryFrame,
                MMDLoc::Text(TEXT("VmdExport_FollowEveryFrame")) })
        };
        SelectedOriginEvaluation = OriginEvaluationOptions[0];

        FrameRangeOptions = {
            MakeShared<FFrameRangeOption>(FFrameRangeOption{ EMMDVmdCameraFrameRangeMode::SequencerPlaybackRange,
                MMDLoc::Text(TEXT("VmdExport_CurrentSequencerRange")) }),
            MakeShared<FFrameRangeOption>(FFrameRangeOption{ EMMDVmdCameraFrameRangeMode::CustomRange,
                MMDLoc::Text(TEXT("VmdExport_CustomRange")) })
        };
        SelectedFrameRange = FrameRangeOptions[0];
    }

    bool HasActorBinding() const
    {
        return SelectedBinding.IsValid() && SelectedBinding->Guid.IsValid();
    }

    TSharedRef<SWidget> BuildManualOriginInput()
    {
        return SNew(SHorizontalBox)
            .IsEnabled_Lambda([this]() { return !HasActorBinding(); })
            + SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(0.0f, 0.0f, 4.0f, 0.0f)
            [SNew(STextBlock).Text(FText::FromString(TEXT("X")))]
            + SHorizontalBox::Slot().FillWidth(1.0f).Padding(0.0f, 0.0f, 8.0f, 0.0f)
            [
                SNew(SNumericEntryBox<double>)
                .AllowSpin(true)
                .Value_Lambda([this]() -> TOptional<double> { return ManualOriginWorldCm.X; })
                .OnValueChanged_Lambda([this](double Value) { ManualOriginWorldCm.X = Value; })
            ]
            + SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(0.0f, 0.0f, 4.0f, 0.0f)
            [SNew(STextBlock).Text(FText::FromString(TEXT("Y")))]
            + SHorizontalBox::Slot().FillWidth(1.0f).Padding(0.0f, 0.0f, 8.0f, 0.0f)
            [
                SNew(SNumericEntryBox<double>)
                .AllowSpin(true)
                .Value_Lambda([this]() -> TOptional<double> { return ManualOriginWorldCm.Y; })
                .OnValueChanged_Lambda([this](double Value) { ManualOriginWorldCm.Y = Value; })
            ]
            + SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(0.0f, 0.0f, 4.0f, 0.0f)
            [SNew(STextBlock).Text(FText::FromString(TEXT("Z")))]
            + SHorizontalBox::Slot().FillWidth(1.0f)
            [
                SNew(SNumericEntryBox<double>)
                .AllowSpin(true)
                .Value_Lambda([this]() -> TOptional<double> { return ManualOriginWorldCm.Z; })
                .OnValueChanged_Lambda([this](double Value) { ManualOriginWorldCm.Z = Value; })
            ];
    }

    TSharedRef<SWidget> BuildCustomFrameRangeInput()
    {
        return SNew(SHorizontalBox)
            + SHorizontalBox::Slot().FillWidth(1.0f)
            [
                SNew(SNumericEntryBox<int32>)
                .AllowSpin(true)
                .Value_Lambda([this]() -> TOptional<int32> { return CustomStartFrame; })
                .OnValueChanged_Lambda([this](int32 Value) { CustomStartFrame = Value; })
            ]
            + SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(8.0f, 0.0f)
            [SNew(STextBlock).Text(FText::FromString(TEXT("-")))]
            + SHorizontalBox::Slot().FillWidth(1.0f)
            [
                SNew(SNumericEntryBox<int32>)
                .AllowSpin(true)
                .Value_Lambda([this]() -> TOptional<int32> { return CustomEndFrame; })
                .OnValueChanged_Lambda([this](int32 Value) { CustomEndFrame = Value; })
            ];
    }

    TSharedRef<SWidget> BuildAdvancedSettings()
    {
        return SNew(SVerticalBox)
            + SVerticalBox::Slot().AutoHeight().Padding(0.0f, 3.0f)[MakeRow(
                MMDLoc::Text(TEXT("VmdCameraExport_GenericDistance")),
                SNew(SNumericEntryBox<double>)
                .Value_Lambda([this]() -> TOptional<double> { return GenericDistanceMmd; })
                .OnValueChanged_Lambda([this](double Value) { GenericDistanceMmd = Value; }))]
            + SVerticalBox::Slot().AutoHeight().Padding(0.0f, 3.0f)[MakeRow(
                MMDLoc::Text(TEXT("VmdCameraExport_PositionTolerance")),
                SNew(SNumericEntryBox<double>)
                .MinValue(0.01).MaxValue(100.0)
                .Value_Lambda([this]() -> TOptional<double> { return PositionToleranceCm; })
                .OnValueChanged_Lambda([this](double Value) { PositionToleranceCm = FMath::Max(0.01, Value); }))]
            + SVerticalBox::Slot().AutoHeight().Padding(0.0f, 3.0f)[MakeRow(
                MMDLoc::Text(TEXT("VmdCameraExport_RotationTolerance")),
                SNew(SNumericEntryBox<double>)
                .MinValue(0.001).MaxValue(10.0)
                .Value_Lambda([this]() -> TOptional<double> { return RotationToleranceDegrees; })
                .OnValueChanged_Lambda([this](double Value) { RotationToleranceDegrees = FMath::Max(0.001, Value); }))]
            + SVerticalBox::Slot().AutoHeight().Padding(0.0f, 3.0f)[MakeRow(
                MMDLoc::Text(TEXT("VmdCameraExport_ViewAngleTolerance")),
                SNew(SNumericEntryBox<double>)
                .MinValue(0.5).MaxValue(10.0)
                .Value_Lambda([this]() -> TOptional<double> { return ViewAngleToleranceDegrees; })
                .OnValueChanged_Lambda([this](double Value) { ViewAngleToleranceDegrees = FMath::Max(0.5, Value); }))];
    }

    TSharedRef<SWidget> BuildSettingsPanel()
    {
        const TSharedRef<SWidget> SequenceWidget = SNew(STextBlock).Text(
            Sequence.IsValid() ? FText::FromString(Sequence->GetName()) : MMDLoc::Text(TEXT("VmdExport_None")));
        return SNew(SVerticalBox)
            + SVerticalBox::Slot().AutoHeight().Padding(0.0f, 3.0f)[MakeRow(
                MMDLoc::Text(TEXT("VmdCameraExport_Sequence")),
                SequenceWidget)]
            + SVerticalBox::Slot().AutoHeight().Padding(0.0f, 3.0f)[MakeRow(
                MMDLoc::Text(TEXT("VmdCameraExport_OriginBinding")),
                SAssignNew(BindingCombo, SComboBox<TSharedPtr<FBindingOption>>)
                .OptionsSource(&BindingOptions)
                .OnGenerateWidget_Lambda([](TSharedPtr<FBindingOption> Item)
                {
                    return SNew(STextBlock).Text(Item.IsValid() ? FText::FromString(Item->Name) : MMDLoc::Text(TEXT("VmdExport_None")));
                })
                .OnSelectionChanged_Lambda([this](TSharedPtr<FBindingOption> Item, ESelectInfo::Type)
                {
                    SelectedBinding = Item;
                })
                [
                    SNew(STextBlock).Text_Lambda([this]()
                    {
                        return SelectedBinding.IsValid() ? FText::FromString(SelectedBinding->Name) : MMDLoc::Text(TEXT("VmdExport_None"));
                    })
                ])]
            + SVerticalBox::Slot().AutoHeight().Padding(0.0f, 3.0f)[MakeRow(
                MMDLoc::Text(TEXT("VmdCameraExport_ManualOrigin")),
                BuildManualOriginInput())]
            + SVerticalBox::Slot().AutoHeight().Padding(0.0f, 3.0f)[MakeRow(
                MMDLoc::Text(TEXT("VmdCameraExport_OriginSource")),
                SAssignNew(OriginSourceCombo, SComboBox<TSharedPtr<FOriginSourceOption>>)
                .IsEnabled_Lambda([this]() { return HasActorBinding(); })
                .OptionsSource(&OriginSourceOptions)
                .OnGenerateWidget_Lambda([](TSharedPtr<FOriginSourceOption> Item)
                {
                    return SNew(STextBlock).Text(Item.IsValid() ? Item->Label : FText::GetEmpty());
                })
                .OnSelectionChanged_Lambda([this](TSharedPtr<FOriginSourceOption> Item, ESelectInfo::Type)
                {
                    SelectedOriginSource = Item;
                })
                [
                    SNew(STextBlock).Text_Lambda([this]()
                    {
                        return SelectedOriginSource.IsValid() ? SelectedOriginSource->Label : FText::GetEmpty();
                    })
                ])]
            + SVerticalBox::Slot().AutoHeight().Padding(0.0f, 3.0f)
            [
                SNew(SBox)
                .Visibility_Lambda([this]()
                {
                    return SelectedOriginSource.IsValid() &&
                        SelectedOriginSource->Value != EMMDVmdCameraOriginSource::ActorTransform
                        ? EVisibility::Visible
                        : EVisibility::Collapsed;
                })
                [
                    MakeRow(
                        MMDLoc::Text(TEXT("VmdExport_ComponentBoneSocket")),
                        SNew(SEditableTextBox)
                        .Text(FText::FromString(TEXT("全ての親")))
                        .IsEnabled_Lambda([this]() { return HasActorBinding(); })
                        .OnTextChanged_Lambda([this](const FText& Text) { ComponentOrBoneName = Text.ToString(); }))
                ]
            ]
            + SVerticalBox::Slot().AutoHeight().Padding(0.0f, 3.0f)[MakeRow(
                MMDLoc::Text(TEXT("VmdCameraExport_OriginEvaluation")),
                SAssignNew(OriginEvaluationCombo, SComboBox<TSharedPtr<FOriginEvaluationOption>>)
                .IsEnabled_Lambda([this]() { return HasActorBinding(); })
                .OptionsSource(&OriginEvaluationOptions)
                .OnGenerateWidget_Lambda([](TSharedPtr<FOriginEvaluationOption> Item)
                {
                    return SNew(STextBlock).Text(Item.IsValid() ? Item->Label : FText::GetEmpty());
                })
                .OnSelectionChanged_Lambda([this](TSharedPtr<FOriginEvaluationOption> Item, ESelectInfo::Type)
                {
                    SelectedOriginEvaluation = Item;
                })
                [
                    SNew(STextBlock).Text_Lambda([this]()
                    {
                        return SelectedOriginEvaluation.IsValid() ? SelectedOriginEvaluation->Label : FText::GetEmpty();
                    })
                ])]
            + SVerticalBox::Slot().AutoHeight().Padding(0.0f, 3.0f)[MakeRow(
                MMDLoc::Text(TEXT("VmdExport_FrameRange")),
                SAssignNew(FrameRangeCombo, SComboBox<TSharedPtr<FFrameRangeOption>>)
                .OptionsSource(&FrameRangeOptions)
                .OnGenerateWidget_Lambda([](TSharedPtr<FFrameRangeOption> Item)
                {
                    return SNew(STextBlock).Text(Item.IsValid() ? Item->Label : FText::GetEmpty());
                })
                .OnSelectionChanged_Lambda([this](TSharedPtr<FFrameRangeOption> Item, ESelectInfo::Type)
                {
                    SelectedFrameRange = Item;
                })
                [
                    SNew(STextBlock).Text_Lambda([this]()
                    {
                        return SelectedFrameRange.IsValid() ? SelectedFrameRange->Label : FText::GetEmpty();
                    })
                ])]
            + SVerticalBox::Slot().AutoHeight().Padding(0.0f, 3.0f)
            [
                SNew(SBox)
                .Visibility_Lambda([this]()
                {
                    return SelectedFrameRange.IsValid() &&
                        SelectedFrameRange->Value == EMMDVmdCameraFrameRangeMode::CustomRange
                        ? EVisibility::Visible
                        : EVisibility::Collapsed;
                })
                [
                    MakeRow(
                        MMDLoc::Text(TEXT("VmdExport_CustomFrameRange")),
                        BuildCustomFrameRangeInput())
                ]
            ]
            + SVerticalBox::Slot().AutoHeight().Padding(0.0f, 8.0f, 0.0f, 3.0f)
            [
                SNew(SExpandableArea)
                .InitiallyCollapsed(true)
                .AreaTitle(MMDLoc::Text(TEXT("VmdCameraExport_Advanced")))
                .Padding(FMargin(4.0f, 2.0f))
                .BodyContent()
                [
                    BuildAdvancedSettings()
                ]
            ];
    }

    TSharedRef<SWidget> MakeRow(const FText& Label, TSharedRef<SWidget> ValueWidget)
    {
        return SNew(SHorizontalBox)
            + SHorizontalBox::Slot().FillWidth(0.42f).VAlign(VAlign_Center).Padding(0.0f, 0.0f, 10.0f, 0.0f)
            [SNew(STextBlock).Text(Label)]
            + SHorizontalBox::Slot().FillWidth(0.58f)[ValueWidget];
    }

    FReply OnCancel()
    {
        if (TSharedPtr<SWindow> Window = ParentWindow.Pin()) Window->RequestDestroyWindow();
        return FReply::Handled();
    }

    FReply OnExport()
    {
        if (!Sequence.IsValid() || !SelectedBinding.IsValid() || !SelectedOriginSource.IsValid() ||
            !SelectedOriginEvaluation.IsValid() || !SelectedFrameRange.IsValid())
        {
            FMessageDialog::Open(EAppMsgType::Ok,
                MMDLoc::Text(TEXT("VmdCameraExport_SelectSettings")));
            return FReply::Handled();
        }

        IDesktopPlatform* DesktopPlatform = FDesktopPlatformModule::Get();
        if (!DesktopPlatform) return FReply::Handled();

        TArray<FString> Filenames;
        const FString DefaultName = Sequence->GetName() + TEXT("_Camera.vmd");
        const void* ParentHandle = FSlateApplication::Get().FindBestParentWindowHandleForDialogs(ParentWindow.Pin());
        if (!DesktopPlatform->SaveFileDialog(
            ParentHandle,
            MMDLoc::String(TEXT("VmdCameraExport_FileDialogTitle")),
            FPaths::ProjectSavedDir(),
            DefaultName,
            TEXT("VMD Motion (*.vmd)|*.vmd"),
            EFileDialogFlags::None,
            Filenames) || Filenames.IsEmpty())
        {
            return FReply::Handled();
        }

        FMMDVmdCameraExportSettings Settings;
        Settings.ReferenceBinding = SelectedBinding->Guid;
        Settings.ManualOriginWorldCm = ManualOriginWorldCm;
        Settings.OriginSource = SelectedOriginSource->Value;
        Settings.ComponentOrBoneName = FName(*ComponentOrBoneName);
        Settings.OriginEvaluation = SelectedOriginEvaluation->Value;
        Settings.FrameRangeMode = SelectedFrameRange->Value;
        Settings.CustomStartFrame = CustomStartFrame;
        Settings.CustomEndFrame = CustomEndFrame;
        Settings.GenericDistanceMmd = GenericDistanceMmd;
        Settings.OutputFilename = Filenames[0];

        const double CmPerMmdUnit = MMD::FMMDCoordinateConverter().GetSettings().CentimetersPerMmdUnit;
        Settings.CompileSettings.PositionToleranceMmd = PositionToleranceCm / CmPerMmdUnit;
        Settings.CompileSettings.DistanceToleranceMmd = PositionToleranceCm / CmPerMmdUnit;
        Settings.CompileSettings.RotationToleranceDegrees = RotationToleranceDegrees;
        Settings.CompileSettings.ViewAngleToleranceDegrees = ViewAngleToleranceDegrees;

        FMMDVmdCameraExportReport Report;
        FString Error;
        if (!FMMDSequencerCameraVmdExporter::ExportCurrentSequence(*Sequence.Get(), Settings, Report, Error))
        {
            FMessageDialog::Open(EAppMsgType::Ok,
                FText::Format(
                    MMDLoc::Text(TEXT("VmdCameraExport_ExportFailed")),
                    FText::FromString(Error)));
            return FReply::Handled();
        }

        FString WarningText;
        for (const FString& Warning : Report.Warnings)
        {
            WarningText += TEXT("\n- ") + Warning;
        }
        if (!WarningText.IsEmpty())
        {
            WarningText = MMDLoc::String(TEXT("VmdCameraExport_WarningsLabel")) + WarningText;
        }
        const FText SummaryText = FText::Format(
            MMDLoc::Text(TEXT("VmdCameraExport_Summary")),
            FText::FromString(Settings.OutputFilename),
            FText::AsNumber(Report.SampleCount),
            FText::AsNumber(Report.ShotCount),
            FText::AsNumber(Report.CompileReport.OutputKeyCount),
            FText::AsNumber(Report.CompileReport.MaxPositionErrorMmd * CmPerMmdUnit),
            FText::AsNumber(Report.CompileReport.MaxRotationErrorDegrees),
            FText::AsNumber(Report.CompileReport.MaxViewAngleErrorDegrees),
            FText::FromString(WarningText));
        const FString Summary = SummaryText.ToString();
        FMessageDialog::Open(EAppMsgCategory::Success, EAppMsgType::Ok,
            FText::Format(
                MMDLoc::Text(TEXT("VmdCameraExport_Success")),
                FText::FromString(Summary)));

        if (TSharedPtr<SWindow> Window = ParentWindow.Pin()) Window->RequestDestroyWindow();
        return FReply::Handled();
    }

private:
    TWeakObjectPtr<ULevelSequence> Sequence;
    TWeakPtr<SWindow> ParentWindow;

    TArray<TSharedPtr<FBindingOption>> BindingOptions;
    TSharedPtr<FBindingOption> SelectedBinding;
    TSharedPtr<SComboBox<TSharedPtr<FBindingOption>>> BindingCombo;

    TArray<TSharedPtr<FOriginSourceOption>> OriginSourceOptions;
    TSharedPtr<FOriginSourceOption> SelectedOriginSource;
    TSharedPtr<SComboBox<TSharedPtr<FOriginSourceOption>>> OriginSourceCombo;

    TArray<TSharedPtr<FOriginEvaluationOption>> OriginEvaluationOptions;
    TSharedPtr<FOriginEvaluationOption> SelectedOriginEvaluation;
    TSharedPtr<SComboBox<TSharedPtr<FOriginEvaluationOption>>> OriginEvaluationCombo;

    TArray<TSharedPtr<FFrameRangeOption>> FrameRangeOptions;
    TSharedPtr<FFrameRangeOption> SelectedFrameRange;
    TSharedPtr<SComboBox<TSharedPtr<FFrameRangeOption>>> FrameRangeCombo;

    FString ComponentOrBoneName = TEXT("全ての親");
    FVector ManualOriginWorldCm = FVector::ZeroVector;
    int32 CustomStartFrame = 0;
    int32 CustomEndFrame = -1;
    double GenericDistanceMmd = -45.0;
    double PositionToleranceCm = 1.0;
    double RotationToleranceDegrees = 0.05;
    double ViewAngleToleranceDegrees = 0.5;
};
}

FMMDVmdCameraExportTool& FMMDVmdCameraExportTool::Get()
{
    static FMMDVmdCameraExportTool Instance;
    return Instance;
}

void FMMDVmdCameraExportTool::Startup()
{
    ISequencerModule& SequencerModule =
        FModuleManager::LoadModuleChecked<ISequencerModule>(TEXT("Sequencer"));
    RegisterStyle();

    MMD2UnrealSequencerToolbarExtender = MakeShared<FExtender>();
    MMD2UnrealSequencerToolbarExtender->AddToolBarExtension(
        TEXT("RenderMovie"),
        EExtensionHook::After,
        nullptr,
        FToolBarExtensionDelegate::CreateRaw(this, &FMMDVmdCameraExportTool::ExtendSequencerToolbar));
    SequencerModule.GetToolBarExtensibilityManager()->AddExtender(MMD2UnrealSequencerToolbarExtender);
}

void FMMDVmdCameraExportTool::Shutdown()
{
    if (MMD2UnrealSequencerToolbarExtender.IsValid() &&
        FModuleManager::Get().IsModuleLoaded(TEXT("Sequencer")))
    {
        ISequencerModule& SequencerModule =
            FModuleManager::GetModuleChecked<ISequencerModule>(TEXT("Sequencer"));
        SequencerModule.GetToolBarExtensibilityManager()->RemoveExtender(MMD2UnrealSequencerToolbarExtender);
    }
    MMD2UnrealSequencerToolbarExtender.Reset();
    UnregisterStyle();
}

void FMMDVmdCameraExportTool::RegisterStyle()
{
    RegisterMMD2UnrealStyle();
}

void FMMDVmdCameraExportTool::UnregisterStyle()
{
    UnregisterMMD2UnrealStyle();
}

FSlateIcon FMMDVmdCameraExportTool::GetToolbarIcon() const
{
    return GetMMD2UnrealCameraIcon();
}

void FMMDVmdCameraExportTool::ExtendSequencerToolbar(FToolBarBuilder& ToolbarBuilder)
{
    ToolbarBuilder.AddToolBarButton(
        FUIAction(FExecuteAction::CreateRaw(this, &FMMDVmdCameraExportTool::OpenExportDialog)),
        TEXT("MMD2Unreal.ExportCameraVmd"),
        FText::FromString(TEXT("M2U")),
        MMDLoc::Text(TEXT("VmdCameraExport_ToolbarTooltip")),
        GetToolbarIcon());
}

void FMMDVmdCameraExportTool::OpenExportDialog()
{
    ULevelSequence* Sequence = ULevelSequenceEditorBlueprintLibrary::GetCurrentLevelSequence();
    if (!Sequence)
    {
        FMessageDialog::Open(EAppMsgType::Ok,
            MMDLoc::Text(TEXT("VmdCameraExport_OpenSequence")));
        return;
    }

    TSharedRef<SWindow> Window = SNew(SWindow)
        .Title(MMDLoc::Text(TEXT("VmdCameraExport_WindowTitle")))
        .ClientSize(FVector2D(660.0f, 560.0f))
        .SupportsMaximize(false)
        .SupportsMinimize(false);

    Window->SetContent(SNew(SMMDVmdCameraExportDialog, Sequence, Window));
    FSlateApplication::Get().AddModalWindow(Window, FSlateApplication::Get().GetActiveTopLevelWindow());
}
