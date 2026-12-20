#pragma once

#include "Commandlets/Commandlet.h"
#include "MMDPluginSmokeCommandlet.generated.h"

// Invoked only by the binary package validation job in a disposable project.
UCLASS()
class UMMDPluginSmokeCommandlet : public UCommandlet
{
    GENERATED_BODY()
public:
    UMMDPluginSmokeCommandlet();
    virtual int32 Main(const FString& Params) override;
};
