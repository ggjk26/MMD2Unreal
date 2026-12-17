#if WITH_DEV_AUTOMATION_TESTS
#include "Misc/AutomationTest.h"
#include "PMX/MMDPmxExpressionData.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMMDV2ExpressionTest, "MMD2Unreal.V2.ExpressionWeights",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FMMDV2ExpressionTest::RunTest(const FString&)
{
    UMMDPmxExpressionData* Data = NewObject<UMMDPmxExpressionData>();
    Data->Expressions.SetNum(4);
    FMMDExpressionReference Ref;
    Ref.Index = 1; Ref.Weight = 0.5;
    Data->Expressions[0].References.Add(Ref);
    Ref.Index = 2; Ref.Weight = -0.25;
    Data->Expressions[1].References.Add(Ref);
    TArray<float> Input{1, 0.2f, 0.3f, 0}, Output;
    Data->ResolveWeights(Input, Output);
    TestTrue(TEXT("Direct and group weights sum"), FMath::IsNearlyEqual(Output[1], 0.7f));
    TestTrue(TEXT("Nested signed group contribution"), FMath::IsNearlyEqual(Output[2], 0.125f, 1.e-6f));
    Ref.Index = 0; Ref.Weight = 1;
    Data->Expressions[2].References.Add(Ref);
    Data->ResolveWeights(Input, Output);
    TestTrue(TEXT("Cyclic input terminates with finite result"), FMath::IsFinite(Output[0]));
    TestEqual(TEXT("Unused expressions remain zero"), Output[3], 0.0f);
    return true;
}
#endif