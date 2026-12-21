#pragma once

#include "Animation/BoneReference.h"
#include "Curves/CurveFloat.h"
#include "EdGraph/EdGraphNode.h"
#include "PhysicsEngine/PhysicsAsset.h"
#include "UObject/EnumProperty.h"
#include "UObject/UnrealType.h"

class USkeleton;

namespace MMD
{
// A binary-only KawaiiPhysics installation need not ship its UHT headers.
// Resolve the native classes by script path, never by a short class name.
UClass* KawaiiGraphClass();
UScriptStruct* KawaiiRuntimeStruct();
UEdGraphNode* CreateKawaiiGraphNode(UEdGraph& Graph);
bool IsKawaiiGraphNode(const UEdGraphNode* Node);

// The view is short-lived. Only engine-owned types have typed pointers.
// Kawaii-owned arrays use the loaded module's constructors, stride and destructors.
struct FKawaiiNodeView
{
    FBoneReference* RootBone = nullptr;
    TArray<FBoneReference>* ExcludeBones = nullptr;
    TObjectPtr<UPhysicsAsset>* PhysicsAssetForLimits = nullptr;
    FRuntimeFloatCurve* RadiusCurveData = nullptr;
    FBoneReference* SimulationBaseBone = nullptr;
    FVector* Gravity = nullptr;
    bool* bUseLegacyGravity = nullptr;
    bool* bUseWorldSpaceGravity = nullptr;
    bool* bAllowWorldCollision = nullptr;
    int32* TargetFramerate = nullptr;
    float* Radius = nullptr;
    float* Damping = nullptr;
    float* WorldDampingLocation = nullptr;
    float* WorldDampingRotation = nullptr;
    float* Stiffness = nullptr;
    float* LimitAngle = nullptr;
    FName InvalidField;

    bool Bind(UEdGraphNode& GraphNode);
    bool Bind(void* InNode);
    void ResetInlineLimits() const;
    void ResetRootsAndConstraints() const;
    void AddRoot(FName Name) const;
    TArray<FName> AdditionalRootNames() const;
    void SetBaseBoneSpace(bool bUseBase) const;
    bool IsBaseBoneSpace() const;
    int64 SimulationSpaceValue() const;
    void AddConstraint(FName First, FName Second) const;
    int32 ConstraintCount() const;
    int32 CachedConstraintCount() const;
    TPair<FName, FName> ConstraintNames(int32 Index) const;
    UClass* ConstraintAssetClass() const;
    UObject* ConstraintAsset() const;
    int32 AssetConstraintCount() const;
    bool WriteConstraintAsset(UObject& Asset, USkeleton* Skeleton) const;

private:
    void* Node = nullptr;
    UScriptStruct* Type = nullptr;
    const FArrayProperty* Roots = nullptr;
    const FStructProperty* AdditionalBone = nullptr;
    const FArrayProperty* Constraints = nullptr;
    const FArrayProperty* Cached = nullptr;
    const FStructProperty* Bone1 = nullptr;
    const FStructProperty* Bone2 = nullptr;
    const FBoolProperty* OverrideCompliance = nullptr;
    const FEnumProperty* Compliance = nullptr;
    const FEnumProperty* Space = nullptr;
    const FObjectProperty* AssetField = nullptr;
    int64 Leather = INDEX_NONE;
    int64 BaseSpace = INDEX_NONE;
    int64 ComponentSpace = INDEX_NONE;

    template<typename T>
    bool BindField(const UStruct* Owner, void* Container, FName Name, T*& Out, FName StructName = NAME_None);
};
}
