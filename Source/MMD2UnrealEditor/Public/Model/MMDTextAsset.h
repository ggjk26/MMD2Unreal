#pragma once

#include "CoreMinimal.h"
#include "Engine/DataAsset.h"
#include "MMDTextAsset.generated.h"

/**
 * Source text companion generated for an imported PMX model.
 *
 * The asset is intentionally source-derived and read-only in the editor;
 * reimporting the PMX updates the same asset instead of creating duplicates.
 */
UCLASS(BlueprintType)
class MMD2UNREALEDITOR_API UMMDTextAsset : public UDataAsset
{
    GENERATED_BODY()

public:
    UPROPERTY(VisibleAnywhere, Category = "MMD", meta = (MultiLine = "true"))
    FString Text;
};
