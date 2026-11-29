#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "VRMovementSettings.h"
#include "VRCalibrationComponent.generated.h"

class UVRMovementComponent;

UENUM(BlueprintType)
enum class EVRCalibrationStatus : uint8
{
    NotCalibrated,
    Ready,
    MovementNotReady,
    InvalidCourt,
    NoXRTracking,
    RequiresStageOrigin,
    RequiresUnmodifiedTrackingOrigin,
    UnsupportedWorldScale,
    BoundaryUnavailable,
    InsufficientSpace,
    GainTooHigh,
    ActivationFailed
};

USTRUCT(BlueprintType)
struct FOURSQUARE_API FVRCalibrationResult
{
    GENERATED_BODY()

    UPROPERTY(BlueprintReadOnly, Category = "VR Calibration") EVRCalibrationStatus Status = EVRCalibrationStatus::NotCalibrated;
    // All distances are Unreal centimeters at WorldToMeters = 100.
    UPROPERTY(BlueprintReadOnly, Category = "VR Calibration") FVector2D BoundarySizeCm = FVector2D::ZeroVector;
    UPROPERTY(BlueprintReadOnly, Category = "VR Calibration") float SafetyMarginCm = 0.0f;
    UPROPERTY(BlueprintReadOnly, Category = "VR Calibration") float UsableSquareSizeCm = 0.0f;
    UPROPERTY(BlueprintReadOnly, Category = "VR Calibration") float ActivePhysicalSquareSizeCm = 0.0f;
    UPROPERTY(BlueprintReadOnly, Category = "VR Calibration") float CourtSizeCm = 0.0f;
    UPROPERTY(BlueprintReadOnly, Category = "VR Calibration") float HorizontalGain = 1.0f;
    // Stage origin is centered on the runtime rectangle, with Z=0 on the floor.
    UPROPERTY(BlueprintReadOnly, Category = "VR Calibration") FVector PhysicalCenter = FVector::ZeroVector;
    UPROPERTY(BlueprintReadOnly, Category = "VR Calibration") FVector CourtCenter = FVector::ZeroVector;
    UPROPERTY(BlueprintReadOnly, Category = "VR Calibration") float CourtYaw = 0.0f;

    bool BuildOriginTransform(const FVector& RawHead, FTransform& OutOrigin) const;
    bool IsInsideActiveSquare(const FVector& RawPosition) const;
    float GetBoundaryClearance(const FVector& RawPosition) const;
};

// Local-only stage calibration. The movement component remains the sole origin writer.
UCLASS(ClassGroup = (VR), meta = (BlueprintSpawnableComponent))
class FOURSQUARE_API UVRCalibrationComponent : public UActorComponent
{
    GENERATED_BODY()
public:
    UVRCalibrationComponent();

    // CourtFloorCenter is a WORLD position at the floor; CourtYawDegrees aligns physical +X with court +X.
    // Preview performs no movement and changes no active calibration.
    UFUNCTION(BlueprintCallable, Category = "VR Calibration")
    FVRCalibrationResult PreviewCalibration(FVector CourtFloorCenter, float CourtYawDegrees, float CourtSizeCm) const;

    // Call only between rallies, after local possession and valid live stage tracking.
    // Failure leaves the previous movement mode and calibration untouched.
    UFUNCTION(BlueprintCallable, Category = "VR Calibration")
    bool CalibrateCourt(FVector CourtFloorCenter, float CourtYawDegrees, float CourtSizeCm, FVRCalibrationResult& OutResult);

    // Last successfully applied geometry, not a live readiness flag. See IsAdaptiveCalibrationReady on movement.
    UFUNCTION(BlueprintPure, Category = "VR Calibration")
    FVRCalibrationResult GetCalibrationResult() const { return ActiveResult; }

    // Bind the VR Notifications component's recenter / play area / tracking origin events here.
    UFUNCTION(BlueprintCallable, Category = "VR Calibration")
    void NotifyTrackingSpaceChanged();

    bool IsRuntimeAlignmentValid(bool bCheckBounds) const;
    bool BuildOriginTransform(const FVector& RawHead, FTransform& OutOrigin) const;

private:
    UPROPERTY(Transient) FVRCalibrationResult ActiveResult;
    UVRMovementComponent* FindMovement() const;
    EVRCalibrationStatus ReadStage(FVector2D& OutSize, bool bReadBounds) const;
};
