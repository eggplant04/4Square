#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "Engine/EngineTypes.h"
#include "VRMovementSettings.h"
#include "VRInteractionComponent.generated.h"

class USceneComponent;
class UMotionControllerComponent;
class UWidgetInteractionComponent;
class UWidgetComponent;
class UStaticMesh;
class UStaticMeshComponent;
class UMaterialInterface;
class UVRMovementComponent;

USTRUCT()
struct FVRUIPointer
{
    GENERATED_BODY()

    UPROPERTY(Transient) TObjectPtr<USceneComponent> Aim;
    UPROPERTY(Transient) TObjectPtr<UMotionControllerComponent> TrackedController;
    UPROPERTY(Transient) TObjectPtr<UWidgetInteractionComponent> Interaction;
    UPROPERTY(Transient) TObjectPtr<UStaticMeshComponent> Laser;
    UPROPERTY(Transient) TObjectPtr<UStaticMeshComponent> Marker;

    bool bActive = false;
    bool bPressed = false;
    bool bHoverSampleReady = false;
};

// Local world-space UMG pointers. Input contexts and menu visibility belong to the Pawn.
UCLASS(ClassGroup = (VR), meta = (BlueprintSpawnableComponent))
class FOURSQUARE_API UVRInteractionComponent : public UActorComponent
{
    GENERATED_BODY()

public:
    UVRInteractionComponent();

    // Pass the actual aim components (positive X = pointing direction), not the grip poses.
    // Creates and owns the two widget interaction components and visual meshes.
    UFUNCTION(BlueprintCallable, Category = "VR UI")
    bool InitializeUIInteraction(USceneComponent* LeftAim, USceneComponent* RightAim);

    // Call on menu open/close. Starts disabled. Does not change locomotion or input contexts.
    UFUNCTION(BlueprintCallable, Category = "VR UI")
    void SetUIPointersEnabled(bool bEnabled);

    UFUNCTION(BlueprintPure, Category = "VR UI")
    bool AreUIPointersEnabled() const;

    // Started -> true; Completed AND Canceled -> false. Do not use Triggered for click presses.
    UFUNCTION(BlueprintCallable, Category = "VR UI|Input")
    void SetUIClick(EVRControllerHand Hand, bool bPressed);

    // Optional: send a discrete wheel delta to the hovered widget.
    UFUNCTION(BlueprintCallable, Category = "VR UI|Input")
    void ScrollUI(EVRControllerHand Hand, float ScrollDelta);

    UFUNCTION(BlueprintPure, Category = "VR UI")
    bool IsPointerOverUI(EVRControllerHand Hand) const;

    UFUNCTION(BlueprintPure, Category = "VR UI")
    UWidgetComponent* GetHoveredUI(EVRControllerHand Hand) const;

    UFUNCTION(BlueprintPure, Category = "VR UI")
    UWidgetInteractionComponent* GetWidgetInteraction(EVRControllerHand Hand) const;

    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "VR UI|Pointer", meta = (ClampMin = "1.0"))
    float InteractionDistanceCm = 1000.0f;

    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "VR UI|Pointer")
    TEnumAsByte<ECollisionChannel> TraceChannel = ECC_Visibility;

    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "VR UI|Pointer", meta = (ClampMin = "0"))
    int32 VirtualUserIndex = 0;

    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "VR UI|Pointer")
    bool bRequireControllerTracking = true;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "VR UI|Visuals", meta = (ClampMin = "0.05"))
    float LaserThicknessCm = 0.35f;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "VR UI|Visuals", meta = (ClampMin = "0.1"))
    float MarkerDiameterCm = 1.5f;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "VR UI|Visuals", meta = (ClampMin = "1.0"))
    float NoHitLaserLengthCm = 150.0f;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "VR UI|Visuals")
    bool bShowLaserWhenNoHit = true;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "VR UI|Visuals")
    TObjectPtr<UMaterialInterface> LaserMaterial;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "VR UI|Visuals")
    TObjectPtr<UMaterialInterface> HoverMaterial;

protected:
    virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;
    virtual void TickComponent(float DeltaTime, ELevelTick TickType,
        FActorComponentTickFunction* ThisTickFunction) override;

private:
    UPROPERTY(Transient) FVRUIPointer LeftPointer;
    UPROPERTY(Transient) FVRUIPointer RightPointer;
    UPROPERTY(Transient) TObjectPtr<UStaticMesh> CubeMesh;
    UPROPERTY(Transient) TObjectPtr<UStaticMesh> SphereMesh;
    UPROPERTY(Transient) TObjectPtr<UVRMovementComponent> Movement;

    bool bInitialized = false;
    bool bEnabled = false;
    bool bShuttingDown = false;

    bool IsLocalPlayerPawn() const;
    bool CanUseUI() const;
    bool HasTracking(const FVRUIPointer& Pointer) const;
    bool CreatePointer(FVRUIPointer& Pointer, USceneComponent* Aim, int32 Index);
    UStaticMeshComponent* CreateVisual(USceneComponent* Aim, UStaticMesh* Mesh);
    void DestroyPointer(FVRUIPointer& Pointer);
    void SetPointerActive(FVRUIPointer& Pointer, bool bActive);
    void ReleaseClick(FVRUIPointer& Pointer);
    void UpdatePointer(FVRUIPointer& Pointer);
    void HideVisuals(FVRUIPointer& Pointer);
    FVRUIPointer& SelectPointer(EVRControllerHand Hand);
    const FVRUIPointer& SelectPointer(EVRControllerHand Hand) const;
};
