#if WITH_DEV_AUTOMATION_TESTS

#include "Misc/AutomationTest.h"

#include "AssetRegistry/IAssetRegistry.h"
#include "ControlRig.h"
#include "ControlRigAssetReference.h"
#include "ControlRigGizmoLibrary.h"
#include "ControlRigBlueprintGeneratedClass.h"
#include "ControlRigBlueprintLegacy.h"
#include "Engine/SkeletalMesh.h"
#include "Animation/Skeleton.h"
#include "HAL/FileManager.h"
#include "IControlRigEditorModule.h"
#include "Import/MMDPmxFactory.h"
#include "Import/MMDPmxFinalizeProgress.h"
#include "Misc/FileHelper.h"
#include "Misc/PackageName.h"
#include "Misc/Paths.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "LevelSequence.h"
#include "MovieScene.h"
#include "Components/SkeletalMeshComponent.h"
#include "Sequencer/MovieSceneControlRigParameterTrack.h"
#include "Sequencer/MovieSceneControlRigParameterSection.h"
#include "Rigs/RigHierarchy.h"
#include "Units/Execution/RigUnit_BeginExecution.h"
#include "Units/Execution/RigUnit_InverseExecution.h"
#include "UObject/Package.h"
#include "UObject/StrongObjectPtr.h"
#include "UObject/SavePackage.h"

namespace
{
struct FControlRigPersistencePmxFixture
{
    TArray<uint8> Bytes;

    template<typename T>
    void Put(T Value)
    {
        Bytes.Append(reinterpret_cast<const uint8*>(&Value), sizeof(T));
    }

    void Text(const TCHAR* Value)
    {
        FTCHARToUTF8 Utf8(Value);
        Put<int32>(Utf8.Length());
        Bytes.Append(reinterpret_cast<const uint8*>(Utf8.Get()), Utf8.Length());
    }

    void Vec(float X, float Y, float Z)
    {
        Put(X);
        Put(Y);
        Put(Z);
    }

    void Write()
    {
        for (uint8 Value : {'P', 'M', 'X', ' '}) Put(Value);
        Put(2.1f);
        Put<uint8>(8);
        for (uint8 Value : {1, 0, 4, 4, 4, 4, 4, 4}) Put(Value);
        Text(TEXT("Control Rig Persistence Fixture"));
        Text(TEXT("Control Rig Persistence Fixture"));
        Text(TEXT(""));
        Text(TEXT(""));

        Put<int32>(3);
        for (int32 Index = 0; Index < 3; ++Index)
        {
            Vec(Index == 1 ? 1.0f : 0.0f, Index == 2 ? 1.0f : 0.0f, 0.0f);
            Vec(0.0f, 0.0f, -1.0f);
            Put(Index == 1 ? 1.0f : 0.0f);
            Put(Index == 2 ? 1.0f : 0.0f);
            Put<uint8>(Index == 0 ? 3 : 4);
            Put<int32>(0);
            Put<int32>(1);
            if (Index == 0)
            {
                Put(0.35f);
                Vec(0.0f, 0.3f, 0.0f);
                Vec(0.1f, 0.0f, 0.0f);
                Vec(0.0f, 0.2f, 0.0f);
            }
            else
            {
                Put<int32>(-1);
                Put<int32>(-1);
                Put(0.35f);
                Put(0.65f);
                Put(0.0f);
                Put(0.0f);
            }
            Put(1.0f);
        }

        Put<int32>(3);
        Put<int32>(0);
        Put<int32>(1);
        Put<int32>(2);

        Put<int32>(0);

        Put<int32>(1);
        Text(TEXT("Material"));
        Text(TEXT("Material"));
        Vec(1.0f, 1.0f, 1.0f);
        Put(1.0f);
        Vec(0.0f, 0.0f, 0.0f);
        Put(0.0f);
        Vec(0.5f, 0.5f, 0.5f);
        Put<uint8>(0);
        Vec(0.0f, 0.0f, 0.0f);
        Put(0.0f);
        Put(0.0f);
        Put<int32>(-1);
        Put<int32>(-1);
        Put<uint8>(0);
        Put<uint8>(1);
        Put<uint8>(0);
        Text(TEXT(""));
        Put<int32>(3);

        Put<int32>(2);
        for (int32 Index = 0; Index < 2; ++Index)
        {
            Text(Index == 0 ? TEXT("センター") : TEXT("頭"));
            Text(Index == 0 ? TEXT("center") : TEXT("head"));
            Vec(0.0f, static_cast<float>(Index), 0.0f);
            Put<int32>(Index - 1);
            Put<int32>(0);
            Put<uint16>(0x001e);
            Vec(0.0f, 1.0f, 0.0f);
        }

        Put<int32>(1);
        Text(TEXT("Vertex"));
        Text(TEXT("Vertex"));
        Put<uint8>(4);
        Put<uint8>(1);
        Put<int32>(1);
        Put<int32>(0);
        Vec(0.0f, 0.1f, 0.0f);

        Put<int32>(0);
        Put<int32>(0);
        Put<int32>(0);
        Put<int32>(0);
    }
};

int32 CountRigElements(const URigHierarchy* Hierarchy, ERigElementType ElementType)
{
    return Hierarchy ? Hierarchy->GetAllKeys(true, ElementType).Num() : 0;
}

bool CheckControlDrivesBone(FAutomationTestBase& Test, UControlRigBlueprint& Blueprint)
{
    // Exercise the asset reference and channel creation used by Sequencer,
    // rather than an editor preview created by Blueprint.CreateControlRig().
    TStrongObjectPtr<ULevelSequence> Sequence(NewObject<ULevelSequence>());
    Sequence->Initialize();
    UMovieScene* Scene = Sequence->GetMovieScene();
    const FGuid Binding = Scene->AddPossessable(TEXT("MMD mesh"), USkeletalMeshComponent::StaticClass());
    UMovieSceneControlRigParameterTrack* Track = Scene->AddTrack<UMovieSceneControlRigParameterTrack>(Binding);
    FControlRigAssetStrongReference Reference(Blueprint.GeneratedClass.Get());
    TStrongObjectPtr<UControlRig> Rig(Reference.CreateInstance(Track));
    if (!Test.TestNotNull(TEXT("Sequencer creates a runtime Control Rig"), Rig.Get())) return false;
    Rig->Initialize(true);
    Rig->Evaluate_AnyThread();
    const UControlRig* DefaultRig = Cast<UControlRig>(Blueprint.GeneratedClass->GetDefaultObject());
    Test.TestTrue(TEXT("CDO persists the authored shape libraries"),
        DefaultRig && DefaultRig->GetShapeLibraries() == Blueprint.GetShapeLibraries());
    Test.TestTrue(TEXT("Evaluated Sequencer instance retains the authored shape libraries"),
        Rig->GetShapeLibraries() == Blueprint.GetShapeLibraries());
    Test.AddInfo(FString::Printf(TEXT("%s shape libraries: Blueprint=%d runtime=%d"), *Blueprint.GetName(),
        Blueprint.GetShapeLibraries().Num(), Rig->GetShapeLibraries().Num()));
    Test.TestFalse(TEXT("Runtime retains a shape library after cold load"), Rig->GetShapeLibraries().IsEmpty());
    const URigHierarchy* ShapeHierarchy = Rig->GetHierarchy();
    if (!Test.TestNotNull(TEXT("Runtime rig has a hierarchy"), ShapeHierarchy)) return false;
    for (const FRigControlElement* Element : ShapeHierarchy->GetControlElements())
    {
        if (!Test.TestNotNull(TEXT("Control element is valid"), Element)) continue;
        const FRigControlSettings Settings = ShapeHierarchy->MakeControlSettings(Element);
        if (!Settings.bShapeVisible) continue;
        const FControlRigShapeDefinition* Shape = UControlRigShapeLibrary::GetShapeByName(
            Settings.ShapeName, Rig->GetShapeLibraries(), Rig->GetShapeLibraryNameMap(), false);
        if (Test.TestNotNull(*FString::Printf(TEXT("Visible control %s resolves its shape"), *Element->GetKey().Name.ToString()), Shape))
            Test.TestNotNull(TEXT("Control shape proxy can be loaded without compiling CR"), Shape->GetShapeProxy());
    }
    UMovieSceneControlRigParameterSection* Section = Cast<UMovieSceneControlRigParameterSection>(
        Track->CreateControlRigSection(FFrameNumber(0), Rig.Get(), true));
    if (!Test.TestNotNull(TEXT("Sequencer creates control channels"), Section)) return false;
    // Sequencer requests the lazily cached proxy before using ControlChannelMap.
    Section->GetChannelProxy();
    Test.TestTrue(TEXT("Center control is keyable immediately"), Section->ControlChannelMap.Contains(TEXT("CTRL_Center")));
    URigHierarchy* Hierarchy = Rig->GetHierarchy();
    const FRigElementKey Bone(TEXT("センター"), ERigElementType::Bone);
    const FRigElementKey Control(TEXT("CTRL_Center"), ERigElementType::Control);
    if (!Test.TestTrue(TEXT("Runtime has center bone and control"), Hierarchy && Hierarchy->Contains(Bone) && Hierarchy->Contains(Control)))
        return false;
    const FTransform Before = Hierarchy->GetGlobalTransform(Bone);
    FTransform Target = Hierarchy->GetGlobalTransform(Control);
    const FVector Delta(7.0, 3.0, 11.0);
    Target.AddToTranslation(Delta);
    Rig->SetControlGlobalTransform(Control.Name, Target, false);
    Rig->Evaluate_AnyThread();
    return Test.TestTrue(*FString::Printf(TEXT("%s control moves its bone without editor compile"), *Blueprint.GetName()),
        Hierarchy->GetGlobalTransform(Bone).GetTranslation().Equals(Before.GetTranslation() + Delta, 0.01));
}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FMMDControlRigPersistenceTest,
    "MMD2Unreal.Editor.ControlRig.Persistence",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FMMDControlRigPersistenceTest::RunTest(const FString& Parameters)
{
    FControlRigPersistencePmxFixture Fixture;
    Fixture.Write();

    const FString Token = FGuid::NewGuid().ToString(EGuidFormats::Digits);
    const FString MeshName = TEXT("SK_CRCompile_") + Token;
    const FString PmxFile = FPaths::ProjectSavedDir() /
        (TEXT("MMD_ControlRigPersistence_") + Token + TEXT(".pmx"));
    if (!TestTrue(TEXT("Write Control Rig persistence PMX fixture"),
        FFileHelper::SaveArrayToFile(Fixture.Bytes, *PmxFile)))
    {
        return false;
    }

    const FString MeshPackageName = TEXT("/Game/MMD2UnrealControlRigPersistence/") + MeshName;
    UPackage* MeshPackage = CreatePackage(*MeshPackageName);
    UMMDPmxFactory* Factory = NewObject<UMMDPmxFactory>();
    bool bCanceled = false;
    USkeletalMesh* Mesh = Cast<USkeletalMesh>(Factory->ImportObject(
        USkeletalMesh::StaticClass(),
        MeshPackage,
        FName(*MeshName),
        RF_Public | RF_Standalone,
        PmxFile,
        nullptr,
        bCanceled));

    if (!TestFalse(TEXT("Control Rig persistence import is not canceled"), bCanceled) ||
        !TestNotNull(TEXT("Control Rig persistence import creates a skeletal mesh"), Mesh))
    {
        return false;
    }

    TArray<FString> RuntimeWarnings;
    const bool bDeferredRuntimeReady =
        FMMDPmxFinalizeProgress::FinalizeGeneratedRigsNow(*Mesh, RuntimeWarnings);
    for (const FString& Warning : RuntimeWarnings)
    {
        AddInfo(FString::Printf(TEXT("Control Rig runtime finalizer: %s"), *Warning));
    }
    if (!TestTrue(
        TEXT("Generated Control Rigs pass deferred runtime finalization"),
        bDeferredRuntimeReady))
    {
        return false;
    }

    IAssetRegistry* AssetRegistry = IAssetRegistry::Get();
    if (!TestNotNull(TEXT("Asset Registry is available for Control Rig discovery validation"), AssetRegistry))
    {
        return false;
    }

    const FString BasePath = FPackageName::GetLongPackagePath(Mesh->GetOutermost()->GetName());
    const FString RigPath = BasePath / TEXT("Rig");
    bool bAllValid = true;
    TArray<FString> SavedRigPaths;

    for (const TCHAR* Prefix : {TEXT("CR_"), TEXT("CRMMD_")})
    {
        const FString RigName = FString(Prefix) + MeshName;
        const FString ObjectPath = RigPath / RigName + TEXT(".") + RigName;
        SavedRigPaths.Add(ObjectPath);
        UControlRigBlueprint* Rig = LoadObject<UControlRigBlueprint>(
            nullptr, *ObjectPath, nullptr, LOAD_NoWarn);
        if (!TestNotNull(*FString::Printf(TEXT("%s generated Control Rig exists"), Prefix), Rig))
        {
            bAllValid = false;
            continue;
        }

        bAllValid &= TestTrue(
            *FString::Printf(TEXT("%s final Blueprint compile is not dirty or failed"), Prefix),
            Rig->Status != BS_Dirty && Rig->Status != BS_Error);
        bAllValid &= TestTrue(
            *FString::Printf(TEXT("%s advertises controls to Sequencer"), Prefix),
            Rig->GetSupportsControls()); // UE59-READ-ONLY: verify persisted discovery flag.
        bAllValid &= TestTrue(
            *FString::Printf(TEXT("%s advertises animatable controls to Sequencer"), Prefix),
            Rig->GetExposesAnimatableControls()); // UE59-READ-ONLY: verify persisted discovery flag.
        bAllValid &= TestTrue(
            *FString::Printf(TEXT("%s advertises inversion for Layered Control Rig"), Prefix),
            Rig->GetSupportsInversion()); // UE59-READ-ONLY: verify persisted discovery flag.

        bAllValid &= TestNotNull(
            *FString::Printf(TEXT("%s has a generated class after import finalization"), Prefix),
            Rig->GeneratedClass.Get());
        if (UControlRigBlueprintGeneratedClass* GeneratedClass =
            Cast<UControlRigBlueprintGeneratedClass>(Rig->GeneratedClass.Get()))
        {
            bAllValid &= TestTrue(
                *FString::Printf(TEXT("%s generated class advertises controls"), Prefix),
                GeneratedClass->GetSupportsControls()); // UE59-READ-ONLY: verify persisted discovery flag.
            bAllValid &= TestTrue(
                *FString::Printf(TEXT("%s generated class advertises animatable controls"), Prefix),
                GeneratedClass->GetExposesAnimatableControls()); // UE59-READ-ONLY: verify persisted discovery flag.
            bAllValid &= TestTrue(
                *FString::Printf(TEXT("%s generated class advertises inversion"), Prefix),
                GeneratedClass->GetSupportsInversion()); // UE59-READ-ONLY: verify persisted discovery flag.
            bAllValid &= TestNotNull(
                *FString::Printf(TEXT("%s generated class CDO is initialized"), Prefix),
                GeneratedClass->GetDefaultObject());
        }
        else
        {
            AddError(FString::Printf(TEXT("%s generated class is not a Control Rig generated class"), Prefix));
            bAllValid = false;
        }

        bAllValid &= CheckControlDrivesBone(*this, *Rig);
        TStrongObjectPtr<UControlRig> RuntimeRig(NewObject<UControlRig>(GetTransientPackage(), Rig->GeneratedClass));
        if (!TestNotNull(
            *FString::Printf(TEXT("%s creates a fresh runtime Control Rig without opening the editor"), Prefix),
            RuntimeRig.Get()))
        {
            bAllValid = false;
        }
        else
        {
            RuntimeRig->Initialize(true);
            const int32 BlueprintControls =
                CountRigElements(Rig->GetHierarchy(), ERigElementType::Control);
            const int32 BlueprintBones =
                CountRigElements(Rig->GetHierarchy(), ERigElementType::Bone);
            const int32 RuntimeControls =
                CountRigElements(RuntimeRig->GetHierarchy(), ERigElementType::Control);
            const int32 RuntimeBones =
                CountRigElements(RuntimeRig->GetHierarchy(), ERigElementType::Bone);
            bAllValid &= TestEqual(
                *FString::Printf(TEXT("%s runtime control hierarchy matches Blueprint"), Prefix),
                RuntimeControls, BlueprintControls);
            bAllValid &= TestEqual(
                *FString::Printf(TEXT("%s runtime bone hierarchy matches Blueprint"), Prefix),
                RuntimeBones, BlueprintBones);

            const FName ForwardsSolveEvent = FRigUnit_BeginExecution::EventName.Resolve();
            const FName BackwardsSolveEvent = FRigUnit_InverseExecution::EventName.Resolve();
            bAllValid &= TestTrue(
                *FString::Printf(TEXT("%s fresh runtime supports Forwards Solve"), Prefix),
                RuntimeRig->SupportsEvent(ForwardsSolveEvent));
            bAllValid &= TestTrue(
                *FString::Printf(TEXT("%s fresh runtime supports Backwards Solve"), Prefix),
                RuntimeRig->SupportsEvent(BackwardsSolveEvent));
            bAllValid &= TestTrue(
                *FString::Printf(TEXT("%s fresh runtime initializes Forwards Solve VM"), Prefix),
                RuntimeRig->InitializeVMs(ForwardsSolveEvent));
            bAllValid &= TestTrue(
                *FString::Printf(TEXT("%s fresh runtime executes Forwards Solve"), Prefix),
                RuntimeRig->Execute(ForwardsSolveEvent));
        }

        UPackage* RigPackage = Rig->GetOutermost();
        bAllValid &= TestFalse(
            *FString::Printf(TEXT("%s package is clean after final compile save"), Prefix),
            RigPackage->IsDirty());
        const FString RigFilename = FPackageName::LongPackageNameToFilename(
            RigPackage->GetName(), FPackageName::GetAssetPackageExtension());
        bAllValid &= TestTrue(
            *FString::Printf(TEXT("%s compiled package exists on disk"), Prefix),
            IFileManager::Get().FileExists(*RigFilename));

        TArray<FString> RigFilesToScan;
        RigFilesToScan.Add(RigFilename);
        AssetRegistry->ScanFilesSynchronous(RigFilesToScan, true);
        const FAssetData DiskAssetData = AssetRegistry->GetAssetByObjectPath(
            FSoftObjectPath(ObjectPath), true, false);
        bAllValid &= TestTrue(
            *FString::Printf(TEXT("%s has cold-start Asset Registry data"), Prefix),
            DiskAssetData.IsValid());
        if (DiskAssetData.IsValid())
        {
            FControlRigClassFilter StandardSequencerFilter(
                true, true, false, Mesh->GetSkeleton());
            FControlRigClassFilter LayeredSequencerFilter(
                true, true, true, Mesh->GetSkeleton());
            bAllValid &= TestTrue(
                *FString::Printf(TEXT("%s is discoverable in Sequencer without loading the asset"), Prefix),
                StandardSequencerFilter.MatchesFilter(DiskAssetData));
            bAllValid &= TestTrue(
                *FString::Printf(TEXT("%s is discoverable as a Layered Control Rig without loading the asset"), Prefix),
                LayeredSequencerFilter.MatchesFilter(DiskAssetData));
        }
    }

    IFileManager::Get().Delete(*PmxFile, false, true);
    for (UObject* Asset : {static_cast<UObject*>(Mesh), static_cast<UObject*>(Mesh->GetSkeleton())})
    {
        FSavePackageArgs Args;
        Args.TopLevelFlags = RF_Public | RF_Standalone;
        const FString Filename = FPackageName::LongPackageNameToFilename(
            Asset->GetOutermost()->GetName(), FPackageName::GetAssetPackageExtension());
        bAllValid &= TestTrue(TEXT("Save fixture dependencies for a genuine cold load"),
            UPackage::SavePackage(Asset->GetOutermost(), Asset, *Filename, Args));
    }
    bAllValid &= FFileHelper::SaveStringArrayToFile(SavedRigPaths,
        *(FPaths::ProjectSavedDir() / TEXT("MMDControlRigColdLoad.txt")));
    return bAllValid;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMMDControlRigColdLoadTest,
    "MMD2Unreal.Editor.ControlRig.ColdLoad",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FMMDControlRigColdLoadTest::RunTest(const FString& Parameters)
{
    TArray<FString> Paths;
    FString Manifest = FPaths::ProjectSavedDir() / TEXT("MMDControlRigColdLoad.txt");
    FParse::Value(FCommandLine::Get(), TEXT("MMDControlRigManifest="), Manifest);
    if (!TestTrue(TEXT("Persistence run produced a cold-load manifest"), FFileHelper::LoadFileToStringArray(
        Paths, *Manifest))) return false;
    bool bValid = TestEqual(TEXT("Both generated rig variants persisted"), Paths.Num(), 2);
    for (const FString& Path : Paths)
    {
        // Run in a separate editor process; do not tick deferred repair, open an
        // asset editor or invoke any compilation between load and evaluation.
        UControlRigBlueprint* Blueprint = LoadObject<UControlRigBlueprint>(nullptr, *Path);
        if (TestNotNull(TEXT("Cold-loaded blueprint"), Blueprint) &&
            TestNotNull(TEXT("Cold-loaded generated class"), Blueprint->GeneratedClass.Get()))
            bValid &= CheckControlDrivesBone(*this, *Blueprint);
        else bValid = false;
    }
    return bValid;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMMDControlRigRepairShapesTest,
    "MMD2Unreal.Editor.ControlRig.RepairShapes",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FMMDControlRigRepairShapesTest::RunTest(const FString& Parameters)
{
    FString Manifest = FPaths::ProjectSavedDir() / TEXT("MMDControlRigColdLoad.txt");
    FParse::Value(FCommandLine::Get(), TEXT("MMDControlRigManifest="), Manifest);
    TArray<FString> Paths;
    if (!TestTrue(TEXT("Read existing rig manifest"),
        FFileHelper::LoadFileToStringArray(Paths, *Manifest))) return false;
    bool bValid = true;
    for (const FString& Path : Paths)
    {
        UControlRigBlueprint* Blueprint = LoadObject<UControlRigBlueprint>(nullptr, *Path);
        if (!TestNotNull(TEXT("Existing generated rig"), Blueprint)) return false;
        USkeletalMesh* Mesh = Cast<USkeletalMesh>(Blueprint->GetSourceHierarchyImport().LoadSynchronous());
        if (!TestNotNull(TEXT("Existing rig source mesh"), Mesh)) return false;
        TStrongObjectPtr<UControlRig> ExistingInstance(NewObject<UControlRig>(
            GetTransientPackage(), Blueprint->GeneratedClass));
        ExistingInstance->Initialize(true);
        TArray<FString> Warnings;
        bValid &= TestTrue(TEXT("Finalize existing rig without opening its editor"),
            FMMDPmxFinalizeProgress::FinalizeGeneratedRigsNow(*Mesh, Warnings));
        for (const FString& Warning : Warnings) AddInfo(Warning);
        bValid &= TestTrue(TEXT("Preexisting instance receives authored shape libraries"),
            ExistingInstance->GetShapeLibraries() == Blueprint->GetShapeLibraries());
        bValid &= CheckControlDrivesBone(*this, *Blueprint);
    }
    return bValid;
}

#endif
