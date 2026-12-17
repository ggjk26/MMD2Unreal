#include "Evaluation/MMDNormalizedSkeleton.h"

#include "Semantic/MMDBoneSemanticResolver.h"

namespace
{
using namespace MMD;

constexpr const TCHAR* StandardRootName = TEXT("全ての親");

FString NormalizeMmdLookupName(const FString& Name)
{
    FString Result;
    Result.Reserve(Name.Len());
    for (TCHAR Character : Name)
    {
        // Normalize Unicode full-width ASCII used inconsistently by PMX and
        // VMD exporters (notably １/1 and ＩＫ/IK).
        if (Character >= 0xFF01 && Character <= 0xFF5E)
        {
            Character = static_cast<TCHAR>(Character - 0xFEE0);
        }
        else if (Character == 0x3000)
        {
            Character = TEXT(' ');
        }
        Result.AppendChar(FChar::ToLower(Character));
    }
    Result.TrimStartAndEndInline();
    return Result;
}

FName MakeUniqueBoneName(const FString& SourceName, int32 SourceIndex, TSet<FName>& UsedNames, TArray<FString>& Warnings)
{
    FString CandidateString = SourceName.IsEmpty() ? FString::Printf(TEXT("MMD_Bone_%d"), SourceIndex) : SourceName;
    FName Candidate(*CandidateString);
    if (Candidate == FName(TEXT("__CURVE_CONTROL")))
    {
        CandidateString += FString::Printf(TEXT("_MMD_%d"), SourceIndex);
        Candidate = FName(*CandidateString);
        Warnings.Add(FString::Printf(
            TEXT("PMX bone name '%s' conflicts with UE animation data's reserved curve; asset name is '%s'"),
            *SourceName,
            *CandidateString));
    }
    if (!UsedNames.Contains(Candidate))
    {
        UsedNames.Add(Candidate);
        return Candidate;
    }

    CandidateString += FString::Printf(TEXT("_MMD_%d"), SourceIndex);
    Candidate = FName(*CandidateString);
    int32 Suffix = 1;
    while (UsedNames.Contains(Candidate))
    {
        Candidate = FName(*(CandidateString + FString::Printf(TEXT("_%d"), Suffix++)));
    }
    UsedNames.Add(Candidate);
    Warnings.Add(FString::Printf(TEXT("Duplicate PMX bone name '%s'; UE asset name is '%s'"), *SourceName, *Candidate.ToString()));
    return Candidate;
}
}

MMD::FMMDParseResult MMD::FMMDNormalizedSkeleton::Build(const FMMDPmxModel& Model, FMMDNormalizedSkeleton& OutSkeleton)
{
    OutSkeleton = {};
    FMMDParseResult Result = FMMDParseResult::Success();
    if (Model.Bones.IsEmpty())
    {
        return FMMDParseResult::Failure(0, TEXT("PMX contains no bones"));
    }

    int32 SourceRoot = INDEX_NONE;
    for (int32 Index = 0; Index < Model.Bones.Num(); ++Index)
    {
        if (Model.Bones[Index].NameJP == StandardRootName)
        {
            SourceRoot = Index;
            break;
        }
    }
    OutSkeleton.bGeneratedRoot = SourceRoot == INDEX_NONE;
    OutSkeleton.SourceToNormalized.Init(INDEX_NONE, Model.Bones.Num());

    TSet<int32> AddedSources;
    TSet<FName> UsedNames;
    if (OutSkeleton.bGeneratedRoot)
    {
        FMMDNormalizedBone& Root = OutSkeleton.Bones.AddDefaulted_GetRef();
        Root.SourceNameJP = StandardRootName;
        Root.AssetName = FName(StandardRootName);
        Root.ParentIndex = INDEX_NONE;
        Root.Flags = EPmxBoneFlags::CanRotate | EPmxBoneFlags::CanTranslate | EPmxBoneFlags::Visible | EPmxBoneFlags::Enabled;
        UsedNames.Add(Root.AssetName);
    }

    auto AddSourceBone = [&](int32 SourceIndex)
    {
        const FMMDPmxBone& Source = Model.Bones[SourceIndex];
        const int32 NewIndex = OutSkeleton.Bones.AddDefaulted();
        OutSkeleton.SourceToNormalized[SourceIndex] = NewIndex;
        AddedSources.Add(SourceIndex);
        FMMDNormalizedBone& Bone = OutSkeleton.Bones[NewIndex];
        Bone.SourceIndex = SourceIndex;
        Bone.SourceNameJP = Source.NameJP;
        Bone.SourceNameEN = Source.NameEN;
        Bone.AssetName = MakeUniqueBoneName(Source.NameJP, SourceIndex, UsedNames, Result.Warnings);
        Bone.SourcePosition = Source.Position;
        Bone.TransformLayer = Source.TransformLayer;
        Bone.Flags = Source.Flags;
        Bone.AppendRatio = Source.AppendRatio;
        Bone.FixedAxis = Source.FixedAxis;
        Bone.IkLoopCount = Source.IkLoopCount;
        Bone.IkAngleLimit = Source.IkAngleLimit;
    };

    if (SourceRoot != INDEX_NONE)
    {
        AddSourceBone(SourceRoot);
        if (Model.Bones[SourceRoot].ParentIndex != INDEX_NONE)
        {
            Result.Warnings.Add(TEXT("PMX '全ての親' was not top-level; normalized as the unique root"));
        }
    }

    while (AddedSources.Num() < Model.Bones.Num())
    {
        bool bProgress = false;
        for (int32 SourceIndex = 0; SourceIndex < Model.Bones.Num(); ++SourceIndex)
        {
            if (AddedSources.Contains(SourceIndex)) continue;
            const int32 Parent = Model.Bones[SourceIndex].ParentIndex;
            const bool bTopLevel = Parent == INDEX_NONE || !Model.Bones.IsValidIndex(Parent) || Parent == SourceIndex;
            if (bTopLevel || AddedSources.Contains(Parent) || Parent == SourceRoot)
            {
                AddSourceBone(SourceIndex);
                bProgress = true;
            }
        }
        if (!bProgress)
        {
            return FMMDParseResult::Failure(0, TEXT("PMX bone hierarchy contains a cycle"));
        }
    }

    for (FMMDNormalizedBone& Bone : OutSkeleton.Bones)
    {
        if (Bone.SourceIndex == INDEX_NONE)
        {
            Bone.ParentIndex = INDEX_NONE;
            Bone.RefLocalTranslation = FVector3f::ZeroVector;
            continue;
        }

        const FMMDPmxBone& Source = Model.Bones[Bone.SourceIndex];
        if (Bone.SourceIndex == SourceRoot)
        {
            Bone.ParentIndex = INDEX_NONE;
        }
        else
        {
            if (Model.Bones.IsValidIndex(Source.ParentIndex) && Source.ParentIndex != Bone.SourceIndex)
            {
                Bone.ParentIndex = OutSkeleton.SourceToNormalized[Source.ParentIndex];
            }
            if (Bone.ParentIndex == INDEX_NONE)
            {
                Bone.ParentIndex = 0;
            }
        }

        const FVector3f ParentPosition = Bone.ParentIndex == INDEX_NONE
            ? FVector3f::ZeroVector
            : OutSkeleton.Bones[Bone.ParentIndex].SourcePosition;
        Bone.RefLocalTranslation = Bone.SourcePosition - ParentPosition;
        Bone.AppendParentIndex = Model.Bones.IsValidIndex(Source.AppendParentIndex)
            ? OutSkeleton.SourceToNormalized[Source.AppendParentIndex]
            : INDEX_NONE;
        Bone.IkTargetIndex = Model.Bones.IsValidIndex(Source.IkTargetIndex)
            ? OutSkeleton.SourceToNormalized[Source.IkTargetIndex]
            : INDEX_NONE;
        Bone.IkLinks.Reserve(Source.IkLinks.Num());
        for (const FMMDPmxIkLink& SourceLink : Source.IkLinks)
        {
            if (!Model.Bones.IsValidIndex(SourceLink.BoneIndex))
            {
                Result.Warnings.Add(FString::Printf(TEXT("IK bone '%s' contains invalid link index %d"), *Bone.SourceNameJP, SourceLink.BoneIndex));
                continue;
            }
            FMMDNormalizedIkLink& Link = Bone.IkLinks.AddDefaulted_GetRef();
            Link.BoneIndex = OutSkeleton.SourceToNormalized[SourceLink.BoneIndex];
            Link.bHasLimit = SourceLink.bHasLimit;
            Link.LimitMin = SourceLink.LimitMin;
            Link.LimitMax = SourceLink.LimitMax;
        }
    }

    FMMDBoneSemanticResolver::Resolve(OutSkeleton);
    return Result;
}

int32 MMD::FMMDNormalizedSkeleton::FindBySourceName(const FString& SourceNameJP) const
{
    for (int32 Index = 0; Index < Bones.Num(); ++Index)
    {
        if (Bones[Index].SourceNameJP == SourceNameJP) return Index;
    }
    const FString NormalizedQuery = NormalizeMmdLookupName(SourceNameJP);
    for (int32 Index = 0; Index < Bones.Num(); ++Index)
    {
        if (NormalizeMmdLookupName(Bones[Index].SourceNameJP) == NormalizedQuery) return Index;
    }
    return INDEX_NONE;
}

int32 MMD::FMMDNormalizedSkeleton::FindBySemantic(EMMDBoneSemantic Semantic, EMMDSide Side,
    EMMDBoneRole Role) const
{
    int32 BestIndex = INDEX_NONE;
    float BestConfidence = -1.0f;
    for (int32 Index = 0; Index < Bones.Num(); ++Index)
    {
        const FMMDBoneSemanticMapping& Mapping = Bones[Index].SemanticMapping;
        if (Mapping.Semantic.Is(Semantic, Side, Role) && Mapping.Confidence > BestConfidence)
        {
            BestIndex = Index;
            BestConfidence = Mapping.Confidence;
        }
    }
    return BestIndex;
}
