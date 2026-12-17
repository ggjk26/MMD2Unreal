#include "Animation/MMDArmAntiClippingAnimNode.h"

#include "Animation/AnimInstanceProxy.h"
#include "AnimationRuntime.h"
#include "Math/RotationMatrix.h"
#if WITH_DEV_AUTOMATION_TESTS
#include "Misc/AutomationTest.h"
#endif

namespace
{
constexpr float MMD_EPS = 1.0e-4f;
constexpr float DebugLifeTime = 0.0f;
constexpr float DebugThickness = 0.25f;
constexpr float DebugSecondaryThickness = 0.12f;
constexpr int32 DebugSphereSegments = 24;
constexpr float CrossArmUpperResponse = 0.45f;
constexpr float CrossArmForeResponse = 0.35f;
constexpr float CrossArmHandSegmentResponse = 0.25f;
constexpr float CrossArmHandHandResponse = 0.15f;
constexpr float CrossArmMaxPairCorrectionCm = 4.0f;
constexpr float CrossArmMaxHandPairCorrectionCm = 2.0f;
constexpr float CrossArmMaxEndpointCorrectionCm = 2.5f;
constexpr float CrossArmAuthoredOrderFadeCm = 8.0f;

struct FArmSolveState
{
    FVector P0 = FVector::ZeroVector;
    FVector P1 = FVector::ZeroVector;
    FVector P2 = FVector::ZeroVector;
    FVector OriginalP1 = FVector::ZeroVector;
    FVector OriginalP2 = FVector::ZeroVector;
    float UpperLength = 0.0f;
    float LowerLength = 0.0f;
    float UpperRadius = 0.0f;
    float ForeRadius = 0.0f;
    float HandRadius = 0.0f;
    bool bValid = false;
};

struct FClosestSegmentsResult
{
    FVector A = FVector::ZeroVector;
    FVector B = FVector::ZeroVector;
    float TA = 0.0f;
    float TB = 0.0f;
};

struct FBoxSurfaceResult
{
    float SignedDistance = TNumericLimits<float>::Max();
    FVector Normal = FVector::XAxisVector;
};

FVector SafeNormal(const FVector& Value, const FVector& Fallback = FVector::XAxisVector)
{
    return Value.GetSafeNormal(
        MMD_EPS,
        Fallback.GetSafeNormal(MMD_EPS, FVector::XAxisVector));
}

FVector SafeDirection(const FVector& From, const FVector& To, const FVector& Fallback)
{
    return SafeNormal(To - From, Fallback);
}

FVector ClosestPointOnSegment(
    const FVector& Point,
    const FVector& A,
    const FVector& B,
    float& OutT)
{
    const FVector AB = B - A;
    const float Denom = AB.SizeSquared();
    if (Denom <= MMD_EPS * MMD_EPS)
    {
        OutT = 0.0f;
        return A;
    }
    OutT = FMath::Clamp(
        FVector::DotProduct(Point - A, AB) / Denom,
        0.0f,
        1.0f);
    return A + AB * OutT;
}

FClosestSegmentsResult ClosestPointsOnSegments(
    const FVector& P1,
    const FVector& Q1,
    const FVector& P2,
    const FVector& Q2)
{
    FClosestSegmentsResult Result;
    const FVector D1 = Q1 - P1;
    const FVector D2 = Q2 - P2;
    const FVector R = P1 - P2;
    const float A = FVector::DotProduct(D1, D1);
    const float E = FVector::DotProduct(D2, D2);
    const float F = FVector::DotProduct(D2, R);

    float S = 0.0f;
    float T = 0.0f;
    if (A <= MMD_EPS && E <= MMD_EPS)
    {
        Result.A = P1;
        Result.B = P2;
        return Result;
    }
    if (A <= MMD_EPS)
    {
        T = FMath::Clamp(F / E, 0.0f, 1.0f);
    }
    else
    {
        const float C = FVector::DotProduct(D1, R);
        if (E <= MMD_EPS)
        {
            S = FMath::Clamp(-C / A, 0.0f, 1.0f);
        }
        else
        {
            const float B = FVector::DotProduct(D1, D2);
            const float Denom = A * E - B * B;
            if (FMath::Abs(Denom) > MMD_EPS)
            {
                S = FMath::Clamp((B * F - C * E) / Denom, 0.0f, 1.0f);
            }
            T = (B * S + F) / E;
            if (T < 0.0f)
            {
                T = 0.0f;
                S = FMath::Clamp(-C / A, 0.0f, 1.0f);
            }
            else if (T > 1.0f)
            {
                T = 1.0f;
                S = FMath::Clamp((B - C) / A, 0.0f, 1.0f);
            }
        }
    }

    Result.TA = S;
    Result.TB = T;
    Result.A = P1 + D1 * S;
    Result.B = P2 + D2 * T;
    return Result;
}

FBoxSurfaceResult SignedPointToBoxSurface(
    const FVector& Point,
    const FTransform& BoxTM,
    const FVector& HalfExtent)
{
    FBoxSurfaceResult Result;
    const FVector Local = BoxTM.InverseTransformPositionNoScale(Point);
    const FVector AbsLocal = Local.GetAbs();
    const FVector Outside(
        FMath::Max(AbsLocal.X - HalfExtent.X, 0.0f),
        FMath::Max(AbsLocal.Y - HalfExtent.Y, 0.0f),
        FMath::Max(AbsLocal.Z - HalfExtent.Z, 0.0f));

    if (Outside.SizeSquared() > MMD_EPS * MMD_EPS)
    {
        const FVector Clamped(
            FMath::Clamp(Local.X, -HalfExtent.X, HalfExtent.X),
            FMath::Clamp(Local.Y, -HalfExtent.Y, HalfExtent.Y),
            FMath::Clamp(Local.Z, -HalfExtent.Z, HalfExtent.Z));
        const FVector Closest = BoxTM.TransformPositionNoScale(Clamped);
        const FVector Delta = Point - Closest;
        Result.SignedDistance = Delta.Size();
        Result.Normal = SafeNormal(Delta, BoxTM.GetUnitAxis(EAxis::X));
        return Result;
    }

    const FVector FaceDepth = HalfExtent - AbsLocal;
    int32 Axis = 0;
    float MinDepth = FaceDepth.X;
    if (FaceDepth.Y < MinDepth)
    {
        Axis = 1;
        MinDepth = FaceDepth.Y;
    }
    if (FaceDepth.Z < MinDepth)
    {
        Axis = 2;
        MinDepth = FaceDepth.Z;
    }

    FVector LocalNormal = FVector::ZeroVector;
    if (Axis == 0)
    {
        LocalNormal.X = Local.X >= 0.0f ? 1.0f : -1.0f;
    }
    else if (Axis == 1)
    {
        LocalNormal.Y = Local.Y >= 0.0f ? 1.0f : -1.0f;
    }
    else
    {
        LocalNormal.Z = Local.Z >= 0.0f ? 1.0f : -1.0f;
    }

    Result.SignedDistance = -FMath::Max(MinDepth, 0.0f);
    Result.Normal = SafeNormal(
        BoxTM.TransformVectorNoScale(LocalNormal),
        BoxTM.GetUnitAxis(EAxis::X));
    return Result;
}

float SoftCorrectionAmount(
    float SurfaceSeparation,
    float ContactMargin,
    float SoftZone)
{
    const float HardCorrection =
        FMath::Max(ContactMargin - SurfaceSeparation, 0.0f);
    if (SoftZone <= MMD_EPS ||
        SurfaceSeparation >= ContactMargin + SoftZone)
    {
        return HardCorrection;
    }

    const float Alpha = FMath::Clamp(
        1.0f - (SurfaceSeparation - ContactMargin) / SoftZone,
        0.0f,
        1.0f);
    const float Smooth = Alpha * Alpha * (3.0f - 2.0f * Alpha);
    return HardCorrection + SoftZone * 0.20f * Smooth;
}

float SoftCrossCorrectionAmount(
    float SurfaceSeparation,
    float ContactMargin,
    float SoftZone,
    float ResponseScale,
    float MaxPairCorrectionCm)
{
    const float RawAmount = SoftCorrectionAmount(
        SurfaceSeparation,
        ContactMargin,
        SoftZone);
    return FMath::Min(
        RawAmount * FMath::Clamp(ResponseScale, 0.0f, 1.0f),
        FMath::Max(MaxPairCorrectionCm, 0.0f));
}

float SmoothPositiveOrderWeight(float OrderCm)
{
    const float Alpha = FMath::Clamp(
        OrderCm / CrossArmAuthoredOrderFadeCm,
        0.0f,
        1.0f);
    return Alpha * Alpha * (3.0f - 2.0f * Alpha);
}

FVector SoftCrossSeparationDirection(const FVector& Delta, float SoftZone)
{
    // A unit normal flips at coincidence. This continuous, bounded direction
    // instead fades to zero there, without history-dependent temporal filters.
    const float Width = FMath::Max(SoftZone, 0.1f);
    return Delta / FMath::Sqrt(Delta.SizeSquared() + Width * Width);
}

float ComputeAuthoredCrossWeight(
    const FArmSolveState& Left,
    const FArmSolveState& Right,
    const FVector& StableAxis)
{
    const float HandOrder = FVector::DotProduct(
        Left.OriginalP2 - Right.OriginalP2,
        StableAxis);
    const float ElbowOrder = FVector::DotProduct(
        Left.OriginalP1 - Right.OriginalP1,
        StableAxis);
    return FMath::Min(
        SmoothPositiveOrderWeight(HandOrder),
        SmoothPositiveOrderWeight(ElbowOrder));
}

void ComputeCrossArmMoveShares(
    float Priority,
    float& OutLeftMoveShare,
    float& OutRightMoveShare)
{
    const float ClampedPriority = FMath::Clamp(Priority, -1.0f, 1.0f);
    OutLeftMoveShare = 0.5f * (1.0f + ClampedPriority);
    OutRightMoveShare = 1.0f - OutLeftMoveShare;
}

void ClampCorrection(FArmSolveState& Arm, float MaxDistance)
{
    if (!Arm.bValid)
    {
        return;
    }
    Arm.P1 = Arm.OriginalP1 +
        (Arm.P1 - Arm.OriginalP1).GetClampedToMaxSize(MaxDistance);
    Arm.P2 = Arm.OriginalP2 +
        (Arm.P2 - Arm.OriginalP2).GetClampedToMaxSize(MaxDistance);
}

void ProjectArmToFk(
    FArmSolveState& Arm,
    float MaxElbowBendDegrees)
{
    if (!Arm.bValid)
    {
        return;
    }

    const float UpperLength = FMath::Max(Arm.UpperLength, MMD_EPS);
    const float LowerLength = FMath::Max(Arm.LowerLength, MMD_EPS);
    const FVector OriginalWristDir = Arm.OriginalP2 - Arm.P0;
    FVector ToWrist = Arm.P2 - Arm.P0;
    FVector Direction = SafeNormal(ToWrist, OriginalWristDir);

    const float MaxBend = FMath::Clamp(MaxElbowBendDegrees, 0.0f, 175.0f);
    const float MinInternalAngle = PI - FMath::DegreesToRadians(MaxBend);
    const float MinReachSquared =
        UpperLength * UpperLength + LowerLength * LowerLength -
        2.0f * UpperLength * LowerLength * FMath::Cos(MinInternalAngle);
    const float MinReach = FMath::Sqrt(FMath::Max(MinReachSquared, 0.0f));
    const float MaxReach = FMath::Max(
        UpperLength + LowerLength - MMD_EPS,
        MinReach + MMD_EPS);
    const float Distance = FMath::Clamp(ToWrist.Size(), MinReach, MaxReach);

    FVector BendHint = Arm.P1 - Arm.P0;
    BendHint -= Direction * FVector::DotProduct(BendHint, Direction);
    if (BendHint.SizeSquared() <= MMD_EPS * MMD_EPS)
    {
        BendHint = Arm.OriginalP1 - Arm.P0;
        BendHint -= Direction * FVector::DotProduct(BendHint, Direction);
    }
    if (BendHint.SizeSquared() <= MMD_EPS * MMD_EPS)
    {
        FVector OtherAxis;
        Direction.FindBestAxisVectors(BendHint, OtherAxis);
    }
    BendHint = SafeNormal(BendHint, FVector::UpVector);

    const float Along = FMath::Clamp(
        (UpperLength * UpperLength + Distance * Distance -
            LowerLength * LowerLength) /
            FMath::Max(2.0f * Distance, MMD_EPS),
        0.0f,
        UpperLength);
    const float Height = FMath::Sqrt(FMath::Max(
        UpperLength * UpperLength - Along * Along,
        0.0f));

    Arm.P1 = Arm.P0 + Direction * Along + BendHint * Height;
    Arm.P2 = Arm.P0 + Direction * Distance;
}

void ApplySegmentCorrection(
    FArmSolveState& Arm,
    bool bUpper,
    float SegmentT,
    const FVector& Correction,
    float UpperStartRatio = 0.0f)
{
    if (bUpper)
    {
        const float FullSegmentT = FMath::Lerp(
            FMath::Clamp(UpperStartRatio, 0.0f, 0.8f),
            1.0f,
            FMath::Clamp(SegmentT, 0.0f, 1.0f));
        const float EndWeight = FMath::Lerp(0.15f, 1.0f, FullSegmentT);
        Arm.P1 += Correction * EndWeight;
    }
    else
    {
        Arm.P1 += Correction * (1.0f - SegmentT) * 0.45f;
        Arm.P2 += Correction * SegmentT;
    }
}

void ApplySegmentVsSphere(
    FArmSolveState& Arm,
    bool bUpper,
    const FVector& A,
    const FVector& B,
    float ArmRadius,
    const FVector& SphereCenter,
    float SphereRadius,
    float ContactMargin,
    float SoftZone,
    float UpperStartRatio = 0.0f)
{
    float T = 0.0f;
    const FVector Closest = ClosestPointOnSegment(SphereCenter, A, B, T);
    const FVector Delta = Closest - SphereCenter;
    const float Distance = Delta.Size();
    const float SurfaceSeparation = Distance - ArmRadius - SphereRadius;
    const float Amount = SoftCorrectionAmount(
        SurfaceSeparation,
        ContactMargin,
        SoftZone);
    if (Amount <= 0.0f)
    {
        return;
    }

    const FVector Fallback = (A + B) * 0.5f - SphereCenter;
    const FVector Normal = Distance > MMD_EPS
        ? Delta / Distance
        : SafeNormal(Fallback);
    ApplySegmentCorrection(
        Arm,
        bUpper,
        T,
        Normal * Amount,
        UpperStartRatio);
}

void ApplySegmentVsCapsule(
    FArmSolveState& Arm,
    bool bUpper,
    const FVector& A,
    const FVector& B,
    float ArmRadius,
    const FVector& CapsuleA,
    const FVector& CapsuleB,
    float CapsuleRadius,
    float ContactMargin,
    float SoftZone,
    float UpperStartRatio = 0.0f)
{
    const FClosestSegmentsResult Closest =
        ClosestPointsOnSegments(A, B, CapsuleA, CapsuleB);
    const FVector Delta = Closest.A - Closest.B;
    const float Distance = Delta.Size();
    const float SurfaceSeparation = Distance - ArmRadius - CapsuleRadius;
    const float Amount = SoftCorrectionAmount(
        SurfaceSeparation,
        ContactMargin,
        SoftZone);
    if (Amount <= 0.0f)
    {
        return;
    }

    const FVector Fallback =
        (A + B) * 0.5f - (CapsuleA + CapsuleB) * 0.5f;
    const FVector Normal = Distance > MMD_EPS
        ? Delta / Distance
        : SafeNormal(Fallback);
    ApplySegmentCorrection(
        Arm,
        bUpper,
        Closest.TA,
        Normal * Amount,
        UpperStartRatio);
}

void ApplyPointVsSphere(
    FArmSolveState& Arm,
    const FVector& Point,
    float PointRadius,
    const FVector& SphereCenter,
    float SphereRadius,
    float ContactMargin,
    float SoftZone)
{
    const FVector Delta = Point - SphereCenter;
    const float Distance = Delta.Size();
    const float SurfaceSeparation = Distance - PointRadius - SphereRadius;
    const float Amount = SoftCorrectionAmount(
        SurfaceSeparation,
        ContactMargin,
        SoftZone);
    if (Amount <= 0.0f)
    {
        return;
    }

    const FVector Normal = Distance > MMD_EPS
        ? Delta / Distance
        : FVector::XAxisVector;
    Arm.P2 += Normal * Amount;
}

void ApplyPointVsCapsule(
    FArmSolveState& Arm,
    const FVector& Point,
    float PointRadius,
    const FVector& CapsuleA,
    const FVector& CapsuleB,
    float CapsuleRadius,
    float ContactMargin,
    float SoftZone)
{
    float T = 0.0f;
    const FVector Closest =
        ClosestPointOnSegment(Point, CapsuleA, CapsuleB, T);
    ApplyPointVsSphere(
        Arm,
        Point,
        PointRadius,
        Closest,
        CapsuleRadius,
        ContactMargin,
        SoftZone);
}

void ApplySegmentVsBox(
    FArmSolveState& Arm,
    bool bUpper,
    const FVector& A,
    const FVector& B,
    float ArmRadius,
    const FTransform& BoxTM,
    const FVector& HalfExtent,
    float ContactMargin,
    float SoftZone,
    float UpperStartRatio = 0.0f)
{
    constexpr float Params[] = {
        0.0f, 1.0f / 6.0f, 2.0f / 6.0f, 0.5f,
        4.0f / 6.0f, 5.0f / 6.0f, 1.0f
    };

    float BestSurfaceSeparation = TNumericLimits<float>::Max();
    float BestT = 0.0f;
    FVector BestNormal = FVector::XAxisVector;
    for (const float T : Params)
    {
        const FVector Sample = FMath::Lerp(A, B, T);
        const FBoxSurfaceResult Surface =
            SignedPointToBoxSurface(Sample, BoxTM, HalfExtent);
        const float SurfaceSeparation = Surface.SignedDistance - ArmRadius;
        if (SurfaceSeparation < BestSurfaceSeparation)
        {
            BestSurfaceSeparation = SurfaceSeparation;
            BestT = T;
            BestNormal = Surface.Normal;
        }
    }

    const float Amount = SoftCorrectionAmount(
        BestSurfaceSeparation,
        ContactMargin,
        SoftZone);
    if (Amount <= 0.0f)
    {
        return;
    }
    ApplySegmentCorrection(
        Arm,
        bUpper,
        BestT,
        BestNormal * Amount,
        UpperStartRatio);
}

void ApplyPointVsBox(
    FArmSolveState& Arm,
    const FVector& Point,
    float PointRadius,
    const FTransform& BoxTM,
    const FVector& HalfExtent,
    float ContactMargin,
    float SoftZone)
{
    const FBoxSurfaceResult Surface =
        SignedPointToBoxSurface(Point, BoxTM, HalfExtent);
    const float SurfaceSeparation = Surface.SignedDistance - PointRadius;
    const float Amount = SoftCorrectionAmount(
        SurfaceSeparation,
        ContactMargin,
        SoftZone);
    if (Amount <= 0.0f)
    {
        return;
    }
    Arm.P2 += Surface.Normal * Amount;
}

bool RegionEnabled(
    const FAnimNode_MMDArmAntiClipping& Node,
    EMMDArmAntiClippingBlockerRegion Region)
{
    if (Region == EMMDArmAntiClippingBlockerRegion::Neck)
    {
        return Node.bEnableNeckCollision;
    }
    if (Region == EMMDArmAntiClippingBlockerRegion::Head)
    {
        return Node.bEnableHeadCollision;
    }
    if (Region == EMMDArmAntiClippingBlockerRegion::Leg)
    {
        return Node.bEnableLegCollision;
    }
    return true;
}

void SolveBodyBlockers(
    FArmSolveState& Arm,
    const FAnimNode_MMDArmAntiClipping& Node,
    FComponentSpacePoseContext& Output,
    const TArray<FAnimNode_MMDArmAntiClipping::FCachedBlocker>& CachedBlockers)
{
    if (!Arm.bValid)
    {
        return;
    }

    const float ContactMargin = FMath::Max(Node.ContactMarginCm, 0.0f);
    const float SoftZone = FMath::Max(Node.AvoidanceSoftZoneCm, 0.0f);
    const float UpperStartRatio = FMath::Clamp(
        Node.UpperArmProbeStartRatio,
        0.0f,
        0.8f);
    const FVector UpperProbeStart = FMath::Lerp(
        Arm.P0,
        Arm.P1,
        UpperStartRatio);

    for (const FAnimNode_MMDArmAntiClipping::FCachedBlocker& Cached : CachedBlockers)
    {
        if (!Cached.bValid ||
            !Node.BodyBlockers.IsValidIndex(Cached.SourceIndex))
        {
            continue;
        }

        const FMMDArmAntiClippingPrimitive& Primitive =
            Node.BodyBlockers[Cached.SourceIndex];
        if (!RegionEnabled(Node, Primitive.Region))
        {
            continue;
        }

        const FTransform BoneTM =
            Output.Pose.GetComponentSpaceTransform(Cached.DrivingBone);
        if (BoneTM.ContainsNaN() || Primitive.LocalTransform.ContainsNaN())
        {
            continue;
        }

        FTransform PrimitiveTM = Primitive.LocalTransform * BoneTM;
        const FVector BoneScale = BoneTM.GetScale3D().GetAbs();
        const float ConservativeScale = FMath::Max(
            FMath::Max3(BoneScale.X, BoneScale.Y, BoneScale.Z),
            MMD_EPS);
        PrimitiveTM.SetScale3D(FVector::OneVector);

        if (Primitive.Shape == EMMDArmAntiClippingShape::Sphere)
        {
            const float Radius = FMath::Max(
                Primitive.Dimensions.X * ConservativeScale,
                MMD_EPS);
            const FVector Center = PrimitiveTM.GetLocation();
            if (Node.bEnableUpperArmCollision)
            {
                ApplySegmentVsSphere(
                    Arm,
                    true,
                    UpperProbeStart,
                    Arm.P1,
                    Arm.UpperRadius,
                    Center,
                    Radius,
                    ContactMargin,
                    SoftZone,
                    UpperStartRatio);
            }
            if (Node.bEnableForearmCollision)
            {
                ApplySegmentVsSphere(
                    Arm,
                    false,
                    Arm.P1,
                    Arm.P2,
                    Arm.ForeRadius,
                    Center,
                    Radius,
                    ContactMargin,
                    SoftZone);
            }
            if (Node.bEnableHandCollision)
            {
                ApplyPointVsSphere(
                    Arm,
                    Arm.P2,
                    Arm.HandRadius,
                    Center,
                    Radius,
                    ContactMargin,
                    SoftZone);
            }
        }
        else if (Primitive.Shape == EMMDArmAntiClippingShape::Capsule)
        {
            const float Radius = FMath::Max(
                Primitive.Dimensions.X * ConservativeScale,
                MMD_EPS);
            const float HalfLine = FMath::Max(
                Primitive.Dimensions.Y * ConservativeScale * 0.5f,
                0.0f);
            const FVector Axis = PrimitiveTM.GetUnitAxis(EAxis::Z);
            const FVector Center = PrimitiveTM.GetLocation();
            const FVector CapsuleA = Center - Axis * HalfLine;
            const FVector CapsuleB = Center + Axis * HalfLine;
            if (Node.bEnableUpperArmCollision)
            {
                ApplySegmentVsCapsule(
                    Arm,
                    true,
                    UpperProbeStart,
                    Arm.P1,
                    Arm.UpperRadius,
                    CapsuleA,
                    CapsuleB,
                    Radius,
                    ContactMargin,
                    SoftZone,
                    UpperStartRatio);
            }
            if (Node.bEnableForearmCollision)
            {
                ApplySegmentVsCapsule(
                    Arm,
                    false,
                    Arm.P1,
                    Arm.P2,
                    Arm.ForeRadius,
                    CapsuleA,
                    CapsuleB,
                    Radius,
                    ContactMargin,
                    SoftZone);
            }
            if (Node.bEnableHandCollision)
            {
                ApplyPointVsCapsule(
                    Arm,
                    Arm.P2,
                    Arm.HandRadius,
                    CapsuleA,
                    CapsuleB,
                    Radius,
                    ContactMargin,
                    SoftZone);
            }
        }
        else
        {
            const FVector HalfExtent = Primitive.Dimensions * ConservativeScale;
            if (Node.bEnableUpperArmCollision)
            {
                ApplySegmentVsBox(
                    Arm,
                    true,
                    UpperProbeStart,
                    Arm.P1,
                    Arm.UpperRadius,
                    PrimitiveTM,
                    HalfExtent,
                    ContactMargin,
                    SoftZone,
                    UpperStartRatio);
            }
            if (Node.bEnableForearmCollision)
            {
                ApplySegmentVsBox(
                    Arm,
                    false,
                    Arm.P1,
                    Arm.P2,
                    Arm.ForeRadius,
                    PrimitiveTM,
                    HalfExtent,
                    ContactMargin,
                    SoftZone);
            }
            if (Node.bEnableHandCollision)
            {
                ApplyPointVsBox(
                    Arm,
                    Arm.P2,
                    Arm.HandRadius,
                    PrimitiveTM,
                    HalfExtent,
                    ContactMargin,
                    SoftZone);
            }
        }
    }
}

void AccumulateSegmentDelta(
    bool bUpper,
    float T,
    const FVector& Correction,
    FVector& P1Delta,
    FVector& P2Delta)
{
    if (bUpper)
    {
        P1Delta += Correction * FMath::Lerp(0.20f, 1.0f, T);
    }
    else
    {
        P1Delta += Correction * (1.0f - T) * 0.45f;
        P2Delta += Correction * T;
    }
}

void AccumulateCrossSegmentPair(
    const FVector& LA,
    const FVector& LB,
    float LR,
    const FVector& RA,
    const FVector& RB,
    float RR,
    bool bLeftUpper,
    bool bRightUpper,
    FVector& LeftP1Delta,
    FVector& LeftP2Delta,
    FVector& RightP1Delta,
    FVector& RightP2Delta,
    float ContactMargin,
    float SoftZone,
    float ResponseScale,
    float MaxPairCorrectionCm,
    float NormalSoftZoneCm,
    float LeftMoveShare,
    float RightMoveShare)
{
    const FClosestSegmentsResult Closest =
        ClosestPointsOnSegments(LA, LB, RA, RB);
    const FVector Delta = Closest.A - Closest.B;
    const float Distance = Delta.Size();
    const float SurfaceSeparation = Distance - LR - RR;
    const float Amount = SoftCrossCorrectionAmount(
        SurfaceSeparation,
        ContactMargin,
        SoftZone,
        ResponseScale,
        MaxPairCorrectionCm);
    if (Amount <= 0.0f)
    {
        return;
    }

    const FVector Normal = SoftCrossSeparationDirection(Delta, NormalSoftZoneCm);

    AccumulateSegmentDelta(
        bLeftUpper,
        Closest.TA,
        Normal * Amount * LeftMoveShare,
        LeftP1Delta,
        LeftP2Delta);
    AccumulateSegmentDelta(
        bRightUpper,
        Closest.TB,
        -Normal * Amount * RightMoveShare,
        RightP1Delta,
        RightP2Delta);
}

void AccumulateCrossPointSegment(
    const FVector& Point,
    float PointRadius,
    const FVector& A,
    const FVector& B,
    float SegmentRadius,
    bool bPointIsLeft,
    bool bSegmentUpper,
    FVector& LeftP1Delta,
    FVector& LeftP2Delta,
    FVector& RightP1Delta,
    FVector& RightP2Delta,
    float ContactMargin,
    float SoftZone,
    float ResponseScale,
    float MaxPairCorrectionCm,
    float NormalSoftZoneCm,
    float LeftMoveShare,
    float RightMoveShare)
{
    float T = 0.0f;
    const FVector Closest = ClosestPointOnSegment(Point, A, B, T);
    const FVector Delta = Point - Closest;
    const float Distance = Delta.Size();
    const float SurfaceSeparation = Distance - PointRadius - SegmentRadius;
    const float Amount = SoftCrossCorrectionAmount(
        SurfaceSeparation,
        ContactMargin,
        SoftZone,
        ResponseScale,
        MaxPairCorrectionCm);
    if (Amount <= 0.0f)
    {
        return;
    }

    const FVector Normal = SoftCrossSeparationDirection(Delta, NormalSoftZoneCm);

    if (bPointIsLeft)
    {
        LeftP2Delta += Normal * Amount * LeftMoveShare;
        AccumulateSegmentDelta(
            bSegmentUpper,
            T,
            -Normal * Amount * RightMoveShare,
            RightP1Delta,
            RightP2Delta);
    }
    else
    {
        RightP2Delta += Normal * Amount * RightMoveShare;
        AccumulateSegmentDelta(
            bSegmentUpper,
            T,
            -Normal * Amount * LeftMoveShare,
            LeftP1Delta,
            LeftP2Delta);
    }
}

void SolveCrossArm(
    FArmSolveState& Left,
    FArmSolveState& Right,
    const FAnimNode_MMDArmAntiClipping& Node)
{
    if (!Node.bEnableCrossArmCollision ||
        !Left.bValid ||
        !Right.bValid)
    {
        return;
    }

    const float ContactMargin = FMath::Max(Node.ContactMarginCm, 0.0f);
    const float NormalSoftZoneCm = FMath::Max(Node.CrossArmSoftZoneCm, 0.1f);
    const float SoftZone = FMath::Max(Node.AvoidanceSoftZoneCm, NormalSoftZoneCm);

    // Keep the solver stateless for Sequencer/MRQ determinism. The semantic
    // left/right shoulder axis determines the authored crossing order; contact
    // directions fade continuously to zero when probe geometry is coincident.
    const FVector StableAxis = SafeNormal(
        Left.P0 - Right.P0,
        Left.OriginalP1 - Right.OriginalP1);

    // If the authored input pose itself moves an elbow or wrist across the
    // left/right semantic order, attempting to preserve a non-penetration
    // topology makes the geometric normal flip by 180 degrees around the
    // crossing frame. Fade cross-arm response to zero before that flip and let
    // the authored topology pass through deterministically instead.
    const float AuthoredCrossWeight = ComputeAuthoredCrossWeight(
        Left,
        Right,
        StableAxis) * FMath::Clamp(Node.CrossArmResponseScale, 0.0f, 1.0f);
    if (AuthoredCrossWeight <= MMD_EPS)
    {
        return;
    }

    float LeftMoveShare = 0.5f;
    float RightMoveShare = 0.5f;
    ComputeCrossArmMoveShares(
        Node.CrossArmPriority,
        LeftMoveShare,
        RightMoveShare);

    FVector LP1 = FVector::ZeroVector;
    FVector LP2 = FVector::ZeroVector;
    FVector RP1 = FVector::ZeroVector;
    FVector RP2 = FVector::ZeroVector;

    if (Node.bEnableUpperArmCollision)
    {
        AccumulateCrossSegmentPair(
            Left.P0, Left.P1, Left.UpperRadius,
            Right.P0, Right.P1, Right.UpperRadius,
            true, true, LP1, LP2, RP1, RP2,
            ContactMargin, SoftZone,
            CrossArmUpperResponse * AuthoredCrossWeight,
            CrossArmMaxPairCorrectionCm,
            NormalSoftZoneCm,
            LeftMoveShare,
            RightMoveShare);
    }
    if (Node.bEnableUpperArmCollision && Node.bEnableForearmCollision)
    {
        AccumulateCrossSegmentPair(
            Left.P0, Left.P1, Left.UpperRadius,
            Right.P1, Right.P2, Right.ForeRadius,
            true, false, LP1, LP2, RP1, RP2,
            ContactMargin, SoftZone,
            CrossArmForeResponse * AuthoredCrossWeight,
            CrossArmMaxPairCorrectionCm,
            NormalSoftZoneCm,
            LeftMoveShare,
            RightMoveShare);
        AccumulateCrossSegmentPair(
            Left.P1, Left.P2, Left.ForeRadius,
            Right.P0, Right.P1, Right.UpperRadius,
            false, true, LP1, LP2, RP1, RP2,
            ContactMargin, SoftZone,
            CrossArmForeResponse * AuthoredCrossWeight,
            CrossArmMaxPairCorrectionCm,
            NormalSoftZoneCm,
            LeftMoveShare,
            RightMoveShare);
    }
    if (Node.bEnableForearmCollision)
    {
        AccumulateCrossSegmentPair(
            Left.P1, Left.P2, Left.ForeRadius,
            Right.P1, Right.P2, Right.ForeRadius,
            false, false, LP1, LP2, RP1, RP2,
            ContactMargin, SoftZone,
            CrossArmForeResponse * AuthoredCrossWeight,
            CrossArmMaxPairCorrectionCm,
            NormalSoftZoneCm,
            LeftMoveShare,
            RightMoveShare);
    }

    if (Node.bEnableHandCollision && Node.bEnableUpperArmCollision)
    {
        AccumulateCrossPointSegment(
            Left.P2, Left.HandRadius,
            Right.P0, Right.P1, Right.UpperRadius,
            true, true, LP1, LP2, RP1, RP2,
            ContactMargin, SoftZone,
            CrossArmHandSegmentResponse * AuthoredCrossWeight,
            CrossArmMaxPairCorrectionCm,
            NormalSoftZoneCm,
            LeftMoveShare,
            RightMoveShare);
        AccumulateCrossPointSegment(
            Right.P2, Right.HandRadius,
            Left.P0, Left.P1, Left.UpperRadius,
            false, true, LP1, LP2, RP1, RP2,
            ContactMargin, SoftZone,
            CrossArmHandSegmentResponse * AuthoredCrossWeight,
            CrossArmMaxPairCorrectionCm,
            NormalSoftZoneCm,
            LeftMoveShare,
            RightMoveShare);
    }
    if (Node.bEnableHandCollision && Node.bEnableForearmCollision)
    {
        AccumulateCrossPointSegment(
            Left.P2, Left.HandRadius,
            Right.P1, Right.P2, Right.ForeRadius,
            true, false, LP1, LP2, RP1, RP2,
            ContactMargin, SoftZone,
            CrossArmHandSegmentResponse * AuthoredCrossWeight,
            CrossArmMaxPairCorrectionCm,
            NormalSoftZoneCm,
            LeftMoveShare,
            RightMoveShare);
        AccumulateCrossPointSegment(
            Right.P2, Right.HandRadius,
            Left.P1, Left.P2, Left.ForeRadius,
            false, false, LP1, LP2, RP1, RP2,
            ContactMargin, SoftZone,
            CrossArmHandSegmentResponse * AuthoredCrossWeight,
            CrossArmMaxPairCorrectionCm,
            NormalSoftZoneCm,
            LeftMoveShare,
            RightMoveShare);
    }

    if (Node.bEnableHandCollision)
    {
        const FVector HandDelta = Left.P2 - Right.P2;
        const float HandDistance = HandDelta.Size();
        const float HandSurfaceSeparation =
            HandDistance - Left.HandRadius - Right.HandRadius;
        const float HandAmount = SoftCrossCorrectionAmount(
            HandSurfaceSeparation,
            ContactMargin,
            SoftZone,
            CrossArmHandHandResponse * AuthoredCrossWeight,
            CrossArmMaxHandPairCorrectionCm);
        if (HandAmount > 0.0f)
        {
            const FVector Normal = SoftCrossSeparationDirection(HandDelta, NormalSoftZoneCm);
            LP2 += Normal * HandAmount * LeftMoveShare;
            RP2 -= Normal * HandAmount * RightMoveShare;
        }
    }

    // Several valid pairs can overlap at once (for example hand-hand plus
    // hand-forearm). Bound the aggregate endpoint displacement so one frame
    // never receives a large correction merely because multiple probes agree.
    LP1 = LP1.GetClampedToMaxSize(CrossArmMaxEndpointCorrectionCm);
    LP2 = LP2.GetClampedToMaxSize(CrossArmMaxEndpointCorrectionCm);
    RP1 = RP1.GetClampedToMaxSize(CrossArmMaxEndpointCorrectionCm);
    RP2 = RP2.GetClampedToMaxSize(CrossArmMaxEndpointCorrectionCm);

    Left.P1 += LP1;
    Left.P2 += LP2;
    Right.P1 += RP1;
    Right.P2 += RP2;
}

float ConservativeBoneScale(const FTransform& Transform)
{
    const FVector Scale = Transform.GetScale3D().GetAbs();
    return FMath::Max(
        FMath::Max3(Scale.X, Scale.Y, Scale.Z),
        MMD_EPS);
}

FArmSolveState MakeArmState(
    FComponentSpacePoseContext& Output,
    const FAnimNode_MMDArmAntiClipping::FCachedChain& Cached,
    const FMMDArmAntiClippingChain& Settings)
{
    FArmSolveState State;
    if (!Cached.bValid)
    {
        return State;
    }

    const FTransform Upper =
        Output.Pose.GetComponentSpaceTransform(Cached.UpperArm);
    const FTransform Lower =
        Output.Pose.GetComponentSpaceTransform(Cached.LowerArm);
    const FTransform Hand =
        Output.Pose.GetComponentSpaceTransform(Cached.Hand);

    State.P0 = Upper.GetLocation();
    State.P1 = Lower.GetLocation();
    State.P2 = Hand.GetLocation();
    State.OriginalP1 = State.P1;
    State.OriginalP2 = State.P2;
    State.UpperLength = FVector::Distance(State.P0, State.P1);
    State.LowerLength = FVector::Distance(State.P1, State.P2);
    State.UpperRadius = FMath::Max(
        Settings.UpperArmRadiusCm * ConservativeBoneScale(Upper),
        0.1f);
    State.ForeRadius = FMath::Max(
        Settings.ForearmRadiusCm * ConservativeBoneScale(Lower),
        0.1f);
    State.HandRadius = FMath::Max(
        Settings.HandRadiusCm * ConservativeBoneScale(Hand),
        0.1f);
    State.bValid =
        State.UpperLength > MMD_EPS &&
        State.LowerLength > MMD_EPS &&
        !State.P0.ContainsNaN() &&
        !State.P1.ContainsNaN() &&
        !State.P2.ContainsNaN();
    return State;
}

void AddUniqueBoneTransform(
    TArray<FBoneTransform>& OutBoneTransforms,
    FCompactPoseBoneIndex BoneIndex,
    const FTransform& Transform)
{
    for (FBoneTransform& Existing : OutBoneTransforms)
    {
        if (Existing.BoneIndex == BoneIndex)
        {
            Existing.Transform = Transform;
            return;
        }
    }
    OutBoneTransforms.Emplace(BoneIndex, Transform);
}

void AddRigidFollowers(
    FComponentSpacePoseContext& Output,
    const TArray<FCompactPoseBoneIndex>& Followers,
    const FTransform& OriginalAnchor,
    const FTransform& NewAnchor,
    TArray<FBoneTransform>& OutBoneTransforms)
{
    for (const FCompactPoseBoneIndex BoneIndex : Followers)
    {
        if (BoneIndex == FCompactPoseBoneIndex(INDEX_NONE))
        {
            continue;
        }
        const FTransform Original =
            Output.Pose.GetComponentSpaceTransform(BoneIndex);
        if (Original.ContainsNaN())
        {
            continue;
        }
        FTransform Relative = Original.GetRelativeTransform(OriginalAnchor);
        FTransform Solved = Relative * NewAnchor;
        Solved.NormalizeRotation();
        AddUniqueBoneTransform(
            OutBoneTransforms,
            BoneIndex,
            Solved);
    }
}

void AddSolvedArmTransforms(
    FComponentSpacePoseContext& Output,
    const FAnimNode_MMDArmAntiClipping::FCachedChain& Cached,
    const FArmSolveState& State,
    float HandRotationFollowAlpha,
    TArray<FBoneTransform>& OutBoneTransforms)
{
    if (!Cached.bValid || !State.bValid)
    {
        return;
    }

    const FTransform OriginalUpper =
        Output.Pose.GetComponentSpaceTransform(Cached.UpperArm);
    const FTransform OriginalLower =
        Output.Pose.GetComponentSpaceTransform(Cached.LowerArm);
    const FTransform OriginalHand =
        Output.Pose.GetComponentSpaceTransform(Cached.Hand);

    const FVector OriginalUpperDir = State.OriginalP1 - State.P0;
    const FVector SolvedUpperDir = State.P1 - State.P0;
    FQuat UpperDelta = FQuat::Identity;
    if (OriginalUpperDir.SizeSquared() > MMD_EPS * MMD_EPS &&
        SolvedUpperDir.SizeSquared() > MMD_EPS * MMD_EPS)
    {
        UpperDelta = FQuat::FindBetweenNormals(
            OriginalUpperDir.GetSafeNormal(),
            SolvedUpperDir.GetSafeNormal());
    }

    FTransform NewUpper = OriginalUpper;
    NewUpper.SetLocation(State.P0);
    NewUpper.SetRotation(
        (UpperDelta * OriginalUpper.GetRotation()).GetNormalized());

    const FVector NewLowerLocation =
        State.P0 + UpperDelta.RotateVector(
            OriginalLower.GetLocation() - State.P0);
    const FVector UpperAdjustedOriginalHand =
        State.P0 + UpperDelta.RotateVector(
            OriginalHand.GetLocation() - State.P0);
    const FVector ParentAdjustedForeDir =
        UpperAdjustedOriginalHand - NewLowerLocation;
    const FVector SolvedForeDir = State.P2 - State.P1;
    FQuat LowerDelta = FQuat::Identity;
    if (ParentAdjustedForeDir.SizeSquared() > MMD_EPS * MMD_EPS &&
        SolvedForeDir.SizeSquared() > MMD_EPS * MMD_EPS)
    {
        LowerDelta = FQuat::FindBetweenNormals(
            ParentAdjustedForeDir.GetSafeNormal(),
            SolvedForeDir.GetSafeNormal());
    }

    FTransform NewLower = OriginalLower;
    NewLower.SetLocation(NewLowerLocation);
    NewLower.SetRotation(
        (LowerDelta * UpperDelta * OriginalLower.GetRotation()).GetNormalized());

    const FVector NewHandLocation =
        NewLowerLocation + LowerDelta.RotateVector(
            UpperAdjustedOriginalHand - NewLowerLocation);
    FTransform NewHand = OriginalHand;
    NewHand.SetLocation(NewHandLocation);
    const FQuat FullyFollowedHandRotation =
        (LowerDelta * UpperDelta * OriginalHand.GetRotation()).GetNormalized();
    const float FollowAlpha = FMath::Clamp(
        HandRotationFollowAlpha,
        0.0f,
        1.0f);
    NewHand.SetRotation(FQuat::Slerp(
        OriginalHand.GetRotation(),
        FullyFollowedHandRotation,
        FollowAlpha).GetNormalized());

    // PMX can use grey/unweighted controller bones and separate weighted
    // deform bones (including append-driven branches). Move every generated
    // weighted follower rigidly with the semantic segment before overriding the
    // semantic path itself. This preserves authored local deformation and
    // finger pose while making the visible mesh follow the correction.
    AddRigidFollowers(
        Output,
        Cached.UpperDeformFollowers,
        OriginalUpper,
        NewUpper,
        OutBoneTransforms);
    AddRigidFollowers(
        Output,
        Cached.LowerDeformFollowers,
        OriginalLower,
        NewLower,
        OutBoneTransforms);
    AddRigidFollowers(
        Output,
        Cached.HandDeformFollowers,
        OriginalHand,
        NewHand,
        OutBoneTransforms);

    AddUniqueBoneTransform(
        OutBoneTransforms,
        Cached.UpperArm,
        NewUpper);

    for (const FCompactPoseBoneIndex BoneIndex : Cached.UpperIntermediates)
    {
        const FTransform Original =
            Output.Pose.GetComponentSpaceTransform(BoneIndex);
        FTransform Solved = Original;
        Solved.SetLocation(
            State.P0 + UpperDelta.RotateVector(
                Original.GetLocation() - State.P0));
        Solved.SetRotation(
            (UpperDelta * Original.GetRotation()).GetNormalized());
        AddUniqueBoneTransform(
            OutBoneTransforms,
            BoneIndex,
            Solved);
    }

    AddUniqueBoneTransform(
        OutBoneTransforms,
        Cached.LowerArm,
        NewLower);

    for (const FCompactPoseBoneIndex BoneIndex : Cached.LowerIntermediates)
    {
        const FTransform Original =
            Output.Pose.GetComponentSpaceTransform(BoneIndex);
        const FVector AfterUpper =
            State.P0 + UpperDelta.RotateVector(
                Original.GetLocation() - State.P0);
        FTransform Solved = Original;
        Solved.SetLocation(
            NewLowerLocation + LowerDelta.RotateVector(
                AfterUpper - NewLowerLocation));
        Solved.SetRotation(
            (LowerDelta * UpperDelta * Original.GetRotation()).GetNormalized());
        AddUniqueBoneTransform(
            OutBoneTransforms,
            BoneIndex,
            Solved);
    }

    AddUniqueBoneTransform(
        OutBoneTransforms,
        Cached.Hand,
        NewHand);
}

bool BuildIntermediatePath(
    const FBoneContainer& RequiredBones,
    FCompactPoseBoneIndex Ancestor,
    FCompactPoseBoneIndex Descendant,
    TArray<FCompactPoseBoneIndex>& OutIntermediates)
{
    OutIntermediates.Reset();
    if (Ancestor == FCompactPoseBoneIndex(INDEX_NONE) ||
        Descendant == FCompactPoseBoneIndex(INDEX_NONE) ||
        Ancestor == Descendant)
    {
        return false;
    }

    TArray<FCompactPoseBoneIndex> ReversePath;
    FCompactPoseBoneIndex Current =
        RequiredBones.GetParentBoneIndex(Descendant);
    while (Current != FCompactPoseBoneIndex(INDEX_NONE) &&
        Current != Ancestor)
    {
        ReversePath.Add(Current);
        Current = RequiredBones.GetParentBoneIndex(Current);
    }
    if (Current != Ancestor)
    {
        return false;
    }

    OutIntermediates.Reserve(ReversePath.Num());
    for (int32 Index = ReversePath.Num() - 1; Index >= 0; --Index)
    {
        OutIntermediates.Add(ReversePath[Index]);
    }
    return true;
}

void DrawDebugSegmentCapsule(
    FAnimInstanceProxy& Proxy,
    const FTransform& ComponentToWorld,
    const FVector& A,
    const FVector& B,
    float Radius,
    const FColor& Color,
    float Thickness = DebugThickness)
{
    const FVector WorldA = ComponentToWorld.TransformPosition(A);
    const FVector WorldB = ComponentToWorld.TransformPosition(B);
    const FVector Delta = WorldB - WorldA;
    const float SegmentLength = Delta.Size();
    if (SegmentLength <= MMD_EPS)
    {
        return;
    }

    const FVector ComponentScale = ComponentToWorld.GetScale3D().GetAbs();
    const float RadiusScale = FMath::Max(
        FMath::Max3(ComponentScale.X, ComponentScale.Y, ComponentScale.Z),
        MMD_EPS);
    const float WorldRadius = Radius * RadiusScale;
    const FVector Center = (WorldA + WorldB) * 0.5f;
    const FRotator Rotation =
        FRotationMatrix::MakeFromZ(Delta / SegmentLength).Rotator();

    Proxy.AnimDrawDebugCapsule(
        Center,
        SegmentLength * 0.5f + WorldRadius,
        WorldRadius,
        Rotation,
        Color,
        false,
        DebugLifeTime,
        Thickness,
        SDPG_World);
}

void DrawDebugBoxEdges(
    FAnimInstanceProxy& Proxy,
    const FTransform& ComponentToWorld,
    const FTransform& BoxTM,
    const FVector& HalfExtent,
    const FColor& Color,
    float Thickness = DebugThickness)
{
    FVector Corners[8];
    int32 CornerIndex = 0;
    for (int32 X = -1; X <= 1; X += 2)
    {
        for (int32 Y = -1; Y <= 1; Y += 2)
        {
            for (int32 Z = -1; Z <= 1; Z += 2)
            {
                Corners[CornerIndex++] = ComponentToWorld.TransformPosition(
                    BoxTM.TransformPositionNoScale(FVector(
                        HalfExtent.X * X,
                        HalfExtent.Y * Y,
                        HalfExtent.Z * Z)));
            }
        }
    }

    constexpr int32 Edges[][2] = {
        {0, 1}, {0, 2}, {0, 4},
        {1, 3}, {1, 5},
        {2, 3}, {2, 6},
        {3, 7},
        {4, 5}, {4, 6},
        {5, 7}, {6, 7}
    };
    for (const auto& Edge : Edges)
    {
        Proxy.AnimDrawDebugLine(
            Corners[Edge[0]],
            Corners[Edge[1]],
            Color,
            false,
            DebugLifeTime,
            Thickness,
            SDPG_World);
    }
}

void DrawArmConstraintDebug(
    const FAnimNode_MMDArmAntiClipping& Node,
    FComponentSpacePoseContext& Output,
    const TArray<FAnimNode_MMDArmAntiClipping::FCachedBlocker>& CachedBlockers,
    const FArmSolveState& Left,
    const FArmSolveState& Right)
{
    FAnimInstanceProxy* Proxy = Output.AnimInstanceProxy;
    if (!Node.bDebugDraw || !Proxy)
    {
        return;
    }

    const FTransform& ComponentToWorld = Proxy->GetComponentTransform();
    const FVector ComponentScale = ComponentToWorld.GetScale3D().GetAbs();
    const float WorldScale = FMath::Max(
        FMath::Max3(ComponentScale.X, ComponentScale.Y, ComponentScale.Z),
        MMD_EPS);
    const float ActivationPadding = FMath::Max(
        Node.ContactMarginCm + Node.AvoidanceSoftZoneCm,
        0.0f);
    const uint8 DebugAlpha = static_cast<uint8>(FMath::RoundToInt(
        FMath::Clamp(Node.DebugDrawAlpha, 0.0f, 1.0f) * 255.0f));

    const FColor BlockerColor(235, 75, 55, DebugAlpha);
    const FColor ActivationColor(255, 200, 50, DebugAlpha);
    const FColor OriginalColor(255, 135, 40, DebugAlpha);
    const FColor SolvedColor(40, 220, 160, DebugAlpha);
    const FColor HandProbeColor(80, 200, 255, DebugAlpha);
    const FColor DisabledHandProbeColor(115, 115, 115, DebugAlpha);

    for (const FAnimNode_MMDArmAntiClipping::FCachedBlocker& Cached : CachedBlockers)
    {
        if (!Cached.bValid ||
            !Node.BodyBlockers.IsValidIndex(Cached.SourceIndex))
        {
            continue;
        }
        const FMMDArmAntiClippingPrimitive& Primitive =
            Node.BodyBlockers[Cached.SourceIndex];
        if (!RegionEnabled(Node, Primitive.Region))
        {
            continue;
        }

        const FTransform BoneTM =
            Output.Pose.GetComponentSpaceTransform(Cached.DrivingBone);
        if (BoneTM.ContainsNaN() || Primitive.LocalTransform.ContainsNaN())
        {
            continue;
        }

        FTransform PrimitiveTM = Primitive.LocalTransform * BoneTM;
        const FVector BoneScale = BoneTM.GetScale3D().GetAbs();
        const float BoneRadiusScale = FMath::Max(
            FMath::Max3(BoneScale.X, BoneScale.Y, BoneScale.Z),
            MMD_EPS);
        PrimitiveTM.SetScale3D(FVector::OneVector);

        if (Primitive.Shape == EMMDArmAntiClippingShape::Sphere)
        {
            const FVector Center = ComponentToWorld.TransformPosition(
                PrimitiveTM.GetLocation());
            const float Radius =
                Primitive.Dimensions.X * BoneRadiusScale * WorldScale;
            Proxy->AnimDrawDebugSphere(
                Center, Radius, DebugSphereSegments, BlockerColor,
                false, DebugLifeTime, DebugThickness, SDPG_World);
            Proxy->AnimDrawDebugSphere(
                Center, Radius + ActivationPadding * WorldScale, DebugSphereSegments,
                ActivationColor, false, DebugLifeTime,
                DebugSecondaryThickness, SDPG_World);
        }
        else if (Primitive.Shape == EMMDArmAntiClippingShape::Capsule)
        {
            const float Radius =
                Primitive.Dimensions.X * BoneRadiusScale;
            const float HalfLine =
                Primitive.Dimensions.Y * BoneRadiusScale * 0.5f;
            const FVector Axis = PrimitiveTM.GetUnitAxis(EAxis::Z);
            const FVector Center = PrimitiveTM.GetLocation();
            DrawDebugSegmentCapsule(
                *Proxy,
                ComponentToWorld,
                Center - Axis * HalfLine,
                Center + Axis * HalfLine,
                Radius,
                BlockerColor);
            DrawDebugSegmentCapsule(
                *Proxy,
                ComponentToWorld,
                Center - Axis * HalfLine,
                Center + Axis * HalfLine,
                Radius + ActivationPadding,
                ActivationColor,
                DebugSecondaryThickness);
        }
        else
        {
            const FVector Extent = Primitive.Dimensions * BoneRadiusScale;
            DrawDebugBoxEdges(
                *Proxy,
                ComponentToWorld,
                PrimitiveTM,
                Extent,
                BlockerColor);
            DrawDebugBoxEdges(
                *Proxy,
                ComponentToWorld,
                PrimitiveTM,
                Extent + FVector(ActivationPadding),
                ActivationColor,
                DebugSecondaryThickness);
        }
    }

    const auto DrawArm = [&](const FArmSolveState& Arm)
    {
        if (!Arm.bValid)
        {
            return;
        }
        const FVector WorldP0 = ComponentToWorld.TransformPosition(Arm.P0);
        const FVector WorldOriginalP1 = ComponentToWorld.TransformPosition(Arm.OriginalP1);
        const FVector WorldOriginalP2 = ComponentToWorld.TransformPosition(Arm.OriginalP2);
        Proxy->AnimDrawDebugLine(
            WorldP0, WorldOriginalP1, OriginalColor,
            false, DebugLifeTime, DebugSecondaryThickness, SDPG_World);
        Proxy->AnimDrawDebugLine(
            WorldOriginalP1, WorldOriginalP2, OriginalColor,
            false, DebugLifeTime, DebugSecondaryThickness, SDPG_World);

        const float StartRatio = FMath::Clamp(
            Node.UpperArmProbeStartRatio, 0.0f, 0.8f);
        if (Node.bEnableUpperArmCollision)
        {
            DrawDebugSegmentCapsule(
                *Proxy,
                ComponentToWorld,
                FMath::Lerp(Arm.P0, Arm.P1, StartRatio),
                Arm.P1,
                Arm.UpperRadius,
                SolvedColor);
        }
        if (Node.bEnableForearmCollision)
        {
            DrawDebugSegmentCapsule(
                *Proxy,
                ComponentToWorld,
                Arm.P1,
                Arm.P2,
                Arm.ForeRadius,
                SolvedColor);
        }

        const FVector HandCenter = ComponentToWorld.TransformPosition(Arm.P2);
        const float HandRadius = Arm.HandRadius * WorldScale;
        const FColor& HandColor = Node.bEnableHandCollision
            ? HandProbeColor
            : DisabledHandProbeColor;
        Proxy->AnimDrawDebugSphere(
            HandCenter,
            HandRadius,
            DebugSphereSegments,
            HandColor,
            false,
            DebugLifeTime,
            DebugThickness,
            SDPG_World);
        if (Node.bEnableHandCollision && ActivationPadding > MMD_EPS)
        {
            Proxy->AnimDrawDebugSphere(
                HandCenter,
                HandRadius + ActivationPadding * WorldScale,
                DebugSphereSegments,
                ActivationColor,
                false,
                DebugLifeTime,
                DebugSecondaryThickness,
                SDPG_World);
        }
    };

    DrawArm(Left);
    DrawArm(Right);
}
}

#if WITH_DEV_AUTOMATION_TESTS
IMPLEMENT_SIMPLE_AUTOMATION_TEST(
    FMMDArmAntiClippingCrossArmPolicyTest,
    "MMD2Unreal.AntiClipping.CrossArmPolicy",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FMMDArmAntiClippingCrossArmPolicyTest::RunTest(const FString&)
{
    TestTrue(TEXT("Crossing order at or past the semantic center disables self-collision"),
        FMath::IsNearlyZero(SmoothPositiveOrderWeight(0.0f)) &&
        FMath::IsNearlyZero(SmoothPositiveOrderWeight(-1.0f)));
    TestTrue(TEXT("Crossing order fades smoothly through the guard band"),
        FMath::IsNearlyEqual(SmoothPositiveOrderWeight(4.0f), 0.5f, KINDA_SMALL_NUMBER));
    TestTrue(TEXT("Crossing order reaches full response outside the guard band"),
        FMath::IsNearlyEqual(SmoothPositiveOrderWeight(8.0f), 1.0f, KINDA_SMALL_NUMBER));

    TestTrue(TEXT("Coincident probes do not choose an arbitrary push direction"),
        SoftCrossSeparationDirection(FVector::ZeroVector, 3.0f).IsNearlyZero());
    const FVector BeforeCrossing = SoftCrossSeparationDirection(FVector(0.001f, 0.0f, 0.0f), 3.0f);
    const FVector AfterCrossing = SoftCrossSeparationDirection(FVector(-0.001f, 0.0f, 0.0f), 3.0f);
    TestTrue(TEXT("Probe direction changes continuously through near-coincident contact"),
        FVector::Distance(BeforeCrossing, AfterCrossing) < 0.001f);

    float LeftShare = 0.0f;
    float RightShare = 0.0f;
    ComputeCrossArmMoveShares(-1.0f, LeftShare, RightShare);
    TestTrue(TEXT("-1 priority fully preserves the left arm"),
        FMath::IsNearlyZero(LeftShare) && FMath::IsNearlyEqual(RightShare, 1.0f));
    ComputeCrossArmMoveShares(0.0f, LeftShare, RightShare);
    TestTrue(TEXT("0 priority splits correction evenly"),
        FMath::IsNearlyEqual(LeftShare, 0.5f) && FMath::IsNearlyEqual(RightShare, 0.5f));
    ComputeCrossArmMoveShares(1.0f, LeftShare, RightShare);
    TestTrue(TEXT("+1 priority fully preserves the right arm"),
        FMath::IsNearlyEqual(LeftShare, 1.0f) && FMath::IsNearlyZero(RightShare));
    ComputeCrossArmMoveShares(0.2f, LeftShare, RightShare);
    TestTrue(TEXT("Default +0.2 priority makes the left arm yield 60 percent"),
        FMath::IsNearlyEqual(LeftShare, 0.6f) && FMath::IsNearlyEqual(RightShare, 0.4f));

    FArmSolveState Left;
    FArmSolveState Right;
    Left.P0 = FVector(10.0f, 0.0f, 0.0f);
    Right.P0 = FVector(-10.0f, 0.0f, 0.0f);
    Left.OriginalP1 = FVector(6.0f, 0.0f, 0.0f);
    Right.OriginalP1 = FVector(-6.0f, 0.0f, 0.0f);
    Left.OriginalP2 = FVector(8.0f, 0.0f, 0.0f);
    Right.OriginalP2 = FVector(-8.0f, 0.0f, 0.0f);
    const FVector StableAxis = FVector::XAxisVector;
    TestTrue(TEXT("Normal authored left/right ordering keeps full cross-arm response"),
        FMath::IsNearlyEqual(
            ComputeAuthoredCrossWeight(Left, Right, StableAxis),
            1.0f));

    Left.OriginalP2 = FVector(-2.0f, 0.0f, 0.0f);
    Right.OriginalP2 = FVector(2.0f, 0.0f, 0.0f);
    TestTrue(TEXT("Authored wrist order reversal disables cross-arm response"),
        FMath::IsNearlyZero(
            ComputeAuthoredCrossWeight(Left, Right, StableAxis)));
    return true;
}
#endif

void FAnimNode_MMDArmAntiClipping::InitializeBoneReferences(
    const FBoneContainer& RequiredBones)
{
    auto InitializeChain = [&RequiredBones](
        FMMDArmAntiClippingChain& Chain,
        FCachedChain& Cached)
    {
        Chain.Shoulder.Initialize(RequiredBones);
        Chain.UpperArm.Initialize(RequiredBones);
        Chain.LowerArm.Initialize(RequiredBones);
        Chain.Hand.Initialize(RequiredBones);
        Cached.Shoulder = Chain.Shoulder.GetCompactPoseIndex(RequiredBones);
        Cached.UpperArm = Chain.UpperArm.GetCompactPoseIndex(RequiredBones);
        Cached.LowerArm = Chain.LowerArm.GetCompactPoseIndex(RequiredBones);
        Cached.Hand = Chain.Hand.GetCompactPoseIndex(RequiredBones);

        auto CacheFollowers = [&RequiredBones](
            TArray<FBoneReference>& References,
            TArray<FCompactPoseBoneIndex>& OutIndices)
        {
            OutIndices.Reset();
            for (FBoneReference& Reference : References)
            {
                Reference.Initialize(RequiredBones);
                if (Reference.IsValidToEvaluate(RequiredBones))
                {
                    OutIndices.AddUnique(
                        Reference.GetCompactPoseIndex(RequiredBones));
                }
            }
        };
        CacheFollowers(
            Chain.UpperDeformFollowers,
            Cached.UpperDeformFollowers);
        CacheFollowers(
            Chain.LowerDeformFollowers,
            Cached.LowerDeformFollowers);
        CacheFollowers(
            Chain.HandDeformFollowers,
            Cached.HandDeformFollowers);

        const bool bSemanticBonesValid =
            Chain.UpperArm.IsValidToEvaluate(RequiredBones) &&
            Chain.LowerArm.IsValidToEvaluate(RequiredBones) &&
            Chain.Hand.IsValidToEvaluate(RequiredBones);
        const bool bUpperPathValid = bSemanticBonesValid &&
            BuildIntermediatePath(
                RequiredBones,
                Cached.UpperArm,
                Cached.LowerArm,
                Cached.UpperIntermediates);
        const bool bLowerPathValid = bSemanticBonesValid &&
            BuildIntermediatePath(
                RequiredBones,
                Cached.LowerArm,
                Cached.Hand,
                Cached.LowerIntermediates);
        Cached.bValid =
            bSemanticBonesValid &&
            bUpperPathValid &&
            bLowerPathValid;
    };

    InitializeChain(LeftArm, CachedLeft);
    InitializeChain(RightArm, CachedRight);

    CachedBlockers.Reset(BodyBlockers.Num());
    for (int32 Index = 0; Index < BodyBlockers.Num(); ++Index)
    {
        FMMDArmAntiClippingPrimitive& Primitive = BodyBlockers[Index];
        Primitive.DrivingBone.Initialize(RequiredBones);
        FCachedBlocker& Cached = CachedBlockers.AddDefaulted_GetRef();
        Cached.SourceIndex = Index;
        Cached.DrivingBone =
            Primitive.DrivingBone.GetCompactPoseIndex(RequiredBones);
        Cached.bValid =
            Primitive.DrivingBone.IsValidToEvaluate(RequiredBones);
    }
}

bool FAnimNode_MMDArmAntiClipping::IsValidToEvaluate(
    const USkeleton* Skeleton,
    const FBoneContainer& RequiredBones)
{
    return CachedLeft.bValid || CachedRight.bValid;
}

void FAnimNode_MMDArmAntiClipping::EvaluateSkeletalControl_AnyThread(
    FComponentSpacePoseContext& Output,
    TArray<FBoneTransform>& OutBoneTransforms)
{
    FArmSolveState Left = MakeArmState(Output, CachedLeft, LeftArm);
    FArmSolveState Right = MakeArmState(Output, CachedRight, RightArm);
    if (!Left.bValid && !Right.bValid)
    {
        return;
    }

    const int32 Iterations = FMath::Clamp(SolverIterations, 1, 12);
    const float MaxCorrection = FMath::Max(
        CrossingGuardDistanceCm,
        0.0f);
    const float Attraction = FMath::Clamp(
        PosePreservationWeight,
        0.0f,
        1.0f);
    const float MaxElbowBend = FMath::Clamp(
        MaxElbowBendDegrees,
        0.0f,
        175.0f);

    for (int32 Iteration = 0; Iteration < Iterations; ++Iteration)
    {
        SolveBodyBlockers(Left, *this, Output, CachedBlockers);
        SolveBodyBlockers(Right, *this, Output, CachedBlockers);

        ProjectArmToFk(Left, MaxElbowBend);
        ProjectArmToFk(Right, MaxElbowBend);

        if (Left.bValid)
        {
            Left.P1 = FMath::Lerp(
                Left.P1,
                Left.OriginalP1,
                Attraction);
            Left.P2 = FMath::Lerp(
                Left.P2,
                Left.OriginalP2,
                Attraction);
            ProjectArmToFk(Left, MaxElbowBend);
            ClampCorrection(Left, MaxCorrection);
            ProjectArmToFk(Left, MaxElbowBend);
        }
        if (Right.bValid)
        {
            Right.P1 = FMath::Lerp(
                Right.P1,
                Right.OriginalP1,
                Attraction);
            Right.P2 = FMath::Lerp(
                Right.P2,
                Right.OriginalP2,
                Attraction);
            ProjectArmToFk(Right, MaxElbowBend);
            ClampCorrection(Right, MaxCorrection);
            ProjectArmToFk(Right, MaxElbowBend);
        }
    }

    SolveBodyBlockers(Left, *this, Output, CachedBlockers);
    SolveBodyBlockers(Right, *this, Output, CachedBlockers);

    // Cross-arm contact intentionally runs once after the body solver has
    // converged. Repeating it inside the pose-attraction loop creates a
    // push-back/pull-back feedback cycle when the hands overlap.
    SolveCrossArm(Left, Right, *this);

    ProjectArmToFk(Left, MaxElbowBend);
    ProjectArmToFk(Right, MaxElbowBend);
    ClampCorrection(Left, MaxCorrection);
    ClampCorrection(Right, MaxCorrection);
    ProjectArmToFk(Left, MaxElbowBend);
    ProjectArmToFk(Right, MaxElbowBend);

    DrawArmConstraintDebug(
        *this,
        Output,
        CachedBlockers,
        Left,
        Right);

    AddSolvedArmTransforms(
        Output,
        CachedLeft,
        Left,
        HandRotationFollowAlpha,
        OutBoneTransforms);
    AddSolvedArmTransforms(
        Output,
        CachedRight,
        Right,
        HandRotationFollowAlpha,
        OutBoneTransforms);
    OutBoneTransforms.Sort(FCompareBoneTransformIndex());
}

void FAnimNode_MMDArmAntiClipping::GatherDebugData(FNodeDebugData& DebugData)
{
    FString DebugLine = DebugData.GetNodeName(this);
    DebugLine += FString::Printf(
        TEXT(" (M2U Arm Constraint Correction, blockers=%d, cross=%s, priority=%.2f, guard=%.1fcm, elbow<=%.0fdeg)"),
        BodyBlockers.Num(),
        bEnableCrossArmCollision ? TEXT("on") : TEXT("off"),
        CrossArmPriority,
        CrossingGuardDistanceCm,
        MaxElbowBendDegrees);
    DebugData.AddDebugItem(DebugLine);
    ComponentPose.GatherDebugData(DebugData);
}
