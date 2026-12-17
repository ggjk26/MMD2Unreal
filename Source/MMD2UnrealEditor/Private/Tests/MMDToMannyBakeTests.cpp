#if WITH_DEV_AUTOMATION_TESTS
#include "Misc/AutomationTest.h"
#include "UObject/Package.h"
#include "Animation/AnimSequence.h"
#include "Animation/MMDToMannySourcePoseBake.h"
#include "Animation/AnimData/IAnimationDataModel.h"
#include "Components/SkeletalMeshComponent.h"
#include "Editor.h"
#include "Engine/SkeletalMesh.h"
#include "Import/MMDImportOptions.h"
#include "Import/MMDPmxIKRigFixup.h"
#include "Import/MMDVmdAssetImporter.h"
#include "Misc/CommandLine.h"
#include "Misc/FileHelper.h"
#include "Misc/PackageName.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"
#include "Modules/ModuleManager.h"
#include "PMX/MMDPmxSourcePoseBakeOp.h"
#include "RetargetEditor/IKRetargetBatchOperation.h"
#include "RetargetEditor/IKRetargeterController.h"
#include "Retargeter/IKRetargetProcessor.h"
#include "Retargeter/IKRetargeter.h"
#include "Serialization/BufferArchive.h"
#include "Serialization/MemoryReader.h"
#include "UObject/StrongObjectPtr.h"
#include "UObject/SavePackage.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMMDSourcePoseBakeContractTest,
    "MMD2Unreal.Retarget.SourcePoseBakeContract", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FMMDSourcePoseBakeContractTest::RunTest(const FString&)
{
    struct FStub final : IMMDPmxSourcePoseBake
    {
        int32 Calls = 0;
        bool bInvalid = false;
        virtual void ResetPlayback() override {}
        virtual bool Evaluate(const FIKRetargetProcessor&, UAnimSequence&, float, double, TArray<FTransform>& Pose) override
        {
            ++Calls;
            Pose = {FTransform(FQuat::Identity, FVector(1, 2, 3))};
            return !bInvalid;
        }
    };
    auto SavedFactory = MMDSourcePoseBakeFactory();
    ON_SCOPE_EXIT { MMDSourcePoseBakeFactory() = SavedFactory; };
    auto Stub = MakeShared<FStub>();
    MMDSourcePoseBakeFactory().BindLambda([Stub](const FIKRetargetProcessor&) -> TSharedPtr<IMMDPmxSourcePoseBake> { return Stub; });
    FIKRetargetProcessor Processor;
    FMMDPmxSourcePoseBakeOp Op;
    TArray<FTransform> Pose = {FTransform::Identity};
    TArray<FTransform> Input;
    Op.Run(Processor, 0.0, Input, Pose);
    TestTrue(TEXT("Live poses are untouched without an offline sample"), Pose[0].Equals(FTransform::Identity));
    TStrongObjectPtr<UAnimSequence> Sequence(NewObject<UAnimSequence>());
    Op.UpdateFromAnimSequence(Sequence.Get(), 0.f);
    Op.Run(Processor, 0.0, Input, Pose);
    TestEqual(TEXT("Offline provider runs once"), Stub->Calls, 1);
    TestTrue(TEXT("Complete evaluated output is committed"), Pose[0].GetTranslation().Equals(FVector(1, 2, 3)));
    Pose[0] = FTransform::Identity;
    Op.Run(Processor, 0.0, Input, Pose);
    TestTrue(TEXT("A consumed sample cannot contaminate a live frame"), Pose[0].Equals(FTransform::Identity));
    Op.UpdateFromAnimSequence(Sequence.Get(), 0.f);
    Op.OnPlaybackReset();
    Op.Run(Processor, 0.0, Input, Pose);
    TestEqual(TEXT("Playback reset clears pending sample"), Stub->Calls, 1);
    Stub->bInvalid = true;
    AddExpectedError(TEXT("ToManny source Post sampling failed"), EAutomationExpectedErrorFlags::Contains, 1);
    Op.UpdateFromAnimSequence(Sequence.Get(), 0.f);
    Op.Run(Processor, 0.0, Input, Pose);
    TestTrue(TEXT("Failed evaluation cannot commit a partial pose"), Pose[0].Equals(FTransform::Identity));
    return !HasAnyErrors();
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMMDToMannyBakeTest,
    "MMD2Unreal.Retarget.ToMannyBake", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FMMDToMannyBakeTest::RunTest(const FString&)
{
    // Use the same native Sequencer-backed writer as a fully loaded Editor.
    FModuleManager::LoadModuleChecked<IModuleInterface>(TEXT("AnimationData"));
    FString MeshPath, VmdPath;
    if (!FParse::Value(FCommandLine::Get(), TEXT("MMDRetargetMesh="), MeshPath) ||
        !FParse::Value(FCommandLine::Get(), TEXT("MMDToMannyVmd="), VmdPath))
    {
        AddError(TEXT("Requires -MMDRetargetMesh and -MMDToMannyVmd (an IK-driven VMD)."));
        return false;
    }
    TStrongObjectPtr<USkeletalMesh> Mesh(LoadObject<USkeletalMesh>(nullptr, *MeshPath));
    if (!TestNotNull(TEXT("PMX mesh"), Mesh.Get())) return false;
    TArray<FString> Warnings;
    if (!TestTrue(TEXT("Build both RTGs"), MMDPmxIKRigFixup::RebuildGeneratedRetargetAssets(*Mesh, Warnings))) return false;
    const FString Name = TEXT("RTG_") + Mesh->GetName() + TEXT("_ToManny");
    const FString RigPath = FPackageName::GetLongPackagePath(Mesh->GetOutermost()->GetName()) / TEXT("Rig");
    TStrongObjectPtr<UIKRetargeter> Rtg(LoadObject<UIKRetargeter>(nullptr, *(RigPath / Name + TEXT(".") + Name)));
    if (!TestNotNull(TEXT("ToManny RTG"), Rtg.Get())) return false;
    auto* RtgController = UIKRetargeterController::GetController(Rtg.Get());
    USkeletalMesh* Target = RtgController->GetPreviewMesh(ERetargetSourceOrTarget::Target);
    if (!TestNotNull(TEXT("Manny target"), Target)) return false;

    TStrongObjectPtr<UMMDVmdImportOptions> Options(NewObject<UMMDVmdImportOptions>());
    Options->TargetSkeletalMesh = Mesh.Get();
    FText Error;
    UPackage* Package = CreatePackage(*FString::Printf(TEXT("/Game/ToMannyBakeTest/IKInput_%s"), *FGuid::NewGuid().ToString(EGuidFormats::Digits)));
    TStrongObjectPtr<UAnimSequence> Input(Cast<UAnimSequence>(FMMDVmdAssetImporter::Import(
        VmdPath, Package, TEXT("IKInput"), RF_Public | RF_Standalone, *Options, Error, Warnings)));
    if (!TestNotNull(*Error.ToString(), Input.Get())) return false;
    TArray<FName> OriginalTracks;
    Input->GetDataModel()->GetBoneTrackNames(OriginalTracks);
    TArray<FTransform> OriginalSourceKeys;
    const TArray<FFrameNumber> SampleFrames = {FFrameNumber(0), FFrameNumber(Input->GetNumberOfSampledKeys() / 2), FFrameNumber(Input->GetNumberOfSampledKeys() - 1)};
    for (FName Track : OriginalTracks)
        for (FFrameNumber Frame : SampleFrames) OriginalSourceKeys.Add(Input->GetDataModel()->GetBoneTrackTransform(Track, Frame));
    UClass* OriginalPostClass = Mesh->GetPostProcessAnimBlueprint().Get();
    const bool bOriginalRootLock = Input->bForceRootLock;
    const int32 OriginalBoneCount = Mesh->GetRefSkeleton().GetNum();
    FIKRetargetBatchOperationInputs Batch;
    Batch.AssetsToRetarget.Add(FAssetData(Input.Get()));
    Batch.SourceMesh = Mesh.Get(); Batch.TargetMesh = Target; Batch.IKRetargetAsset = Rtg.Get();
    Batch.TargetPath = TEXT("/Game/ToMannyBakeTest/Output");
    Batch.bIncludeReferencedAssets = false;
    const TArray<FName> Bones = {TEXT("pelvis"), TEXT("thigh_l"), TEXT("calf_l"), TEXT("foot_l"), TEXT("thigh_r"), TEXT("calf_r"), TEXT("foot_r")};
    for (FName Bone : Bones)
    {
        const int32 Index = Target->GetRefSkeleton().FindBoneIndex(Bone);
        if (!TestTrue(TEXT("Required target bone has a parent"), Index > 0 && Target->GetRefSkeleton().GetParentIndex(Index) != INDEX_NONE)) return false;
    }
    struct FCapture final : IMMDPmxSourcePoseBake
    {
        TSharedPtr<IMMDPmxSourcePoseBake> Inner;
        TArray<int32> Indices, Parents;
        TArray<FTransform>* Globals = nullptr;
        TArray<FTransform>* Locals = nullptr;
        TArray<float>* Times = nullptr;
        virtual void ResetPlayback() override { if (Inner) Inner->ResetPlayback(); }
        virtual bool Evaluate(const FIKRetargetProcessor& Processor, UAnimSequence& Sequence,
            float Time, double Delta, TArray<FTransform>& Out) override
        {
            if (!Inner || !Inner->Evaluate(Processor, Sequence, Time, Delta, Out)) return false;
            Times->Add(Time);
            for (int32 Bone = 0; Bone < Indices.Num(); ++Bone)
            {
                Globals->Add(Out[Indices[Bone]]);
                Locals->Add(Out[Indices[Bone]].GetRelativeTransform(Out[Parents[Bone]]));
            }
            return true;
        }
    };
    TArray<FTransform> SampledGlobals, SampledLocals;
    TArray<float> SampledTimes;
    const auto OriginalFactory = MMDSourcePoseBakeFactory();
    ON_SCOPE_EXIT { MMDSourcePoseBakeFactory() = OriginalFactory; };
    MMDSourcePoseBakeFactory().BindLambda([&](const FIKRetargetProcessor& Processor) -> TSharedPtr<IMMDPmxSourcePoseBake>
    {
        auto Capture = MakeShared<FCapture>();
        Capture->Inner = OriginalFactory.Execute(Processor);
        Capture->Globals = &SampledGlobals; Capture->Locals = &SampledLocals; Capture->Times = &SampledTimes;
        for (FName Bone : Bones)
        {
            const int32 Index = Target->GetRefSkeleton().FindBoneIndex(Bone);
            Capture->Indices.Add(Index); Capture->Parents.Add(Target->GetRefSkeleton().GetParentIndex(Index));
        }
        return Capture;
    });
    const TArray<FAssetData> Results = UIKRetargetBatchOperation::RunBatchRetarget(Batch);
    MMDSourcePoseBakeFactory() = OriginalFactory;
    if (!TestEqual(TEXT("Capture every corrected offline sample"), SampledTimes.Num(), Input->GetNumberOfSampledKeys())) return false;
    if (!TestEqual(TEXT("Native batch returns one sequence"), Results.Num(), 1)) return false;
    TStrongObjectPtr<UAnimSequence> Baked(Cast<UAnimSequence>(Results[0].GetAsset()));
    if (!TestNotNull(TEXT("Baked sequence"), Baked.Get())) return false;

    TStrongObjectPtr<USkeletalMeshComponent> Source(NewObject<USkeletalMeshComponent>());
    Source->SetSkeletalMesh(Mesh.Get());
    Source->SetAnimInstanceClass(UMMDToMannySourcePoseInstance::StaticClass());
    Source->RegisterComponentWithWorld(GEditor->GetEditorWorldContext().World());
    Source->SetAnimation(Input.Get());
    ON_SCOPE_EXIT { Source->DestroyComponent(); };
    TStrongObjectPtr<USkeletalMeshComponent> RawSource(NewObject<USkeletalMeshComponent>());
    RawSource->SetSkeletalMesh(Mesh.Get());
    RawSource->SetDisablePostProcessBlueprint(true);
    RawSource->SetAnimInstanceClass(UMMDToMannySourcePoseInstance::StaticClass());
    RawSource->RegisterComponentWithWorld(GEditor->GetEditorWorldContext().World());
    RawSource->SetAnimation(Input.Get());
    ON_SCOPE_EXIT { RawSource->DestroyComponent(); };
    TStrongObjectPtr<USkeletalMeshComponent> Playback(NewObject<USkeletalMeshComponent>());
    Playback->SetSkeletalMesh(Target);
    Playback->SetDisablePostProcessBlueprint(true);
    Playback->SetAnimInstanceClass(UMMDToMannySourcePoseInstance::StaticClass());
    Playback->RegisterComponentWithWorld(GEditor->GetEditorWorldContext().World());
    Playback->SetAnimation(Baked.Get());
    ON_SCOPE_EXIT { Playback->DestroyComponent(); };
    TestNotNull(TEXT("Real source Post ABP"), Source->GetPostProcessInstance());
    FIKRetargetProcessor Preview;
    FRetargetInitParameters Init;
    Init.SourceSkeletalMesh = Mesh.Get(); Init.TargetSkeletalMesh = Target; Init.RetargeterAsset = Rtg.Get();
    Preview.Initialize(Init);
    if (!TestTrue(TEXT("RTG initialized"), Preview.IsInitialized())) return false;
    FIKRetargetProcessor RawProcessor;
    RawProcessor.Initialize(Init);
    const auto& Ref = Target->GetRefSkeleton();
    const IAnimationDataModel* Model = Baked->GetDataModel();
    const FString DataModelClass = Baked->GetDataModelInterface().GetObject()->GetClass()->GetName();
    const bool bEulerWriter = DataModelClass == TEXT("AnimationSequencerDataModel");
    AddInfo(FString::Printf(TEXT("Native data model: %s"), *DataModelClass));
    FString Csv = TEXT("frame,time,bone,parent,preview_bake_position_cm,preview_bake_rotation_deg,bake_rotation_from_first_deg,raw_sample_bake_rotation_deg,component_position_error_cm,playback_position_error_cm\n");
    TMap<FName, double> MaxErrors, MaxMotion, MaxRawErrors;
    double MaxLocalPositionError = 0, MaxGlobalPositionError = 0, MaxPlaybackPositionError = 0, MaxStepError = 0;
    double MaxSamplePositionError = 0, MaxSampleRotationError = 0, MaxWriterRotationError = 0;
    TMap<FName, FQuat> PreviousExpected, PreviousStored;
    bool bSourcePostChangesLegs = false;
    for (FName Bone : Bones)
    {
        if (!TestTrue(*FString::Printf(TEXT("Track %s exists"), *Bone.ToString()), Model->IsValidBoneTrackName(Bone)) ||
            !TestTrue(TEXT("Required target bone exists"), Ref.FindBoneIndex(Bone) != INDEX_NONE)) return false;
        const int32 Index = Ref.FindBoneIndex(Bone);
        const FName ExpectedParent = Bone.ToString().StartsWith(TEXT("thigh")) ? FName(TEXT("pelvis")) :
            Bone.ToString().StartsWith(TEXT("calf")) ? FName(*Bone.ToString().Replace(TEXT("calf"), TEXT("thigh"))) :
            Bone.ToString().StartsWith(TEXT("foot")) ? FName(*Bone.ToString().Replace(TEXT("foot"), TEXT("calf"))) : FName(TEXT("root"));
        TestEqual(TEXT("Manny parent hierarchy"), Ref.GetBoneName(Ref.GetParentIndex(Index)), ExpectedParent);
        TArray<FTransform> Keys;
        Model->GetBoneTrackTransforms(Bone, Keys);
        TestEqual(TEXT("Every required track has every sample"), Keys.Num(), Input->GetNumberOfSampledKeys());
    }
    // Consecutive frames include start/end and avoid hiding discontinuities behind sparse sampling.
    const int32 Count = Input->GetNumberOfSampledKeys();
    TArray<FTransform> ExpectedGlobals;
    ExpectedGlobals.Reserve(Count * Bones.Num());
    for (int32 Frame = 0; Frame < Count; ++Frame)
    {
        const float Time = Input->GetTimeAtFrame(Frame);
        if (!TestEqual(TEXT("Captured offline frame time matches preview"), SampledTimes[Frame], Time)) return false;
        Source->SetPosition(Time, false);
        Source->TickAnimation(0.f, false);
        Source->RefreshBoneTransforms();
        RawSource->SetPosition(Time, false); RawSource->TickAnimation(0.f, false); RawSource->RefreshBoneTransforms();
        Playback->SetPosition(Time, false); Playback->TickAnimation(0.f, false); Playback->RefreshBoneTransforms();
        TArray<FTransform> Pose = Source->GetComponentSpaceTransforms();
        for (FTransform& Transform : Pose) Transform.SetScale3D(FVector::OneVector);
        Preview.ApplySourceScaleToPose(Pose);
        FRetargetProfile Profile;
        Profile.FillProfileWithAssetSettings(Rtg.Get());
        FRetargetRunParameters Run; Run.SourceGlobalPose = &Pose;
        Run.Profile = &Profile;
        Run.DeltaTime = Frame ? Time - Input->GetTimeAtFrame(Frame - 1) : Time;
        const TArray<FTransform> Output = Preview.RunRetargeter(Run);
        TArray<FTransform> RawPose = RawSource->GetComponentSpaceTransforms();
        for (FTransform& Transform : RawPose) Transform.SetScale3D(FVector::OneVector);
        RawProcessor.ApplySourceScaleToPose(RawPose);
        Run.SourceGlobalPose = &RawPose;
        const TArray<FTransform> RawOutput = RawProcessor.RunRetargeter(Run);
        TArray<FTransform> StoredGlobal;
        StoredGlobal.SetNum(Ref.GetNum());
        for (int32 BoneIndex = 0; BoneIndex < Ref.GetNum(); ++BoneIndex)
        {
            const FName BoneName = Ref.GetBoneName(BoneIndex);
            const FTransform StoredLocal = Model->IsValidBoneTrackName(BoneName) ? Model->GetBoneTrackTransform(BoneName, FFrameNumber(Frame)) : Ref.GetRefBonePose()[BoneIndex];
            const int32 Parent = Ref.GetParentIndex(BoneIndex);
            StoredGlobal[BoneIndex] = Parent == INDEX_NONE ? StoredLocal : StoredLocal * StoredGlobal[Parent];
        }
        for (FName Bone : Bones)
        {
            const int32 Index = Ref.FindBoneIndex(Bone), Parent = Ref.GetParentIndex(Index);
            ExpectedGlobals.Add(Output[Index]);
            const FTransform Local = Output[Index].GetRelativeTransform(Output[Parent]);
            const FTransform Stored = Model->GetBoneTrackTransform(Bone, FFrameNumber(Frame));
            const int32 CaptureIndex = Frame * Bones.Num() + Bones.Find(Bone);
            const FTransform& Sample = SampledLocals[CaptureIndex];
            MaxSamplePositionError = FMath::Max(MaxSamplePositionError, FVector::Distance(Output[Index].GetTranslation(), SampledGlobals[CaptureIndex].GetTranslation()));
            MaxSampleRotationError = FMath::Max(MaxSampleRotationError, FMath::RadiansToDegrees(Local.GetRotation().GetNormalized().AngularDistance(Sample.GetRotation().GetNormalized())));
            FQuat WrittenRotation(FQuat4f(Sample.GetRotation().GetNormalized()));
            if (bEulerWriter) WrittenRotation = FQuat(FRotator3f::MakeFromEuler(FQuat4f(WrittenRotation).Euler()).Quaternion());
            MaxWriterRotationError = FMath::Max(MaxWriterRotationError, FMath::RadiansToDegrees(WrittenRotation.GetNormalized().AngularDistance(Stored.GetRotation().GetNormalized())));
            const double PosError = FVector::Distance(Local.GetTranslation(), Stored.GetTranslation());
            const double RotError = FMath::RadiansToDegrees(Local.GetRotation().AngularDistance(Stored.GetRotation()));
            const double Motion = FMath::RadiansToDegrees(Stored.GetRotation().AngularDistance(Model->GetBoneTrackTransform(Bone, FFrameNumber(0)).GetRotation()));
            const FTransform RawLocal = RawOutput[Index].GetRelativeTransform(RawOutput[Parent]);
            const double RawError = FMath::RadiansToDegrees(RawLocal.GetRotation().AngularDistance(Stored.GetRotation()));
            const double GlobalError = FVector::Distance(Output[Index].GetTranslation(), StoredGlobal[Index].GetTranslation());
            const double PlaybackError = FVector::Distance(Output[Index].GetTranslation(), Playback->GetComponentSpaceTransforms()[Index].GetTranslation());
            bSourcePostChangesLegs |= Bone != TEXT("pelvis") && FMath::RadiansToDegrees(Local.GetRotation().AngularDistance(RawLocal.GetRotation())) > 1.0;
            MaxLocalPositionError = FMath::Max(MaxLocalPositionError, PosError);
            MaxGlobalPositionError = FMath::Max(MaxGlobalPositionError, GlobalError);
            MaxPlaybackPositionError = FMath::Max(MaxPlaybackPositionError, PlaybackError);
            MaxRawErrors.FindOrAdd(Bone) = FMath::Max(MaxRawErrors.FindRef(Bone), RawError);
            if (Frame > 0)
            {
                const FQuat ExpectedStep = Local.GetRotation() * PreviousExpected[Bone].Inverse();
                const FQuat StoredStep = Stored.GetRotation() * PreviousStored[Bone].Inverse();
                MaxStepError = FMath::Max(MaxStepError, FMath::RadiansToDegrees(ExpectedStep.AngularDistance(StoredStep)));
            }
            PreviousExpected.Add(Bone, Local.GetRotation()); PreviousStored.Add(Bone, Stored.GetRotation());
            MaxErrors.FindOrAdd(Bone) = FMath::Max(MaxErrors.FindRef(Bone), RotError);
            MaxMotion.FindOrAdd(Bone) = FMath::Max(MaxMotion.FindRef(Bone), Motion);
            Csv += FString::Printf(TEXT("%d,%.6f,%s,%s,%.6f,%.6f,%.6f,%.6f,%.6f,%.6f\n"), Frame, Time, *Bone.ToString(), *Ref.GetBoneName(Parent).ToString(), PosError, RotError, Motion, RawError, GlobalError, PlaybackError);
        }
    }
    TestTrue(TEXT("Fixture exercises PMX Post/IK rather than FK-only motion"), bSourcePostChangesLegs);
    TestTrue(TEXT("Local translations preserve complete evaluated pose"), MaxLocalPositionError < 0.01);
    TestTrue(TEXT("Corrected offline samples match the independent RTG before writing"), MaxSamplePositionError < 0.01 && MaxSampleRotationError < 0.01);
    TestTrue(TEXT("Saved rotations agree with native quaternion/Euler writer semantics"), MaxWriterRotationError < 0.001);
    // Sequencer's native float quaternion -> Euler conversion snaps pitch near 90 degrees.
    // The 0.1-degree local angular bound below can propagate to about 0.2 cm at a foot.
    TestTrue(TEXT("Component-space hierarchy reconstructs the RTG output within native writer precision"), MaxGlobalPositionError < 0.2);
    TestTrue(TEXT("Animation playback agrees without a target Post ABP"), MaxPlaybackPositionError < 0.2);
    TestTrue(TEXT("Adjacent rotation deltas agree over the entire motion"), MaxStepError < 0.1);
    AddInfo(FString::Printf(TEXT("Max local=%.6f cm, component=%.6f cm, playback=%.6f cm, step=%.6f deg"), MaxLocalPositionError, MaxGlobalPositionError, MaxPlaybackPositionError, MaxStepError));
    AddInfo(FString::Printf(TEXT("Before writer: %.9f cm / %.9f deg; native writer rotation residual %.9f deg"), MaxSamplePositionError, MaxSampleRotationError, MaxWriterRotationError));
    const FString Report = FPaths::ProjectSavedDir() / TEXT("ToMannyBake.csv");
    TestTrue(TEXT("Write per-frame evidence"), FFileHelper::SaveStringToFile(Csv, *Report));
    AddInfo(FString::Printf(TEXT("Compared %d frames: %s"), Count, *Report));
    for (FName Bone : Bones)
    {
        AddInfo(FString::Printf(TEXT("%s max rotation error=%.6f deg; motion=%.6f deg; raw sampler error=%.6f deg"), *Bone.ToString(), MaxErrors.FindRef(Bone), MaxMotion.FindRef(Bone), MaxRawErrors.FindRef(Bone)));
        TestTrue(*FString::Printf(TEXT("%s matches Post-evaluated preview"), *Bone.ToString()), MaxErrors.FindRef(Bone) < 0.1);
        TestTrue(*FString::Printf(TEXT("%s has changing keys"), *Bone.ToString()), MaxMotion.FindRef(Bone) > 0.1);
    }
    TArray<FName> RemainingTracks;
    Input->GetDataModel()->GetBoneTrackNames(RemainingTracks);
    TestTrue(TEXT("Ordinary VMD authoring track names are unchanged"), OriginalTracks == RemainingTracks);
    int32 KeyIndex = 0;
    bool bSourceKeysPreserved = true;
    for (FName Track : OriginalTracks)
        for (FFrameNumber Frame : SampleFrames)
            bSourceKeysPreserved &= OriginalSourceKeys[KeyIndex++].Equals(Input->GetDataModel()->GetBoneTrackTransform(Track, Frame), 0.0);
    TestTrue(TEXT("Ordinary VMD authoring keys are unchanged"), bSourceKeysPreserved);
    TestEqual(TEXT("Source Root Lock flag is unchanged"), Input->bForceRootLock, bOriginalRootLock);
    TestEqual(TEXT("Existing source Post ABP remains assigned"), Mesh->GetPostProcessAnimBlueprint().Get(), OriginalPostClass);
    TestEqual(TEXT("No source skeleton bones were added"), Mesh->GetRefSkeleton().GetNum(), OriginalBoneCount);
    // Save the native batch result and expected component-space transforms for an independent cold-load test.
    FSavePackageArgs SaveArgs; SaveArgs.TopLevelFlags = RF_Public | RF_Standalone; SaveArgs.SaveFlags = SAVE_NoError;
    TestTrue(TEXT("Save native batch animation"), UPackage::SavePackage(Baked->GetOutermost(), Baked.Get(),
        *FPackageName::LongPackageNameToFilename(Baked->GetOutermost()->GetName(), FPackageName::GetAssetPackageExtension()), SaveArgs));
    TestTrue(TEXT("Save cold-load asset path"), FFileHelper::SaveStringToFile(Baked->GetPathName(), *(FPaths::ProjectSavedDir() / TEXT("ToMannyBakeAsset.txt"))));
    FBufferArchive Expected;
    Expected << ExpectedGlobals;
    TestTrue(TEXT("Save cold-load expected poses"), FFileHelper::SaveArrayToFile(Expected, *(FPaths::ProjectSavedDir() / TEXT("ToMannyBakeExpected.bin"))));
    return !HasAnyErrors();
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMMDToMannyReloadTest,
    "MMD2Unreal.Retarget.ToMannyReload", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FMMDToMannyReloadTest::RunTest(const FString&)
{
    FString AssetPath;
    TArray<uint8> Bytes;
    if (!TestTrue(TEXT("Read prior bake path"), FFileHelper::LoadFileToString(AssetPath, *(FPaths::ProjectSavedDir() / TEXT("ToMannyBakeAsset.txt")))) ||
        !TestTrue(TEXT("Read prior evaluated poses"), FFileHelper::LoadFileToArray(Bytes, *(FPaths::ProjectSavedDir() / TEXT("ToMannyBakeExpected.bin"))))) return false;
    TArray<FTransform> Expected;
    FMemoryReader Reader(Bytes); Reader << Expected;
    TStrongObjectPtr<UAnimSequence> Animation(LoadObject<UAnimSequence>(nullptr, *AssetPath));
    if (!TestNotNull(TEXT("Cold-load saved native animation"), Animation.Get())) return false;
    USkeletalMesh* Mesh = Animation->GetPreviewMesh();
    if (!TestNotNull(TEXT("Saved Manny preview mesh"), Mesh)) return false;
    const auto& Ref = Mesh->GetRefSkeleton();
    const TArray<FName> Bones = {TEXT("pelvis"), TEXT("thigh_l"), TEXT("calf_l"), TEXT("foot_l"), TEXT("thigh_r"), TEXT("calf_r"), TEXT("foot_r")};
    if (!TestEqual(TEXT("Expected data covers all samples"), Expected.Num(), Animation->GetNumberOfSampledKeys() * Bones.Num())) return false;
    TStrongObjectPtr<USkeletalMeshComponent> Playback(NewObject<USkeletalMeshComponent>());
    Playback->SetSkeletalMesh(Mesh);
    Playback->SetDisablePostProcessBlueprint(true);
    Playback->SetAnimInstanceClass(UMMDToMannySourcePoseInstance::StaticClass());
    Playback->RegisterComponentWithWorld(GEditor->GetEditorWorldContext().World());
    Playback->SetAnimation(Animation.Get());
    ON_SCOPE_EXIT { Playback->DestroyComponent(); };
    double MaxPositionError = 0.0, MaxRotationError = 0.0;
    for (int32 Frame = 0; Frame < Animation->GetNumberOfSampledKeys(); ++Frame)
    {
        Playback->SetPosition(Animation->GetTimeAtFrame(Frame), false);
        Playback->TickAnimation(0.f, false); Playback->RefreshBoneTransforms();
        for (int32 Bone = 0; Bone < Bones.Num(); ++Bone)
        {
            const int32 Index = Ref.FindBoneIndex(Bones[Bone]);
            if (!TestTrue(TEXT("Reloaded hierarchy contains required bone"), Index != INDEX_NONE)) return false;
            const FTransform& Actual = Playback->GetComponentSpaceTransforms()[Index];
            const FTransform& Reference = Expected[Frame * Bones.Num() + Bone];
            MaxPositionError = FMath::Max(MaxPositionError, FVector::Distance(Actual.GetTranslation(), Reference.GetTranslation()));
            MaxRotationError = FMath::Max(MaxRotationError, FMath::RadiansToDegrees(Actual.GetRotation().AngularDistance(Reference.GetRotation())));
        }
    }
    AddInfo(FString::Printf(TEXT("Cold playback %d frames x %d bones: max position %.6f cm, rotation %.6f deg; asset=%s"),
        Animation->GetNumberOfSampledKeys(), Bones.Num(), MaxPositionError, MaxRotationError, *AssetPath));
    TestTrue(TEXT("Cold playback positions preserve RTG pose"), MaxPositionError < 0.2);
    TestTrue(TEXT("Cold playback rotations preserve RTG pose"), MaxRotationError < 0.2);
    return !HasAnyErrors();
}
#endif
