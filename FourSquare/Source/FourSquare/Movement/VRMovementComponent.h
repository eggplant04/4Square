#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "VRMovementSettings.h"
#include "VRMovementComponent.generated.h"

class USceneComponent;
class UVRRotationComponent;
class UVRCalibrationComponent;
struct FVRCalibrationResult;

USTRUCT(BlueprintType)
struct FVRLocomotionFrame
{
    GENERATED_BODY()

    UPROPERTY(BlueprintReadOnly, Category = "VR Movement") int32 FrameNumber = 0;
    UPROPERTY(BlueprintReadOnly, Category = "VR Movement") float DeltaSeconds = 0.0f;
    UPROPERTY(BlueprintReadOnly, Category = "VR Movement") bool bHeadTracked = false;
    UPROPERTY(BlueprintReadOnly, Category = "VR Movement") bool bLeftTracked = false;
    UPROPERTY(BlueprintReadOnly, Category = "VR Movement") bool bRightTracked = false;
    UPROPERTY(BlueprintReadOnly, Category = "VR Movement") bool bSnapTurn = false;
    UPROPERTY(BlueprintReadOnly, Category = "VR Movement") bool bDragging = false;
    UPROPERTY(BlueprintReadOnly, Category = "VR Movement") EVRControllerHand DragHand = EVRControllerHand::Left;

    UPROPERTY(BlueprintReadOnly, Category = "VR Movement") EVRMovementMode MovementMode = EVRMovementMode::Manual;
    UPROPERTY(BlueprintReadOnly, Category = "VR Movement") bool bAdaptiveReady = false;
    UPROPERTY(BlueprintReadOnly, Category = "VR Movement") bool bOutsideCalibratedSquare = false;
    // Signed clearance to the selected physical square, in cm; negative = outside. Valid only for tracked poses in ready adaptive mode.
    UPROPERTY(BlueprintReadOnly, Category = "VR Movement") float HeadBoundaryClearanceCm = 0.0f;
    UPROPERTY(BlueprintReadOnly, Category = "VR Movement") float LeftBoundaryClearanceCm = 0.0f;
    UPROPERTY(BlueprintReadOnly, Category = "VR Movement") float RightBoundaryClearanceCm = 0.0f;
    UPROPERTY(BlueprintReadOnly, Category = "VR Movement") float EffectiveHorizontalGain = 1.0f;

    // Tracking-space positions in Unreal units, without artificial locomotion.
    UPROPERTY(BlueprintReadOnly, Category = "VR Movement") FVector RawHeadPosition = FVector::ZeroVector;
    UPROPERTY(BlueprintReadOnly, Category = "VR Movement") FVector RawLeftPosition = FVector::ZeroVector;
    UPROPERTY(BlueprintReadOnly, Category = "VR Movement") FVector RawRightPosition = FVector::ZeroVector;
    UPROPERTY(BlueprintReadOnly, Category = "VR Movement") FTransform OriginTransform = FTransform::Identity;

    // World-space displacement induced by this update's origin transform only.
    UPROPERTY(BlueprintReadOnly, Category = "VR Movement") FVector LeftArtificialDelta = FVector::ZeroVector;
    UPROPERTY(BlueprintReadOnly, Category = "VR Movement") FVector RightArtificialDelta = FVector::ZeroVector;

    // Monotonic counters (until int32 wrap). Changes mean DO NOT sweep from the old pose.
    UPROPERTY(BlueprintReadOnly, Category = "VR Movement") int32 LeftCollisionRevision = 0;
    UPROPERTY(BlueprintReadOnly, Category = "VR Movement") int32 RightCollisionRevision = 0;
};

DECLARE_DYNAMIC_MULTICAST_DELEGATE(FVROnLocomotionUpdated);

UCLASS(ClassGroup = (VR), meta = (BlueprintSpawnableComponent))
class FOURSQUARE_API UVRMovementComponent : public UActorComponent
{
    GENERATED_BODY()

public:
    UVRMovementComponent();

    // Camera and motion controllers must be descendants of TrackingOrigin.
    // In live XR, the camera should use Lock to HMD and be directly attached to the origin.
    UFUNCTION(BlueprintCallable, Category = "VR Movement")
    bool InitializeMovement(USceneComponent* TrackingOrigin, USceneComponent* HeadCamera,
        USceneComponent* LeftController, USceneComponent* RightController, UVRRotationComponent* InRotationComponent);

    UFUNCTION(BlueprintCallable, Category = "VR Movement|Input")
    void SetDragInput(EVRControllerHand Hand, bool bPressed);

    UFUNCTION(BlueprintCallable, Category = "VR Movement|Input")
    void ClearMovementInput();

    // Call when changing input contexts, opening a menu, or losing input focus.
    // Physical movement sensitivity remains active; controller locomotion is suspended.
    UFUNCTION(BlueprintCallable, Category = "VR Movement|Input")
    void SetControllerLocomotionEnabled(bool bEnabled);

    // Optional extra gate for tracking-loss/focus callbacks (all true by default).
    UFUNCTION(BlueprintCallable, Category = "VR Movement|Tracking")
    void SetTrackingAvailability(bool bHeadAvailable, bool bLeftAvailable, bool bRightAvailable);

    // Call before/after external teleports, XR recenter or tracking-origin changes.
    // No origin transform is changed here; the next update establishes a fresh baseline.
    UFUNCTION(BlueprintCallable, Category = "VR Movement|Tracking")
    void ResetTrackingHistory();

    UFUNCTION(BlueprintPure, Category = "VR Movement")
    EVRMovementMode GetMovementMode() const { return MovementMode; }

    UFUNCTION(BlueprintPure, Category = "VR Movement|Calibration")
    bool IsAdaptiveCalibrationReady() const { return MovementMode == EVRMovementMode::AdaptiveRoomScale && bAdaptiveReady; }

    // Use between rallies. Keeps the current world pose and restores saved manual settings.
    UFUNCTION(BlueprintCallable, Category = "VR Movement|Calibration")
    void UseManualMovement();

    // Bind XR recenter / play-area-changed / tracking-origin-changed events to this.
    // Does not silently switch to manual or move the player.
    UFUNCTION(BlueprintCallable, Category = "VR Movement|Calibration")
    void InvalidateAdaptiveCalibration();

    // Internal handshake: only the calibration component can supply a validated solution.
    bool CanCalibrate() const;
    bool SetCalibrationEditing(bool bEditing);
    bool GetCalibrationTracking(FTransform& OutOrigin, FVector& OutHead) const;
    bool GetCalibrationRay(EVRControllerHand Hand, USceneComponent* Aim, FVector& OutStart, FVector& OutDirection) const;
    bool IsCalibrationEditing() const { return bCalibrationEditing; }
    bool ActivateAdaptiveCalibration(UVRCalibrationComponent* Source, const FVRCalibrationResult& Result);

    UFUNCTION(BlueprintPure, Category = "VR Movement")
    bool IsDragging() const { return bDragging; }

    UFUNCTION(BlueprintPure, Category = "VR Movement")
    bool GetActiveDragHand(EVRControllerHand& OutHand) const;

    UFUNCTION(BlueprintPure, Category = "VR Movement|Handball")
    bool IsHandBallCollisionAllowed(EVRControllerHand Hand) const;

    UFUNCTION(BlueprintPure, Category = "VR Movement|Handball")
    int32 GetHandCollisionRevision(EVRControllerHand Hand) const;

    UFUNCTION(BlueprintPure, Category = "VR Movement|Handball")
    FVRLocomotionFrame GetLastLocomotionFrame() const { return Frame; }

    // Fired once after each initialized local update, including invalid tracking frames.
    UPROPERTY(BlueprintAssignable, Category = "VR Movement")
    FVROnLocomotionUpdated OnLocomotionUpdated;

    virtual void TickComponent(float DeltaTime, ELevelTick TickType,
        FActorComponentTickFunction* ThisTickFunction) override;

protected:
    // Disable ONLY for simulated desktop tests: uses the camera component's local pose.
    UPROPERTY(EditAnywhere, Category = "VR Movement|Tracking")
    bool bUseLiveXRTracking = true;

    // Last-resort discontinuity guards, not gameplay speed limits (cm per sample).
    UPROPERTY(EditAnywhere, Category = "VR Movement|Tracking", meta = (ClampMin = "10.0"))
    float HeadDiscontinuityDistance = 100.0f;

    UPROPERTY(EditAnywhere, Category = "VR Movement|Tracking", meta = (ClampMin = "10.0"))
    float HandDiscontinuityDistance = 150.0f;

private:
    UPROPERTY(Transient) TObjectPtr<USceneComponent> Origin;
    UPROPERTY(Transient) TObjectPtr<USceneComponent> Camera;
    UPROPERTY(Transient) TObjectPtr<USceneComponent> Left;
    UPROPERTY(Transient) TObjectPtr<USceneComponent> Right;
    UPROPERTY(Transient) TObjectPtr<UVRRotationComponent> Rotation;

    UPROPERTY(Transient) FVRLocomotionFrame Frame;

    UPROPERTY(Transient) TObjectPtr<UVRCalibrationComponent> Calibration;
    EVRMovementMode MovementMode = EVRMovementMode::Manual;
    bool bAdaptiveReady = false;

    bool bCalibrationEditing = false;
    bool bInitialized = false;
    bool bWasLocal = false;
    bool bHaveHeadBaseline = false;
    bool bHaveLeftBaseline = false;
    bool bHaveRightBaseline = false;
    bool bLeftDragPressed = false;
    bool bRightDragPressed = false;
    bool bControllerLocomotionEnabled = true;
    bool bExternalHeadAvailable = true;
    bool bExternalLeftAvailable = true;
    bool bExternalRightAvailable = true;
    bool bDragging = false;
    EVRControllerHand ActiveDragHand = EVRControllerHand::Left;
    FVector DragAnchorWorld = FVector::ZeroVector;
    FVector PreviousHead = FVector::ZeroVector;
    FVector PreviousLeft = FVector::ZeroVector;
    FVector PreviousRight = FVector::ZeroVector;

    bool IsLocalPlayerPawn() const;
    bool ReadHeadPosition(const FTransform& OriginTransform, FVector& OutPosition) const;
    bool ReadHandPosition(USceneComponent* Hand, const FTransform& OriginTransform, FVector& OutPosition) const;
    void EndDrag();
    void InvalidateHand(EVRControllerHand Hand);
    void InvalidateBothHands();
    void UpdateHandTracking(bool bTracked, const FVector& RawPosition, bool& bHaveBaseline,
        FVector& PreviousPosition, EVRControllerHand Hand);
    void PublishFrame();
    void ResetTrackingHistoryInternal();
};
