#include "Import/MMDVmdFactory.h"

#include "Import/MMDImportConflict.h"
#include "Import/MMDImportDialog.h"
#include "Import/MMDImportData.h"
#include "Import/MMDImportOptions.h"
#include "Import/MMDLocalization.h"
#include "Import/MMDVmdAssetImporter.h"
#include "Interfaces/Interface_AssetUserData.h"
#include "VMD/MMDVmdParser.h"
#include "MMD2UnrealCoreModule.h"
#include "Misc/FeedbackContext.h"
#include "Misc/Paths.h"
#include "UObject/Package.h"

namespace
{
UMMDVmdAssetUserData* GetVmdImportData(UObject* Object)
{
    IInterface_AssetUserData* UserDataOwner = Cast<IInterface_AssetUserData>(Object);
    return UserDataOwner
        ? Cast<UMMDVmdAssetUserData>(
            UserDataOwner->GetAssetUserDataOfClass(UMMDVmdAssetUserData::StaticClass()))
        : nullptr;
}
}

UMMDVmdFactory::UMMDVmdFactory()
{
    SupportedClass = UObject::StaticClass();
    Formats.Add(TEXT("vmd;MikuMikuDance VMD motion or camera"));
    bCreateNew = false;
    bEditorImport = true;
}

bool UMMDVmdFactory::FactoryCanImport(const FString& Filename)
{
    return FPaths::GetExtension(Filename).Equals(TEXT("vmd"), ESearchCase::IgnoreCase);
}

bool UMMDVmdFactory::IsAutomatedImport() const
{
    return UFactory::IsAutomatedImport() || IsAutomatedReimport();
}

bool UMMDVmdFactory::CanReimport(UObject* Obj, TArray<FString>& OutFilenames)
{
    const UMMDVmdAssetUserData* ImportData = GetVmdImportData(Obj);
    if (!ImportData || ImportData->bExpressionData ||
        ImportData->SourceFile.IsEmpty() || !FactoryCanImport(ImportData->SourceFile))
    {
        return false;
    }

    OutFilenames.Add(ImportData->SourceFile);
    return true;
}

void UMMDVmdFactory::SetReimportPaths(UObject* Obj, const TArray<FString>& NewReimportPaths)
{
    if (NewReimportPaths.Num() != 1 || NewReimportPaths[0].IsEmpty())
    {
        return;
    }

    if (UMMDVmdAssetUserData* ImportData = GetVmdImportData(Obj))
    {
        ImportData->Modify();
        ImportData->SourceFile = FPaths::ConvertRelativePathToFull(NewReimportPaths[0]);
        Obj->MarkPackageDirty();
    }
}

EReimportResult::Type UMMDVmdFactory::Reimport(UObject* Obj)
{
    UMMDVmdAssetUserData* ImportData = GetVmdImportData(Obj);
    if (!Obj || !ImportData || ImportData->bExpressionData)
    {
        return EReimportResult::Failed;
    }

    const FString SourceFilename = PreferredReimportPath.IsEmpty()
        ? ImportData->SourceFile
        : PreferredReimportPath;
    PreferredReimportPath.Reset();
    if (SourceFilename.IsEmpty() || !FactoryCanImport(SourceFilename))
    {
        return EReimportResult::Failed;
    }

    bool bCanceled = false;
    UObject* Result = ImportObject(
        Obj->GetClass(),
        Obj->GetOutermost(),
        Obj->GetFName(),
        RF_Public | RF_Standalone,
        SourceFilename,
        nullptr,
        bCanceled);
    if (Result)
    {
        return EReimportResult::Succeeded;
    }
    return bCanceled ? EReimportResult::Cancelled : EReimportResult::Failed;
}

int32 UMMDVmdFactory::GetPriority() const
{
    // Beat generic animation reimport handlers, while CanReimport keeps this
    // factory strictly limited to assets carrying RedialC VMD metadata.
    return ImportPriority + 100;
}

bool UMMDVmdFactory::ConfigureProperties()
{
    ImportOptions = NewObject<UMMDVmdImportOptions>(this);
    // UFactory::ConfigureProperties is called before FactoryCreateFile knows
    // the selected filename.  Defer the VMD dialog until after the file has
    // been parsed so the factory can route camera files and character motion
    // files to different option panels automatically.
    return true;
}

UObject* UMMDVmdFactory::FactoryCreateFile(UClass* InClass, UObject* InParent, FName InName, EObjectFlags Flags,
    const FString& Filename, const TCHAR* Parms, FFeedbackContext* Warn, bool& bOutOperationCanceled)
{
    bOutOperationCanceled = false;
    if (!ImportOptions) ImportOptions = NewObject<UMMDVmdImportOptions>(this);

    MMD::FMMDVmdMotion Motion;
    const MMD::FMMDParseResult ParseResult = MMD::FMMDVmdParser::ParseFile(Filename, Motion);
    if (!ParseResult.bSuccess)
    {
        const FString Message = FString::Printf(
            TEXT("VMD parse failed at byte %lld: %s"), ParseResult.ErrorOffset, *ParseResult.Error);
        UE_LOG(LogMMD2Unreal, Error, TEXT("%s"), *Message);
        if (Warn) Warn->Logf(ELogVerbosity::Error, TEXT("%s"), *Message);
        return nullptr;
    }

    const bool bIsCamera = !Motion.CameraKeys.IsEmpty() &&
        Motion.BoneKeys.IsEmpty() && Motion.MorphKeys.IsEmpty();
    ImportOptions->ImportType = bIsCamera
        ? EMMDVmdImportType::Camera
        : EMMDVmdImportType::CharacterMotion;

    const bool bDestinationExists = IsValid(InParent) &&
        (MMDImportConflict::DestinationExists(*InParent, InName) ||
            (!bIsCamera && MMDImportConflict::ExpressionDestinationExists(*InParent, InName)));
    bool bIncrementalImport = false;
    if (bDestinationExists)
    {
        if (IsAutomatedImport())
        {
            const FString Message = MMDLoc::String(TEXT("VmdConflictMessage"));
            UE_LOG(LogMMD2Unreal, Error, TEXT("%s"), *Message);
            if (Warn) Warn->Logf(ELogVerbosity::Error, TEXT("%s"), *Message);
            bOutOperationCanceled = true;
            return nullptr;
        }

        const EMMDImportConflictMode ConflictMode = bIsCamera
            ? EMMDImportConflictMode::VmdCamera
            : EMMDImportConflictMode::VmdCharacter;
        if (ShowMmdImportConflictDialog(ConflictMode) != EMMDImportConflictResponse::AppendImport)
        {
            bOutOperationCanceled = true;
            return nullptr;
        }
        bIncrementalImport = true;
    }

    if (!IsAutomatedImport())
    {
        const FText Title = bIsCamera
            ? MMDLoc::Text(TEXT("VmdCameraImportTitle"))
            : MMDLoc::Text(TEXT("VmdCharacterImportTitle"));
        const EMMDImportDialogMode DialogMode = bIsCamera
            ? EMMDImportDialogMode::Camera
            : EMMDImportDialogMode::Character;
        if (!ShowMmdImportOptionsDialog(*ImportOptions, Title, DialogMode))
        {
            bOutOperationCanceled = true;
            return nullptr;
        }
    }

    UObject* ImportParent = InParent;
    FName ImportName = InName;
    if (bIncrementalImport)
    {
        FString IncrementalPackageName;
        if (!MMDImportConflict::FindIncrementalDestination(
            *InParent,
            InName,
            !bIsCamera && ImportOptions->bSeparateMotionAndExpression,
            IncrementalPackageName,
            ImportName))
        {
            const FString Message = TEXT("Unable to find a free incremental VMD import destination");
            UE_LOG(LogMMD2Unreal, Error, TEXT("%s"), *Message);
            if (Warn) Warn->Logf(ELogVerbosity::Error, TEXT("%s"), *Message);
            bOutOperationCanceled = true;
            return nullptr;
        }
        ImportParent = CreatePackage(*IncrementalPackageName);
        if (!ImportParent)
        {
            const FString Message = FString::Printf(
                TEXT("Unable to create incremental VMD package '%s'"), *IncrementalPackageName);
            UE_LOG(LogMMD2Unreal, Error, TEXT("%s"), *Message);
            if (Warn) Warn->Logf(ELogVerbosity::Error, TEXT("%s"), *Message);
            bOutOperationCanceled = true;
            return nullptr;
        }
    }

    FText Error;
    TArray<FString> Warnings;
    UObject* Result = FMMDVmdAssetImporter::Import(
        Filename, ImportParent, ImportName, Flags, *ImportOptions, Error, Warnings);
    for (const FString& Message : Warnings) UE_LOG(LogMMD2Unreal, Warning, TEXT("%s"), *Message);
    if (!Result)
    {
        UE_LOG(LogMMD2Unreal, Error, TEXT("%s"), *Error.ToString());
        if (Warn) Warn->Logf(ELogVerbosity::Error, TEXT("%s"), *Error.ToString());
    }
    return Result;
}
