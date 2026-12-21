#pragma once

#include "CoreMinimal.h"
#include "Engine/DataAsset.h"
#include "MMDModelData.generated.h"

class USkeletalMesh;

UENUM(BlueprintType)
enum class EMMDBonePhysicsRole : uint8
{
    None,
    KinematicDriver,
    Dynamic,
    DynamicWithBone
};

UENUM(BlueprintType)
enum class EMMDBonePhysicsOverride : uint8
{
    Auto,
    Animation,
    Physics
};

USTRUCT(BlueprintType)
struct MMD2UNREALEDITOR_API FMMDModelBoneData
{
    GENERATED_BODY()

    UPROPERTY(VisibleAnywhere, Category = "MMD")
    int32 SourceIndex = INDEX_NONE;

    UPROPERTY(VisibleAnywhere, Category = "MMD")
    FString SourceNameJP;

    UPROPERTY(VisibleAnywhere, Category = "MMD")
    FString SourceNameEN;

    UPROPERTY(VisibleAnywhere, Category = "MMD")
    FName AssetName;

    UPROPERTY(VisibleAnywhere, Category = "MMD")
    FVector3f RefLocalTranslationMmd = FVector3f::ZeroVector;

    UPROPERTY(VisibleAnywhere, Category = "Physics")
    EMMDBonePhysicsRole ImportedPhysicsRole = EMMDBonePhysicsRole::None;

    UPROPERTY(EditAnywhere, Category = "Physics")
    EMMDBonePhysicsOverride PhysicsOverride = EMMDBonePhysicsOverride::Auto;
};

USTRUCT(BlueprintType)
struct MMD2UNREALEDITOR_API FMMDModelBoneGroup
{
    GENERATED_BODY()

    UPROPERTY(VisibleAnywhere, Category = "MMD")
    FString GroupNameJP;

    UPROPERTY(VisibleAnywhere, Category = "MMD")
    FString GroupNameEN;

    UPROPERTY(VisibleAnywhere, Category = "MMD")
    bool bSpecial = false;

    UPROPERTY(VisibleAnywhere, Category = "MMD")
    TArray<FName> BoneNames;
};

USTRUCT(BlueprintType)
struct MMD2UNREALEDITOR_API FMMDUserBoneGroup
{
    GENERATED_BODY()

    UPROPERTY(EditAnywhere, Category = "MMD")
    FName GroupName;

    UPROPERTY(EditAnywhere, Category = "MMD")
    TArray<FName> BoneNames;
};

USTRUCT(BlueprintType)
struct MMD2UNREALEDITOR_API FMMDModelMorphData
{
    GENERATED_BODY()

    UPROPERTY(VisibleAnywhere, Category = "MMD")
    FString SourceNameJP;

    UPROPERTY(VisibleAnywhere, Category = "MMD")
    FName AssetName;
};

UCLASS(BlueprintType)
class MMD2UNREALEDITOR_API UMMDModelData : public UDataAsset
{
    GENERATED_BODY()

public:
    UPROPERTY(VisibleAnywhere, Category = "Source")
    TSoftObjectPtr<USkeletalMesh> SkeletalMesh;

    UPROPERTY(VisibleAnywhere, Category = "Source")
    FString SourcePmxFile;

    UPROPERTY(VisibleAnywhere, Category = "Source")
    FString SourceHash;

    UPROPERTY(VisibleAnywhere, Category = "Source")
    FString ModelNameJP;

    UPROPERTY(VisibleAnywhere, Category = "Source")
    double CentimetersPerMmdUnit = 8.0;

    UPROPERTY(EditAnywhere, Category = "Bones", meta = (EditFixedSize))
    TArray<FMMDModelBoneData> Bones;

    UPROPERTY(VisibleAnywhere, Category = "Groups")
    TArray<FMMDModelBoneGroup> SourceDisplayFrames;

    UPROPERTY(EditAnywhere, Category = "Groups")
    TArray<FMMDUserBoneGroup> UserBoneGroups;

    UPROPERTY(VisibleAnywhere, Category = "Morphs")
    TArray<FMMDModelMorphData> Morphs;

    const FMMDModelBoneData* FindBone(FName AssetName) const;
    bool IsEffectivePhysicsBone(FName AssetName) const;
    void GetEffectivePhysicsBones(TSet<FName>& OutBoneNames) const;
    void GetUnclassifiedBones(TSet<FName>& OutBoneNames) const;
};

class MMD2UNREALEDITOR_API FMMDModelDataUtils
{
public:
    static FString GetExpectedAssetName(const USkeletalMesh& Mesh);
    static FString GetExpectedObjectPath(const USkeletalMesh& Mesh);
    static UMMDModelData* FindForMesh(const USkeletalMesh& Mesh);
    static UMMDModelData* FindOrCreateForMesh(USkeletalMesh& Mesh, TArray<FString>& OutWarnings);
    static UMMDModelData* SyncFromPmxFile(USkeletalMesh& Mesh, const FString& PmxFilename, TArray<FString>& OutWarnings);
};
