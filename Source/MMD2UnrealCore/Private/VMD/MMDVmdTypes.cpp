#include "VMD/MMDVmdTypes.h"

uint32 MMD::FMMDVmdMotion::GetLastFrame() const
{
    uint32 Result = 0;
    for (const FMMDVmdBoneKey& Key : BoneKeys) Result = FMath::Max(Result, Key.FrameNumber);
    for (const FMMDVmdMorphKey& Key : MorphKeys) Result = FMath::Max(Result, Key.FrameNumber);
    for (const FMMDVmdCameraKey& Key : CameraKeys) Result = FMath::Max(Result, Key.FrameNumber);
    for (const FMMDVmdLightKey& Key : LightKeys) Result = FMath::Max(Result, Key.FrameNumber);
    for (const FMMDVmdSelfShadowKey& Key : SelfShadowKeys) Result = FMath::Max(Result, Key.FrameNumber);
    for (const FMMDVmdIkKey& Key : IkKeys) Result = FMath::Max(Result, Key.FrameNumber);
    return Result;
}
