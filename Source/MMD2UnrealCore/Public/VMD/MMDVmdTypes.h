#pragma once

#include "CoreMinimal.h"

namespace MMD
{
struct FMMDBezierCurve
{
    uint8 X1 = 20;
    uint8 Y1 = 20;
    uint8 X2 = 107;
    uint8 Y2 = 107;
};

struct FMMDVmdBoneKey
{
    FString BoneNameJP;
    uint32 FrameNumber = 0;
    FVector3f Translation = FVector3f::ZeroVector;
    FQuat4f Rotation = FQuat4f::Identity;
    FMMDBezierCurve TranslationX;
    FMMDBezierCurve TranslationY;
    FMMDBezierCurve TranslationZ;
    FMMDBezierCurve RotationCurve;
    uint32 SourceOrder = 0;
};

struct FMMDVmdMorphKey
{
    FString MorphNameJP;
    uint32 FrameNumber = 0;
    float Weight = 0.0f;
    uint32 SourceOrder = 0;
};

struct FMMDVmdCameraKey
{
    uint32 FrameNumber = 0;
    float Distance = 0.0f;
    FVector3f TargetPosition = FVector3f::ZeroVector;
    FVector3f Rotation = FVector3f::ZeroVector;
    FMMDBezierCurve TranslationX;
    FMMDBezierCurve TranslationY;
    FMMDBezierCurve TranslationZ;
    FMMDBezierCurve RotationCurve;
    FMMDBezierCurve DistanceCurve;
    FMMDBezierCurve ViewAngleCurve;
    uint32 ViewAngle = 45;
    bool bPerspective = true;
    uint32 SourceOrder = 0;
};

struct FMMDVmdLightKey
{
    uint32 FrameNumber = 0;
    FVector3f Color = FVector3f::OneVector;
    FVector3f Position = FVector3f::ZeroVector;
};

struct FMMDVmdSelfShadowKey
{
    uint32 FrameNumber = 0;
    uint8 Mode = 0;
    float Distance = 0.0f;
};

struct FMMDVmdIkState
{
    FString IkBoneNameJP;
    bool bEnabled = true;
};

struct FMMDVmdIkKey
{
    uint32 FrameNumber = 0;
    bool bModelVisible = true;
    TArray<FMMDVmdIkState> States;
    uint32 SourceOrder = 0;
};

struct MMD2UNREALCORE_API FMMDVmdMotion
{
    FString Header;
    FString ModelName;
    TArray<FMMDVmdBoneKey> BoneKeys;
    TArray<FMMDVmdMorphKey> MorphKeys;
    TArray<FMMDVmdCameraKey> CameraKeys;
    TArray<FMMDVmdLightKey> LightKeys;
    TArray<FMMDVmdSelfShadowKey> SelfShadowKeys;
    TArray<FMMDVmdIkKey> IkKeys;

    uint32 GetLastFrame() const;
};
}
