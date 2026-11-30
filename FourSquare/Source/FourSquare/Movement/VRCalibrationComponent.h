#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "VRMovementSettings.h"
#include "VRCalibrationComponent.generated.h"

class UVRMovementComponent;
class USceneComponent;
class UStaticMesh;
class UStaticMeshComponent;
class UMaterialInterface;

UENUM(BlueprintType)
enum class EVRCalibrationStatus : uint8
{
    NotCalibrated, Ready, MovementNotReady, InvalidCourt, NoXRTracking,
    RequiresStageOrigin, RequiresUnmodifiedTrackingOrigin, UnsupportedWorldScale,
    BoundaryUnavailable, InsufficientSpace, GainTooHigh, ActivationFailed,
    NotEditing, HeadOutsideSquare
};

USTRUCT(BlueprintType)
struct FOURSQUARE_API FVRCalibrationResult
{
    GENERATED_BODY()
    UPROPERTY(BlueprintReadOnly, Category = "VR Calibration") EVRCalibrationStatus Status = EVRCalibrationStatus::NotCalibrated;
    // Legacy fields retained for Blueprint compatibility. This is NOT Guardian geometry.
    UPROPERTY(BlueprintReadOnly, Category = "VR Calibration") FVector2D BoundarySizeCm = FVector2D::ZeroVector;
    UPROPERTY(BlueprintReadOnly, Category = "VR Calibration") float SafetyMarginCm = 0.0f;
    UPROPERTY(BlueprintReadOnly, Category = "VR Calibration") float UsableSquareSizeCm = 0.0f;
    UPROPERTY(BlueprintReadOnly, Category = "VR Calibration") float ActivePhysicalSquareSizeCm = 0.0f;
    UPROPERTY(BlueprintReadOnly, Category = "VR Calibration") float CourtSizeCm = 0.0f;
    UPROPERTY(BlueprintReadOnly, Category = "VR Calibration") float HorizontalGain = 1.0f;
    UPROPERTY(BlueprintReadOnly, Category = "VR Calibration") FVector PhysicalCenter = FVector::ZeroVector;
    UPROPERTY(BlueprintReadOnly, Category = "VR Calibration") float PhysicalYaw = 0.0f;
    UPROPERTY(BlueprintReadOnly, Category = "VR Calibration") FVector CourtCenter = FVector::ZeroVector;
    UPROPERTY(BlueprintReadOnly, Category = "VR Calibration") float CourtYaw = 0.0f;
    bool BuildOriginTransform(const FVector& RawHead, FTransform& OutOrigin) const;
    bool IsInsideActiveSquare(const FVector& RawPosition) const;
    float GetBoundaryClearance(const FVector& RawPosition) const;
};

UENUM(BlueprintType)
enum class EVRCalibrationInteraction : uint8 { None, Move, Resize, Rotate };

DECLARE_DYNAMIC_MULTICAST_DELEGATE_OneParam(FVRCalibrationEditingChanged, bool, bEditing);

UCLASS(ClassGroup = (VR), meta = (BlueprintSpawnableComponent))
class FOURSQUARE_API UVRCalibrationComponent : public UActorComponent
{
    GENERATED_BODY()
public:
    UVRCalibrationComponent();
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "VR Calibration|Editor") float InitialSquareSizeCm = 150.0f;
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "VR Calibration|Editor") float MinSquareSizeCm = 40.0f;
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "VR Calibration|Editor") float MaxSquareSizeCm = 1000.0f;
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "VR Calibration|Editor") float CornerPickRadiusCm = 15.0f;
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "VR Calibration|Editor") float RayLengthCm = 1000.0f;
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "VR Calibration|Editor") float DebugFloorOffsetCm = 3.0f;
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "VR Calibration|Editor") float DebugLineThickness = 2.0f;
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "VR Calibration|Editor") TObjectPtr<UMaterialInterface> SquareMaterial;
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "VR Calibration|Editor") TObjectPtr<UMaterialInterface> HighlightMaterial;
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "VR Calibration|Debug") bool bDrawCalibrationDebug = true;
    UFUNCTION(BlueprintCallable, Category = "VR Calibration|Debug") void SetCalibrationDebugEnabled(bool bEnabled) { bDrawCalibrationDebug = bEnabled; }

    // Call AFTER passthrough is visible, before a rally. Aim components must have +X along pointing ray.
    UFUNCTION(BlueprintCallable, Category = "VR Calibration")
    bool BeginCustomCalibration(FVector CourtFloorCenter, float CourtYawDegrees, float CourtSizeCm,
        USceneComponent* LeftAim, USceneComponent* RightAim, EVRCalibrationStatus& OutStatus);
    UFUNCTION(BlueprintCallable, Category = "VR Calibration|Input") void SetCalibrationGrip(EVRControllerHand Hand, bool bPressed);
    UFUNCTION(BlueprintCallable, Category = "VR Calibration|Input") void SetCalibrationTrigger(EVRControllerHand Hand, bool bPressed);
    UFUNCTION(BlueprintCallable, Category = "VR Calibration") bool FinishCustomCalibration(FVRCalibrationResult& OutResult);
    UFUNCTION(BlueprintCallable, Category = "VR Calibration") void CancelCustomCalibration();
    UFUNCTION(BlueprintPure, Category = "VR Calibration") bool IsEditingCalibration() const { return bEditing; }
    UFUNCTION(BlueprintPure, Category = "VR Calibration") float GetSelectedSquareSizeCm() const { return EditSize; }
    UFUNCTION(BlueprintPure, Category = "VR Calibration") float GetSelectedSquareYaw() const { return EditYaw; }
    UFUNCTION(BlueprintPure, Category = "VR Calibration") float GetPreviewHorizontalGain() const;
    UPROPERTY(BlueprintAssignable, Category = "VR Calibration") FVRCalibrationEditingChanged OnCalibrationEditingChanged;

    // Retained for old Blueprint nodes; now uses selected square only. No auto-calibration.
    UFUNCTION(BlueprintCallable, Category = "VR Calibration")
    FVRCalibrationResult PreviewCalibration(FVector CourtFloorCenter, float CourtYawDegrees, float CourtSizeCm) const;
    UFUNCTION(BlueprintCallable, Category = "VR Calibration")
    bool CalibrateCourt(FVector CourtFloorCenter, float CourtYawDegrees, float CourtSizeCm, FVRCalibrationResult& OutResult);
    UFUNCTION(BlueprintPure, Category = "VR Calibration") FVRCalibrationResult GetCalibrationResult() const { return ActiveResult; }
    UFUNCTION(BlueprintCallable, Category = "VR Calibration") void NotifyTrackingSpaceChanged();
    bool IsRuntimeAlignmentValid(bool bCheckBounds) const;
    bool BuildOriginTransform(const FVector& RawHead, FTransform& OutOrigin) const;
protected:
    virtual void BeginPlay() override;
    virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;
private:
    UFUNCTION() void UpdateCalibrationFrame();
    UVRMovementComponent* FindMovement() const;
    EVRCalibrationStatus CheckTrackingSpace() const;
    bool RayFloor(EVRControllerHand Hand, FVector& Hit, FVector* Start = nullptr, FVector* End = nullptr) const;
    void BeginInteraction(EVRControllerHand Hand, bool bTrigger);
    void EndInteraction();
    void UpdateInteraction();
    void EndEditing();
    void CreateVisuals();
    void DestroyVisuals();
    void UpdateVisuals(const FTransform& Origin);
    FVector Corner(int32 Index) const;
    int32 PickCorner(const FVector& Hit) const;
    void DrawActiveDebug();
    UPROPERTY(Transient) TObjectPtr<UVRMovementComponent> Movement;
    UPROPERTY(Transient) TObjectPtr<USceneComponent> AimLeft;
    UPROPERTY(Transient) TObjectPtr<USceneComponent> AimRight;
    UPROPERTY(Transient) TObjectPtr<UStaticMesh> CubeMesh;
    UPROPERTY(Transient) TArray<TObjectPtr<UStaticMeshComponent>> Visuals;
    UPROPERTY(Transient) FVRCalibrationResult ActiveResult;
    bool bEditing = false;
    FVector EditCenter = FVector::ZeroVector;
    float EditYaw = 0.0f;
    float EditSize = 150.0f;
    FVector PendingCourtCenter = FVector::ZeroVector;
    float PendingCourtYaw = 0.0f;
    float PendingCourtSize = 0.0f;
    EVRCalibrationInteraction Interaction = EVRCalibrationInteraction::None;
    EVRControllerHand EditingHand = EVRControllerHand::Left;
    int32 SelectedCorner = INDEX_NONE;
    FVector StartHit = FVector::ZeroVector;
    FVector StartCenter = FVector::ZeroVector;
    FVector FixedCorner = FVector::ZeroVector;
    FVector Diagonal = FVector::ZeroVector;
    float StartSize = 0.0f;
    float StartYaw = 0.0f;
};
