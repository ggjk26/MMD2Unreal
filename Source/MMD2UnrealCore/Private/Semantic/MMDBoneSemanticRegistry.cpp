#include "Semantic/MMDBoneSemanticRegistry.h"

namespace
{
using namespace MMD;

struct FRegistryEntry
{
    const TCHAR* Name;
    EMMDBoneSemantic Semantic;
    EMMDSide Side;
    EMMDBoneRole Role;
};

FMMDBoneSemanticMapping MakeMapping(const FRegistryEntry& Entry,
    EMMDSemanticDetectionSource Source, float Confidence, int32 Segment = 0,
    EMMDFinger Finger = EMMDFinger::None)
{
    FMMDBoneSemanticMapping Result;
    Result.Semantic.Semantic = Entry.Semantic;
    Result.Semantic.Side = Entry.Side;
    Result.Semantic.Role = Entry.Role;
    Result.Semantic.SegmentIndex = Segment;
    Result.Semantic.Finger = Finger;
    Result.Confidence = Confidence;
    Result.Source = Source;
    return Result;
}

int32 TrailingSegment(const FString& Name)
{
    int32 Segment = 0;
    int32 Multiplier = 1;
    for (int32 Index = Name.Len() - 1; Index >= 0 && FChar::IsDigit(Name[Index]); --Index)
    {
        Segment += (Name[Index] - TEXT('0')) * Multiplier;
        Multiplier *= 10;
    }
    return Segment;
}

EMMDSide SideFromName(const FString& Name)
{
    if (Name.StartsWith(TEXT("左")) || Name.EndsWith(TEXT("_l")) || Name.EndsWith(TEXT(".l")) ||
        Name.StartsWith(TEXT("left")))
    {
        return EMMDSide::Left;
    }
    if (Name.StartsWith(TEXT("右")) || Name.EndsWith(TEXT("_r")) || Name.EndsWith(TEXT(".r")) ||
        Name.StartsWith(TEXT("right")))
    {
        return EMMDSide::Right;
    }
    return EMMDSide::Center;
}

const FRegistryEntry JapaneseEntries[] = {
    {TEXT("全ての親"), EMMDBoneSemantic::Root, EMMDSide::Center, EMMDBoneRole::Deform},
    {TEXT("センター"), EMMDBoneSemantic::Center, EMMDSide::Center, EMMDBoneRole::Deform},
    {TEXT("グルーブ"), EMMDBoneSemantic::Groove, EMMDSide::Center, EMMDBoneRole::Deform},
    {TEXT("腰"), EMMDBoneSemantic::Pelvis, EMMDSide::Center, EMMDBoneRole::Deform},
    {TEXT("下半身"), EMMDBoneSemantic::Pelvis, EMMDSide::Center, EMMDBoneRole::Deform},
    {TEXT("上半身"), EMMDBoneSemantic::Spine, EMMDSide::Center, EMMDBoneRole::Deform},
    {TEXT("上半身2"), EMMDBoneSemantic::Chest, EMMDSide::Center, EMMDBoneRole::Deform},
    {TEXT("上半身3"), EMMDBoneSemantic::UpperChest, EMMDSide::Center, EMMDBoneRole::Deform},
    {TEXT("首"), EMMDBoneSemantic::Neck, EMMDSide::Center, EMMDBoneRole::Deform},
    {TEXT("頭"), EMMDBoneSemantic::Head, EMMDSide::Center, EMMDBoneRole::Deform},
    {TEXT("両目"), EMMDBoneSemantic::Eye, EMMDSide::Center, EMMDBoneRole::Helper},
    {TEXT("左目"), EMMDBoneSemantic::Eye, EMMDSide::Left, EMMDBoneRole::Deform},
    {TEXT("右目"), EMMDBoneSemantic::Eye, EMMDSide::Right, EMMDBoneRole::Deform},
    {TEXT("左肩"), EMMDBoneSemantic::Shoulder, EMMDSide::Left, EMMDBoneRole::Deform},
    {TEXT("右肩"), EMMDBoneSemantic::Shoulder, EMMDSide::Right, EMMDBoneRole::Deform},
    {TEXT("左腕"), EMMDBoneSemantic::UpperArm, EMMDSide::Left, EMMDBoneRole::Deform},
    {TEXT("右腕"), EMMDBoneSemantic::UpperArm, EMMDSide::Right, EMMDBoneRole::Deform},
    {TEXT("左ひじ"), EMMDBoneSemantic::LowerArm, EMMDSide::Left, EMMDBoneRole::Deform},
    {TEXT("左肘"), EMMDBoneSemantic::LowerArm, EMMDSide::Left, EMMDBoneRole::Deform},
    {TEXT("右ひじ"), EMMDBoneSemantic::LowerArm, EMMDSide::Right, EMMDBoneRole::Deform},
    {TEXT("右肘"), EMMDBoneSemantic::LowerArm, EMMDSide::Right, EMMDBoneRole::Deform},
    {TEXT("左手首"), EMMDBoneSemantic::Hand, EMMDSide::Left, EMMDBoneRole::Deform},
    {TEXT("右手首"), EMMDBoneSemantic::Hand, EMMDSide::Right, EMMDBoneRole::Deform},
    {TEXT("左足"), EMMDBoneSemantic::UpperLeg, EMMDSide::Left, EMMDBoneRole::Deform},
    {TEXT("右足"), EMMDBoneSemantic::UpperLeg, EMMDSide::Right, EMMDBoneRole::Deform},
    {TEXT("左ひざ"), EMMDBoneSemantic::LowerLeg, EMMDSide::Left, EMMDBoneRole::Deform},
    {TEXT("左膝"), EMMDBoneSemantic::LowerLeg, EMMDSide::Left, EMMDBoneRole::Deform},
    {TEXT("右ひざ"), EMMDBoneSemantic::LowerLeg, EMMDSide::Right, EMMDBoneRole::Deform},
    {TEXT("右膝"), EMMDBoneSemantic::LowerLeg, EMMDSide::Right, EMMDBoneRole::Deform},
    {TEXT("左足首"), EMMDBoneSemantic::Foot, EMMDSide::Left, EMMDBoneRole::Deform},
    {TEXT("右足首"), EMMDBoneSemantic::Foot, EMMDSide::Right, EMMDBoneRole::Deform},
    {TEXT("左つま先"), EMMDBoneSemantic::Toe, EMMDSide::Left, EMMDBoneRole::Deform},
    {TEXT("左足先"), EMMDBoneSemantic::Toe, EMMDSide::Left, EMMDBoneRole::Deform},
    {TEXT("右つま先"), EMMDBoneSemantic::Toe, EMMDSide::Right, EMMDBoneRole::Deform},
    {TEXT("右足先"), EMMDBoneSemantic::Toe, EMMDSide::Right, EMMDBoneRole::Deform},
    {TEXT("左足先EX"), EMMDBoneSemantic::Toe, EMMDSide::Left, EMMDBoneRole::Helper},
    {TEXT("右足先EX"), EMMDBoneSemantic::Toe, EMMDSide::Right, EMMDBoneRole::Helper},
    {TEXT("左足ik"), EMMDBoneSemantic::Foot, EMMDSide::Left, EMMDBoneRole::IK},
    {TEXT("右足ik"), EMMDBoneSemantic::Foot, EMMDSide::Right, EMMDBoneRole::IK},
    {TEXT("左つま先ik"), EMMDBoneSemantic::Toe, EMMDSide::Left, EMMDBoneRole::IK},
    {TEXT("左足先ik"), EMMDBoneSemantic::Toe, EMMDSide::Left, EMMDBoneRole::IK},
    {TEXT("右つま先ik"), EMMDBoneSemantic::Toe, EMMDSide::Right, EMMDBoneRole::IK},
    {TEXT("右足先ik"), EMMDBoneSemantic::Toe, EMMDSide::Right, EMMDBoneRole::IK}
};

const FRegistryEntry EnglishEntries[] = {
    {TEXT("root"), EMMDBoneSemantic::Root, EMMDSide::Center, EMMDBoneRole::Deform},
    {TEXT("center"), EMMDBoneSemantic::Center, EMMDSide::Center, EMMDBoneRole::Deform},
    {TEXT("hips"), EMMDBoneSemantic::Pelvis, EMMDSide::Center, EMMDBoneRole::Deform},
    {TEXT("pelvis"), EMMDBoneSemantic::Pelvis, EMMDSide::Center, EMMDBoneRole::Deform},
    {TEXT("spine"), EMMDBoneSemantic::Spine, EMMDSide::Center, EMMDBoneRole::Deform},
    {TEXT("chest"), EMMDBoneSemantic::Chest, EMMDSide::Center, EMMDBoneRole::Deform},
    {TEXT("upperchest"), EMMDBoneSemantic::UpperChest, EMMDSide::Center, EMMDBoneRole::Deform},
    {TEXT("neck"), EMMDBoneSemantic::Neck, EMMDSide::Center, EMMDBoneRole::Deform},
    {TEXT("head"), EMMDBoneSemantic::Head, EMMDSide::Center, EMMDBoneRole::Deform},
    {TEXT("leftshoulder"), EMMDBoneSemantic::Shoulder, EMMDSide::Left, EMMDBoneRole::Deform},
    {TEXT("rightshoulder"), EMMDBoneSemantic::Shoulder, EMMDSide::Right, EMMDBoneRole::Deform},
    {TEXT("leftarm"), EMMDBoneSemantic::UpperArm, EMMDSide::Left, EMMDBoneRole::Deform},
    {TEXT("rightarm"), EMMDBoneSemantic::UpperArm, EMMDSide::Right, EMMDBoneRole::Deform},
    {TEXT("leftforearm"), EMMDBoneSemantic::LowerArm, EMMDSide::Left, EMMDBoneRole::Deform},
    {TEXT("rightforearm"), EMMDBoneSemantic::LowerArm, EMMDSide::Right, EMMDBoneRole::Deform},
    {TEXT("lefthand"), EMMDBoneSemantic::Hand, EMMDSide::Left, EMMDBoneRole::Deform},
    {TEXT("righthand"), EMMDBoneSemantic::Hand, EMMDSide::Right, EMMDBoneRole::Deform},
    {TEXT("leftupleg"), EMMDBoneSemantic::UpperLeg, EMMDSide::Left, EMMDBoneRole::Deform},
    {TEXT("rightupleg"), EMMDBoneSemantic::UpperLeg, EMMDSide::Right, EMMDBoneRole::Deform},
    {TEXT("leftleg"), EMMDBoneSemantic::LowerLeg, EMMDSide::Left, EMMDBoneRole::Deform},
    {TEXT("rightleg"), EMMDBoneSemantic::LowerLeg, EMMDSide::Right, EMMDBoneRole::Deform},
    {TEXT("leftfoot"), EMMDBoneSemantic::Foot, EMMDSide::Left, EMMDBoneRole::Deform},
    {TEXT("rightfoot"), EMMDBoneSemantic::Foot, EMMDSide::Right, EMMDBoneRole::Deform},
    {TEXT("lefttoebase"), EMMDBoneSemantic::Toe, EMMDSide::Left, EMMDBoneRole::Deform},
    {TEXT("righttoebase"), EMMDBoneSemantic::Toe, EMMDSide::Right, EMMDBoneRole::Deform}
};
}

FString MMD::FMMDBoneSemanticRegistry::NormalizeLookupName(const FString& Name)
{
    FString Result;
    Result.Reserve(Name.Len());
    for (TCHAR Character : Name)
    {
        if (Character >= 0xFF01 && Character <= 0xFF5E)
        {
            Character = static_cast<TCHAR>(Character - 0xFEE0);
        }
        else if (Character == 0x3000)
        {
            Character = TEXT(' ');
        }
        if (!FChar::IsWhitespace(Character) && Character != TEXT('_') && Character != TEXT('-'))
        {
            Result.AppendChar(FChar::ToLower(Character));
        }
    }
    return Result;
}

FMMDBoneSemanticMapping MMD::FMMDBoneSemanticRegistry::ResolveJapaneseName(const FString& Name)
{
    const FString Normalized = NormalizeLookupName(Name);
    for (const FRegistryEntry& Entry : JapaneseEntries)
    {
        if (Normalized == NormalizeLookupName(Entry.Name))
        {
            const bool bExact = Name == Entry.Name;
            return MakeMapping(Entry,
                bExact ? EMMDSemanticDetectionSource::ExactJapaneseName
                       : EMMDSemanticDetectionSource::JapaneseAlias,
                bExact ? 1.0f : 0.96f);
        }
    }

    const EMMDSide Side = SideFromName(Normalized);
    if (Normalized.Contains(TEXT("親指")) || Normalized.Contains(TEXT("人指")) ||
        Normalized.Contains(TEXT("中指")) || Normalized.Contains(TEXT("薬指")) ||
        Normalized.Contains(TEXT("小指")))
    {
        const EMMDFinger FingerKind = Normalized.Contains(TEXT("親指")) ? EMMDFinger::Thumb :
            Normalized.Contains(TEXT("人指")) ? EMMDFinger::Index :
            Normalized.Contains(TEXT("中指")) ? EMMDFinger::Middle :
            Normalized.Contains(TEXT("薬指")) ? EMMDFinger::Ring : EMMDFinger::Pinky;
        const int32 Segment = TrailingSegment(Normalized);
        // A fingertip marker has no numeric joint suffix. Non-thumb joint 0
        // is a metacarpal/helper, not the first phalanx (thumb uses 0,1,2).
        const bool bJoint = !Normalized.IsEmpty() && FChar::IsDigit(Normalized[Normalized.Len() - 1]) &&
            (FingerKind == EMMDFinger::Thumb ? Segment >= 0 && Segment <= 2 : Segment >= 1 && Segment <= 3);
        const FRegistryEntry Finger{TEXT(""), EMMDBoneSemantic::Finger, Side,
            bJoint ? EMMDBoneRole::Deform : EMMDBoneRole::Helper};
        return MakeMapping(Finger, EMMDSemanticDetectionSource::Heuristic, 0.92f,
            Segment, FingerKind);
    }

    struct FDecoratedBone { const TCHAR* Token; EMMDBoneSemantic Semantic; };
    const FDecoratedBone Decorated[] = {
        {TEXT("肩"), EMMDBoneSemantic::Shoulder},
        {TEXT("腕"), EMMDBoneSemantic::UpperArm},
        {TEXT("ひじ"), EMMDBoneSemantic::LowerArm},
        {TEXT("肘"), EMMDBoneSemantic::LowerArm},
        {TEXT("手首"), EMMDBoneSemantic::Hand},
        {TEXT("足首"), EMMDBoneSemantic::Foot},
        {TEXT("ひざ"), EMMDBoneSemantic::LowerLeg},
        {TEXT("膝"), EMMDBoneSemantic::LowerLeg},
        {TEXT("足"), EMMDBoneSemantic::UpperLeg}
    };
    for (const FDecoratedBone& Candidate : Decorated)
    {
        if (!Normalized.Contains(Candidate.Token)) continue;
        EMMDBoneRole Role = EMMDBoneRole::Unknown;
        if (Normalized.Contains(TEXT("捩"))) Role = EMMDBoneRole::Twist;
        else if (Normalized.Contains(TEXT("キャンセル"))) Role = EMMDBoneRole::Cancel;
        else if (Normalized.EndsWith(TEXT("d")) || Normalized.EndsWith(TEXT("p")) ||
            Normalized.EndsWith(TEXT("c")) || Normalized.Contains(TEXT("ex"))) Role = EMMDBoneRole::Helper;
        else if (Normalized.Contains(TEXT("ik"))) Role = EMMDBoneRole::IK;
        if (Role != EMMDBoneRole::Unknown)
        {
            const FRegistryEntry DecoratedEntry{TEXT(""), Candidate.Semantic, Side, Role};
            return MakeMapping(DecoratedEntry, EMMDSemanticDetectionSource::Heuristic, 0.82f,
                TrailingSegment(Normalized));
        }
    }
    return {};
}

FMMDBoneSemanticMapping MMD::FMMDBoneSemanticRegistry::ResolveEnglishName(const FString& Name)
{
    const FString Normalized = NormalizeLookupName(Name);
    for (const FRegistryEntry& Entry : EnglishEntries)
    {
        if (Normalized == NormalizeLookupName(Entry.Name))
        {
            return MakeMapping(Entry, EMMDSemanticDetectionSource::EnglishAlias, 0.72f);
        }
    }
    return {};
}
