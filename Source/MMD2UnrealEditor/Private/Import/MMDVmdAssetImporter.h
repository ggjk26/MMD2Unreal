#pragma once

#include "CoreMinimal.h"
#include "UObject/ObjectMacros.h"

class UMMDVmdImportOptions;

class FMMDVmdAssetImporter
{
public:
    static UObject* Import(const FString& Filename, UObject* InParent, FName InName, EObjectFlags Flags,
        const UMMDVmdImportOptions& Options, FText& OutError, TArray<FString>& OutWarnings);
};
