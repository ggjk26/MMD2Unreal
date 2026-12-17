#include "Semantic/MMDBoneSemanticResolver.h"

#include "Evaluation/MMDNormalizedSkeleton.h"
#include "Semantic/MMDBoneSemanticRegistry.h"

void MMD::FMMDBoneSemanticResolver::Resolve(FMMDNormalizedSkeleton& Skeleton)
{
    for (FMMDNormalizedBone& Bone : Skeleton.Bones)
    {
        Bone.SemanticMapping = FMMDBoneSemanticRegistry::ResolveJapaneseName(Bone.SourceNameJP);
        if (!Bone.SemanticMapping.IsKnown() && !Bone.SourceNameEN.IsEmpty())
        {
            Bone.SemanticMapping = FMMDBoneSemanticRegistry::ResolveEnglishName(Bone.SourceNameEN);
        }
        if (!Bone.SemanticMapping.IsKnown() && Bone.SourceIndex == INDEX_NONE && Bone.ParentIndex == INDEX_NONE)
        {
            Bone.SemanticMapping.Semantic.Semantic = EMMDBoneSemantic::Root;
            Bone.SemanticMapping.Semantic.Role = EMMDBoneRole::Deform;
            Bone.SemanticMapping.Semantic.Side = EMMDSide::Center;
            Bone.SemanticMapping.Confidence = 1.0f;
            Bone.SemanticMapping.Source = EMMDSemanticDetectionSource::Hierarchy;
        }
    }
}
