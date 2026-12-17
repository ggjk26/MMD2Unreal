#pragma once

#include "CoreMinimal.h"

class FText;

/**
 * Localized UI strings for the MMD2Unreal import/export panels and progress
 * feedback.
 *
 * Import/export panels and progress feedback follow the editor language and
 * ship Simplified Chinese / English / Japanese. Strings are stored in
 * compile-time culture dictionaries (see Private/Import/MMDLocalization*.cpp);
 * the active culture is resolved from the editor internationalization settings
 * each time text is requested, so switching the editor language is enough to
 * switch the UI language.
 *
 * Ids mirror the legacy NSLOCTEXT keys so migrating to the engine locres
 * pipeline later stays mechanical.
 */
namespace MMDLoc
{
    /** Returns the localized text for the given UI string id. Unknown ids fall back to English. */
    FText Text(FName Id);

    /** Same as Text(), as a plain string for UPROPERTY metadata overrides. */
    FString String(FName Id);

    /** Resolves a string for an explicit culture name; used by localization validation. */
    FString StringForCulture(FName Id, const FString& CultureName);

    /** Returns every id declared by any supported culture table. */
    TArray<FName> GetStringIds();

    /** Returns whether the requested culture has a direct entry for the id. */
    bool HasStringForCulture(FName Id, const FString& CultureName);

    /** Focused PMX reimport/conflict copy, kept in a separate localization translation unit. */
    FText PmxReimportText(FName Id);
    FString PmxReimportString(FName Id);
    FString PmxReimportStringForCulture(FName Id, const FString& CultureName);
    TArray<FName> GetPmxReimportStringIds();
    bool HasPmxReimportStringForCulture(FName Id, const FString& CultureName);
}
