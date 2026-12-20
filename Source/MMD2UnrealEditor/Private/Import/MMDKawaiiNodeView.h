#pragma once

#include "AnimGraphNode_KawaiiPhysics.h"
#include "KawaiiPhysicsBoneConstraintsDataAsset.h"
#include "PhysicsEngine/PhysicsAsset.h"
#include "UObject/EnumProperty.h"
#include "UObject/UnrealType.h"
#include <type_traits>

namespace MMD
{
// KawaiiPhysics 1.22 enlarged PhysicsSettings and inserted fields between the
// collision arrays. The engine BuildId does not describe third-party layouts.
// Resolve offsets from the loaded module, including the nested settings.
struct FKawaiiNodeView
{
    FBoneReference* RootBone = nullptr;
    TArray<FBoneReference>* ExcludeBones = nullptr;
    TArray<FKawaiiPhysicsRootBoneSetting>* AdditionalRootBones = nullptr;
    TArray<FModifyBoneConstraint>* BoneConstraints = nullptr;
    TArray<FModifyBoneConstraint>* BoneConstraintsData = nullptr;
    TObjectPtr<UKawaiiPhysicsBoneConstraintsDataAsset>* BoneConstraintsDataAsset = nullptr;
    TObjectPtr<UPhysicsAsset>* PhysicsAssetForLimits = nullptr;
    FRuntimeFloatCurve* RadiusCurveData = nullptr;
    EKawaiiPhysicsSimulationSpace* SimulationSpace = nullptr;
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

    bool Bind(UAnimGraphNode_KawaiiPhysics& GraphNode)
    {
        *this = FKawaiiNodeView{};
        const FStructProperty* Property = FindFProperty<FStructProperty>(GraphNode.GetClass(), TEXT("Node"));
        if (!Property || Property->Struct != FAnimNode_KawaiiPhysics::StaticStruct())
        {
            InvalidField = TEXT("Node");
            return false;
        }
        return Bind(Property->ContainerPtrToValuePtr<void>(&GraphNode));
    }

    bool Bind(void* InNode)
    {
        *this = FKawaiiNodeView{};
        if (!InNode)
        {
            InvalidField = TEXT("Node");
            return false;
        }
        Node = InNode;
        UScriptStruct* Type = FAnimNode_KawaiiPhysics::StaticStruct();
        const FStructProperty* Settings = FindFProperty<FStructProperty>(Type, TEXT("PhysicsSettings"));
        if (!Settings || Settings->Struct->GetFName() != TEXT("KawaiiPhysicsSettings"))
        {
            InvalidField = TEXT("PhysicsSettings");
            return false;
        }
        void* Values = Settings->ContainerPtrToValuePtr<void>(Node);
        bBound = BindField(Type, Node, TEXT("RootBone"), RootBone, TEXT("BoneReference")) &&
            BindField(Type, Node, TEXT("ExcludeBones"), ExcludeBones, TEXT("BoneReference")) &&
            BindField(Type, Node, TEXT("AdditionalRootBones"), AdditionalRootBones, TEXT("KawaiiPhysicsRootBoneSetting")) &&
            BindField(Type, Node, TEXT("BoneConstraints"), BoneConstraints, TEXT("ModifyBoneConstraint")) &&
            BindField(Type, Node, TEXT("BoneConstraintsData"), BoneConstraintsData, TEXT("ModifyBoneConstraint")) &&
            BindField(Type, Node, TEXT("BoneConstraintsDataAsset"), BoneConstraintsDataAsset) &&
            BindField(Type, Node, TEXT("PhysicsAssetForLimits"), PhysicsAssetForLimits) &&
            BindField(Type, Node, TEXT("RadiusCurveData"), RadiusCurveData, TEXT("RuntimeFloatCurve")) &&
            BindField(Type, Node, TEXT("SimulationSpace"), SimulationSpace) &&
            BindField(Type, Node, TEXT("SimulationBaseBone"), SimulationBaseBone, TEXT("BoneReference")) &&
            BindField(Type, Node, TEXT("Gravity"), Gravity, TEXT("Vector")) &&
            BindField(Type, Node, TEXT("bUseLegacyGravity"), bUseLegacyGravity) &&
            BindField(Type, Node, TEXT("bUseWorldSpaceGravity"), bUseWorldSpaceGravity) &&
            BindField(Type, Node, TEXT("bAllowWorldCollision"), bAllowWorldCollision) &&
            BindField(Type, Node, TEXT("TargetFramerate"), TargetFramerate) &&
            BindField(Settings->Struct, Values, TEXT("Radius"), Radius) &&
            BindField(Settings->Struct, Values, TEXT("Damping"), Damping) &&
            BindField(Settings->Struct, Values, TEXT("WorldDampingLocation"), WorldDampingLocation) &&
            BindField(Settings->Struct, Values, TEXT("WorldDampingRotation"), WorldDampingRotation) &&
            BindField(Settings->Struct, Values, TEXT("Stiffness"), Stiffness) &&
            BindField(Settings->Struct, Values, TEXT("LimitAngle"), LimitAngle);
        return bBound;
    }

    void ResetInlineLimits() const
    {
        if (!bBound || !Node)
        {
            return;
        }
        // Use the plugin's own element destructor and stride. Tapered capsules
        // are present only in 1.22 and later.
        for (const TCHAR* Name : { TEXT("SphericalLimits"), TEXT("CapsuleLimits"),
            TEXT("TaperedCapsuleLimits"), TEXT("BoxLimits"), TEXT("PlanarLimits") })
        {
            if (const FArrayProperty* Array = FindFProperty<FArrayProperty>(
                FAnimNode_KawaiiPhysics::StaticStruct(), Name))
            {
                FScriptArrayHelper(Array, Array->ContainerPtrToValuePtr<void>(Node)).EmptyValues();
            }
        }
    }

private:
    void* Node = nullptr;
    bool bBound = false;

    template<typename T>
    bool BindField(const UStruct* Owner, void* Container, FName Name, T*& Out, FName StructName = NAME_None)
    {
        const FProperty* Field = FindFProperty<FProperty>(Owner, Name);
        if (!Field || Field->ArrayDim != 1 || Field->GetSize() != sizeof(T) || !Matches(Field, Out, StructName))
        {
            InvalidField = Name;
            return false;
        }
        Out = Field->ContainerPtrToValuePtr<T>(Container);
        return true;
    }

    template<typename T>
    static bool Matches(const FProperty* Field, T*, FName StructName)
    {
        if constexpr (std::is_same_v<T, float>) return Field->IsA<FFloatProperty>();
        else if constexpr (std::is_same_v<T, int32>) return Field->IsA<FIntProperty>();
        else if constexpr (std::is_same_v<T, bool>)
        {
            const FBoolProperty* Bool = CastField<FBoolProperty>(Field);
            return Bool && Bool->IsNativeBool();
        }
        else if constexpr (std::is_same_v<T, EKawaiiPhysicsSimulationSpace>)
        {
            const FEnumProperty* Enum = CastField<FEnumProperty>(Field);
            return Enum && Enum->GetEnum() &&
                Enum->GetEnum()->GetFName() == TEXT("EKawaiiPhysicsSimulationSpace");
        }
        else
        {
            const FStructProperty* Struct = CastField<FStructProperty>(Field);
            return Struct && Struct->Struct->GetFName() == StructName;
        }
    }

    template<typename T>
    static bool Matches(const FProperty* Field, TArray<T>*, FName StructName)
    {
        const FArrayProperty* Array = CastField<FArrayProperty>(Field);
        return Array && Array->Inner->GetSize() == sizeof(T) &&
            Matches(Array->Inner, static_cast<T*>(nullptr), StructName);
    }

    template<typename T>
    static bool Matches(const FProperty* Field, TObjectPtr<T>*, FName)
    {
        const FObjectProperty* Object = CastField<FObjectProperty>(Field);
        return Object && Object->PropertyClass == T::StaticClass();
    }
};
}
