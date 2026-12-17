#pragma once

#include "InterchangeHelper.h"
#include "Misc/Paths.h"

namespace MMDImportNames
{
inline FString NormalizePmxTextureReference(const FString& SourcePath)
{
    FString Normalized = SourcePath;
    // Some PMX editors pad texture-table strings with ordinary whitespace.
    // Windows still resolves those paths after trimming the suffix, while
    // FPaths::GetExtension keeps it (for example "bmp "), which makes
    // AssetTools schedule the same file twice and then reject one task.
    Normalized.TrimStartAndEndInline();
    FPaths::NormalizeFilename(Normalized);
    return Normalized;
}

inline bool IsSphereTextureFile(const FString& SourcePath)
{
    const FString Extension = FPaths::GetExtension(NormalizePmxTextureReference(SourcePath));
    return Extension.Equals(TEXT("spa"), ESearchCase::IgnoreCase) ||
        Extension.Equals(TEXT("sph"), ESearchCase::IgnoreCase);
}

inline FString MakeImportedTextureAssetName(const FString& SourceAssetName, const FString& SourcePath,
    bool bReferencedAsSphereTexture = false)
{
    FString BaseName = SourceAssetName;
    if (BaseName.StartsWith(TEXT("Ts_"), ESearchCase::IgnoreCase))
    {
        BaseName.RightChopInline(3);
    }
    else if (BaseName.StartsWith(TEXT("T_"), ESearchCase::IgnoreCase))
    {
        BaseName.RightChopInline(2);
    }

    if (BaseName.IsEmpty())
    {
        BaseName = TEXT("Texture");
    }

    const bool bIsSphereTexture = bReferencedAsSphereTexture || IsSphereTextureFile(SourcePath);
    return (bIsSphereTexture ? FString(TEXT("Ts_")) : FString(TEXT("T_"))) + BaseName;
}

/**
 * Keep the source name as Unicode as long as UE's canonical Interchange
 * sanitizer permits it.  This mirrors AMAP5/VRM4U on UE 5.8 and deliberately
 * avoids the old CRC name, which made VMD-to-morph lookup impossible without
 * re-import metadata.
 */
inline FString SanitizeMorphName(const FString& SourceName)
{
    return UE::Interchange::MakeSanitizedName(SourceName);
}

inline bool IsVrm4uUnsafeMorphName(const FString& Name)
{
    // Exact VRM4U IsNoSafeName semantics: an empty string or a string made
    // solely from '_' and digits is unsafe. Empty source names are replaced
    // before this function is called, so the vacuous empty case is defensive.
    for (const TCHAR Character : Name)
    {
        if (Character != TEXT('_') && !FChar::IsDigit(Character))
        {
            return false;
        }
    }
    return true;
}

// UAnimSequencerController creates a Control Rig curve for every animation
// curve.  Keep this local mirror of URigHierarchy::GetSanitizedName here so
// the editor importer can reject names which would alias only after the
// Control Rig conversion, without adding a ControlRig module dependency.
inline FString SanitizeControlRigName(const FString& Name)
{
    constexpr int32 ControlRigMaxNameLength = 100;
    FString Sanitized = Name;
    for (int32 Index = 0; Index < Sanitized.Len(); ++Index)
    {
        TCHAR& Character = Sanitized[Index];
        const bool bAllowed = FChar::IsAlpha(Character) ||
            FChar::IsDigit(Character) ||
            Character == TEXT('_') || Character == TEXT('-') ||
            Character == TEXT('.') || Character == TEXT('|') ||
            (Index > 0 && Character == TEXT(' '));
        if (!bAllowed)
        {
            Character = TEXT('_');
        }
    }

    if (Sanitized.Len() > ControlRigMaxNameLength)
    {
        Sanitized.LeftChopInline(Sanitized.Len() - ControlRigMaxNameLength);
    }
    return Sanitized;
}

inline bool HasControlRigNameCollision(const FString& Candidate, const TSet<FName>& UsedNames)
{
    const FName SanitizedCandidate(*SanitizeControlRigName(Candidate));
    for (const FName& UsedName : UsedNames)
    {
        // FName comparison deliberately supplies the same case-folding used
        // by the Control Rig hierarchy and FK curve-control names.
        if (SanitizedCandidate == FName(*SanitizeControlRigName(UsedName.ToString())))
        {
            return true;
        }
    }
    return false;
}

inline FString MakeMorphPatchCandidate(const FString& RawBase, int32 Counter)
{
    constexpr int32 ControlRigMaxNameLength = 100;
    const FString Prefix = TEXT("UE5EA_patch_");
    const FString CounterSuffix = FString::Printf(TEXT("_%d"), Counter);
    const int32 MaxRawBaseLength = FMath::Max(
        0,
        ControlRigMaxNameLength - Prefix.Len() - CounterSuffix.Len());
    // Keep the counter inside the Control Rig limit.  This also means that
    // increasing the counter's digit count cannot make the candidate exceed
    // the limit again.
    return Prefix + RawBase.Left(MaxRawBaseLength) + CounterSuffix;
}

inline FName MakeUniqueMorphAssetName(const FString& SourceName, int32 SourceIndex, TSet<FName>& UsedNames)
{
    // Call the UE 5.8 sanitizer for every raw source name first. It returns
    // "Null" for an empty input; PMX's empty-name contract is instead the
    // deterministic Morph_<index> fallback used by AMAP5.
    const FString Sanitized = SanitizeMorphName(SourceName);
    // MakeSanitizedName can also return an empty string for a source made
    // entirely from rejected characters.  Treat that the same as an empty
    // source so the persisted mapping never starts with a blank patch base.
    const FString RawBase = SourceName.IsEmpty() || Sanitized.IsEmpty()
        ? FString::Printf(TEXT("Morph_%d"), SourceIndex)
        : Sanitized;

    FString Candidate = RawBase;
    int32 Counter = 0;
    FName Result(*Candidate);
    while (IsVrm4uUnsafeMorphName(Candidate) ||
        IsVrm4uUnsafeMorphName(SanitizeControlRigName(Candidate)) ||
        UsedNames.Contains(Result) ||
        HasControlRigNameCollision(Candidate, UsedNames))
    {
        // Always patch the raw sanitized base. Do not feed a previous patch
        // result back into the prefix, and start at one for unsafe names.
        ++Counter;
        Candidate = MakeMorphPatchCandidate(RawBase, Counter);
        Result = FName(*Candidate);
    }

    UsedNames.Add(Result);
    return Result;
}

inline FName MakeMorphAssetName(const FString& SourceName)
{
    TSet<FName> Unused;
    return MakeUniqueMorphAssetName(SourceName, 0, Unused);
}
}
