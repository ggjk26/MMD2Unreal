#if WITH_DEV_AUTOMATION_TESTS
#include "Misc/AutomationTest.h"
#include "Semantic/MMDBoneSemanticRegistry.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMMDFingerSemanticTest, "MMD2Unreal.Retarget.FingerSemantics",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FMMDFingerSemanticTest::RunTest(const FString&)
{
    for (const TCHAR* Side : {TEXT("左"), TEXT("右")})
    {
        for (const TCHAR* Finger : {TEXT("親指"), TEXT("人指"), TEXT("中指"), TEXT("薬指"), TEXT("小指")})
        {
            const bool bThumb = FString(Finger) == TEXT("親指");
            const FString Prefix = FString(Side) + Finger;
            const auto Tip = MMD::FMMDBoneSemanticRegistry::ResolveJapaneseName(Prefix + TEXT("先"));
            TestTrue(TEXT("Fingertip marker is an auxiliary bone"), Tip.Semantic.Role == EMMDBoneRole::Helper);
            for (int32 Segment = 0; Segment <= 3; ++Segment)
            {
                const auto Bone = MMD::FMMDBoneSemanticRegistry::ResolveJapaneseName(Prefix + FString::FromInt(Segment));
                TestEqual(TEXT("Only anatomical finger joints enter retarget chains"),
                    Bone.Semantic.Role == EMMDBoneRole::Deform, bThumb ? Segment <= 2 : Segment >= 1);
            }
        }
    }
    TestTrue(TEXT("Full-width non-thumb zero is auxiliary"),
        MMD::FMMDBoneSemanticRegistry::ResolveJapaneseName(TEXT("左人指０")).Semantic.Role == EMMDBoneRole::Helper);
    TestTrue(TEXT("Full-width thumb zero is a joint"),
        MMD::FMMDBoneSemanticRegistry::ResolveJapaneseName(TEXT("左親指０")).Semantic.Role == EMMDBoneRole::Deform);
    return !HasAnyErrors();
}
#endif
