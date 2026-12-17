#include "Export/MMDSequencerCameraVmdExporter.h"

#include "Camera/CameraActor.h"
#include "Camera/CameraComponent.h"
#include "Camera/MMDCineCameraActor.h"
#include "CineCameraComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/SceneComponent.h"
#include "GameFramework/Actor.h"
#include "Import/MMDLocalization.h"
#include "LevelSequence.h"
#include "LevelSequenceEditorBlueprintLibrary.h"
#include "Math/MMDCoordinateConverter.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"
#include "Misc/ScopedSlowTask.h"
#include "MovieScene.h"
#include "MovieSceneObjectBindingID.h"
#include "MovieSceneSequenceID.h"
#include "MovieSceneSequencePlayer.h"
#include "Sections/MovieSceneCameraCutSection.h"
#include "Tracks/MovieSceneCameraCutTrack.h"
#include "VMD/MMDVmdWriter.h"

namespace
{
using namespace MMD;

constexpr double MmdCameraOrthoReferenceWidth = 25.0;
constexpr double MmdCameraOrthoReferenceDistance = 45.0;

FMovieSceneObjectBindingID MakeRootBindingId(const FGuid& Guid)
{
    return FMovieSceneObjectBindingID(
        UE::MovieScene::FFixedObjectBindingID(Guid, MovieSceneSequenceID::Root));
}

UCameraComponent* ResolveCameraComponent(const TArray<UObject*>& BoundObjects)
{
    for (UObject* Object : BoundObjects)
    {
        if (UCameraComponent* Camera = Cast<UCameraComponent>(Object)) return Camera;
        if (ACameraActor* CameraActor = Cast<ACameraActor>(Object)) return CameraActor->GetCameraComponent();
        if (AActor* Actor = Cast<AActor>(Object))
        {
            if (UCameraComponent* Camera = Actor->FindComponentByClass<UCameraComponent>()) return Camera;
        }
        if (USceneComponent* Component = Cast<USceneComponent>(Object))
        {
            if (UCameraComponent* Camera = Cast<UCameraComponent>(Component)) return Camera;
            if (AActor* Owner = Component->GetOwner())
            {
                if (UCameraComponent* Camera = Owner->FindComponentByClass<UCameraComponent>()) return Camera;
            }
        }
    }
    return nullptr;
}

AActor* ResolveActor(UObject* Object)
{
    if (AActor* Actor = Cast<AActor>(Object)) return Actor;
    if (USceneComponent* Component = Cast<USceneComponent>(Object)) return Component->GetOwner();
    return nullptr;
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

bool ResolveOriginTransform(const FMMDVmdCameraExportSettings& Settings, FTransform& OutTransform, FString& OutError)
{
    if (!Settings.ReferenceBinding.IsValid())
    {
        OutTransform = FTransform(FQuat::Identity, Settings.ManualOriginWorldCm, FVector::OneVector);
        return true;
    }

    const TArray<UObject*> BoundObjects = ULevelSequenceEditorBlueprintLibrary::GetBoundObjects(
        MakeRootBindingId(Settings.ReferenceBinding));
    if (BoundObjects.IsEmpty())
    {
        OutError = MMDLoc::String(TEXT("VmdCameraExport_BindingNotResolvedAtTime"));
        return false;
    }

    for (UObject* BoundObject : BoundObjects)
    {
        AActor* Actor = ResolveActor(BoundObject);
        switch (Settings.OriginSource)
        {
        case EMMDVmdCameraOriginSource::ActorTransform:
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

        case EMMDVmdCameraOriginSource::ComponentTransform:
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

        case EMMDVmdCameraOriginSource::BoneOrSocketTransform:
            if (USkeletalMeshComponent* BoundSkeletal = Cast<USkeletalMeshComponent>(BoundObject))
            {
                if (BoundSkeletal->GetBoneIndex(Settings.ComponentOrBoneName) != INDEX_NONE ||
                    BoundSkeletal->DoesSocketExist(Settings.ComponentOrBoneName))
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

    OutError = MMDLoc::String(TEXT("VmdCameraExport_OriginUnresolved"));
    return false;
}

void BakeOriginScaleToWorldUnit(FTransform& Transform)
{
    Transform.SetScale3D(FVector::OneVector);
}

UMovieSceneCameraCutSection* ResolveCameraCutSection(UMovieSceneCameraCutTrack& Track,
    FFrameNumber TickFrame, FString& OutError)
{
    UMovieSceneCameraCutSection* Result = nullptr;
    for (UMovieSceneSection* SectionBase : Track.GetAllSections())
    {
        UMovieSceneCameraCutSection* Section = Cast<UMovieSceneCameraCutSection>(SectionBase);
        if (!Section || !Section->IsActive() || !Section->IsTimeWithinSection(TickFrame)) continue;
        if (Result)
        {
            OutError = FText::Format(
                MMDLoc::Text(TEXT("VmdCameraExport_OverlappingCameraSections")),
                FText::AsNumber(TickFrame.Value)).ToString();
            return nullptr;
        }
        Result = Section;
    }
    if (!Result)
    {
        OutError = FText::Format(
            MMDLoc::Text(TEXT("VmdCameraExport_NoActiveCamera")),
            FText::AsNumber(TickFrame.Value)).ToString();
    }
    return Result;
}

double ComputeVerticalFovDegrees(const UCameraComponent& Camera)
{
    if (const UCineCameraComponent* CineCamera = Cast<UCineCameraComponent>(&Camera))
    {
        const double SensorHeight = static_cast<double>(CineCamera->Filmback.SensorHeight);
        const double FocalLength = static_cast<double>(CineCamera->CurrentFocalLength);
        if (SensorHeight > UE_DOUBLE_SMALL_NUMBER && FocalLength > UE_DOUBLE_SMALL_NUMBER)
        {
            return FMath::RadiansToDegrees(2.0 * FMath::Atan(SensorHeight / (2.0 * FocalLength)));
        }
    }

    const double HorizontalFovRadians = FMath::DegreesToRadians(static_cast<double>(Camera.FieldOfView));
    const double AspectRatio = FMath::Max(static_cast<double>(Camera.AspectRatio), UE_DOUBLE_SMALL_NUMBER);
    return FMath::RadiansToDegrees(2.0 * FMath::Atan(FMath::Tan(HorizontalFovRadians * 0.5) / AspectRatio));
}

bool TryGetMmdRigDistanceCentimeters(const UCameraComponent& Camera, double& OutDistance)
{
    const AMMDCineCameraActor* MmdActor = Cast<AMMDCineCameraActor>(Camera.GetOwner());
    if (!MmdActor || Camera.GetAttachParent() != MmdActor->MmdCameraTarget) return false;

    const FVector RelativeLocation = Camera.GetRelativeLocation();
    const FQuat RelativeRotation = Camera.GetRelativeRotation().Quaternion();
    if (!FMath::IsNearlyZero(RelativeLocation.Y, 1.0e-3) ||
        !FMath::IsNearlyZero(RelativeLocation.Z, 1.0e-3) ||
        !RelativeRotation.Equals(FQuat::Identity, 1.0e-4))
    {
        return false;
    }

    OutDistance = RelativeLocation.X;
    return true;
}

double ResolveDistanceCentimeters(const UCameraComponent& Camera,
    const FMMDVmdCameraExportSettings& Settings, const FMMDCoordinateConverter& Converter,
    bool bPerspective, bool& bOutUsedGeneric)
{
    const double Scale = Converter.GetSettings().CentimetersPerMmdUnit;
    double Distance = Settings.GenericDistanceMmd * Scale;
    bOutUsedGeneric = !TryGetMmdRigDistanceCentimeters(Camera, Distance);

    if (!bPerspective && Camera.OrthoWidth > UE_DOUBLE_SMALL_NUMBER)
    {
        const double Sign = Distance < 0.0 ? -1.0 : 1.0;
        const double DistanceMmd = static_cast<double>(Camera.OrthoWidth) *
            MmdCameraOrthoReferenceDistance / (MmdCameraOrthoReferenceWidth * Scale);
        Distance = Sign * DistanceMmd * Scale;
    }
    return Distance;
}

float UnwrapAngle(float Current, float Previous)
{
    double Result = Current;
    while (Result - Previous > PI) Result -= 2.0 * PI;
    while (Result - Previous < -PI) Result += 2.0 * PI;
    return static_cast<float>(Result);
}

void UnwrapEuler(FVector3f& Current, const FVector3f& Previous)
{
    Current.X = UnwrapAngle(Current.X, Previous.X);
    Current.Y = UnwrapAngle(Current.Y, Previous.Y);
    Current.Z = UnwrapAngle(Current.Z, Previous.Z);
}

bool ResolveExportTimeRange(const UMovieScene& MovieScene,
    const FMMDVmdCameraExportSettings& Settings,
    double& OutStartSeconds, double& OutEndSeconds, FString& OutError)
{
    const TRange<FFrameNumber> PlaybackRange = MovieScene.GetPlaybackRange();
    if (!PlaybackRange.HasLowerBound() || !PlaybackRange.HasUpperBound())
    {
        OutError = MMDLoc::String(TEXT("VmdCameraExport_PlaybackRangeFinite"));
        return false;
    }

    const FFrameRate TickResolution = MovieScene.GetTickResolution();
    const double PlaybackStartSeconds = TickResolution.AsSeconds(PlaybackRange.GetLowerBoundValue());
    const double PlaybackEndSeconds = TickResolution.AsSeconds(PlaybackRange.GetUpperBoundValue());
    if (PlaybackEndSeconds <= PlaybackStartSeconds)
    {
        OutError = MMDLoc::String(TEXT("VmdCameraExport_PlaybackRangeEmpty"));
        return false;
    }

    if (Settings.FrameRangeMode == EMMDVmdCameraFrameRangeMode::SequencerPlaybackRange)
    {
        OutStartSeconds = PlaybackStartSeconds;
        OutEndSeconds = PlaybackEndSeconds;
        return true;
    }

    const FFrameRate DisplayRate = MovieScene.GetDisplayRate();
    const FFrameTime DisplayPlaybackStart = FFrameRate::TransformTime(
        FFrameTime(PlaybackRange.GetLowerBoundValue()), TickResolution, DisplayRate);
    const FFrameTime DisplayPlaybackEnd = FFrameRate::TransformTime(
        FFrameTime(PlaybackRange.GetUpperBoundValue()), TickResolution, DisplayRate);
    const int32 FirstReadableFrame = DisplayPlaybackStart.CeilToFrame().Value;
    const int32 LastReadableFrame = DisplayPlaybackEnd.CeilToFrame().Value - 1;

    const int32 EffectiveEndFrame = Settings.CustomEndFrame == -1
        ? LastReadableFrame
        : Settings.CustomEndFrame;
    if (Settings.CustomStartFrame < FirstReadableFrame ||
        Settings.CustomStartFrame > LastReadableFrame)
    {
        OutError = FText::Format(
            MMDLoc::Text(TEXT("VmdCameraExport_CustomStartOutOfRange")),
            FText::AsNumber(Settings.CustomStartFrame),
            FText::AsNumber(FirstReadableFrame),
            FText::AsNumber(LastReadableFrame)).ToString();
        return false;
    }
    if (EffectiveEndFrame < Settings.CustomStartFrame || EffectiveEndFrame > LastReadableFrame)
    {
        OutError = FText::Format(
            MMDLoc::Text(TEXT("VmdCameraExport_CustomEndOutOfRange")),
            FText::AsNumber(EffectiveEndFrame),
            FText::AsNumber(Settings.CustomStartFrame),
            FText::AsNumber(LastReadableFrame)).ToString();
        return false;
    }

    OutStartSeconds = DisplayRate.AsSeconds(FFrameTime(FFrameNumber(Settings.CustomStartFrame)));
    const double EndFrameExclusiveSeconds = DisplayRate.AsSeconds(
        FFrameTime(FFrameNumber(EffectiveEndFrame + 1)));
    OutEndSeconds = FMath::Min(EndFrameExclusiveSeconds, PlaybackEndSeconds);
    if (OutEndSeconds <= OutStartSeconds)
    {
        OutError = MMDLoc::String(TEXT("VmdCameraExport_CustomRangeEmpty"));
        return false;
    }
    return true;
}
}

bool FMMDSequencerCameraVmdExporter::ExportCurrentSequence(ULevelSequence& Sequence,
    const FMMDVmdCameraExportSettings& Settings, FMMDVmdCameraExportReport& OutReport,
    FString& OutError)
{
    OutReport = {};
    OutError.Reset();

    if (&Sequence != ULevelSequenceEditorBlueprintLibrary::GetCurrentLevelSequence())
    {
        OutError = MMDLoc::String(TEXT("VmdCameraExport_SequenceNotOpen"));
        return false;
    }
    if (Settings.OutputFilename.IsEmpty() ||
        !FPaths::GetExtension(Settings.OutputFilename).Equals(TEXT("vmd"), ESearchCase::IgnoreCase))
    {
        OutError = MMDLoc::String(TEXT("VmdCameraExport_InvalidOutputPath"));
        return false;
    }

    UMovieScene* MovieScene = Sequence.GetMovieScene();
    if (!MovieScene)
    {
        OutError = MMDLoc::String(TEXT("VmdCameraExport_NoMovieScene"));
        return false;
    }
    UMovieSceneCameraCutTrack* CameraCutTrack = Cast<UMovieSceneCameraCutTrack>(MovieScene->GetCameraCutTrack());
    if (!CameraCutTrack || CameraCutTrack->GetAllSections().IsEmpty())
    {
        OutError = MMDLoc::String(TEXT("VmdCameraExport_NoCameraCutTrack"));
        return false;
    }

    const FFrameRate TickResolution = MovieScene->GetTickResolution();
    double StartSeconds = 0.0;
    double EndSeconds = 0.0;
    if (!ResolveExportTimeRange(*MovieScene, Settings, StartSeconds, EndSeconds, OutError)) return false;
    const double DurationSeconds = EndSeconds - StartSeconds;

    const int32 SampleCount = FMath::Max(1, FMath::CeilToInt(DurationSeconds * 30.0 - 1.0e-9));
    OutReport.SampleCount = SampleCount;

    const FMovieSceneSequencePlaybackParams OriginalPosition =
        ULevelSequenceEditorBlueprintLibrary::GetGlobalPosition(EMovieSceneTimeUnit::TickResolution);
    ON_SCOPE_EXIT
    {
        ULevelSequenceEditorBlueprintLibrary::SetGlobalPosition(
            OriginalPosition, EMovieSceneTimeUnit::TickResolution);
    };

    const FMMDCoordinateConverter Converter;
    TArray<FMMDVmdCameraSample> Samples;
    Samples.Reserve(SampleCount);

    FTransform LockedOrigin = FTransform::Identity;
    bool bHasLockedOrigin = false;
    FVector3f PreviousEuler = FVector3f::ZeroVector;
    bool bHasPreviousEuler = false;
    FGuid PreviousCameraGuid;
    bool bWarnedGenericDistance = false;

    FScopedSlowTask SlowTask(static_cast<float>(SampleCount),
        MMDLoc::Text(TEXT("VmdCameraExport_BakingProgress")));
    SlowTask.MakeDialog(true);

    for (int32 VmdFrame = 0; VmdFrame < SampleCount; ++VmdFrame)
    {
        if (SlowTask.ShouldCancel())
        {
            OutError = MMDLoc::String(TEXT("VmdCameraExport_Cancelled"));
            return false;
        }
        SlowTask.EnterProgressFrame(1.0f);

        const double TimeSeconds = StartSeconds + static_cast<double>(VmdFrame) / 30.0;
        const FFrameTime TickFrameTime = TickResolution.AsFrameTime(TimeSeconds);
        FMovieSceneSequencePlaybackParams Position(TickFrameTime, EUpdatePositionMethod::Jump);
        Position.bHasJumped = true;
        ULevelSequenceEditorBlueprintLibrary::SetGlobalPosition(
            Position, EMovieSceneTimeUnit::TickResolution);

        const FFrameNumber TickFrame = TickFrameTime.FloorToFrame();
        UMovieSceneCameraCutSection* CameraSection = ResolveCameraCutSection(*CameraCutTrack, TickFrame, OutError);
        if (!CameraSection) return false;

        const TArray<UObject*> CameraObjects = ULevelSequenceEditorBlueprintLibrary::GetBoundObjects(
            CameraSection->GetCameraBindingID());
        UCameraComponent* Camera = ResolveCameraComponent(CameraObjects);
        if (!Camera)
        {
            OutError = FText::Format(
                MMDLoc::Text(TEXT("VmdCameraExport_CameraBindingNoCamera")),
                FText::AsNumber(VmdFrame)).ToString();
            return false;
        }

        FTransform CurrentOrigin;
        if (!ResolveOriginTransform(Settings, CurrentOrigin, OutError)) return false;
        BakeOriginScaleToWorldUnit(CurrentOrigin);
        if (Settings.OriginEvaluation == EMMDVmdCameraOriginEvaluation::LockAtExportStart)
        {
            if (!bHasLockedOrigin)
            {
                LockedOrigin = CurrentOrigin;
                bHasLockedOrigin = true;
            }
            CurrentOrigin = LockedOrigin;
        }

        FTransform CameraWorld = Camera->GetComponentTransform();
        CameraWorld.SetScale3D(FVector::OneVector);
        FTransform CameraInOrigin = CameraWorld.GetRelativeTransform(CurrentOrigin);
        CameraInOrigin.SetScale3D(FVector::OneVector);

        const bool bPerspective = Camera->ProjectionMode == ECameraProjectionMode::Perspective;
        bool bUsedGenericDistance = false;
        const double DistanceCentimeters = ResolveDistanceCentimeters(
            *Camera, Settings, Converter, bPerspective, bUsedGenericDistance);
        if (bUsedGenericDistance && !bWarnedGenericDistance)
        {
            OutReport.Warnings.Add(MMDLoc::String(TEXT("VmdCameraExport_GenericDistanceWarning")));
            bWarnedGenericDistance = true;
        }

        FMMDMmdCameraPose Pose = Converter.ToMmdCamera(
            CameraInOrigin,
            DistanceCentimeters,
            ComputeVerticalFovDegrees(*Camera),
            bPerspective);

        const FGuid CameraGuid = CameraSection->GetCameraBindingID().GetGuid();
        const bool bCutStart = VmdFrame == 0 || CameraGuid != PreviousCameraGuid;
        if (bCutStart)
        {
            ++OutReport.ShotCount;
            bHasPreviousEuler = false;
        }
        if (bHasPreviousEuler)
        {
            UnwrapEuler(Pose.RotationEulerRadians, PreviousEuler);
        }
        PreviousEuler = Pose.RotationEulerRadians;
        bHasPreviousEuler = true;
        PreviousCameraGuid = CameraGuid;

        FMMDVmdCameraSample& Sample = Samples.AddDefaulted_GetRef();
        Sample.FrameNumber = VmdFrame;
        Sample.Pose = Pose;
        Sample.bCutStart = bCutStart;
    }

    TArray<FMMDVmdCameraKey> CameraKeys;
    if (!FMMDVmdCameraCompiler::Compile(
        Samples, Settings.CompileSettings, CameraKeys, OutReport.CompileReport, OutError))
    {
        return false;
    }

    FMMDVmdMotion Motion;
    Motion.Header = TEXT("Vocaloid Motion Data 0002");
    Motion.ModelName = TEXT("カメラ・照明");
    Motion.CameraKeys = MoveTemp(CameraKeys);
    if (!FMMDVmdWriter::WriteFile(Settings.OutputFilename, Motion, OutError))
    {
        return false;
    }

    return true;
}
