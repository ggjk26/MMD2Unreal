#pragma once

#include "CoreMinimal.h"
#include "UObject/WeakObjectPtr.h"

class UAnimSequence;
class ULevelSequence;
class UMMDModelData;
class USkeletalMesh;

enum class EMMDCharacterReferenceSource : uint8
{
    ActorTransform,
    ComponentTransform,
    BoneOrSocketTransform
};

enum class EMMDCharacterReferenceEvaluation : uint8
{
    LockAtExportStart,
    FollowEveryFrame
};

enum class EMMDCharacterFrameRangeMode : uint8
{
    SequencerPlaybackRange,
    CustomRange
};

enum class EMMDCharacterKeyGenerationAlgorithm : uint8
{
    RedialCFit,
    StandardInterpolation,
    FullFrames
};

struct FMMDCharacterVmdExportSettings
{
    FGuid CharacterBinding;
    FGuid ReferenceBinding;
    EMMDCharacterReferenceSource ReferenceSource = EMMDCharacterReferenceSource::ActorTransform;
    FName ComponentOrBoneName = NAME_None;
    EMMDCharacterReferenceEvaluation ReferenceEvaluation =
        EMMDCharacterReferenceEvaluation::LockAtExportStart;
    EMMDCharacterFrameRangeMode FrameRangeMode =
        EMMDCharacterFrameRangeMode::SequencerPlaybackRange;
    int32 CustomStartFrame = 0;
    int32 CustomEndFrame = -1;
    EMMDCharacterKeyGenerationAlgorithm KeyGenerationAlgorithm =
        EMMDCharacterKeyGenerationAlgorithm::StandardInterpolation;

    TWeakObjectPtr<UMMDModelData> ModelData;
    TArray<FName> CandidateBoneNames;
    bool bIncludePhysicsBones = false;
    bool bIncludeMorphs = true;
    /** Export the MMD whole-body displacement bones (Root / Center / Groove / body 腰) even when their group is unchecked. */
    bool bIncludeBodyDisplacementBones = true;

    double PositionToleranceCm = 0.10;
    double RotationToleranceDegrees = 0.20;
    double MorphTolerance = 0.01;
    double MorphZeroThreshold = 0.005;

    FString OutputFilename;
};

struct FMMDCharacterVmdExportReport
{
    int32 SampleCount = 0;
    int32 CandidateBoneCount = 0;
    int32 ExcludedPhysicsBoneCount = 0;
    int32 ExportedBoneCount = 0;
    int32 BoneKeyCount = 0;
    int32 MorphKeyCount = 0;
    int32 BodyDisplacementBoneCount = 0;
    int32 AddedBodyDisplacementBoneCount = 0;
    int32 ExcludedBodyDisplacementBoneCount = 0;
    int32 NoTrackBoneCount = 0;
    int32 StaticIkControllerCount = 0;
    double SamplingSeconds = 0.0;
    double ReductionSeconds = 0.0;
    double WriteSeconds = 0.0;
    double TotalSeconds = 0.0;
    TArray<FString> Warnings;
};

class FMMDCharacterVmdExporter
{
public:
    static int32 EstimateParticipatingBoneCount(
        const USkeletalMesh& Mesh,
        const UMMDModelData& ModelData,
        const FMMDCharacterVmdExportSettings& Settings);

    static bool ExportSequencer(
        ULevelSequence& Sequence,
        const FMMDCharacterVmdExportSettings& Settings,
        FMMDCharacterVmdExportReport& OutReport,
        FString& OutError);

    static bool ExportAnimationSequence(
        UAnimSequence& Sequence,
        const FMMDCharacterVmdExportSettings& Settings,
        FMMDCharacterVmdExportReport& OutReport,
        FString& OutError);
};
