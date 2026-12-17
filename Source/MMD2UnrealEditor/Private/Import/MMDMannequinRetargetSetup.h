#pragma once

#include "CoreMinimal.h"

class UIKRetargeter;

namespace MMDMannequinRetargetSetup
{
    /**
     * Configure a UE5.8 IK Retargeter using the same deterministic lifecycle as
     * VRM4U: default operation stack, exact chain mapping, default retarget
     * poses, mannequin-side auto alignment and globally-scaled Root translation.
     * The retargeter must already reference one PMX IK Rig and one UE5
     * Mannequin IK Rig.
     */
    bool Configure(UIKRetargeter& Retargeter);
}
