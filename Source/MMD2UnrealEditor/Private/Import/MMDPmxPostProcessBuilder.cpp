#include "Import/MMDPmxPostProcessBuilder.h"

#include "Animation/AnimBlueprint.h"
#include "Animation/Skeleton.h"
#include "Animation/AnimBlueprintGeneratedClass.h"
#include "Animation/AnimInstance.h"
#include "Animation/AnimNode_LinkedInputPose.h"
#include "AnimationGraphSchema.h"
#include "AnimGraphNode_LinkedInputPose.h"
#include "AnimGraphNode_Root.h"
#include "AnimGraphNode_LocalToComponentSpace.h"
#include "AnimGraphNode_ComponentToLocalSpace.h"
#include "Import/MMDKawaiiNodeView.h"
#include "EdGraphNode_Comment.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "EdGraph/EdGraph.h"
#include "EdGraph/EdGraphNode.h"
#include "EdGraph/EdGraphPin.h"
#include "EdGraphUtilities.h"
#include "Engine/SkeletalMesh.h"
#include "Factories/AnimBlueprintFactory.h"
#include "Import/MMDPmxFactory.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "Math/MMDCoordinateConverter.h"
#include "Animation/MMDPmxAnimGraphNodes.h"
#include "PMX/MMDPmxTypes.h"
#include "Evaluation/MMDNormalizedSkeleton.h"
#include "MMD2UnrealCoreModule.h"
#include "PhysicsEngine/AggregateGeom.h"
#include "PhysicsEngine/BodySetup.h"
#include "PhysicsEngine/PhysicsAsset.h"
#include "PhysicsEngine/SkeletalBodySetup.h"
#include "PhysicsEngine/PhysicsConstraintTemplate.h"
#include "ObjectTools.h"
#include "UObject/Package.h"
#if WITH_DEV_AUTOMATION_TESTS
#include "Misc/AutomationTest.h"
#endif

namespace
{
using namespace MMD;

static FQuat ConvertEuler(const FMMDCoordinateConverter& Converter, const FVector3f& Euler)
{
    // PMX rigid/joint rotations are authored as XYZ Euler channels.  Build
    // the PMX quaternion in that order, then apply the shared PMX -> UE basis
    // conversion.  The old Z*X*Y composition silently changed the local frame
    // of every rigid body and constraint (most visible on capsules and long
    // hair chains).
    const FQuat X(FVector::XAxisVector, Euler.X);
    const FQuat Y(FVector::YAxisVector, Euler.Y);
    const FQuat Z(FVector::ZAxisVector, Euler.Z);
    const FQuat Mmd = (X * Y * Z).GetNormalized();
    return Converter.ToUnrealRotation(FQuat4f(Mmd.X, Mmd.Y, Mmd.Z, Mmd.W));
}

static FName NormalizedBoneName(const FMMDNormalizedSkeleton& Skeleton, int32 Index)
{
    return Skeleton.Bones.IsValidIndex(Index) ? Skeleton.Bones[Index].AssetName : NAME_None;
}

static bool IsUsableKawaiiCollider(const FMMDPmxRigidBody& Body,
    const FMMDNormalizedSkeleton& Skeleton)
{
    if (Body.PhysicsMode != 0 ||
        !Skeleton.SourceToNormalized.IsValidIndex(Body.BoneIndex) ||
        !Skeleton.Bones.IsValidIndex(Skeleton.SourceToNormalized[Body.BoneIndex]) ||
        NormalizedBoneName(Skeleton, Skeleton.SourceToNormalized[Body.BoneIndex]) == NAME_None)
    {
        return false;
    }
    switch (Body.Shape)
    {
    case EPmxRigidBodyShape::Sphere:
        return FMath::Abs(Body.Size.X) > KINDA_SMALL_NUMBER;
    case EPmxRigidBodyShape::Capsule:
        return FMath::Abs(Body.Size.X) > KINDA_SMALL_NUMBER &&
            FMath::Abs(Body.Size.Y) > KINDA_SMALL_NUMBER;
    case EPmxRigidBodyShape::Box:
        return Body.Size.GetAbs().GetMax() > KINDA_SMALL_NUMBER;
    default:
        return false;
    }
}

static void PopulateConstraintNode(UMMDPmxConstraintAnimGraphNode& GraphNode,
    const FMMDNormalizedSkeleton& Skeleton)
{
    if (UAnimBlueprint* Blueprint = Cast<UAnimBlueprint>(GraphNode.GetBlueprint()))
        if (Blueprint->TargetSkeleton)
            GraphNode.Node.Expressions = Cast<UMMDPmxExpressionData>(Blueprint->TargetSkeleton->GetAssetUserDataOfClass(UMMDPmxExpressionData::StaticClass()));
    GraphNode.Node.IKChains.Reset();
    GraphNode.Node.Grants.Reset();
    GraphNode.Node.PreserveComponentSpaceBones.Reset();
    for (int32 BoneIndex = 0; BoneIndex < Skeleton.Bones.Num(); ++BoneIndex)
    {
        const FMMDNormalizedBone& Bone = Skeleton.Bones[BoneIndex];
        if (EnumHasAnyFlags(Bone.Flags, EPmxBoneFlags::IK) &&
            Skeleton.Bones.IsValidIndex(Bone.IkTargetIndex) && !Bone.IkLinks.IsEmpty())
        {
            FMMDPmxIKChain Chain;
            Chain.BoneClass = Bone.TransformLayer;
            Chain.BoneIndex = BoneIndex;
            Chain.IkBone.BoneName = Bone.AssetName;
            Chain.TargetBone.BoneName = NormalizedBoneName(Skeleton, Bone.IkTargetIndex);
            Chain.LoopCount = FMath::Clamp(Bone.IkLoopCount, 0, 256);
            Chain.UnitAngleDeg = FMath::RadiansToDegrees(Bone.IkAngleLimit);
            for (const FMMDNormalizedIkLink& SourceLink : Bone.IkLinks)
            {
                if (!Skeleton.Bones.IsValidIndex(SourceLink.BoneIndex)) continue;
                FMMDPmxIKLink Link;
                Link.LinkBone.BoneName = NormalizedBoneName(Skeleton, SourceLink.BoneIndex);
                Link.bEnableLimitX = SourceLink.bHasLimit &&
                    (!FMath::IsNearlyZero(SourceLink.LimitMin.X) || !FMath::IsNearlyZero(SourceLink.LimitMax.X));
                Link.bEnableLimitY = SourceLink.bHasLimit &&
                    (!FMath::IsNearlyZero(SourceLink.LimitMin.Y) || !FMath::IsNearlyZero(SourceLink.LimitMax.Y));
                Link.bEnableLimitZ = SourceLink.bHasLimit &&
                    (!FMath::IsNearlyZero(SourceLink.LimitMin.Z) || !FMath::IsNearlyZero(SourceLink.LimitMax.Z));
                Link.MinLimitDeg = FVector(
                    FMath::RadiansToDegrees(SourceLink.LimitMin.X),
                    FMath::RadiansToDegrees(SourceLink.LimitMin.Y),
                    FMath::RadiansToDegrees(SourceLink.LimitMin.Z));
                Link.MaxLimitDeg = FVector(
                    FMath::RadiansToDegrees(SourceLink.LimitMax.X),
                    FMath::RadiansToDegrees(SourceLink.LimitMax.Y),
                    FMath::RadiansToDegrees(SourceLink.LimitMax.Z));
                Chain.Links.Add(MoveTemp(Link));
            }
            if (!Chain.Links.IsEmpty()) GraphNode.Node.IKChains.Add(MoveTemp(Chain));
        }

        const bool bRotation = EnumHasAnyFlags(Bone.Flags, EPmxBoneFlags::AppendRotation);
        const bool bTranslation = EnumHasAnyFlags(Bone.Flags, EPmxBoneFlags::AppendTranslation);
        if ((bRotation || bTranslation) && Skeleton.Bones.IsValidIndex(Bone.AppendParentIndex))
        {
            FMMDPmxGrantEntry Grant;
            Grant.BoneClass = Bone.TransformLayer;
            Grant.BoneIndex = BoneIndex;
            Grant.BoneName.BoneName = Bone.AssetName;
            Grant.GrantBoneName.BoneName = NormalizedBoneName(Skeleton, Bone.AppendParentIndex);
            Grant.GrantWeight = Bone.AppendRatio;
            Grant.bGrantRotation = bRotation;
            Grant.bGrantTranslation = bTranslation;
            Grant.bLocal = EnumHasAnyFlags(Bone.Flags, EPmxBoneFlags::AppendLocal);
            GraphNode.Node.Grants.Add(MoveTemp(Grant));
        }
    }
    for (const EMMDSide Side : {EMMDSide::Left, EMMDSide::Right})
    {
        const int32 ShoulderIndex = Skeleton.FindBySemantic(
            EMMDBoneSemantic::Shoulder, Side, EMMDBoneRole::Deform);
        TArray<int32> ArmHierarchy;
        if (Skeleton.Bones.IsValidIndex(ShoulderIndex))
        {
            // Preserve the complete shoulder subtree, not only the direct
            // shoulder-to-hand path. Semi-standard PMX models commonly hang
            // twist endpoints, sleeve helpers and wrist IK helpers off that
            // path. Applying the arm Grant to those side branches a second
            // time can move weighted vertices tens of centimetres even while
            // the anatomical arm bones themselves remain in place.
            for (int32 CandidateIndex = 0; CandidateIndex < Skeleton.Bones.Num(); ++CandidateIndex)
            {
                for (int32 BoneIndex = CandidateIndex; Skeleton.Bones.IsValidIndex(BoneIndex);
                    BoneIndex = Skeleton.Bones[BoneIndex].ParentIndex)
                {
                    if (BoneIndex == ShoulderIndex)
                    {
                        ArmHierarchy.Add(CandidateIndex);
                        break;
                    }
                }
            }
        }
        else
        {
            for (const EMMDBoneSemantic Semantic : {
                EMMDBoneSemantic::Shoulder,
                EMMDBoneSemantic::UpperArm,
                EMMDBoneSemantic::LowerArm,
                EMMDBoneSemantic::Hand})
            {
                const int32 BoneIndex = Skeleton.FindBySemantic(
                    Semantic, Side, EMMDBoneRole::Deform);
                if (Skeleton.Bones.IsValidIndex(BoneIndex))
                {
                    ArmHierarchy.AddUnique(BoneIndex);
                }
            }
        }
        for (const int32 BoneIndex : ArmHierarchy)
        {
            FBoneReference Bone;
            Bone.BoneName = Skeleton.Bones[BoneIndex].AssetName;
            GraphNode.Node.PreserveComponentSpaceBones.Add(MoveTemp(Bone));
        }
    }
    GraphNode.Node.IKAlpha.Init(1.0f, GraphNode.Node.IKChains.Num());
    GraphNode.ReconstructNode();
}

struct FMMDKawaiiChain
{
    TArray<FName> RootBones;
    FName SimulationBaseBone;
    TArray<int32> BoneIndices;
    TArray<int32> BodyIndices;
    TArray<int32> EffectiveColliderIndices;
    TArray<FIntPoint> SkirtConstraintPairs;
    bool bUsesMode2 = false;
    bool bForceUnlimitedAngle = false;
    float Radius = 3.0f;
    float Stiffness = 0.05f;
    float LimitAngleDegrees = 0.0f;
};

static bool IsHairKawaiiBone(const FMMDNormalizedBone& Bone)
{
    const auto ContainsHairToken = [](const FString& Name)
    {
        return Name.Contains(TEXT("hair"), ESearchCase::IgnoreCase) ||
            Name.Contains(TEXT("髪"), ESearchCase::CaseSensitive);
    };
    return ContainsHairToken(Bone.SourceNameJP) ||
        ContainsHairToken(Bone.SourceNameEN) ||
        ContainsHairToken(Bone.AssetName.ToString());
}

static float MapKawaiiSpring(float SourceSpringStrength)
{
    const float AbsoluteStrength = FMath::Abs(SourceSpringStrength);
    return AbsoluteStrength / (1.0f + AbsoluteStrength);
}

static bool HasValidRelatedBone(const FMMDPmxRigidBody& Body,
    const FMMDNormalizedSkeleton& Skeleton)
{
    if (!Skeleton.SourceToNormalized.IsValidIndex(Body.BoneIndex)) return false;
    return Skeleton.Bones.IsValidIndex(Skeleton.SourceToNormalized[Body.BoneIndex]);
}

static bool KawaiiPairCollides(const FMMDPmxRigidBody& A, const FMMDPmxRigidBody& B)
{
    // PMX masks are 16-bit "non-collision" group masks.  Both sides must
    // allow the pair; using a widened bit mask avoids sign/shift surprises
    // for group 15 while retaining the source PMX semantics exactly.
    const uint16 GroupA = static_cast<uint16>(1u << FMath::Clamp<int32>(A.CollisionGroup, 0, 15));
    const uint16 GroupB = static_cast<uint16>(1u << FMath::Clamp<int32>(B.CollisionGroup, 0, 15));
    return (A.NoCollisionMask & GroupB) == 0 && (B.NoCollisionMask & GroupA) == 0;
}

static FString KawaiiChainSortKey(const FMMDKawaiiChain& Chain)
{
    FString Key = Chain.SimulationBaseBone.ToString() + TEXT("@");
    for (const FName& RootBone : Chain.RootBones)
    {
        Key += RootBone.ToString();
        Key += TEXT("|");
    }
    Key += TEXT("#");
    for (const int32 BodyIndex : Chain.BodyIndices)
    {
        Key += FString::FromInt(BodyIndex);
        Key += TEXT(",");
    }
    Key += TEXT("#");
    for (const int32 ColliderIndex : Chain.EffectiveColliderIndices)
    {
        Key += FString::FromInt(ColliderIndex);
        Key += TEXT(",");
    }
    Key += Chain.bUsesMode2 ? TEXT("#M2") : TEXT("#M1");
    return Key;
}

static void FinalizeKawaiiChainProfile(FMMDKawaiiChain& Chain,
    const FMMDPmxModel& Model, const FMMDCoordinateConverter& Converter,
    const TArray<int32>& StaticBodyIndices)
{
    Chain.BodyIndices.Sort();
    TSet<int32> ChainBodySet;
    TSet<int32> EffectiveColliderSet;
    float SpringStrength = 0.0f;
    const double Scale = Converter.GetSettings().CentimetersPerMmdUnit;

    for (const int32 BodyIndex : Chain.BodyIndices)
    {
        if (!Model.RigidBodies.IsValidIndex(BodyIndex)) continue;
        const FMMDPmxRigidBody& Body = Model.RigidBodies[BodyIndex];
        ChainBodySet.Add(BodyIndex);
        Chain.bUsesMode2 |= Body.PhysicsMode == 2;
        const float BodyRadius = Body.Shape == EPmxRigidBodyShape::Sphere ||
            Body.Shape == EPmxRigidBodyShape::Capsule
            ? static_cast<float>(FMath::Abs(Body.Size.X) * Scale)
            : static_cast<float>(Body.Size.GetAbs().GetMax() * Scale);
        Chain.Radius = FMath::Max(Chain.Radius, BodyRadius);

        // A Kawaii node owns one collision-limit set for the entire connected
        // component.  Use the exact union of PMX-allowed static colliders so a
        // body-level mask difference never creates a second node for the same
        // root.  Kawaii cannot express a per-simulated-bone collision mask.
        for (const int32 StaticBodyIndex : StaticBodyIndices)
        {
            if (Model.RigidBodies.IsValidIndex(StaticBodyIndex) &&
                KawaiiPairCollides(Body, Model.RigidBodies[StaticBodyIndex]))
            {
                EffectiveColliderSet.Add(StaticBodyIndex);
            }
        }
    }

    Chain.EffectiveColliderIndices = EffectiveColliderSet.Array();
    Chain.EffectiveColliderIndices.Sort();
    for (const FMMDPmxJoint& Joint : Model.Joints)
    {
        if (!ChainBodySet.Contains(Joint.RigidBodyA) ||
            !ChainBodySet.Contains(Joint.RigidBodyB)) continue;
        const float RotationLimit = FMath::Max3(
            FMath::Max(FMath::Abs(Joint.RotationMin.X), FMath::Abs(Joint.RotationMax.X)),
            FMath::Max(FMath::Abs(Joint.RotationMin.Y), FMath::Abs(Joint.RotationMax.Y)),
            FMath::Max(FMath::Abs(Joint.RotationMin.Z), FMath::Abs(Joint.RotationMax.Z)));
        Chain.LimitAngleDegrees = FMath::Max(Chain.LimitAngleDegrees,
            FMath::RadiansToDegrees(RotationLimit));
        const float JointSpring = FMath::Max3(
            FMath::Max(FMath::Abs(Joint.SpringRotation.X), FMath::Abs(Joint.SpringTranslation.X)),
            FMath::Max(FMath::Abs(Joint.SpringRotation.Y), FMath::Abs(Joint.SpringTranslation.Y)),
            FMath::Max(FMath::Abs(Joint.SpringRotation.Z), FMath::Abs(Joint.SpringTranslation.Z)));
        SpringStrength = FMath::Max(SpringStrength, MapKawaiiSpring(JointSpring));
    }
    constexpr float Mode2PoseRetentionBias = 0.15f;
    const float BaseStiffness = Chain.bUsesMode2 ? Mode2PoseRetentionBias : 0.0f;
    Chain.Stiffness = FMath::Clamp(
        0.05f + BaseStiffness + 0.15f * SpringStrength, 0.0f, 1.0f);
}

static bool HaveEquivalentKawaiiProfiles(const FMMDKawaiiChain& A,
    const FMMDKawaiiChain& B)
{
    // Additional roots share one simulation-space transform.  Only merge
    // independent PMX components when they have the same kinematic parent;
    // grouping roots attached to the head, chest and arms under one node made
    // their particles inherit the wrong animated frame during retargeting.
    return A.SimulationBaseBone == B.SimulationBaseBone &&
        A.EffectiveColliderIndices == B.EffectiveColliderIndices &&
        A.bUsesMode2 == B.bUsesMode2 &&
        A.bForceUnlimitedAngle == B.bForceUnlimitedAngle &&
        A.Radius == B.Radius &&
        A.Stiffness == B.Stiffness &&
        A.LimitAngleDegrees == B.LimitAngleDegrees;
}

static void MergeKawaiiChain(FMMDKawaiiChain& Into, const FMMDKawaiiChain& From)
{
    for (const FName Root : From.RootBones) Into.RootBones.AddUnique(Root);
    for (const int32 Bone : From.BoneIndices) Into.BoneIndices.AddUnique(Bone);
    for (const int32 Body : From.BodyIndices) Into.BodyIndices.AddUnique(Body);
    Into.SkirtConstraintPairs.Append(From.SkirtConstraintPairs);
    Into.bForceUnlimitedAngle |= From.bForceUnlimitedAngle;
}

// Only infer missing links for explicitly named skirts. PMX joints remain the
// authoritative topology for unnamed cloth and for open/irregular panels.
static int32 GetSkirtCollisionGroup(const FMMDKawaiiChain& Chain,
    const FMMDPmxModel& Model, const FMMDNormalizedSkeleton& Skeleton)
{
    bool bSkirt = false;
    for (const int32 BoneIndex : Chain.BoneIndices)
    {
        const FMMDNormalizedBone& Bone = Skeleton.Bones[BoneIndex];
        const FString Names = Bone.SourceNameJP + TEXT(" ") + Bone.SourceNameEN +
            TEXT(" ") + Bone.AssetName.ToString();
        bSkirt |= Names.Contains(TEXT("skirt")) || Names.Contains(TEXT("スカート")) ||
            Names.Contains(TEXT("ｽｶｰﾄ")) || Names.Contains(TEXT("裙"));
    }
    if (!bSkirt || Chain.BodyIndices.IsEmpty()) return INDEX_NONE;
    const int32 Group = Model.RigidBodies[Chain.BodyIndices[0]].CollisionGroup;
    for (const int32 BodyIndex : Chain.BodyIndices)
    {
        if (Model.RigidBodies[BodyIndex].CollisionGroup != Group) return INDEX_NONE;
    }
    return Group;
}

static bool BuildSkirtRing(const TArray<int32>& Roots,
    const TMap<int32, FMMDKawaiiChain>& Components,
    const FMMDNormalizedSkeleton& Skeleton, TArray<FIntPoint>& OutPairs)
{
    if (Roots.Num() < 3) return false;
    struct FPanel
    {
        TArray<int32> Bones;
        float Angle = 0.0f;
    };
    TArray<FPanel> Panels;
    const int32 Parent = Skeleton.Bones[Roots[0]].ParentIndex;
    if (!Skeleton.Bones.IsValidIndex(Parent)) return false;
    const FVector3f Center = Skeleton.Bones[Parent].SourcePosition;
    for (const int32 Root : Roots)
    {
        const FMMDKawaiiChain& Component = Components.FindChecked(Root);
        FPanel& Panel = Panels.AddDefaulted_GetRef();
        int32 Bone = Root;
        // A branching or disconnected panel has no unambiguous layer pairing.
        while (Bone != INDEX_NONE)
        {
            if (Panel.Bones.Contains(Bone)) return false;
            Panel.Bones.Add(Bone);
            int32 Child = INDEX_NONE;
            for (const int32 Candidate : Component.BoneIndices)
            {
                if (Skeleton.Bones[Candidate].ParentIndex != Bone) continue;
                if (Child != INDEX_NONE) return false;
                Child = Candidate;
            }
            Bone = Child;
        }
        if (Panel.Bones.Num() < 2 || Panel.Bones.Num() != Component.BoneIndices.Num()) return false;
        // Source PMX uses Y up; order by X/Z around the animated attachment.
        const FVector3f Offset = Skeleton.Bones[Panel.Bones[1]].SourcePosition - Center;
        if (!FMath::IsFinite(Offset.X) || !FMath::IsFinite(Offset.Z) ||
            FMath::IsNearlyZero(Offset.X * Offset.X + Offset.Z * Offset.Z)) return false;
        Panel.Angle = FMath::Atan2(Offset.Z, Offset.X);
    }
    Panels.Sort([](const FPanel& A, const FPanel& B) { return A.Angle < B.Angle; });
    for (int32 Index = 0; Index < Panels.Num(); ++Index)
    {
        const FPanel& A = Panels[Index];
        const FPanel& B = Panels[(Index + 1) % Panels.Num()];
        const float Gap = B.Angle - A.Angle + (Index + 1 == Panels.Num() ? 2.0f * PI : 0.0f);
        // Do not close an open panel or stitch overlapping inner/outer skirts.
        if (Gap < 0.05f || Gap >= PI) return false;
    }
    for (int32 Index = 0; Index < Panels.Num(); ++Index)
    {
        const FPanel& A = Panels[Index];
        const FPanel& B = Panels[(Index + 1) % Panels.Num()];
        for (int32 Depth = 1; Depth < FMath::Min(A.Bones.Num(), B.Bones.Num()); ++Depth)
        {
            OutPairs.Emplace(A.Bones[Depth], B.Bones[Depth]);
        }
    }
    return true;
}

static TArray<FMMDKawaiiChain> BuildKawaiiChains(const FMMDPmxModel& Model,
    const FMMDNormalizedSkeleton& Skeleton, const FMMDCoordinateConverter& Converter)
{
    TSet<int32> DynamicBones;
    TMap<int32, TArray<int32>> BodiesByBone;
    TArray<int32> StaticBodyIndices;
    for (int32 BodyIndex = 0; BodyIndex < Model.RigidBodies.Num(); ++BodyIndex)
    {
        const FMMDPmxRigidBody& Body = Model.RigidBodies[BodyIndex];
        if (Body.PhysicsMode == 0)
        {
            if (IsUsableKawaiiCollider(Body, Skeleton))
            {
                StaticBodyIndices.Add(BodyIndex);
            }
            continue;
        }
        if (!Skeleton.SourceToNormalized.IsValidIndex(Body.BoneIndex)) continue;
        const int32 NormalizedBone = Skeleton.SourceToNormalized[Body.BoneIndex];
        if (!Skeleton.Bones.IsValidIndex(NormalizedBone)) continue;
        // Retargeted anatomical bones are driven by Manny/PMX constraints and
        // must never become secondary-motion particles even if a permissive
        // source PMX marks one of their rigid bodies dynamic.  Simulating an
        // arm, hand, pelvis or leg here creates the long-distance compensation
        // visible as stretched skin in the retarget preview.
        if (Skeleton.Bones[NormalizedBone].SemanticMapping.IsKnown()) continue;
        DynamicBones.Add(NormalizedBone);
        BodiesByBone.FindOrAdd(NormalizedBone).Add(BodyIndex);
    }

    // First make exactly one entry per connected dynamic-bone component.  A
    // PMX often attaches multiple bodies with different masks to the same
    // root (for example tail/tie bodies); body profiles must not duplicate the
    // root node.
    TMap<int32, FMMDKawaiiChain> ComponentsByRoot;
    TArray<int32> SortedBoneIndices;
    BodiesByBone.GetKeys(SortedBoneIndices);
    SortedBoneIndices.Sort();
    for (const int32 BoneIndex : SortedBoneIndices)
    {
        const TArray<int32>* BodiesForBone = BodiesByBone.Find(BoneIndex);
        if (!BodiesForBone) continue;
        int32 RootBoneIndex = BoneIndex;
        while (Skeleton.Bones.IsValidIndex(RootBoneIndex))
        {
            const int32 ParentIndex = Skeleton.Bones[RootBoneIndex].ParentIndex;
            if (!DynamicBones.Contains(ParentIndex)) break;
            RootBoneIndex = ParentIndex;
        }

        FMMDKawaiiChain& Component = ComponentsByRoot.FindOrAdd(RootBoneIndex);
        Component.RootBones.AddUnique(Skeleton.Bones[RootBoneIndex].AssetName);
        const int32 BaseBoneIndex = Skeleton.Bones[RootBoneIndex].ParentIndex;
        Component.SimulationBaseBone = Skeleton.Bones.IsValidIndex(BaseBoneIndex)
            ? Skeleton.Bones[BaseBoneIndex].AssetName : NAME_None;
        Component.BoneIndices.AddUnique(BoneIndex);
        Component.bForceUnlimitedAngle |= IsHairKawaiiBone(Skeleton.Bones[BoneIndex]);
        for (const int32 DynamicBodyIndex : *BodiesForBone)
        {
            Component.BodyIndices.AddUnique(DynamicBodyIndex);
        }
    }

    TArray<int32> SortedRootIndices;
    ComponentsByRoot.GetKeys(SortedRootIndices);
    SortedRootIndices.Sort();

    TMap<int32, int32> ParentRoot;
    TMap<int32, int32> BodyRoot;
    for (const int32 Root : SortedRootIndices)
    {
        ParentRoot.Add(Root, Root);
        for (const int32 Body : ComponentsByRoot.FindChecked(Root).BodyIndices) BodyRoot.Add(Body, Root);
    }
    auto FindRoot = [&ParentRoot](int32 Root)
    {
        while (ParentRoot.FindChecked(Root) != Root) Root = ParentRoot.FindChecked(Root);
        return Root;
    };
    auto JoinRoots = [&](int32 A, int32 B)
    {
        A = FindRoot(A);
        B = FindRoot(B);
        if (A != B && ComponentsByRoot.FindChecked(A).SimulationBaseBone ==
            ComponentsByRoot.FindChecked(B).SimulationBaseBone)
        {
            ParentRoot.FindChecked(FMath::Max(A, B)) = FMath::Min(A, B);
        }
    };
    TSet<int32> JointLinkedRoots;
    for (const FMMDPmxJoint& Joint : Model.Joints)
    {
        const int32* A = BodyRoot.Find(Joint.RigidBodyA);
        const int32* B = BodyRoot.Find(Joint.RigidBodyB);
        if (!A || !B || *A == *B || ComponentsByRoot.FindChecked(*A).SimulationBaseBone !=
            ComponentsByRoot.FindChecked(*B).SimulationBaseBone) continue;
        const int32 BoneA = Skeleton.SourceToNormalized[Model.RigidBodies[Joint.RigidBodyA].BoneIndex];
        const int32 BoneB = Skeleton.SourceToNormalized[Model.RigidBodies[Joint.RigidBodyB].BoneIndex];
        if (BoneA != *A && BoneB != *B)
        {
            JointLinkedRoots.Add(*A);
            JointLinkedRoots.Add(*B);
        }
        JoinRoots(*A, *B);
    }

    TSet<int32> VisitedSkirtRoots;
    for (const int32 Root : SortedRootIndices)
    {
        if (VisitedSkirtRoots.Contains(Root)) continue;
        const FMMDKawaiiChain& Component = ComponentsByRoot.FindChecked(Root);
        const int32 Group = GetSkirtCollisionGroup(Component, Model, Skeleton);
        if (Group == INDEX_NONE) continue;
        TArray<int32> SkirtRoots;
        bool bHasAuthoredLinks = false;
        for (const int32 Candidate : SortedRootIndices)
        {
            const FMMDKawaiiChain& Other = ComponentsByRoot.FindChecked(Candidate);
            if (Other.SimulationBaseBone != Component.SimulationBaseBone ||
                GetSkirtCollisionGroup(Other, Model, Skeleton) != Group) continue;
            SkirtRoots.Add(Candidate);
            VisitedSkirtRoots.Add(Candidate);
            bHasAuthoredLinks |= JointLinkedRoots.Contains(Candidate);
        }
        TArray<FIntPoint> Pairs;
        if (!bHasAuthoredLinks && BuildSkirtRing(SkirtRoots, ComponentsByRoot, Skeleton, Pairs))
        {
            for (const int32 Other : SkirtRoots) JoinRoots(Root, Other);
            ComponentsByRoot.FindChecked(Root).SkirtConstraintPairs = MoveTemp(Pairs);
        }
    }

    // Merge cloth topology before comparing profiles; tiny per-panel radius or
    // spring differences must not discard the links between those panels.
    for (const int32 Root : SortedRootIndices)
    {
        const int32 Owner = FindRoot(Root);
        if (Owner != Root) MergeKawaiiChain(ComponentsByRoot.FindChecked(Owner), ComponentsByRoot.FindChecked(Root));
    }
    TArray<FMMDKawaiiChain> Chains;
    for (const int32 RootIndex : SortedRootIndices)
    {
        if (FindRoot(RootIndex) != RootIndex) continue;
        FMMDKawaiiChain* Component = ComponentsByRoot.Find(RootIndex);
        if (!Component) continue;
        FinalizeKawaiiChainProfile(*Component, Model, Converter, StaticBodyIndices);

        int32 EquivalentIndex = INDEX_NONE;
        for (int32 ChainIndex = 0; ChainIndex < Chains.Num(); ++ChainIndex)
        {
            if (HaveEquivalentKawaiiProfiles(Chains[ChainIndex], *Component))
            {
                EquivalentIndex = ChainIndex;
                break;
            }
        }
        if (EquivalentIndex == INDEX_NONE)
        {
            Chains.Add(*Component);
            continue;
        }
        FMMDKawaiiChain& Equivalent = Chains[EquivalentIndex];
        MergeKawaiiChain(Equivalent, *Component);
    }

    for (FMMDKawaiiChain& Chain : Chains)
    {
        Chain.RootBones.Sort([](const FName& A, const FName& B)
        {
            return A.ToString().Compare(B.ToString(), ESearchCase::CaseSensitive) < 0;
        });
        Chain.BoneIndices.Sort();
        Chain.BodyIndices.Sort();
    }
    Chains.Sort([](const FMMDKawaiiChain& A, const FMMDKawaiiChain& B)
    {
        return KawaiiChainSortKey(A).Compare(KawaiiChainSortKey(B), ESearchCase::CaseSensitive) < 0;
    });
    return Chains;
}

static FVector KawaiiBodyBonePosition(const FMMDPmxRigidBody& Body,
    const FMMDNormalizedSkeleton& Skeleton, const FMMDCoordinateConverter& Converter)
{
    if (Skeleton.SourceToNormalized.IsValidIndex(Body.BoneIndex))
    {
        const int32 BoneIndex = Skeleton.SourceToNormalized[Body.BoneIndex];
        if (Skeleton.Bones.IsValidIndex(BoneIndex))
        {
            return Converter.ToUnrealPosition(Skeleton.Bones[BoneIndex].SourcePosition);
        }
    }
    return FVector::ZeroVector;
}

static void SetKawaiiLimitTransform(FCollisionLimitBase& Limit, const FMMDPmxRigidBody& Source,
    const FMMDNormalizedSkeleton& Skeleton, const FMMDCoordinateConverter& Converter)
{
    Limit.bEnable = true;
    Limit.SourceType = ECollisionSourceType::AnimNode;
    const int32 NormalizedIndex = Skeleton.SourceToNormalized.IsValidIndex(Source.BoneIndex)
        ? Skeleton.SourceToNormalized[Source.BoneIndex] : INDEX_NONE;
    Limit.DrivingBone.BoneName = NormalizedBoneName(Skeleton, NormalizedIndex);
    // FMMDPmxRigidBody is still in PMX source space.  Convert both the body
    // position and the related-bone position before taking the local offset;
    // subtracting raw PMX coordinates here breaks both the axis basis and the
    // centimetre scale for every generated limit.
    Limit.OffsetLocation = Converter.ToUnrealPosition(Source.Position) -
        KawaiiBodyBonePosition(Source, Skeleton, Converter);
    Limit.OffsetRotation = ConvertEuler(Converter, Source.Rotation).Rotator();
}

/**
 * Build one collision-only PhysicsAsset from PMX mode-0 bodies.
 *
 * PMX collision groups are retained as separate reserve assets under the
 * character's `Phy` folder.  `CollisionGroupFilter == INDEX_NONE` creates the
 * aggregate `_ALL` asset used by KawaiiPhysics.  Several PMX bodies may share
 * one bone, so their shapes are accumulated into one UE BodySetup instead of
 * silently dropping all but the first shape.
 */
static UPhysicsAsset* BuildPmxPhysicsAsset(const FMMDPmxModel& Model,
    const FMMDNormalizedSkeleton& Skeleton, const FMMDCoordinateConverter& Converter,
    USkeletalMesh& Mesh, const FString& BasePath, const FString& MeshName,
    int32 CollisionGroupFilter, TArray<FString>& Warnings)
{
    const bool bAllGroups = CollisionGroupFilter == INDEX_NONE;
    const FString AssetName = TEXT("PA_") + MeshName +
        (bAllGroups
            ? TEXT("_ALL")
            : FString::Printf(TEXT("_G%02d"), FMath::Clamp(CollisionGroupFilter, 0, 15)));
    const FString PhysicsFolderPath = BasePath / TEXT("Phy");
    const FString ObjectPath = PhysicsFolderPath / AssetName + TEXT(".") + AssetName;
    UPhysicsAsset* PhysicsAsset = LoadObject<UPhysicsAsset>(nullptr, *ObjectPath,
        nullptr, LOAD_NoWarn);
    bool bCreated = false;
    if (!PhysicsAsset)
    {
        UPackage* Package = CreatePackage(*(PhysicsFolderPath / AssetName));
        if (!Package)
        {
            Warnings.Add(FString::Printf(
                TEXT("PhysicsRetargetError.PhysicsAssetPackageUnavailable: %s"), *ObjectPath));
            return nullptr;
        }
        PhysicsAsset = NewObject<UPhysicsAsset>(Package, *AssetName,
            RF_Public | RF_Standalone | RF_Transactional);
        bCreated = PhysicsAsset != nullptr;
    }
    if (!PhysicsAsset) return nullptr;

    PhysicsAsset->Modify();
    PhysicsAsset->InvalidateAllPhysicsMeshes();
    PhysicsAsset->SkeletalBodySetups.Empty();
    PhysicsAsset->ConstraintSetup.Empty();
    PhysicsAsset->CollisionDisableTable.Empty();

    const float Scale = static_cast<float>(Converter.GetSettings().CentimetersPerMmdUnit);
    TMap<FName, USkeletalBodySetup*> BodyByBone;
    TMap<int32, FName> SourceBodyBones;
    int32 ShapeCount = 0;

    for (int32 SourceIndex = 0; SourceIndex < Model.RigidBodies.Num(); ++SourceIndex)
    {
        const FMMDPmxRigidBody& Source = Model.RigidBodies[SourceIndex];
        if (!IsUsableKawaiiCollider(Source, Skeleton)) continue;
        const int32 SourceGroup = FMath::Clamp(static_cast<int32>(Source.CollisionGroup), 0, 15);
        if (!bAllGroups && SourceGroup != CollisionGroupFilter) continue;

        const int32 NormalizedIndex = Skeleton.SourceToNormalized[Source.BoneIndex];
        const FName BoneName = NormalizedBoneName(Skeleton, NormalizedIndex);
        if (BoneName.IsNone()) continue;

        USkeletalBodySetup* BodySetup = BodyByBone.FindRef(BoneName);
        if (!BodySetup)
        {
            BodySetup = NewObject<USkeletalBodySetup>(PhysicsAsset, NAME_None,
                RF_Transactional);
            if (!BodySetup) continue;
            BodySetup->BoneName = BoneName;
            BodySetup->PhysicsType = EPhysicsType::PhysType_Kinematic;
            BodyByBone.Add(BoneName, BodySetup);
            PhysicsAsset->SkeletalBodySetups.Add(BodySetup);
        }

        const FVector LocalPosition = Converter.ToUnrealPosition(Source.Position) -
            KawaiiBodyBonePosition(Source, Skeleton, Converter);
        const FRotator LocalRotation = ConvertEuler(Converter, Source.Rotation).Rotator();
        FKAggregateGeom& Aggregate = BodySetup->AggGeom;
        bool bAddedShape = false;

        switch (Source.Shape)
        {
        case EPmxRigidBodyShape::Sphere:
        {
            const float Radius = FMath::Abs(Source.Size.X) * Scale;
            if (Radius <= KINDA_SMALL_NUMBER) break;
            FKSphereElem& Sphere = Aggregate.SphereElems.AddDefaulted_GetRef();
            Sphere.Center = LocalPosition;
            Sphere.Radius = Radius;
            bAddedShape = true;
            break;
        }
        case EPmxRigidBodyShape::Capsule:
        {
            const float Radius = FMath::Abs(Source.Size.X) * Scale;
            const float Length = FMath::Abs(Source.Size.Y) * Scale;
            if (Radius <= KINDA_SMALL_NUMBER || Length <= KINDA_SMALL_NUMBER) break;
            FKSphylElem& Capsule = Aggregate.SphylElems.AddDefaulted_GetRef();
            Capsule.Center = LocalPosition;
            Capsule.Rotation = LocalRotation;
            Capsule.Radius = Radius;
            Capsule.Length = Length;
            bAddedShape = true;
            break;
        }
        case EPmxRigidBodyShape::Box:
        default:
        {
            const FVector Extent = Converter.ToUnrealDirection(Source.Size).GetAbs() * Scale;
            if (Extent.GetMax() <= KINDA_SMALL_NUMBER) break;
            FKBoxElem& Box = Aggregate.BoxElems.AddDefaulted_GetRef();
            Box.Center = LocalPosition;
            Box.Rotation = LocalRotation;
            Box.X = Extent.X;
            Box.Y = Extent.Y;
            Box.Z = Extent.Z;
            bAddedShape = true;
            break;
        }
        }
        if (bAddedShape)
        {
            ++ShapeCount;
            SourceBodyBones.Add(SourceIndex, BoneName);
        }
    }

    PhysicsAsset->UpdateBodySetupIndexMap();
    PhysicsAsset->UpdateBoundsBodiesArray();

    // Bind the imported skeletal mesh as the asset's preview mesh so the
    // physics asset editor and asset validation do not report an unassigned
    // skeletal mesh when the reserve assets are opened.
    if (PhysicsAsset->GetPreviewMesh() != &Mesh)
    {
        PhysicsAsset->SetPreviewMesh(&Mesh);
    }

    // Reapply the PMX two-sided collision masks to the aggregated UE bodies.
    // Bodies sharing a bone are already represented by one BodySetup and need
    // no self-pair entry.  Group assets naturally only contain one PMX group,
    // while `_ALL` retains the complete mask table.
    for (int32 SourceIndexA = 0; SourceIndexA < Model.RigidBodies.Num(); ++SourceIndexA)
    {
        const FName* BoneA = SourceBodyBones.Find(SourceIndexA);
        if (!BoneA) continue;
        const FMMDPmxRigidBody& BodyA = Model.RigidBodies[SourceIndexA];
        const int32 PhysicsIndexA = PhysicsAsset->FindBodyIndex(*BoneA);
        if (PhysicsIndexA == INDEX_NONE) continue;
        for (int32 SourceIndexB = SourceIndexA + 1; SourceIndexB < Model.RigidBodies.Num(); ++SourceIndexB)
        {
            const FName* BoneB = SourceBodyBones.Find(SourceIndexB);
            if (!BoneB || *BoneA == *BoneB) continue;
            const FMMDPmxRigidBody& BodyB = Model.RigidBodies[SourceIndexB];
            if (KawaiiPairCollides(BodyA, BodyB)) continue;
            const int32 PhysicsIndexB = PhysicsAsset->FindBodyIndex(*BoneB);
            if (PhysicsIndexB != INDEX_NONE)
            {
                PhysicsAsset->DisableCollision(PhysicsIndexA, PhysicsIndexB);
            }
        }
    }

    PhysicsAsset->UpdateBodySetupIndexMap();
    PhysicsAsset->UpdateBoundsBodiesArray();
    PhysicsAsset->MarkPackageDirty();
    if (bAllGroups)
    {
        // Kawaii nodes intentionally share only the aggregate asset.  The
        // group assets remain independent reserve assets for later manual
        // selection or inspection.
        Mesh.SetPhysicsAsset(PhysicsAsset);
        Mesh.MarkPackageDirty();
    }
    if (bCreated) FAssetRegistryModule::AssetCreated(PhysicsAsset);

    if (ShapeCount == 0 && bAllGroups)
    {
        Warnings.Add(TEXT("PhysicsRetargetWarning.PhysicsAssetHasNoMode0Shapes"));
    }
    UE_LOG(LogMMD2Unreal, Display,
        TEXT("[PhysicsAsset] Built %s with %d bodies and %d PMX mode-0 shapes"),
        *ObjectPath, PhysicsAsset->SkeletalBodySetups.Num(), ShapeCount);
    return PhysicsAsset;
}

static UPhysicsAsset* BuildPmxPhysicsAssets(const FMMDPmxModel& Model,
    const FMMDNormalizedSkeleton& Skeleton, const FMMDCoordinateConverter& Converter,
    USkeletalMesh& Mesh, const FString& BasePath, const FString& MeshName,
    TArray<FString>& Warnings)
{
    TSet<int32> CollisionGroups;
    for (const FMMDPmxRigidBody& Body : Model.RigidBodies)
    {
        if (IsUsableKawaiiCollider(Body, Skeleton))
        {
            CollisionGroups.Add(FMath::Clamp(static_cast<int32>(Body.CollisionGroup), 0, 15));
        }
    }

    // Always create/rebuild `_ALL`, including models with no valid static
    // collider, so a reimport removes stale collision data deterministically.
    UPhysicsAsset* AllPhysicsAsset = BuildPmxPhysicsAsset(
        Model, Skeleton, Converter, Mesh, BasePath, MeshName, INDEX_NONE, Warnings);

    TArray<int32> SortedGroups = CollisionGroups.Array();
    SortedGroups.Sort();
    for (const int32 CollisionGroup : SortedGroups)
    {
        BuildPmxPhysicsAsset(Model, Skeleton, Converter, Mesh, BasePath, MeshName,
            CollisionGroup, Warnings);
    }
    // Group asset creation is intentionally independent from the mesh's
    // default reference. Reassert the aggregate after all reserve assets have
    // been built so editor-side package operations cannot leave Kawaii without
    // the `_ALL` default.
    if (AllPhysicsAsset)
    {
        Mesh.SetPhysicsAsset(AllPhysicsAsset);
        Mesh.MarkPackageDirty();
    }
    return AllPhysicsAsset;
}

static void AddKawaiiConversionWarnings(const FMMDPmxModel& Model,
    const FMMDNormalizedSkeleton& Skeleton, TArray<FString>& Warnings)
{
    const auto AddWarning = [&Warnings](const TCHAR* Warning)
    {
        Warnings.AddUnique(FString(Warning));
    };

    for (const FMMDPmxRigidBody& Body : Model.RigidBodies)
    {
        if (!HasValidRelatedBone(Body, Skeleton))
        {
            AddWarning(TEXT("PhysicsRetargetWarning.InvalidRelatedBone"));
        }
        if (!FMath::IsNearlyZero(Body.Friction))
        {
            AddWarning(TEXT("PhysicsRetargetWarning.FrictionNotRepresented"));
        }
        if (!FMath::IsNearlyZero(Body.Restitution))
        {
            AddWarning(TEXT("PhysicsRetargetWarning.RestitutionNotRepresented"));
        }
    }

    int32 ValidDynamicBodyCount = 0;
    int32 ValidStaticBodyCount = 0;
    int32 AllowedDynamicStaticPairs = 0;
    for (const FMMDPmxRigidBody& StaticBody : Model.RigidBodies)
    {
        if (StaticBody.PhysicsMode == 0 && HasValidRelatedBone(StaticBody, Skeleton))
        {
            ++ValidStaticBodyCount;
        }
    }
    for (int32 DynamicIndex = 0; DynamicIndex < Model.RigidBodies.Num(); ++DynamicIndex)
    {
        const FMMDPmxRigidBody& DynamicBody = Model.RigidBodies[DynamicIndex];
        if (DynamicBody.PhysicsMode == 0 || !HasValidRelatedBone(DynamicBody, Skeleton)) continue;
        ++ValidDynamicBodyCount;
        for (int32 StaticIndex = 0; StaticIndex < Model.RigidBodies.Num(); ++StaticIndex)
        {
            const FMMDPmxRigidBody& StaticBody = Model.RigidBodies[StaticIndex];
            if (StaticBody.PhysicsMode != 0 || !HasValidRelatedBone(StaticBody, Skeleton)) continue;
            if (KawaiiPairCollides(DynamicBody, StaticBody)) ++AllowedDynamicStaticPairs;
        }
    }
    if (ValidDynamicBodyCount > 0 && ValidStaticBodyCount > 0 && AllowedDynamicStaticPairs == 0)
    {
        // Keep the strict two-sided PMX mask semantics, but make an all-out
        // filter visible instead of silently producing empty Kawaii limits.
        AddWarning(TEXT("PhysicsRetargetWarning.CollisionMaskFilteredAll"));
    }

    bool bDynamicDynamicCollision = false;
    for (int32 BodyIndexA = 0; BodyIndexA < Model.RigidBodies.Num(); ++BodyIndexA)
    {
        const FMMDPmxRigidBody& BodyA = Model.RigidBodies[BodyIndexA];
        if (BodyA.PhysicsMode == 0) continue;
        for (int32 BodyIndexB = BodyIndexA + 1; BodyIndexB < Model.RigidBodies.Num(); ++BodyIndexB)
        {
            const FMMDPmxRigidBody& BodyB = Model.RigidBodies[BodyIndexB];
            if (BodyB.PhysicsMode != 0 && KawaiiPairCollides(BodyA, BodyB))
            {
                bDynamicDynamicCollision = true;
                break;
            }
        }
        if (bDynamicDynamicCollision) break;
    }
    if (bDynamicDynamicCollision)
    {
        AddWarning(TEXT("PhysicsRetargetWarning.DynamicDynamicCollisionLoss"));
    }

    for (const FMMDPmxJoint& Joint : Model.Joints)
    {
        if (!FMath::IsNearlyZero(Joint.TranslationMin.X) ||
            !FMath::IsNearlyZero(Joint.TranslationMin.Y) ||
            !FMath::IsNearlyZero(Joint.TranslationMin.Z) ||
            !FMath::IsNearlyZero(Joint.TranslationMax.X) ||
            !FMath::IsNearlyZero(Joint.TranslationMax.Y) ||
            !FMath::IsNearlyZero(Joint.TranslationMax.Z))
        {
            AddWarning(TEXT("PhysicsRetargetWarning.LinearJointLimitApproximation"));
        }
        if (!FMath::IsNearlyZero(Joint.RotationMin.X) ||
            !FMath::IsNearlyZero(Joint.RotationMin.Y) ||
            !FMath::IsNearlyZero(Joint.RotationMin.Z) ||
            !FMath::IsNearlyZero(Joint.RotationMax.X) ||
            !FMath::IsNearlyZero(Joint.RotationMax.Y) ||
            !FMath::IsNearlyZero(Joint.RotationMax.Z))
        {
            AddWarning(TEXT("PhysicsRetargetWarning.Angular6DOFApproximation"));
        }
    }
    if (!Model.SoftBodies.IsEmpty())
    {
        AddWarning(TEXT("PhysicsRetargetUnsupported.SoftBody"));
    }
}

static void PopulateKawaiiNode(UAnimGraphNode_KawaiiPhysics& GraphNode, const FKawaiiNodeView& View,
    const FMMDPmxModel& Model, const FMMDNormalizedSkeleton& Skeleton,
    const FMMDCoordinateConverter& Converter, const FMMDKawaiiChain& Chain,
    UPhysicsAsset* PhysicsAsset, const bool bAllowWorldCollision)
{
    if (Chain.RootBones.IsEmpty()) return;
    const FName RootBoneName = Chain.RootBones[0];
    View.RootBone->BoneName = RootBoneName;
    // Match the generated Kawaii node's primary RootBone, not a PMX body
    // bone name. Chest root chains do not use a PhysicsAsset for limits.
    const bool bIsChestRootBone = RootBoneName.ToString().Contains(
        TEXT("胸"), ESearchCase::CaseSensitive);
    View.ExcludeBones->Reset();
    // Kawaii recursively simulates every descendant of each root. PMX rigid
    // bodies do not have that meaning: only bones with a mode-1/mode-2 body
    // belong to the dynamic chain. Stop recursion at every child branch that
    // leaves this chain, otherwise a dynamic chest, shoulder or waist body can
    // pull the entire deform skeleton (arms, hands, torso, hair, and legs).
    TSet<int32> DynamicBoneSet;
    DynamicBoneSet.Append(Chain.BoneIndices);
    TArray<FName> ExcludedBoneNames;
    for (int32 ChildIndex = 0; ChildIndex < Skeleton.Bones.Num(); ++ChildIndex)
    {
        const int32 ParentIndex = Skeleton.Bones[ChildIndex].ParentIndex;
        if (DynamicBoneSet.Contains(ParentIndex) && !DynamicBoneSet.Contains(ChildIndex))
        {
            const FName ChildName = Skeleton.Bones[ChildIndex].AssetName;
            if (ChildName != NAME_None)
            {
                ExcludedBoneNames.AddUnique(ChildName);
            }
        }
    }
    ExcludedBoneNames.Sort([](const FName& A, const FName& B)
    {
        return A.ToString().Compare(B.ToString(), ESearchCase::CaseSensitive) < 0;
    });
    for (const FName ExcludedBoneName : ExcludedBoneNames)
    {
        View.ExcludeBones->Add(FBoneReference(ExcludedBoneName));
    }
    View.AdditionalRootBones->Reset();
    for (int32 RootIndex = 1; RootIndex < Chain.RootBones.Num(); ++RootIndex)
    {
        FKawaiiPhysicsRootBoneSetting& RootSetting =
            View.AdditionalRootBones->AddDefaulted_GetRef();
        RootSetting.RootBone.BoneName = Chain.RootBones[RootIndex];
    }
    View.ResetInlineLimits();
    View.BoneConstraints->Reset();
    *View.BoneConstraintsDataAsset = nullptr;
    View.BoneConstraintsData->Reset();
    // Collision is deliberately sourced from one generated `_ALL` asset for
    // every non-chest node. Chest-root nodes intentionally leave this unset.
    // Keep all inline arrays empty so a chain cannot duplicate or diverge from
    // the PMX mode-0 collision bodies.
    *View.PhysicsAssetForLimits = bIsChestRootBone ? nullptr : PhysicsAsset;

    TSet<int32> ChainBodySet;
    for (const int32 BodyIndex : Chain.BodyIndices)
    {
        if (!Model.RigidBodies.IsValidIndex(BodyIndex)) continue;
        ChainBodySet.Add(BodyIndex);
    }
    TSet<FName> KinematicRootBones;
    KinematicRootBones.Append(Chain.RootBones);
    constexpr float GeneratedRadiusScale = 0.5f;
    *View.Radius = Chain.Radius * GeneratedRadiusScale;
    FRichCurve* RadiusCurve = View.RadiusCurveData->GetRichCurve();
    RadiusCurve->Reset();
    RadiusCurve->AddKey(0.0f, 0.25f);
    RadiusCurve->AddKey(0.5f, 1.0f);
    // PMX rigid-body damping is solver-specific and must not overwrite the
    // requested Kawaii import preset.
    *View.Damping = 0.333f;
    *View.WorldDampingLocation = 0.8f;
    *View.WorldDampingRotation = 0.8f;
    // Component-space particles stay behind when a retarget operation moves a
    // pelvis/head/shoulder inside the component.  Simulate each generated PMX
    // chain in the space of its non-dynamic parent so animation-driven motion
    // is inherited before secondary motion is solved.  BuildKawaiiChains only
    // merges roots that share this exact parent.
    if (Chain.SimulationBaseBone != NAME_None)
    {
        *View.SimulationSpace = EKawaiiPhysicsSimulationSpace::BaseBoneSpace;
        View.SimulationBaseBone->BoneName = Chain.SimulationBaseBone;
    }
    else
    {
        *View.SimulationSpace = EKawaiiPhysicsSimulationSpace::ComponentSpace;
        View.SimulationBaseBone->BoneName = NAME_None;
    }
    *View.Gravity = FVector(0.0f, 0.0f, -150.0f);
    *View.bUseLegacyGravity = false;
    *View.bUseWorldSpaceGravity = true;
    *View.bAllowWorldCollision = bAllowWorldCollision;
    *View.TargetFramerate = 60;

    // KawaiiPhysics exposes this softness-like control as Stiffness.  Reduce
    // the generated default by 50% without changing the source chain profile.
    constexpr float GeneratedSoftnessScale = 0.5f;
    *View.Stiffness = Chain.Stiffness * GeneratedSoftnessScale;

    // Hair chains need unrestricted angular travel. A Kawaii node owns one
    // angle limit for the whole chain, so the profile flag is resolved before
    // equivalent-chain merging and prevents hair from inheriting cloth limits.
    if (Chain.bForceUnlimitedAngle)
    {
        *View.LimitAngle = 0.0f;
    }
    else
    {
        // Raise the previous generated angle limit by another 15% (2.875x total).
        // Kawaii uses zero to represent an unrestricted angle when the result
        // exceeds 180°.
        constexpr float GeneratedAngleLimitScale = 2.875f;
        const float AdjustedLimitAngle = Chain.LimitAngleDegrees * GeneratedAngleLimitScale;
        *View.LimitAngle =
            AdjustedLimitAngle > 180.0f ? 0.0f : AdjustedLimitAngle;
    }

    // Kawaii's XPBD bone constraints preserve the PMX joint rest distance.
    // Angular/linear PMX limits have no one-to-one Kawaii equivalent; the
    // distance constraint is the stable, runtime-supported mapping; the PMX
    // source joint data remains available in the imported model metadata.
    TSet<FIntPoint> ConstraintPairs;
    auto AddConstraint = [&](int32 NormalizedA, int32 NormalizedB)
    {
        if (!DynamicBoneSet.Contains(NormalizedA) || !DynamicBoneSet.Contains(NormalizedB) ||
            NormalizedA == NormalizedB) return;
        const FName BoneAName = Skeleton.Bones[NormalizedA].AssetName;
        const FName BoneBName = Skeleton.Bones[NormalizedB].AssetName;
        // Roots stay kinematic; hierarchy lengths are already solved by Kawaii.
        if (KinematicRootBones.Contains(BoneAName) || KinematicRootBones.Contains(BoneBName) ||
            Skeleton.Bones[NormalizedA].ParentIndex == NormalizedB ||
            Skeleton.Bones[NormalizedB].ParentIndex == NormalizedA) return;
        const FIntPoint Pair(FMath::Min(NormalizedA, NormalizedB), FMath::Max(NormalizedA, NormalizedB));
        if (ConstraintPairs.Contains(Pair)) return;
        ConstraintPairs.Add(Pair);
        FModifyBoneConstraint& Constraint = View.BoneConstraints->AddDefaulted_GetRef();
        Constraint.Bone1.BoneName = Skeleton.Bones[Pair.X].AssetName;
        Constraint.Bone2.BoneName = Skeleton.Bones[Pair.Y].AssetName;
        Constraint.bOverrideCompliance = true;
        Constraint.ComplianceType = EXPBDComplianceType::Leather;
    };
    for (const FMMDPmxJoint& Source : Model.Joints)
    {
        if (!ChainBodySet.Contains(Source.RigidBodyA) ||
            !ChainBodySet.Contains(Source.RigidBodyB)) continue;
        if (!Model.RigidBodies.IsValidIndex(Source.RigidBodyA) ||
            !Model.RigidBodies.IsValidIndex(Source.RigidBodyB)) continue;
        const FMMDPmxRigidBody& BodyA = Model.RigidBodies[Source.RigidBodyA];
        const FMMDPmxRigidBody& BodyB = Model.RigidBodies[Source.RigidBodyB];
        const int32 NormalizedA = Skeleton.SourceToNormalized.IsValidIndex(BodyA.BoneIndex)
            ? Skeleton.SourceToNormalized[BodyA.BoneIndex] : INDEX_NONE;
        const int32 NormalizedB = Skeleton.SourceToNormalized.IsValidIndex(BodyB.BoneIndex)
            ? Skeleton.SourceToNormalized[BodyB.BoneIndex] : INDEX_NONE;
        AddConstraint(NormalizedA, NormalizedB);
    }
    for (const FIntPoint& Pair : Chain.SkirtConstraintPairs)
    {
        AddConstraint(Pair.X, Pair.Y);
    }

    GraphNode.ReconstructNode();
}

static void BuildKawaiiConstraintsDataAsset(UAnimGraphNode_KawaiiPhysics& GraphNode, const FKawaiiNodeView& View,
    USkeleton* TargetSkeleton, const FString& PhysicsBasePath, const FString& MeshName,
    TArray<FString>& Warnings)
{
    if (View.BoneConstraints->IsEmpty()) return;
    const FString AssetName = ObjectTools::SanitizeObjectName(TEXT("BC_") + MeshName +
        TEXT("_PMX_") + View.RootBone->BoneName.ToString());
    const FString PackageName = PhysicsBasePath / TEXT("Phy") / AssetName;
    const FString ObjectPath = PackageName + TEXT(".") + AssetName;
    UKawaiiPhysicsBoneConstraintsDataAsset* Asset =
        LoadObject<UKawaiiPhysicsBoneConstraintsDataAsset>(nullptr, *ObjectPath, nullptr, LOAD_NoWarn);
    bool bCreated = false;
    if (!Asset)
    {
        UPackage* Package = CreatePackage(*PackageName);
        if (Package)
        {
            Asset = NewObject<UKawaiiPhysicsBoneConstraintsDataAsset>(Package, *AssetName,
                RF_Public | RF_Standalone | RF_Transactional);
            bCreated = Asset != nullptr;
        }
    }
    if (!Asset)
    {
        Warnings.Add(FString::Printf(TEXT("Unable to create %s; keeping inline bone constraints"), *ObjectPath));
        return;
    }
    Asset->Modify();
    Asset->BoneConstraintsData.Reset();
    for (const FModifyBoneConstraint& Constraint : *View.BoneConstraints)
    {
        Asset->BoneConstraintsData.AddDefaulted_GetRef().Update(Constraint);
    }
    Asset->PreviewSkeleton = TargetSkeleton;
    Asset->UpdatePreviewBoneList();
    Asset->MarkPackageDirty();
    if (bCreated) FAssetRegistryModule::AssetCreated(Asset);
    *View.BoneConstraintsDataAsset = Asset;
    View.BoneConstraints->Reset();
    *View.BoneConstraintsData = Asset->GenerateBoneConstraints();
    GraphNode.ReconstructNode();
}

static UEdGraph* FindAnimGraph(UAnimBlueprint& Blueprint)
{
    TArray<UEdGraph*> Graphs;
    Blueprint.GetAllGraphs(Graphs);
    for (UEdGraph* Graph : Graphs)
    {
        if (Graph && Graph->GetFName() == TEXT("AnimGraph")) return Graph;
    }
    return nullptr;
}

static UEdGraphPin* FindPosePin(UEdGraphNode& Node, EEdGraphPinDirection Direction)
{
    for (UEdGraphPin* Pin : Node.Pins)
    {
        if (Pin && Pin->Direction == Direction && UAnimationGraphSchema::IsPosePin(Pin->PinType)) return Pin;
    }
    return nullptr;
}

static bool IsLegacyMmdNode(const UEdGraphNode* Node)
{
    if (!Node) return false;
    const FName ClassName = Node->GetClass()->GetFName();
    return ClassName == TEXT("IK_LoaderAnimGraphNode_PmxIKLoad") || ClassName == TEXT("PPE_Node");
}

static bool IsGeneratedPoseConversionNode(const UEdGraphNode* Node)
{
    return Node && (Node->IsA<UAnimGraphNode_LocalToComponentSpace>() ||
        Node->IsA<UAnimGraphNode_ComponentToLocalSpace>());
}

static constexpr const TCHAR* GeneratedKawaiiCommentText =
    TEXT("PMX Kawaii Physics (MMD2Unreal Generated)");
static constexpr const TCHAR* GeneratedKawaiiNodeCommentPrefix =
    TEXT("PMX Kawaii Chain | ");

static bool IsObsoleteMmdPhysicsNode(const UEdGraphNode* Node)
{
    if (!Node) return false;
    const FName ClassName = Node->GetClass()->GetFName();
    return ClassName == TEXT("MMDPmxBulletAnimGraphNode") ||
        ClassName == TEXT("MMDPmxKawaiiAnimGraphNode");
}

static bool IsGeneratedKawaiiNode(const UEdGraphNode* Node)
{
    const UAnimGraphNode_KawaiiPhysics* KawaiiNode =
        Cast<UAnimGraphNode_KawaiiPhysics>(Node);
    return KawaiiNode && KawaiiNode->NodeComment.StartsWith(
        GeneratedKawaiiNodeCommentPrefix, ESearchCase::CaseSensitive);
}

template <typename TNode>
static TNode* FindOrCreateNode(UEdGraph& Graph, bool& bOutCreated)
{
    bOutCreated = false;
    for (UEdGraphNode* Node : Graph.Nodes)
    {
        if (TNode* Found = Cast<TNode>(Node)) return Found;
    }
    FGraphNodeCreator<TNode> Creator(Graph);
    TNode* Created = Creator.CreateNode();
    Creator.Finalize();
    bOutCreated = Created != nullptr;
    return Created;
}

static bool PreparePostProcessGraph(UAnimBlueprint& Blueprint, UEdGraph*& OutAnimGraph,
    UAnimGraphNode_Root*& OutRoot, UAnimGraphNode_LinkedInputPose*& OutInputPose,
    UMMDPmxConstraintAnimGraphNode*& OutConstraint,
    UMMDSdefCorrectiveAnimGraphNode*& OutSdef)
{
    OutAnimGraph = FindAnimGraph(Blueprint);
    if (!OutAnimGraph) return false;

    // Remove only nodes owned by this importer.  Direct Kawaii nodes are
    // identified by a stable generated comment prefix so user-authored nodes
    // in a reused blueprint are not destroyed on reimport.
    TArray<UEdGraphNode*> NodesToRemove;
    bool bFoundConstraint = false;
    bool bFoundSdef = false;
    bool bFoundInput = false;
    for (UEdGraphNode* Node : OutAnimGraph->Nodes)
    {
        if (!Node) continue;
        if (IsLegacyMmdNode(Node) || IsGeneratedPoseConversionNode(Node) ||
            IsObsoleteMmdPhysicsNode(Node) || IsGeneratedKawaiiNode(Node))
        {
            NodesToRemove.Add(Node);
            continue;
        }
        if (const UEdGraphNode_Comment* Comment = Cast<UEdGraphNode_Comment>(Node))
        {
            if (Comment->NodeComment == GeneratedKawaiiCommentText)
            {
                NodesToRemove.Add(Node);
            }
            continue;
        }
        if (Cast<UMMDPmxConstraintAnimGraphNode>(Node))
        {
            if (bFoundConstraint) NodesToRemove.Add(Node);
            bFoundConstraint = true;
        }
        else if (Cast<UMMDSdefCorrectiveAnimGraphNode>(Node))
        {
            if (bFoundSdef) NodesToRemove.Add(Node);
            bFoundSdef = true;
        }
        else if (Cast<UAnimGraphNode_LinkedInputPose>(Node))
        {
            if (bFoundInput) NodesToRemove.Add(Node);
            bFoundInput = true;
        }
    }
    for (UEdGraphNode* Node : NodesToRemove)
    {
        if (Node) FBlueprintEditorUtils::RemoveNode(&Blueprint, Node, true);
    }

    OutRoot = nullptr;
    OutInputPose = nullptr;
    for (UEdGraphNode* Node : OutAnimGraph->Nodes)
    {
        if (!OutRoot) OutRoot = Cast<UAnimGraphNode_Root>(Node);
        if (!OutInputPose) OutInputPose = Cast<UAnimGraphNode_LinkedInputPose>(Node);
    }
    bool bCreated = false;
    OutConstraint = FindOrCreateNode<UMMDPmxConstraintAnimGraphNode>(*OutAnimGraph, bCreated);
    OutSdef = FindOrCreateNode<UMMDSdefCorrectiveAnimGraphNode>(*OutAnimGraph, bCreated);
    if (!OutRoot || !OutConstraint || !OutSdef) return false;
    if (!OutInputPose)
    {
        FGraphNodeCreator<UAnimGraphNode_LinkedInputPose> Creator(*OutAnimGraph);
        OutInputPose = Creator.CreateNode();
        Creator.Finalize();
    }
    if (!OutInputPose) return false;

    // UE 5.8's linked-instance proxy only discovers the default post-process
    // input under this exact name.  "InputPose" looks plausible in the graph
    // but leaves the node unlinked at runtime, producing a frozen reference
    // pose.  Keep curves and custom attributes on the same pose link by using
    // the engine-defined default name rather than a local alias.
    OutInputPose->Node.Name = FAnimNode_LinkedInputPose::DefaultInputPoseName;
    OutInputPose->ReconstructNode();
    OutConstraint->ReconstructNode();
    OutSdef->ReconstructNode();
    return true;
}

static bool WireConstraintOnlyGeneratedNodes(UAnimBlueprint& Blueprint,
    TArray<FString>& Warnings)
{
    UEdGraph* AnimGraph = nullptr;
    UAnimGraphNode_Root* Root = nullptr;
    UAnimGraphNode_LinkedInputPose* InputPose = nullptr;
    UMMDPmxConstraintAnimGraphNode* Constraint = nullptr;
    UMMDSdefCorrectiveAnimGraphNode* Sdef = nullptr;
    if (!PreparePostProcessGraph(Blueprint, AnimGraph, Root, InputPose, Constraint, Sdef)) return false;

    for (UEdGraphNode* Node : { static_cast<UEdGraphNode*>(InputPose),
        static_cast<UEdGraphNode*>(Constraint), static_cast<UEdGraphNode*>(Sdef),
        static_cast<UEdGraphNode*>(Root) })
    {
        if (!Node) continue;
        if (UEdGraphPin* Input = FindPosePin(*Node, EGPD_Input)) Input->BreakAllPinLinks();
        if (UEdGraphPin* Output = FindPosePin(*Node, EGPD_Output)) Output->BreakAllPinLinks();
    }

    UEdGraphPin* RootInput = FindPosePin(*Root, EGPD_Input);
    UEdGraphPin* InputOutput = FindPosePin(*InputPose, EGPD_Output);
    UEdGraphPin* ConstraintInput = FindPosePin(*Constraint, EGPD_Input);
    UEdGraphPin* ConstraintOutput = FindPosePin(*Constraint, EGPD_Output);
    UEdGraphPin* SdefInput = FindPosePin(*Sdef, EGPD_Input);
    UEdGraphPin* SdefOutput = FindPosePin(*Sdef, EGPD_Output);
    const UEdGraphSchema* Schema = AnimGraph->GetSchema();
    if (!Schema || !RootInput || !InputOutput || !ConstraintInput ||
        !ConstraintOutput || !SdefInput || !SdefOutput)
    {
        Warnings.Add(TEXT("PMX post-process graph is missing one or more pose pins"));
        return false;
    }
    const bool bConnected =
        Schema->TryCreateConnection(InputOutput, ConstraintInput) &&
        Schema->TryCreateConnection(ConstraintOutput, SdefInput) &&
        Schema->TryCreateConnection(SdefOutput, RootInput);
    if (!bConnected)
    {
        Warnings.Add(TEXT("PMX post-process pose pins could not be connected"));
        return false;
    }

    Sdef->NodePosX = Root->NodePosX - 250;
    Sdef->NodePosY = Root->NodePosY;
    Constraint->NodePosX = Root->NodePosX - 500;
    Constraint->NodePosY = Root->NodePosY;
    InputPose->NodePosX = Root->NodePosX - 750;
    InputPose->NodePosY = Root->NodePosY;
    FBlueprintEditorUtils::MarkBlueprintAsStructurallyModified(&Blueprint);
    return true;
}

static bool WireKawaiiGeneratedNodes(UAnimBlueprint& Blueprint,
    const FMMDPmxModel& Model, const FMMDNormalizedSkeleton& Skeleton,
    const FMMDCoordinateConverter& Converter, UPhysicsAsset* PhysicsAsset,
    const bool bAllowWorldCollision, const FString& PhysicsBasePath, const FString& MeshName,
    TArray<FString>& Warnings)
{
    UEdGraph* AnimGraph = nullptr;
    UAnimGraphNode_Root* Root = nullptr;
    UAnimGraphNode_LinkedInputPose* InputPose = nullptr;
    UMMDPmxConstraintAnimGraphNode* Constraint = nullptr;
    UMMDSdefCorrectiveAnimGraphNode* Sdef = nullptr;
    if (!PreparePostProcessGraph(Blueprint, AnimGraph, Root, InputPose, Constraint, Sdef)) return false;

    const TArray<FMMDKawaiiChain> Chains = BuildKawaiiChains(Model, Skeleton, Converter);
    TArray<UAnimGraphNode_KawaiiPhysics*> KawaiiNodes;
    KawaiiNodes.Reserve(Chains.Num());
    for (const FMMDKawaiiChain& Chain : Chains)
    {
        FGraphNodeCreator<UAnimGraphNode_KawaiiPhysics> Creator(*AnimGraph);
        UAnimGraphNode_KawaiiPhysics* KawaiiNode = Creator.CreateNode();
        Creator.Finalize();
        if (!KawaiiNode) continue;
        FKawaiiNodeView View;
        if (!View.Bind(*KawaiiNode))
        {
            Warnings.Add(FString::Printf(TEXT("PhysicsRetargetWarning.IncompatibleKawaiiField: %s. Check the installed KawaiiPhysics version."),
                *View.InvalidField.ToString()));
            FBlueprintEditorUtils::RemoveNode(&Blueprint, KawaiiNode, true);
            return false;
        }
        PopulateKawaiiNode(*KawaiiNode, View, Model, Skeleton, Converter, Chain,
            PhysicsAsset, bAllowWorldCollision);
        BuildKawaiiConstraintsDataAsset(*KawaiiNode, View, Blueprint.TargetSkeleton,
            PhysicsBasePath, MeshName, Warnings);
        const FString RootName = Chain.RootBones.IsEmpty()
            ? TEXT("<invalid>") : Chain.RootBones[0].ToString();
        KawaiiNode->NodeComment = FString::Printf(
            TEXT("PMX Kawaii Chain | Root: %s | Roots: %d | Limits: %d | Constraints: %d"),
            *RootName, Chain.RootBones.Num(), Chain.EffectiveColliderIndices.Num(),
            View.BoneConstraints->Num() + View.BoneConstraintsData->Num());
        KawaiiNode->bCommentBubbleVisible = true;
        KawaiiNodes.Add(KawaiiNode);
    }
    if (KawaiiNodes.IsEmpty())
    {
        Warnings.Add(TEXT("Kawaii Physics was selected, but PMX contains no dynamic rigid-body chain"));
        return false;
    }

    TArray<UEdGraphNode*> PoseNodes;
    PoseNodes.Add(InputPose);
    PoseNodes.Add(Constraint);
    for (UAnimGraphNode_KawaiiPhysics* Node : KawaiiNodes) PoseNodes.Add(Node);
    PoseNodes.Add(Sdef);
    PoseNodes.Add(Root);
    for (UEdGraphNode* Node : PoseNodes)
    {
        if (!Node) continue;
        if (UEdGraphPin* Input = FindPosePin(*Node, EGPD_Input)) Input->BreakAllPinLinks();
        if (UEdGraphPin* Output = FindPosePin(*Node, EGPD_Output)) Output->BreakAllPinLinks();
    }

    const UEdGraphSchema* Schema = AnimGraph->GetSchema();
    UEdGraphPin* RootInput = FindPosePin(*Root, EGPD_Input);
    UEdGraphPin* InputOutput = FindPosePin(*InputPose, EGPD_Output);
    UEdGraphPin* ConstraintInput = FindPosePin(*Constraint, EGPD_Input);
    UEdGraphPin* ConstraintOutput = FindPosePin(*Constraint, EGPD_Output);
    UEdGraphPin* SdefInput = FindPosePin(*Sdef, EGPD_Input);
    UEdGraphPin* SdefOutput = FindPosePin(*Sdef, EGPD_Output);
    if (!Schema || !RootInput || !InputOutput || !ConstraintInput ||
        !ConstraintOutput || !SdefInput || !SdefOutput)
    {
        Warnings.Add(TEXT("PMX Kawaii post-process graph is missing one or more pose pins"));
        return false;
    }

    bool bConnected = Schema->TryCreateConnection(InputOutput, ConstraintInput) &&
        Schema->TryCreateConnection(ConstraintOutput, FindPosePin(*KawaiiNodes[0], EGPD_Input));
    for (int32 Index = 0; bConnected && Index + 1 < KawaiiNodes.Num(); ++Index)
    {
        bConnected = Schema->TryCreateConnection(
            FindPosePin(*KawaiiNodes[Index], EGPD_Output),
            FindPosePin(*KawaiiNodes[Index + 1], EGPD_Input));
    }
    if (bConnected)
    {
        bConnected = Schema->TryCreateConnection(
            FindPosePin(*KawaiiNodes.Last(), EGPD_Output), SdefInput) &&
            Schema->TryCreateConnection(SdefOutput, RootInput);
    }
    if (!bConnected)
    {
        Warnings.Add(TEXT("PMX Kawaii pose pins could not be connected"));
        return false;
    }

    const int32 NodeSpacing = 250;
    Sdef->NodePosX = Root->NodePosX - NodeSpacing;
    Sdef->NodePosY = Root->NodePosY;
    Constraint->NodePosX = Root->NodePosX - (KawaiiNodes.Num() + 3) * NodeSpacing;
    Constraint->NodePosY = Root->NodePosY;
    InputPose->NodePosX = Constraint->NodePosX - NodeSpacing;
    InputPose->NodePosY = Root->NodePosY;
    for (int32 Index = 0; Index < KawaiiNodes.Num(); ++Index)
    {
        KawaiiNodes[Index]->NodePosX = Root->NodePosX -
            (KawaiiNodes.Num() - Index + 1) * NodeSpacing;
        KawaiiNodes[Index]->NodePosY = Root->NodePosY + Index * 160;
    }

    // Keep one real comment node around the generated Kawaii chain.  Unlike
    // the per-node comment bubbles above, this gives the graph an actual
    // movable/resizable group and makes the generated region obvious in the
    // AnimGraph editor.
    UEdGraphNode_Comment* KawaiiGroupComment = nullptr;
    TArray<UEdGraphNode_Comment*> DuplicateComments;
    for (UEdGraphNode* Node : AnimGraph->Nodes)
    {
        UEdGraphNode_Comment* Comment = Cast<UEdGraphNode_Comment>(Node);
        if (!Comment || Comment->NodeComment != GeneratedKawaiiCommentText) continue;
        if (!KawaiiGroupComment)
        {
            KawaiiGroupComment = Comment;
        }
        else
        {
            DuplicateComments.Add(Comment);
        }
    }
    for (UEdGraphNode_Comment* Duplicate : DuplicateComments)
    {
        if (Duplicate) FBlueprintEditorUtils::RemoveNode(&Blueprint, Duplicate, true);
    }
    if (!KawaiiGroupComment)
    {
        FGraphNodeCreator<UEdGraphNode_Comment> Creator(*AnimGraph);
        KawaiiGroupComment = Creator.CreateNode();
        Creator.Finalize();
    }
    if (KawaiiGroupComment)
    {
        int32 MinX = MAX_int32;
        int32 MinY = MAX_int32;
        int32 MaxX = MIN_int32;
        int32 MaxY = MIN_int32;
        constexpr int32 FallbackNodeWidth = 220;
        constexpr int32 FallbackNodeHeight = 140;
        for (UAnimGraphNode_KawaiiPhysics* Node : KawaiiNodes)
        {
            if (!Node) continue;
            const int32 Width = Node->NodeWidth > 0 ? Node->NodeWidth : FallbackNodeWidth;
            const int32 Height = Node->NodeHeight > 0 ? Node->NodeHeight : FallbackNodeHeight;
            MinX = FMath::Min(MinX, Node->NodePosX);
            MinY = FMath::Min(MinY, Node->NodePosY);
            MaxX = FMath::Max(MaxX, Node->NodePosX + Width);
            MaxY = FMath::Max(MaxY, Node->NodePosY + Height);
        }
        constexpr int32 PaddingX = 90;
        constexpr int32 PaddingY = 80;
        KawaiiGroupComment->Modify();
        KawaiiGroupComment->NodeComment = GeneratedKawaiiCommentText;
        KawaiiGroupComment->FontSize = 20;
        KawaiiGroupComment->CommentColor = FLinearColor(0.90f, 0.25f, 0.65f, 1.0f);
        KawaiiGroupComment->MoveMode = ECommentBoxMode::GroupMovement;
        KawaiiGroupComment->NodePosX = MinX - PaddingX;
        KawaiiGroupComment->NodePosY = MinY - PaddingY;
        KawaiiGroupComment->NodeWidth = FMath::Max(400, MaxX - MinX + PaddingX * 2);
        KawaiiGroupComment->NodeHeight = FMath::Max(180, MaxY - MinY + PaddingY * 2);
        KawaiiGroupComment->ClearNodesUnderComment();
        for (UAnimGraphNode_KawaiiPhysics* Node : KawaiiNodes)
        {
            if (Node) KawaiiGroupComment->AddNodeUnderComment(Node);
        }
    }
    FBlueprintEditorUtils::MarkBlueprintAsStructurallyModified(&Blueprint);
    return true;
}

static UAnimBlueprint* FindOrCreateBlueprint(const FString& BasePath, const FString& AssetName,
    USkeleton& Skeleton, USkeletalMesh& Mesh, bool& bOutCreated, TArray<FString>& Warnings)
{
    const FString ObjectPath = BasePath / AssetName + TEXT(".") + AssetName;
    if (UAnimBlueprint* Existing = LoadObject<UAnimBlueprint>(nullptr, *ObjectPath, nullptr, LOAD_NoWarn))
    {
        bOutCreated = false;
        Existing->TargetSkeleton = &Skeleton;
        Existing->SetPreviewMesh(&Mesh);
        return Existing;
    }

    UPackage* Package = CreatePackage(*(BasePath / AssetName));
    UAnimBlueprint* Blueprint = nullptr;
    if (UAnimBlueprint* Template = LoadObject<UAnimBlueprint>(nullptr,
        TEXT("/VRM4U/Util/Actor/latest/ABP_PostProcessBase.ABP_PostProcessBase"), nullptr, LOAD_NoWarn))
    {
        Blueprint = Cast<UAnimBlueprint>(StaticDuplicateObject(
            Template, Package, *AssetName, RF_Public | RF_Standalone | RF_Transactional));
    }
    if (!Blueprint)
    {
        UAnimBlueprintFactory* Factory = NewObject<UAnimBlueprintFactory>();
        Factory->TargetSkeleton = &Skeleton;
        Factory->PreviewSkeletalMesh = &Mesh;
        Factory->ParentClass = UAnimInstance::StaticClass();
        Blueprint = Cast<UAnimBlueprint>(Factory->FactoryCreateNew(
            UAnimBlueprint::StaticClass(), Package, *AssetName,
            RF_Public | RF_Standalone | RF_Transactional, nullptr, GWarn));
    }
    if (!Blueprint) return nullptr;
    bOutCreated = true;
    Blueprint->TargetSkeleton = &Skeleton;
    Blueprint->SetPreviewMesh(&Mesh);
    return Blueprint;
}

#if WITH_DEV_AUTOMATION_TESTS
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMMDKawaiiHairAngleLimitTest,
    "MMD2Unreal.Physics.HairAngleLimit",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FMMDKawaiiHairAngleLimitTest::RunTest(const FString& Parameters)
{
    using namespace MMD;

    FMMDNormalizedBone EnglishHair;
    EnglishHair.SourceNameEN = TEXT("SideHAIR_01");
    TestTrue(TEXT("English hair token is case-insensitive"), IsHairKawaiiBone(EnglishHair));
    FMMDNormalizedBone JapaneseHair;
    JapaneseHair.SourceNameJP = TEXT("前髪");
    TestTrue(TEXT("Japanese hair token is recognized"), IsHairKawaiiBone(JapaneseHair));
    FMMDNormalizedBone NonHair;
    NonHair.AssetName = TEXT("ribbon_01");
    TestFalse(TEXT("Non-hair name is not matched"), IsHairKawaiiBone(NonHair));

    FMMDPmxModel Model;
    FMMDNormalizedSkeleton HairSkeleton;
    FMMDNormalizedBone& Head = HairSkeleton.Bones.AddDefaulted_GetRef();
    Head.AssetName = TEXT("head");
    Head.ParentIndex = INDEX_NONE;
    FMMDNormalizedBone& HairRoot = HairSkeleton.Bones.AddDefaulted_GetRef();
    HairRoot.AssetName = TEXT("front_strand_root");
    HairRoot.SourceNameJP = TEXT("前髪");
    HairRoot.ParentIndex = 0;
    FMMDNormalizedBone& HairTip = HairSkeleton.Bones.AddDefaulted_GetRef();
    HairTip.AssetName = TEXT("front_strand_tip");
    HairTip.ParentIndex = 1;
    HairSkeleton.SourceToNormalized = { 0, 1, 2 };

    for (int32 BoneIndex : { 1, 2 })
    {
        FMMDPmxRigidBody& Body = Model.RigidBodies.AddDefaulted_GetRef();
        Body.BoneIndex = BoneIndex;
        Body.PhysicsMode = 1;
        Body.Shape = EPmxRigidBodyShape::Sphere;
        Body.Size = FVector3f(1.0f);
    }
    FMMDPmxJoint& Joint = Model.Joints.AddDefaulted_GetRef();
    Joint.RigidBodyA = 0;
    Joint.RigidBodyB = 1;
    Joint.RotationMin = FVector3f(-FMath::DegreesToRadians(30.0f), 0.0f, 0.0f);
    Joint.RotationMax = FVector3f(FMath::DegreesToRadians(30.0f), 0.0f, 0.0f);

    const FMMDCoordinateConverter Converter;
    TArray<FMMDKawaiiChain> HairChains = BuildKawaiiChains(Model, HairSkeleton, Converter);
    TestEqual(TEXT("Hair fixture produces one chain"), HairChains.Num(), 1);
    if (HairChains.Num() != 1) return false;
    TestTrue(TEXT("Hair chain records unlimited-angle override"), HairChains[0].bForceUnlimitedAngle);
    TestTrue(TEXT("Hair fixture still preserves source angular profile"),
        HairChains[0].LimitAngleDegrees > 0.0f);

    UAnimBlueprint* Blueprint = NewObject<UAnimBlueprint>();
    Blueprint->TargetSkeleton = NewObject<USkeleton>();
    UEdGraph* Graph = NewObject<UEdGraph>(Blueprint);
    Graph->Schema = UAnimationGraphSchema::StaticClass();
    Blueprint->FunctionGraphs.Add(Graph);
    FGraphNodeCreator<UAnimGraphNode_KawaiiPhysics> Creator(*Graph);
    UAnimGraphNode_KawaiiPhysics* Node = Creator.CreateNode();
    Creator.Finalize();
    FKawaiiNodeView View;
    if (!TestTrue(TEXT("Installed KawaiiPhysics layout is supported"), View.Bind(*Node)))
    {
        AddError(View.InvalidField.ToString());
        return false;
    }
    UPhysicsAsset* Limits = NewObject<UPhysicsAsset>();
    PopulateKawaiiNode(*Node, View, Model, HairSkeleton, Converter, HairChains[0], Limits, true);
    TestTrue(TEXT("The physics asset reaches the loaded node"), *View.PhysicsAssetForLimits == Limits);
    TestTrue(TEXT("World collision is enabled"), *View.bAllowWorldCollision);
    TestTrue(TEXT("Gravity is written in world space"),
        *View.bUseWorldSpaceGravity && !*View.bUseLegacyGravity && *View.Gravity == FVector(0, 0, -150));
    TestEqual(TEXT("Radius curve retains both keys"), View.RadiusCurveData->GetRichCurve()->GetNumKeys(), 2);
    TestTrue(TEXT("Hair chain writes Angle Limit 0"),
        FMath::IsNearlyZero(*View.LimitAngle));

    FMMDNormalizedSkeleton ClothSkeleton = HairSkeleton;
    ClothSkeleton.Bones[1].SourceNameJP = TEXT("布根");
    ClothSkeleton.Bones[1].SourceNameEN = TEXT("cloth_root");
    ClothSkeleton.Bones[1].AssetName = TEXT("cloth_root");
    ClothSkeleton.Bones[2].SourceNameJP = TEXT("布先");
    ClothSkeleton.Bones[2].SourceNameEN = TEXT("cloth_tip");
    ClothSkeleton.Bones[2].AssetName = TEXT("cloth_tip");
    TArray<FMMDKawaiiChain> ClothChains = BuildKawaiiChains(Model, ClothSkeleton, Converter);
    TestEqual(TEXT("Control cloth fixture produces one chain"), ClothChains.Num(), 1);
    if (ClothChains.Num() != 1) return false;
    TestFalse(TEXT("Non-hair chain keeps normal angular profile"), ClothChains[0].bForceUnlimitedAngle);
    PopulateKawaiiNode(*Node, View, Model, ClothSkeleton, Converter, ClothChains[0], nullptr, false);
    TestFalse(TEXT("World collision can be disabled again"), *View.bAllowWorldCollision);
    TestTrue(TEXT("Non-hair chain keeps generated angle limit"),
        FMath::IsNearlyEqual(*View.LimitAngle, 86.25f, 0.01f));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMMDKawaiiSkirtConstraintsTest,
    "MMD2Unreal.Physics.SkirtConstraints",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FMMDKawaiiSkirtConstraintsTest::RunTest(const FString& Parameters)
{
    using namespace MMD;
    FMMDPmxModel Model;
    FMMDNormalizedSkeleton Skeleton;
    Skeleton.Bones.AddDefaulted_GetRef().AssetName = TEXT("waist");
    Skeleton.SourceToNormalized.Add(0);
    const FVector3f Directions[] = {
        FVector3f(1, 0, 0), FVector3f(0, 0, 1), FVector3f(-1, 0, 0), FVector3f(0, 0, -1) };
    for (int32 Panel = 0; Panel < 4; ++Panel)
    {
        for (int32 Depth = 0; Depth < 3; ++Depth)
        {
            const int32 Index = Skeleton.Bones.Num();
            FMMDNormalizedBone& Bone = Skeleton.Bones.AddDefaulted_GetRef();
            Bone.AssetName = FName(*FString::Printf(TEXT("skirt_%d_%d"), Panel, Depth));
            Bone.ParentIndex = Depth == 0 ? 0 : Index - 1;
            Bone.SourcePosition = Directions[Panel] * 10.0f + FVector3f(0, -Depth * 2.0f, 0);
            Skeleton.SourceToNormalized.Add(Index);
            FMMDPmxRigidBody& Body = Model.RigidBodies.AddDefaulted_GetRef();
            Body.BoneIndex = Index;
            Body.PhysicsMode = 1;
            Body.Shape = EPmxRigidBodyShape::Sphere;
            Body.Size = FVector3f(1.0f + Panel * 0.1f);
        }
    }
    const FMMDCoordinateConverter Converter;
    TArray<FMMDKawaiiChain> Chains = BuildKawaiiChains(Model, Skeleton, Converter);
    TestEqual(TEXT("Different panel radii still produce one skirt node"), Chains.Num(), 1);
    if (Chains.Num() != 1) return false;
    TestEqual(TEXT("All four roots retained"), Chains[0].RootBones.Num(), 4);
    TestEqual(TEXT("Two complete rings, excluding kinematic roots"), Chains[0].SkirtConstraintPairs.Num(), 8);
    TMap<int32, int32> Degree;
    for (const FIntPoint& Pair : Chains[0].SkirtConstraintPairs)
    {
        ++Degree.FindOrAdd(Pair.X);
        ++Degree.FindOrAdd(Pair.Y);
        TestTrue(TEXT("Pairs connect matching non-root depths"),
            (Pair.X - 1) % 3 > 0 && (Pair.X - 1) % 3 == (Pair.Y - 1) % 3);
    }
    for (const TPair<int32, int32>& Entry : Degree)
        TestEqual(TEXT("Each ring bone has two neighbors, including wraparound"), Entry.Value, 2);

    // Exercise the actual node and native DataAsset conversion, including reuse.
    UAnimBlueprint* Blueprint = NewObject<UAnimBlueprint>();
    Blueprint->TargetSkeleton = NewObject<USkeleton>();
    UEdGraph* Graph = NewObject<UEdGraph>(Blueprint);
    Graph->Schema = UAnimationGraphSchema::StaticClass();
    Blueprint->FunctionGraphs.Add(Graph);
    FGraphNodeCreator<UAnimGraphNode_KawaiiPhysics> Creator(*Graph);
    UAnimGraphNode_KawaiiPhysics* Node = Creator.CreateNode();
    Creator.Finalize();
    FKawaiiNodeView View;
    if (!TestTrue(TEXT("Installed KawaiiPhysics layout is supported"), View.Bind(*Node)))
    {
        AddError(View.InvalidField.ToString());
        return false;
    }
    PopulateKawaiiNode(*Node, View, Model, Skeleton, Converter, Chains[0], nullptr, false);
    TestEqual(TEXT("Inferred links reach the native node"), View.BoneConstraints->Num(), 8);
    const FString TestPath = TEXT("/Game/__MMDKawaiiTest_") + FGuid::NewGuid().ToString(EGuidFormats::Digits);
    TArray<FString> Warnings;
    BuildKawaiiConstraintsDataAsset(*Node, View, Blueprint->TargetSkeleton, TestPath, TEXT("Skirt"), Warnings);
    UKawaiiPhysicsBoneConstraintsDataAsset* Asset = *View.BoneConstraintsDataAsset;
    TestNotNull(TEXT("Native constraint DataAsset is bound"), Asset);
    if (Asset)
    {
        TestEqual(TEXT("DataAsset generates all eight runtime constraints"), Asset->GenerateBoneConstraints().Num(), 8);
        TestTrue(TEXT("No duplicate inline constraints"), View.BoneConstraints->IsEmpty());
        PopulateKawaiiNode(*Node, View, Model, Skeleton, Converter, Chains[0], nullptr, false);
        BuildKawaiiConstraintsDataAsset(*Node, View, Blueprint->TargetSkeleton, TestPath, TEXT("Skirt"), Warnings);
        TestTrue(TEXT("Rebuild reuses the same asset"), *View.BoneConstraintsDataAsset == Asset);
        TestEqual(TEXT("Rebuild replaces rather than appends"), Asset->BoneConstraintsData.Num(), 8);
        FAssetRegistryModule::AssetDeleted(Asset);
        Asset->GetOutermost()->SetDirtyFlag(false);
        Asset->ClearFlags(RF_Public | RF_Standalone);
    }
    TestTrue(TEXT("Constraint asset creation has no warnings"), Warnings.IsEmpty());

    FMMDNormalizedSkeleton OpenSkirt = Skeleton;
    for (int32 Index = 1; Index < OpenSkirt.Bones.Num(); ++Index)
        OpenSkirt.Bones[Index].SourcePosition.Z += 30.0f;
    TestEqual(TEXT("Open panels are not forcibly closed"), BuildKawaiiChains(Model, OpenSkirt, Converter).Num(), 4);
    for (int32 Index = 1; Index < Skeleton.Bones.Num(); ++Index)
        Skeleton.Bones[Index].AssetName = FName(*FString::Printf(TEXT("cloth_%d"), Index));
    TestEqual(TEXT("Unnamed chains without joints are not guessed"), BuildKawaiiChains(Model, Skeleton, Converter).Num(), 4);

    // Authored joints work without skirt names and are independent of profiles.
    for (int32 Panel = 0; Panel < 4; ++Panel)
    {
        FMMDPmxJoint& Joint = Model.Joints.AddDefaulted_GetRef();
        Joint.RigidBodyA = Panel * 3 + 1;
        Joint.RigidBodyB = ((Panel + 1) % 4) * 3 + 1;
    }
    Chains = BuildKawaiiChains(Model, Skeleton, Converter);
    TestEqual(TEXT("Authored cross-panel joints merge all panels"), Chains.Num(), 1);
    if (Chains.Num() != 1) return false;
    TestTrue(TEXT("Authored topology does not receive guessed links"), Chains[0].SkirtConstraintPairs.IsEmpty());
    FMMDPmxJoint DuplicateJoint = Model.Joints[0];
    Swap(DuplicateJoint.RigidBodyA, DuplicateJoint.RigidBodyB);
    Model.Joints.Add(DuplicateJoint);
    PopulateKawaiiNode(*Node, View, Model, Skeleton, Converter, Chains[0], nullptr, false);
    TestEqual(TEXT("Duplicate reversed joints yield one constraint per bone pair"), View.BoneConstraints->Num(), 4);
    Skeleton.Bones.AddDefaulted_GetRef().AssetName = TEXT("other_attachment");
    Skeleton.Bones[10].ParentIndex = Skeleton.Bones.Num() - 1;
    TestEqual(TEXT("Joints never merge different animated parents"), BuildKawaiiChains(Model, Skeleton, Converter).Num(), 2);
    return true;
}
#endif

static UPhysicsAsset* FindAggregatePhysicsAssetForPostRebuild(
    const FString& PhysicsBasePath, const FString& MeshName)
{
    const FString AssetName = TEXT("PA_") + MeshName + TEXT("_ALL");
    const FString PackageName = PhysicsBasePath / TEXT("Phy") / AssetName;
    const FString ObjectPath = PackageName + TEXT(".") + AssetName;
    return LoadObject<UPhysicsAsset>(nullptr, *ObjectPath, nullptr, LOAD_NoWarn);
}

}

UAnimBlueprint* FMMDPmxPostProcessBuilder::Build(const MMD::FMMDPmxModel& Model,
    const MMD::FMMDNormalizedSkeleton& Skeleton, const MMD::FMMDCoordinateConverter& Converter,
    USkeletalMesh& Mesh, const FString& RigPath, const FString& PhysicsBasePath, const FString& MeshName,
    bool bEnablePhysics, bool bAllowWorldCollision,
    TArray<FString>& Warnings)
{
    bool bOverwritePhysicsAsset = true;
    bool bOverwritePostProcessAnimBlueprint = true;
    const bool bSelectiveReimport = UMMDPmxFactory::GetActiveReimportAssetSelection(
        bOverwritePhysicsAsset, bOverwritePostProcessAnimBlueprint);

    const bool bBuildPhysicsAsset = bEnablePhysics &&
        (!bSelectiveReimport || bOverwritePhysicsAsset);
    const bool bBuildPostProcessAnimBlueprint =
        !bSelectiveReimport || bOverwritePostProcessAnimBlueprint;

    // Reimport checkboxes are asset boundaries. If neither PhysicsAsset nor
    // Post Process AnimBP was selected, this builder must not inspect, mutate,
    // compile, recreate or rebind either asset domain.
    if (!bBuildPhysicsAsset && !bBuildPostProcessAnimBlueprint)
    {
        return nullptr;
    }

    UPhysicsAsset* DefaultPhysicsAsset = nullptr;
    if (bBuildPhysicsAsset)
    {
        AddKawaiiConversionWarnings(Model, Skeleton, Warnings);
        DefaultPhysicsAsset = BuildPmxPhysicsAssets(
            Model, Skeleton, Converter, Mesh, PhysicsBasePath, MeshName, Warnings);
    }

    // Physics-only Reimport stops here. In particular, do not load, normalize
    // or compile ABP_Post when its checkbox is not selected.
    if (!bBuildPostProcessAnimBlueprint)
    {
        return nullptr;
    }

    USkeleton* TargetSkeleton = Mesh.GetSkeleton();
    if (!TargetSkeleton) return nullptr;

    bool bCreated = false;
    UAnimBlueprint* Blueprint = FindOrCreateBlueprint(
        RigPath, TEXT("ABP_Post_") + MeshName, *TargetSkeleton, Mesh, bCreated, Warnings);
    if (!Blueprint)
    {
        Warnings.Add(TEXT("Unable to create PMX post-process AnimBlueprint"));
        return nullptr;
    }

    UEdGraph* AnimGraph = FindAnimGraph(*Blueprint);
    if (!AnimGraph)
    {
        Warnings.Add(TEXT("PMX post-process AnimBlueprint has no AnimGraph"));
        return nullptr;
    }
    bool bUnusedCreated = false;
    UMMDPmxConstraintAnimGraphNode* Constraint =
        FindOrCreateNode<UMMDPmxConstraintAnimGraphNode>(*AnimGraph, bUnusedCreated);
    if (!Constraint)
    {
        Warnings.Add(TEXT("Unable to create native PMX constraint AnimGraph node"));
        return nullptr;
    }
    PopulateConstraintNode(*Constraint, Skeleton);

    if (bEnablePhysics)
    {
        AddKawaiiConversionWarnings(Model, Skeleton, Warnings);
        UPhysicsAsset* PhysicsAsset = DefaultPhysicsAsset;
        if (!PhysicsAsset && bSelectiveReimport && !bOverwritePhysicsAsset)
        {
            // Post-only Reimport reads the existing PhysicsAsset as an input;
            // it never rebuilds, renames or otherwise mutates that asset.
            PhysicsAsset = FindAggregatePhysicsAssetForPostRebuild(
                PhysicsBasePath, MeshName);
            if (!PhysicsAsset)
            {
                // The mesh association is also an existing-asset boundary.
                // Projects may intentionally use a renamed or hand-authored
                // PhysicsAsset instead of the generated `_ALL` convention.
                PhysicsAsset = Mesh.GetPhysicsAsset();
            }
            if (!PhysicsAsset)
            {
                Warnings.Add(TEXT("PhysicsRetargetWarning.PreservedPhysicsAssetUnavailable: Post Process was selected without PhysicsAsset, but neither the existing aggregate PhysicsAsset nor the mesh-associated PhysicsAsset could be found"));
            }
        }
        if (!WireKawaiiGeneratedNodes(*Blueprint, Model, Skeleton, Converter,
            PhysicsAsset, bAllowWorldCollision, PhysicsBasePath, MeshName, Warnings))
        {
            Warnings.Add(TEXT("PhysicsRetargetWarning.KawaiiGraphUnavailable: KawaiiPhysics was selected, but no connected Kawaii node graph was generated"));
            if (!WireConstraintOnlyGeneratedNodes(*Blueprint, Warnings))
            {
                Warnings.Add(TEXT("PMX post-process fallback graph could not be connected"));
                return nullptr;
            }
        }
    }
    else
    {
        if (!WireConstraintOnlyGeneratedNodes(*Blueprint, Warnings))
        {
            Warnings.Add(TEXT("PMX post-process nodes could not be connected as Input Pose -> PMX IK/Grant -> SDEF Corrective -> Output Pose"));
            return nullptr;
        }
    }

    FKismetEditorUtilities::CompileBlueprint(Blueprint);
    Blueprint->MarkPackageDirty();
    if (bCreated) FAssetRegistryModule::AssetCreated(Blueprint);
    UAnimBlueprintGeneratedClass* GeneratedClass =
        Cast<UAnimBlueprintGeneratedClass>(Blueprint->GeneratedClass);
    if (!GeneratedClass || Blueprint->Status == BS_Error)
    {
        Warnings.Add(TEXT("PMX post-process AnimBlueprint compilation did not produce a usable generated class"));
        return nullptr;
    }
    Mesh.SetPostProcessAnimBlueprint(GeneratedClass);
    Mesh.MarkPackageDirty();
    if (DefaultPhysicsAsset)
    {
        // Blueprint compilation and skeletal-mesh async property access can
        // refresh the mesh property bag. Restore the aggregate after all graph
        // work so the imported mesh and every Kawaii node share `_ALL`.
        Mesh.SetPhysicsAsset(DefaultPhysicsAsset);
        Mesh.MarkPackageDirty();
    }
    return Blueprint;
}