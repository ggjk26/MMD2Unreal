#pragma once

#include "CoreMinimal.h"
#include "EditorReimportHandler.h"
#include "Factories/Factory.h"
#include "MMDVmdFactory.generated.h"

class UMMDVmdImportOptions;

UCLASS()
class MMD2UNREALEDITOR_API UMMDVmdFactory : public UFactory, public FReimportHandler
{
    GENERATED_BODY()

public:
    UMMDVmdFactory();

    virtual bool FactoryCanImport(const FString& Filename) override;
    virtual bool ConfigureProperties() override;
    virtual bool IsAutomatedImport() const override;
    virtual UObject* FactoryCreateFile(UClass* InClass, UObject* InParent, FName InName, EObjectFlags Flags,
        const FString& Filename, const TCHAR* Parms, FFeedbackContext* Warn, bool& bOutOperationCanceled) override;

    //~ Begin FReimportHandler Interface
    virtual bool CanReimport(UObject* Obj, TArray<FString>& OutFilenames) override;
    virtual void SetReimportPaths(UObject* Obj, const TArray<FString>& NewReimportPaths) override;
    virtual EReimportResult::Type Reimport(UObject* Obj) override;
    virtual int32 GetPriority() const override;
    virtual void PostImportCleanUp() override { CleanUp(); }
    //~ End FReimportHandler Interface

private:
    UPROPERTY(Transient)
    TObjectPtr<UMMDVmdImportOptions> ImportOptions;
};
