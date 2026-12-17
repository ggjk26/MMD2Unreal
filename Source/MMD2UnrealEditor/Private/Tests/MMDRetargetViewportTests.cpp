#if WITH_DEV_AUTOMATION_TESTS
#include "Misc/AutomationTest.h"

#include "Animation/AnimSequence.h"
#include "Animation/AnimSingleNodeInstance.h"
#include "AnimNodes/AnimNode_RetargetPoseFromMesh.h"
#include "Components/SkeletalMeshComponent.h"
#include "Editor.h"
#include "EditorViewportClient.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/World.h"
#include "HAL/FileManager.h"
#include "ImageUtils.h"
#include "Misc/CommandLine.h"
#include "Misc/FileHelper.h"
#include "Misc/PackageName.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"
#include "Retargeter/IKRetargeter.h"
#include "Subsystems/AssetEditorSubsystem.h"
#include "UObject/StrongObjectPtr.h"
#include "UObject/UObjectIterator.h"
#include "UObject/UnrealType.h"

namespace
{
// Opens the real RTG editor and records its own preview viewport while its
// source anim instance plays. A numeric pass here is capture evidence only;
// the saved frames still require visual inspection.
class FMMDRecordRetargetViewport final : public IAutomationLatentCommand
{
public:
    explicit FMMDRecordRetargetViewport(FAutomationTestBase* InTest)
        : Test(InTest), Started(FPlatformTime::Seconds()) {}

    virtual bool Update() override
    {
        if (FPlatformTime::Seconds() - Started > 120.0)
        {
            Test->AddError(TEXT("RTG viewport recording timed out"));
            return Finish();
        }
        if (!Retargeter.IsValid())
        {
            if (FParse::Param(FCommandLine::Get(), TEXT("NullRHI")))
            {
                Test->AddError(TEXT("RTG viewport recording requires a rendering RHI"));
                return true;
            }
            FString MeshPath, AnimationPath;
            if (!FParse::Value(FCommandLine::Get(), TEXT("MMDRetargetMesh="), MeshPath) ||
                !FParse::Value(FCommandLine::Get(), TEXT("MMDRetargetAnimation="), AnimationPath))
            {
                Test->AddError(TEXT("Requires -MMDRetargetMesh and -MMDRetargetAnimation"));
                return true;
            }
            Mesh.Reset(LoadObject<USkeletalMesh>(nullptr, *MeshPath));
            Animation.Reset(LoadObject<UAnimSequence>(nullptr, *AnimationPath));
            if (!Test->TestNotNull(TEXT("Viewport PMX mesh"), Mesh.Get()) ||
                !Test->TestNotNull(TEXT("Viewport source animation"), Animation.Get())) return true;
            const FString Base = FPackageName::GetLongPackagePath(Mesh->GetOutermost()->GetName()) / TEXT("Rig");
            const FString Name = TEXT("RTG_") + Mesh->GetName();
            Retargeter.Reset(LoadObject<UIKRetargeter>(nullptr, *(Base / Name + TEXT(".") + Name)));
            if (!Test->TestNotNull(TEXT("Saved generated RTG"), Retargeter.Get())) return true;
            OutputDirectory = FPaths::ProjectSavedDir() / TEXT("RetargetViewport") / Mesh->GetName();
            FParse::Value(FCommandLine::Get(), TEXT("MMDRetargetCaptureDir="), OutputDirectory);
            IFileManager::Get().MakeDirectory(*OutputDirectory, true);
            Retargeter->bDebugDraw = false;
            Retargeter->bShowSourceSkeleton = false;
            Retargeter->bShowTargetSkeleton = false;
            if (!Test->TestTrue(TEXT("Open the actual RTG asset editor"),
                    GEditor->GetEditorSubsystem<UAssetEditorSubsystem>()->OpenEditorForAsset(Retargeter.Get())))
                return true;
            return false;
        }

        if (!Target.IsValid())
        {
            for (TObjectIterator<USkeletalMeshComponent> It; It; ++It)
            {
                if (It->GetSkeletalMeshAsset() != Mesh.Get() || !It->GetWorld() ||
                    It->GetWorld()->WorldType != EWorldType::EditorPreview) continue;
                UAnimInstance* Instance = It->GetAnimInstance();
                if (!Instance) continue;
                const FStructProperty* Property = FindFProperty<FStructProperty>(Instance->GetClass(), TEXT("RetargetNode"));
                if (!Property || Property->Struct != FAnimNode_RetargetPoseFromMesh::StaticStruct()) continue;
                const FAnimNode_RetargetPoseFromMesh* Node =
                    Property->ContainerPtrToValuePtr<FAnimNode_RetargetPoseFromMesh>(Instance);
                if (Node->IKRetargeterAsset != Retargeter.Get() || !Node->SourceMeshComponent.IsValid()) continue;
                Target = *It;
                Source = Node->SourceMeshComponent;
                break;
            }
            if (!Target.IsValid()) return false;
            SourcePlayer = Cast<UAnimSingleNodeInstance>(Source->GetAnimInstance());
            if (!Test->TestNotNull(TEXT("RTG source preview player"), SourcePlayer.Get()) ||
                !Test->TestNotNull(TEXT("RTG target Post ABP is active"), Target->GetPostProcessInstance())) return Finish();
            Test->TestFalse(TEXT("RTG target Post ABP remains enabled"), Target->GetDisablePostProcessBlueprint());
            Source->SetUpdateAnimationInEditor(true);
            Target->SetUpdateAnimationInEditor(true);
            SourcePlayer->SetAnimationAsset(Animation.Get(), true, 0.5f);
            SourcePlayer->SetPlaying(true);
            InitialPose = Target->GetComponentSpaceTransforms();
            Test->AddInfo(FString::Printf(TEXT("Actual RTG playback: RTG=%s animation=%s post=%s"),
                *Retargeter->GetPathName(), *Animation->GetPathName(), *Target->GetPostProcessInstance()->GetClass()->GetPathName()));
            return false;
        }

        if (!ViewportClient)
        {
            for (FEditorViewportClient* Candidate : GEditor->GetAllViewportClients())
            {
                if (Candidate && Candidate->Viewport && Candidate->GetWorld() == Target->GetWorld())
                {
                    ViewportClient = Candidate;
                    const FBox Bounds = Source->Bounds.GetBox() + Target->Bounds.GetBox();
                    const FVector Center = Bounds.GetCenter();
                    const float Distance = FMath::Max(350.0, Bounds.GetExtent().Size() * 2.7);
                    const FVector Camera = Center + FVector(-0.35, -1.0, 0.22).GetSafeNormal() * Distance;
                    ViewportClient->SetViewLocation(Camera);
                    ViewportClient->SetViewRotation((Center - Camera).Rotation());
                    ViewportClient->SetRealtime(true);
                    break;
                }
            }
            return false;
        }

        const float CurrentTime = SourcePlayer->GetCurrentTime();
        bTimeAdvanced |= FMath::Abs(CurrentTime - PreviousTime) > 0.001f;
        PreviousTime = CurrentTime;
        const TArray<FTransform>& Pose = Target->GetComponentSpaceTransforms();
        for (int32 Bone = 0; Bone < FMath::Min(Pose.Num(), InitialPose.Num()); ++Bone)
        {
            bTargetMoved |= !Pose[Bone].Equals(InitialPose[Bone], 0.01);
            if (Pose[Bone].ContainsNaN())
            {
                Test->AddError(TEXT("Actual RTG viewport produced a non-finite bone transform"));
                return Finish();
            }
        }
        if (++FramesSinceCapture < 25 || !bTimeAdvanced) return false;
        const FIntPoint Size = ViewportClient->Viewport->GetSizeXY();
        if (Size.X < 100 || Size.Y < 100) return false;
        TArray<FColor> Pixels;
        if (!Test->TestTrue(TEXT("Read the actual RTG preview viewport"),
                ViewportClient->Viewport->ReadPixels(Pixels))) return Finish();
        for (FColor& Pixel : Pixels) Pixel.A = 255;
        TArray64<uint8> Png;
        FImageUtils::PNGCompressImageArray(Size.X, Size.Y, Pixels, Png);
        const FString Filename = OutputDirectory / FString::Printf(TEXT("rtg_%02d.png"), CaptureCount);
        Test->TestTrue(TEXT("Save RTG playback frame"), FFileHelper::SaveArrayToFile(Png, *Filename));
        Test->AddInfo(FString::Printf(TEXT("RTG viewport frame=%d source_time=%.4f seconds image=%s"),
            CaptureCount, CurrentTime, *Filename));
        FramesSinceCapture = 0;
        if (++CaptureCount < 6) return false;
        Test->TestTrue(TEXT("Actual RTG preview source time advanced"), bTimeAdvanced);
        Test->TestTrue(TEXT("Actual RTG preview target animated"), bTargetMoved);
        return Finish();
    }

private:
    bool Finish()
    {
        if (SourcePlayer.IsValid()) SourcePlayer->SetPlaying(false);
        if (Retargeter.IsValid())
            GEditor->GetEditorSubsystem<UAssetEditorSubsystem>()->CloseAllEditorsForAsset(Retargeter.Get());
        return true;
    }
    FAutomationTestBase* Test;
    double Started;
    TStrongObjectPtr<USkeletalMesh> Mesh;
    TStrongObjectPtr<UAnimSequence> Animation;
    TStrongObjectPtr<UIKRetargeter> Retargeter;
    TWeakObjectPtr<USkeletalMeshComponent> Source, Target;
    TWeakObjectPtr<UAnimSingleNodeInstance> SourcePlayer;
    FEditorViewportClient* ViewportClient = nullptr;
    FString OutputDirectory;
    TArray<FTransform> InitialPose;
    int32 CaptureCount = 0, FramesSinceCapture = 0;
    float PreviousTime = 0.0f;
    bool bTimeAdvanced = false, bTargetMoved = false;
};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMMDRetargetViewportTest, "MMD2Unreal.V2.RetargetViewport",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FMMDRetargetViewportTest::RunTest(const FString&)
{
    ADD_LATENT_AUTOMATION_COMMAND(FMMDRecordRetargetViewport(this));
    return true;
}
#endif
