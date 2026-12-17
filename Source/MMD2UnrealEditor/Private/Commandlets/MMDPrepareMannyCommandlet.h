#pragma once

#include "Commandlets/Commandlet.h"
#include "MMDPrepareMannyCommandlet.generated.h"

/** Explicit, offline authoring step. Never runs during normal import/startup. */
UCLASS()
class UMMDPrepareMannyCommandlet : public UCommandlet
{
    GENERATED_BODY()
public:
    UMMDPrepareMannyCommandlet();
    virtual int32 Main(const FString& Params) override;
};
