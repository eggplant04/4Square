#include "VRCalibrationComponent.h"
#include "VRMovementComponent.h"
#include "Engine/Engine.h"
#include "GameFramework/Actor.h"
#include "IXRTrackingSystem.h"

bool FVRCalibrationResult::BuildOriginTransform(const FVector& RawHead, FTransform& OutOrigin) const
{
    if (Status != EVRCalibrationStatus::Ready || RawHead.ContainsNaN() ||
        CourtCenter.ContainsNaN() || PhysicalCenter.ContainsNaN() ||
        !FMath::IsFinite(CourtYaw) || !FMath::IsFinite(HorizontalGain) || HorizontalGain < 1.0f)
    {
        return false;
    }
    const FQuat Yaw(FVector::UpVector, FMath::DegreesToRadians(static_cast<double>(CourtYaw)));
    FVector HeadOffset = RawHead - PhysicalCenter;
    HeadOffset.X *= HorizontalGain;
    HeadOffset.Y *= HorizontalGain;
    // Z is not amplified. Raw stage floor is mapped to the court floor.
    const FVector DesiredHead = CourtCenter + Yaw.RotateVector(HeadOffset);
    OutOrigin = FTransform(Yaw, DesiredHead - Yaw.RotateVector(RawHead), FVector::OneVector);
    return !OutOrigin.ContainsNaN();
}

bool FVRCalibrationResult::IsInsideActiveSquare(const FVector& RawPosition) const
{
    const FVector Offset = RawPosition - PhysicalCenter;
    const double Half = ActivePhysicalSquareSizeCm * 0.5;
    return FMath::Abs(Offset.X) <= Half && FMath::Abs(Offset.Y) <= Half;
}

float FVRCalibrationResult::GetBoundaryClearance(const FVector& RawPosition) const
{
    const FVector Offset = RawPosition - PhysicalCenter;
    return static_cast<float>(FMath::Min(BoundarySizeCm.X * 0.5 - FMath::Abs(Offset.X),
        BoundarySizeCm.Y * 0.5 - FMath::Abs(Offset.Y)));
}

UVRCalibrationComponent::UVRCalibrationComponent()
{
    PrimaryComponentTick.bCanEverTick = false;
    SetIsReplicatedByDefault(false);
}

UVRMovementComponent* UVRCalibrationComponent::FindMovement() const
{
    return GetOwner() ? GetOwner()->FindComponentByClass<UVRMovementComponent>() : nullptr;
}

EVRCalibrationStatus UVRCalibrationComponent::ReadStage(FVector2D& OutSize, bool bReadBounds) const
{
    OutSize = FVector2D::ZeroVector;
    if (!IsInGameThread() || !GEngine || !GEngine->XRSystem.IsValid())
    {
        return EVRCalibrationStatus::NoXRTracking;
    }
    IXRTrackingSystem* XR = GEngine->XRSystem.Get();
    if (!XR->HasValidTrackingPosition()) { return EVRCalibrationStatus::NoXRTracking; }
    // Use a single well-defined reference space; do not assume Local/Floor is the stage center.
    if (XR->GetTrackingOrigin() != EHMDTrackingOrigin::Stage)
    {
        return EVRCalibrationStatus::RequiresStageOrigin;
    }
    // A software base offset would make raw positions differ from the native stage coordinates.
    if (!XR->GetBasePosition().IsNearlyZero(0.001) || !XR->GetBaseOrientation().Equals(FQuat::Identity, 0.0001))
    {
        return EVRCalibrationStatus::RequiresUnmodifiedTrackingOrigin;
    }
    if (!FMath::IsNearlyEqual(XR->GetWorldToMetersScale(), 100.0f, 0.01f))
    {
        return EVRCalibrationStatus::UnsupportedWorldScale;
    }
    if (bReadBounds)
    {
        OutSize = XR->GetPlayAreaBounds(EHMDTrackingOrigin::Stage);
        if (OutSize.ContainsNaN() || OutSize.X <= 0.0 || OutSize.Y <= 0.0)
        {
            return EVRCalibrationStatus::BoundaryUnavailable;
        }
    }
    return EVRCalibrationStatus::Ready;
}

FVRCalibrationResult UVRCalibrationComponent::PreviewCalibration(FVector CourtFloorCenter, float CourtYawDegrees, float CourtSizeCm) const
{
    FVRCalibrationResult R;
    R.CourtCenter = CourtFloorCenter;
    R.CourtSizeCm = CourtSizeCm;
    if (CourtFloorCenter.ContainsNaN() || !FMath::IsFinite(CourtYawDegrees) ||
        !FMath::IsFinite(CourtSizeCm) || CourtSizeCm <= 0.0f)
    {
        R.Status = EVRCalibrationStatus::InvalidCourt;
        return R;
    }
    R.CourtYaw = FRotator::NormalizeAxis(CourtYawDegrees);
    const UVRMovementComponent* Movement = FindMovement();
    if (!IsValid(Movement) || !Movement->CanCalibrate())
    {
        R.Status = EVRCalibrationStatus::MovementNotReady;
        return R;
    }
    R.Status = ReadStage(R.BoundarySizeCm, true);
    if (R.Status != EVRCalibrationStatus::Ready) { return R; }
    const FVRManualMovementSettings Settings = UVRMovementSettings::GetMovementSettings();
    R.SafetyMarginCm = Settings.CalibrationSafetyMarginCm;
    R.UsableSquareSizeCm = static_cast<float>(FMath::Min(R.BoundarySizeCm.X, R.BoundarySizeCm.Y)) - 2.0f * R.SafetyMarginCm;
    if (R.UsableSquareSizeCm <= 0.0f)
    {
        R.UsableSquareSizeCm = 0.0f;
        R.Status = EVRCalibrationStatus::InsufficientSpace;
        return R;
    }
    R.HorizontalGain = FMath::Max(1.0f, CourtSizeCm / R.UsableSquareSizeCm);
    R.ActivePhysicalSquareSizeCm = FMath::Min(CourtSizeCm, R.UsableSquareSizeCm);
    if (!FMath::IsFinite(R.HorizontalGain) || R.HorizontalGain > Settings.MaxAdaptiveSensitivity + KINDA_SMALL_NUMBER)
    {
        // Reject, rather than silently clamp and break edge-to-edge mapping.
        R.Status = EVRCalibrationStatus::GainTooHigh;
    }
    return R;
}

bool UVRCalibrationComponent::CalibrateCourt(FVector CourtFloorCenter, float CourtYawDegrees, float CourtSizeCm, FVRCalibrationResult& OutResult)
{
    OutResult = PreviewCalibration(CourtFloorCenter, CourtYawDegrees, CourtSizeCm);
    if (OutResult.Status != EVRCalibrationStatus::Ready) { return false; }
    UVRMovementComponent* Movement = FindMovement();
    if (!IsValid(Movement) || !Movement->ActivateAdaptiveCalibration(this, OutResult))
    {
        OutResult.Status = EVRCalibrationStatus::ActivationFailed;
        return false;
    }
    ActiveResult = OutResult;
    return true;
}

void UVRCalibrationComponent::NotifyTrackingSpaceChanged()
{
    if (UVRMovementComponent* Movement = FindMovement())
    {
        if (Movement->IsAdaptiveCalibrationReady())
        {
            UE_LOG(LogTemp, Warning, TEXT("VRCalibration: NotifyTrackingSpaceChanged called (XR notification or Blueprint)"));
        }
        Movement->ResetTrackingHistory();
    }
}

bool UVRCalibrationComponent::IsRuntimeAlignmentValid(bool bCheckBounds) const
{
    if (ActiveResult.Status != EVRCalibrationStatus::Ready)
    {
        UE_LOG(LogTemp, Warning, TEXT("VRCalibration: ActiveResult is not Ready"));
        return false;
    }
    FVector2D Bounds;
    const EVRCalibrationStatus Status = ReadStage(Bounds, bCheckBounds);
    if (Status != EVRCalibrationStatus::Ready)
    {
        UE_LOG(LogTemp, Warning, TEXT("VRCalibration: ReadStage failed: %s"), *UEnum::GetValueAsString(Status));
        return false;
    }
    if (bCheckBounds && !Bounds.Equals(ActiveResult.BoundarySizeCm, 1.0))
    {
        UE_LOG(LogTemp, Warning, TEXT("VRCalibration: Bounds changed. Original=%s Current=%s"), *ActiveResult.BoundarySizeCm.ToString(), *Bounds.ToString());
        return false;
    }
    return true;
}

bool UVRCalibrationComponent::BuildOriginTransform(const FVector& RawHead, FTransform& OutOrigin) const
{
    return ActiveResult.BuildOriginTransform(RawHead, OutOrigin);
}
