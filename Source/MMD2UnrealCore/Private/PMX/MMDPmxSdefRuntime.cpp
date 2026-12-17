#include "PMX/MMDPmxSdefRuntime.h"

#include "Animation/AnimInstanceProxy.h"
#include "AnimationRuntime.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/SkeletalMesh.h"
#include "PMX/MMDPmxSdefBake.h"

void FAnimNode_MMDSdefCorrective::Initialize_AnyThread(
    const FAnimationInitializeContext& Context)
{
    SourcePose.Initialize(Context);
    CachedPairs.Reset();
    OwnedCurves.Reset();
    bRecipeValid = false;
}

void FAnimNode_MMDSdefCorrective::CacheBones_AnyThread(
    const FAnimationCacheBonesContext& Context)
{
    SourcePose.CacheBones(Context);
    CachedPairs.Reset();
    OwnedCurves.Reset();
    bRecipeValid = false;

    if (!Context.AnimInstanceProxy)
    {
        return;
    }

    USkeletalMeshComponent* Component =
        Context.AnimInstanceProxy->GetSkelMeshComponent();
    USkeletalMesh* Mesh = Component ? Component->GetSkeletalMeshAsset() : nullptr;
    const UMMDPmxSdefRuntimeData* Data = Mesh
        ? Cast<UMMDPmxSdefRuntimeData>(
            Mesh->GetAssetUserDataOfClass(UMMDPmxSdefRuntimeData::StaticClass()))
        : nullptr;
    if (!Data || !Data->IsCompatible())
    {
        return;
    }

    const FBoneContainer& BoneContainer =
        Context.AnimInstanceProxy->GetRequiredBones();
    const FReferenceSkeleton& ReferenceSkeleton =
        BoneContainer.GetReferenceSkeleton();

    OwnedCurves = Data->OwnedMorphs;
    TMap<FName, int32> OwnedIndices;
    for (int32 Index = 0; Index < OwnedCurves.Num(); ++Index)
        OwnedIndices.Add(OwnedCurves[Index], Index);
    CachedPairs.Reserve(Data->Pairs.Num());
    for (const FMMDPmxSdefRuntimePair& Pair : Data->Pairs)
    {
        FCachedPair& Cached = CachedPairs.AddDefaulted_GetRef();
        const int32 MeshBone0 =
            ReferenceSkeleton.FindBoneIndex(Pair.Bone0);
        const int32 MeshBone1 =
            ReferenceSkeleton.FindBoneIndex(Pair.Bone1);
        if (MeshBone0 == INDEX_NONE || MeshBone1 == INDEX_NONE)
        {
            continue;
        }

        Cached.Bone0 = BoneContainer.MakeCompactPoseIndex(
            FMeshPoseBoneIndex(MeshBone0));
        Cached.Bone1 = BoneContainer.MakeCompactPoseIndex(
            FMeshPoseBoneIndex(MeshBone1));
        if (Cached.Bone0 == FCompactPoseBoneIndex(INDEX_NONE) ||
            Cached.Bone1 == FCompactPoseBoneIndex(INDEX_NONE))
        {
            continue;
        }

        Cached.ReferenceComponentRotation0 =
            Pair.ReferenceComponentRotation0.GetNormalized();
        Cached.ReferenceComponentRotation1 =
            Pair.ReferenceComponentRotation1.GetNormalized();
        Cached.Samples.Reserve(Pair.Samples.Num());
        Cached.bCompressed = Data->AlgorithmVersion == UMMDPmxSdefRuntimeData::CurrentAlgorithmVersion;
        if (Cached.bCompressed) Cached.Curves = Pair.BasisCurves;
        else Cached.Curves.Reserve(Pair.Samples.Num());
        for (const FMMDPmxSdefRuntimeSample& Sample : Pair.Samples)
        {
            Cached.Samples.Add(Sample.Rotation.GetNormalized());
            if (Cached.bCompressed) Cached.BasisWeights.Add(Sample.BasisWeights);
            else Cached.Curves.Add(Sample.Curve);
        }
        Cached.bValid = !Cached.Samples.IsEmpty();
        for (const FName Curve : Cached.Curves)
        {
            const int32* Index = OwnedIndices.Find(Curve);
            Cached.OwnedCurveIndices.Add(Index ? *Index : INDEX_NONE);
            if (!Curve.IsNone() && !Index) Cached.bValid = false;
        }
        if (Cached.bCompressed)
        {
            for (const auto& Weights : Cached.BasisWeights)
            {
                if (Weights.Num() != Cached.Curves.Num()) Cached.bValid = false;
                for (const float Weight : Weights)
                    if (!FMath::IsFinite(Weight)) Cached.bValid = false;
            }
        }
        else Cached.bValid &= Cached.Samples.Num() == Cached.Curves.Num();
    }

    bRecipeValid = true;
}

void FAnimNode_MMDSdefCorrective::Update_AnyThread(
    const FAnimationUpdateContext& Context)
{
    SourcePose.Update(Context);
}

void FAnimNode_MMDSdefCorrective::Evaluate_AnyThread(FPoseContext& Output)
{
    SourcePose.Evaluate(Output);

    TArray<float> CurveValues;
    CurveValues.Init(0.0f, OwnedCurves.Num());
    auto WriteCurves = [&]()
    {
        // Append once, sort once, merge once. Repeated Set on new names sorts
        // the growing curve array thousands of times on legacy dense recipes.
        FBlendedCurve Generated;
        Generated.InitFrom(Output.Curve);
        Generated.Reserve(OwnedCurves.Num());
        for (int32 Index = 0; Index < OwnedCurves.Num(); ++Index)
        {
            if (!OwnedCurves[Index].IsNone())
                Generated.Add(OwnedCurves[Index], CurveValues[Index]);
        }
        Output.Curve.Combine(Generated);
    };

    if (!bRecipeValid || !Output.AnimInstanceProxy ||
        Output.AnimInstanceProxy->GetLODLevel() != 0)
    {
        WriteCurves();
        return;
    }

    FCSPose<FCompactPose> ComponentPose;
    ComponentPose.InitPose(Output.Pose);

    TArray<float> Weights;
    for (const FCachedPair& Pair : CachedPairs)
    {
        if (!Pair.bValid)
        {
            continue;
        }

        const FQuat Current0 =
            ComponentPose.GetComponentSpaceTransform(Pair.Bone0)
                .GetRotation().GetNormalized();
        const FQuat Current1 =
            ComponentPose.GetComponentSpaceTransform(Pair.Bone1)
                .GetRotation().GetNormalized();
        const FQuat Skin0 =
            (Current0 * Pair.ReferenceComponentRotation0.Inverse())
                .GetNormalized();
        const FQuat Skin1 =
            (Current1 * Pair.ReferenceComponentRotation1.Inverse())
                .GetNormalized();
        const FQuat Relative =
            (Skin0.Inverse() * Skin1).GetNormalized();

        MMD::EvaluateSdefCorrectiveWeights(
            Relative, Pair.Samples, Weights);
        for (int32 CurveIndex = 0; CurveIndex < Pair.Curves.Num(); ++CurveIndex)
        {
            const int32 OwnedIndex = Pair.OwnedCurveIndices[CurveIndex];
            if (OwnedIndex == INDEX_NONE) continue;
            double Value = 0.0;
            if (Pair.bCompressed)
                for (int32 SampleIndex = 0; SampleIndex < Weights.Num(); ++SampleIndex)
                    Value += Weights[SampleIndex] * static_cast<double>(Pair.BasisWeights[SampleIndex][CurveIndex]);
            else if (Weights.IsValidIndex(CurveIndex)) Value = Weights[CurveIndex];
            const float Stored = static_cast<float>(Value);
            CurveValues[OwnedIndex] = FMath::IsFinite(Stored) ? Stored : 0.0f;
        }
    }
    // Fully overwrite owned curves even at rest and on invalid/other LODs.
    WriteCurves();
}

void FAnimNode_MMDSdefCorrective::GatherDebugData(
    FNodeDebugData& DebugData)
{
    FString DebugLine = DebugData.GetNodeName(this);
    DebugLine += bRecipeValid
        ? TEXT(" (native SDEF corrective)")
        : TEXT(" (pass-through)");
    DebugData.AddDebugItem(DebugLine);
    SourcePose.GatherDebugData(DebugData);
}
