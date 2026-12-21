#include "Import/MMDControlRigBuilder.h"

#include "MMD2UnrealCoreModule.h"
#include "ControlRigBlueprintFactory.h"
#include "ControlRigBlueprintLegacy.h"
#include "Engine/SkeletalMesh.h"
#include "Evaluation/MMDNormalizedSkeleton.h"
#include "HAL/PlatformTime.h"
#include "Import/MMDImportData.h"
#include "PMX/MMDPmxTypes.h"
#include "RigVMModel/RigVMController.h"
#include "RigVMModel/RigVMGraph.h"
#include "RigVMModel/Nodes/RigVMCommentNode.h"
#include "RigVMModel/Nodes/RigVMUnitNode.h"
#include "Rigs/RigHierarchy.h"
#include "Rigs/RigHierarchyController.h"
#include "Units/Execution/RigUnit_BeginExecution.h"
#include "Units/Execution/RigUnit_InverseExecution.h"
#include "Units/Hierarchy/RigUnit_GetControlTransform.h"
#include "Units/Hierarchy/RigUnit_GetCurveValue.h"
#include "Units/Hierarchy/RigUnit_GetRelativeTransform.h"
#include "Units/Hierarchy/RigUnit_GetTransform.h"
#include "Units/Hierarchy/RigUnit_SetControlTransform.h"
#include "Units/Hierarchy/RigUnit_SetCurveValue.h"
#include "Units/Hierarchy/RigUnit_SetTransform.h"
#include "Units/Highlevel/Hierarchy/RigUnit_TwoBoneIKSimple.h"
#include "RigVMFunctions/Math/RigVMFunction_MathFloat.h"
#include "RigVMFunctions/Math/RigVMFunction_MathVector.h"

namespace
{
using namespace MMD;

enum class EControlRigBodyGroup : uint8
{
    Torso,
    Head,
    LeftArm,
    RightArm,
    LeftHand,
    RightHand,
    LeftLeg,
    RightLeg,
    Count
};

enum class EControlRigArmMode : uint8
{
    HandIk,
    MmdFk
};

const TCHAR* ControlRigAssetPrefix(EControlRigArmMode ArmMode)
{
    return ArmMode == EControlRigArmMode::MmdFk ? TEXT("CRMMD_") : TEXT("CR_");
}

int32 BodyGroupIndex(EControlRigBodyGroup Group)
{
    return static_cast<int32>(Group);
}

FString BodyGroupToken(EControlRigBodyGroup Group)
{
    switch (Group)
    {
    case EControlRigBodyGroup::Torso: return TEXT("Torso");
    case EControlRigBodyGroup::Head: return TEXT("Head");
    case EControlRigBodyGroup::LeftArm: return TEXT("LeftArm");
    case EControlRigBodyGroup::RightArm: return TEXT("RightArm");
    case EControlRigBodyGroup::LeftHand: return TEXT("LeftHand");
    case EControlRigBodyGroup::RightHand: return TEXT("RightHand");
    case EControlRigBodyGroup::LeftLeg: return TEXT("LeftLeg");
    case EControlRigBodyGroup::RightLeg: return TEXT("RightLeg");
    default: return TEXT("Unknown");
    }
}

FString BodyGroupLabel(EControlRigBodyGroup Group)
{
    switch (Group)
    {
    case EControlRigBodyGroup::Torso: return TEXT("Torso");
    case EControlRigBodyGroup::Head: return TEXT("Head / Face");
    case EControlRigBodyGroup::LeftArm: return TEXT("Left Arm");
    case EControlRigBodyGroup::RightArm: return TEXT("Right Arm");
    case EControlRigBodyGroup::LeftHand: return TEXT("Left Hand / Fingers");
    case EControlRigBodyGroup::RightHand: return TEXT("Right Hand / Fingers");
    case EControlRigBodyGroup::LeftLeg: return TEXT("Left Leg / Foot");
    case EControlRigBodyGroup::RightLeg: return TEXT("Right Leg / Foot");
    default: return TEXT("Unknown Body Group");
    }
}

FLinearColor SideColor(EMMDSide Side);

FLinearColor BodyGroupColor(EControlRigBodyGroup Group)
{
    switch (Group)
    {
    case EControlRigBodyGroup::Torso: return FLinearColor(0.85f, 0.55f, 0.08f);
    case EControlRigBodyGroup::Head: return FLinearColor(0.55f, 0.28f, 0.80f);
    case EControlRigBodyGroup::LeftArm: return SideColor(EMMDSide::Left);
    case EControlRigBodyGroup::RightArm: return SideColor(EMMDSide::Right);
    case EControlRigBodyGroup::LeftHand: return FLinearColor(0.12f, 0.55f, 0.95f);
    case EControlRigBodyGroup::RightHand: return FLinearColor(1.0f, 0.35f, 0.18f);
    case EControlRigBodyGroup::LeftLeg: return FLinearColor(0.05f, 0.65f, 0.85f);
    case EControlRigBodyGroup::RightLeg: return FLinearColor(0.95f, 0.35f, 0.12f);
    default: return FLinearColor::Gray;
    }
}

EControlRigBodyGroup SideArmGroup(EMMDSide Side)
{
    return Side == EMMDSide::Right
        ? EControlRigBodyGroup::RightArm : EControlRigBodyGroup::LeftArm;
}

EControlRigBodyGroup SideHandGroup(EMMDSide Side)
{
    return Side == EMMDSide::Right
        ? EControlRigBodyGroup::RightHand : EControlRigBodyGroup::LeftHand;
}

EControlRigBodyGroup SideLegGroup(EMMDSide Side)
{
    return Side == EMMDSide::Right
        ? EControlRigBodyGroup::RightLeg : EControlRigBodyGroup::LeftLeg;
}

EControlRigBodyGroup BodyGroupForSemantic(EMMDBoneSemantic Semantic, EMMDSide Side)
{
    switch (Semantic)
    {
    case EMMDBoneSemantic::Root:
    case EMMDBoneSemantic::Center:
    case EMMDBoneSemantic::Groove:
    case EMMDBoneSemantic::Pelvis:
    case EMMDBoneSemantic::Spine:
    case EMMDBoneSemantic::Chest:
    case EMMDBoneSemantic::UpperChest:
        return EControlRigBodyGroup::Torso;
    case EMMDBoneSemantic::Neck:
    case EMMDBoneSemantic::Head:
    case EMMDBoneSemantic::Eye:
        return EControlRigBodyGroup::Head;
    case EMMDBoneSemantic::Shoulder:
    case EMMDBoneSemantic::UpperArm:
    case EMMDBoneSemantic::LowerArm:
        return SideArmGroup(Side);
    case EMMDBoneSemantic::Hand:
    case EMMDBoneSemantic::Finger:
        return SideHandGroup(Side);
    case EMMDBoneSemantic::UpperLeg:
    case EMMDBoneSemantic::LowerLeg:
    case EMMDBoneSemantic::Foot:
    case EMMDBoneSemantic::Toe:
        return SideLegGroup(Side);
    default:
        return EControlRigBodyGroup::Torso;
    }
}

struct FControlRigTemplateSlot
{
    EMMDBoneSemantic Semantic;
    EMMDSide Side;
    EMMDBoneRole Role;
    const TCHAR* ControlName;
    const TCHAR* ShapeName;
    EControlRigBodyGroup GraphGroup;
};

// EMT.pmx is the reference body for this control template.  The slots keep
// semantic bone identities instead of literal EMT bone names so the same
// graph layout can be remapped to another model during import.
constexpr FControlRigTemplateSlot EMTTemplateSlots[] =
{
    { EMMDBoneSemantic::Root, EMMDSide::Center, EMMDBoneRole::Deform, TEXT("CTRL_Root"), TEXT("Arrow4_Thick"), EControlRigBodyGroup::Torso },
    { EMMDBoneSemantic::Center, EMMDSide::Center, EMMDBoneRole::Deform, TEXT("CTRL_Center"), TEXT("Arrow4_Thick"), EControlRigBodyGroup::Torso },
    { EMMDBoneSemantic::Groove, EMMDSide::Center, EMMDBoneRole::Deform, TEXT("CTRL_Groove"), TEXT("Star4_Thick"), EControlRigBodyGroup::Torso },
    { EMMDBoneSemantic::Pelvis, EMMDSide::Center, EMMDBoneRole::Deform, TEXT("CTRL_Pelvis"), TEXT("Circle_Thick"), EControlRigBodyGroup::Torso },
    { EMMDBoneSemantic::Spine, EMMDSide::Center, EMMDBoneRole::Deform, TEXT("CTRL_Spine"), TEXT("Circle_Thick"), EControlRigBodyGroup::Torso },
    { EMMDBoneSemantic::Chest, EMMDSide::Center, EMMDBoneRole::Deform, TEXT("CTRL_Chest"), TEXT("Circle_Thick"), EControlRigBodyGroup::Torso },
    { EMMDBoneSemantic::UpperChest, EMMDSide::Center, EMMDBoneRole::Deform, TEXT("CTRL_UpperChest"), TEXT("Circle_Thick"), EControlRigBodyGroup::Torso },
    { EMMDBoneSemantic::Neck, EMMDSide::Center, EMMDBoneRole::Deform, TEXT("CTRL_Neck"), TEXT("Circle_Thick"), EControlRigBodyGroup::Head },
    { EMMDBoneSemantic::Head, EMMDSide::Center, EMMDBoneRole::Deform, TEXT("CTRL_Head"), TEXT("Sphere_Thick"), EControlRigBodyGroup::Head },
    { EMMDBoneSemantic::Shoulder, EMMDSide::Left, EMMDBoneRole::Deform, TEXT("CTRL_Shoulder_L"), TEXT("Circle_Thick"), EControlRigBodyGroup::LeftArm },
    { EMMDBoneSemantic::Shoulder, EMMDSide::Right, EMMDBoneRole::Deform, TEXT("CTRL_Shoulder_R"), TEXT("Circle_Thick"), EControlRigBodyGroup::RightArm },
    { EMMDBoneSemantic::Eye, EMMDSide::Left, EMMDBoneRole::Deform, TEXT("CTRL_Eye_L"), TEXT("Arrow_Thick"), EControlRigBodyGroup::Head },
    { EMMDBoneSemantic::Eye, EMMDSide::Right, EMMDBoneRole::Deform, TEXT("CTRL_Eye_R"), TEXT("Arrow_Thick"), EControlRigBodyGroup::Head },
};

constexpr int32 EMTTemplateSlotCount = UE_ARRAY_COUNT(EMTTemplateSlots);

struct FControlBinding
{
    FName ControlName;
    int32 BoneIndex = INDEX_NONE;
    FTransform GlobalTransform = FTransform::Identity;
    FName PreferredParent;
    FName ShapeName = TEXT("Circle_Thick");
    FLinearColor Color = FLinearColor::Yellow;
    FTransform ShapeTransform = FTransform::Identity;
    FTransform InitialTransform = FTransform::Identity;
    bool bShapeTransformScaleIsAbsolute = false;
    bool bHasInitialTransform = false;
    bool bLimitEyeRotationY = false;
    bool bRotationOnly = false;
    bool bPropagateToChildren = true;
    EControlRigBodyGroup GraphGroup = EControlRigBodyGroup::Torso;
    bool bDirectFk = false;
    bool bPole = false;
};

void ConfigureTemplateShape(FControlBinding& Binding, EMMDBoneSemantic Semantic, EMMDSide Side)
{
    switch (Semantic)
    {
    case EMMDBoneSemantic::Root:
        Binding.ShapeTransform.SetScale3D(FVector(12.0f, 12.0f, 1.0f));
        Binding.bShapeTransformScaleIsAbsolute = true;
        break;
    case EMMDBoneSemantic::Center:
        Binding.ShapeTransform.SetScale3D(FVector(6.0f));
        Binding.bShapeTransformScaleIsAbsolute = true;
        break;
    case EMMDBoneSemantic::Groove:
        Binding.ShapeName = TEXT("Star4_Thick");
        Binding.Color = FLinearColor(FColor::Purple);
        Binding.ShapeTransform.SetTranslation(FVector(0.0f, 0.0f, 8.0f));
        Binding.ShapeTransform.SetScale3D(FVector(6.0f));
        Binding.bShapeTransformScaleIsAbsolute = true;
        break;
    case EMMDBoneSemantic::Pelvis:
        Binding.Color = FLinearColor::Green;
        Binding.ShapeTransform.SetTranslation(FVector(0.0f, 0.0f, -5.0f));
        Binding.ShapeTransform.SetScale3D(FVector(4.0f));
        Binding.bShapeTransformScaleIsAbsolute = true;
        break;
    case EMMDBoneSemantic::Eye:
        Binding.ShapeName = TEXT("Arrow_Thick");
        Binding.ShapeTransform.SetRotation(FRotator::MakeFromEuler(FVector(0.0f, 0.0f, 180.0f)).Quaternion());
        Binding.ShapeTransform.SetTranslation(FVector(0.0f, 12.0f, 0.0f));
        Binding.ShapeTransform.SetScale3D(FVector(0.5f, 1.0f, 1.0f));
        Binding.bShapeTransformScaleIsAbsolute = true;
        Binding.bRotationOnly = true;
        Binding.bLimitEyeRotationY = true;
        break;
    case EMMDBoneSemantic::Head:
        Binding.Color = FLinearColor(FColor::Purple);
        Binding.ShapeTransform.SetTranslation(FVector(0.0f, 0.0f, 10.0f));
        Binding.ShapeTransform.SetScale3D(FVector(3.0f));
        Binding.bShapeTransformScaleIsAbsolute = true;
        break;
    case EMMDBoneSemantic::Shoulder:
        Binding.ShapeTransform.SetRotation(FRotator::MakeFromEuler(FVector(0.0f, 90.0f, 0.0f)).Quaternion());
        Binding.ShapeTransform.SetTranslation(Side == EMMDSide::Left
            ? FVector(5.0f, 0.0f, 0.0f) : FVector(-5.0f, 0.0f, 0.0f));
        Binding.ShapeTransform.SetScale3D(FVector(1.5f));
        Binding.bShapeTransformScaleIsAbsolute = true;
        Binding.bRotationOnly = true;
        break;
    case EMMDBoneSemantic::UpperLeg:
        Binding.ShapeName = TEXT("Arrow_Solid");
        Binding.ShapeTransform.SetTranslation(FVector(0.0f, 10.0f, -20.0f));
        Binding.ShapeTransform.SetRotation(FRotator::MakeFromEuler(FVector(-100.0f, 0.0f, 0.0f)).Quaternion());
        Binding.ShapeTransform.SetScale3D(FVector(1.0f, 3.0f, 3.0f));
        Binding.bShapeTransformScaleIsAbsolute = true;
        Binding.bRotationOnly = true;
        break;
    case EMMDBoneSemantic::Toe:
        Binding.ShapeName = TEXT("Circle_Solid");
        Binding.ShapeTransform.SetScale3D(FVector(0.8f));
        Binding.bShapeTransformScaleIsAbsolute = true;
        Binding.bRotationOnly = true;
        break;
    default:
        break;
    }
}

struct FIkBinding
{
    EMMDSide Side = EMMDSide::Center;
    int32 A = INDEX_NONE;
    int32 B = INDEX_NONE;
    int32 Effector = INDEX_NONE;
    FName EffectorControl;
    FName PoleControl;
    EControlRigBodyGroup GraphGroup = EControlRigBodyGroup::Torso;
    bool bArm = false;
    FVector PrimaryAxis = FVector::XAxisVector;
    FVector SecondaryAxis = FVector::YAxisVector;
};

FString SideSuffix(EMMDSide Side)
{
    return Side == EMMDSide::Left ? TEXT("L") : Side == EMMDSide::Right ? TEXT("R") : TEXT("C");
}

FLinearColor SideColor(EMMDSide Side)
{
    if (Side == EMMDSide::Left) return FLinearColor(0.05f, 0.35f, 1.0f);
    if (Side == EMMDSide::Right) return FLinearColor(1.0f, 0.12f, 0.08f);
    return FLinearColor(1.0f, 0.75f, 0.05f);
}

FLinearColor MmdFkArmColor(EMMDSide Side, EMMDBoneSemantic Semantic)
{
    int32 DarkenLevel = 0;
    switch (Semantic)
    {
    case EMMDBoneSemantic::LowerArm:
        DarkenLevel = 1;
        break;
    case EMMDBoneSemantic::Hand:
        DarkenLevel = 2;
        break;
    default:
        break;
    }

    // Keep UpperArm at the side base color, then darken each following FK
    // control by another 10% while preserving the side hue.
    FLinearColor Color = SideColor(Side);
    const float Brightness = FMath::Pow(0.9f, static_cast<float>(DarkenLevel));
    Color.R *= Brightness;
    Color.G *= Brightness;
    Color.B *= Brightness;
    return Color;
}

FName BoneName(const FMMDNormalizedSkeleton& Skeleton, int32 Index)
{
    return Skeleton.Bones.IsValidIndex(Index) ? Skeleton.Bones[Index].AssetName : NAME_None;
}

TArray<FTransform> BuildGlobalRefPose(const USkeletalMesh& Mesh)
{
    const FReferenceSkeleton& ReferenceSkeleton = Mesh.GetRefSkeleton();
    const TArray<FTransform>& LocalPose = ReferenceSkeleton.GetRefBonePose();
    TArray<FTransform> GlobalPose;
    GlobalPose.SetNum(LocalPose.Num());
    for (int32 Index = 0; Index < LocalPose.Num(); ++Index)
    {
        const int32 Parent = ReferenceSkeleton.GetParentIndex(Index);
        GlobalPose[Index] = Parent == INDEX_NONE ? LocalPose[Index] : LocalPose[Index] * GlobalPose[Parent];
    }
    return GlobalPose;
}

FVector BuildPoleLocation(const FVector& A, const FVector& B, const FVector& C,
    EMMDSide Side, bool bArm)
{
    const FVector Segment = C - A;
    const double SegmentSq = Segment.SizeSquared();
    FVector Bend = SegmentSq > SMALL_NUMBER
        ? B - (A + Segment * (FVector::DotProduct(B - A, Segment) / SegmentSq))
        : FVector::ZeroVector;
    if (!Bend.Normalize())
    {
        Bend = bArm ? FVector(0.0, 0.0, -1.0) : FVector(0.0, -1.0, 0.0);
        if (Side == EMMDSide::Right && bArm) Bend *= -1.0;
    }
    const double Distance = FMath::Max((B - A).Size() + (C - B).Size(), 10.0) * 0.5;
    return B + Bend * Distance;
}

FString FingerToken(EMMDFinger Finger)
{
    switch (Finger)
    {
    case EMMDFinger::Thumb: return TEXT("Thumb");
    case EMMDFinger::Index: return TEXT("Index");
    case EMMDFinger::Middle: return TEXT("Middle");
    case EMMDFinger::Ring: return TEXT("Ring");
    case EMMDFinger::Pinky: return TEXT("Pinky");
    default: return TEXT("Finger");
    }
}

FName MakeFingerControlName(const FMMDNormalizedBone& Bone)
{
    return FName(*FString::Printf(TEXT("CTRL_%s_%d_%s"),
        *FingerToken(Bone.SemanticMapping.Semantic.Finger), Bone.SemanticMapping.Semantic.SegmentIndex,
        *SideSuffix(Bone.SemanticMapping.Semantic.Side)));
}

void ConfigureEyeRotationLimits(FRigControlSettings& Settings)
{
    Settings.SetupLimitArrayForType(false, true, false);

    // Rotator channel order is rotation XYZ. These limits are applied in the
    // control's local space, so only the local rotation Y axis is locked.
    Settings.LimitEnabled[0].Set(false);
    Settings.LimitEnabled[1].Set(true);
    Settings.LimitEnabled[2].Set(false);

    const FTransform LockedRotation = FTransform::Identity;
    Settings.MinimumValue.SetFromTransform(LockedRotation, Settings.ControlType, Settings.PrimaryAxis);
    Settings.MaximumValue.SetFromTransform(LockedRotation, Settings.ControlType, Settings.PrimaryAxis);
}

bool IsDescendant(const FMMDNormalizedSkeleton& Skeleton, int32 Start, int32 End)
{
    for (int32 Index = End; Skeleton.Bones.IsValidIndex(Index); Index = Skeleton.Bones[Index].ParentIndex)
    {
        if (Index == Start) return true;
        if (Skeleton.Bones[Index].ParentIndex == Index) break;
    }
    return false;
}

FName NearestParentControl(const FMMDNormalizedSkeleton& Skeleton, int32 BoneIndex,
    const TMap<int32, FName>& ControlByBone, FName Fallback)
{
    int32 Parent = Skeleton.Bones.IsValidIndex(BoneIndex) ? Skeleton.Bones[BoneIndex].ParentIndex : INDEX_NONE;
    while (Skeleton.Bones.IsValidIndex(Parent))
    {
        if (const FName* Control = ControlByBone.Find(Parent)) return *Control;
        const int32 Next = Skeleton.Bones[Parent].ParentIndex;
        if (Next == Parent) break;
        Parent = Next;
    }
    return Fallback;
}

URigVMUnitNode* AddGetTransformNode(URigVMController& Controller, const FName& ControlName,
    const FVector2D& Position, const FString& NodeName)
{
    FRigUnit_GetTransform Defaults;
    Defaults.Item = FRigElementKey(ControlName, ERigElementType::Control);
    Defaults.Space = ERigVMTransformSpace::GlobalSpace;
    Defaults.bInitial = false;
    return Controller.AddUnitNode(Defaults, TEXT("Execute"), Position, NodeName, false, false);
}

URigVMUnitNode* AddGetItemTransformNode(URigVMController& Controller, const FRigElementKey& Item,
    ERigVMTransformSpace Space, bool bInitial, const FVector2D& Position, const FString& NodeName)
{
    FRigUnit_GetTransform Defaults;
    Defaults.Item = Item;
    Defaults.Space = Space;
    Defaults.bInitial = bInitial;
    return Controller.AddUnitNode(Defaults, TEXT("Execute"), Position, NodeName, false, false);
}

bool AddLink(URigVMController& Controller, const URigVMUnitNode& Source, const TCHAR* SourcePin,
    const URigVMUnitNode& Target, const TCHAR* TargetPin)
{
    return Controller.AddLink(Source.GetName() + FString(TEXT(".")) + SourcePin,
        Target.GetName() + FString(TEXT(".")) + TargetPin, false, false);
}

enum class EMMDFaceControlGroup : uint8
{
    Eyes,
    Mouth,
    Brow,
    Other,
    Unclassified,
    Count
};

struct FMMDFaceControlSpec
{
    FString MorphName;
    FName CurveName;
    EMMDFaceControlGroup Group;
    int32 Column;
    int32 Row;
};

TArray<FMMDFaceControlSpec> BuildFaceControlSpecs(const USkeletalMesh& Mesh)
{
    TArray<FMMDFaceControlSpec> Result;
    const UMMDPmxImportData* Data = Cast<UMMDPmxImportData>(Mesh.GetAssetImportData());
    if (!Data) return Result;
    int32 Row = 0;
    // PMX panel: 0 system/unclassified, 1 brow, 2 eyes, 3 mouth, 4 other.
    const uint8 Panels[] = {1, 2, 3, 4, 0};
    const EMMDFaceControlGroup Groups[] = {EMMDFaceControlGroup::Brow,
        EMMDFaceControlGroup::Eyes, EMMDFaceControlGroup::Mouth,
        EMMDFaceControlGroup::Other, EMMDFaceControlGroup::Unclassified};
    for (int32 Group = 0; Group < UE_ARRAY_COUNT(Panels); ++Group)
    {
        int32 Count = 0;
        for (const FMMDImportedMorph& Morph : Data->Morphs)
        {
            if (Morph.SourceType != static_cast<uint8>(EPmxMorphType::Vertex))
            {
                continue;
            }
            const uint8 Panel = Morph.Panel <= 4 ? Morph.Panel : 0;
            if (Panel != Panels[Group]) continue;
            Result.Add({Morph.SourceNameJP.IsEmpty() ? Morph.AssetName.ToString() : Morph.SourceNameJP,
                Morph.AssetName, Groups[Group], Count % 8, Row + Count / 8});
            ++Count;
        }
        Row += FMath::DivideAndRoundUp(Count, 8);
    }
    return Result;
}

int32 FaceControlGroupIndex(EMMDFaceControlGroup Group)
{
    return static_cast<int32>(Group);
}

FString FaceControlGroupToken(EMMDFaceControlGroup Group)
{
    switch (Group)
    {
    case EMMDFaceControlGroup::Eyes: return TEXT("Eyes");
    case EMMDFaceControlGroup::Mouth: return TEXT("Mouth");
    case EMMDFaceControlGroup::Brow: return TEXT("Brow");
    case EMMDFaceControlGroup::Other: return TEXT("Other");
    case EMMDFaceControlGroup::Unclassified: return TEXT("Unclassified");
    default: return TEXT("Face");
    }
}

FLinearColor FaceControlGroupColor(EMMDFaceControlGroup Group)
{
    switch (Group)
    {
    case EMMDFaceControlGroup::Eyes: return FLinearColor(0.16f, 0.62f, 1.0f);
    case EMMDFaceControlGroup::Mouth: return FLinearColor(1.0f, 0.28f, 0.32f);
    case EMMDFaceControlGroup::Brow: return FLinearColor(1.0f, 0.68f, 0.12f);
    case EMMDFaceControlGroup::Other: return FLinearColor(0.88f, 0.30f, 0.92f);
    default: return FLinearColor::White;
    }
}

FName MakeFaceControlName(const FMMDFaceControlSpec& Spec, int32 SpecIndex)
{
    return FName(*FString::Printf(TEXT("CTRL_Face_%s_%02d"),
        *FaceControlGroupToken(Spec.Group), SpecIndex));
}

struct FFaceControlBinding
{
    FName ControlName;
    FName CurveName;
    EMMDFaceControlGroup Group = EMMDFaceControlGroup::Other;
};

void ConfigureFaceFloatLimits(FRigControlSettings& Settings)
{
    Settings.SetupLimitArrayForType(true, false, false);
    if (!Settings.LimitEnabled.IsEmpty())
    {
        Settings.LimitEnabled[0].Set(true, true);
    }
    Settings.MinimumValue = URigHierarchy::MakeControlValueFromFloat(-1.0f);
    Settings.MaximumValue = URigHierarchy::MakeControlValueFromFloat(1.0f);
}

FName ControlDisplayName(const FName& Name)
{
    FString Result = Name.ToString();
    Result.RemoveFromStart(TEXT("CTRL_"));
    return FName(*Result);
}

UControlRigBlueprint* BuildControlRig(const FMMDNormalizedSkeleton& Skeleton,
    USkeletalMesh& Mesh, const FString& BasePath, const FString& MeshName,
    TArray<FString>& Warnings, EControlRigArmMode ArmMode)
{
    const FString AssetName = ControlRigAssetPrefix(ArmMode) + MeshName;
    const FString PackagePath = BasePath / AssetName;
    const FString ObjectPath = PackagePath + TEXT(".") + AssetName;
    UControlRigBlueprint* Blueprint = LoadObject<UControlRigBlueprint>(
        nullptr, *ObjectPath, nullptr, LOAD_NoWarn);
    if (!Blueprint)
    {
        Blueprint = UControlRigBlueprintFactory::CreateNewControlRigAsset(PackagePath, false);
    }
    if (!Blueprint)
    {
        Warnings.Add(FString::Printf(TEXT("Unable to create Control Rig '%s'"), *ObjectPath));
        return nullptr;
    }

    // Do not let every hierarchy/graph edit trigger a VM compile. The
    // deferred editor path requests one compile after all stages are ready;
    // the synchronous path restores the previous setting and compiles once.
    const bool bPreviousAutoVMRecompile = Blueprint->GetAutoVMRecompile();
    Blueprint->SetAutoVMRecompile(false);
    Blueprint->SetFlags(RF_Public | RF_Standalone);
    Blueprint->SetPreviewMesh(&Mesh, false);
    // UE 5.9 exposes this source link as a mutable TSoftObjectPtr<UObject>&.
    Blueprint->GetSourceHierarchyImport() = &Mesh;

    URigHierarchy* Hierarchy = Blueprint->GetHierarchy();
    URigHierarchyController* HierarchyController = Blueprint->GetHierarchyController();
    URigVMGraph* Model = Blueprint->GetDefaultModel();
    URigVMController* GraphController = Blueprint->GetController(Model);
    if (!Hierarchy || !HierarchyController || !Model || !GraphController)
    {
        Blueprint->SetAutoVMRecompile(bPreviousAutoVMRecompile);
        Warnings.Add(FString::Printf(TEXT("Control Rig '%s' did not expose its hierarchy or RigVM controller"), *ObjectPath));
        return Blueprint;
    }

    const double BuildStartedSeconds = FPlatformTime::Seconds();

    // Every generated link is known to form one of the acyclic forward or
    // backward execution chains below. RigVM's normal interactive AddLink
    // path rebuilds/checks the AST after each link, which becomes quadratic
    // for PMX models with hundreds of expression controls. Defer those checks
    // to the single RecompileVM call after the complete graph is authored.
    FRigVMControllerASTLinkCheckGuard LinkCheckGuard(GraphController);

    // Reset is the hierarchy's optimized bulk-clear path and emits one reset
    // notification. Removing every old element through the controller causes
    // repeated topology/cache rebuilds and is especially costly on reimport.
    const bool bHierarchyNotificationsWereSuspended =
        HierarchyController->GetSuspendNotificationsFlag();
    TUniquePtr<TGuardValue<bool>> HierarchyNotificationGuard =
        MakeUnique<TGuardValue<bool>>(
            HierarchyController->GetSuspendNotificationsFlag(), true);
    Hierarchy->Reset();
    TArray<URigVMNode*> ExistingNodes = Model->GetNodes();
    if (!ExistingNodes.IsEmpty()) GraphController->RemoveNodes(ExistingNodes, false, false);

    const TArray<FTransform> GlobalPose = BuildGlobalRefPose(Mesh);
    const TArray<FRigElementKey> BoneKeys = HierarchyController->ImportBones(
        Mesh.GetRefSkeleton(), NAME_None, false, false, false, false);
    if (BoneKeys.Num() != Skeleton.Bones.Num())
    {
        Warnings.Add(FString::Printf(
            TEXT("Control Rig '%s' imported %d of %d normalized bones"),
            *ObjectPath, BoneKeys.Num(), Skeleton.Bones.Num()));
    }

    TArray<FControlBinding> Controls;
    TMap<int32, FName> ControlByBone;
    auto AddBoneControl = [&](int32 BoneIndex, const FName& ControlName, EMMDSide Side,
        const TCHAR* Shape, EControlRigBodyGroup GraphGroup) -> int32
    {
        if (!Skeleton.Bones.IsValidIndex(BoneIndex) || ControlByBone.Contains(BoneIndex)) return INDEX_NONE;
        const int32 BindingIndex = Controls.AddDefaulted();
        FControlBinding& Binding = Controls[BindingIndex];
        Binding.ControlName = ControlName;
        Binding.BoneIndex = BoneIndex;
        Binding.GlobalTransform = GlobalPose.IsValidIndex(BoneIndex) ? GlobalPose[BoneIndex] : FTransform::Identity;
        Binding.ShapeName = Shape;
        Binding.Color = SideColor(Side);
        Binding.GraphGroup = GraphGroup;
        Binding.bDirectFk = true;
        ControlByBone.Add(BoneIndex, Binding.ControlName);
        return BindingIndex;
    };
    auto AddDirectControl = [&](EMMDBoneSemantic Semantic, EMMDSide Side, const TCHAR* Name,
        const TCHAR* Shape, EControlRigBodyGroup GraphGroup, EMMDBoneRole Role) -> int32
    {
        const int32 BindingIndex = AddBoneControl(Skeleton.FindBySemantic(Semantic, Side, Role),
            FName(Name), Side, Shape, GraphGroup);
        if (Controls.IsValidIndex(BindingIndex))
        {
            ConfigureTemplateShape(Controls[BindingIndex], Semantic, Side);
        }
        return BindingIndex;
    };

    auto AddTemplateControl = [&](const FControlRigTemplateSlot& Slot)
    {
        AddDirectControl(Slot.Semantic, Slot.Side, Slot.ControlName, Slot.ShapeName,
            Slot.GraphGroup, Slot.Role);
    };
    for (int32 SlotIndex = 0; SlotIndex < EMTTemplateSlotCount; ++SlotIndex)
    {
        AddTemplateControl(EMTTemplateSlots[SlotIndex]);
    }

    TArray<FIkBinding> IkBindings;
    auto AddArmLimb = [&](EMMDSide Side)
    {
        const FString Suffix = SideSuffix(Side);
        const EControlRigBodyGroup LimbGroup = SideArmGroup(Side);
        if (ArmMode == EControlRigArmMode::MmdFk)
        {
            struct FArmFkControlSpec
            {
                EMMDBoneSemantic Semantic;
                const TCHAR* Token;
            };
            constexpr FArmFkControlSpec ArmFkControls[] =
            {
                { EMMDBoneSemantic::UpperArm, TEXT("UpperArm") },
                { EMMDBoneSemantic::LowerArm, TEXT("LowerArm") },
                { EMMDBoneSemantic::Hand, TEXT("Hand") }
            };

            for (const FArmFkControlSpec& Spec : ArmFkControls)
            {
                const FString ControlName = FString::Printf(
                    TEXT("CTRL_%s_%s"), Spec.Token, *Suffix);
                const int32 ControlIndex = AddDirectControl(
                    Spec.Semantic, Side, *ControlName, TEXT("Arrow_Solid"),
                    LimbGroup, EMMDBoneRole::Deform);
                if (Controls.IsValidIndex(ControlIndex))
                {
                    FControlBinding& Control = Controls[ControlIndex];
                    Control.ShapeName = TEXT("Arrow_Solid");
                    Control.ShapeTransform.SetTranslation(Side == EMMDSide::Left
                        ? FVector(10.0f, 0.0f, 0.0f) : FVector(-10.0f, 0.0f, 0.0f));
                    Control.ShapeTransform.SetRotation(FRotator::MakeFromEuler(
                        Side == EMMDSide::Left
                            ? FVector(-30.0f, 0.0f, 90.0f)
                            : FVector(-30.0f, 0.0f, -90.0f)).Quaternion());
                    const float ShapeScaleY = Spec.Semantic == EMMDBoneSemantic::LowerArm
                        ? 2.0f : Spec.Semantic == EMMDBoneSemantic::Hand ? 1.5f : 3.0f;
                    Control.ShapeTransform.SetScale3D(FVector(1.0f, ShapeScaleY, 3.0f));
                    Control.bShapeTransformScaleIsAbsolute = true;
                    Control.Color = MmdFkArmColor(Side, Spec.Semantic);
                    Control.bRotationOnly = true;
                }
                else
                {
                    Warnings.Add(FString::Printf(
                        TEXT("MMD FK Control Rig could not create '%s'"), *ControlName));
                }
            }
            return;
        }

        const int32 A = Skeleton.FindBySemantic(EMMDBoneSemantic::UpperArm, Side);
        const int32 B = Skeleton.FindBySemantic(EMMDBoneSemantic::LowerArm, Side);
        const int32 C = Skeleton.FindBySemantic(EMMDBoneSemantic::Hand, Side);
        if (!Skeleton.Bones.IsValidIndex(A) || !Skeleton.Bones.IsValidIndex(B) ||
            !Skeleton.Bones.IsValidIndex(C) || !IsDescendant(Skeleton, A, B) ||
            !IsDescendant(Skeleton, B, C))
        {
            AddDirectControl(EMMDBoneSemantic::UpperArm, Side,
                *FString::Printf(TEXT("CTRL_Arm_%s"), *Suffix), TEXT("Circle_Thick"),
                LimbGroup, EMMDBoneRole::Deform);
            AddDirectControl(EMMDBoneSemantic::LowerArm, Side,
                *FString::Printf(TEXT("CTRL_Elbow_%s"), *Suffix), TEXT("Circle_Thick"),
                LimbGroup, EMMDBoneRole::Deform);
            AddDirectControl(EMMDBoneSemantic::Hand, Side,
                *FString::Printf(TEXT("CTRL_Hand_%s"), *Suffix), TEXT("Circle_Thick"),
                LimbGroup, EMMDBoneRole::Deform);
            return;
        }

        const FVector PositionA = GlobalPose[A].GetLocation();
        const FVector PositionB = GlobalPose[B].GetLocation();
        const FVector PositionC = GlobalPose[C].GetLocation();
        const FName EffectorControl(*FString::Printf(TEXT("CTRL_HandIK_%s"), *Suffix));
        const FName PoleControl(*FString::Printf(TEXT("CTRL_ElbowPole_%s"), *Suffix));

        FControlBinding& Effector = Controls.AddDefaulted_GetRef();
        Effector.ControlName = EffectorControl;
        Effector.BoneIndex = C;
        Effector.GlobalTransform = GlobalPose[C];
        Effector.ShapeName = TEXT("Box_Thick");
        Effector.Color = SideColor(Side);
        Effector.GraphGroup = LimbGroup;
        // HandIK is a movable transform control. Stretching is disabled on
        // the solver below, so moving this control changes the arm pose
        // without scaling the wrist/hand chain.
        Effector.bRotationOnly = false;
        ControlByBone.Add(C, EffectorControl);

        FControlBinding& Pole = Controls.AddDefaulted_GetRef();
        Pole.ControlName = PoleControl;
        Pole.BoneIndex = B;
        Pole.GlobalTransform.SetLocation(BuildPoleLocation(PositionA, PositionB, PositionC, Side, true));
        Pole.InitialTransform.SetLocation(FVector(0.0f, 30.0f, 5.0f));
        Pole.bHasInitialTransform = true;
        Pole.ShapeName = TEXT("Diamond_Thick");
        Pole.Color = SideColor(Side);
        Pole.ShapeTransform.SetScale3D(FVector(1.0f));
        Pole.bShapeTransformScaleIsAbsolute = true;
        Pole.GraphGroup = LimbGroup;
        Pole.bPole = true;

        FIkBinding& Ik = IkBindings.AddDefaulted_GetRef();
        Ik.Side = Side;
        Ik.A = A;
        Ik.B = B;
        Ik.Effector = C;
        Ik.EffectorControl = EffectorControl;
        Ik.PoleControl = PoleControl;
        Ik.GraphGroup = LimbGroup;
        Ik.bArm = true;
        Ik.PrimaryAxis = (PositionB - PositionA).GetSafeNormal(SMALL_NUMBER, FVector::XAxisVector);
        const FVector NextAxis = (PositionC - PositionB).GetSafeNormal(SMALL_NUMBER, Ik.PrimaryAxis);
        FVector PlaneNormal = FVector::CrossProduct(Ik.PrimaryAxis, NextAxis).GetSafeNormal();
        if (PlaneNormal.IsNearlyZero())
        {
            PlaneNormal = FVector::CrossProduct(Ik.PrimaryAxis,
                FMath::Abs(Ik.PrimaryAxis.Z) < 0.9 ? FVector::ZAxisVector : FVector::YAxisVector).GetSafeNormal();
        }
        Ik.SecondaryAxis = FVector::CrossProduct(PlaneNormal, Ik.PrimaryAxis).GetSafeNormal(
            SMALL_NUMBER, FVector::YAxisVector);
    };
    AddArmLimb(EMMDSide::Left);
    AddArmLimb(EMMDSide::Right);

    auto AddLegControls = [&](EMMDSide Side)
    {
        const FString Suffix = SideSuffix(Side);
        const EControlRigBodyGroup LimbGroup = SideLegGroup(Side);
        const int32 LegAngleIndex = AddDirectControl(EMMDBoneSemantic::UpperLeg, Side,
            *FString::Printf(TEXT("CTRL_LegAngle_%s"), *Suffix), TEXT("Arrow_Solid"),
            LimbGroup, EMMDBoneRole::Deform);
        const int32 LegIkIndex = AddDirectControl(EMMDBoneSemantic::Foot, Side,
            *FString::Printf(TEXT("CTRL_LegIK_%s"), *Suffix), TEXT("Box_Thick"),
            LimbGroup, EMMDBoneRole::IK);
        if (LegIkIndex == INDEX_NONE)
        {
            Warnings.Add(FString::Printf(TEXT("Control Rig could not find %s foot IK bone"),
                Side == EMMDSide::Left ? TEXT("left") : TEXT("right")));
        }
    };
    AddLegControls(EMMDSide::Left);
    AddLegControls(EMMDSide::Right);

    auto AddToeControl = [&](EMMDSide Side)
    {
        const FString Suffix = SideSuffix(Side);
        AddDirectControl(EMMDBoneSemantic::Toe, Side,
            *FString::Printf(TEXT("CTRL_Toe_%s"), *Suffix), TEXT("Circle_Solid"),
            SideLegGroup(Side), EMMDBoneRole::Helper);
    };
    // LegIK must be added before Toe so the Toe controls can be real children
    // of the corresponding IK controls instead of falling back to world space.
    AddToeControl(EMMDSide::Left);
    AddToeControl(EMMDSide::Right);

    TSet<FName> CreatedFingerControlNames;
    for (int32 BoneIndex = 0; BoneIndex < Skeleton.Bones.Num(); ++BoneIndex)
    {
        const FMMDNormalizedBone& Bone = Skeleton.Bones[BoneIndex];
        if (Bone.SemanticMapping.Semantic.Semantic != EMMDBoneSemantic::Finger ||
            Bone.SemanticMapping.Semantic.Role != EMMDBoneRole::Deform ||
            ControlByBone.Contains(BoneIndex))
        {
            continue;
        }
        const FName FingerControlName = MakeFingerControlName(Bone);
        // Some models expose a trailing helper bone with the same semantic
        // finger/segment index as the real first segment. Keep the first
        // control created for that name and skip the redundant duplicate so
        // Control Rig does not auto-rename it to *_2.
        if (CreatedFingerControlNames.Contains(FingerControlName))
        {
            continue;
        }
        CreatedFingerControlNames.Add(FingerControlName);

        FControlBinding& Finger = Controls.AddDefaulted_GetRef();
        Finger.ControlName = FingerControlName;
        Finger.BoneIndex = BoneIndex;
        Finger.GlobalTransform = GlobalPose[BoneIndex];
        Finger.ShapeName = TEXT("Pyramid_Thick");
        Finger.Color = SideColor(Bone.SemanticMapping.Semantic.Side);
        FVector FingerEuler = Bone.SemanticMapping.Semantic.Side == EMMDSide::Left
            ? FVector(0.0f, -45.0f, 0.0f)
            : FVector(-180.0f, -45.0f, -180.0f);
        if (Bone.SemanticMapping.Semantic.Finger == EMMDFinger::Thumb)
        {
            FingerEuler.Z = Bone.SemanticMapping.Semantic.Side == EMMDSide::Left ? 40.0f : 140.0f;
        }
        Finger.ShapeTransform.SetRotation(FRotator::MakeFromEuler(FingerEuler).Quaternion());
        Finger.ShapeTransform.SetScale3D(FVector(0.5f, 0.2f, 0.2f));
        Finger.bShapeTransformScaleIsAbsolute = true;
        Finger.GraphGroup = BodyGroupForSemantic(
            Bone.SemanticMapping.Semantic.Semantic, Bone.SemanticMapping.Semantic.Side);
        Finger.bRotationOnly = true;
        Finger.bDirectFk = true;
        ControlByBone.Add(BoneIndex, Finger.ControlName);
    }

    const float ShapeScale = FMath::Clamp(static_cast<float>(Mesh.GetImportedBounds().SphereRadius * 0.035), 1.5f, 8.0f);
    TMap<FName, FRigElementKey> AddedControlKeys;
    TMap<FName, FTransform> ControlGlobals;
    for (FControlBinding& Binding : Controls)
    {
        if (Binding.ControlName.IsNone()) continue;
        Binding.PreferredParent = NearestParentControl(Skeleton, Binding.BoneIndex, ControlByBone, NAME_None);
        if (Binding.ControlName == TEXT("CTRL_HandIK_L") || Binding.ControlName == TEXT("CTRL_HandIK_R"))
        {
            const int32 UpperChest = Skeleton.FindBySemantic(EMMDBoneSemantic::UpperChest);
            const FName UpperChestControl = ControlByBone.FindRef(UpperChest);
            if (!UpperChestControl.IsNone()) Binding.PreferredParent = UpperChestControl;
        }
        else if (Binding.ControlName == TEXT("CTRL_Toe_L"))
        {
            Binding.PreferredParent = TEXT("CTRL_LegIK_L");
        }
        else if (Binding.ControlName == TEXT("CTRL_Toe_R"))
        {
            Binding.PreferredParent = TEXT("CTRL_LegIK_R");
        }
        const FRigElementKey ParentKey = AddedControlKeys.FindRef(Binding.PreferredParent);
        const FTransform* ParentGlobal = ControlGlobals.Find(Binding.PreferredParent);
        const FTransform Offset = ParentGlobal
            ? Binding.GlobalTransform.GetRelativeTransform(*ParentGlobal)
            : Binding.GlobalTransform;

        FRigControlSettings Settings;
        Settings.AnimationType = ERigControlAnimationType::AnimationControl;
        Settings.ControlType = Binding.bRotationOnly
            ? ERigControlType::Rotator : ERigControlType::EulerTransform;
        Settings.DisplayName = ControlDisplayName(Binding.ControlName);
        Settings.ShapeName = Binding.ShapeName;
        Settings.ShapeColor = Binding.Color;
        Settings.bShapeVisible = true;
        Settings.bDrawLimits = false;
        if (Binding.bLimitEyeRotationY)
        {
            ConfigureEyeRotationLimits(Settings);
        }
        FRigControlValue InitialValue = Settings.GetIdentityValue();
        if (Binding.bHasInitialTransform)
        {
            InitialValue.SetFromTransform(Binding.InitialTransform, Settings.ControlType, Settings.PrimaryAxis);
        }
        const float LocalShapeScale = Binding.bPole ? ShapeScale * 0.65f :
            (Skeleton.Bones.IsValidIndex(Binding.BoneIndex) &&
             Skeleton.Bones[Binding.BoneIndex].SemanticMapping.Semantic.Semantic == EMMDBoneSemantic::Finger
                ? ShapeScale * 0.35f : ShapeScale);
        FVector EffectiveShapeScale = Binding.bShapeTransformScaleIsAbsolute
            ? Binding.ShapeTransform.GetScale3D()
            : LocalShapeScale * Binding.ShapeTransform.GetScale3D();
        if (!Binding.bShapeTransformScaleIsAbsolute && Binding.ShapeName == TEXT("Box_Thick"))
        {
            EffectiveShapeScale *= 0.5f;
        }
        FTransform ShapeTransform = Binding.ShapeTransform;
        ShapeTransform.SetScale3D(EffectiveShapeScale);
        const FRigElementKey Added = HierarchyController->AddControl(Binding.ControlName,
            ParentKey, Settings, InitialValue, Offset, ShapeTransform, false, false);
        AddedControlKeys.Add(Binding.ControlName, Added);
        ControlGlobals.Add(Binding.ControlName, Binding.GlobalTransform);
    }

    // Face controls retain -1..1 so Backwards Solve can preserve negative
    // expression curves. Forwards Solve explicitly clamps each value to 0..1
    // before writing the morph curve, keeping normal MMD playback non-negative.
    int32 FaceControlCount = 0;
    TArray<FFaceControlBinding> FaceBindings;
    const FRigElementKey NeckControlKey = AddedControlKeys.FindRef(TEXT("CTRL_Neck"));
    // Missing neck on non-humanoid PMX models still permits a root-level expression panel.
    {
        constexpr float FaceSliderTravelCm = 1.5f;
        constexpr float FaceColumnSpacingCm = 3.6f * 1.15f;
        constexpr float FaceRowSpacingCm = 8.0f;
        // The label was previously 6.2 cm below the slider. Move it +3.5 cm
        // toward its matching control while keeping the label anchor below it.
        constexpr float FaceLabelHeightCm = 2.7f;
        constexpr float FaceLabelOddColumnBackgroundYOffsetCm = -0.25f;
        constexpr float FaceLabelEvenColumnBackgroundYOffsetCm = -0.33f;

        FRigControlSettings PanelSettings;
        PanelSettings.AnimationType = ERigControlAnimationType::VisualCue;
        PanelSettings.ControlType = ERigControlType::EulerTransform;
        PanelSettings.DisplayName = TEXT("MMD Face Panel");
        PanelSettings.bShapeVisible = false;
        PanelSettings.bDrawLimits = false;

        FTransform PanelOffset = FTransform::Identity;
        PanelOffset.SetTranslation(FVector(25.0f, 15.0f, 50.0f));
        const FRigElementKey FacePanelKey = HierarchyController->AddControl(
            TEXT("CTRL_FacePanel"), NeckControlKey, PanelSettings,
            PanelSettings.GetIdentityValue(), PanelOffset, FTransform::Identity,
            false, false);

        if (FacePanelKey.Name.IsNone())
        {
            Warnings.Add(TEXT("Control Rig failed to create CTRL_FacePanel"));
        }
        else
        {
            TArray<FRigElementKey> FaceGroupKeys;
            FaceGroupKeys.SetNum(FaceControlGroupIndex(EMMDFaceControlGroup::Count));
            for (int32 GroupIndex = 0; GroupIndex < FaceGroupKeys.Num(); ++GroupIndex)
            {
                const EMMDFaceControlGroup Group = static_cast<EMMDFaceControlGroup>(GroupIndex);
                FRigControlSettings GroupSettings;
                GroupSettings.AnimationType = ERigControlAnimationType::VisualCue;
                GroupSettings.ControlType = ERigControlType::EulerTransform;
                GroupSettings.DisplayName = FName(*FaceControlGroupToken(Group));
                GroupSettings.bShapeVisible = false;
                GroupSettings.bDrawLimits = false;
                FaceGroupKeys[GroupIndex] = HierarchyController->AddControl(
                    FName(*FString::Printf(TEXT("CTRL_FaceGroup_%s"), *FaceControlGroupToken(Group))),
                    FacePanelKey, GroupSettings, GroupSettings.GetIdentityValue(),
                    FTransform::Identity, FTransform::Identity, false, false);
            }

            const TArray<FMMDFaceControlSpec> FaceSpecs = BuildFaceControlSpecs(Mesh);
            for (int32 SpecIndex = 0; SpecIndex < FaceSpecs.Num(); ++SpecIndex)
            {
                const FMMDFaceControlSpec& Spec = FaceSpecs[SpecIndex];
                const int32 GroupIndex = FaceControlGroupIndex(Spec.Group);
                const FRigElementKey GroupParentKey = FaceGroupKeys.IsValidIndex(GroupIndex) &&
                    !FaceGroupKeys[GroupIndex].Name.IsNone()
                    ? FaceGroupKeys[GroupIndex] : FacePanelKey;
                const FVector SliderBase(
                    static_cast<float>(Spec.Column) * FaceColumnSpacingCm,
                    0.0f,
                    -static_cast<float>(Spec.Row) * FaceRowSpacingCm);

                FTransform SliderRootLocal = FTransform::Identity;
                SliderRootLocal.SetTranslation(SliderBase);
                // The signed -1..1 range spans two value units; 1.5 cm per unit
                // keeps the full physical slider travel at the original 3 cm.
                SliderRootLocal.SetScale3D(FVector(1.0f, 1.0f, FaceSliderTravelCm));
                const FRigElementKey SliderRootKey = HierarchyController->AddNull(
                    FName(*FString::Printf(TEXT("NULL_FaceSlider_%02d"), SpecIndex)),
                    GroupParentKey, SliderRootLocal, false, false, false);
                if (SliderRootKey.Name.IsNone())
                {
                    Warnings.Add(FString::Printf(
                        TEXT("Control Rig failed to create slider root for '%s'"), *Spec.MorphName));
                    continue;
                }

                FRigControlSettings FaceSettings;
                FaceSettings.AnimationType = ERigControlAnimationType::AnimationControl;
                FaceSettings.ControlType = ERigControlType::Float;
                FaceSettings.PrimaryAxis = ERigControlAxis::Z;
                FaceSettings.DisplayName = FName(*Spec.MorphName);
                FaceSettings.ShapeName = TEXT("Sphere_Solid");
                FaceSettings.ShapeColor = FaceControlGroupColor(Spec.Group);
                FaceSettings.bShapeVisible = true;
                FaceSettings.bDrawLimits = true;
                ConfigureFaceFloatLimits(FaceSettings);

                FTransform HandleShapeTransform = FTransform::Identity;
                // Compensate the 1.5x signed slider root so the handle keeps
                // the same final 0.1 * 0.1 * 0.1 visual size as before.
                HandleShapeTransform.SetScale3D(FVector(0.1f, 0.1f, 0.1f / FaceSliderTravelCm));
                const FName FaceControlName = MakeFaceControlName(Spec, SpecIndex);
                const FRigElementKey FaceControlKey = HierarchyController->AddControl(
                    FaceControlName, SliderRootKey, FaceSettings,
                    URigHierarchy::MakeControlValueFromFloat(0.0f), FTransform::Identity,
                    HandleShapeTransform, false, false);
                if (FaceControlKey.Name.IsNone())
                {
                    Warnings.Add(FString::Printf(
                        TEXT("Control Rig failed to create face slider '%s'"), *Spec.MorphName));
                    continue;
                }

                FRigControlSettings LabelSettings;
                LabelSettings.AnimationType = ERigControlAnimationType::VisualCue;
                LabelSettings.ControlType = ERigControlType::EulerTransform;
                LabelSettings.DisplayName = FName(*Spec.MorphName);
                LabelSettings.ShapeName = TEXT("Sphere_Thick");
                LabelSettings.ShapeColor = FLinearColor(0.03f, 0.03f, 0.03f, 1.0f);
                LabelSettings.bShapeVisible = true;
                LabelSettings.bDrawLimits = false;
                FTransform LabelOffset = FTransform::Identity;
                const float LabelBackgroundYOffset = (Spec.Column % 2) == 0
                    ? FaceLabelOddColumnBackgroundYOffsetCm : FaceLabelEvenColumnBackgroundYOffsetCm;
                LabelOffset.SetTranslation(SliderBase + FVector(0.0f, LabelBackgroundYOffset, -FaceLabelHeightCm));
                FTransform LabelShapeTransform = FTransform::Identity;
                LabelShapeTransform.SetScale3D(FVector(0.001f));
                const FRigElementKey LabelKey = HierarchyController->AddControl(
                    FName(*FString::Printf(TEXT("CTRL_FaceLabel_%02d"), SpecIndex)),
                    GroupParentKey, LabelSettings, LabelSettings.GetIdentityValue(),
                    LabelOffset, LabelShapeTransform, false, false);
                if (LabelKey.Name.IsNone())
                {
                    Warnings.Add(FString::Printf(
                        TEXT("Control Rig failed to create face label anchor '%s'"), *Spec.MorphName));
                }
                Hierarchy->SetInt32Metadata(LabelKey, TEXT("PMXColumn"), Spec.Column);
                const FName CurveName = Spec.CurveName;
                const FRigElementKey CurveKey = CurveName.IsNone()
                    ? FRigElementKey()
                    : HierarchyController->AddCurve(CurveName, 0.0f, false, false);
                if (!CurveKey.Name.IsNone())
                {
                    FaceBindings.Add({ FaceControlName, CurveName, Spec.Group });
                }
                else
                {
                    Warnings.Add(FString::Printf(
                        TEXT("Control Rig failed to create face curve '%s'"), *CurveName.ToString()));
                }
                ++FaceControlCount;
            }
        }
    }

    // ElementAdded normally propagates the whole hierarchy to every live rig
    // instance. A generated PMX rig can contain hundreds of bones, controls,
    // nulls and curves, so publish the finished hierarchy once instead of
    // copying an increasingly large hierarchy after every element.
    HierarchyNotificationGuard.Reset();
    if (!bHierarchyNotificationsWereSuspended)
    {
        Hierarchy->Notify(ERigHierarchyNotification::HierarchyReset, {});
    }

    FRigUnit_BeginExecution BeginDefaults;
    URigVMUnitNode* Begin = GraphController->AddUnitNode(BeginDefaults, TEXT("Execute"),
        FVector2D(-11000.0, 0.0), TEXT("MMD_ForwardsSolve"), false, false);
    URigVMUnitNode* PreviousMutable = Begin;
    const int32 GroupCount = BodyGroupIndex(EControlRigBodyGroup::Count);
    const int32 FaceGroupCount = FaceControlGroupIndex(EMMDFaceControlGroup::Count);
    TArray<TArray<int32>> DirectControlsByGroup;
    TArray<TArray<int32>> IkBindingsByGroup;
    TArray<TArray<URigVMNode*>> GraphNodesByGroup;
    TArray<TArray<URigVMNode*>> FaceForwardNodesByGroup;
    TArray<TArray<URigVMNode*>> FaceBackwardNodesByGroup;
    TArray<TArray<URigVMNode*>> BackwardBodyNodesByGroup;
    TArray<TArray<URigVMNode*>> BackwardPoleNodesByGroup;
    DirectControlsByGroup.SetNum(GroupCount);
    IkBindingsByGroup.SetNum(GroupCount);
    GraphNodesByGroup.SetNum(GroupCount);
    FaceForwardNodesByGroup.SetNum(FaceGroupCount);
    FaceBackwardNodesByGroup.SetNum(FaceGroupCount);
    BackwardBodyNodesByGroup.SetNum(GroupCount);
    BackwardPoleNodesByGroup.SetNum(GroupCount);

    for (int32 ControlIndex = 0; ControlIndex < Controls.Num(); ++ControlIndex)
    {
        const FControlBinding& Binding = Controls[ControlIndex];
        if (!Binding.bDirectFk || !Skeleton.Bones.IsValidIndex(Binding.BoneIndex)) continue;
        const int32 GroupIndex = BodyGroupIndex(Binding.GraphGroup);
        if (DirectControlsByGroup.IsValidIndex(GroupIndex))
        {
            DirectControlsByGroup[GroupIndex].Add(ControlIndex);
        }
    }
    for (int32 IkIndex = 0; IkIndex < IkBindings.Num(); ++IkIndex)
    {
        const int32 GroupIndex = BodyGroupIndex(IkBindings[IkIndex].GraphGroup);
        if (IkBindingsByGroup.IsValidIndex(GroupIndex))
        {
            IkBindingsByGroup[GroupIndex].Add(IkIndex);
        }
    }

    auto AddNodeToGroup = [&](EControlRigBodyGroup Group, URigVMNode* Node)
    {
        const int32 GroupIndex = BodyGroupIndex(Group);
        if (Node && GraphNodesByGroup.IsValidIndex(GroupIndex))
        {
            GraphNodesByGroup[GroupIndex].Add(Node);
        }
    };

    auto AddNodeToFaceForwardGroup = [&](EMMDFaceControlGroup Group, URigVMNode* Node)
    {
        const int32 GroupIndex = FaceControlGroupIndex(Group);
        if (Node && FaceForwardNodesByGroup.IsValidIndex(GroupIndex))
        {
            FaceForwardNodesByGroup[GroupIndex].Add(Node);
        }
    };

    auto AddNodeToFaceBackwardGroup = [&](EMMDFaceControlGroup Group, URigVMNode* Node)
    {
        const int32 GroupIndex = FaceControlGroupIndex(Group);
        if (Node && FaceBackwardNodesByGroup.IsValidIndex(GroupIndex))
        {
            FaceBackwardNodesByGroup[GroupIndex].Add(Node);
        }
    };

    auto AddNodeToBackwardBodyGroup = [&](EControlRigBodyGroup Group, URigVMNode* Node)
    {
        const int32 GroupIndex = BodyGroupIndex(Group);
        if (Node && BackwardBodyNodesByGroup.IsValidIndex(GroupIndex))
        {
            BackwardBodyNodesByGroup[GroupIndex].Add(Node);
        }
    };

    auto AddNodeToBackwardPoleGroup = [&](EControlRigBodyGroup Group, URigVMNode* Node)
    {
        const int32 GroupIndex = BodyGroupIndex(Group);
        if (Node && BackwardPoleNodesByGroup.IsValidIndex(GroupIndex))
        {
            BackwardPoleNodesByGroup[GroupIndex].Add(Node);
        }
    };

    auto AddCommentForNodes = [&](const TArray<URigVMNode*>& Nodes,
        const FString& Comment, const FLinearColor& Color, const FString& NodeName)
    {
        bool bHasNode = false;
        FVector2D MinPosition = FVector2D::ZeroVector;
        FVector2D MaxPosition = FVector2D::ZeroVector;
        for (URigVMNode* Node : Nodes)
        {
            if (!Node) continue;
            FVector2D NodeSize = Node->GetSize();
            if (NodeSize.X <= 0.0 || NodeSize.Y <= 0.0)
            {
                NodeSize = FVector2D(300.0, 180.0);
            }
            const FVector2D NodePosition = Node->GetPosition();
            if (!bHasNode)
            {
                MinPosition = NodePosition;
                MaxPosition = NodePosition + NodeSize;
                bHasNode = true;
            }
            else
            {
                MinPosition.X = FMath::Min(MinPosition.X, NodePosition.X);
                MinPosition.Y = FMath::Min(MinPosition.Y, NodePosition.Y);
                MaxPosition.X = FMath::Max(MaxPosition.X, NodePosition.X + NodeSize.X);
                MaxPosition.Y = FMath::Max(MaxPosition.Y, NodePosition.Y + NodeSize.Y);
            }
        }
        if (!bHasNode) return;

        constexpr float CommentPadding = 100.0f;
        if (!GraphController->AddCommentNode(
            Comment,
            MinPosition - FVector2D(CommentPadding, CommentPadding),
            (MaxPosition - MinPosition) + FVector2D(CommentPadding * 2.0f, CommentPadding * 2.0f),
            Color, NodeName, false, false))
        {
            Warnings.Add(FString::Printf(TEXT("Control Rig failed to create graph group '%s'"), *Comment));
        }
    };

    int32 Row = 0;
    auto ChainMutable = [&](URigVMUnitNode* MutableNode)
    {
        if (!MutableNode || !PreviousMutable) return false;
        if (!AddLink(*GraphController, *PreviousMutable, TEXT("ExecuteContext"),
            *MutableNode, TEXT("ExecuteContext")))
        {
            return false;
        }
        PreviousMutable = MutableNode;
        return true;
    };

    // Forward face solve: the hierarchy can retain negative values produced
    // by Backwards Solve, but morph output is always clamped to the MMD 0..1
    // range before SetCurveValue.
    constexpr float FaceForwardStartX = -9000.0f;
    constexpr float FaceForwardGroupSpacing = 1000.0f;
    constexpr float FaceForwardNodeSpacing = 240.0f;
    constexpr float FaceForwardClampOffsetX = 300.0f;
    constexpr float FaceForwardSetOffsetX = 650.0f;
    TArray<int32> FaceForwardRows;
    FaceForwardRows.Init(0, FaceGroupCount);
    int32 FaceForwardIndex = 0;
    for (const FFaceControlBinding& FaceBinding : FaceBindings)
    {
        const int32 FaceGroupIndex = FaceControlGroupIndex(FaceBinding.Group);
        const int32 GroupRow = FaceForwardRows.IsValidIndex(FaceGroupIndex)
            ? FaceForwardRows[FaceGroupIndex]++ : 0;
        const float GroupX = FaceForwardStartX + FaceGroupIndex * FaceForwardGroupSpacing;
        const float NodeY = GroupRow * FaceForwardNodeSpacing;

        FRigUnit_GetControlFloat GetDefaults;
        GetDefaults.Control = FaceBinding.ControlName;
        URigVMUnitNode* GetNode = GraphController->AddUnitNode(GetDefaults, TEXT("Execute"),
            FVector2D(GroupX, NodeY),
            FString::Printf(TEXT("MMD_Face_Forward_GetControl_%02d"), FaceForwardIndex), false, false);

        FRigVMFunction_MathFloatClamp ClampDefaults;
        ClampDefaults.Minimum = 0.0f;
        ClampDefaults.Maximum = 1.0f;
        URigVMUnitNode* ClampNode = GraphController->AddUnitNode(ClampDefaults, TEXT("Execute"),
            FVector2D(GroupX + FaceForwardClampOffsetX, NodeY),
            FString::Printf(TEXT("MMD_Face_Forward_Clamp_%02d"), FaceForwardIndex), false, false);

        // UE 5.8's SetCurveValue declaration omits the module export macro on
        // its legacy virtual Execute method. Create the node from its script
        // struct and set the Curve pin afterward so the editor module does not
        // require that unexported vtable entry at link time.
        URigVMUnitNode* SetNode = GraphController->AddUnitNode(FRigUnit_SetCurveValue::StaticStruct(), TEXT("Execute"),
            FVector2D(GroupX + FaceForwardSetOffsetX, NodeY),
            FString::Printf(TEXT("MMD_Face_Forward_SetCurve_%02d"), FaceForwardIndex), false, false);
        if (SetNode)
        {
            if (URigVMPin* CurvePin = SetNode->FindPin(TEXT("Curve")))
            {
                GraphController->SetPinDefaultValue(CurvePin, FaceBinding.CurveName.ToString(), true, false, false);
            }
            else
            {
                SetNode = nullptr;
            }
        }

        const bool bWired = GetNode && ClampNode && SetNode &&
            AddLink(*GraphController, *GetNode, TEXT("FloatValue"), *ClampNode, TEXT("Value")) &&
            AddLink(*GraphController, *ClampNode, TEXT("Result"), *SetNode, TEXT("Value")) &&
            ChainMutable(SetNode);
        AddNodeToFaceForwardGroup(FaceBinding.Group, GetNode);
        AddNodeToFaceForwardGroup(FaceBinding.Group, ClampNode);
        AddNodeToFaceForwardGroup(FaceBinding.Group, SetNode);
        if (!bWired)
        {
            Warnings.Add(FString::Printf(TEXT("Control Rig failed to wire face forward solve '%s'"),
                *FaceBinding.ControlName.ToString()));
        }
        ++FaceForwardIndex;
    }

    constexpr float NodeSpacing = 260.0f;
    constexpr float BodyForwardStartX = -4700.0f;
    constexpr float BodyForwardGroupSpacing = 900.0f;
    constexpr float BodyForwardSetOffsetX = 400.0f;
    constexpr float BodyForwardIkGetOffsetX = 420.0f;
    constexpr float BodyForwardIkOffsetX = 820.0f;
    for (int32 GroupIndex = 0; GroupIndex < GroupCount; ++GroupIndex)
    {
        if (DirectControlsByGroup[GroupIndex].IsEmpty() && IkBindingsByGroup[GroupIndex].IsEmpty())
        {
            continue;
        }

        int32 GroupRow = 0;
        const float GroupX = BodyForwardStartX + GroupIndex * BodyForwardGroupSpacing;
        for (const int32 ControlIndex : DirectControlsByGroup[GroupIndex])
        {
            const FControlBinding& Binding = Controls[ControlIndex];
            const float NodeY = GroupRow * NodeSpacing;
            const FVector2D GetPosition(GroupX, NodeY);
            const FVector2D SetPosition(GroupX + BodyForwardSetOffsetX, NodeY);
            URigVMUnitNode* GetNode = AddGetTransformNode(*GraphController, Binding.ControlName,
                GetPosition, FString::Printf(TEXT("MMD_Get_%s"), *Binding.ControlName.ToString()));
            URigVMUnitNode* SetNode = nullptr;
            bool bWired = false;
            const FRigElementKey TargetKey(Skeleton.Bones[Binding.BoneIndex].AssetName, ERigElementType::Bone);
            if (Binding.bRotationOnly)
            {
                FRigUnit_SetRotation SetDefaults;
                SetDefaults.Item = TargetKey;
                SetDefaults.Space = ERigVMTransformSpace::GlobalSpace;
                SetDefaults.bInitial = false;
                SetDefaults.bPropagateToChildren = Binding.bPropagateToChildren;
                SetNode = GraphController->AddUnitNode(SetDefaults, TEXT("Execute"), SetPosition,
                    FString::Printf(TEXT("MMD_SetRotation_%s"), *Binding.ControlName.ToString()), false, false);
                bWired = GetNode && SetNode &&
                    AddLink(*GraphController, *GetNode, TEXT("Transform.Rotation"), *SetNode, TEXT("Value"));
            }
            else
            {
                FRigUnit_SetTransform SetDefaults;
                SetDefaults.Item = TargetKey;
                SetDefaults.Space = ERigVMTransformSpace::GlobalSpace;
                SetDefaults.bInitial = false;
                SetDefaults.bPropagateToChildren = Binding.bPropagateToChildren;
                SetNode = GraphController->AddUnitNode(SetDefaults, TEXT("Execute"), SetPosition,
                    FString::Printf(TEXT("MMD_Set_%s"), *Binding.ControlName.ToString()), false, false);
                bWired = GetNode && SetNode &&
                    AddLink(*GraphController, *GetNode, TEXT("Transform"), *SetNode, TEXT("Value"));
            }
            AddNodeToGroup(Binding.GraphGroup, GetNode);
            AddNodeToGroup(Binding.GraphGroup, SetNode);
            if (!GetNode || !SetNode || !bWired || !ChainMutable(SetNode))
            {
                Warnings.Add(FString::Printf(TEXT("Control Rig failed to wire FK control '%s'"), *Binding.ControlName.ToString()));
            }
            ++GroupRow;
            ++Row;
        }

        for (const int32 IkIndex : IkBindingsByGroup[GroupIndex])
        {
            const FIkBinding& Binding = IkBindings[IkIndex];
            const float NodeY = GroupRow * NodeSpacing;
            URigVMUnitNode* EffectorNode = AddGetTransformNode(*GraphController, Binding.EffectorControl,
                FVector2D(GroupX + BodyForwardIkGetOffsetX, NodeY),
                FString::Printf(TEXT("MMD_Get_%s"), *Binding.EffectorControl.ToString()));
            URigVMUnitNode* PoleNode = AddGetTransformNode(*GraphController, Binding.PoleControl,
                FVector2D(GroupX + BodyForwardIkGetOffsetX, NodeY + 100.0),
                FString::Printf(TEXT("MMD_Get_%s"), *Binding.PoleControl.ToString()));
            FRigUnit_TwoBoneIKSimplePerItem IkDefaults;
            IkDefaults.ItemA = FRigElementKey(BoneName(Skeleton, Binding.A), ERigElementType::Bone);
            IkDefaults.ItemB = FRigElementKey(BoneName(Skeleton, Binding.B), ERigElementType::Bone);
            IkDefaults.EffectorItem = FRigElementKey(BoneName(Skeleton, Binding.Effector), ERigElementType::Bone);
            IkDefaults.PrimaryAxis = Binding.PrimaryAxis;
            IkDefaults.SecondaryAxis = Binding.SecondaryAxis;
            IkDefaults.PoleVectorKind = EControlRigVectorKind::Location;
            IkDefaults.bEnableStretch = false;
            IkDefaults.bPropagateToChildren = true;
            URigVMUnitNode* IkNode = GraphController->AddUnitNode(IkDefaults, TEXT("Execute"),
                FVector2D(GroupX + BodyForwardIkOffsetX, NodeY), FString::Printf(TEXT("MMD_BasicIK_%s_%s"),
                    Binding.bArm ? TEXT("Arm") : TEXT("Leg"), *SideSuffix(Binding.Side)), false, false);
            AddNodeToGroup(Binding.GraphGroup, EffectorNode);
            AddNodeToGroup(Binding.GraphGroup, PoleNode);
            AddNodeToGroup(Binding.GraphGroup, IkNode);
            if (!EffectorNode || !PoleNode || !IkNode ||
                !AddLink(*GraphController, *EffectorNode, TEXT("Transform"), *IkNode, TEXT("Effector")) ||
                !AddLink(*GraphController, *PoleNode, TEXT("Transform.Translation"), *IkNode, TEXT("PoleVector")) ||
                !ChainMutable(IkNode))
            {
                Warnings.Add(FString::Printf(TEXT("Control Rig failed to wire %s limb IK"),
                    Binding.Side == EMMDSide::Left ? TEXT("left") : TEXT("right")));
            }
            ++GroupRow;
            ++Row;
        }
    }

    for (int32 GroupIndex = 0; GroupIndex < GroupCount; ++GroupIndex)
    {
        const EControlRigBodyGroup Group = static_cast<EControlRigBodyGroup>(GroupIndex);
        AddCommentForNodes(GraphNodesByGroup[GroupIndex], BodyGroupLabel(Group),
            BodyGroupColor(Group), FString::Printf(TEXT("MMD_Group_%s"), *BodyGroupToken(Group)));
    }

    for (int32 GroupIndex = 0; GroupIndex < FaceGroupCount; ++GroupIndex)
    {
        const EMMDFaceControlGroup Group = static_cast<EMMDFaceControlGroup>(GroupIndex);
        const FString GroupToken = FaceControlGroupToken(Group);
        AddCommentForNodes(FaceForwardNodesByGroup[GroupIndex],
            FString::Printf(TEXT("Face Forward / %s"), *GroupToken), FaceControlGroupColor(Group),
            FString::Printf(TEXT("MMD_Face_ForwardGroup_%s"), *GroupToken));
    }

    // Backwards Solve mirrors the current rig design: direct controls read the
    // animated bone transform back into the matching control, while arm pole
    // controls are reconstructed from the solved three-bone plane.
    FRigUnit_InverseExecution InverseDefaults;
    URigVMUnitNode* Inverse = GraphController->AddUnitNode(InverseDefaults, TEXT("Execute"),
        FVector2D(2800.0, 0.0), TEXT("MMD_BackwardsSolve"), false, false);
    URigVMUnitNode* PreviousBackwardMutable = Inverse;
    auto ChainBackwardMutable = [&](URigVMUnitNode* MutableNode)
    {
        if (!MutableNode || !PreviousBackwardMutable) return false;
        if (!AddLink(*GraphController, *PreviousBackwardMutable, TEXT("ExecuteContext"),
            *MutableNode, TEXT("ExecuteContext")))
        {
            return false;
        }
        PreviousBackwardMutable = MutableNode;
        return true;
    };

    constexpr float FaceBackwardStartX = 3300.0f;
    constexpr float FaceBackwardGroupSpacing = 1000.0f;
    constexpr float FaceBackwardNodeSpacing = 240.0f;
    constexpr float FaceBackwardClampOffsetX = 300.0f;
    constexpr float FaceBackwardSetOffsetX = 650.0f;
    TArray<int32> FaceBackwardRows;
    FaceBackwardRows.Init(0, FaceGroupCount);
    int32 FaceBackwardIndex = 0;
    for (const FFaceControlBinding& FaceBinding : FaceBindings)
    {
        const int32 FaceGroupIndex = FaceControlGroupIndex(FaceBinding.Group);
        const int32 GroupRow = FaceBackwardRows.IsValidIndex(FaceGroupIndex)
            ? FaceBackwardRows[FaceGroupIndex]++ : 0;
        const float GroupX = FaceBackwardStartX + FaceGroupIndex * FaceBackwardGroupSpacing;
        const float NodeY = GroupRow * FaceBackwardNodeSpacing;

        FRigUnit_GetCurveValue GetDefaults;
        GetDefaults.Curve = FaceBinding.CurveName;
        URigVMUnitNode* GetNode = GraphController->AddUnitNode(GetDefaults, TEXT("Execute"),
            FVector2D(GroupX, NodeY),
            FString::Printf(TEXT("MMD_Face_Backward_GetCurve_%02d"), FaceBackwardIndex), false, false);

        FRigVMFunction_MathFloatClamp ClampDefaults;
        ClampDefaults.Minimum = -1.0f;
        ClampDefaults.Maximum = 1.0f;
        URigVMUnitNode* ClampNode = GraphController->AddUnitNode(ClampDefaults, TEXT("Execute"),
            FVector2D(GroupX + FaceBackwardClampOffsetX, NodeY),
            FString::Printf(TEXT("MMD_Face_Backward_Clamp_%02d"), FaceBackwardIndex), false, false);

        FRigUnit_SetControlFloat SetDefaults;
        SetDefaults.Control = FaceBinding.ControlName;
        SetDefaults.Weight = 1.0f;
        URigVMUnitNode* SetNode = GraphController->AddUnitNode(SetDefaults, TEXT("Execute"),
            FVector2D(GroupX + FaceBackwardSetOffsetX, NodeY),
            FString::Printf(TEXT("MMD_Face_Backward_SetControl_%02d"), FaceBackwardIndex), false, false);

        const bool bWired = GetNode && ClampNode && SetNode &&
            AddLink(*GraphController, *GetNode, TEXT("Value"), *ClampNode, TEXT("Value")) &&
            AddLink(*GraphController, *ClampNode, TEXT("Result"), *SetNode, TEXT("FloatValue")) &&
            ChainBackwardMutable(SetNode);
        if (!bWired)
        {
            Warnings.Add(FString::Printf(TEXT("Control Rig failed to wire face backward solve '%s'"),
                *FaceBinding.ControlName.ToString()));
        }
        AddNodeToFaceBackwardGroup(FaceBinding.Group, GetNode);
        AddNodeToFaceBackwardGroup(FaceBinding.Group, ClampNode);
        AddNodeToFaceBackwardGroup(FaceBinding.Group, SetNode);
        ++FaceBackwardIndex;
    }

    for (int32 GroupIndex = 0; GroupIndex < FaceGroupCount; ++GroupIndex)
    {
        const EMMDFaceControlGroup Group = static_cast<EMMDFaceControlGroup>(GroupIndex);
        const FString GroupToken = FaceControlGroupToken(Group);
        AddCommentForNodes(FaceBackwardNodesByGroup[GroupIndex],
            FString::Printf(TEXT("Face Backward / %s"), *GroupToken), FaceControlGroupColor(Group),
            FString::Printf(TEXT("MMD_Face_BackwardGroup_%s"), *GroupToken));
    }

    constexpr float BackwardNodeSpacing = 260.0f;
    constexpr float BackwardBodyStartX = 7200.0f;
    constexpr float BackwardBodyGroupSpacing = 900.0f;
    constexpr float BackwardBodySetOffsetX = 420.0f;
    TArray<int32> BackwardBodyRows;
    BackwardBodyRows.Init(0, GroupCount);
    for (const FControlBinding& Binding : Controls)
    {
        if (Binding.bPole || !Skeleton.Bones.IsValidIndex(Binding.BoneIndex)) continue;

        const int32 BodyGroupIndexValue = BodyGroupIndex(Binding.GraphGroup);
        const int32 GroupRow = BackwardBodyRows.IsValidIndex(BodyGroupIndexValue)
            ? BackwardBodyRows[BodyGroupIndexValue]++ : 0;
        const float GroupX = BackwardBodyStartX + BodyGroupIndexValue * BackwardBodyGroupSpacing;
        const float NodeY = GroupRow * BackwardNodeSpacing;
        const FRigElementKey BoneKey(
            Skeleton.Bones[Binding.BoneIndex].AssetName, ERigElementType::Bone);
        const bool bFingerControl =
            Skeleton.Bones[Binding.BoneIndex].SemanticMapping.Semantic.Semantic == EMMDBoneSemantic::Finger;
        if (bFingerControl)
        {
            // Finger controls are parented to controls (the hand controller
            // for the first segment, then the previous finger segment), not
            // directly to bones. Resolve the delta in that same control space
            // so moving the hand controller does not introduce an extra wrist
            // offset or stretch.
            FName ParentControlName = Binding.PreferredParent;
            if (ParentControlName.IsNone() || !AddedControlKeys.Contains(ParentControlName))
            {
                ParentControlName = NearestParentControl(
                    Skeleton, Binding.BoneIndex, ControlByBone, NAME_None);
            }

            FRigUnit_GetRelativeTransformForItem DeltaDefaults;
            DeltaDefaults.Child = BoneKey;
            DeltaDefaults.bChildInitial = false;
            DeltaDefaults.Parent = ParentControlName.IsNone()
                ? FRigElementKey()
                : FRigElementKey(ParentControlName, ERigElementType::Control);
            DeltaDefaults.bParentInitial = false;
            URigVMUnitNode* DeltaNode = GraphController->AddUnitNode(DeltaDefaults, TEXT("Execute"),
                FVector2D(GroupX, NodeY),
                FString::Printf(TEXT("MMD_Backward_FingerDelta_%s"), *Binding.ControlName.ToString()),
                false, false);
            FRigUnit_SetRotation SetFingerDefaults;
            SetFingerDefaults.Item = FRigElementKey(Binding.ControlName, ERigElementType::Control);
            SetFingerDefaults.Space = ERigVMTransformSpace::LocalSpace;
            SetFingerDefaults.bInitial = false;
            SetFingerDefaults.bPropagateToChildren = false;
            URigVMUnitNode* SetFingerNode = GraphController->AddUnitNode(SetFingerDefaults, TEXT("Execute"),
                FVector2D(GroupX + BackwardBodySetOffsetX, NodeY),
                FString::Printf(TEXT("MMD_Backward_SetFinger_%s"), *Binding.ControlName.ToString()),
                false, false);
            const bool bFingerWired = DeltaNode && SetFingerNode &&
                AddLink(*GraphController, *DeltaNode, TEXT("RelativeTransform.Rotation"),
                    *SetFingerNode, TEXT("Value"));
            if (!bFingerWired || !ChainBackwardMutable(SetFingerNode))
            {
                Warnings.Add(FString::Printf(
                    TEXT("Control Rig failed to wire Backwards Solve finger '%s'"),
                    *Binding.ControlName.ToString()));
            }
            AddNodeToBackwardBodyGroup(Binding.GraphGroup, DeltaNode);
            AddNodeToBackwardBodyGroup(Binding.GraphGroup, SetFingerNode);
            continue;
        }

        URigVMUnitNode* GetBoneNode = AddGetItemTransformNode(*GraphController, BoneKey,
            ERigVMTransformSpace::GlobalSpace, false, FVector2D(GroupX, NodeY),
            FString::Printf(TEXT("MMD_Backward_GetBone_%s"), *Binding.ControlName.ToString()));
        URigVMUnitNode* SetControlNode = nullptr;
        bool bWired = false;
        if (Binding.bRotationOnly)
        {
            FRigUnit_SetRotation SetDefaults;
            SetDefaults.Item = FRigElementKey(Binding.ControlName, ERigElementType::Control);
            SetDefaults.Space = ERigVMTransformSpace::GlobalSpace;
            SetDefaults.bInitial = false;
            SetDefaults.bPropagateToChildren = false;
            SetControlNode = GraphController->AddUnitNode(SetDefaults, TEXT("Execute"),
                FVector2D(GroupX + BackwardBodySetOffsetX, NodeY),
                FString::Printf(TEXT("MMD_Backward_SetRotation_%s"), *Binding.ControlName.ToString()),
                false, false);
            bWired = GetBoneNode && SetControlNode &&
                AddLink(*GraphController, *GetBoneNode, TEXT("Transform.Rotation"),
                    *SetControlNode, TEXT("Value"));
        }
        else
        {
            FRigUnit_SetTransform SetDefaults;
            SetDefaults.Item = FRigElementKey(Binding.ControlName, ERigElementType::Control);
            SetDefaults.Space = ERigVMTransformSpace::GlobalSpace;
            SetDefaults.bInitial = false;
            SetDefaults.bPropagateToChildren = false;
            SetControlNode = GraphController->AddUnitNode(SetDefaults, TEXT("Execute"),
                FVector2D(GroupX + BackwardBodySetOffsetX, NodeY),
                FString::Printf(TEXT("MMD_Backward_SetControl_%s"), *Binding.ControlName.ToString()),
                false, false);
            bWired = GetBoneNode && SetControlNode &&
                AddLink(*GraphController, *GetBoneNode, TEXT("Transform"),
                    *SetControlNode, TEXT("Value"));
        }
        if (!GetBoneNode || !SetControlNode || !bWired || !ChainBackwardMutable(SetControlNode))
        {
            Warnings.Add(FString::Printf(
                TEXT("Control Rig failed to wire Backwards Solve control '%s'"),
                *Binding.ControlName.ToString()));
        }
        AddNodeToBackwardBodyGroup(Binding.GraphGroup, GetBoneNode);
        AddNodeToBackwardBodyGroup(Binding.GraphGroup, SetControlNode);
    }

    constexpr float BackwardPoleStartX = 15100.0f;
    int32 BackwardPoleRow = 0;
    for (const FIkBinding& Binding : IkBindings)
    {
        if (!Binding.bArm || !Skeleton.Bones.IsValidIndex(Binding.A) ||
            !Skeleton.Bones.IsValidIndex(Binding.B) || !Skeleton.Bones.IsValidIndex(Binding.Effector))
        {
            continue;
        }

        const float NodeY = BackwardPoleRow * 520.0f;
        const FString PoleToken = Binding.PoleControl.ToString();
        URigVMUnitNode* StartNode = AddGetItemTransformNode(*GraphController,
            FRigElementKey(BoneName(Skeleton, Binding.A), ERigElementType::Bone),
            ERigVMTransformSpace::GlobalSpace, false, FVector2D(BackwardPoleStartX, NodeY),
            FString::Printf(TEXT("MMD_Backward_PoleStart_%s"), *PoleToken));
        URigVMUnitNode* MiddleNode = AddGetItemTransformNode(*GraphController,
            FRigElementKey(BoneName(Skeleton, Binding.B), ERigElementType::Bone),
            ERigVMTransformSpace::GlobalSpace, false, FVector2D(BackwardPoleStartX, NodeY + 80.0f),
            FString::Printf(TEXT("MMD_Backward_PoleMiddle_%s"), *PoleToken));
        URigVMUnitNode* EndNode = AddGetItemTransformNode(*GraphController,
            FRigElementKey(BoneName(Skeleton, Binding.Effector), ERigElementType::Bone),
            ERigVMTransformSpace::GlobalSpace, false, FVector2D(BackwardPoleStartX, NodeY + 160.0f),
            FString::Printf(TEXT("MMD_Backward_PoleEnd_%s"), *PoleToken));

        FRigVMFunction_MathVectorSub SubDefaults;
        URigVMUnitNode* SegmentNode = GraphController->AddUnitNode(SubDefaults, TEXT("Execute"),
            FVector2D(BackwardPoleStartX + 400.0f, NodeY),
            FString::Printf(TEXT("MMD_Backward_PoleSegment_%s"), *PoleToken),
            false, false);
        URigVMUnitNode* BendNode = GraphController->AddUnitNode(SubDefaults, TEXT("Execute"),
            FVector2D(BackwardPoleStartX + 400.0f, NodeY + 120.0f),
            FString::Printf(TEXT("MMD_Backward_PoleBend_%s"), *PoleToken),
            false, false);

        FRigVMFunction_MathVectorCross CrossDefaults;
        URigVMUnitNode* PlaneNormalNode = GraphController->AddUnitNode(CrossDefaults, TEXT("Execute"),
            FVector2D(BackwardPoleStartX + 800.0f, NodeY),
            FString::Printf(TEXT("MMD_Backward_PolePlane_%s"), *PoleToken),
            false, false);
        URigVMUnitNode* PerpendicularNode = GraphController->AddUnitNode(CrossDefaults, TEXT("Execute"),
            FVector2D(BackwardPoleStartX + 1200.0f, NodeY),
            FString::Printf(TEXT("MMD_Backward_PolePerpendicular_%s"), *PoleToken),
            false, false);

        FRigVMFunction_MathVectorUnit UnitDefaults;
        URigVMUnitNode* UnitNode = GraphController->AddUnitNode(UnitDefaults, TEXT("Execute"),
            FVector2D(BackwardPoleStartX + 1600.0f, NodeY),
            FString::Printf(TEXT("MMD_Backward_PoleDirection_%s"), *PoleToken),
            false, false);

        FRigVMFunction_MathVectorScale ScaleDefaults;
        ScaleDefaults.Factor = static_cast<float>(FMath::Max(
            (GlobalPose[Binding.B].GetLocation() - GlobalPose[Binding.A].GetLocation()).Size() +
            (GlobalPose[Binding.Effector].GetLocation() - GlobalPose[Binding.B].GetLocation()).Size(),
            10.0) * 0.5);
        URigVMUnitNode* ScaleNode = GraphController->AddUnitNode(ScaleDefaults, TEXT("Execute"),
            FVector2D(BackwardPoleStartX + 2000.0f, NodeY),
            FString::Printf(TEXT("MMD_Backward_PoleDistance_%s"), *PoleToken),
            false, false);

        FRigVMFunction_MathVectorAdd AddDefaults;
        URigVMUnitNode* LocationNode = GraphController->AddUnitNode(AddDefaults, TEXT("Execute"),
            FVector2D(BackwardPoleStartX + 2400.0f, NodeY),
            FString::Printf(TEXT("MMD_Backward_PoleLocation_%s"), *PoleToken),
            false, false);
        URigVMUnitNode* InitialPoleNode = AddGetItemTransformNode(*GraphController,
            FRigElementKey(Binding.PoleControl, ERigElementType::Control),
            ERigVMTransformSpace::GlobalSpace, true, FVector2D(BackwardPoleStartX + 2400.0f, NodeY + 120.0f),
            FString::Printf(TEXT("MMD_Backward_InitialPole_%s"), *PoleToken));

        FRigUnit_SetTransform SetPoleDefaults;
        SetPoleDefaults.Item = FRigElementKey(Binding.PoleControl, ERigElementType::Control);
        SetPoleDefaults.Space = ERigVMTransformSpace::GlobalSpace;
        SetPoleDefaults.bInitial = false;
        SetPoleDefaults.bPropagateToChildren = false;
        URigVMUnitNode* SetPoleNode = GraphController->AddUnitNode(SetPoleDefaults, TEXT("Execute"),
            FVector2D(BackwardPoleStartX + 2800.0f, NodeY),
            FString::Printf(TEXT("MMD_Backward_SetPole_%s"), *PoleToken),
            false, false);

        const bool bPoleWired = StartNode && MiddleNode && EndNode && SegmentNode && BendNode &&
            PlaneNormalNode && PerpendicularNode && UnitNode && ScaleNode && LocationNode &&
            InitialPoleNode && SetPoleNode &&
            AddLink(*GraphController, *EndNode, TEXT("Transform.Translation"), *SegmentNode, TEXT("A")) &&
            AddLink(*GraphController, *StartNode, TEXT("Transform.Translation"), *SegmentNode, TEXT("B")) &&
            AddLink(*GraphController, *MiddleNode, TEXT("Transform.Translation"), *BendNode, TEXT("A")) &&
            AddLink(*GraphController, *StartNode, TEXT("Transform.Translation"), *BendNode, TEXT("B")) &&
            AddLink(*GraphController, *SegmentNode, TEXT("Result"), *PlaneNormalNode, TEXT("A")) &&
            AddLink(*GraphController, *BendNode, TEXT("Result"), *PlaneNormalNode, TEXT("B")) &&
            AddLink(*GraphController, *PlaneNormalNode, TEXT("Result"), *PerpendicularNode, TEXT("A")) &&
            AddLink(*GraphController, *SegmentNode, TEXT("Result"), *PerpendicularNode, TEXT("B")) &&
            AddLink(*GraphController, *PerpendicularNode, TEXT("Result"), *UnitNode, TEXT("Value")) &&
            AddLink(*GraphController, *UnitNode, TEXT("Result"), *ScaleNode, TEXT("Value")) &&
            AddLink(*GraphController, *MiddleNode, TEXT("Transform.Translation"), *LocationNode, TEXT("A")) &&
            AddLink(*GraphController, *ScaleNode, TEXT("Result"), *LocationNode, TEXT("B")) &&
            AddLink(*GraphController, *LocationNode, TEXT("Result"), *SetPoleNode, TEXT("Value.Translation")) &&
            AddLink(*GraphController, *InitialPoleNode, TEXT("Transform.Rotation"), *SetPoleNode, TEXT("Value.Rotation")) &&
            AddLink(*GraphController, *InitialPoleNode, TEXT("Transform.Scale3D"), *SetPoleNode, TEXT("Value.Scale3D"));
        if (!bPoleWired || !ChainBackwardMutable(SetPoleNode))
        {
            Warnings.Add(FString::Printf(
                TEXT("Control Rig failed to reconstruct Backwards Solve pole '%s'"), *PoleToken));
        }
        AddNodeToBackwardPoleGroup(Binding.GraphGroup, StartNode);
        AddNodeToBackwardPoleGroup(Binding.GraphGroup, MiddleNode);
        AddNodeToBackwardPoleGroup(Binding.GraphGroup, EndNode);
        AddNodeToBackwardPoleGroup(Binding.GraphGroup, SegmentNode);
        AddNodeToBackwardPoleGroup(Binding.GraphGroup, BendNode);
        AddNodeToBackwardPoleGroup(Binding.GraphGroup, PlaneNormalNode);
        AddNodeToBackwardPoleGroup(Binding.GraphGroup, PerpendicularNode);
        AddNodeToBackwardPoleGroup(Binding.GraphGroup, UnitNode);
        AddNodeToBackwardPoleGroup(Binding.GraphGroup, ScaleNode);
        AddNodeToBackwardPoleGroup(Binding.GraphGroup, LocationNode);
        AddNodeToBackwardPoleGroup(Binding.GraphGroup, InitialPoleNode);
        AddNodeToBackwardPoleGroup(Binding.GraphGroup, SetPoleNode);
        ++BackwardPoleRow;
    }

    for (int32 GroupIndex = 0; GroupIndex < GroupCount; ++GroupIndex)
    {
        const EControlRigBodyGroup Group = static_cast<EControlRigBodyGroup>(GroupIndex);
        const FString GroupToken = BodyGroupToken(Group);
        AddCommentForNodes(BackwardBodyNodesByGroup[GroupIndex],
            FString::Printf(TEXT("Backward Body / %s"), *BodyGroupLabel(Group)),
            BodyGroupColor(Group), FString::Printf(TEXT("MMD_BackwardBody_%s"), *GroupToken));
        AddCommentForNodes(BackwardPoleNodesByGroup[GroupIndex],
            FString::Printf(TEXT("Backward Pole / %s"), *BodyGroupLabel(Group)),
            BodyGroupColor(Group), FString::Printf(TEXT("MMD_BackwardPole_%s"), *GroupToken));
    }

    // Compile the completed graph exactly once while automatic recompilation
    // remains disabled. This prevents hierarchy and node creation from
    // compiling incrementally, even when two rig assets are generated.
    const double GraphAuthoredSeconds = FPlatformTime::Seconds();
    Blueprint->RecompileVM();
    Blueprint->SetAutoVMRecompile(bPreviousAutoVMRecompile);
    Blueprint->RequestRigVMInit();
    Blueprint->MarkPackageDirty();
    const double BuildFinishedSeconds = FPlatformTime::Seconds();
    UE_LOG(LogMMD2Unreal, Display,
        TEXT("[ControlRig] Built %s with %d body controls, %d face controls, %d FK bindings and %d IK solvers in %.2fs (author %.2fs, compile %.2fs)"),
        *ObjectPath, Controls.Num(), FaceControlCount, Row - IkBindings.Num(), IkBindings.Num(),
        BuildFinishedSeconds - BuildStartedSeconds,
        GraphAuthoredSeconds - BuildStartedSeconds,
        BuildFinishedSeconds - GraphAuthoredSeconds);
    return Blueprint;
}

}

UControlRigBlueprint* FMMDControlRigBuilder::Build(const FMMDNormalizedSkeleton& Skeleton,
    USkeletalMesh& Mesh, const FString& BasePath, const FString& MeshName,
    TArray<FString>& Warnings)
{
    UControlRigBlueprint* PrimaryRig = BuildControlRig(
        Skeleton, Mesh, BasePath, MeshName, Warnings, EControlRigArmMode::HandIk);
    BuildControlRig(Skeleton, Mesh, BasePath, MeshName, Warnings, EControlRigArmMode::MmdFk);
    return PrimaryRig;
}

void FMMDControlRigBuilder::BuildIncrementally(const FMMDNormalizedSkeleton& Skeleton,
    USkeletalMesh& Mesh, const FString& BasePath, const FString& MeshName)
{
    TArray<FString> Warnings;
    Build(Skeleton, Mesh, BasePath, MeshName, Warnings);
    for (const FString& Warning : Warnings)
    {
        UE_LOG(LogMMD2Unreal, Warning, TEXT("[ControlRig] %s"), *Warning);
    }
}
