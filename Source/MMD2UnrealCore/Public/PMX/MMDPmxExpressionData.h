#pragma once
#include "CoreMinimal.h"
#include "Engine/AssetUserData.h"
#include "MMDPmxExpressionData.generated.h"

USTRUCT()
struct MMD2UNREALCORE_API FMMDExpressionBoneOffset
{
    GENERATED_BODY()
    UPROPERTY() FName Bone;
    UPROPERTY() FVector Translation = FVector::ZeroVector;
    UPROPERTY() FQuat Rotation = FQuat::Identity;
};
USTRUCT()
struct MMD2UNREALCORE_API FMMDExpressionReference
{
    GENERATED_BODY()
    UPROPERTY() int32 Index = INDEX_NONE;
    UPROPERTY() float Weight = 0.0f;
};
USTRUCT(BlueprintType)
struct MMD2UNREALCORE_API FMMDExpression
{
    GENERATED_BODY()
    UPROPERTY(VisibleAnywhere, Category="PMX") FString NameJP;
    UPROPERTY(VisibleAnywhere, Category="PMX") FString NameEN;
    UPROPERTY(VisibleAnywhere, Category="PMX") FName Curve;
    UPROPERTY(VisibleAnywhere, Category="PMX") uint8 Panel = 0;
    UPROPERTY(VisibleAnywhere, Category="PMX") uint8 Type = 0;
    UPROPERTY() TArray<FMMDExpressionBoneOffset> Bones;
    UPROPERTY() TArray<FMMDExpressionReference> References;
};
/** Cooked definitions owned by the Skeleton. Indices retain PMX order. */
UCLASS(BlueprintType)
class MMD2UNREALCORE_API UMMDPmxExpressionData : public UAssetUserData
{
    GENERATED_BODY()
public:
    UPROPERTY(VisibleAnywhere, Category="PMX") TArray<FMMDExpression> Expressions;
    void ResolveWeights(TConstArrayView<float> Inputs, TArray<float>& Outputs) const;
};
