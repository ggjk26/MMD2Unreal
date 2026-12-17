#pragma once

#include "Animation/AnimSingleNodeInstance.h"
#include "MMDToMannySourcePoseBake.generated.h"

/** Private offline player; ignores root lock without changing the source asset. */
UCLASS(Transient)
class UMMDToMannySourcePoseInstance : public UAnimSingleNodeInstance
{
    GENERATED_BODY()
public:
    virtual FAnimInstanceProxy* CreateAnimInstanceProxy() override;
    virtual bool CanRunParallelWork() const override { return false; }
};

namespace MMDToMannySourcePoseBake
{
    void Startup();
    void Shutdown();
}
