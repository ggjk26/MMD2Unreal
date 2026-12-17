#pragma once

#include "CoreMinimal.h"
#include "VMD/MMDVmdCameraCompiler.h"

class ULevelSequence;

enum class EMMDVmdCameraOriginSource : uint8
{
    ActorTransform,
    ComponentTransform,
    BoneOrSocketTransform
};

enum class EMMDVmdCameraOriginEvaluation : uint8
{
    LockAtExportStart,
    FollowEveryFrame
};

enum class EMMDVmdCameraFrameRangeMode : uint8
{
    SequencerPlaybackRange,
    CustomRange
};

struct FMMDVmdCameraExportSettings
{
    FGuid ReferenceBinding;
    FVector ManualOriginWorldCm = FVector::ZeroVector;
    EMMDVmdCameraOriginSource OriginSource = EMMDVmdCameraOriginSource::ActorTransform;
    FName ComponentOrBoneName = TEXT("全ての親");
    EMMDVmdCameraOriginEvaluation OriginEvaluation = EMMDVmdCameraOriginEvaluation::LockAtExportStart;
    EMMDVmdCameraFrameRangeMode FrameRangeMode = EMMDVmdCameraFrameRangeMode::SequencerPlaybackRange;
    int32 CustomStartFrame = 0;
    int32 CustomEndFrame = -1;
    double GenericDistanceMmd = -45.0;
    MMD::FMMDVmdCameraCompileSettings CompileSettings;
    FString OutputFilename;
};

struct FMMDVmdCameraExportReport
{
    int32 SampleCount = 0;
    int32 ShotCount = 0;
    MMD::FMMDVmdCameraCompileReport CompileReport;
    TArray<FString> Warnings;
};

class FMMDSequencerCameraVmdExporter
{
public:
    static bool ExportCurrentSequence(ULevelSequence& Sequence,
        const FMMDVmdCameraExportSettings& Settings,
        FMMDVmdCameraExportReport& OutReport,
        FString& OutError);
};
