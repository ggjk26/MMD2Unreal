#include "PMX/MMDPmxExpressionData.h"

void UMMDPmxExpressionData::ResolveWeights(TConstArrayView<float> Inputs, TArray<float>& Outputs) const
{
    Outputs.Init(0.0f, Expressions.Num());
    TSet<int32> Active;
    TFunction<void(int32, float)> Visit = [&](int32 Index, float Weight)
    {
        if (!Expressions.IsValidIndex(Index) || Active.Contains(Index) ||
            !FMath::IsFinite(Weight) || FMath::IsNearlyZero(Weight)) return;
        Active.Add(Index);
        Outputs[Index] += Weight;
        for (const FMMDExpressionReference& Ref : Expressions[Index].References)
            Visit(Ref.Index, Weight * Ref.Weight);
        Active.Remove(Index);
    };
    for (int32 Index = 0; Index < FMath::Min(Inputs.Num(), Expressions.Num()); ++Index)
        Visit(Index, Inputs[Index]);
}
