#include "Import/MMDArmAntiClippingBuilder.h"

#include "Animation/AnimBlueprint.h"
#include "Animation/AnimInstance.h"
#include "Animation/AnimBlueprintGeneratedClass.h"
#include "Animation/MMDPmxAnimGraphNodes.h"
#include "AnimationGraphSchema.h"
#include "AnimGraphNode_KawaiiPhysics.h"
#include "AnimGraphNode_Root.h"
#include "EdGraph/EdGraph.h"
#include "EdGraph/EdGraphNode.h"
#include "EdGraph/EdGraphPin.h"
#include "EdGraphUtilities.h"
#include "Editor.h"
#include "Engine/SkeletalMesh.h"
#include "Factories/Factory.h"
#include "Import/MMDImportData.h"
#include "Import/MMDPmxFactory.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "MMD2UnrealCoreModule.h"
#include "PhysicsEngine/AggregateGeom.h"
#include "PhysicsEngine/PhysicsAsset.h"
#include "PhysicsEngine/SkeletalBodySetup.h"
#include "ReferenceSkeleton.h"
#include "Rendering/SkeletalMeshLODModel.h"
#include "Rendering/SkeletalMeshModel.h"
#include "Subsystems/ImportSubsystem.h"
#if WITH_DEV_AUTOMATION_TESTS
#include "Misc/AutomationTest.h"
#endif

namespace
{
constexpr const TCHAR* GeneratedKawaiiNodeCommentPrefix = TEXT("PMX Kawaii Chain | ");
constexpr float MinUsefulCharacterHeightCm = 30.0f;
constexpr float HandProbeRadiusMultiplier = 1.5f;

struct FPendingUiState
{
    bool bValid = false;
    bool bForReimport = false;
    bool bEnabled = true;
    bool bAllowGraphMutation = true;
};

struct FImportRunState
{
    bool bEnabled = true;
    bool bAllowGraphMutation = true;
};

struct FCollisionBuildContext
{
    USkeletalMesh& Mesh;
    const UMMDPmxImportData& ImportData;
    TArray<FTransform> ReferencePose;
    TSet<FName> WeightedBones;
    float CharacterHeight = MinUsefulCharacterHeightCm;
    FBox TorsoBox = FBox(EForceInit::ForceInit);
    FVector NeckLocation = FVector::ZeroVector;
    FVector HeadLocation = FVector::ZeroVector;
    bool bHasNeck = false;
    bool bHasHead = false;
};

FPendingUiState GPendingUiState;
TMap<TWeakObjectPtr<UFactory>, FImportRunState> GReimportRunStates;
FDelegateHandle GPreImportHandle;
FDelegateHandle GPostImportHandle;

const FMMDImportedBone* FindImportedBone(
    const UMMDPmxImportData& ImportData,
    FName BoneName)
{
    return ImportData.Bones.FindByPredicate([BoneName](const FMMDImportedBone& Bone)
    {
        return Bone.AssetName == BoneName;
    });
}

int32 FindImportedBoneIndex(
    const UMMDPmxImportData& ImportData,
    FName BoneName)
{
    return ImportData.Bones.IndexOfByPredicate([BoneName](const FMMDImportedBone& Bone)
    {
        return Bone.AssetName == BoneName;
    });
}

FName FindSemanticBone(
    const UMMDPmxImportData& ImportData,
    EMMDBoneSemantic Semantic,
    EMMDSide Side = EMMDSide::Center)
{
    const FMMDImportedBone* Bone = ImportData.Bones.FindByPredicate(
        [Semantic, Side](const FMMDImportedBone& Candidate)
        {
            const FMMDBoneSemanticInfo& Info = Candidate.SemanticMapping.Semantic;
            return Info.Semantic == Semantic &&
                Info.Side == Side &&
                Info.Role == EMMDBoneRole::Deform;
        });
    return Bone ? Bone->AssetName : NAME_None;
}

TSet<FName> BuildWeightedBoneSet(USkeletalMesh& Mesh)
{
    TSet<FName> Result;
    FSkeletalMeshModel* ImportedModel = Mesh.GetImportedModel();
    if (!ImportedModel || !ImportedModel->LODModels.IsValidIndex(0))
    {
        return Result;
    }

    const FReferenceSkeleton& RefSkeleton = Mesh.GetRefSkeleton();
    const FSkeletalMeshLODModel& LODModel = ImportedModel->LODModels[0];
    for (const FSkelMeshSection& Section : LODModel.Sections)
    {
        const int32 InfluenceCount = FMath::Clamp<int32>(
            Section.MaxBoneInfluences,
            1,
            MAX_TOTAL_INFLUENCES);
        for (const FSoftSkinVertex& Vertex : Section.SoftVertices)
        {
            for (int32 InfluenceIndex = 0;
                InfluenceIndex < InfluenceCount;
                ++InfluenceIndex)
            {
                if (Vertex.InfluenceWeights[InfluenceIndex] == 0)
                {
                    continue;
                }
                const int32 LocalBoneIndex =
                    static_cast<int32>(Vertex.InfluenceBones[InfluenceIndex]);
                if (!Section.BoneMap.IsValidIndex(LocalBoneIndex))
                {
                    continue;
                }
                const int32 RefBoneIndex =
                    static_cast<int32>(Section.BoneMap[LocalBoneIndex]);
                if (RefBoneIndex < 0 || RefBoneIndex >= RefSkeleton.GetNum())
                {
                    continue;
                }
                Result.Add(RefSkeleton.GetBoneName(RefBoneIndex));
            }
        }
    }
    return Result;
}

bool ImportedBoneDependsOn(
    const UMMDPmxImportData& ImportData,
    int32 CandidateIndex,
    int32 DriverIndex)
{
    if (!ImportData.Bones.IsValidIndex(CandidateIndex) ||
        !ImportData.Bones.IsValidIndex(DriverIndex))
    {
        return false;
    }

    TArray<int32> Pending;
    TSet<int32> Visited;
    Pending.Add(CandidateIndex);
    while (!Pending.IsEmpty())
    {
        const int32 Current = Pending.Pop(EAllowShrinking::No);
        if (Current == DriverIndex)
        {
            return true;
        }
        if (!ImportData.Bones.IsValidIndex(Current) ||
            Visited.Contains(Current))
        {
            continue;
        }
        Visited.Add(Current);

        const FMMDImportedBone& Bone = ImportData.Bones[Current];
        if (ImportData.Bones.IsValidIndex(Bone.ParentIndex))
        {
            Pending.Add(Bone.ParentIndex);
        }
        if (!FMath::IsNearlyZero(Bone.AppendRatio) &&
            ImportData.Bones.IsValidIndex(Bone.AppendParentIndex))
        {
            Pending.Add(Bone.AppendParentIndex);
        }
    }
    return false;
}

void AddFollowerReference(
    TArray<FBoneReference>& Followers,
    FName BoneName)
{
    if (BoneName.IsNone() || Followers.ContainsByPredicate(
        [BoneName](const FBoneReference& Existing)
        {
            return Existing.BoneName == BoneName;
        }))
    {
        return;
    }
    FBoneReference& Reference = Followers.AddDefaulted_GetRef();
    Reference.BoneName = BoneName;
}

void PopulateWeightedFollowers(
    FMMDArmAntiClippingChain& Chain,
    EMMDSide Side,
    const FCollisionBuildContext& Context)
{
    Chain.UpperDeformFollowers.Reset();
    Chain.LowerDeformFollowers.Reset();
    Chain.HandDeformFollowers.Reset();

    const int32 UpperIndex = FindImportedBoneIndex(
        Context.ImportData, Chain.UpperArm.BoneName);
    const int32 LowerIndex = FindImportedBoneIndex(
        Context.ImportData, Chain.LowerArm.BoneName);
    const int32 HandIndex = FindImportedBoneIndex(
        Context.ImportData, Chain.Hand.BoneName);
    if (UpperIndex == INDEX_NONE ||
        LowerIndex == INDEX_NONE ||
        HandIndex == INDEX_NONE)
    {
        return;
    }

    for (int32 CandidateIndex = 0;
        CandidateIndex < Context.ImportData.Bones.Num();
        ++CandidateIndex)
    {
        const FMMDImportedBone& Candidate =
            Context.ImportData.Bones[CandidateIndex];
        if (Candidate.AssetName.IsNone() ||
            !Context.WeightedBones.Contains(Candidate.AssetName))
        {
            continue;
        }

        const EMMDSide CandidateSide =
            Candidate.SemanticMapping.Semantic.Side;
        if ((CandidateSide == EMMDSide::Left ||
             CandidateSide == EMMDSide::Right) &&
            CandidateSide != Side)
        {
            continue;
        }

        // Distal ownership wins. A finger or weighted D/helper bone under the
        // hand must move with the hand stage rather than being classified as a
        // generic lower/upper-arm descendant.
        if (ImportedBoneDependsOn(
            Context.ImportData,
            CandidateIndex,
            HandIndex))
        {
            AddFollowerReference(
                Chain.HandDeformFollowers,
                Candidate.AssetName);
        }
        else if (ImportedBoneDependsOn(
            Context.ImportData,
            CandidateIndex,
            LowerIndex))
        {
            AddFollowerReference(
                Chain.LowerDeformFollowers,
                Candidate.AssetName);
        }
        else if (ImportedBoneDependsOn(
            Context.ImportData,
            CandidateIndex,
            UpperIndex))
        {
            AddFollowerReference(
                Chain.UpperDeformFollowers,
                Candidate.AssetName);
        }
    }
}

bool IsBlockerSemantic(EMMDBoneSemantic Semantic)
{
    return Semantic == EMMDBoneSemantic::Center ||
        Semantic == EMMDBoneSemantic::Pelvis ||
        Semantic == EMMDBoneSemantic::Spine ||
        Semantic == EMMDBoneSemantic::Chest ||
        Semantic == EMMDBoneSemantic::UpperChest ||
        Semantic == EMMDBoneSemantic::Neck ||
        Semantic == EMMDBoneSemantic::Head ||
        Semantic == EMMDBoneSemantic::UpperLeg ||
        Semantic == EMMDBoneSemantic::LowerLeg;
}

EMMDArmAntiClippingBlockerRegion ToRegion(EMMDBoneSemantic Semantic)
{
    if (Semantic == EMMDBoneSemantic::UpperLeg ||
        Semantic == EMMDBoneSemantic::LowerLeg)
    {
        return EMMDArmAntiClippingBlockerRegion::Leg;
    }
    if (Semantic == EMMDBoneSemantic::Head)
    {
        return EMMDArmAntiClippingBlockerRegion::Head;
    }
    if (Semantic == EMMDBoneSemantic::Neck)
    {
        return EMMDArmAntiClippingBlockerRegion::Neck;
    }
    return EMMDArmAntiClippingBlockerRegion::Torso;
}

TArray<FTransform> BuildReferenceComponentPose(const USkeletalMesh& Mesh)
{
    const FReferenceSkeleton& RefSkeleton = Mesh.GetRefSkeleton();
    const TArray<FTransform>& LocalPose = RefSkeleton.GetRefBonePose();
    TArray<FTransform> Result;
    Result.SetNum(LocalPose.Num());
    for (int32 Index = 0; Index < LocalPose.Num(); ++Index)
    {
        const int32 Parent = RefSkeleton.GetParentIndex(Index);
        Result[Index] = Parent != INDEX_NONE && Result.IsValidIndex(Parent)
            ? LocalPose[Index] * Result[Parent]
            : LocalPose[Index];
    }
    return Result;
}

bool TryGetReferenceLocation(
    const FCollisionBuildContext& Context,
    FName BoneName,
    FVector& OutLocation)
{
    if (BoneName.IsNone())
    {
        return false;
    }
    const int32 Index = Context.Mesh.GetRefSkeleton().FindBoneIndex(BoneName);
    if (!Context.ReferencePose.IsValidIndex(Index))
    {
        return false;
    }
    const FTransform& Transform = Context.ReferencePose[Index];
    if (Transform.ContainsNaN())
    {
        return false;
    }
    OutLocation = Transform.GetLocation();
    return !OutLocation.ContainsNaN();
}

float ComputeCharacterHeight(FCollisionBuildContext& Context)
{
    bool bAny = false;
    float MinZ = TNumericLimits<float>::Max();
    float MaxZ = -TNumericLimits<float>::Max();
    for (const FMMDImportedBone& Bone : Context.ImportData.Bones)
    {
        const FMMDBoneSemanticInfo& Info = Bone.SemanticMapping.Semantic;
        if (Info.Role != EMMDBoneRole::Deform ||
            Info.Semantic == EMMDBoneSemantic::Unknown ||
            Info.Semantic == EMMDBoneSemantic::Finger)
        {
            continue;
        }

        FVector Position;
        if (!TryGetReferenceLocation(Context, Bone.AssetName, Position))
        {
            continue;
        }
        MinZ = FMath::Min(MinZ, Position.Z);
        MaxZ = FMath::Max(MaxZ, Position.Z);
        bAny = true;
    }

    float Height = bAny ? MaxZ - MinZ : 0.0f;
    if (!FMath::IsFinite(Height) || Height < MinUsefulCharacterHeightCm)
    {
        const FBoxSphereBounds Bounds = Context.Mesh.GetBounds();
        Height = Bounds.BoxExtent.ContainsNaN() ? 0.0f : Bounds.BoxExtent.Z * 2.0f;
    }
    return FMath::Max(
        FMath::IsFinite(Height) ? Height : MinUsefulCharacterHeightCm,
        MinUsefulCharacterHeightCm);
}

void FinalizeCollisionContext(FCollisionBuildContext& Context)
{
    Context.ReferencePose = BuildReferenceComponentPose(Context.Mesh);
    Context.WeightedBones = BuildWeightedBoneSet(Context.Mesh);
    Context.CharacterHeight = ComputeCharacterHeight(Context);

    const TPair<EMMDBoneSemantic, EMMDSide> TorsoBones[] = {
        { EMMDBoneSemantic::Center, EMMDSide::Center },
        { EMMDBoneSemantic::Pelvis, EMMDSide::Center },
        { EMMDBoneSemantic::Spine, EMMDSide::Center },
        { EMMDBoneSemantic::Chest, EMMDSide::Center },
        { EMMDBoneSemantic::UpperChest, EMMDSide::Center },
        { EMMDBoneSemantic::Neck, EMMDSide::Center },
        { EMMDBoneSemantic::Shoulder, EMMDSide::Left },
        { EMMDBoneSemantic::Shoulder, EMMDSide::Right }
    };

    for (const TPair<EMMDBoneSemantic, EMMDSide>& Candidate : TorsoBones)
    {
        FVector Position;
        if (TryGetReferenceLocation(
            Context,
            FindSemanticBone(Context.ImportData, Candidate.Key, Candidate.Value),
            Position))
        {
            Context.TorsoBox += Position;
        }
    }

    if (!Context.TorsoBox.IsValid)
    {
        const FBoxSphereBounds Bounds = Context.Mesh.GetBounds();
        if (!Bounds.Origin.ContainsNaN() && !Bounds.BoxExtent.ContainsNaN())
        {
            Context.TorsoBox = FBox(
                Bounds.Origin - Bounds.BoxExtent * FVector(0.55f, 0.55f, 0.75f),
                Bounds.Origin + Bounds.BoxExtent * FVector(0.55f, 0.55f, 0.75f));
        }
    }

    if (!Context.TorsoBox.IsValid)
    {
        const float HalfHeight = Context.CharacterHeight * 0.25f;
        Context.TorsoBox = FBox(
            FVector(-HalfHeight, -HalfHeight, -HalfHeight),
            FVector(HalfHeight, HalfHeight, HalfHeight));
    }

    Context.TorsoBox = Context.TorsoBox.ExpandBy(
        FMath::Max(Context.CharacterHeight * 0.12f, 8.0f));
    Context.bHasNeck = TryGetReferenceLocation(
        Context,
        FindSemanticBone(Context.ImportData, EMMDBoneSemantic::Neck),
        Context.NeckLocation);
    Context.bHasHead = TryGetReferenceLocation(
        Context,
        FindSemanticBone(Context.ImportData, EMMDBoneSemantic::Head),
        Context.HeadLocation);
}

float MaxAllowedDimension(
    EMMDArmAntiClippingBlockerRegion Region,
    float CharacterHeight)
{
    if (Region == EMMDArmAntiClippingBlockerRegion::Leg)
    {
        return FMath::Max(28.0f, CharacterHeight * 0.45f);
    }
    if (Region == EMMDArmAntiClippingBlockerRegion::Head)
    {
        return FMath::Max(18.0f, CharacterHeight * 0.28f);
    }
    if (Region == EMMDArmAntiClippingBlockerRegion::Neck)
    {
        return FMath::Max(12.0f, CharacterHeight * 0.18f);
    }
    return FMath::Max(28.0f, CharacterHeight * 0.38f);
}

bool IsPlausibleCenter(
    const FCollisionBuildContext& Context,
    const FVector& Center,
    const FVector& DrivingBone,
    EMMDArmAntiClippingBlockerRegion Region)
{
    if (Center.ContainsNaN() || DrivingBone.ContainsNaN())
    {
        return false;
    }

    const bool bLongBodyRegion = Region == EMMDArmAntiClippingBlockerRegion::Torso ||
        Region == EMMDArmAntiClippingBlockerRegion::Leg;
    const float OffsetLimit = bLongBodyRegion
        ? FMath::Max(24.0f, Context.CharacterHeight * 0.30f)
        : FMath::Max(14.0f, Context.CharacterHeight * 0.18f);
    if (FVector::Distance(Center, DrivingBone) > OffsetLimit)
    {
        return false;
    }

    // Leg shapes lie below the torso box. Validate their local offset without
    // applying the torso-only anatomical bounds.
    if (Region == EMMDArmAntiClippingBlockerRegion::Leg)
    {
        return true;
    }

    if (Region == EMMDArmAntiClippingBlockerRegion::Torso)
    {
        return Context.TorsoBox.IsInsideOrOn(Center);
    }

    const FVector* Anchor = nullptr;
    if (Region == EMMDArmAntiClippingBlockerRegion::Head && Context.bHasHead)
    {
        Anchor = &Context.HeadLocation;
    }
    else if (Region == EMMDArmAntiClippingBlockerRegion::Neck && Context.bHasNeck)
    {
        Anchor = &Context.NeckLocation;
    }
    if (!Anchor)
    {
        return true;
    }

    const float RegionRadius = Region == EMMDArmAntiClippingBlockerRegion::Head
        ? FMath::Max(16.0f, Context.CharacterHeight * 0.17f)
        : FMath::Max(10.0f, Context.CharacterHeight * 0.11f);
    return FVector::Distance(Center, *Anchor) <= RegionRadius;
}

bool IsFinitePositive(float Value)
{
    return FMath::IsFinite(Value) && Value > KINDA_SMALL_NUMBER;
}

bool AcceptPrimitive(
    const FCollisionBuildContext& Context,
    const FTransform& LocalTM,
    const FTransform& BoneTM,
    const FVector& DrivingBone,
    EMMDArmAntiClippingBlockerRegion Region,
    float FullDimension)
{
    if (LocalTM.ContainsNaN() || BoneTM.ContainsNaN() ||
        !FMath::IsFinite(FullDimension) ||
        FullDimension <= KINDA_SMALL_NUMBER ||
        FullDimension > MaxAllowedDimension(Region, Context.CharacterHeight))
    {
        return false;
    }

    const FTransform ComponentTM = LocalTM * BoneTM;
    if (ComponentTM.ContainsNaN())
    {
        return false;
    }
    return IsPlausibleCenter(
        Context, ComponentTM.GetLocation(), DrivingBone, Region);
}

void AddBlockersFromBody(
    FAnimNode_MMDArmAntiClipping& Node,
    const FCollisionBuildContext& Context,
    const USkeletalBodySetup& BodySetup,
    EMMDArmAntiClippingBlockerRegion Region,
    int32& CandidateCount,
    int32& RejectedCount)
{
    const int32 BoneIndex = Context.Mesh.GetRefSkeleton().FindBoneIndex(BodySetup.BoneName);
    if (!Context.ReferencePose.IsValidIndex(BoneIndex))
    {
        return;
    }
    const FTransform& BoneTM = Context.ReferencePose[BoneIndex];
    if (BoneTM.ContainsNaN())
    {
        return;
    }
    const FVector DrivingBone = BoneTM.GetLocation();

    auto Commit = [&](EMMDArmAntiClippingShape Shape,
        const FTransform& LocalTM,
        const FVector& Dimensions)
    {
        FMMDArmAntiClippingPrimitive& Primitive = Node.BodyBlockers.AddDefaulted_GetRef();
        Primitive.DrivingBone.BoneName = BodySetup.BoneName;
        Primitive.Shape = Shape;
        Primitive.Region = Region;
        Primitive.LocalTransform = LocalTM;
        Primitive.Dimensions = Dimensions;
    };

    for (const FKSphereElem& Sphere : BodySetup.AggGeom.SphereElems)
    {
        ++CandidateCount;
        const FTransform LocalTM(FQuat::Identity, Sphere.Center);
        if (!IsFinitePositive(Sphere.Radius) ||
            Sphere.Center.ContainsNaN() ||
            !AcceptPrimitive(
                Context, LocalTM, BoneTM, DrivingBone, Region,
                Sphere.Radius * 2.0f))
        {
            ++RejectedCount;
            continue;
        }
        Commit(
            EMMDArmAntiClippingShape::Sphere,
            LocalTM,
            FVector(Sphere.Radius, 0.0f, 0.0f));
    }

    for (const FKSphylElem& Capsule : BodySetup.AggGeom.SphylElems)
    {
        ++CandidateCount;
        const FTransform LocalTM(Capsule.Rotation.Quaternion(), Capsule.Center);
        const float FullDimension = FMath::Max(
            Capsule.Radius * 2.0f,
            Capsule.Length + Capsule.Radius * 2.0f);
        if (!IsFinitePositive(Capsule.Radius) ||
            !FMath::IsFinite(Capsule.Length) ||
            Capsule.Length < 0.0f ||
            Capsule.Center.ContainsNaN() ||
            LocalTM.ContainsNaN() ||
            !AcceptPrimitive(
                Context, LocalTM, BoneTM, DrivingBone, Region, FullDimension))
        {
            ++RejectedCount;
            continue;
        }
        Commit(
            EMMDArmAntiClippingShape::Capsule,
            LocalTM,
            FVector(Capsule.Radius, Capsule.Length, 0.0f));
    }

    for (const FKBoxElem& Box : BodySetup.AggGeom.BoxElems)
    {
        ++CandidateCount;
        const FVector FullDimensions(Box.X, Box.Y, Box.Z);
        const FTransform LocalTM(Box.Rotation.Quaternion(), Box.Center);
        if (FullDimensions.ContainsNaN() ||
            FullDimensions.GetMin() <= KINDA_SMALL_NUMBER ||
            Box.Center.ContainsNaN() ||
            LocalTM.ContainsNaN() ||
            !AcceptPrimitive(
                Context, LocalTM, BoneTM, DrivingBone, Region,
                FullDimensions.GetMax()))
        {
            ++RejectedCount;
            continue;
        }
        Commit(
            EMMDArmAntiClippingShape::Box,
            LocalTM,
            FullDimensions * 0.5f);
    }
}

float BoneDistance(
    const FCollisionBuildContext& Context,
    FName A,
    FName B)
{
    FVector PA;
    FVector PB;
    return TryGetReferenceLocation(Context, A, PA) &&
        TryGetReferenceLocation(Context, B, PB)
        ? FVector::Distance(PA, PB)
        : 0.0f;
}

float ProbeRadiusFromPhysicsAsset(
    const UPhysicsAsset* PhysicsAsset,
    FName BoneName,
    float CharacterHeight,
    float Fallback)
{
    if (!PhysicsAsset || BoneName.IsNone())
    {
        return Fallback;
    }
    const int32 BodyIndex = PhysicsAsset->FindBodyIndex(BoneName);
    if (!PhysicsAsset->SkeletalBodySetups.IsValidIndex(BodyIndex))
    {
        return Fallback;
    }
    const USkeletalBodySetup* Body = PhysicsAsset->SkeletalBodySetups[BodyIndex];
    if (!Body)
    {
        return Fallback;
    }

    TArray<float> Candidates;
    const float MaxRadius = FMath::Max(3.5f, CharacterHeight * 0.055f);
    const float MaxOffset = FMath::Max(12.0f, CharacterHeight * 0.15f);
    for (const FKSphereElem& Sphere : Body->AggGeom.SphereElems)
    {
        if (IsFinitePositive(Sphere.Radius) &&
            Sphere.Radius <= MaxRadius &&
            !Sphere.Center.ContainsNaN() &&
            Sphere.Center.Size() <= MaxOffset)
        {
            Candidates.Add(Sphere.Radius);
        }
    }
    for (const FKSphylElem& Capsule : Body->AggGeom.SphylElems)
    {
        if (IsFinitePositive(Capsule.Radius) &&
            Capsule.Radius <= MaxRadius &&
            !Capsule.Center.ContainsNaN() &&
            Capsule.Center.Size() <= MaxOffset)
        {
            Candidates.Add(Capsule.Radius);
        }
    }
    for (const FKBoxElem& Box : Body->AggGeom.BoxElems)
    {
        const FVector FullDimensions(Box.X, Box.Y, Box.Z);
        const float Radius = FullDimensions.GetMin() * 0.5f;
        if (!FullDimensions.ContainsNaN() &&
            IsFinitePositive(Radius) &&
            Radius <= MaxRadius &&
            !Box.Center.ContainsNaN() &&
            Box.Center.Size() <= MaxOffset)
        {
            Candidates.Add(Radius);
        }
    }

    if (Candidates.IsEmpty())
    {
        return Fallback;
    }
    Candidates.Sort();
    return Candidates[Candidates.Num() / 2];
}

void ConfigureArm(
    FMMDArmAntiClippingChain& Chain,
    EMMDSide Side,
    const FCollisionBuildContext& Context,
    const UPhysicsAsset* PhysicsAsset)
{
    Chain.Shoulder.BoneName = FindSemanticBone(
        Context.ImportData, EMMDBoneSemantic::Shoulder, Side);
    Chain.UpperArm.BoneName = FindSemanticBone(
        Context.ImportData, EMMDBoneSemantic::UpperArm, Side);
    Chain.LowerArm.BoneName = FindSemanticBone(
        Context.ImportData, EMMDBoneSemantic::LowerArm, Side);
    Chain.Hand.BoneName = FindSemanticBone(
        Context.ImportData, EMMDBoneSemantic::Hand, Side);

    PopulateWeightedFollowers(Chain, Side, Context);

    const float UpperLength = BoneDistance(
        Context, Chain.UpperArm.BoneName, Chain.LowerArm.BoneName);
    const float LowerLength = BoneDistance(
        Context, Chain.LowerArm.BoneName, Chain.Hand.BoneName);
    const float UpperFallback = FMath::Clamp(
        UpperLength * 0.08f, 1.0f, Context.CharacterHeight * 0.035f);
    const float ForeFallback = FMath::Clamp(
        LowerLength * 0.07f, 0.9f, Context.CharacterHeight * 0.032f);
    const float HandFallback = FMath::Clamp(
        LowerLength * 0.14f, 1.4f, Context.CharacterHeight * 0.045f);

    Chain.UpperArmRadiusCm = ProbeRadiusFromPhysicsAsset(
        PhysicsAsset,
        Chain.UpperArm.BoneName,
        Context.CharacterHeight,
        UpperFallback);
    Chain.ForearmRadiusCm = ProbeRadiusFromPhysicsAsset(
        PhysicsAsset,
        Chain.LowerArm.BoneName,
        Context.CharacterHeight,
        ForeFallback);
    Chain.HandRadiusCm = ProbeRadiusFromPhysicsAsset(
        PhysicsAsset,
        Chain.Hand.BoneName,
        Context.CharacterHeight,
        HandFallback) * HandProbeRadiusMultiplier;
}

bool HasBlockerOnBone(
    const FAnimNode_MMDArmAntiClipping& Node,
    FName BoneName)
{
    if (BoneName.IsNone())
    {
        return false;
    }
    for (const FMMDArmAntiClippingPrimitive& Primitive : Node.BodyBlockers)
    {
        if (Primitive.DrivingBone.BoneName == BoneName)
        {
            return true;
        }
    }
    return false;
}

bool HasAnyBlockerOnBones(
    const FAnimNode_MMDArmAntiClipping& Node,
    const TArray<FName>& BoneNames)
{
    for (const FName BoneName : BoneNames)
    {
        if (HasBlockerOnBone(Node, BoneName))
        {
            return true;
        }
    }
    return false;
}

int32 RegionCount(
    const FAnimNode_MMDArmAntiClipping& Node,
    EMMDArmAntiClippingBlockerRegion Region)
{
    int32 Count = 0;
    for (const FMMDArmAntiClippingPrimitive& Primitive : Node.BodyBlockers)
    {
        if (Primitive.Region == Region)
        {
            ++Count;
        }
    }
    return Count;
}

void AddFallbackSphere(
    FAnimNode_MMDArmAntiClipping& Node,
    FName BoneName,
    EMMDArmAntiClippingBlockerRegion Region,
    float Radius)
{
    if (BoneName.IsNone() || !IsFinitePositive(Radius))
    {
        return;
    }
    FMMDArmAntiClippingPrimitive& Primitive = Node.BodyBlockers.AddDefaulted_GetRef();
    Primitive.DrivingBone.BoneName = BoneName;
    Primitive.Shape = EMMDArmAntiClippingShape::Sphere;
    Primitive.Region = Region;
    Primitive.LocalTransform = FTransform::Identity;
    Primitive.Dimensions = FVector(Radius, 0.0f, 0.0f);
}

FName FirstValidBone(FName First, FName Second, FName Third = NAME_None)
{
    if (!First.IsNone()) return First;
    if (!Second.IsNone()) return Second;
    return Third;
}

bool AddFallbackLegCapsule(
    FAnimNode_MMDArmAntiClipping& Node,
    const FCollisionBuildContext& Context,
    FName StartBone,
    FName EndBone,
    float RadiusRatio)
{
    if (HasBlockerOnBone(Node, StartBone))
    {
        return false;
    }
    FVector Start;
    FVector End;
    if (!TryGetReferenceLocation(Context, StartBone, Start) ||
        !TryGetReferenceLocation(Context, EndBone, End))
    {
        return false;
    }
    const FVector Segment = End - Start;
    const float Length = Segment.Size();
    if (!IsFinitePositive(Length))
    {
        return false;
    }
    const float Radius = FMath::Clamp(
        Length * RadiusRatio, 1.0f, Context.CharacterHeight * 0.045f);
    const int32 BoneIndex = Context.Mesh.GetRefSkeleton().FindBoneIndex(StartBone);
    const FTransform ComponentTM(
        FQuat::FindBetweenNormals(FVector::ZAxisVector, Segment / Length),
        (Start + End) * 0.5f);
    FMMDArmAntiClippingPrimitive& Primitive = Node.BodyBlockers.AddDefaulted_GetRef();
    Primitive.DrivingBone.BoneName = StartBone;
    Primitive.Shape = EMMDArmAntiClippingShape::Capsule;
    Primitive.Region = EMMDArmAntiClippingBlockerRegion::Leg;
    Primitive.LocalTransform = ComponentTM.GetRelativeTransform(Context.ReferencePose[BoneIndex]);
    Primitive.Dimensions = FVector(Radius, FMath::Max(Length - Radius * 2.0f, 0.0f), 0.0f);
    return true;
}

void PopulateCollisionConfiguration(
    FAnimNode_MMDArmAntiClipping& Node,
    USkeletalMesh& Mesh,
    const UMMDPmxImportData& ImportData,
    TArray<FString>& Warnings)
{
    Node.BodyBlockers.Reset();
    FCollisionBuildContext Context{ Mesh, ImportData };
    FinalizeCollisionContext(Context);
    UPhysicsAsset* PhysicsAsset = Mesh.GetPhysicsAsset();

    int32 CandidateCount = 0;
    int32 RejectedCount = 0;
    if (PhysicsAsset)
    {
        for (const USkeletalBodySetup* BodySetup : PhysicsAsset->SkeletalBodySetups)
        {
            if (!BodySetup)
            {
                continue;
            }
            const FMMDImportedBone* Bone = FindImportedBone(
                ImportData, BodySetup->BoneName);
            if (!Bone)
            {
                continue;
            }
            const FMMDBoneSemanticInfo& Info = Bone->SemanticMapping.Semantic;
            if (Info.Role != EMMDBoneRole::Deform ||
                !IsBlockerSemantic(Info.Semantic))
            {
                continue;
            }
            AddBlockersFromBody(
                Node,
                Context,
                *BodySetup,
                ToRegion(Info.Semantic),
                CandidateCount,
                RejectedCount);
        }
    }

    ConfigureArm(Node.LeftArm, EMMDSide::Left, Context, PhysicsAsset);
    ConfigureArm(Node.RightArm, EMMDSide::Right, Context, PhysicsAsset);

    FVector LeftShoulder;
    FVector RightShoulder;
    const bool bLeftShoulder = TryGetReferenceLocation(
        Context,
        FindSemanticBone(
            ImportData, EMMDBoneSemantic::Shoulder, EMMDSide::Left),
        LeftShoulder);
    const bool bRightShoulder = TryGetReferenceLocation(
        Context,
        FindSemanticBone(
            ImportData, EMMDBoneSemantic::Shoulder, EMMDSide::Right),
        RightShoulder);
    const float ShoulderWidth = bLeftShoulder && bRightShoulder
        ? FVector::Distance(LeftShoulder, RightShoulder)
        : Context.CharacterHeight * 0.22f;

    const FName ChestBone = FindSemanticBone(
        ImportData, EMMDBoneSemantic::Chest);
    const FName UpperChestBone = FindSemanticBone(
        ImportData, EMMDBoneSemantic::UpperChest);
    const FName SpineBone = FindSemanticBone(
        ImportData, EMMDBoneSemantic::Spine);
    const FName PelvisBone = FindSemanticBone(
        ImportData, EMMDBoneSemantic::Pelvis);
    const FName CenterBone = FindSemanticBone(
        ImportData, EMMDBoneSemantic::Center);
    const FName NeckBone = FindSemanticBone(
        ImportData, EMMDBoneSemantic::Neck);
    const FName HeadBone = FindSemanticBone(
        ImportData, EMMDBoneSemantic::Head);

    const TArray<FName> UpperTorsoBones = {
        ChestBone, UpperChestBone, SpineBone
    };
    const TArray<FName> LowerTorsoBones = {
        PelvisBone, CenterBone
    };

    bool bFallback = false;
    if (!HasAnyBlockerOnBones(Node, UpperTorsoBones))
    {
        AddFallbackSphere(
            Node,
            FirstValidBone(ChestBone, UpperChestBone, SpineBone),
            EMMDArmAntiClippingBlockerRegion::Torso,
            FMath::Max(
                ShoulderWidth * 0.34f,
                Context.CharacterHeight * 0.055f));
        bFallback = true;
    }
    if (!HasAnyBlockerOnBones(Node, LowerTorsoBones))
    {
        AddFallbackSphere(
            Node,
            FirstValidBone(PelvisBone, CenterBone),
            EMMDArmAntiClippingBlockerRegion::Torso,
            Context.CharacterHeight * 0.075f);
        bFallback = true;
    }
    if (!HasBlockerOnBone(Node, NeckBone))
    {
        AddFallbackSphere(
            Node,
            NeckBone,
            EMMDArmAntiClippingBlockerRegion::Neck,
            Context.CharacterHeight * 0.035f);
        bFallback = true;
    }
    if (!HasBlockerOnBone(Node, HeadBone))
    {
        AddFallbackSphere(
            Node,
            HeadBone,
            EMMDArmAntiClippingBlockerRegion::Head,
            Context.CharacterHeight * 0.070f);
        bFallback = true;
    }

    for (const EMMDSide Side : { EMMDSide::Left, EMMDSide::Right })
    {
        const FName UpperLeg = FindSemanticBone(ImportData, EMMDBoneSemantic::UpperLeg, Side);
        const FName LowerLeg = FindSemanticBone(ImportData, EMMDBoneSemantic::LowerLeg, Side);
        const FName Foot = FindSemanticBone(ImportData, EMMDBoneSemantic::Foot, Side);
        bFallback |= AddFallbackLegCapsule(Node, Context, UpperLeg, LowerLeg, 0.16f);
        bFallback |= AddFallbackLegCapsule(Node, Context, LowerLeg, Foot, 0.12f);
    }

    if (bFallback)
    {
        Warnings.Add(TEXT(
            "HandAntiClippingWarning.FilteredCollisionFallback: one or more anatomical regions had no plausible PhysicsAsset shape after distance/size/finite-value filtering and use skeleton fallback blockers"));
    }

    UE_LOG(
        LogMMD2Unreal,
        Display,
        TEXT("[HandAntiClipping] '%s': blockers=%d candidates=%d rejected=%d torso=%d legs=%d height=%.2fcm weighted=%d followers=L[%d/%d/%d] R[%d/%d/%d]"),
        *Mesh.GetName(),
        Node.BodyBlockers.Num(),
        CandidateCount,
        RejectedCount,
        RegionCount(Node, EMMDArmAntiClippingBlockerRegion::Torso),
        RegionCount(Node, EMMDArmAntiClippingBlockerRegion::Leg),
        Context.CharacterHeight,
        Context.WeightedBones.Num(),
        Node.LeftArm.UpperDeformFollowers.Num(),
        Node.LeftArm.LowerDeformFollowers.Num(),
        Node.LeftArm.HandDeformFollowers.Num(),
        Node.RightArm.UpperDeformFollowers.Num(),
        Node.RightArm.LowerDeformFollowers.Num(),
        Node.RightArm.HandDeformFollowers.Num());
}

UEdGraphPin* FindPosePin(
    UEdGraphNode& Node,
    EEdGraphPinDirection Direction)
{
    for (UEdGraphPin* Pin : Node.Pins)
    {
        if (Pin &&
            Pin->Direction == Direction &&
            UAnimationGraphSchema::IsPosePin(Pin->PinType))
        {
            return Pin;
        }
    }
    return nullptr;
}

UEdGraph* FindAnimGraph(UAnimBlueprint& Blueprint)
{
    TArray<UEdGraph*> Graphs;
    Blueprint.GetAllGraphs(Graphs);
    for (UEdGraph* Graph : Graphs)
    {
        if (Graph && Graph->GetFName() == TEXT("AnimGraph"))
        {
            return Graph;
        }
    }
    return nullptr;
}

UAnimBlueprint* FindPostProcessBlueprint(USkeletalMesh& Mesh)
{
    UClass* PostClass = Mesh.GetPostProcessAnimBlueprint().Get();
    return PostClass
        ? Cast<UAnimBlueprint>(PostClass->ClassGeneratedBy)
        : nullptr;
}

UMMDArmAntiClippingAnimGraphNode* FindAntiNode(UEdGraph& Graph)
{
    for (UEdGraphNode* Node : Graph.Nodes)
    {
        if (UMMDArmAntiClippingAnimGraphNode* Anti =
            Cast<UMMDArmAntiClippingAnimGraphNode>(Node))
        {
            return Anti;
        }
    }
    return nullptr;
}

UEdGraphNode* FindDownstreamNode(UEdGraph& Graph)
{
    TArray<UAnimGraphNode_KawaiiPhysics*> KawaiiNodes;
    for (UEdGraphNode* Node : Graph.Nodes)
    {
        UAnimGraphNode_KawaiiPhysics* Kawaii =
            Cast<UAnimGraphNode_KawaiiPhysics>(Node);
        if (Kawaii && Kawaii->NodeComment.StartsWith(
            GeneratedKawaiiNodeCommentPrefix,
            ESearchCase::CaseSensitive))
        {
            KawaiiNodes.Add(Kawaii);
        }
    }

    KawaiiNodes.Sort([](
        const UAnimGraphNode_KawaiiPhysics& A,
        const UAnimGraphNode_KawaiiPhysics& B)
    {
        if (A.NodePosX != B.NodePosX)
        {
            return A.NodePosX < B.NodePosX;
        }
        return A.NodePosY < B.NodePosY;
    });
    if (!KawaiiNodes.IsEmpty())
    {
        return KawaiiNodes[0];
    }

    // Native SDEF corrective curves must observe the final corrected pose.
    // When no Kawaii chain exists, insert Arm Constraint Correction before
    // the generated SDEF driver rather than between SDEF and the root.
    for (UEdGraphNode* Node : Graph.Nodes)
    {
        if (UMMDSdefCorrectiveAnimGraphNode* Sdef =
            Cast<UMMDSdefCorrectiveAnimGraphNode>(Node))
        {
            return Sdef;
        }
    }

    for (UEdGraphNode* Node : Graph.Nodes)
    {
        if (UAnimGraphNode_Root* Root = Cast<UAnimGraphNode_Root>(Node))
        {
            return Root;
        }
    }
    return nullptr;
}

bool InsertAntiNode(
    UAnimBlueprint& Blueprint,
    UEdGraph& Graph,
    UMMDArmAntiClippingAnimGraphNode& Anti,
    TArray<FString>& Warnings)
{
    UEdGraphNode* Downstream = FindDownstreamNode(Graph);
    if (!Downstream)
    {
        Warnings.Add(TEXT("HandAntiClippingWarning.GraphRootUnavailable"));
        return false;
    }

    UEdGraphPin* DownInput = FindPosePin(*Downstream, EGPD_Input);
    UEdGraphPin* AntiInput = FindPosePin(Anti, EGPD_Input);
    UEdGraphPin* AntiOutput = FindPosePin(Anti, EGPD_Output);
    const UEdGraphSchema* Schema = Graph.GetSchema();
    if (!DownInput || !AntiInput || !AntiOutput || !Schema)
    {
        Warnings.Add(TEXT("HandAntiClippingWarning.GraphPosePinsUnavailable"));
        return false;
    }

    if (DownInput->LinkedTo.Contains(AntiOutput))
    {
        return !AntiInput->LinkedTo.IsEmpty();
    }

    UEdGraphPin* Upstream = DownInput->LinkedTo.IsEmpty()
        ? nullptr
        : DownInput->LinkedTo[0];
    if (!Upstream)
    {
        Warnings.Add(TEXT("HandAntiClippingWarning.GraphUpstreamPoseUnavailable"));
        return false;
    }

    DownInput->BreakAllPinLinks();
    AntiInput->BreakAllPinLinks();
    AntiOutput->BreakAllPinLinks();
    if (!Schema->TryCreateConnection(Upstream, AntiInput) ||
        !Schema->TryCreateConnection(AntiOutput, DownInput))
    {
        Warnings.Add(TEXT("HandAntiClippingWarning.GraphConnectionFailed"));
        return false;
    }

    Anti.NodePosX = Downstream->NodePosX - 260;
    Anti.NodePosY = Downstream->NodePosY - 80;
    FBlueprintEditorUtils::MarkBlueprintAsStructurallyModified(&Blueprint);
    return true;
}

void PersistEnabledState(
    USkeletalMesh& Mesh,
    bool bEnabled)
{
    UMMDPmxImportData* ImportData =
        Cast<UMMDPmxImportData>(Mesh.GetAssetImportData());
    if (!ImportData || ImportData->bEnableArmAntiClipping == bEnabled)
    {
        return;
    }
    ImportData->Modify();
    ImportData->bEnableArmAntiClipping = bEnabled;
    ImportData->MarkPackageDirty();
    Mesh.MarkPackageDirty();
}

void OnAssetPreImport(
    UFactory* Factory,
    UClass*,
    UObject* InParent,
    const FName& Name,
    const TCHAR*)
{
    if (!Cast<UMMDPmxFactory>(Factory))
    {
        return;
    }

    bool bOverwritePhysics = true;
    bool bOverwritePost = true;
    if (!UMMDPmxFactory::GetActiveReimportAssetSelection(
        bOverwritePhysics, bOverwritePost))
    {
        return;
    }

    FImportRunState State;
    State.bAllowGraphMutation = bOverwritePost;
    if (GPendingUiState.bValid && GPendingUiState.bForReimport)
    {
        State.bEnabled = GPendingUiState.bEnabled;
        State.bAllowGraphMutation = GPendingUiState.bAllowGraphMutation;
        GPendingUiState = FPendingUiState();
    }
    else if (InParent)
    {
        if (USkeletalMesh* Existing =
            FindObject<USkeletalMesh>(InParent, *Name.ToString()))
        {
            if (const UMMDPmxImportData* Data =
                Cast<UMMDPmxImportData>(Existing->GetAssetImportData()))
            {
                State.bEnabled = Data->bEnableArmAntiClipping;
            }
        }
    }

    GReimportRunStates.Add(TWeakObjectPtr<UFactory>(Factory), State);
}

void OnAssetPostImport(
    UFactory* Factory,
    UObject* CreatedObject)
{
    UMMDPmxFactory* PmxFactory = Cast<UMMDPmxFactory>(Factory);
    if (!PmxFactory)
    {
        return;
    }

    const TWeakObjectPtr<UFactory> FactoryKey(Factory);
    FImportRunState State;
    if (FImportRunState* Stored = GReimportRunStates.Find(FactoryKey))
    {
        State = *Stored;
        GReimportRunStates.Remove(FactoryKey);
    }
    else
    {
        State.bEnabled = PmxFactory->GetArmAntiClippingImportOption();
        State.bAllowGraphMutation = true;
        if (GPendingUiState.bValid && !GPendingUiState.bForReimport)
        {
            GPendingUiState = FPendingUiState();
        }
    }

    USkeletalMesh* Mesh = Cast<USkeletalMesh>(CreatedObject);
    if (!Mesh || !Cast<UMMDPmxImportData>(Mesh->GetAssetImportData()))
    {
        return;
    }

    TArray<FString> Warnings;
    FMMDArmAntiClippingBuilder::Apply(
        *Mesh,
        State.bEnabled,
        State.bAllowGraphMutation,
        Warnings);
    for (const FString& Warning : Warnings)
    {
        UE_LOG(LogMMD2Unreal, Warning, TEXT("%s"), *Warning);
    }
}

#if WITH_DEV_AUTOMATION_TESTS
IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FMMDArmAntiClippingFilterPolicyTest,
    "MMD2Unreal.AntiClipping.CollisionFilterPolicy",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FMMDArmAntiClippingFilterPolicyTest::RunTest(const FString&)
{
    constexpr float Height = 160.0f;
    TestTrue(
        TEXT("70cm torso collider is rejected as anomalously large"),
        70.0f > MaxAllowedDimension(
            EMMDArmAntiClippingBlockerRegion::Torso, Height));
    TestTrue(
        TEXT("24cm head collider remains plausible"),
        24.0f < MaxAllowedDimension(
            EMMDArmAntiClippingBlockerRegion::Head, Height));

    FAnimNode_MMDArmAntiClipping CoverageNode;
    FMMDArmAntiClippingPrimitive& Pelvis =
        CoverageNode.BodyBlockers.AddDefaulted_GetRef();
    Pelvis.DrivingBone.BoneName = TEXT("Pelvis");
    Pelvis.Region = EMMDArmAntiClippingBlockerRegion::Torso;
    TestTrue(
        TEXT("Existing lower-torso blocker is detected"),
        HasBlockerOnBone(CoverageNode, TEXT("Pelvis")));
    TestFalse(
        TEXT("Lower-torso blocker does not masquerade as upper-torso coverage"),
        HasBlockerOnBone(CoverageNode, TEXT("Chest")));
    return true;
}
#endif
}

void FMMDArmAntiClippingBuilder::Startup()
{
    if (!GEditor)
    {
        return;
    }
    UImportSubsystem* Subsystem =
        GEditor->GetEditorSubsystem<UImportSubsystem>();
    if (!Subsystem)
    {
        return;
    }
    if (!GPreImportHandle.IsValid())
    {
        GPreImportHandle =
            Subsystem->OnAssetPreImport.AddStatic(&OnAssetPreImport);
    }
    if (!GPostImportHandle.IsValid())
    {
        GPostImportHandle =
            Subsystem->OnAssetPostImport.AddStatic(&OnAssetPostImport);
    }
}

void FMMDArmAntiClippingBuilder::Shutdown()
{
    if (GEditor)
    {
        if (UImportSubsystem* Subsystem =
            GEditor->GetEditorSubsystem<UImportSubsystem>())
        {
            if (GPreImportHandle.IsValid())
            {
                Subsystem->OnAssetPreImport.Remove(GPreImportHandle);
            }
            if (GPostImportHandle.IsValid())
            {
                Subsystem->OnAssetPostImport.Remove(GPostImportHandle);
            }
        }
    }
    GPreImportHandle.Reset();
    GPostImportHandle.Reset();
    GReimportRunStates.Reset();
    GPendingUiState = FPendingUiState();
}

void FMMDArmAntiClippingBuilder::SetPendingImportEnabled(bool bEnabled)
{
    GPendingUiState.bValid = true;
    GPendingUiState.bForReimport = false;
    GPendingUiState.bEnabled = bEnabled;
    GPendingUiState.bAllowGraphMutation = true;
}

void FMMDArmAntiClippingBuilder::SetPendingReimportOptions(
    bool bEnabled,
    bool bAllowGraphMutation)
{
    GPendingUiState.bValid = true;
    GPendingUiState.bForReimport = true;
    GPendingUiState.bEnabled = bEnabled;
    GPendingUiState.bAllowGraphMutation = bAllowGraphMutation;
}

bool FMMDArmAntiClippingBuilder::Apply(
    USkeletalMesh& Mesh,
    bool bEnabled,
    bool bAllowGraphMutation,
    TArray<FString>& Warnings)
{
    if (!bAllowGraphMutation)
    {
        // An unchecked Post Process AnimBP reimport option is a strict asset
        // boundary. Do not even inspect or compile the preserved Blueprint and
        // do not persist the disabled UI's default value back into core import
        // data. The preserved post-process asset remains the source of truth.
        return true;
    }

    UAnimBlueprint* Blueprint = FindPostProcessBlueprint(Mesh);
    if (!Blueprint)
    {
        PersistEnabledState(Mesh, bEnabled);
        Warnings.Add(TEXT(
            "HandAntiClippingWarning.PostProcessBlueprintUnavailable"));
        return false;
    }

    UEdGraph* AnimGraph = FindAnimGraph(*Blueprint);
    if (!AnimGraph)
    {
        PersistEnabledState(Mesh, bEnabled);
        Warnings.Add(TEXT("HandAntiClippingWarning.AnimGraphUnavailable"));
        return false;
    }

    UMMDArmAntiClippingAnimGraphNode* AntiNode = FindAntiNode(*AnimGraph);
    if (!AntiNode && !bAllowGraphMutation)
    {
        PersistEnabledState(Mesh, bEnabled);
        if (bEnabled)
        {
            Warnings.Add(TEXT(
                "HandAntiClippingWarning.PreservedPostProcessHasNoNode: enable Post Process AnimBP overwrite once to create the Hand Anti-Clipping node"));
        }
        return !bEnabled;
    }

    bool bCreated = false;
    if (!AntiNode)
    {
        FGraphNodeCreator<UMMDArmAntiClippingAnimGraphNode> Creator(*AnimGraph);
        AntiNode = Creator.CreateNode();
        Creator.Finalize();
        bCreated = AntiNode != nullptr;
    }
    if (!AntiNode)
    {
        PersistEnabledState(Mesh, bEnabled);
        Warnings.Add(TEXT("HandAntiClippingWarning.NodeCreationFailed"));
        return false;
    }

    const float DesiredAlpha = bEnabled ? 1.0f : 0.0f;
    const bool bAlphaChanged =
        !FMath::IsNearlyEqual(AntiNode->Node.Alpha, DesiredAlpha);

    if (!bAllowGraphMutation && !bAlphaChanged)
    {
        PersistEnabledState(Mesh, bEnabled);
        return true;
    }

    AntiNode->Modify();
    AntiNode->Node.Alpha = DesiredAlpha;
    if (bAlphaChanged)
    {
        FBlueprintEditorUtils::MarkBlueprintAsModified(Blueprint);
    }

    if (bAllowGraphMutation)
    {
        const UMMDPmxImportData* Data =
            Cast<UMMDPmxImportData>(Mesh.GetAssetImportData());
        if (!Data)
        {
            Warnings.Add(TEXT("HandAntiClippingWarning.ImportDataUnavailable"));
            return false;
        }

        PopulateCollisionConfiguration(
            AntiNode->Node,
            Mesh,
            *Data,
            Warnings);
        AntiNode->ReconstructNode();
        if (!InsertAntiNode(
            *Blueprint,
            *AnimGraph,
            *AntiNode,
            Warnings))
        {
            if (bCreated)
            {
                FBlueprintEditorUtils::RemoveNode(Blueprint, AntiNode, true);
            }
            PersistEnabledState(Mesh, bEnabled);
            return false;
        }
    }

    FKismetEditorUtilities::CompileBlueprint(Blueprint);
    Blueprint->MarkPackageDirty();
    PersistEnabledState(Mesh, bEnabled);

    UAnimBlueprintGeneratedClass* GeneratedClass =
        Cast<UAnimBlueprintGeneratedClass>(Blueprint->GeneratedClass);
    if (!GeneratedClass || Blueprint->Status == BS_Error)
    {
        Warnings.Add(TEXT(
            "HandAntiClippingWarning.BlueprintCompileFailed"));
        return false;
    }

    if (Mesh.GetPostProcessAnimBlueprint().Get() != GeneratedClass)
    {
        Mesh.SetPostProcessAnimBlueprint(GeneratedClass);
        Mesh.MarkPackageDirty();
    }
    return true;
}
