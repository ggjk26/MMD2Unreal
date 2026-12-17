#include "Import/MMDVmdAssetImporter.h"

#include "Animation/AnimCurveTypes.h"
#include "Animation/AnimData/CurveIdentifier.h"
#include "Animation/AnimData/IAnimationDataController.h"
#include "Animation/AnimData/IAnimationDataModel.h"
#include "Animation/AnimEnums.h"
#include "Animation/AnimSequence.h"
#include "Animation/Skeleton.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "Bindings/MovieSceneSpawnableActorBinding.h"
#include "CineCameraActor.h"
#include "CineCameraComponent.h"
#include "Camera/MMDCineCameraActor.h"
#include "Channels/MovieSceneByteChannel.h"
#include "Channels/MovieSceneChannelData.h"
#include "Channels/MovieSceneCurveChannelCommon.h"
#include "Channels/MovieSceneDoubleChannel.h"
#include "Channels/MovieSceneFloatChannel.h"
#include "Engine/SkeletalMesh.h"
#include "Evaluation/MMDPoseEvaluator.h"
#include "ExtensionLibraries/MovieSceneSequenceExtensions.h"
#include "Import/MMDImportData.h"
#include "Import/MMDImportNames.h"
#include "Import/MMDImportOptions.h"
#include "Import/MMDLocalization.h"
#include "LevelSequence.h"
#include "Math/MMDCoordinateConverter.h"
#include "MMD2UnrealCoreModule.h"
#include "MMDDataVersion.h"
#include "Misc/FileHelper.h"
#include "Misc/SecureHash.h"
#include "MovieScene.h"
#include "MovieSceneCommonHelpers.h"
#include "MovieSceneBindingProxy.h"
#include "MovieSceneBindingReferences.h"
#include "MovieScenePossessable.h"
#include "Sections/MovieScene3DTransformSection.h"
#include "Sections/MovieSceneByteSection.h"
#include "Sections/MovieSceneCameraCutSection.h"
#include "Sections/MovieSceneDoubleSection.h"
#include "Sections/MovieSceneFloatSection.h"
#include "Tracks/MovieScene3DTransformTrack.h"
#include "Tracks/MovieSceneByteTrack.h"
#include "Tracks/MovieSceneCameraCutTrack.h"
#include "Tracks/MovieSceneFloatTrack.h"
#include "Tracks/MovieSceneDoubleTrack.h"
#include "Tracks/MovieSceneSpawnTrack.h"
#include "TrackInstancePropertyBindings.h"
#include "UObject/Package.h"
#include "VMD/MMDVmdCameraEvaluator.h"
#include "VMD/MMDVmdParser.h"

namespace
{
using namespace MMD;

int32 ToFrameRate(EMMDSequencerFrameRate Rate)
{
    return Rate == EMMDSequencerFrameRate::Fps60 ? 60 : 30;
}

double ComputeMmdCameraFocalLength(double ViewAngleDegrees, double SensorHeightMm)
{
    // MMD Tools defines VMD ViewAngle as vertical FOV.  CineCamera derives its
    // horizontal FOV from the filmback, so use the fixed sensor height here.
    const double SafeFov = FMath::Clamp(ViewAngleDegrees, 1.0, 170.0);
    const double Tangent = FMath::Tan(FMath::DegreesToRadians(SafeFov * 0.5));
    return FMath::IsNearlyZero(Tangent) ? 0.0 : (SensorHeightMm * 0.5) / Tangent;
}

bool IsCameraCut(const FMMDVmdCameraKey& Previous, const FMMDVmdCameraKey& Next)
{
    return Next.FrameNumber == Previous.FrameNumber + 1 &&
        (Previous.TargetPosition != Next.TargetPosition || Previous.Rotation != Next.Rotation ||
         Previous.Distance != Next.Distance || Previous.ViewAngle != Next.ViewAngle ||
         Previous.bPerspective != Next.bPerspective);
}

/**
 * Convert one VMD Bezier channel into the weighted tangent representation
 * used by MovieScene.  This follows AMAP5's ImportComputedKeysToChannel:
 * VMD stores normalized control points, while Sequencer stores a slope in
 * value-per-frame plus a tangent weight.  Keeping the control-point mapping
 * here means sparse camera imports do not silently fall back to UE's auto
 * tangents.
 */
FMovieSceneTangentData MakeVmdTangent(const FMMDBezierCurve& CurrentCurve,
    const FMMDBezierCurve* NextCurve, const double* PreviousValue, double CurrentValue,
    const double* NextValue, int32 PreviousFrame, int32 CurrentFrame, int32 NextFrame,
    int32 FrameRate)
{
    // Convert one VMD bezier segment into MovieScene's weighted-tangent form.
    // VMD control points are normalized fractions of the segment; Sequencer
    // stores a slope in value-per-frame plus a tangent-vector length whose time
    // component is in seconds. The exact equivalence for one control
    // point is (dt is measured in seconds for the handle length):
    //   handle time  = dt * (Cx / 127)
    //   slope        = (dv * (Cy / 127)) / (output-frame span * (Cx / 127))
    // so the UE curve reproduces MMD's control point exactly. Note the slope
    // is value-per-frame.
    const double SafeFrameRate = FMath::Max(1.0, static_cast<double>(FrameRate));
    const bool bHasPrevious = PreviousValue != nullptr && PreviousFrame < CurrentFrame;
    const bool bHasNext = NextValue != nullptr && CurrentFrame < NextFrame;

    const double ArriveDt = bHasPrevious
        ? static_cast<double>(CurrentFrame - PreviousFrame) / SafeFrameRate : 0.0;
    const double ArriveDv = bHasPrevious ? CurrentValue - *PreviousValue : 0.0;
    const double LeaveDt = bHasNext
        ? static_cast<double>(NextFrame - CurrentFrame) / SafeFrameRate : 0.0;
    const double LeaveDv = bHasNext ? *NextValue - CurrentValue : 0.0;

    const double ArriveCx = 1.0 - static_cast<double>(CurrentCurve.X2) / 127.0;
    const double ArriveCy = 1.0 - static_cast<double>(CurrentCurve.Y2) / 127.0;
    const double LeaveCx = NextCurve
        ? static_cast<double>(NextCurve->X1) / 127.0 : 0.0;
    const double LeaveCy = NextCurve
        ? static_cast<double>(NextCurve->Y1) / 127.0 : 0.0;

    auto ComputeSide = [SafeFrameRate](double Dt, double Dv, double Cx, double Cy,
        double& OutSlope, double& OutWeight)
    {
        constexpr double MinTime = 1e-6;
        const double HandleTime = Dt * Cx;
        if (FMath::IsNearlyZero(HandleTime, MinTime))
        {
            // Vertical handle: Sequencer cannot represent an infinite slope;
            // keep the direction with a steep-but-finite fallback.
            OutSlope = (Dv * Cy >= 0.0 ? 1e6 : -1e6);
            OutWeight = MinTime;
            return;
        }
        const double HandleValue = Dv * Cy;
        OutWeight = FVector2D(HandleTime, HandleValue).Length();
        OutSlope = HandleValue / (HandleTime * SafeFrameRate);
    };

    FMovieSceneTangentData Tangent;
    if (!bHasPrevious && !bHasNext)
    {
        Tangent.TangentWeightMode = RCTWM_WeightedNone;
        return Tangent;
    }

    double ArriveSlope = 0.0, ArriveWeight = 0.0;
    double LeaveSlope = 0.0, LeaveWeight = 0.0;
    if (bHasPrevious)
    {
        ComputeSide(ArriveDt, ArriveDv, ArriveCx, ArriveCy, ArriveSlope, ArriveWeight);
    }
    if (bHasNext)
    {
        ComputeSide(LeaveDt, LeaveDv, LeaveCx, LeaveCy, LeaveSlope, LeaveWeight);
    }

    if (!bHasPrevious)
    {
        Tangent.TangentWeightMode = RCTWM_WeightedLeave;
    }
    else if (!bHasNext)
    {
        Tangent.TangentWeightMode = RCTWM_WeightedArrive;
    }
    else
    {
        Tangent.TangentWeightMode = RCTWM_WeightedBoth;
    }

    Tangent.ArriveTangent = static_cast<float>(bHasPrevious ? ArriveSlope : 0.0);
    Tangent.LeaveTangent = static_cast<float>(bHasNext ? LeaveSlope : 0.0);
    Tangent.ArriveTangentWeight = static_cast<float>(ArriveWeight);
    Tangent.LeaveTangentWeight = static_cast<float>(LeaveWeight);
    return Tangent;
}

void AddSparseDoubleCurveKeys(FMovieSceneDoubleChannel* Channel,
    TConstArrayView<FMMDVmdCameraKey> Keys, TConstArrayView<int32> OutputFrames,
    TConstArrayView<double> Values, TConstArrayView<FMMDBezierCurve> Curves, int32 FrameRate)
{
    if (!Channel || Keys.IsEmpty() || Keys.Num() != OutputFrames.Num() ||
        Keys.Num() != Values.Num() || Keys.Num() != Curves.Num()) return;

    TMovieSceneChannelData<FMovieSceneDoubleValue> Data = Channel->GetData();
    for (int32 Index = 0; Index < Keys.Num(); ++Index)
    {
        const double* PreviousValue = Index > 0 ? &Values[Index - 1] : nullptr;
        const double* NextValue = Index + 1 < Values.Num() ? &Values[Index + 1] : nullptr;
        const FMMDBezierCurve* NextCurve = Index + 1 < Curves.Num() ? &Curves[Index + 1] : nullptr;
        FMovieSceneDoubleValue Value(Values[Index]);
        Value.InterpMode = Index + 1 < Keys.Num() && IsCameraCut(Keys[Index], Keys[Index + 1])
            ? RCIM_Constant : RCIM_Cubic;
        Value.TangentMode = RCTM_Break;
        Value.Tangent = MakeVmdTangent(Curves[Index], NextCurve, PreviousValue, Values[Index],
            NextValue, Index > 0 ? OutputFrames[Index - 1] : OutputFrames[Index],
            OutputFrames[Index], Index + 1 < OutputFrames.Num() ? OutputFrames[Index + 1] : OutputFrames[Index],
            FrameRate);
        Data.AddKey(FFrameNumber(OutputFrames[Index]), Value);
    }
}

void AddSparseFloatCurveKeys(FMovieSceneFloatChannel* Channel,
    TConstArrayView<FMMDVmdCameraKey> Keys, TConstArrayView<int32> OutputFrames,
    TConstArrayView<float> Values, TConstArrayView<FMMDBezierCurve> Curves, int32 FrameRate)
{
    if (!Channel || Keys.IsEmpty() || Keys.Num() != OutputFrames.Num() ||
        Keys.Num() != Values.Num() || Keys.Num() != Curves.Num()) return;

    TMovieSceneChannelData<FMovieSceneFloatValue> Data = Channel->GetData();
    for (int32 Index = 0; Index < Keys.Num(); ++Index)
    {
        const double PreviousValueStorage = Index > 0 ? static_cast<double>(Values[Index - 1]) : 0.0;
        const double NextValueStorage = Index + 1 < Values.Num() ? static_cast<double>(Values[Index + 1]) : 0.0;
        const double* PreviousValue = Index > 0 ? &PreviousValueStorage : nullptr;
        const double* NextValue = Index + 1 < Values.Num() ? &NextValueStorage : nullptr;
        const FMMDBezierCurve* NextCurve = Index + 1 < Curves.Num() ? &Curves[Index + 1] : nullptr;
        FMovieSceneFloatValue Value(Values[Index]);
        Value.InterpMode = Index + 1 < Keys.Num() && IsCameraCut(Keys[Index], Keys[Index + 1])
            ? RCIM_Constant : RCIM_Cubic;
        Value.TangentMode = RCTM_Break;
        Value.Tangent = MakeVmdTangent(Curves[Index], NextCurve, PreviousValue,
            static_cast<double>(Values[Index]), NextValue,
            Index > 0 ? OutputFrames[Index - 1] : OutputFrames[Index],
            OutputFrames[Index], Index + 1 < OutputFrames.Num() ? OutputFrames[Index + 1] : OutputFrames[Index],
            FrameRate);
        Data.AddKey(FFrameNumber(OutputFrames[Index]), Value);
    }
}

bool RestoreSkeleton(const UMMDPmxImportData& ImportData, FMMDNormalizedSkeleton& OutSkeleton)
{
    OutSkeleton = {};
    OutSkeleton.bGeneratedRoot = ImportData.bGeneratedRoot;
    OutSkeleton.Bones.SetNum(ImportData.Bones.Num());
    int32 MaxSourceIndex = INDEX_NONE;
    for (const FMMDImportedBone& Bone : ImportData.Bones) MaxSourceIndex = FMath::Max(MaxSourceIndex, Bone.SourceIndex);
    OutSkeleton.SourceToNormalized.Init(INDEX_NONE, MaxSourceIndex + 1);
    for (int32 Index = 0; Index < ImportData.Bones.Num(); ++Index)
    {
        const FMMDImportedBone& Source = ImportData.Bones[Index];
        FMMDNormalizedBone& Target = OutSkeleton.Bones[Index];
        Target.SourceIndex = Source.SourceIndex;
        Target.SourceNameJP = Source.SourceNameJP;
        Target.SourceNameEN = Source.SourceNameEN;
        Target.AssetName = Source.AssetName;
        Target.ParentIndex = Source.ParentIndex;
        Target.SourcePosition = Source.SourcePosition;
        Target.RefLocalTranslation = Source.RefLocalTranslation;
        Target.TransformLayer = Source.TransformLayer;
        Target.Flags = static_cast<EPmxBoneFlags>(Source.BoneFlags);
        Target.AppendParentIndex = Source.AppendParentIndex;
        Target.AppendRatio = Source.AppendRatio;
        Target.FixedAxis = Source.FixedAxis;
        Target.IkTargetIndex = Source.IkTargetIndex;
        Target.IkLoopCount = Source.IkLoopCount;
        Target.IkAngleLimit = Source.IkAngleLimit;
        Target.IkLinks.SetNum(Source.IkLinks.Num());
        for (int32 LinkIndex = 0; LinkIndex < Source.IkLinks.Num(); ++LinkIndex)
        {
            Target.IkLinks[LinkIndex].BoneIndex = Source.IkLinks[LinkIndex].BoneIndex;
            Target.IkLinks[LinkIndex].bHasLimit = Source.IkLinks[LinkIndex].bHasLimit;
            Target.IkLinks[LinkIndex].LimitMin = Source.IkLinks[LinkIndex].LimitMin;
            Target.IkLinks[LinkIndex].LimitMax = Source.IkLinks[LinkIndex].LimitMax;
        }
        if (OutSkeleton.SourceToNormalized.IsValidIndex(Source.SourceIndex)) OutSkeleton.SourceToNormalized[Source.SourceIndex] = Index;
    }
    return !OutSkeleton.Bones.IsEmpty();
}

UMMDVmdAssetUserData* MakeVmdUserData(UObject& Outer, const FString& Filename, const FMMDVmdMotion& Motion, int32 SampleRate,
    bool bCamera, bool bExpression = false)
{
    UMMDVmdAssetUserData* Data = NewObject<UMMDVmdAssetUserData>(&Outer);
    Data->SourceFile = Filename;
    Data->SourceHash = LexToString(FMD5Hash::HashFile(*Filename));
    Data->VmdModelName = Motion.ModelName;
    Data->SampleRate = SampleRate;
    Data->bCameraData = bCamera;
    Data->bExpressionData = bExpression;
    Data->bOriginalCameraDataAvailable = bCamera && !Motion.CameraKeys.IsEmpty();
    FFileHelper::LoadFileToArray(Data->OriginalVmdData, *Filename);
    return Data;
}

UAnimSequence* ImportAnimation(const FString& Filename, UObject* InParent, FName InName, EObjectFlags Flags,
    const UMMDVmdImportOptions& Options, const FMMDVmdMotion& Motion, FText& OutError, TArray<FString>& Warnings)
{
    USkeletalMesh* TargetMesh = Options.TargetSkeletalMesh.LoadSynchronous();
    if (!TargetMesh || !TargetMesh->GetSkeleton())
    {
        OutError = FText::FromString(TEXT("Character VMD import requires Target Skeletal Mesh in import options"));
        return nullptr;
    }
    const UMMDPmxImportData* PmxImportData = Cast<UMMDPmxImportData>(TargetMesh->GetAssetImportData());
    if (!PmxImportData)
    {
        OutError = FText::FromString(TEXT("Target mesh was not imported by MMD2Unreal; MMD bone semantics are unavailable"));
        return nullptr;
    }
    if (PmxImportData->CoordinateConversionVersion != MMD::CurrentCoordinateConversionVersion)
    {
        OutError = FText::FromString(FString::Printf(
            TEXT("Target PMX uses coordinate conversion v%d, but this importer requires v%d. Reimport the PMX before importing VMD motion."),
            PmxImportData->CoordinateConversionVersion,
            MMD::CurrentCoordinateConversionVersion));
        return nullptr;
    }

    FMMDNormalizedSkeleton NormalizedSkeleton;
    if (!RestoreSkeleton(*PmxImportData, NormalizedSkeleton))
    {
        OutError = FText::FromString(TEXT("Target mesh contains invalid MMD import metadata"));
        return nullptr;
    }

    // Character VMD follows AMAP5/MMD Tools' fixed 30 fps contract.  The
    // camera importer below intentionally retains its independent 30/60 fps
    // option; do not let that presentation choice change bone/morph timing.
    constexpr int32 SampleRate = 30;
    const int32 LastOutputFrame = static_cast<int32>(Motion.GetLastFrame());

    // Resolve distinct source tracks once.  The normalized skeleton is the
    // sole source of truth for UE bone names; never emit a static track for a
    // PMX bone that was absent from the VMD.
    TSet<int32> MatchedBoneSet;
    TArray<int32> MatchedBoneIndices;
    TSet<FString> SeenSourceBoneNames;
    for (const FMMDVmdBoneKey& Key : Motion.BoneKeys)
    {
        if (SeenSourceBoneNames.Contains(Key.BoneNameJP)) continue;
        SeenSourceBoneNames.Add(Key.BoneNameJP);
        int32 BoneIndex = NormalizedSkeleton.FindBySourceName(Key.BoneNameJP);
        if (BoneIndex == INDEX_NONE && NormalizedSkeleton.bGeneratedRoot &&
            (Key.BoneNameJP == TEXT("全ての親") || Key.BoneNameJP.Equals(TEXT("root"), ESearchCase::IgnoreCase)))
        {
            BoneIndex = 0;
        }
        if (BoneIndex != INDEX_NONE && !MatchedBoneSet.Contains(BoneIndex))
        {
            MatchedBoneSet.Add(BoneIndex);
            MatchedBoneIndices.Add(BoneIndex);
        }
    }
    // Keep name-resolution diagnostics actionable. Root-motion controllers are
    // often omitted from the PMX hierarchy, while VMD still animates them.
    // Report exact source names before conversion so an importer mismatch is
    // distinguishable from a genuinely empty VMD track.
    {
        TSet<FString> ReportedNames;
        int32 Reported = 0;
        for (const FMMDVmdBoneKey& Key : Motion.BoneKeys)
        {
            if (Reported >= 20 || ReportedNames.Contains(Key.BoneNameJP)) continue;
            ReportedNames.Add(Key.BoneNameJP);
            const int32 BoneIndex = NormalizedSkeleton.FindBySourceName(Key.BoneNameJP);
            if (BoneIndex == INDEX_NONE || Key.BoneNameJP.Contains(TEXT("センター")) ||
                Key.BoneNameJP.Contains(TEXT("グルーブ")) || Key.BoneNameJP.Contains(TEXT("全ての親")) ||
                Key.BoneNameJP.Equals(TEXT("center"), ESearchCase::IgnoreCase) ||
                Key.BoneNameJP.Equals(TEXT("root"), ESearchCase::IgnoreCase))
            {
                Warnings.Add(FString::Printf(TEXT("VMD track name '%s' -> PMX bone index %d"), *Key.BoneNameJP, BoneIndex));
                ++Reported;
            }
        }
    }
    FMMDPoseEvaluator Evaluator(NormalizedSkeleton, Motion, {PmxImportData->CentimetersPerMmdUnit});
    if (Evaluator.GetStats().UnmatchedBoneTracks > 0)
    {
        Warnings.Add(FString::Printf(TEXT("%d VMD bone tracks did not match Japanese PMX names"), Evaluator.GetStats().UnmatchedBoneTracks));
    }
    Warnings.Add(TEXT("VMD uses AMAP5-style raw Bezier sampling; PMX grants, IK and Kawaii Physics evaluate in the mesh post-process AnimBP"));

    USkeleton* TargetSkeleton = TargetMesh->GetSkeleton();
    UAnimSequence* Sequence = NewObject<UAnimSequence>(InParent, InName, Flags);
    Sequence->SetSkeleton(TargetMesh->GetSkeleton());
    Sequence->SetPreviewMesh(TargetMesh);
    IAnimationDataController& Controller = Sequence->GetController();
    Controller.InitializeModel();
    Controller.OpenBracket(MMDLoc::Text(TEXT("VmdImportMotion")), false);
    // A sequence may already own a data model (notably on reimport).  The
    // UE5.8/VRM4U import lifecycle clears that model before repopulating it;
    // InitializeModel alone is a no-op for an existing model and can leave a
    // stale internal curve-control entry behind.
    Controller.ResetModel(false);
    Controller.SetFrameRate(FFrameRate(SampleRate, 1), false);
    // The controller stores a length in frames and derives NumberOfKeys as
    // Length + 1.  Passing the inclusive source last frame therefore produces
    // the AMAP5 sample set 0..LastOutputFrame without inventing an extra key.
    Controller.SetNumberOfFrames(FFrameNumber(LastOutputFrame), false);

    const int32 BoneCount = NormalizedSkeleton.Bones.Num();
    const bool bHasBoneMotion = !MatchedBoneIndices.IsEmpty();
    TArray<TArray<FVector3f>> PositionKeys;
    TArray<TArray<FQuat4f>> RotationKeys;
    TArray<TArray<FVector3f>> ScaleKeys;
    PositionKeys.SetNum(BoneCount);
    RotationKeys.SetNum(BoneCount);
    ScaleKeys.SetNum(BoneCount);
    for (int32 BoneIndex = 0; BoneIndex < BoneCount; ++BoneIndex)
    {
        PositionKeys[BoneIndex].Reserve(LastOutputFrame + 1);
        RotationKeys[BoneIndex].Reserve(LastOutputFrame + 1);
        ScaleKeys[BoneIndex].Reserve(LastOutputFrame + 1);
    }

    TArray<FTransform> Pose;
    if (bHasBoneMotion)
    {
        for (int32 Frame = 0; Frame <= LastOutputFrame; ++Frame)
        {
            Evaluator.EvaluateRaw(static_cast<double>(Frame) * 30.0 / SampleRate, Pose);
            for (const int32 BoneIndex : MatchedBoneIndices)
            {
                const FTransform& Transform = Pose[BoneIndex];
                PositionKeys[BoneIndex].Add(FVector3f(Transform.GetTranslation()));
                FQuat Rotation = Transform.GetRotation();
                if (!RotationKeys[BoneIndex].IsEmpty())
                {
                    const FQuat4f& Previous = RotationKeys[BoneIndex].Last();
                    if (Previous.X * Rotation.X + Previous.Y * Rotation.Y +
                        Previous.Z * Rotation.Z + Previous.W * Rotation.W < 0.0)
                    {
                        Rotation = FQuat(-Rotation.X, -Rotation.Y, -Rotation.Z, -Rotation.W);
                    }
                }
                RotationKeys[BoneIndex].Add(FQuat4f(Rotation.X, Rotation.Y, Rotation.Z, Rotation.W));
                ScaleKeys[BoneIndex].Add(FVector3f::OneVector);
            }
        }
    }

    if (bHasBoneMotion)
    {
        for (const int32 BoneIndex : MatchedBoneIndices)
        {
            const FName BoneName = NormalizedSkeleton.Bones[BoneIndex].AssetName;
            if (!Controller.AddBoneCurve(BoneName, false))
            {
                Warnings.Add(FString::Printf(TEXT("Failed to add UE bone animation track '%s'"), *BoneName.ToString()));
                continue;
            }
            if (!Controller.SetBoneTrackKeys(BoneName, PositionKeys[BoneIndex], RotationKeys[BoneIndex], ScaleKeys[BoneIndex], false))
            {
                Warnings.Add(FString::Printf(TEXT("Failed to write UE bone animation keys '%s'"), *BoneName.ToString()));
            }
        }
    }
    TMap<FName, TArray<FMMDVmdMorphKey>> MorphTracks;
    for (const FMMDVmdMorphKey& Key : Motion.MorphKeys)
    {
        // AMAP5 treats names beginning with double underscore as controller
        // names, not PMX morphs.  Never pass those names to either the
        // animation data model or skeleton metadata.
        if (Key.MorphNameJP.StartsWith(TEXT("__"))) continue;
        MorphTracks.FindOrAdd(FName(*Key.MorphNameJP)).Add(Key);
    }
    TMap<FString, FName> ImportedMorphNames;
    TSet<FName> UsedMorphCurveNames;
    for (const FMMDImportedMorph& ImportedMorph : PmxImportData->Morphs)
    {
        if (!ImportedMorph.SourceNameJP.IsEmpty() && !ImportedMorph.AssetName.IsNone())
        {
            ImportedMorphNames.FindOrAdd(ImportedMorph.SourceNameJP, ImportedMorph.AssetName);
            UsedMorphCurveNames.Add(ImportedMorph.AssetName);
        }
    }
    TMap<FName, FName> ResolvedMorphNames;
    int32 UnmappedMorphIndex = 0;
    TArray<FName> MorphTrackNames;
    MorphTracks.GetKeys(MorphTrackNames);
    MorphTrackNames.Sort([](const FName& A, const FName& B)
    {
        return A.ToString() < B.ToString();
    });
    for (const FName& MorphTrackName : MorphTrackNames)
    {
        if (const FName* ImportedName = ImportedMorphNames.Find(MorphTrackName.ToString()))
        {
            ResolvedMorphNames.Add(MorphTrackName, *ImportedName);
        }
        else
        {
            // VMD tracks often contain morphs authored for another model.
            // Resolve all such names together so Control Rig sanitization
            // cannot alias distinct source names to the same curve control.
            ResolvedMorphNames.Add(MorphTrackName,
                MMDImportNames::MakeUniqueMorphAssetName(
                    MorphTrackName.ToString(), UnmappedMorphIndex++, UsedMorphCurveNames));
        }
    }
    auto ResolveMorphAssetName = [&ResolvedMorphNames](const FString& SourceName) -> FName
    {
        if (const FName* ResolvedName = ResolvedMorphNames.Find(FName(*SourceName))) return *ResolvedName;
        return MMDImportNames::MakeMorphAssetName(SourceName);
    };
    TSet<FName> AddedMorphCurveNames;
    TSet<FName> EnsuredMorphMetadataNames;
    auto AddMorphCurves = [&](UAnimSequence& TargetSequence, IAnimationDataController& TargetController)
    {
        for (auto& Pair : MorphTracks)
        {
            Pair.Value.Sort([](const FMMDVmdMorphKey& A, const FMMDVmdMorphKey& B)
            {
                return A.FrameNumber != B.FrameNumber ? A.FrameNumber < B.FrameNumber : A.SourceOrder < B.SourceOrder;
            });
            for (int32 Index = Pair.Value.Num() - 2; Index >= 0; --Index)
            {
                if (Pair.Value[Index].FrameNumber == Pair.Value[Index + 1].FrameNumber)
                {
                    Pair.Value.RemoveAt(Index);
                }
            }
            TArray<FRichCurveKey> CurveKeys;
            for (const FMMDVmdMorphKey& Key : Pair.Value)
            {
                CurveKeys.Emplace(static_cast<float>(Key.FrameNumber / 30.0), Key.Weight);
            }
            const FName CurveName = ResolveMorphAssetName(Pair.Key.ToString());
            if (CurveName != Pair.Key)
            {
                Warnings.Add(FString::Printf(
                    TEXT("VMD morph '%s' uses UE-safe curve name '%s'"),
                    *Pair.Key.ToString(),
                    *CurveName.ToString()));
            }
            // Animation curves are source data and must not depend on the
            // target mesh having imported the corresponding PMX morph.  A
            // missing target is common when a motion is authored for another
            // model, and dropping the track makes the imported VMD
            // irreversibly lose expression data.  Keep the curve and report
            // the unresolved binding as an informational warning instead.
            if (!TargetMesh->FindMorphTarget(CurveName) && !UsedMorphCurveNames.Contains(CurveName))
            {
                // Decisive probe: distinguish "array was wiped" from "name
                // mismatch" by inspecting the live array at failure time.
                const TArray<TObjectPtr<UMorphTarget>>& LiveList = TargetMesh->GetMorphTargets();
                bool bNameInArray = false;
                int32 ValidCount = 0;
                FString SampleNames;
                for (int32 ScanIndex = 0; ScanIndex < LiveList.Num() && SampleNames.Len() < 160; ++ScanIndex)
                {
                    const UMorphTarget* Scanned = LiveList[ScanIndex];
                    if (!Scanned) continue;
                    if (Scanned->HasValidData()) ++ValidCount;
                    if (Scanned->GetFName() == CurveName) bNameInArray = true;
                    if (ScanIndex < 5) SampleNames += FString::Printf(TEXT("%s[%d] "), *Scanned->GetFName().ToString(), Scanned->HasValidData() ? 1 : 0);
                }
                UE_LOG(LogMMD2Unreal, Warning,
                    TEXT("[MorphDiag] VMD bind miss: mesh='%s' arrayCount=%d validCount=%d indexMapEntries=%d nameInArray=%d curveName='%s' sample=%s"),
                    *TargetMesh->GetName(), LiveList.Num(), ValidCount,
                    TargetMesh->GetMorphTargetIndexMap().Num(), bNameInArray ? 1 : 0,
                    *CurveName.ToString(), *SampleNames);
                Warnings.Add(FString::Printf(
                    TEXT("Retained VMD morph curve '%s' without a matching Morph Target on the target mesh"),
                    *CurveName.ToString()));
            }
            // A source-to-asset mapping can still point at UE's controller
            // name (for example when importing metadata authored by an older
            // plugin). Never hand that reserved identifier to AddCurve.
            if (CurveName == FName(TEXT("__CURVE_CONTROL")))
            {
                Warnings.Add(FString::Printf(
                    TEXT("Skipped VMD morph '%s': UE reserves this animation curve name"),
                    *Pair.Key.ToString()));
                continue;
            }
            const FAnimationCurveIdentifier CurveId(CurveName, ERawCurveTrackTypes::RCT_Float);
            if (TargetSequence.GetDataModel()->IsValidBoneTrackName(CurveName) ||
                TargetSequence.GetDataModel()->FindCurve(CurveId) != nullptr)
            {
                Warnings.Add(FString::Printf(
                    TEXT("Skipped morph curve '%s' because UE animation data already uses that name for a bone track"),
                    *CurveName.ToString()));
                continue;
            }
            if (!TargetController.AddCurve(CurveId, AACF_Editable, false))
            {
                Warnings.Add(FString::Printf(TEXT("Failed to add UE morph curve '%s'"), *CurveName.ToString()));
                continue;
            }
            if (!TargetController.SetCurveKeys(CurveId, CurveKeys, false))
            {
                Warnings.Add(FString::Printf(TEXT("Failed to write UE morph curve keys '%s'"), *CurveName.ToString()));
            }
            else
            {
                AddedMorphCurveNames.Add(CurveName);
            }
        }
    };
    auto EnsureMorphCurveMetadata = [&](const FName CurveName)
    {
        if (!TargetSkeleton || EnsuredMorphMetadataNames.Contains(CurveName))
        {
            return;
        }

        // PMX finalization normally registered this metadata already.  Do
        // not call AccumulateCurveMetaData a second time: in UE5.8 that path
        // can rebuild the preview/FK curve controller while a sequence is
        // being populated and attempts to recreate __CURVE_CONTROL.  Only
        // create metadata when the imported skeleton genuinely lacks it;
        // existing records are completed in place and this helper is
        // explicitly idempotent across combined and split expression output.
        if (FCurveMetaData* Metadata = TargetSkeleton->GetCurveMetaData(CurveName))
        {
            Metadata->Type.bMorphtarget = TargetMesh->FindMorphTarget(CurveName) != nullptr;
        }
        else
        {
            TargetSkeleton->AccumulateCurveMetaData(CurveName, false, true);
            if (FCurveMetaData* CreatedMetadata = TargetSkeleton->GetCurveMetaData(CurveName))
            {
                CreatedMetadata->Type.bMorphtarget = TargetMesh->FindMorphTarget(CurveName) != nullptr;
            }
        }
        EnsuredMorphMetadataNames.Add(CurveName);
    };
    auto AccumulateMorphCurveMetadata = [&]()
    {
        for (const FName CurveName : AddedMorphCurveNames)
        {
            EnsureMorphCurveMetadata(CurveName);
        }
    };
    // A fully dropped result should still be actionable.  At this point a
    // target-mesh mismatch can no longer drop a track; remaining failures are
    // reserved-name or name-collision failures in the UE animation model.
    auto WarnIfMorphTracksDropped = [&]()
    {
        if (MorphTracks.IsEmpty() || !AddedMorphCurveNames.IsEmpty()) return;
        Warnings.Add(FString::Printf(
            TEXT("VMD contained %d morph tracks, but none was emitted; inspect UE curve-name collisions or reserved names"),
            MorphTracks.Num()));
    };
    if (!Options.bSeparateMotionAndExpression)
    {
        AddMorphCurves(*Sequence, Controller);
    }
    AccumulateMorphCurveMetadata();
    if (!Options.bSeparateMotionAndExpression)
    {
        WarnIfMorphTracksDropped();
    }
    Controller.NotifyPopulated();
    Controller.CloseBracket(false);

    Sequence->AddAssetUserData(MakeVmdUserData(*Sequence, Filename, Motion, SampleRate, false));
    // NotifyPopulated/CloseBracket is the complete UE5.8 AnimationData
    // controller lifecycle for a newly authored sequence.  Calling
    // UAnimSequence::PostEditChange here performs a second compression/model
    // refresh; that refresh reconstructs the FK curve controls which were
    // already created by AddCurve and reports the reserved __CURVE_CONTROL as
    // a duplicate.  Saving/dirtying the package remains the caller's normal
    // persistence path, so do not run a second editor-change lifecycle here.
    Sequence->MarkPackageDirty();

    if (bHasBoneMotion && Sequence->GetDataModel()->GetNumBoneTracks() == 0)
    {
        OutError = FText::FromString(TEXT("VMD bone data produced no animation tracks"));
        return nullptr;
    }

    if (Options.bSeparateMotionAndExpression && !MorphTracks.IsEmpty())
    {
        const FName ExpressionName(*FString::Printf(TEXT("%s_Expression"), *InName.ToString()));
        const FString ExpressionPackageName = InParent->GetOutermost()->GetName() + TEXT("_Expression");
        const FString ExpressionObjectPath = ExpressionPackageName + TEXT(".") + ExpressionName.ToString();
        UAnimSequence* ExpressionSequence = LoadObject<UAnimSequence>(
            nullptr, *ExpressionObjectPath, nullptr, LOAD_NoWarn);
        const bool bExpressionCreated = ExpressionSequence == nullptr;
        if (!ExpressionSequence)
        {
            UPackage* ExpressionPackage = FindPackage(nullptr, *ExpressionPackageName);
            if (!ExpressionPackage)
            {
                ExpressionPackage = CreatePackage(*ExpressionPackageName);
            }
            ExpressionSequence = NewObject<UAnimSequence>(
                ExpressionPackage,
                ExpressionName,
                Flags | RF_Public | RF_Standalone);
        }
        if (!ExpressionSequence)
        {
            Warnings.Add(FString::Printf(TEXT("Unable to create expression sequence '%s'"), *ExpressionObjectPath));
            return Sequence;
        }
        ExpressionSequence->SetSkeleton(TargetMesh->GetSkeleton());
        ExpressionSequence->SetPreviewMesh(TargetMesh);
        ExpressionSequence->AdditiveAnimType = AAT_LocalSpaceBase;
        ExpressionSequence->RefPoseType = ABPT_RefPose;
        ExpressionSequence->RefFrameIndex = 0;

        IAnimationDataController& ExpressionController = ExpressionSequence->GetController();
        ExpressionController.InitializeModel();
        ExpressionController.OpenBracket(MMDLoc::Text(TEXT("VmdImportExpression")), false);
        ExpressionController.ResetModel(false);
        ExpressionController.SetFrameRate(FFrameRate(SampleRate, 1), false);
        ExpressionController.SetNumberOfFrames(FFrameNumber(LastOutputFrame), false);
        AddMorphCurves(*ExpressionSequence, ExpressionController);
        AccumulateMorphCurveMetadata();
        WarnIfMorphTracksDropped();
        ExpressionController.NotifyPopulated();
        ExpressionController.CloseBracket(false);
        ExpressionSequence->AddAssetUserData(
            MakeVmdUserData(*ExpressionSequence, Filename, Motion, SampleRate, false, true));
        // As with the combined sequence, CloseBracket has already flushed the
        // populated DataModel.  A second PostEditChange would reconstruct the
        // internal FK curve controls and duplicate __CURVE_CONTROL.
        ExpressionSequence->MarkPackageDirty();
        if (bExpressionCreated)
        {
            FAssetRegistryModule::AssetCreated(ExpressionSequence);
        }
    }
    return Sequence;
}

ULevelSequence* ImportCamera(const FString& Filename, UObject* InParent, FName InName, EObjectFlags Flags,
    const UMMDVmdImportOptions& Options, const FMMDVmdMotion& Motion, FText& OutError, TArray<FString>& Warnings)
{
    const int32 FrameRate = ToFrameRate(Options.CameraFrameRate);
    FMMDVmdCameraEvaluator Evaluator(Motion.CameraKeys, FrameRate);
    if (!Evaluator.IsValid())
    {
        OutError = FText::FromString(TEXT("VMD contains no camera keys"));
        return nullptr;
    }

    ULevelSequence* Sequence = NewObject<ULevelSequence>(InParent, InName, Flags);
    Sequence->Initialize();
    UMovieScene* MovieScene = Sequence->GetMovieScene();
    MovieScene->SetDisplayRate(FFrameRate(FrameRate, 1));
    MovieScene->SetTickResolutionDirectly(FFrameRate(FrameRate, 1));
    const int32 LastFrame = Evaluator.GetLastOutputFrame();
    MovieScene->SetPlaybackRange(0, LastFrame + 1);

    // UE5.8 Level Sequences use custom spawnable bindings for actors. Creating
    // a legacy FMovieSceneSpawnable directly can serialize valid-looking track
    // data while leaving Sequencer unable to resolve/spawn the actor. Use the
    // engine's high-level binding creation path so the actor template and spawn
    // lifecycle are owned by UMovieSceneSpawnableActorBinding.
    // The ULevelSequence CreateSpawnable virtual is protected in UE5.8 and the
    // SequencerScripting AddSpawnableFromClass wrapper is not exported by the
    // installed build. Call the same exported engine helper directly with the
    // actor class; it creates a UMovieSceneSpawnableActorBinding and no legacy
    // FMovieSceneSpawnable record.
    const FGuid CameraGuid = MovieSceneHelpers::TryCreateCustomSpawnableBinding(
        Sequence, AMMDCineCameraActor::StaticClass());
    if (UMovieSceneSpawnTrack* SpawnTrack = MovieScene->AddTrack<UMovieSceneSpawnTrack>(CameraGuid))
    {
        SpawnTrack->AddSection(*SpawnTrack->CreateNewSection());
    }

    const FMovieSceneBindingReferences* BindingReferences = Sequence->GetBindingReferences();
    const UMovieSceneSpawnableActorBinding* CameraSpawnableBinding = BindingReferences
        ? Cast<const UMovieSceneSpawnableActorBinding>(BindingReferences->GetCustomBinding(CameraGuid, 0))
        : nullptr;
    AMMDCineCameraActor* SpawnableCameraTemplate = CameraSpawnableBinding
        ? Cast<AMMDCineCameraActor>(
            const_cast<UMovieSceneSpawnableActorBinding*>(CameraSpawnableBinding)->GetObjectTemplate())
        : nullptr;
    UCineCameraComponent* SpawnableCameraComponent = SpawnableCameraTemplate
        ? SpawnableCameraTemplate->GetCineCameraComponent()
        : nullptr;
    if (!CameraGuid.IsValid() || !CameraSpawnableBinding || !SpawnableCameraTemplate || !SpawnableCameraComponent)
    {
        OutError = FText::FromString(TEXT("UE failed to create a valid CineCameraActor spawnable binding"));
        return nullptr;
    }
    FTrackInstancePropertyBindings FocalPropertyBinding(
        FName(TEXT("CurrentFocalLength")), TEXT("CurrentFocalLength"));
    if (!FocalPropertyBinding.HasValidBinding(*SpawnableCameraComponent))
    {
        OutError = FText::FromString(TEXT("UE CineCameraComponent CurrentFocalLength binding is invalid"));
        return nullptr;
    }
    // blender_mmd_tools keeps Blender's 32 mm sensor height and switches to
    // vertical fit. Use a 16:9 width while retaining that exact vertical FOV.
    constexpr double MmdToolsSensorHeightMm = 32.0;
    SpawnableCameraComponent->Filmback.SensorWidth = static_cast<float>(MmdToolsSensorHeightMm * 16.0 / 9.0);
    SpawnableCameraComponent->Filmback.SensorHeight = static_cast<float>(MmdToolsSensorHeightMm);
    SpawnableCameraComponent->ProjectionMode = ECameraProjectionMode::Perspective;
    SpawnableCameraComponent->OrthoWidth = 250.0f;
    SpawnableCameraComponent->bAutoCalculateOrthoPlanes = false;
    SpawnableCameraComponent->OrthoNearClipPlane = -100000.0f;
    SpawnableCameraComponent->OrthoFarClipPlane = 100000.0f;
    SpawnableCameraComponent->FocusSettings.FocusMethod = ECameraFocusMethod::Disable;

    // Component properties must live on a real component binding. Bind the
    // component relative to the spawnable actor template and explicitly
    // record which spawnable binding owns the component so runtime resolution
    // can follow the spawned actor instead of the editor-only template object.
    const FGuid CameraComponentGuid = MovieScene->AddPossessable(
        SpawnableCameraComponent->GetName(), SpawnableCameraComponent->GetClass());
    FMovieScenePossessable* CameraComponentPossessable = MovieScene->FindPossessable(CameraComponentGuid);
    if (!CameraComponentGuid.IsValid() || !CameraComponentPossessable)
    {
        OutError = FText::FromString(TEXT("UE failed to create CineCameraComponent possessable binding"));
        return nullptr;
    }
    Sequence->BindPossessableObject(CameraComponentGuid, *SpawnableCameraComponent, SpawnableCameraTemplate);
    CameraComponentPossessable->SetParent(CameraGuid, MovieScene);
    // Do not set an explicit SpawnableObjectBindingID here. Working AMAP5-style
    // sequences resolve child-component possessables through ParentGuid alone;
    // adding a relative binding ID made runtime resolution fail so property
    // tracks on the component never drove the spawned camera.

    // AMMDCineCameraActor preserves MMD's two nodes: actor target/rotation plus
    // a child CineCameraComponent whose local X is the signed distance.
    UMovieScene3DTransformTrack* TransformTrack = MovieScene->AddTrack<UMovieScene3DTransformTrack>(CameraGuid);
    UMovieScene3DTransformSection* TransformSection = CastChecked<UMovieScene3DTransformSection>(TransformTrack->CreateNewSection());
    TransformTrack->AddSection(*TransformSection);
    TransformSection->SetRange(TRange<FFrameNumber>(FFrameNumber(0), FFrameNumber(LastFrame + 1)));
    TArrayView<FMovieSceneDoubleChannel*> TransformChannels = TransformSection->GetChannelProxy().GetChannels<FMovieSceneDoubleChannel>();
    if (TransformChannels.Num() < 9)
    {
        OutError = FText::FromString(TEXT("UE transform section did not expose nine channels"));
        return nullptr;
    }

    UMovieSceneFloatTrack* FocalTrack = MovieScene->AddTrack<UMovieSceneFloatTrack>(CameraComponentGuid);
    FocalTrack->SetPropertyNameAndPath(TEXT("CurrentFocalLength"), TEXT("CurrentFocalLength"));
    UMovieSceneFloatSection* FocalSection = CastChecked<UMovieSceneFloatSection>(FocalTrack->CreateNewSection());
    FocalTrack->AddSection(*FocalSection);
    FocalSection->SetRange(TRange<FFrameNumber>(FFrameNumber(0), FFrameNumber(LastFrame + 1)));

    FMMDCoordinateConverter Converter;
    const FMMDUnrealCameraPose FirstPose = Evaluator.EvaluateUnreal(0, Converter);
    SpawnableCameraComponent->ProjectionMode = FirstPose.bPerspective
        ? ECameraProjectionMode::Perspective
        : ECameraProjectionMode::Orthographic;
    SpawnableCameraComponent->OrthoWidth = static_cast<float>(FirstPose.OrthographicWidth);
    SpawnableCameraComponent->CurrentFocalLength = static_cast<float>(
        ComputeMmdCameraFocalLength(FirstPose.VerticalFovDegrees, SpawnableCameraComponent->Filmback.SensorHeight));
    if (Options.bCameraKeyframesOnly)
    {
        // Keyframe mode keeps the editable MMD two-node rig: actor transform is
        // target/rotation only, while the child camera owns the signed local-X
        // distance. Do not bake the distance into the actor in this mode.
        UMovieScene3DTransformTrack* DistanceTrack = MovieScene->AddTrack<UMovieScene3DTransformTrack>(CameraComponentGuid);
        UMovieScene3DTransformSection* DistanceSection = CastChecked<UMovieScene3DTransformSection>(DistanceTrack->CreateNewSection());
        DistanceTrack->AddSection(*DistanceSection);
        DistanceSection->SetRange(TRange<FFrameNumber>(FFrameNumber(0), FFrameNumber(LastFrame + 1)));
        DistanceSection->SetMask(FMovieSceneTransformMask(EMovieSceneTransformChannel::TranslationX));
        TArrayView<FMovieSceneDoubleChannel*> DistanceChannels = DistanceSection->GetChannelProxy().GetChannels<FMovieSceneDoubleChannel>();
        if (DistanceChannels.Num() == 0)
        {
            OutError = FText::FromString(TEXT("UE camera distance section exposed no translation channel"));
            return nullptr;
        }

        const TArray<FMMDVmdCameraKey>& SourceKeys = Evaluator.GetKeys();
        const TArray<int32>& SourceFrames = Evaluator.GetOutputKeyFrames();
        TArray<TArray<double>> TransformValues;
        TArray<TArray<FMMDBezierCurve>> TransformCurves;
        TransformValues.SetNum(6);
        TransformCurves.SetNum(6);
        TArray<double> DistanceValues;
        TArray<FMMDBezierCurve> DistanceCurves;
        TArray<float> FocalValues;
        TArray<FMMDBezierCurve> FocalCurves;
        for (int32 Index = 0; Index < SourceKeys.Num(); ++Index)
        {
            const FMMDVmdCameraKey& Key = SourceKeys[Index];
            const FMMDUnrealCameraPose Pose = Converter.ToUnrealCamera(
                Key.TargetPosition, Key.Rotation, Key.Distance, Key.ViewAngle, Key.bPerspective);
            // Actor transform is the rig node before distance; the distance
            // lives on the component's local X track so it stays editable.
            const FVector Location = Pose.TargetTransform.GetLocation();
            // Transform channels are Roll/Pitch/Yaw. The converter maps the
            // VMD Euler tuple as Z/X/-Y, then applies the project's -90-degree
            // yaw basis offset to the final Yaw channel.
            const FRotator Rotation = Converter.ToUnrealCameraRigRotator(Key.Rotation);
            const double Values[6] = {
                Location.X, Location.Y, Location.Z,
                Rotation.Roll, Rotation.Pitch, Rotation.Yaw
            };
            // Map each MMD target axis to the corresponding project-space
            // channel; the curve follows the source axis even when its value
            // changes sign during basis conversion.
            const FMMDBezierCurve Curves[6] = {
                Key.TranslationX, Key.TranslationZ, Key.TranslationY,
                Key.RotationCurve, Key.RotationCurve, Key.RotationCurve
            };
            for (int32 Channel = 0; Channel < 6; ++Channel)
            {
                TransformValues[Channel].Add(Values[Channel]);
                TransformCurves[Channel].Add(Curves[Channel]);
            }
            DistanceValues.Add(Pose.CameraLocalX);
            DistanceCurves.Add(Key.DistanceCurve);
            FocalValues.Add(static_cast<float>(ComputeMmdCameraFocalLength(
                static_cast<double>(Key.ViewAngle), SpawnableCameraComponent->Filmback.SensorHeight)));
            FocalCurves.Add(Key.ViewAngleCurve);
        }
        for (int32 Channel = 0; Channel < 6; ++Channel)
        {
            AddSparseDoubleCurveKeys(TransformChannels[Channel], SourceKeys, SourceFrames,
                TransformValues[Channel], TransformCurves[Channel], FrameRate);
        }
        // Scale is not present in VMD camera data; one identity key keeps the
        // transform section explicit without fabricating dense source frames.
        if (!SourceFrames.IsEmpty())
        {
            TransformChannels[6]->AddLinearKey(FFrameNumber(SourceFrames[0]), 1.0);
            TransformChannels[7]->AddLinearKey(FFrameNumber(SourceFrames[0]), 1.0);
            TransformChannels[8]->AddLinearKey(FFrameNumber(SourceFrames[0]), 1.0);
        }
        AddSparseFloatCurveKeys(&FocalSection->GetChannel(), SourceKeys, SourceFrames,
            FocalValues, FocalCurves, FrameRate);

        AddSparseDoubleCurveKeys(DistanceChannels[0], SourceKeys, SourceFrames,
            DistanceValues, DistanceCurves, FrameRate);
    }
    else
    {
        // Full-frame mode bakes the signed distance into the camera actor's
        // world position. The child camera remains at identity, so distance is
        // represented exactly once rather than on both parent and child.
        for (int32 Frame = 0; Frame <= LastFrame; ++Frame)
        {
            const FMMDUnrealCameraPose Pose = Evaluator.EvaluateUnreal(Frame, Converter);
            const FMMDVmdEvaluatedCamera Evaluated = Evaluator.Evaluate(Frame);
            const FVector Location = Pose.Transform.GetLocation();
            const FRotator Rotation = Converter.ToUnrealCameraRigRotator(Evaluated.MmdEulerRadians);
            const double Values[9] = {
                Location.X, Location.Y, Location.Z,
                Rotation.Roll, Rotation.Pitch, Rotation.Yaw,
                1.0, 1.0, 1.0
            };
            for (int32 Channel = 0; Channel < 9; ++Channel)
            {
                TransformChannels[Channel]->AddLinearKey(FFrameNumber(Frame), Values[Channel]);
            }
            const double FocalLength = ComputeMmdCameraFocalLength(
                Pose.VerticalFovDegrees, SpawnableCameraComponent->Filmback.SensorHeight);
            FocalSection->GetChannel().AddLinearKey(FFrameNumber(Frame), static_cast<float>(FocalLength));
        }
    }

    UMovieSceneCameraCutTrack* CutTrack = CastChecked<UMovieSceneCameraCutTrack>(
        MovieScene->AddCameraCutTrack(UMovieSceneCameraCutTrack::StaticClass()));
    CutTrack->SetIsAutoManagingSections(false);
    UMovieSceneCameraCutSection* CutSection = CutTrack->AddNewCameraCut(
        FMovieSceneObjectBindingID(UE::MovieScene::FRelativeObjectBindingID(CameraGuid)), FFrameNumber(0));
    CutSection->SetRange(TRange<FFrameNumber>(FFrameNumber(0), FFrameNumber(LastFrame + 1)));

    Sequence->AddAssetUserData(MakeVmdUserData(*Sequence, Filename, Motion, FrameRate, true));
    Sequence->PostEditChange();
    Sequence->MarkPackageDirty();
    return Sequence;
}
}

UObject* FMMDVmdAssetImporter::Import(const FString& Filename, UObject* InParent, FName InName, EObjectFlags Flags,
    const UMMDVmdImportOptions& Options, FText& OutError, TArray<FString>& OutWarnings)
{
    FMMDVmdMotion Motion;
    FMMDParseResult ParseResult = FMMDVmdParser::ParseFile(Filename, Motion);
    OutWarnings.Append(ParseResult.Warnings);
    if (!ParseResult.bSuccess)
    {
        OutError = FText::FromString(FString::Printf(TEXT("VMD parse failed at byte %lld: %s"), ParseResult.ErrorOffset, *ParseResult.Error));
        return nullptr;
    }

    EMMDVmdImportType Type = Options.ImportType;
    if (Type == EMMDVmdImportType::Auto)
    {
        Type = !Motion.CameraKeys.IsEmpty() && Motion.BoneKeys.IsEmpty() && Motion.MorphKeys.IsEmpty()
            ? EMMDVmdImportType::Camera
            : EMMDVmdImportType::CharacterMotion;
    }
    UObject* Result = Type == EMMDVmdImportType::Camera
        ? static_cast<UObject*>(ImportCamera(Filename, InParent, InName, Flags, Options, Motion, OutError, OutWarnings))
        : static_cast<UObject*>(ImportAnimation(Filename, InParent, InName, Flags, Options, Motion, OutError, OutWarnings));
    if (Result) FAssetRegistryModule::AssetCreated(Result);
    return Result;
}
