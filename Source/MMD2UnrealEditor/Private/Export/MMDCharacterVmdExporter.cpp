#include "Export/MMDCharacterVmdExporter.h"

#include "Animation/AnimEnums.h"
#include "Animation/AnimData/IAnimationDataModel.h"
#include "Animation/AnimSequence.h"
#include "Animation/Skeleton.h"
#include "Components/SceneComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Editor.h"
#include "Encoding/MMDEncoding.h"
#include "Engine/SkeletalMesh.h"
#include "Exporters/AnimSeqExportOption.h"
#include "GameFramework/Actor.h"
#include "HAL/PlatformTime.h"
#include "Import/MMDLocalization.h"
#include "ILevelSequenceEditorToolkit.h"
#include "ISequencer.h"
#include "LevelSequence.h"
#include "LevelSequenceEditorBlueprintLibrary.h"
#include "Math/MMDBezier.h"
#include "Math/MMDCoordinateConverter.h"
#include "Semantic/MMDBodyDisplacementBones.h"
#include "Semantic/MMDBoneSemanticRegistry.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"
#include "Misc/ScopedSlowTask.h"
#include "Model/MMDModelData.h"
#include "MovieScene.h"
#include "MovieSceneObjectBindingID.h"
#include "MovieSceneSequenceID.h"
#include "MovieSceneSequencePlayer.h"
#include "MovieSceneToolHelpers.h"
#include "ReferenceSkeleton.h"
#include "Subsystems/AssetEditorSubsystem.h"
#include "UObject/StrongObjectPtr.h"
#include "VMD/MMDVmdParser.h"
#include "VMD/MMDVmdWriter.h"

namespace
{
using namespace MMD;

constexpr double MinTolerance = 1.0e-8;

struct FDenseBoneSample
{
    uint32 FrameNumber = 0;
    FVector3f TranslationMmd = FVector3f::ZeroVector;
    FQuat4f RotationMmd = FQuat4f::Identity;
};

struct FDenseMorphSample
{
    uint32 FrameNumber = 0;
    float Weight = 0.0f;
};

struct FResolvedBoneTrack
{
    const FMMDModelBoneData* Metadata = nullptr;
    int32 BoneIndex = INDEX_NONE;
    TArray<FDenseBoneSample> Samples;
    /** False when the bone is sampled for diagnostics only because the settings exclude it. */
    bool bExportEnabled = true;
    /** True when the track was added by the whole-body displacement guarantee instead of the selected groups. */
    bool bBodyDisplacement = false;
    /** Samples produced from the reference pose because the animation has no track for this bone. */
    int32 ReferencePoseSampleCount = 0;
};

struct FTrackDeviation
{
    double TranslationMmd = 0.0;
    double TranslationCm = 0.0;
    double RotationDegrees = 0.0;
};

struct FResolvedMorphTrack
{
    const FMMDModelMorphData* Metadata = nullptr;
    TArray<FDenseMorphSample> Samples;
};

FMovieSceneObjectBindingID MakeRootBindingId(const FGuid& Guid)
{
    return FMovieSceneObjectBindingID(
        UE::MovieScene::FFixedObjectBindingID(Guid, MovieSceneSequenceID::Root));
}

AActor* ResolveActor(UObject* Object)
{
    if (AActor* Actor = Cast<AActor>(Object)) return Actor;
    if (USceneComponent* Component = Cast<USceneComponent>(Object)) return Component->GetOwner();
    return nullptr;
}

USkeletalMeshComponent* ResolveSkeletalComponent(const TArray<UObject*>& BoundObjects)
{
    for (UObject* Object : BoundObjects)
    {
        if (USkeletalMeshComponent* Skeletal = Cast<USkeletalMeshComponent>(Object)) return Skeletal;
        if (AActor* Actor = Cast<AActor>(Object))
        {
            if (USkeletalMeshComponent* Skeletal = Actor->FindComponentByClass<USkeletalMeshComponent>()) return Skeletal;
        }
        if (USceneComponent* Component = Cast<USceneComponent>(Object))
        {
            if (AActor* Owner = Component->GetOwner())
            {
                if (USkeletalMeshComponent* Skeletal = Owner->FindComponentByClass<USkeletalMeshComponent>()) return Skeletal;
            }
        }
    }
    return nullptr;
}

bool ReadAnimationBoneTransform(UAnimSequence& Sequence, FName BoneName,
    double TimeSeconds, FTransform& OutTransform, bool* bOutUsedReferencePose = nullptr)
{
    if (bOutUsedReferencePose) *bOutUsedReferencePose = false;
    if (const IAnimationDataModel* DataModel = Sequence.GetDataModel())
    {
        if (DataModel->IsValidBoneTrackName(BoneName))
        {
            OutTransform = DataModel->EvaluateBoneTrackTransform(BoneName,
                DataModel->GetFrameRate().AsFrameTime(TimeSeconds),
                Sequence.Interpolation);
            return true;
        }
    }
    const USkeleton* Skeleton = Sequence.GetSkeleton();
    if (!Skeleton) return false;
    const int32 SkeletonBoneIndex = Skeleton->GetReferenceSkeleton().FindBoneIndex(BoneName);
    if (SkeletonBoneIndex == INDEX_NONE) return false;
    // The animation has no track for this bone: the evaluated reference pose is
    // reported so the exporter can warn about static keys written for a bone the
    // source animation never authored.
    Sequence.GetBoneTransform(OutTransform, FSkeletonPoseBoneIndex(SkeletonBoneIndex),
        FAnimExtractContext(TimeSeconds, false), false);
    if (bOutUsedReferencePose) *bOutUsedReferencePose = true;
    return true;
}

TSharedPtr<ISequencer> ResolveOpenSequencer(ULevelSequence& Sequence)
{
    if (!GEditor) return nullptr;
    UAssetEditorSubsystem* AssetEditorSubsystem = GEditor->GetEditorSubsystem<UAssetEditorSubsystem>();
    if (!AssetEditorSubsystem) return nullptr;
    IAssetEditorInstance* EditorInstance = AssetEditorSubsystem->FindEditorForAsset(&Sequence, false);
    if (!EditorInstance) return nullptr;
    return static_cast<ILevelSequenceEditorToolkit*>(EditorInstance)->GetSequencer();
}

USceneComponent* FindSceneComponent(AActor& Actor, FName ComponentName)
{
    TArray<USceneComponent*> Components;
    Actor.GetComponents<USceneComponent>(Components);
    for (USceneComponent* Component : Components)
    {
        if (Component && Component->GetFName() == ComponentName) return Component;
    }
    return nullptr;
}

USkeletalMeshComponent* FindSkeletalComponentWithBone(AActor& Actor, FName BoneOrSocketName)
{
    TArray<USkeletalMeshComponent*> Components;
    Actor.GetComponents<USkeletalMeshComponent>(Components);
    for (USkeletalMeshComponent* Component : Components)
    {
        if (Component && (Component->GetBoneIndex(BoneOrSocketName) != INDEX_NONE || Component->DoesSocketExist(BoneOrSocketName)))
        {
            return Component;
        }
    }
    return nullptr;
}

bool ResolveReferenceTransform(const FMMDCharacterVmdExportSettings& Settings, FTransform& OutTransform, FString& OutError)
{
    if (!Settings.ReferenceBinding.IsValid())
    {
        OutError = TEXT("Character VMD output requires a valid reference binding.");
        return false;
    }
    const TArray<UObject*> BoundObjects = ULevelSequenceEditorBlueprintLibrary::GetBoundObjects(MakeRootBindingId(Settings.ReferenceBinding));
    if (BoundObjects.IsEmpty())
    {
        OutError = TEXT("The selected character reference binding does not resolve at the current Sequencer time.");
        return false;
    }
    for (UObject* BoundObject : BoundObjects)
    {
        AActor* Actor = ResolveActor(BoundObject);
        switch (Settings.ReferenceSource)
        {
        case EMMDCharacterReferenceSource::ActorTransform:
            if (Actor && Actor->GetRootComponent())
            {
                OutTransform = Actor->GetRootComponent()->GetComponentTransform();
                return true;
            }
            if (USceneComponent* Component = Cast<USceneComponent>(BoundObject))
            {
                OutTransform = Component->GetComponentTransform();
                return true;
            }
            break;
        case EMMDCharacterReferenceSource::ComponentTransform:
            if (USceneComponent* BoundComponent = Cast<USceneComponent>(BoundObject))
            {
                if (Settings.ComponentOrBoneName.IsNone() || BoundComponent->GetFName() == Settings.ComponentOrBoneName)
                {
                    OutTransform = BoundComponent->GetComponentTransform();
                    return true;
                }
            }
            if (Actor)
            {
                if (USceneComponent* Component = FindSceneComponent(*Actor, Settings.ComponentOrBoneName))
                {
                    OutTransform = Component->GetComponentTransform();
                    return true;
                }
            }
            break;
        case EMMDCharacterReferenceSource::BoneOrSocketTransform:
            if (USkeletalMeshComponent* BoundSkeletal = Cast<USkeletalMeshComponent>(BoundObject))
            {
                if (BoundSkeletal->GetBoneIndex(Settings.ComponentOrBoneName) != INDEX_NONE || BoundSkeletal->DoesSocketExist(Settings.ComponentOrBoneName))
                {
                    OutTransform = BoundSkeletal->GetSocketTransform(Settings.ComponentOrBoneName, RTS_World);
                    return true;
                }
            }
            if (Actor)
            {
                if (USkeletalMeshComponent* Skeletal = FindSkeletalComponentWithBone(*Actor, Settings.ComponentOrBoneName))
                {
                    OutTransform = Skeletal->GetSocketTransform(Settings.ComponentOrBoneName, RTS_World);
                    return true;
                }
            }
            break;
        }
    }
    OutError = TEXT("Unable to resolve the requested character reference Actor, Component, Bone, or Socket.");
    return false;
}

bool HasUnitScale(const FTransform& Transform)
{
    return Transform.GetScale3D().Equals(FVector::OneVector, 1.0e-4);
}

double QuaternionErrorDegrees(const FQuat4f& A, const FQuat4f& B)
{
    const double Dot = FMath::Clamp(FMath::Abs(static_cast<double>(A.X) * B.X + static_cast<double>(A.Y) * B.Y + static_cast<double>(A.Z) * B.Z + static_cast<double>(A.W) * B.W), 0.0, 1.0);
    return FMath::RadiansToDegrees(2.0 * FMath::Acos(Dot));
}

FQuat4f SlerpQuat(const FQuat4f& A, const FQuat4f& B, double Alpha)
{
    FQuat QA(A.X, A.Y, A.Z, A.W);
    FQuat QB(B.X, B.Y, B.Z, B.W);
    QA.Normalize();
    QB.Normalize();
    const FQuat Result = FQuat::Slerp(QA, QB, Alpha).GetNormalized();
    return FQuat4f(Result.X, Result.Y, Result.Z, Result.W);
}

void MakeQuaternionContinuous(FQuat4f& Current, const FQuat4f* Previous)
{
    if (!Previous) return;
    const double Dot = static_cast<double>(Previous->X) * Current.X + static_cast<double>(Previous->Y) * Current.Y + static_cast<double>(Previous->Z) * Current.Z + static_cast<double>(Previous->W) * Current.W;
    if (Dot < 0.0)
    {
        Current.X = -Current.X;
        Current.Y = -Current.Y;
        Current.Z = -Current.Z;
        Current.W = -Current.W;
    }
}

bool ResolveBoneSemantics(const FMMDModelBoneData& Bone, FMMDBoneSemanticMapping& OutMapping)
{
    // PMX Japanese name is the asset identity; English and asset names are fallbacks.
    OutMapping = FMMDBoneSemanticRegistry::ResolveJapaneseName(Bone.SourceNameJP);
    if (!OutMapping.IsKnown())
    {
        OutMapping = FMMDBoneSemanticRegistry::ResolveEnglishName(Bone.SourceNameEN);
    }
    if (!OutMapping.IsKnown())
    {
        OutMapping = FMMDBoneSemanticRegistry::ResolveJapaneseName(Bone.AssetName.ToString());
    }
    return OutMapping.IsKnown();
}

bool IsLegIkControllerSemantic(const FMMDBoneSemanticInfo& Semantic)
{
    return Semantic.Role == EMMDBoneRole::IK &&
        (Semantic.Semantic == EMMDBoneSemantic::Foot || Semantic.Semantic == EMMDBoneSemantic::Toe);
}

bool IsLegDeformSemantic(const FMMDBoneSemanticInfo& Semantic)
{
    if (Semantic.Role != EMMDBoneRole::Deform) return false;
    switch (Semantic.Semantic)
    {
    case EMMDBoneSemantic::UpperLeg:
    case EMMDBoneSemantic::LowerLeg:
    case EMMDBoneSemantic::Foot:
    case EMMDBoneSemantic::Toe:
        return true;
    default:
        return false;
    }
}

FString GetTrackDisplayName(const FResolvedBoneTrack& Track)
{
    if (!Track.Metadata) return FString();
    return Track.Metadata->SourceNameJP.IsEmpty()
        ? Track.Metadata->AssetName.ToString()
        : Track.Metadata->SourceNameJP;
}

FTrackDeviation ComputeTrackDeviation(const FResolvedBoneTrack& Track, double CentimetersPerMmdUnit)
{
    FTrackDeviation Deviation;
    if (Track.Samples.Num() <= 1) return Deviation;
    const FDenseBoneSample& First = Track.Samples[0];
    for (int32 Index = 1; Index < Track.Samples.Num(); ++Index)
    {
        const FDenseBoneSample& Sample = Track.Samples[Index];
        Deviation.TranslationMmd = FMath::Max(Deviation.TranslationMmd,
            static_cast<double>((Sample.TranslationMmd - First.TranslationMmd).Size()));
        Deviation.RotationDegrees = FMath::Max(Deviation.RotationDegrees,
            QuaternionErrorDegrees(Sample.RotationMmd, First.RotationMmd));
    }
    Deviation.TranslationCm = Deviation.TranslationMmd * CentimetersPerMmdUnit;
    return Deviation;
}

bool IsTrackMoving(const FTrackDeviation& Deviation,
    double PositionToleranceMmd, double RotationToleranceDegrees)
{
    return Deviation.TranslationMmd > PositionToleranceMmd ||
        Deviation.RotationDegrees > RotationToleranceDegrees;
}

struct FBoneSegmentCurves
{
    FMMDBezierCurve X;
    FMMDBezierCurve Y;
    FMMDBezierCurve Z;
    FMMDBezierCurve Rotation;
};

FMMDBezierCurve MakeBezierCurve(const int32 Controls[4])
{
    FMMDBezierCurve Curve;
    Curve.X1 = static_cast<uint8>(Controls[0]);
    Curve.Y1 = static_cast<uint8>(Controls[1]);
    Curve.X2 = static_cast<uint8>(Controls[2]);
    Curve.Y2 = static_cast<uint8>(Controls[3]);
    return Curve;
}

bool AreValidBezierControls(const int32 Controls[4])
{
    return Controls[0] >= 0 && Controls[0] <= 127 && Controls[1] >= 0 && Controls[1] <= 127 && Controls[2] >= 0 && Controls[2] <= 127 && Controls[3] >= 0 && Controls[3] <= 127 && Controls[0] <= Controls[2];
}

template <typename Objective>
FMMDBezierCurve OptimizeBezierCurve(Objective&& EvaluateObjective)
{
    int32 Controls[4] = { 20, 20, 107, 107 };
    double Best = EvaluateObjective(MakeBezierCurve(Controls));
    constexpr int32 Steps[] = { 32, 16, 8, 4, 2, 1 };
    constexpr double ImprovementEpsilon = 1.0e-9;
    for (const int32 Step : Steps)
    {
        bool bChanged = true;
        for (int32 Pass = 0; Pass < 4 && bChanged; ++Pass)
        {
            bChanged = false;
            for (int32 ControlIndex = 0; ControlIndex < 4; ++ControlIndex)
            {
                int32 BestControls[4] = { Controls[0], Controls[1], Controls[2], Controls[3] };
                double LocalBest = Best;
                for (const int32 Direction : { -1, 1 })
                {
                    int32 Candidate[4] = { Controls[0], Controls[1], Controls[2], Controls[3] };
                    Candidate[ControlIndex] = FMath::Clamp(Candidate[ControlIndex] + Direction * Step, 0, 127);
                    if (!AreValidBezierControls(Candidate)) continue;
                    const double Score = EvaluateObjective(MakeBezierCurve(Candidate));
                    if (Score + ImprovementEpsilon < LocalBest)
                    {
                        LocalBest = Score;
                        FMemory::Memcpy(BestControls, Candidate, sizeof(BestControls));
                    }
                }
                if (LocalBest + ImprovementEpsilon < Best)
                {
                    FMemory::Memcpy(Controls, BestControls, sizeof(Controls));
                    Best = LocalBest;
                    bChanged = true;
                }
            }
        }
    }
    return MakeBezierCurve(Controls);
}

double BoneSegmentTime(const FDenseBoneSample& Sample, const FDenseBoneSample& Start, const FDenseBoneSample& End)
{
    const int64 Span = static_cast<int64>(End.FrameNumber) - static_cast<int64>(Start.FrameNumber);
    if (Span <= 0) return 1.0;
    return FMath::Clamp(static_cast<double>(static_cast<int64>(Sample.FrameNumber) - static_cast<int64>(Start.FrameNumber)) / static_cast<double>(Span), 0.0, 1.0);
}

template <typename Getter>
FMMDBezierCurve FitBoneScalarCurve(TConstArrayView<FDenseBoneSample> Samples, int32 StartIndex, int32 EndIndex, Getter&& GetValue)
{
    if (EndIndex <= StartIndex + 1) return FMMDBezierCurve{};
    const double StartValue = GetValue(Samples[StartIndex]);
    const double EndValue = GetValue(Samples[EndIndex]);
    return OptimizeBezierCurve([&](const FMMDBezierCurve& Curve)
    {
        double Score = 0.0;
        for (int32 Index = StartIndex + 1; Index < EndIndex; ++Index)
        {
            const double Time = BoneSegmentTime(Samples[Index], Samples[StartIndex], Samples[EndIndex]);
            const double Alpha = FMMDBezier::Evaluate(Curve, Time);
            const double Error = FMath::Lerp(StartValue, EndValue, Alpha) - GetValue(Samples[Index]);
            Score += Error * Error;
        }
        return Score;
    });
}

FMMDBezierCurve FitBoneRotationCurve(TConstArrayView<FDenseBoneSample> Samples, int32 StartIndex, int32 EndIndex)
{
    if (EndIndex <= StartIndex + 1) return FMMDBezierCurve{};
    return OptimizeBezierCurve([&](const FMMDBezierCurve& Curve)
    {
        double Score = 0.0;
        for (int32 Index = StartIndex + 1; Index < EndIndex; ++Index)
        {
            const double Time = BoneSegmentTime(Samples[Index], Samples[StartIndex], Samples[EndIndex]);
            const double Alpha = FMMDBezier::Evaluate(Curve, Time);
            const FQuat4f Predicted = SlerpQuat(Samples[StartIndex].RotationMmd, Samples[EndIndex].RotationMmd, Alpha);
            const double Error = QuaternionErrorDegrees(Predicted, Samples[Index].RotationMmd);
            Score += Error * Error;
        }
        return Score;
    });
}

FBoneSegmentCurves FitBoneSegment(TConstArrayView<FDenseBoneSample> Samples, int32 StartIndex, int32 EndIndex)
{
    FBoneSegmentCurves Curves;
    Curves.X = FitBoneScalarCurve(Samples, StartIndex, EndIndex, [](const FDenseBoneSample& Sample) { return static_cast<double>(Sample.TranslationMmd.X); });
    Curves.Y = FitBoneScalarCurve(Samples, StartIndex, EndIndex, [](const FDenseBoneSample& Sample) { return static_cast<double>(Sample.TranslationMmd.Y); });
    Curves.Z = FitBoneScalarCurve(Samples, StartIndex, EndIndex, [](const FDenseBoneSample& Sample) { return static_cast<double>(Sample.TranslationMmd.Z); });
    Curves.Rotation = FitBoneRotationCurve(Samples, StartIndex, EndIndex);
    return Curves;
}

void EvaluateBoneSegment(const FDenseBoneSample& Start, const FDenseBoneSample& End, const FBoneSegmentCurves& Curves, const FDenseBoneSample& Sample, FVector3f& OutTranslation, FQuat4f& OutRotation)
{
    const double Time = BoneSegmentTime(Sample, Start, End);
    OutTranslation.X = static_cast<float>(FMath::Lerp(static_cast<double>(Start.TranslationMmd.X), static_cast<double>(End.TranslationMmd.X), FMMDBezier::Evaluate(Curves.X, Time)));
    OutTranslation.Y = static_cast<float>(FMath::Lerp(static_cast<double>(Start.TranslationMmd.Y), static_cast<double>(End.TranslationMmd.Y), FMMDBezier::Evaluate(Curves.Y, Time)));
    OutTranslation.Z = static_cast<float>(FMath::Lerp(static_cast<double>(Start.TranslationMmd.Z), static_cast<double>(End.TranslationMmd.Z), FMMDBezier::Evaluate(Curves.Z, Time)));
    OutRotation = SlerpQuat(Start.RotationMmd, End.RotationMmd, FMMDBezier::Evaluate(Curves.Rotation, Time));
}

void ReduceBoneTrack(const FResolvedBoneTrack& Track, double PositionToleranceMmd,
    double RotationToleranceDegrees, EMMDCharacterKeyGenerationAlgorithm Algorithm,
    TArray<FMMDVmdBoneKey>& OutKeys, uint32& InOutSourceOrder)
{
    if (!Track.Metadata || Track.Samples.IsEmpty()) return;
    const double SafePositionTolerance = FMath::Max(PositionToleranceMmd, MinTolerance);
    const double SafeRotationTolerance = FMath::Max(RotationToleranceDegrees, MinTolerance);
    const int32 NumSamples = Track.Samples.Num();
    bool bConstant = true;
    for (int32 Index = 1; Index < NumSamples; ++Index)
    {
        if ((Track.Samples[0].TranslationMmd - Track.Samples[Index].TranslationMmd).Size() > SafePositionTolerance || QuaternionErrorDegrees(Track.Samples[0].RotationMmd, Track.Samples[Index].RotationMmd) > SafeRotationTolerance)
        {
            bConstant = false;
            break;
        }
    }
    TArray<int32> KeptIndices;
    if (Algorithm == EMMDCharacterKeyGenerationAlgorithm::FullFrames)
    {
        KeptIndices.Reserve(NumSamples);
        for (int32 Index = 0; Index < NumSamples; ++Index) KeptIndices.Add(Index);
    }
    else if (NumSamples == 1 || bConstant)
    {
        KeptIndices.Add(0);
    }
    else
    {
        TSet<int32> Selected;
        Selected.Add(0);
        Selected.Add(NumSamples - 1);
        TArray<TPair<int32, int32>> Pending;
        Pending.Emplace(0, NumSamples - 1);
        while (!Pending.IsEmpty())
        {
            const TPair<int32, int32> Segment = Pending.Pop(EAllowShrinking::No);
            const int32 First = Segment.Key;
            const int32 Last = Segment.Value;
            if (Last <= First + 1) continue;
            const FBoneSegmentCurves Curves =
                Algorithm == EMMDCharacterKeyGenerationAlgorithm::RedialCFit
                ? FitBoneSegment(Track.Samples, First, Last)
                : FBoneSegmentCurves{};
            double WorstRatio = 0.0;
            int32 WorstIndex = INDEX_NONE;
            for (int32 Index = First + 1; Index < Last; ++Index)
            {
                FVector3f PredictedTranslation;
                FQuat4f PredictedRotation;
                EvaluateBoneSegment(Track.Samples[First], Track.Samples[Last], Curves, Track.Samples[Index], PredictedTranslation, PredictedRotation);
                const double PositionError = (PredictedTranslation - Track.Samples[Index].TranslationMmd).Size();
                const double RotationError = QuaternionErrorDegrees(PredictedRotation, Track.Samples[Index].RotationMmd);
                const double Ratio = FMath::Max(PositionError / SafePositionTolerance, RotationError / SafeRotationTolerance);
                if (Ratio > WorstRatio)
                {
                    WorstRatio = Ratio;
                    WorstIndex = Index;
                }
            }
            if (WorstRatio > 1.0 && WorstIndex != INDEX_NONE)
            {
                Selected.Add(WorstIndex);
                Pending.Emplace(First, WorstIndex);
                Pending.Emplace(WorstIndex, Last);
            }
        }
        KeptIndices = Selected.Array();
        KeptIndices.Sort();
    }
    const FString BoneNameJP = Track.Metadata->SourceNameJP.IsEmpty() ? Track.Metadata->AssetName.ToString() : Track.Metadata->SourceNameJP;
    int32 PreviousSampleIndex = INDEX_NONE;
    for (const int32 SampleIndex : KeptIndices)
    {
        const FDenseBoneSample& Sample = Track.Samples[SampleIndex];
        FMMDVmdBoneKey& Key = OutKeys.AddDefaulted_GetRef();
        Key.BoneNameJP = BoneNameJP;
        Key.FrameNumber = Sample.FrameNumber;
        Key.Translation = Sample.TranslationMmd;
        Key.Rotation = Sample.RotationMmd;
        Key.SourceOrder = InOutSourceOrder++;
        if (PreviousSampleIndex != INDEX_NONE)
        {
            const FBoneSegmentCurves Curves =
                Algorithm == EMMDCharacterKeyGenerationAlgorithm::RedialCFit
                ? FitBoneSegment(Track.Samples, PreviousSampleIndex, SampleIndex)
                : FBoneSegmentCurves{};
            Key.TranslationX = Curves.X;
            Key.TranslationY = Curves.Y;
            Key.TranslationZ = Curves.Z;
            Key.RotationCurve = Curves.Rotation;
        }
        PreviousSampleIndex = SampleIndex;
    }
}

void ReduceMorphTrack(const FResolvedMorphTrack& Track, double Tolerance, double ZeroThreshold,
    EMMDCharacterKeyGenerationAlgorithm Algorithm,
    TArray<FMMDVmdMorphKey>& OutKeys, uint32& InOutSourceOrder)
{
    if (!Track.Metadata || Track.Samples.IsEmpty()) return;
    const double SafeTolerance = FMath::Max(Tolerance, MinTolerance);
    const double SafeZeroThreshold = FMath::Max(ZeroThreshold, 0.0);
    const bool bFilterMorphNoise = Algorithm != EMMDCharacterKeyGenerationAlgorithm::FullFrames;
    const auto FilterWeight = [SafeZeroThreshold, bFilterMorphNoise](float Weight)
    {
        return bFilterMorphNoise && FMath::Abs(Weight) <= SafeZeroThreshold ? 0.0f : Weight;
    };
    const int32 NumSamples = Track.Samples.Num();
    if (bFilterMorphNoise)
    {
        bool bEntirelyInactive = true;
        for (const FDenseMorphSample& Sample : Track.Samples)
        {
            if (!FMath::IsNearlyZero(FilterWeight(Sample.Weight)))
            {
                bEntirelyInactive = false;
                break;
            }
        }
        if (bEntirelyInactive) return;
    }
    bool bConstant = true;
    const float FirstWeight = FilterWeight(Track.Samples[0].Weight);
    for (int32 Index = 1; Index < NumSamples; ++Index)
    {
        if (FMath::Abs(FilterWeight(Track.Samples[Index].Weight) - FirstWeight) > SafeTolerance)
        {
            bConstant = false;
            break;
        }
    }
    TArray<int32> KeptIndices;
    if (Algorithm == EMMDCharacterKeyGenerationAlgorithm::FullFrames)
    {
        KeptIndices.Reserve(NumSamples);
        for (int32 Index = 0; Index < NumSamples; ++Index) KeptIndices.Add(Index);
    }
    else if (NumSamples == 1 || bConstant)
    {
        KeptIndices.Add(0);
    }
    else
    {
        TBitArray<> Kept;
        Kept.Init(false, NumSamples);
        Kept[0] = true;
        Kept[NumSamples - 1] = true;
        TArray<TPair<int32, int32>> Pending;
        Pending.Emplace(0, NumSamples - 1);
        while (!Pending.IsEmpty())
        {
            const TPair<int32, int32> Segment = Pending.Pop(EAllowShrinking::No);
            const int32 First = Segment.Key;
            const int32 Last = Segment.Value;
            if (Last <= First + 1) continue;
            const FDenseMorphSample& A = Track.Samples[First];
            const FDenseMorphSample& B = Track.Samples[Last];
            const double FrameSpan = FMath::Max(1.0, static_cast<double>(B.FrameNumber - A.FrameNumber));
            double MaxError = SafeTolerance;
            int32 WorstIndex = INDEX_NONE;
            for (int32 Index = First + 1; Index < Last; ++Index)
            {
                const FDenseMorphSample& Sample = Track.Samples[Index];
                const double Alpha = static_cast<double>(Sample.FrameNumber - A.FrameNumber) / FrameSpan;
                const double Expected = FMath::Lerp(
                    static_cast<double>(FilterWeight(A.Weight)),
                    static_cast<double>(FilterWeight(B.Weight)), Alpha);
                const double Error = FMath::Abs(Expected - FilterWeight(Sample.Weight));
                if (Error > MaxError)
                {
                    MaxError = Error;
                    WorstIndex = Index;
                }
            }
            if (WorstIndex != INDEX_NONE)
            {
                Kept[WorstIndex] = true;
                Pending.Emplace(First, WorstIndex);
                Pending.Emplace(WorstIndex, Last);
            }
        }
        for (int32 Index = 0; Index < NumSamples; ++Index)
        {
            if (Kept[Index]) KeptIndices.Add(Index);
        }
    }
    for (const int32 Index : KeptIndices)
    {
        const FDenseMorphSample& Sample = Track.Samples[Index];
        FMMDVmdMorphKey& Key = OutKeys.AddDefaulted_GetRef();
        Key.MorphNameJP = Track.Metadata->SourceNameJP.IsEmpty() ? Track.Metadata->AssetName.ToString() : Track.Metadata->SourceNameJP;
        Key.FrameNumber = Sample.FrameNumber;
        Key.Weight = FilterWeight(Sample.Weight);
        Key.SourceOrder = InOutSourceOrder++;
    }
}

/**
 * MMD motion keeps whole-character movement on the root and body chain, and RTG
 * output puts the complete displacement there. These bones are therefore resolved
 * from PMX metadata and semantics, and never disappear silently because of a bone
 * group selection: they are sampled and either exported (default) or reported.
 */
void AddBodyDisplacementTracks(const USkeletalMesh& Mesh, const UMMDModelData& ModelData,
    const FMMDCharacterVmdExportSettings& Settings, FMMDCharacterVmdExportReport& OutReport,
    TArray<FResolvedBoneTrack>& InOutBoneTracks)
{
    const FReferenceSkeleton& ReferenceSkeleton = Mesh.GetRefSkeleton();
    TArray<FMMDBodyDisplacementBone> Candidates;
    Candidates.Reserve(ModelData.Bones.Num());
    for (const FMMDModelBoneData& Bone : ModelData.Bones)
    {
        FMMDBodyDisplacementBone Candidate;
        Candidate.AssetName = Bone.AssetName;
        Candidate.SourceNameJP = Bone.SourceNameJP;
        Candidate.SourceNameEN = Bone.SourceNameEN;
        const int32 BoneIndex = ReferenceSkeleton.FindBoneIndex(Bone.AssetName);
        if (BoneIndex != INDEX_NONE)
        {
            const int32 ParentIndex = ReferenceSkeleton.GetParentIndex(BoneIndex);
            if (ParentIndex != INDEX_NONE)
            {
                Candidate.ParentAssetName = ReferenceSkeleton.GetBoneName(ParentIndex);
            }
        }
        Candidates.Add(MoveTemp(Candidate));
    }

    TArray<FName> DisplacementBoneNames;
    FMMDBodyDisplacementBones::Collect(Candidates, DisplacementBoneNames);
    OutReport.BodyDisplacementBoneCount = DisplacementBoneNames.Num();
    for (const FName AssetName : DisplacementBoneNames)
    {
        const bool bAlreadySelected = InOutBoneTracks.ContainsByPredicate(
            [AssetName](const FResolvedBoneTrack& Track)
            {
                return Track.Metadata && Track.Metadata->AssetName == AssetName;
            });
        if (bAlreadySelected) continue;
        const FMMDModelBoneData* Bone = ModelData.Bones.FindByPredicate(
            [AssetName](const FMMDModelBoneData& Candidate)
            {
                return Candidate.AssetName == AssetName;
            });
        if (!Bone) continue;
        const int32 BoneIndex = ReferenceSkeleton.FindBoneIndex(Bone->AssetName);
        if (BoneIndex == INDEX_NONE)
        {
            OutReport.Warnings.Add(FString::Printf(
                TEXT("Whole-body displacement bone '%s' is missing from the selected Skeletal Mesh."),
                *Bone->AssetName.ToString()));
            continue;
        }
        FResolvedBoneTrack& Track = InOutBoneTracks.AddDefaulted_GetRef();
        Track.Metadata = Bone;
        Track.BoneIndex = BoneIndex;
        Track.bBodyDisplacement = true;
        Track.bExportEnabled = Settings.bIncludeBodyDisplacementBones;
        if (!Track.bExportEnabled) continue;
        ++OutReport.AddedBodyDisplacementBoneCount;
        OutReport.Warnings.Add(FText::Format(
            MMDLoc::Text(TEXT("VmdCharacterExport_AutoIncludedDisplacementNote")),
            FText::FromString(GetTrackDisplayName(Track))).ToString());
    }
}

bool BuildResolvedTracks(const USkeletalMesh& Mesh, const UMMDModelData& ModelData, const FMMDCharacterVmdExportSettings& Settings, FMMDCharacterVmdExportReport& OutReport, TArray<FResolvedBoneTrack>& OutBoneTracks, TArray<FResolvedMorphTrack>& OutMorphTracks, FString& OutError)
{
    TSet<FName> CandidateSet;
    for (const FName BoneName : Settings.CandidateBoneNames)
    {
        if (!BoneName.IsNone()) CandidateSet.Add(BoneName);
    }
    if (CandidateSet.IsEmpty())
    {
        OutError = TEXT("No bone groups are selected for Character VMD output.");
        return false;
    }
    OutReport.CandidateBoneCount = CandidateSet.Num();
    const FReferenceSkeleton& ReferenceSkeleton = Mesh.GetRefSkeleton();
    OutBoneTracks.Reset();
    for (const FMMDModelBoneData& Bone : ModelData.Bones)
    {
        if (!CandidateSet.Contains(Bone.AssetName)) continue;
        if (!Settings.bIncludePhysicsBones && ModelData.IsEffectivePhysicsBone(Bone.AssetName))
        {
            ++OutReport.ExcludedPhysicsBoneCount;
            continue;
        }
        const int32 BoneIndex = ReferenceSkeleton.FindBoneIndex(Bone.AssetName);
        if (BoneIndex == INDEX_NONE)
        {
            OutReport.Warnings.Add(FString::Printf(TEXT("MMD Model Data bone '%s' is missing from the selected Skeletal Mesh."), *Bone.AssetName.ToString()));
            continue;
        }
        FResolvedBoneTrack& Track = OutBoneTracks.AddDefaulted_GetRef();
        Track.Metadata = &Bone;
        Track.BoneIndex = BoneIndex;
    }
    AddBodyDisplacementTracks(Mesh, ModelData, Settings, OutReport, OutBoneTracks);
    OutReport.ExportedBoneCount = 0;
    for (const FResolvedBoneTrack& Track : OutBoneTracks)
    {
        if (Track.bExportEnabled) ++OutReport.ExportedBoneCount;
    }
    if (OutReport.ExportedBoneCount == 0)
    {
        OutError = TEXT("The selected groups contain no exportable non-filtered bones.");
        return false;
    }
    OutMorphTracks.Reset();
    if (Settings.bIncludeMorphs)
    {
        for (const FMMDModelMorphData& Morph : ModelData.Morphs)
        {
            if (Morph.SourceNameJP.IsEmpty() || Morph.AssetName.IsNone()) continue;
            TArray<uint8> EncodedName;
            if (!Encoding::EncodeCp932(Morph.SourceNameJP, EncodedName) || EncodedName.Num() > 15)
            {
                OutReport.Warnings.Add(FString::Printf(
                    TEXT("Skipped morph '%s': its VMD name must be CP932 and no longer than 15 bytes."),
                    *Morph.SourceNameJP));
                continue;
            }
            FResolvedMorphTrack& Track = OutMorphTracks.AddDefaulted_GetRef();
            Track.Metadata = &Morph;
        }
    }
    return true;
}

bool SampleAnimationSequencePose(UAnimSequence& Sequence, const UMMDModelData& ModelData,
    double TimeSeconds, uint32 FrameNumber, TArray<FResolvedBoneTrack>& BoneTracks,
    TArray<FResolvedMorphTrack>& MorphTracks, bool& bInOutWarnedScale,
    FMMDCharacterVmdExportReport& OutReport)
{
    const FAnimExtractContext ExtractionContext(TimeSeconds, false);
    const FMMDCoordinateConverter Converter({ModelData.CentimetersPerMmdUnit});
    for (FResolvedBoneTrack& Track : BoneTracks)
    {
        if (!Track.Metadata) continue;
        FTransform LocalTransform;
        bool bUsedReferencePose = false;
        if (!ReadAnimationBoneTransform(Sequence, Track.Metadata->AssetName,
            TimeSeconds, LocalTransform, &bUsedReferencePose)) continue;
        if (bUsedReferencePose) ++Track.ReferencePoseSampleCount;
        if (!LocalTransform.GetScale3D().Equals(FVector::OneVector, 1.0e-4) && !bInOutWarnedScale)
        {
            OutReport.Warnings.Add(TEXT("One or more animated bone scale channels are ignored because VMD bone tracks cannot represent scale."));
            bInOutWarnedScale = true;
        }
        const FVector ReferenceLocalCm = Converter.ToUnrealDirection(
            Track.Metadata->RefLocalTranslationMmd) * ModelData.CentimetersPerMmdUnit;
        FDenseBoneSample& Sample = Track.Samples.AddDefaulted_GetRef();
        Sample.FrameNumber = FrameNumber;
        Sample.TranslationMmd = Converter.ToMmdPosition(
            LocalTransform.GetTranslation() - ReferenceLocalCm);
        Sample.RotationMmd = Converter.ToMmdRotation(LocalTransform.GetRotation());
        const FQuat4f* Previous = Track.Samples.Num() > 1
            ? &Track.Samples[Track.Samples.Num() - 2].RotationMmd
            : nullptr;
        MakeQuaternionContinuous(Sample.RotationMmd, Previous);
    }
    for (FResolvedMorphTrack& Track : MorphTracks)
    {
        if (!Track.Metadata) continue;
        FDenseMorphSample& Sample = Track.Samples.AddDefaulted_GetRef();
        Sample.FrameNumber = FrameNumber;
        Sample.Weight = Sequence.EvaluateCurveData(
            Track.Metadata->AssetName, ExtractionContext, false);
    }
    return true;
}

bool SampleComponentPose(USkeletalMeshComponent& Skeletal, const UMMDModelData& ModelData,
    const FTransform& ReferenceTransform, uint32 FrameNumber,
    TArray<FResolvedBoneTrack>& BoneTracks, TArray<FResolvedMorphTrack>& MorphTracks,
    bool& bInOutWarnedScale, FMMDCharacterVmdExportReport& OutReport, FString& OutError)
{
    USkeletalMesh* Mesh = Skeletal.GetSkeletalMeshAsset();
    if (!Mesh)
    {
        OutError = TEXT("Skeletal component has no Skeletal Mesh.");
        return false;
    }
    if (!HasUnitScale(Skeletal.GetComponentTransform()))
    {
        OutError = TEXT("Character VMD output does not support scaled SkeletalMeshComponents. Set component/world scale to (1,1,1).");
        return false;
    }
    if (!HasUnitScale(ReferenceTransform))
    {
        OutError = TEXT("Character VMD reference scale must be (1,1,1).");
        return false;
    }
    const TArray<FTransform> BoneSpaceTransforms = Skeletal.GetBoneSpaceTransforms();
    const FReferenceSkeleton& ReferenceSkeleton = Mesh->GetRefSkeleton();
    if (BoneSpaceTransforms.Num() < ReferenceSkeleton.GetNum())
    {
        OutError = TEXT("The selected skeletal component did not produce a complete evaluated bone-space pose.");
        return false;
    }
    const FMMDCoordinateConverter Converter({ModelData.CentimetersPerMmdUnit});
    for (FResolvedBoneTrack& Track : BoneTracks)
    {
        if (!Track.Metadata || !BoneSpaceTransforms.IsValidIndex(Track.BoneIndex)) continue;
        const int32 ParentIndex = ReferenceSkeleton.GetParentIndex(Track.BoneIndex);
        FTransform LocalTransform;
        if (ParentIndex == INDEX_NONE)
        {
            LocalTransform = Skeletal.GetBoneTransform(Track.BoneIndex).GetRelativeTransform(ReferenceTransform);
        }
        else
        {
            LocalTransform = BoneSpaceTransforms[Track.BoneIndex];
        }
        if (!LocalTransform.GetScale3D().Equals(FVector::OneVector, 1.0e-4) && !bInOutWarnedScale)
        {
            OutReport.Warnings.Add(TEXT("One or more animated bone scale channels are ignored because VMD bone tracks cannot represent scale."));
            bInOutWarnedScale = true;
        }
        const FVector ReferenceLocalCm = Converter.ToUnrealDirection(Track.Metadata->RefLocalTranslationMmd) * ModelData.CentimetersPerMmdUnit;
        const FVector MotionTranslationCm = LocalTransform.GetTranslation() - ReferenceLocalCm;
        FDenseBoneSample& Sample = Track.Samples.AddDefaulted_GetRef();
        Sample.FrameNumber = FrameNumber;
        Sample.TranslationMmd = Converter.ToMmdPosition(MotionTranslationCm);
        Sample.RotationMmd = Converter.ToMmdRotation(LocalTransform.GetRotation());
        const FQuat4f* Previous = Track.Samples.Num() > 1 ? &Track.Samples[Track.Samples.Num() - 2].RotationMmd : nullptr;
        MakeQuaternionContinuous(Sample.RotationMmd, Previous);
    }
    for (FResolvedMorphTrack& Track : MorphTracks)
    {
        if (!Track.Metadata) continue;
        FDenseMorphSample& Sample = Track.Samples.AddDefaulted_GetRef();
        Sample.FrameNumber = FrameNumber;
        if (const float* OverrideWeight = Skeletal.GetMorphTargetCurves().Find(
            Track.Metadata->AssetName))
        {
            Sample.Weight = *OverrideWeight;
        }
        else
        {
            Skeletal.GetCurveValue(Track.Metadata->AssetName, 0.0f, Sample.Weight);
        }
    }
    return true;
}

/**
 * Reports the failure modes that silently produce a VMD which no longer matches
 * the authored animation: a dropped whole-body displacement bone, bones that were
 * filled from the reference pose because the animation has no track, and foot IK
 * controllers that stay static while the rest of the animation moves.
 */
void AnalyzeBoneTracks(const UMMDModelData& ModelData,
    const FMMDCharacterVmdExportSettings& Settings,
    const TArray<FResolvedBoneTrack>& BoneTracks,
    FMMDCharacterVmdExportReport& OutReport)
{
    const double Scale = FMath::Max(ModelData.CentimetersPerMmdUnit, UE_DOUBLE_SMALL_NUMBER);
    const double PositionToleranceMmd = FMath::Max(Settings.PositionToleranceCm, MinTolerance) / Scale;
    const double RotationToleranceDegrees = FMath::Max(Settings.RotationToleranceDegrees, MinTolerance);
    const auto JoinNames = [](const TArray<FString>& Names)
    {
        constexpr int32 MaxNames = 12;
        FString Result;
        const int32 Count = FMath::Min(Names.Num(), MaxNames);
        for (int32 Index = 0; Index < Count; ++Index)
        {
            if (Index > 0) Result += TEXT(", ");
            Result += Names[Index];
        }
        if (Names.Num() > MaxNames) Result += TEXT(", ...");
        return Result;
    };

    TArray<FString> ExcludedDisplacement;
    TArray<FString> NoTrackBones;
    TArray<FString> StaticIkControllers;
    bool bAnyMovingLegTrack = false;
    for (const FResolvedBoneTrack& Track : BoneTracks)
    {
        if (!Track.Metadata) continue;
        const FTrackDeviation Deviation = ComputeTrackDeviation(Track, Scale);
        const bool bMoving = IsTrackMoving(Deviation, PositionToleranceMmd, RotationToleranceDegrees);
        FMMDBoneSemanticMapping Mapping;
        const bool bHasSemantics = ResolveBoneSemantics(*Track.Metadata, Mapping);
        if (Track.bExportEnabled && bMoving && bHasSemantics && IsLegDeformSemantic(Mapping.Semantic))
        {
            bAnyMovingLegTrack = true;
        }
        if (Track.bBodyDisplacement)
        {
            if (!Track.bExportEnabled && bMoving)
            {
                ++OutReport.ExcludedBodyDisplacementBoneCount;
                ExcludedDisplacement.Add(FString::Printf(TEXT("%s (%.2f cm / %.2f deg)"),
                    *GetTrackDisplayName(Track), Deviation.TranslationCm, Deviation.RotationDegrees));
            }
            continue;
        }
        if (!Track.bExportEnabled) continue;
        if (Track.Samples.Num() > 1 && Track.ReferencePoseSampleCount >= Track.Samples.Num())
        {
            NoTrackBones.Add(GetTrackDisplayName(Track));
            continue;
        }
        if (bMoving) continue;
        if (bHasSemantics && IsLegIkControllerSemantic(Mapping.Semantic))
        {
            StaticIkControllers.Add(GetTrackDisplayName(Track));
        }
    }

    if (!ExcludedDisplacement.IsEmpty())
    {
        OutReport.Warnings.Add(FText::Format(
            MMDLoc::Text(TEXT("VmdCharacterExport_ExcludedDisplacementWarning")),
            FText::FromString(JoinNames(ExcludedDisplacement))).ToString());
    }
    if (!NoTrackBones.IsEmpty())
    {
        OutReport.NoTrackBoneCount = NoTrackBones.Num();
        OutReport.Warnings.Add(FText::Format(
            MMDLoc::Text(TEXT("VmdCharacterExport_NoTrackBoneWarning")),
            FText::AsNumber(NoTrackBones.Num()),
            FText::FromString(JoinNames(NoTrackBones))).ToString());
    }
    if (bAnyMovingLegTrack && !StaticIkControllers.IsEmpty())
    {
        OutReport.StaticIkControllerCount = StaticIkControllers.Num();
        OutReport.Warnings.Add(FText::Format(
            MMDLoc::Text(TEXT("VmdCharacterExport_StaticIkControllerWarning")),
            FText::AsNumber(StaticIkControllers.Num()),
            FText::FromString(JoinNames(StaticIkControllers))).ToString());
    }
}

bool CompileAndWrite(const UMMDModelData& ModelData, const FMMDCharacterVmdExportSettings& Settings, TArray<FResolvedBoneTrack>& BoneTracks, TArray<FResolvedMorphTrack>& MorphTracks, FMMDCharacterVmdExportReport& OutReport, FString& OutError)
{
    const double ReductionStartSeconds = FPlatformTime::Seconds();
    FMMDVmdMotion Motion;
    Motion.Header = TEXT("Vocaloid Motion Data 0002");
    Motion.ModelName = ModelData.ModelNameJP;
    const double PositionToleranceMmd = Settings.PositionToleranceCm / FMath::Max(ModelData.CentimetersPerMmdUnit, UE_DOUBLE_SMALL_NUMBER);
    AnalyzeBoneTracks(ModelData, Settings, BoneTracks, OutReport);
    uint32 SourceOrder = 0;
    for (const FResolvedBoneTrack& Track : BoneTracks)
    {
        if (!Track.bExportEnabled) continue;
        ReduceBoneTrack(Track, PositionToleranceMmd, Settings.RotationToleranceDegrees,
            Settings.KeyGenerationAlgorithm, Motion.BoneKeys, SourceOrder);
    }
    SourceOrder = 0;
    for (const FResolvedMorphTrack& Track : MorphTracks)
    {
        ReduceMorphTrack(Track, Settings.MorphTolerance, Settings.MorphZeroThreshold,
            Settings.KeyGenerationAlgorithm, Motion.MorphKeys, SourceOrder);
    }
    OutReport.BoneKeyCount = Motion.BoneKeys.Num();
    OutReport.MorphKeyCount = Motion.MorphKeys.Num();
    OutReport.ReductionSeconds = FPlatformTime::Seconds() - ReductionStartSeconds;
    const double WriteStartSeconds = FPlatformTime::Seconds();
    TArray<uint8> Bytes;
    if (!FMMDVmdWriter::WriteBytes(Motion, Bytes, OutError)) return false;
    FMMDVmdMotion RoundTrip;
    const FMMDParseResult ParseResult = FMMDVmdParser::ParseBytes(Bytes, RoundTrip);
    if (!ParseResult.bSuccess)
    {
        OutError = FString::Printf(TEXT("Character VMD writer round-trip validation failed at byte %lld: %s"), ParseResult.ErrorOffset, *ParseResult.Error);
        return false;
    }
    if (RoundTrip.BoneKeys.Num() != Motion.BoneKeys.Num() || RoundTrip.MorphKeys.Num() != Motion.MorphKeys.Num())
    {
        OutError = TEXT("Character VMD writer round-trip validation changed the number of bone or morph keys.");
        return false;
    }
    for (int32 Index = 0; Index < Motion.BoneKeys.Num(); ++Index)
    {
        if (RoundTrip.BoneKeys[Index].BoneNameJP != Motion.BoneKeys[Index].BoneNameJP || RoundTrip.BoneKeys[Index].FrameNumber != Motion.BoneKeys[Index].FrameNumber)
        {
            OutError = TEXT("Character VMD writer round-trip validation changed a bone key identity.");
            return false;
        }
    }
    for (int32 Index = 0; Index < Motion.MorphKeys.Num(); ++Index)
    {
        if (RoundTrip.MorphKeys[Index].MorphNameJP != Motion.MorphKeys[Index].MorphNameJP || RoundTrip.MorphKeys[Index].FrameNumber != Motion.MorphKeys[Index].FrameNumber)
        {
            OutError = TEXT("Character VMD writer round-trip validation changed a morph key identity.");
            return false;
        }
    }
    if (!FFileHelper::SaveArrayToFile(Bytes, *Settings.OutputFilename))
    {
        OutError = FString::Printf(TEXT("Unable to write Character VMD file: %s"), *Settings.OutputFilename);
        return false;
    }
    OutReport.WriteSeconds = FPlatformTime::Seconds() - WriteStartSeconds;
    return true;
}

bool ResolveExportTimeRange(const UMovieScene& MovieScene, const FMMDCharacterVmdExportSettings& Settings, double& OutStartSeconds, double& OutEndSeconds, FString& OutError)
{
    const TRange<FFrameNumber> PlaybackRange = MovieScene.GetPlaybackRange();
    if (!PlaybackRange.HasLowerBound() || !PlaybackRange.HasUpperBound())
    {
        OutError = TEXT("Level Sequence playback range must have finite start and end frames.");
        return false;
    }
    const FFrameRate TickResolution = MovieScene.GetTickResolution();
    const double PlaybackStartSeconds = TickResolution.AsSeconds(PlaybackRange.GetLowerBoundValue());
    const double PlaybackEndSeconds = TickResolution.AsSeconds(PlaybackRange.GetUpperBoundValue());
    if (PlaybackEndSeconds <= PlaybackStartSeconds)
    {
        OutError = TEXT("Level Sequence playback range is empty.");
        return false;
    }
    if (Settings.FrameRangeMode == EMMDCharacterFrameRangeMode::SequencerPlaybackRange)
    {
        OutStartSeconds = PlaybackStartSeconds;
        OutEndSeconds = PlaybackEndSeconds;
        return true;
    }
    const FFrameRate DisplayRate = MovieScene.GetDisplayRate();
    const FFrameTime DisplayPlaybackStart = FFrameRate::TransformTime(FFrameTime(PlaybackRange.GetLowerBoundValue()), TickResolution, DisplayRate);
    const FFrameTime DisplayPlaybackEnd = FFrameRate::TransformTime(FFrameTime(PlaybackRange.GetUpperBoundValue()), TickResolution, DisplayRate);
    const int32 FirstReadableFrame = DisplayPlaybackStart.CeilToFrame().Value;
    const int32 LastReadableFrame = DisplayPlaybackEnd.CeilToFrame().Value - 1;
    const int32 EffectiveEndFrame = Settings.CustomEndFrame == -1 ? LastReadableFrame : Settings.CustomEndFrame;
    if (Settings.CustomStartFrame < FirstReadableFrame || Settings.CustomStartFrame > LastReadableFrame)
    {
        OutError = FString::Printf(TEXT("Custom start frame %d is outside the readable Sequencer range [%d, %d]."), Settings.CustomStartFrame, FirstReadableFrame, LastReadableFrame);
        return false;
    }
    if (EffectiveEndFrame < Settings.CustomStartFrame || EffectiveEndFrame > LastReadableFrame)
    {
        OutError = FString::Printf(TEXT("Custom end frame %d must be between start frame %d and Sequencer frame %d."), EffectiveEndFrame, Settings.CustomStartFrame, LastReadableFrame);
        return false;
    }
    OutStartSeconds = DisplayRate.AsSeconds(FFrameTime(FFrameNumber(Settings.CustomStartFrame)));
    OutEndSeconds = FMath::Min(DisplayRate.AsSeconds(FFrameTime(FFrameNumber(EffectiveEndFrame + 1))), PlaybackEndSeconds);
    return OutEndSeconds > OutStartSeconds;
}

bool ValidateCommonSettings(const FMMDCharacterVmdExportSettings& Settings, UMMDModelData*& OutModelData, FString& OutError)
{
    if (Settings.OutputFilename.IsEmpty() || !FPaths::GetExtension(Settings.OutputFilename).Equals(TEXT("vmd"), ESearchCase::IgnoreCase))
    {
        OutError = TEXT("Character VMD output path must end in .vmd.");
        return false;
    }
    OutModelData = Settings.ModelData.Get();
    if (!OutModelData)
    {
        OutError = TEXT("Character VMD output requires MMD Model Data.");
        return false;
    }
    return true;
}
}

int32 FMMDCharacterVmdExporter::EstimateParticipatingBoneCount(
    const USkeletalMesh& Mesh, const UMMDModelData& ModelData,
    const FMMDCharacterVmdExportSettings& Settings)
{
    FMMDCharacterVmdExportReport Report;
    TArray<FResolvedBoneTrack> BoneTracks;
    TArray<FResolvedMorphTrack> MorphTracks;
    FString Error;
    return BuildResolvedTracks(
        Mesh, ModelData, Settings, Report, BoneTracks, MorphTracks, Error)
        ? Report.ExportedBoneCount
        : 0;
}

bool FMMDCharacterVmdExporter::ExportSequencer(ULevelSequence& Sequence, const FMMDCharacterVmdExportSettings& Settings, FMMDCharacterVmdExportReport& OutReport, FString& OutError)
{
    const double TotalStartSeconds = FPlatformTime::Seconds();
    OutReport = {};
    OutError.Reset();
    UMMDModelData* ModelData = nullptr;
    if (!ValidateCommonSettings(Settings, ModelData, OutError)) return false;
    if (&Sequence != ULevelSequenceEditorBlueprintLibrary::GetCurrentLevelSequence())
    {
        OutError = TEXT("Character VMD output requires the target Level Sequence to be open in Sequencer.");
        return false;
    }
    if (!Settings.CharacterBinding.IsValid())
    {
        OutError = TEXT("Select a valid Skeletal Mesh binding for Character VMD output.");
        return false;
    }
    TSharedPtr<ISequencer> Sequencer = ResolveOpenSequencer(Sequence);
    if (!Sequencer.IsValid())
    {
        OutError = TEXT("Unable to access the open Sequencer for synchronous character sampling.");
        return false;
    }
    UMovieScene* MovieScene = Sequence.GetMovieScene();
    if (!MovieScene)
    {
        OutError = TEXT("Level Sequence has no MovieScene.");
        return false;
    }
    double StartSeconds = 0.0;
    double EndSeconds = 0.0;
    if (!ResolveExportTimeRange(*MovieScene, Settings, StartSeconds, EndSeconds, OutError)) return false;
    const double DurationSeconds = EndSeconds - StartSeconds;
    const int32 SampleCount = FMath::Max(1, FMath::CeilToInt(DurationSeconds * 30.0 - 1.0e-9));
    const FFrameTime OriginalPosition = Sequencer->GetGlobalTime().Time;
    ON_SCOPE_EXIT
    {
        Sequencer->SetGlobalTime(OriginalPosition, true);
        Sequencer->ForceEvaluate();
    };
    const FFrameRate TickResolution = MovieScene->GetTickResolution();
    Sequencer->SetGlobalTime(TickResolution.AsFrameTime(StartSeconds), true);
    Sequencer->ForceEvaluate();
    const TArray<UObject*> CharacterObjects = ULevelSequenceEditorBlueprintLibrary::GetBoundObjects(
        MakeRootBindingId(Settings.CharacterBinding));
    USkeletalMeshComponent* Skeletal = ResolveSkeletalComponent(CharacterObjects);
    if (!Skeletal)
    {
        OutError = TEXT("Character binding does not resolve to a SkeletalMeshComponent at the export start time.");
        return false;
    }
    USkeletalMesh* Mesh = Skeletal->GetSkeletalMeshAsset();
    if (!Mesh)
    {
        OutError = TEXT("Selected character has no Skeletal Mesh.");
        return false;
    }
    if (ModelData->SkeletalMesh.LoadSynchronous() != Mesh)
    {
        OutError = FString::Printf(TEXT("Selected character mesh '%s' does not match Model Data '%s'."), *Mesh->GetName(), *ModelData->GetName());
        return false;
    }
    TArray<FResolvedBoneTrack> BoneTracks;
    TArray<FResolvedMorphTrack> MorphTracks;
    if (!BuildResolvedTracks(*Mesh, *ModelData, Settings, OutReport, BoneTracks, MorphTracks, OutError)) return false;
    for (FResolvedBoneTrack& Track : BoneTracks) Track.Samples.Reserve(SampleCount);
    for (FResolvedMorphTrack& Track : MorphTracks) Track.Samples.Reserve(SampleCount);
    bool bWarnedScale = false;
    FTransform LockedReference = FTransform::Identity;
    bool bHasLockedReference = false;
    bool bBakeFailed = false;
    bool bCancelled = false;
    int32 BakedSampleCount = 0;
    FScopedSlowTask SlowTask(static_cast<float>(SampleCount),
        MMDLoc::Text(TEXT("VmdCharacterExport_BakeSequencerProgress")));
    SlowTask.MakeDialog(true);
    const double SamplingStartSeconds = FPlatformTime::Seconds();

    auto CaptureBakedFrame = [&]()
    {
        if (bBakeFailed || bCancelled) return;
        if (SlowTask.ShouldCancel())
        {
            bCancelled = true;
            return;
        }
        SlowTask.EnterProgressFrame(1.0f);
        FTransform CurrentReference;
        if (!ResolveReferenceTransform(Settings, CurrentReference, OutError))
        {
            bBakeFailed = true;
            return;
        }
        if (Settings.ReferenceEvaluation == EMMDCharacterReferenceEvaluation::LockAtExportStart)
        {
            if (!bHasLockedReference)
            {
                LockedReference = CurrentReference;
                bHasLockedReference = true;
            }
            CurrentReference = LockedReference;
        }
        if (!SampleComponentPose(*Skeletal, *ModelData, CurrentReference,
            static_cast<uint32>(BakedSampleCount), BoneTracks, MorphTracks,
            bWarnedScale, OutReport, OutError))
        {
            bBakeFailed = true;
            return;
        }
        ++BakedSampleCount;
    };

    TStrongObjectPtr<UAnimSeqExportOption> BakeOptions(
        NewObject<UAnimSeqExportOption>(GetTransientPackage()));
    BakeOptions->bExportTransforms = true;
    BakeOptions->bExportMorphTargets = Settings.bIncludeMorphs;
    BakeOptions->bExportAttributeCurves = false;
    BakeOptions->bExportMaterialCurves = false;
    BakeOptions->bRecordInWorldSpace = false;
    BakeOptions->bEvaluateAllSkeletalMeshComponents = true;
    BakeOptions->bTransactRecording = false;
    BakeOptions->bUseCustomFrameRate = true;
    BakeOptions->CustomFrameRate = FFrameRate(30, 1);
    if (Settings.FrameRangeMode == EMMDCharacterFrameRangeMode::CustomRange)
    {
        BakeOptions->bUseCustomTimeRange = true;
        BakeOptions->CustomDisplayRate = MovieScene->GetDisplayRate();
        BakeOptions->CustomStartFrame = Settings.CustomStartFrame;
        BakeOptions->CustomEndFrame = Settings.CustomEndFrame == -1
            ? FMath::Max(Settings.CustomStartFrame, MovieScene->GetDisplayRate().AsFrameTime(EndSeconds).CeilToFrame().Value - 1)
            : Settings.CustomEndFrame;
    }

    FAnimExportSequenceParameters BakeParameters;
    BakeParameters.Player = Sequencer.Get();
    BakeParameters.MovieSceneSequence = &Sequence;
    BakeParameters.RootMovieSceneSequence = Sequencer->GetRootMovieSceneSequence();
    BakeParameters.RootToLocalTransform = Sequencer->GetFocusedMovieSceneSequenceTransformUnwarped();
    BakeParameters.bForceUseOfMovieScenePlaybackRange = true;

    bool bBaked = false;
    {
        const bool bPostProcessWasDisabled = Skeletal->GetDisablePostProcessBlueprint();
        Skeletal->SetDisablePostProcessBlueprint(true);
        ON_SCOPE_EXIT
        {
            if (IsValid(Skeletal))
            {
                Skeletal->SetDisablePostProcessBlueprint(bPostProcessWasDisabled);
            }
        };

        bBaked = MovieSceneToolHelpers::BakeToSkelMeshToCallbacks(
            BakeParameters,
            Skeletal,
            BakeOptions.Get(),
            FInitAnimationCB(),
            FStartAnimationCB::CreateLambda([&](FFrameNumber) { CaptureBakedFrame(); }),
            FTickAnimationCB::CreateLambda([&](float, FFrameNumber) { CaptureBakedFrame(); }),
            FEndAnimationCB());
    }

    OutReport.SamplingSeconds = FPlatformTime::Seconds() - SamplingStartSeconds;
    OutReport.SampleCount = BakedSampleCount;
    if (bCancelled)
    {
        OutError = MMDLoc::String(TEXT("VmdCharacterExport_Cancelled"));
        return false;
    }
    if (!bBaked || bBakeFailed || BakedSampleCount == 0)
    {
        if (OutError.IsEmpty()) OutError = TEXT("Unable to bake the Sequencer character pose for VMD output.");
        return false;
    }
    const bool bSuccess = CompileAndWrite(*ModelData, Settings, BoneTracks, MorphTracks, OutReport, OutError);
    OutReport.TotalSeconds = FPlatformTime::Seconds() - TotalStartSeconds;
    return bSuccess;
}

bool FMMDCharacterVmdExporter::ExportAnimationSequence(UAnimSequence& Sequence, const FMMDCharacterVmdExportSettings& Settings, FMMDCharacterVmdExportReport& OutReport, FString& OutError)
{
    const double TotalStartSeconds = FPlatformTime::Seconds();
    OutReport = {};
    OutError.Reset();
    UMMDModelData* ModelData = nullptr;
    if (!ValidateCommonSettings(Settings, ModelData, OutError)) return false;
    USkeletalMesh* PreviewMesh = Sequence.GetPreviewMesh();
    if (!PreviewMesh)
    {
        OutError = TEXT("Animation Sequence has no preview Skeletal Mesh. Assign the MMD model as its Preview Mesh before exporting.");
        return false;
    }
    if (ModelData->SkeletalMesh.LoadSynchronous() != PreviewMesh)
    {
        OutError = TEXT("Animation Sequence preview mesh does not match the selected MMD Model Data.");
        return false;
    }
    TArray<FResolvedBoneTrack> BoneTracks;
    TArray<FResolvedMorphTrack> MorphTracks;
    if (!BuildResolvedTracks(*PreviewMesh, *ModelData, Settings, OutReport, BoneTracks, MorphTracks, OutError)) return false;
    const int32 LastFrame = FMath::Max(0, FMath::RoundToInt(Sequence.GetPlayLength() * 30.0));
    const int32 SampleCount = LastFrame + 1;
    OutReport.SampleCount = SampleCount;
    for (FResolvedBoneTrack& Track : BoneTracks) Track.Samples.Reserve(SampleCount);
    for (FResolvedMorphTrack& Track : MorphTracks) Track.Samples.Reserve(SampleCount);
    bool bWarnedScale = false;
    FScopedSlowTask SlowTask(static_cast<float>(SampleCount),
        MMDLoc::Text(TEXT("VmdCharacterExport_SampleAnimationProgress")));
    SlowTask.MakeDialog(true);
    const double SamplingStartSeconds = FPlatformTime::Seconds();
    for (int32 Frame = 0; Frame <= LastFrame; ++Frame)
    {
        if (SlowTask.ShouldCancel())
        {
            OutError = MMDLoc::String(TEXT("VmdCharacterExport_AnimationCancelled"));
            return false;
        }
        SlowTask.EnterProgressFrame(1.0f);
        const double TimeSeconds = FMath::Min(
            static_cast<double>(Sequence.GetPlayLength()), static_cast<double>(Frame) / 30.0);
        SampleAnimationSequencePose(Sequence, *ModelData, TimeSeconds, static_cast<uint32>(Frame),
            BoneTracks, MorphTracks, bWarnedScale, OutReport);
    }
    OutReport.SamplingSeconds = FPlatformTime::Seconds() - SamplingStartSeconds;
    const bool bSuccess = CompileAndWrite(*ModelData, Settings, BoneTracks, MorphTracks, OutReport, OutError);
    OutReport.TotalSeconds = FPlatformTime::Seconds() - TotalStartSeconds;
    return bSuccess;
}
