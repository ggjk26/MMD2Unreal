#include "Import/MMDPmxMeshFinalization.h"

#include "Animation/Skeleton.h"
#include "Components/SkinnedMeshComponent.h"
#include "Engine/SkeletalMesh.h"
#include "MMD2UnrealCoreModule.h"
#include "ReferenceSkeleton.h"
#include "UObject/UObjectIterator.h"

namespace
{
bool RefreshReimportBoneContract(USkeletalMesh& Mesh)
{
    USkeleton* Skeleton = Mesh.GetSkeleton();
    const FReferenceSkeleton& MeshReference = Mesh.GetRefSkeleton();
    if (!Skeleton || MeshReference.GetRawBoneNum() <= 0)
    {
        UE_LOG(LogMMD2Unreal, Error,
            TEXT("[ReimportBoundary] Cannot finalize bone contract for '%s': missing Skeleton or reference bones"),
            *Mesh.GetPathName());
        return false;
    }

    const FReferenceSkeleton& SkeletonReference = Skeleton->GetReferenceSkeleton();
    bool bReferencePoseMismatch = false;
    constexpr float TransformTolerance = 0.001f;
    for (int32 MeshBoneIndex = 0; MeshBoneIndex < MeshReference.GetRawBoneNum(); ++MeshBoneIndex)
    {
        const FName BoneName = MeshReference.GetBoneName(MeshBoneIndex);
        const int32 SkeletonBoneIndex = SkeletonReference.FindBoneIndex(BoneName);
        if (SkeletonBoneIndex == INDEX_NONE)
        {
            UE_LOG(LogMMD2Unreal, Error,
                TEXT("[ReimportBoundary] Canonical Skeleton '%s' is missing mesh bone '%s' after core Reimport"),
                *Skeleton->GetPathName(), *BoneName.ToString());
            return false;
        }

        const TArray<FTransform>& MeshPose = MeshReference.GetRefBonePose();
        const TArray<FTransform>& SkeletonPose = SkeletonReference.GetRefBonePose();
        if (!MeshPose.IsValidIndex(MeshBoneIndex) ||
            !SkeletonPose.IsValidIndex(SkeletonBoneIndex))
        {
            UE_LOG(LogMMD2Unreal, Error,
                TEXT("[ReimportBoundary] Reference pose arrays are incomplete for bone '%s'"),
                *BoneName.ToString());
            return false;
        }
        if (!MeshPose[MeshBoneIndex].Equals(
            SkeletonPose[SkeletonBoneIndex], TransformTolerance))
        {
            bReferencePoseMismatch = true;
        }
    }

    if (bReferencePoseMismatch)
    {
        Skeleton->Modify();
        Skeleton->UpdateReferencePoseFromMesh(&Mesh);
        Skeleton->MarkPackageDirty();
        UE_LOG(LogMMD2Unreal, Display,
            TEXT("[ReimportBoundary] Synchronized canonical Skeleton reference pose from '%s'"),
            *Mesh.GetPathName());
    }

    // UE's cached RefBasesInvMatrix can remain allocated across an in-place
    // Reimport. CalculateInvRefMatrices only guarantees a fresh allocation when
    // the cache shape changes, so same-count reference-pose or bone-order
    // changes can otherwise keep inverse bind matrices from the previous mesh.
    // Native GPU skinning consumes this array.
    const int32 PreviousInverseBindCount = Mesh.GetRefBasesInvMatrix().Num();
    Mesh.GetRefBasesInvMatrix().Reset();
    Mesh.CalculateInvRefMatrices();
    const int32 ExpectedInverseBindCount = MeshReference.GetRawBoneNum();
    if (Mesh.GetRefBasesInvMatrix().Num() != ExpectedInverseBindCount)
    {
        UE_LOG(LogMMD2Unreal, Error,
            TEXT("[ReimportBoundary] Inverse-bind rebuild failed for '%s': expected=%d actual=%d"),
            *Mesh.GetPathName(), ExpectedInverseBindCount,
            Mesh.GetRefBasesInvMatrix().Num());
        return false;
    }

    Skeleton->RebuildLinkup(&Mesh);
    UE_LOG(LogMMD2Unreal, Display,
        TEXT("[ReimportBoundary] Rebuilt inverse-bind/linkup contract for '%s': bones=%d oldInvBind=%d newInvBind=%d poseSync=%d"),
        *Mesh.GetPathName(), ExpectedInverseBindCount,
        PreviousInverseBindCount, Mesh.GetRefBasesInvMatrix().Num(),
        bReferencePoseMismatch ? 1 : 0);
    return true;
}

void RefreshLiveComponents(USkeletalMesh& Mesh)
{
    for (TObjectIterator<USkinnedMeshComponent> It; It; ++It)
    {
        USkinnedMeshComponent* Component = *It;
        if (!Component ||
            Component->IsTemplate() ||
            Component->GetSkinnedAsset() != &Mesh)
        {
            continue;
        }

        // A core Reimport can replace FReferenceSkeleton, LOD bone maps and the
        // vertex weights without replacing the USkeletalMesh UObject.
        // MarkRenderStateDirty alone leaves the component's BoneContainer and
        // component-space pose cached against the previous contract.
        // UE5.8's public SetSkinnedAssetAndUpdate path is the
        // supported way to reinitialize the animation tree and pose even when
        // the asset UObject identity itself is unchanged.
        Component->SetSkinnedAssetAndUpdate(&Mesh, true);
        Component->MarkRenderStateDirty();
    }
}

}

bool FMMDPmxMeshFinalization::RefreshAfterReimport(USkeletalMesh& Mesh)
{
    if (!RefreshReimportBoneContract(Mesh))
    {
        return false;
    }
    RefreshLiveComponents(Mesh);
    return true;
}
