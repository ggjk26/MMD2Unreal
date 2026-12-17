#include "Import/MMDImportDialog.h"

#include "Editor.h"
#include "IDetailsView.h"
#include "Import/MMDArmAntiClippingBuilder.h"
#include "Import/MMDArmConstraintCorrectionRequest.h"
#include "Import/MMDImportOptions.h"
#include "Import/MMDLocalization.h"
#include "Misc/MessageDialog.h"
#include "PropertyEditorModule.h"
#include "UObject/UnrealType.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Input/SCheckBox.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/SWindow.h"
#include "Widgets/Text/STextBlock.h"

namespace
{
    /** One per visible panel property: which localized id maps to its category, display name and tooltip. */
    struct FMMDPropertyTextOverride
    {
        FName Property;
        FName CategoryId;
        FName NameId;
        FName DescId;
    };

    const FMMDPropertyTextOverride GPmxOverrides[] = {
        { GET_MEMBER_NAME_CHECKED(UMMDPmxImportOptions, AssetType), TEXT("Category_Assets"), TEXT("Pmx_AssetType"), TEXT("Pmx_AssetType_Desc") },
        { GET_MEMBER_NAME_CHECKED(UMMDPmxImportOptions, bImportTextures), TEXT("Category_Assets"), TEXT("Pmx_ImportTextures"), TEXT("Pmx_ImportTextures_Desc") },
        { GET_MEMBER_NAME_CHECKED(UMMDPmxImportOptions, bCreateMaterials), TEXT("Category_Assets"), TEXT("Pmx_CreateMaterials"), TEXT("Pmx_CreateMaterials_Desc") },
        { GET_MEMBER_NAME_CHECKED(UMMDPmxImportOptions, bImportMorphTargets), TEXT("Category_Assets"), TEXT("Pmx_ImportMorphTargets"), TEXT("Pmx_ImportMorphTargets_Desc") },
        { GET_MEMBER_NAME_CHECKED(UMMDPmxImportOptions, bCreateIKAsset), TEXT("Category_Rig"), TEXT("Pmx_CreateIKAsset"), TEXT("Pmx_CreateIKAsset_Desc") },
        { GET_MEMBER_NAME_CHECKED(UMMDPmxImportOptions, bCreateRigBinding), TEXT("Category_Rig"), TEXT("Pmx_CreateRigBinding"), TEXT("Pmx_CreateRigBinding_Desc") },
        { GET_MEMBER_NAME_CHECKED(UMMDPmxImportOptions, bEnablePhysics), TEXT("Category_Physics"), TEXT("Pmx_EnablePhysics"), TEXT("Pmx_EnablePhysics_Desc") },
        { GET_MEMBER_NAME_CHECKED(UMMDPmxImportOptions, bAllowWorldCollision), TEXT("Category_Physics"), TEXT("Pmx_AllowWorldCollision"), TEXT("Pmx_AllowWorldCollision_Desc") }
    };

    const FMMDPropertyTextOverride GVmdOverrides[] = {
        { GET_MEMBER_NAME_CHECKED(UMMDVmdImportOptions, ImportType), TEXT("Category_VMD"), TEXT("Vmd_ImportType"), TEXT("Vmd_ImportType_Desc") },
        { GET_MEMBER_NAME_CHECKED(UMMDVmdImportOptions, TargetSkeletalMesh), TEXT("Category_Character"), TEXT("Vmd_TargetSkeletalMesh"), TEXT("Vmd_TargetSkeletalMesh_Desc") },
        { GET_MEMBER_NAME_CHECKED(UMMDVmdImportOptions, CharacterBakeRate), TEXT("Category_Character"), TEXT("Vmd_CharacterBakeRate"), TEXT("Vmd_CharacterBakeRate_Desc") },
        { GET_MEMBER_NAME_CHECKED(UMMDVmdImportOptions, CameraFrameRate), TEXT("Category_Camera"), TEXT("Vmd_CameraFrameRate"), TEXT("Vmd_CameraFrameRate_Desc") },
        { GET_MEMBER_NAME_CHECKED(UMMDVmdImportOptions, bCameraKeyframesOnly), TEXT("Category_Camera"), TEXT("Vmd_CameraKeyframesOnly"), TEXT("Vmd_CameraKeyframesOnly_Desc") },
        { GET_MEMBER_NAME_CHECKED(UMMDVmdImportOptions, bSeparateMotionAndExpression), TEXT("Category_Character"), TEXT("Vmd_SeparateMotionAndExpression"), TEXT("Vmd_SeparateMotionAndExpression_Desc") }
    };

    void ApplyLocalizedPropertyTexts(UObject& OptionsObject)
    {
        auto ApplyOverrides = [](UClass& Class, const FMMDPropertyTextOverride* Overrides, const int32 Count)
        {
            for (int32 Index = 0; Index < Count; ++Index)
            {
                FProperty* Property = Class.FindPropertyByName(Overrides[Index].Property);
                if (!Property)
                {
                    continue;
                }
                if (Overrides[Index].CategoryId != NAME_None)
                {
                    Property->SetMetaData(TEXT("Category"), *MMDLoc::String(Overrides[Index].CategoryId));
                }
                if (Overrides[Index].NameId != NAME_None)
                {
                    Property->SetMetaData(TEXT("DisplayName"), *MMDLoc::String(Overrides[Index].NameId));
                }
                if (Overrides[Index].DescId != NAME_None)
                {
                    Property->SetMetaData(TEXT("ToolTip"), *MMDLoc::String(Overrides[Index].DescId));
                }
            }
        };

        UClass* OptionsClass = OptionsObject.GetClass();
        ApplyOverrides(*OptionsClass, GPmxOverrides, UE_ARRAY_COUNT(GPmxOverrides));
        ApplyOverrides(*OptionsClass, GVmdOverrides, UE_ARRAY_COUNT(GVmdOverrides));

        // This setting is shared by Import and Reimport, so its three-language
        // text lives in the focused PMX reimport dictionary rather than
        // duplicating the same copy in two localization tables.
        if (FProperty* AntiClippingProperty = OptionsClass->FindPropertyByName(
            GET_MEMBER_NAME_CHECKED(UMMDPmxImportOptions, bEnableArmAntiClipping)))
        {
            AntiClippingProperty->SetMetaData(
                TEXT("Category"), *MMDLoc::String(TEXT("Category_Rig")));
            AntiClippingProperty->SetMetaData(
                TEXT("DisplayName"), *MMDLoc::PmxReimportString(TEXT("PmxHandAntiClipping")));
            AntiClippingProperty->SetMetaData(
                TEXT("ToolTip"), *MMDLoc::PmxReimportString(TEXT("PmxHandAntiClippingDesc")));
        }

        auto LocalizeEnumEntries = [](UEnum& Enum, std::initializer_list<TPair<FName, FName>> EntryKeys)
        {
            for (const TPair<FName, FName>& Entry : EntryKeys)
            {
                const FString ShortName = Entry.Key.ToString();
                for (int32 NameIndex = 0; NameIndex < Enum.NumEnums(); ++NameIndex)
                {
                    if (Enum.GetNameStringByIndex(NameIndex).EndsWith(ShortName))
                    {
                        Enum.SetMetaData(TEXT("DisplayName"), *MMDLoc::String(Entry.Value), NameIndex);
                        break;
                    }
                }
            }
        };

        if (UEnum* PmxAssetTypeEnum = StaticEnum<EMMDPmxAssetType>())
        {
            LocalizeEnumEntries(*PmxAssetTypeEnum,
                {
                    { TEXT("Character"), TEXT("Enum_PmxAssetType_Character") },
                    { TEXT("Scene"), TEXT("Enum_PmxAssetType_Scene") }
                });
        }
        if (UEnum* ImportTypeEnum = StaticEnum<EMMDVmdImportType>())
        {
            LocalizeEnumEntries(*ImportTypeEnum,
                {
                    { TEXT("Auto"), TEXT("Enum_ImportType_Auto") },
                    { TEXT("CharacterMotion"), TEXT("Enum_ImportType_Character") },
                    { TEXT("Camera"), TEXT("Enum_ImportType_Camera") }
                });
        }
        if (UEnum* FrameRateEnum = StaticEnum<EMMDSequencerFrameRate>())
        {
            LocalizeEnumEntries(*FrameRateEnum,
                {
                    { TEXT("Fps30"), TEXT("Enum_FrameRate_30") },
                    { TEXT("Fps60"), TEXT("Enum_FrameRate_60") }
                });
        }
    }
}

bool ShowMmdImportOptionsDialog(UObject& OptionsObject, const FText& Title, EMMDImportDialogMode Mode)
{
    if (Cast<UMMDPmxImportOptions>(&OptionsObject))
    {
        MMDArmConstraintCorrectionRequest::ClearImport();
    }

    FPropertyEditorModule& PropertyEditor = FModuleManager::LoadModuleChecked<FPropertyEditorModule>(TEXT("PropertyEditor"));
    FDetailsViewArgs DetailsArgs;
    DetailsArgs.bAllowSearch = false;
    DetailsArgs.bHideSelectionTip = true;
    DetailsArgs.NameAreaSettings = FDetailsViewArgs::HideNameArea;
    TSharedRef<IDetailsView> Details = PropertyEditor.CreateDetailView(DetailsArgs);
    if (Mode != EMMDImportDialogMode::All)
    {
        const bool bCamera = Mode == EMMDImportDialogMode::Camera;
        Details->SetIsPropertyVisibleDelegate(FIsPropertyVisible::CreateLambda(
            [bCamera](const FPropertyAndParent& PropertyAndParent)
            {
                const FName PropertyName = PropertyAndParent.Property.GetFName();
                if (PropertyName == GET_MEMBER_NAME_CHECKED(UMMDVmdImportOptions, ImportType))
                {
                    return false;
                }

                const bool bCharacterProperty =
                    PropertyName == GET_MEMBER_NAME_CHECKED(UMMDVmdImportOptions, TargetSkeletalMesh) ||
                    PropertyName == GET_MEMBER_NAME_CHECKED(UMMDVmdImportOptions, CharacterBakeRate) ||
                    PropertyName == GET_MEMBER_NAME_CHECKED(UMMDVmdImportOptions, bSeparateMotionAndExpression);
                const bool bCameraProperty =
                    PropertyName == GET_MEMBER_NAME_CHECKED(UMMDVmdImportOptions, CameraFrameRate) ||
                    PropertyName == GET_MEMBER_NAME_CHECKED(UMMDVmdImportOptions, bCameraKeyframesOnly);
                return bCamera ? bCameraProperty : bCharacterProperty;
            }));
    }

    ApplyLocalizedPropertyTexts(OptionsObject);
    Details->SetObject(&OptionsObject);

    bool bAccepted = false;
    TSharedRef<SWindow> Window = SNew(SWindow)
        .Title(Title)
        .ClientSize(FVector2D(520, 430))
        .SupportsMinimize(false)
        .SupportsMaximize(false);
    Window->SetContent(
        SNew(SBorder)
        .Padding(10)
        [
            SNew(SVerticalBox)
            + SVerticalBox::Slot()
            .FillHeight(1.0f)
            [
                Details
            ]
            + SVerticalBox::Slot()
            .AutoHeight()
            .HAlign(HAlign_Right)
            .Padding(0, 10, 0, 0)
            [
                SNew(SHorizontalBox)
                + SHorizontalBox::Slot()
                .AutoWidth()
                .Padding(4, 0)
                [
                    SNew(SButton)
                    .Text(MMDLoc::Text(TEXT("ImportButton")))
                    .OnClicked_Lambda([&bAccepted, &OptionsObject, Window]()
                    {
                        if (const UMMDPmxImportOptions* PmxOptions =
                            Cast<UMMDPmxImportOptions>(&OptionsObject))
                        {
                            MMDArmConstraintCorrectionRequest::SetImport(
                                PmxOptions->bEnableArmAntiClipping);
                            FMMDArmAntiClippingBuilder::SetPendingImportEnabled(
                                PmxOptions->bEnableArmAntiClipping);
                        }
                        bAccepted = true;
                        Window->RequestDestroyWindow();
                        return FReply::Handled();
                    })
                ]
                + SHorizontalBox::Slot()
                .AutoWidth()
                .Padding(4, 0)
                [
                    SNew(SButton)
                    .Text(MMDLoc::Text(TEXT("CancelButton")))
                    .OnClicked_Lambda([Window]()
                    {
                        Window->RequestDestroyWindow();
                        return FReply::Handled();
                    })
                ]
            ]
        ]);

    GEditor->EditorAddModalWindow(Window);
    return bAccepted;
}

bool ShowMmdPmxReimportOptionsDialog(FMMDPmxReimportOptions& Options)
{
    MMDArmConstraintCorrectionRequest::ClearReimport();

    bool bAccepted = false;
    TSharedRef<SWindow> Window = SNew(SWindow)
        .Title(MMDLoc::PmxReimportText(TEXT("PmxReimportOptionsTitle")))
        .ClientSize(FVector2D(620, 570))
        .SupportsMinimize(false)
        .SupportsMaximize(false);

    TSharedRef<SVerticalBox> OptionList = SNew(SVerticalBox);

    OptionList->AddSlot()
    .AutoHeight()
    .Padding(2, 6)
    [
        SNew(SCheckBox)
        .IsChecked_Lambda([&Options]()
        {
            return Options.bOverwriteMeshAndSkeleton
                ? ECheckBoxState::Checked : ECheckBoxState::Unchecked;
        })
        .OnCheckStateChanged_Lambda([&Options](ECheckBoxState State)
        {
            // Skeletal Mesh and Skeleton remain one indivisible core option.
            // Companion assets are intentionally NOT cleared here: users may
            // preserve the core pair while regenerating IKR/RTG, Post, physics,
            // Control Rig or materials against that preserved core.
            Options.bOverwriteMeshAndSkeleton = State == ECheckBoxState::Checked;
        })
        [
            SNew(STextBlock)
            .Text(MMDLoc::PmxReimportText(TEXT("PmxReimportOverwriteMeshSkeleton")))
        ]
    ];

    auto AddOption = [&OptionList](FName TextId, bool* Value, const bool* EnabledValue = nullptr)
    {
        OptionList->AddSlot()
        .AutoHeight()
        .Padding(2, 6)
        [
            SNew(SCheckBox)
            .IsEnabled_Lambda([EnabledValue]()
            {
                return !EnabledValue || *EnabledValue;
            })
            .IsChecked_Lambda([Value, EnabledValue]()
            {
                const bool bEffectiveEnabled = !EnabledValue || *EnabledValue;
                return bEffectiveEnabled && Value && *Value
                    ? ECheckBoxState::Checked : ECheckBoxState::Unchecked;
            })
            .OnCheckStateChanged_Lambda([Value](ECheckBoxState State)
            {
                if (Value)
                {
                    *Value = State == ECheckBoxState::Checked;
                }
            })
            [
                SNew(STextBlock)
                .Text(MMDLoc::PmxReimportText(TextId))
            ]
        ];
    };

    AddOption(TEXT("PmxReimportOverwriteMaterials"), &Options.bOverwriteMaterials);
    AddOption(TEXT("PmxReimportOverwritePhysics"), &Options.bOverwritePhysicsAsset);
    AddOption(TEXT("PmxReimportOverwritePostProcess"), &Options.bOverwritePostProcessAnimBlueprint);
    AddOption(TEXT("PmxReimportHandAntiClipping"), &Options.bEnableArmAntiClipping,
        &Options.bOverwritePostProcessAnimBlueprint);
    AddOption(TEXT("PmxReimportAllowWorldCollision"), &Options.bAllowWorldCollision,
        &Options.bOverwritePostProcessAnimBlueprint);
    AddOption(TEXT("PmxReimportOverwriteIKRig"), &Options.bOverwriteIKRig);
    AddOption(TEXT("PmxReimportOverwriteControlRigs"), &Options.bOverwriteControlRigs);

    Window->SetContent(
        SNew(SBorder)
        .Padding(16)
        [
            SNew(SVerticalBox)
            + SVerticalBox::Slot()
            .AutoHeight()
            .Padding(0, 0, 0, 12)
            [
                SNew(STextBlock)
                .Text(MMDLoc::PmxReimportText(TEXT("PmxReimportOptionsMessage")))
                .AutoWrapText(true)
            ]
            + SVerticalBox::Slot()
            .FillHeight(1.0f)
            [
                OptionList
            ]
            + SVerticalBox::Slot()
            .AutoHeight()
            .HAlign(HAlign_Right)
            .Padding(0, 12, 0, 0)
            [
                SNew(SHorizontalBox)
                + SHorizontalBox::Slot()
                .AutoWidth()
                .Padding(4, 0)
                [
                    SNew(SButton)
                    .Text(MMDLoc::PmxReimportText(TEXT("PmxReimportProceedButton")))
                    .OnClicked_Lambda([&bAccepted, &Options, Window]()
                    {
                        if (Options.bOverwritePostProcessAnimBlueprint)
                        {
                            MMDArmConstraintCorrectionRequest::SetReimport(
                                Options.bEnableArmAntiClipping);
                            FMMDArmAntiClippingBuilder::SetPendingReimportOptions(
                                Options.bEnableArmAntiClipping,
                                true);
                        }
                        else
                        {
                            MMDArmConstraintCorrectionRequest::ClearReimport();
                            // The two dependent Post Process options may retain
                            // their user preference while disabled, but their
                            // effective value for this Reimport must be false.
                            FMMDArmAntiClippingBuilder::SetPendingReimportOptions(
                                false,
                                false);
                        }
                        bAccepted = true;
                        Window->RequestDestroyWindow();
                        return FReply::Handled();
                    })
                ]
                + SHorizontalBox::Slot()
                .AutoWidth()
                .Padding(4, 0)
                [
                    SNew(SButton)
                    .Text(MMDLoc::Text(TEXT("CancelButton")))
                    .OnClicked_Lambda([Window]()
                    {
                        Window->RequestDestroyWindow();
                        return FReply::Handled();
                    })
                ]
            ]
        ]);

    GEditor->EditorAddModalWindow(Window);
    return bAccepted;
}

void ShowMmdPmxSkeletonCompatibilityBlockedDialog(const FString& Reason)
{
    const FText Message = FText::Format(
        MMDLoc::PmxReimportText(TEXT("PmxReimportSkeletonBlockedMessage")),
        FText::FromString(Reason));
    FMessageDialog::Open(
        EAppMsgType::Ok,
        Message,
        MMDLoc::PmxReimportText(TEXT("PmxReimportSkeletonBlockedTitle")));
}

EMMDImportConflictResponse ShowMmdImportConflictDialog(EMMDImportConflictMode Mode)
{
    const bool bIsPmx = Mode == EMMDImportConflictMode::Pmx || Mode == EMMDImportConflictMode::PmxBlocked;
    const bool bAllowAppend = !bIsPmx;
    const bool bAllowPmxReimport = Mode == EMMDImportConflictMode::Pmx;
    const FName TitleId = Mode == EMMDImportConflictMode::VmdCharacter
        ? TEXT("VmdCharacterConflictTitle")
        : Mode == EMMDImportConflictMode::VmdCamera
            ? TEXT("VmdCameraConflictTitle")
            : TEXT("PmxConflictTitle");
    const FText Message = bAllowPmxReimport
        ? MMDLoc::PmxReimportText(TEXT("PmxReimportConflictMessage"))
        : bIsPmx
            ? MMDLoc::Text(TEXT("PmxConflictMessage"))
            : MMDLoc::Text(TEXT("VmdConflictMessage"));

    EMMDImportConflictResponse Response = EMMDImportConflictResponse::AbandonImport;
    TSharedRef<SWindow> Window = SNew(SWindow)
        .Title(MMDLoc::Text(TitleId))
        .ClientSize(FVector2D(680, bAllowPmxReimport ? 320 : 230))
        .SupportsMinimize(false)
        .SupportsMaximize(false);

    TSharedRef<SHorizontalBox> Buttons = SNew(SHorizontalBox);
    if (bAllowAppend)
    {
        Buttons->AddSlot()
        .AutoWidth()
        .Padding(4, 0)
        [
            SNew(SButton)
            .Text(MMDLoc::Text(TEXT("AppendImportButton")))
            .OnClicked_Lambda([&Response, Window]()
            {
                Response = EMMDImportConflictResponse::AppendImport;
                Window->RequestDestroyWindow();
                return FReply::Handled();
            })
        ];
    }
    if (bAllowPmxReimport)
    {
        Buttons->AddSlot()
        .AutoWidth()
        .Padding(4, 0)
        [
            SNew(SButton)
            .Text(MMDLoc::PmxReimportText(TEXT("PmxReimportButton")))
            .OnClicked_Lambda([&Response, Window]()
            {
                Response = EMMDImportConflictResponse::ReimportPmx;
                Window->RequestDestroyWindow();
                return FReply::Handled();
            })
        ];
    }
    Buttons->AddSlot()
    .AutoWidth()
    .Padding(4, 0)
    [
        SNew(SButton)
        .Text(MMDLoc::Text(TEXT("AbandonImportButton")))
        .OnClicked_Lambda([Window]()
        {
            Window->RequestDestroyWindow();
            return FReply::Handled();
        })
    ];

    Window->SetContent(
        SNew(SBorder)
        .Padding(18)
        [
            SNew(SVerticalBox)
            + SVerticalBox::Slot()
            .FillHeight(1.0f)
            [
                SNew(STextBlock)
                .Text(Message)
                .AutoWrapText(true)
            ]
            + SVerticalBox::Slot()
            .AutoHeight()
            .HAlign(HAlign_Right)
            .Padding(0, 16, 0, 0)
            [
                Buttons
            ]
        ]);

    GEditor->EditorAddModalWindow(Window);
    return Response;
}
