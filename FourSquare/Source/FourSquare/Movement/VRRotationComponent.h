#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "VRMovementSettings.h"
#include "VRRotationComponent.generated.h"

// Input and turn policy only. VRMovementComponent is the sole transform writer.
UCLASS(ClassGroup = (VR), meta = (BlueprintSpawnableComponent))
class FOURSQUARE_API UVRRotationComponent : public UActorComponent
{
    GENERATED_BODY()

public:
    UVRRotationComponent();

    UFUNCTION(BlueprintCallable, Category = "VR Movement|Rotation")
    void SetRotationAxis(EVRControllerHand Hand, float Axis);

    UFUNCTION(BlueprintCallable, Category = "VR Movement|Rotation")
    void ClearRotationInput();

    // Called by movement on mode transitions. Does not change saved rotation preferences.
    void SetAdaptiveLock(bool bLocked);

    // Called exactly once per locomotion update by UVRMovementComponent.
    float ConsumeYawDelta(float DeltaTime, const FVRManualMovementSettings& Settings,
        bool bAllowed, bool& bOutSnapTurn);

protected:
    UPROPERTY(EditAnywhere, Category = "VR Movement|Rotation", meta = (ClampMin = "0.5", ClampMax = "1.0"))
    float SnapThreshold = 0.75f;

    UPROPERTY(EditAnywhere, Category = "VR Movement|Rotation", meta = (ClampMin = "0.0", ClampMax = "0.49"))
    float NeutralThreshold = 0.25f;

    UPROPERTY(EditAnywhere, Category = "VR Movement|Rotation", meta = (ClampMin = "0.0", ClampMax = "0.9"))
    float SmoothDeadZone = 0.2f;

private:
    bool bAdaptiveLocked = false;
    float LeftAxis = 0.0f;
    float RightAxis = 0.0f;
    bool bNeedsNeutral = false;
    bool bHasPreviousPolicy = false;
    bool bPreviousEnabled = false;
    EVRControllerHand PreviousHand = EVRControllerHand::Right;
    EVRRotationMode PreviousMode = EVRRotationMode::SnapTurn;
};
