#include "Import/MMDPmxRetargetSkeleton.h"

#include "Import/MMDImportData.h"
#include "PMX/MMDPmxTypes.h"
#include "ReferenceSkeleton.h"

namespace MMDPmxRetargetSkeleton
{
namespace
{
bool IsDescendantOrSelf(const FReferenceSkeleton& Skeleton, int32 Ancestor, int32 Bone)
{
    if (Ancestor == INDEX_NONE) return false;
    while (Bone != INDEX_NONE)
    {
        if (Bone == Ancestor) return true;
        Bone = Skeleton.GetParentIndex(Bone);
    }
    return false;
}

int32 FindDeform(const UMMDPmxImportData& ImportData, const FReferenceSkeleton& Skeleton,
    EMMDBoneSemantic Semantic, EMMDSide Side)
{
    for (const FMMDImportedBone& Bone : ImportData.Bones)
    {
        const FMMDBoneSemanticInfo& Info = Bone.SemanticMapping.Semantic;
        if (Info.Semantic == Semantic && Info.Side == Side && Info.Role == EMMDBoneRole::Deform)
        {
            const int32 Index = Skeleton.FindBoneIndex(Bone.AssetName);
            if (Index != INDEX_NONE) return Index;
        }
    }
    return INDEX_NONE;
}
}

FName FindSharedBodyRoot(const UMMDPmxImportData& ImportData, const FReferenceSkeleton& Skeleton)
{
    const int32 Required[] = {
        FindDeform(ImportData, Skeleton, EMMDBoneSemantic::Spine, EMMDSide::Center),
        FindDeform(ImportData, Skeleton, EMMDBoneSemantic::UpperLeg, EMMDSide::Left),
        FindDeform(ImportData, Skeleton, EMMDBoneSemantic::UpperLeg, EMMDSide::Right)};
    for (const int32 Bone : Required)
        if (Bone == INDEX_NONE) return NAME_None;

    // Center carries the body's animation in the MMD control hierarchy. A
    // lower-body pelvis is only valid if it really contains the spine too.
    // Never accept the first Pelvis semantic as an unchecked fallback.
    FName Best = NAME_None;
    int32 BestPriority = MAX_int32;
    int32 BestDepth = INDEX_NONE;
    for (const FMMDImportedBone& Bone : ImportData.Bones)
    {
        const FMMDBoneSemanticInfo& Info = Bone.SemanticMapping.Semantic;
        if (Info.Side != EMMDSide::Center || Info.Role != EMMDBoneRole::Deform) continue;
        const int32 Priority = Info.Semantic == EMMDBoneSemantic::Center ? 0
            : Info.Semantic == EMMDBoneSemantic::Groove ? 1
            : Info.Semantic == EMMDBoneSemantic::Pelvis ? 2 : MAX_int32;
        if (Priority == MAX_int32) continue;
        const int32 Candidate = Skeleton.FindBoneIndex(Bone.AssetName);
        bool bContainsBody = Candidate != INDEX_NONE;
        for (const int32 RequiredBone : Required)
            bContainsBody &= IsDescendantOrSelf(Skeleton, Candidate, RequiredBone);
        if (!bContainsBody) continue;

        int32 Depth = 0;
        for (int32 Parent = Candidate; Parent != INDEX_NONE; Parent = Skeleton.GetParentIndex(Parent))
            ++Depth;
        if (Priority < BestPriority || (Priority == BestPriority && Depth > BestDepth))
        {
            Best = Bone.AssetName;
            BestPriority = Priority;
            BestDepth = Depth;
        }
    }
    return Best;
}

bool FindVirtualWaistBranches(const UMMDPmxImportData& ImportData,
    const FReferenceSkeleton& Skeleton, FName BodyRoot, FName& OutUpperBody, FName& OutLowerBody)
{
    OutUpperBody = OutLowerBody = NAME_None;
    const int32 Root = Skeleton.FindBoneIndex(BodyRoot);
    const int32 Upper = FindDeform(ImportData, Skeleton, EMMDBoneSemantic::Spine, EMMDSide::Center);
    const int32 LeftLeg = FindDeform(ImportData, Skeleton, EMMDBoneSemantic::UpperLeg, EMMDSide::Left);
    const int32 RightLeg = FindDeform(ImportData, Skeleton, EMMDBoneSemantic::UpperLeg, EMMDSide::Right);
    if (Upper == Root || !IsDescendantOrSelf(Skeleton, Root, Upper) ||
        LeftLeg == INDEX_NONE || RightLeg == INDEX_NONE) return false;
    int32 BestDepth = INDEX_NONE;
    for (const FMMDImportedBone& Bone : ImportData.Bones)
    {
        const FMMDBoneSemanticInfo& Info = Bone.SemanticMapping.Semantic;
        if (Info.Semantic != EMMDBoneSemantic::Pelvis || Info.Side != EMMDSide::Center ||
            Info.Role != EMMDBoneRole::Deform) continue;
        const int32 Lower = Skeleton.FindBoneIndex(Bone.AssetName);
        if (Lower == Root || !IsDescendantOrSelf(Skeleton, Root, Lower) ||
            !IsDescendantOrSelf(Skeleton, Lower, LeftLeg) ||
            !IsDescendantOrSelf(Skeleton, Lower, RightLeg) ||
            IsDescendantOrSelf(Skeleton, Lower, Upper) || IsDescendantOrSelf(Skeleton, Upper, Lower)) continue;
        int32 Depth = 0;
        for (int32 Parent = Lower; Parent != INDEX_NONE; Parent = Skeleton.GetParentIndex(Parent)) ++Depth;
        if (Depth > BestDepth)
        {
            BestDepth = Depth;
            OutLowerBody = Bone.AssetName;
        }
    }
    if (OutLowerBody == NAME_None) return false;
    OutUpperBody = Skeleton.GetBoneName(Upper);
    return true;
}

TArray<FName> GetBodyDescendants(const FReferenceSkeleton& Skeleton, FName BodyRoot)
{
    TArray<FName> Result;
    const int32 Root = Skeleton.FindBoneIndex(BodyRoot);
    for (int32 Bone = 0; Bone < Skeleton.GetNum(); ++Bone)
        if (Bone != Root && IsDescendantOrSelf(Skeleton, Root, Bone))
            Result.Add(Skeleton.GetBoneName(Bone));
    return Result;
}

bool BuildAuthoringIkTargets(const UMMDPmxImportData& ImportData,
    const FReferenceSkeleton& Skeleton, TArray<FAuthoringIkTarget>& OutTargets)
{
    OutTargets.Reset();
    for (const FMMDImportedBone& Bone : ImportData.Bones)
    {
        const FMMDBoneSemanticInfo& Info = Bone.SemanticMapping.Semantic;
        if (Info.Role != EMMDBoneRole::IK ||
            (Info.Semantic != EMMDBoneSemantic::Foot && Info.Semantic != EMMDBoneSemantic::Toe) ||
            (Info.Side != EMMDSide::Left && Info.Side != EMMDSide::Right)) continue;

        // Only actual PMX IK constraints are bridged. An IK-looking helper name
        // without the PMX flag is not a controller that Post will evaluate.
        if (!EnumHasAnyFlags(static_cast<MMD::EPmxBoneFlags>(Bone.BoneFlags), MMD::EPmxBoneFlags::IK))
            continue;
        if (!ImportData.Bones.IsValidIndex(Bone.IkTargetIndex) || Bone.IkLinks.IsEmpty())
        {
            OutTargets.Reset();
            return false;
        }

        // Import metadata indices belong to ImportData.Bones, not the mesh's
        // reordered reference skeleton. Resolve every index through AssetName.
        const FName Effector = ImportData.Bones[Bone.IkTargetIndex].AssetName;
        const int32 EffectorIndex = Skeleton.FindBoneIndex(Effector);
        if (EffectorIndex == INDEX_NONE || Skeleton.FindBoneIndex(Bone.AssetName) == INDEX_NONE ||
            Effector == Bone.AssetName)
        {
            OutTargets.Reset();
            return false;
        }
        for (const FMMDImportedIkLink& Link : Bone.IkLinks)
        {
            const int32 LinkIndex = ImportData.Bones.IsValidIndex(Link.BoneIndex)
                ? Skeleton.FindBoneIndex(ImportData.Bones[Link.BoneIndex].AssetName) : INDEX_NONE;
            if (LinkIndex == EffectorIndex || !IsDescendantOrSelf(Skeleton, LinkIndex, EffectorIndex))
            {
                OutTargets.Reset();
                return false;
            }
        }
        const TCHAR* SidePrefix = Info.Side == EMMDSide::Left ? TEXT("Left") : TEXT("Right");
        const FName AnchorChain(*(FString(SidePrefix) + TEXT("Leg")));
        const FName TargetChain(*(FString(SidePrefix) +
            (Info.Semantic == EMMDBoneSemantic::Foot ? TEXT("Leg") : TEXT("Toe"))));
        OutTargets.Add({Effector, Bone.AssetName, TargetChain, AnchorChain});
    }
    return true;
}
}
