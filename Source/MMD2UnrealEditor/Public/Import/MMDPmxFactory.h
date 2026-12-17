#pragma once

#include "CoreMinimal.h"
#include "EditorReimportHandler.h"
#include "Factories/Factory.h"
#include "Import/MMDImportOptions.h"
#include "MMDPmxFactory.generated.h"

UCLASS()
class MMD2UNREALEDITOR_API UMMDPmxFactory : public UFactory, public FReimportHandler
{
    GENERATED_BODY()

public:
    UMMDPmxFactory();

    virtual bool FactoryCanImport(const FString& Filename) override;
    virtual bool ConfigureProperties() override;
    virtual bool IsAutomatedImport() const override;
    virtual UObject* ImportObject(UClass* InClass, UObject* InOuter, FName InName, EObjectFlags Flags,
        const FString& Filename, const TCHAR* Parms, bool& OutCanceled) override;
    virtual UObject* FactoryCreateFile(UClass* InClass, UObject* InParent, FName InName, EObjectFlags Flags,
        const FString& Filename, const TCHAR* Parms, FFeedbackContext* Warn, bool& bOutOperationCanceled) override;

    // Legacy builder bridge. Reimport V3 no longer discovers policy by scanning
    // every live factory UObject. These accessors expose only the explicitly
    // scoped transaction that owns the current Reimport call.
    static bool GetActiveReimportAssetSelection(
        bool& OutOverwritePhysicsAsset,
        bool& OutOverwritePostProcessAnimBlueprint);

    static bool GetActiveReimportControlRigSelection(
        bool& OutOverwriteControlRigs);

    /** Final value accepted by the current normal PMX import options dialog. */
    bool GetArmAntiClippingImportOption() const
    {
        return ImportOptions ? ImportOptions->bEnableArmAntiClipping : true;
    }

    //~ Begin FReimportHandler Interface
    virtual bool CanReimport(UObject* Obj, TArray<FString>& OutFilenames) override;
    virtual void SetReimportPaths(UObject* Obj, const TArray<FString>& NewReimportPaths) override;
    virtual EReimportResult::Type Reimport(UObject* Obj) override;
    virtual int32 GetPriority() const override;
    virtual void PostImportCleanUp() override { CleanUp(); }
    //~ End FReimportHandler Interface

private:
    UPROPERTY(Transient)
    TObjectPtr<UMMDPmxImportOptions> ImportOptions;

    bool bShowImportOptions = false;
    bool bReimportInProgress = false;

    // Reimport V3 treats the first checkbox as an atomic SkeletalMesh/Skeleton
    // contract. The SkeletalMesh reference skeleton is refreshed from PMX;
    // compatible Skeleton additions/reference-pose changes are synchronized in
    // the same USkeleton UObject. Identity/path replacement is forbidden.
    bool bReimportOverwriteSkeletalMesh = true;
    bool bReimportOverwriteMaterials = true;
    bool bReimportOverwritePhysicsAsset = true;
    bool bReimportOverwritePostProcessAnimBlueprint = true;
    bool bReimportOverwriteIKRig = true;
    bool bReimportOverwriteControlRigs = true;
    bool bReimportAllowWorldCollision = true;
};
