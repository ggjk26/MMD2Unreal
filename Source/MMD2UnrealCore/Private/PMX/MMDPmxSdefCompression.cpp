#include "PMX/MMDPmxSdefBake.h"

namespace
{
void MeasureResidual(TConstArrayView<double> Residual, double& Position, double& Normal)
{
    Position = Normal = 0.0;
    for (int32 Index = 0; Index < Residual.Num(); Index += 6)
    {
        Position = FMath::Max(Position, FMath::Sqrt(
            FMath::Square(Residual[Index]) + FMath::Square(Residual[Index + 1]) + FMath::Square(Residual[Index + 2])));
        Normal = FMath::Max(Normal, FMath::Sqrt(
            FMath::Square(Residual[Index + 3]) + FMath::Square(Residual[Index + 4]) + FMath::Square(Residual[Index + 5])));
    }
}
}

bool MMD::CompressSdefCorrectiveSamples(FMMDPmxSdefBakeResult& Bake,
    double PositionTolerance, double NormalTolerance)
{
    if (!Bake.bSuccess || !FMath::IsFinite(PositionTolerance) || PositionTolerance <= 0.0 ||
        !FMath::IsFinite(NormalTolerance) || NormalTolerance <= 0.0)
        return false;
    if (Bake.bCompressed) return true;

    TMap<FIntPoint, TArray<int32>> Groups;
    TArray<FIntPoint> Pairs;
    for (int32 Index = 0; Index < Bake.Samples.Num(); ++Index)
    {
        const auto& Sample = Bake.Samples[Index];
        if (!Groups.Contains(Sample.Bones)) Pairs.Add(Sample.Bones);
        Groups.FindOrAdd(Sample.Bones).Add(Index);
        TSet<int32> Seen;
        for (const auto& Delta : Sample.Deltas)
        {
            if (Delta.VertexIndex < 0 || Seen.Contains(Delta.VertexIndex) ||
                Delta.Position.ContainsNaN() || Delta.Normal.ContainsNaN()) return false;
            Seen.Add(Delta.VertexIndex);
        }
    }

    TArray<FMMDPmxSdefCorrectiveSample> Bases;
    TArray<TArray<float>> Coefficients;
    Coefficients.SetNum(Bake.Samples.Num());
    double MaxPositionError = 0.0, MaxNormalError = 0.0;
    for (const FIntPoint& Pair : Pairs)
    {
        const auto& SampleIndices = Groups.FindChecked(Pair);
        TSet<int32> VertexSet;
        for (const int32 SampleIndex : SampleIndices)
            for (const auto& Delta : Bake.Samples[SampleIndex].Deltas)
                VertexSet.Add(Delta.VertexIndex);
        TArray<int32> Vertices = VertexSet.Array();
        Vertices.Sort();
        if (Vertices.Num() > MAX_int32 / 6) return false;
        TMap<int32, int32> VertexSlots;
        for (int32 Index = 0; Index < Vertices.Num(); ++Index) VertexSlots.Add(Vertices[Index], Index * 6);

        auto ReadSample = [&](int32 SampleIndex, TArray<double>& Out)
        {
            Out.Init(0.0, Vertices.Num() * 6);
            for (const auto& Delta : Bake.Samples[SampleIndex].Deltas)
            {
                const int32 Slot = VertexSlots.FindChecked(Delta.VertexIndex);
                Out[Slot] = Delta.Position.X; Out[Slot + 1] = Delta.Position.Y; Out[Slot + 2] = Delta.Position.Z;
                Out[Slot + 3] = Delta.Normal.X; Out[Slot + 4] = Delta.Normal.Y; Out[Slot + 5] = Delta.Normal.Z;
            }
        };

        TArray<TArray<double>> DenseBases;
        TArray<double> Norms;
        bool bLosslessFallback = false;
        for (const int32 SampleIndex : SampleIndices)
        {
            TArray<double> Residual;
            ReadSample(SampleIndex, Residual);
            TArray<double> Weights;
            Weights.Init(0.0, DenseBases.Num());
            // Reorthogonalize to keep ill-conditioned pose columns stable.
            for (int32 Pass = 0; Pass < 2; ++Pass)
            for (int32 BasisIndex = 0; BasisIndex < DenseBases.Num(); ++BasisIndex)
            {
                const auto& Basis = DenseBases[BasisIndex];
                double Dot = 0.0;
                for (int32 Index = 0; Index < Residual.Num(); ++Index) Dot += Residual[Index] * Basis[Index];
                const double Weight = Dot / Norms[BasisIndex];
                Weights[BasisIndex] += Weight;
                for (int32 Index = 0; Index < Residual.Num(); ++Index) Residual[Index] -= Weight * Basis[Index];
            }
            double PositionError, NormalError;
            MeasureResidual(Residual, PositionError, NormalError);
            if (PositionError > PositionTolerance * 0.5 || NormalError > NormalTolerance * 0.5)
            {
                // Bound compression work for a pair with little redundancy.
                if (DenseBases.Num() >= 64) { bLosslessFallback = true; break; }
                double Scale = 0.0;
                for (const double Value : Residual) Scale = FMath::Max(Scale, FMath::Abs(Value));
                if (!FMath::IsFinite(Scale) || Scale <= 0.0) return false;
                TArray<double>& Basis = DenseBases.AddDefaulted_GetRef();
                Basis.SetNumUninitialized(Residual.Num());
                double Norm = 0.0;
                for (int32 Index = 0; Index < Residual.Num(); ++Index)
                {
                    // Use precisely the float values that the Morph will store.
                    Basis[Index] = static_cast<float>(Residual[Index] / Scale);
                    Norm += Basis[Index] * Basis[Index];
                }
                Norms.Add(Norm);
                Weights.Add(Scale);
            }
            auto& StoredWeights = Coefficients[SampleIndex];
            for (const double Weight : Weights)
            {
                const float Stored = static_cast<float>(Weight);
                if (!FMath::IsFinite(Stored)) { bLosslessFallback = true; break; }
                StoredWeights.Add(Stored);
            }
            if (bLosslessFallback) break;
        }

        double PairPositionError = 0.0, PairNormalError = 0.0;
        if (!bLosslessFallback)
        {
            // Native rendering rejects weights above its maximum blend weight.
            // Normalize every column so all anchors (and their convex pose
            // interpolation) stay within [-1, 1], without changing the deltas.
            for (const int32 SampleIndex : SampleIndices)
                Coefficients[SampleIndex].SetNumZeroed(DenseBases.Num());
            for (int32 BasisIndex = 0; BasisIndex < DenseBases.Num(); ++BasisIndex)
            {
                double Scale = 0.0;
                for (const int32 SampleIndex : SampleIndices)
                    Scale = FMath::Max(Scale, FMath::Abs(static_cast<double>(Coefficients[SampleIndex][BasisIndex])));
                if (Scale <= 0.0) { bLosslessFallback = true; break; }
                for (double& Value : DenseBases[BasisIndex])
                {
                    Value = static_cast<float>(Value * Scale);
                    if (!FMath::IsFinite(Value)) bLosslessFallback = true;
                }
                for (const int32 SampleIndex : SampleIndices)
                    Coefficients[SampleIndex][BasisIndex] = static_cast<float>(Coefficients[SampleIndex][BasisIndex] / Scale);
            }
        }
        if (!bLosslessFallback)
        {
            // Verify all anchors after both basis and coefficients are quantized.
            for (const int32 SampleIndex : SampleIndices)
            {
                auto& Weights = Coefficients[SampleIndex];
                TArray<double> Residual;
                ReadSample(SampleIndex, Residual);
                for (int32 BasisIndex = 0; BasisIndex < DenseBases.Num(); ++BasisIndex)
                    for (int32 Index = 0; Index < Residual.Num(); ++Index)
                        Residual[Index] -= Weights[BasisIndex] * DenseBases[BasisIndex][Index];
                double PositionError, NormalError;
                MeasureResidual(Residual, PositionError, NormalError);
                PairPositionError = FMath::Max(PairPositionError, PositionError);
                PairNormalError = FMath::Max(PairNormalError, NormalError);
            }
            bLosslessFallback = PairPositionError > PositionTolerance || PairNormalError > NormalTolerance;
        }
        if (bLosslessFallback)
        {
            TArray<int32> Nonempty;
            for (const int32 SampleIndex : SampleIndices)
                if (!Bake.Samples[SampleIndex].Deltas.IsEmpty()) Nonempty.Add(SampleIndex);
            for (const int32 SampleIndex : SampleIndices)
            {
                auto& Weights = Coefficients[SampleIndex];
                Weights.Init(0.0f, Nonempty.Num());
                const int32 BasisIndex = Nonempty.Find(SampleIndex);
                if (BasisIndex != INDEX_NONE) Weights[BasisIndex] = 1.0f;
            }
            for (const int32 SampleIndex : Nonempty)
            {
                auto& Basis = Bases.AddDefaulted_GetRef();
                Basis.Bones = Pair;
                Basis.Deltas = Bake.Samples[SampleIndex].Deltas;
            }
            continue;
        }
        MaxPositionError = FMath::Max(MaxPositionError, PairPositionError);
        MaxNormalError = FMath::Max(MaxNormalError, PairNormalError);
        for (const auto& Dense : DenseBases)
        {
            auto& Basis = Bases.AddDefaulted_GetRef();
            Basis.Bones = Pair;
            for (int32 Index = 0; Index < Vertices.Num(); ++Index)
            {
                const int32 Slot = Index * 6;
                FMMDPmxSdefCorrectiveDelta Delta;
                Delta.VertexIndex = Vertices[Index];
                Delta.Position = FVector3f(FVector(Dense[Slot], Dense[Slot + 1], Dense[Slot + 2]));
                Delta.Normal = FVector3f(FVector(Dense[Slot + 3], Dense[Slot + 4], Dense[Slot + 5]));
                if (!Delta.Position.IsZero() || !Delta.Normal.IsZero()) Basis.Deltas.Add(Delta);
            }
        }
    }
    // Commit only after every pair has a valid compressed or lossless basis.
    Bake.BasisMorphs = MoveTemp(Bases);
    for (int32 Index = 0; Index < Bake.Samples.Num(); ++Index)
    {
        Bake.Samples[Index].BasisWeights = MoveTemp(Coefficients[Index]);
        Bake.Samples[Index].Deltas.Empty();
    }
    Bake.MaxCompressionPositionError = MaxPositionError;
    Bake.MaxCompressionNormalError = MaxNormalError;
    Bake.bCompressed = true;
    return true;
}
