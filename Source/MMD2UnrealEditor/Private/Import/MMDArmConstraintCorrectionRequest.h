#pragma once

#include "CoreMinimal.h"

/**
 * Small editor-only handoff between the PMX option dialogs and the deferred
 * Post Process finalizer. The importer can rebuild/restore companion assets
 * after the dialog returns, so the final graph pass consumes the accepted
 * per-run value instead of inferring it from an intermediate UObject.
 */
namespace MMDArmConstraintCorrectionRequest
{
inline TOptional<bool>& PendingImport()
{
    static TOptional<bool> Value;
    return Value;
}

inline TOptional<bool>& PendingReimport()
{
    static TOptional<bool> Value;
    return Value;
}

inline void ClearImport()
{
    PendingImport().Reset();
}

inline void ClearReimport()
{
    PendingReimport().Reset();
}

inline void SetImport(bool bEnabled)
{
    PendingImport() = bEnabled;
}

inline void SetReimport(bool bEnabled)
{
    PendingReimport() = bEnabled;
}

inline TOptional<bool> TakeImport()
{
    TOptional<bool> Result = PendingImport();
    PendingImport().Reset();
    return Result;
}

inline TOptional<bool> TakeReimport()
{
    TOptional<bool> Result = PendingReimport();
    PendingReimport().Reset();
    return Result;
}
}
