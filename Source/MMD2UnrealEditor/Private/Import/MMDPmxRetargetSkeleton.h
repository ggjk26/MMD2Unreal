#pragma once

#include "CoreMinimal.h"

struct FReferenceSkeleton;
class UMMDPmxImportData;

namespace MMDPmxRetargetSkeleton
{
    struct FAuthoringIkTarget
    {
        FName Effector;
        FName Controller;
        FName TargetChain;
        FName AnchorChain;
    };

    /** Center-first body driver, always a common ancestor of spine and both legs. */
    FName FindSharedBodyRoot(const UMMDPmxImportData& ImportData,
        const FReferenceSkeleton& Skeleton);

    /** Separate upper/lower branches for transient virtual-waist parenting. */
    bool FindVirtualWaistBranches(const UMMDPmxImportData& ImportData,
        const FReferenceSkeleton& Skeleton, FName BodyRoot, FName& OutUpperBody, FName& OutLowerBody);

    /** Parent-first body branches to initialize from the solved body driver before FK. */
    TArray<FName> GetBodyDescendants(const FReferenceSkeleton& Skeleton, FName BodyRoot);

    /**
     * Validates real PMX foot/toe IK constraints and exposes both the semantic
     * effector chain and the limb anchor chain used for source-authored goal
     * generation. Toe goals use the leg chain start plus the toe-chain end so
     * single-bone Manny Toe chains never become zero-length retarget chains.
     * The runtime authoring op does not read Effector transforms from the target pose.
     */
    bool BuildAuthoringIkTargets(const UMMDPmxImportData& ImportData,
        const FReferenceSkeleton& Skeleton, TArray<FAuthoringIkTarget>& OutTargets);
}
