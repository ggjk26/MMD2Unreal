#pragma once

#include "CoreMinimal.h"
#include "EditorFramework/AssetImportData.h"
#include "Engine/AssetUserData.h"
#include "Semantic/MMDBoneSemantic.h"
#include "PMX/MMDPmxSdefMetadata.h"
#include "MMDImportData.generated.h"

namespace MMD { struct FMMDPmxModel; }

USTRUCT()
struct MMD2UNREALEDITOR_API FMMDImportedIkLink
{
    GENERATED_BODY()

    UPROPERTY() int32 BoneIndex = INDEX_NONE;
    UPROPERTY() bool bHasLimit = false;
    UPROPERTY() FVector3f LimitMin = FVector3f::ZeroVector;
    UPROPERTY() FVector3f LimitMax = FVector3f::ZeroVector;
};

USTRUCT()
struct MMD2UNREALEDITOR_API FMMDImportedBone
{
    GENERATED_BODY()

    UPROPERTY() int32 SourceIndex = INDEX_NONE;
    UPROPERTY() FString SourceNameJP;
    UPROPERTY() FString SourceNameEN;
    UPROPERTY() FName AssetName;
    UPROPERTY() int32 ParentIndex = INDEX_NONE;
    UPROPERTY() FVector3f SourcePosition = FVector3f::ZeroVector;
    UPROPERTY() FVector3f RefLocalTranslation = FVector3f::ZeroVector;
    UPROPERTY() int32 TransformLayer = 0;
    UPROPERTY() uint16 BoneFlags = 0;
    UPROPERTY() int32 AppendParentIndex = INDEX_NONE;
    UPROPERTY() float AppendRatio = 0.0f;
    UPROPERTY() FVector3f FixedAxis = FVector3f::ZeroVector;
    UPROPERTY() int32 IkTargetIndex = INDEX_NONE;
    UPROPERTY() int32 IkLoopCount = 0;
    UPROPERTY() float IkAngleLimit = 0.0f;
    UPROPERTY() TArray<FMMDImportedIkLink> IkLinks;
    UPROPERTY() FMMDBoneSemanticMapping SemanticMapping;
};

USTRUCT()
struct MMD2UNREALEDITOR_API FMMDImportedMorph
{
    GENERATED_BODY()

    UPROPERTY() FString SourceNameJP;
    UPROPERTY() FName AssetName;
    UPROPERTY() uint8 SourceType = 0;
    UPROPERTY() uint8 Panel = 0;
};

UCLASS()
class MMD2UNREALEDITOR_API UMMDPmxImportData : public UAssetImportData
{
    GENERATED_BODY()

public:
    virtual void PostInitProperties() override;
    void SetSourceDeformationMetadata(const MMD::FMMDPmxModel& Model);

    UPROPERTY(VisibleAnywhere, Category = "MMD") FString SourceHash;
    UPROPERTY(VisibleAnywhere, Category = "MMD") FString ModelNameJP;
    UPROPERTY(VisibleAnywhere, Category = "MMD") float PmxVersion = 0.0f;
    UPROPERTY(VisibleAnywhere, Category = "MMD") double CentimetersPerMmdUnit = 8.0;
    // Keep the CDO default at the legacy value. Newly created import data is
    // stamped with the current version in PostInitProperties; loaded v1 assets
    // therefore do not silently masquerade as v2 when the plugin is upgraded.
    UPROPERTY(VisibleAnywhere, Category = "MMD") int32 CoordinateConversionVersion = 1;
    UPROPERTY(VisibleAnywhere, Category = "MMD") bool bGeneratedRoot = false;
    UPROPERTY(VisibleAnywhere, Category = "MMD") bool bEnableArmAntiClipping = true;
    UPROPERTY() TArray<FMMDImportedBone> Bones;
    UPROPERTY() TArray<FMMDImportedMorph> Morphs;
    UPROPERTY() FMMDPmxSdefMetadata SdefMetadata;
    UPROPERTY() TArray<FMMDPmxQdefVertexMetadata> QdefMetadata;
};

UCLASS()
class MMD2UNREALEDITOR_API UMMDVmdAssetUserData : public UAssetUserData
{
    GENERATED_BODY()

public:
    virtual void PostInitProperties() override;

    UPROPERTY(VisibleAnywhere, Category = "MMD") FString SourceFile;
    UPROPERTY(VisibleAnywhere, Category = "MMD") FString SourceHash;
    UPROPERTY(VisibleAnywhere, Category = "MMD") FString VmdModelName;
    UPROPERTY(VisibleAnywhere, Category = "MMD") int32 SampleRate = 30;
    // Same legacy-default rule as PMX import data; new assets are explicitly
    // stamped with MMD::CurrentCoordinateConversionVersion at construction.
    UPROPERTY(VisibleAnywhere, Category = "MMD") int32 CoordinateConversionVersion = 1;
    UPROPERTY(VisibleAnywhere, Category = "MMD") bool bCameraData = false;
    UPROPERTY(VisibleAnywhere, Category = "MMD") bool bExpressionData = false;
    UPROPERTY(VisibleAnywhere, Category = "MMD") bool bOriginalCameraDataAvailable = false;
    UPROPERTY(VisibleAnywhere, Category = "MMD") FString FilmbackPreset = TEXT("MMD Tools Vertical 32mm");
    UPROPERTY() TArray<uint8> OriginalVmdData;
};
