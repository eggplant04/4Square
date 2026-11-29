#pragma once

#include "CoreMinimal.h"
#include "UObject/Object.h"
#include "VRMovementSettings.generated.h"

UENUM(BlueprintType)
enum class EVRMovementMode : uint8
{
    Manual,
    AdaptiveRoomScale
};

UENUM(BlueprintType)
enum class EVRControllerHand : uint8
{
    Left,
    Right
};

UENUM(BlueprintType)
enum class EVRDragHand : uint8
{
    Left,
    Right,
    Either
};

UENUM(BlueprintType)
enum class EVRRotationMode : uint8
{
    SnapTurn,
    SmoothTurn
};

USTRUCT(BlueprintType)
struct FVRManualMovementSettings
{
    GENERATED_BODY()

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Space Drag")
    bool bEnableSpaceDrag = true;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Space Drag")
    EVRDragHand DragHand = EVRDragHand::Either;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Sensitivity")
    bool bEnableHorizontalSensitivity = false;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Sensitivity", meta = (ClampMin = "1.0", ClampMax = "2.0"))
    float HorizontalSensitivity = 1.0f;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Sensitivity")
    bool bEnableVerticalSensitivity = false;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Sensitivity", meta = (ClampMin = "0.75", ClampMax = "1.5"))
    float VerticalSensitivity = 1.0f;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Rotation")
    bool bRotate = true;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Rotation")
    EVRControllerHand RotateHand = EVRControllerHand::Right;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Rotation")
    EVRRotationMode RotationMode = EVRRotationMode::SnapTurn;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Rotation", meta = (ClampMin = "1", ClampMax = "10"))
    int32 RotationSpeed = 5;

    // Used on the next explicit calibration, never live during a rally.
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Adaptive Room Scale", meta = (ClampMin = "25.0", ClampMax = "100.0"))
    float CalibrationSafetyMarginCm = 50.0f;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Adaptive Room Scale", meta = (ClampMin = "1.0", ClampMax = "2.0"))
    float MaxAdaptiveSensitivity = 2.0f;

    void Sanitize();
    float GetHorizontalGain() const;
    float GetVerticalGain() const;
    bool AllowsDragHand(EVRControllerHand Hand) const;
};

// Local, machine-wide user preferences; not a replicated gameplay authority.
UCLASS(Config = GameUserSettings, BlueprintType)
class FOURSQUARE_API UVRMovementSettings : public UObject
{
    GENERATED_BODY()

public:
    UFUNCTION(BlueprintPure, Category = "VR Movement|Settings")
    static FVRManualMovementSettings GetMovementSettings();

    // Applies immediately; set bSaveToDisk=false for live slider previews.
    UFUNCTION(BlueprintCallable, Category = "VR Movement|Settings")
    static void ApplyMovementSettings(const FVRManualMovementSettings& NewSettings, bool bSaveToDisk = true);

    UFUNCTION(BlueprintCallable, Category = "VR Movement|Settings")
    static void SaveMovementSettings();

    UFUNCTION(BlueprintCallable, Category = "VR Movement|Settings")
    static void ResetMovementSettings(bool bSaveToDisk = true);

    UFUNCTION(BlueprintPure, Category = "VR Movement|Settings")
    static float GetSnapAngle(int32 Speed);

    UFUNCTION(BlueprintPure, Category = "VR Movement|Settings")
    static float GetSmoothTurnRate(int32 Speed);

private:
    UPROPERTY(Config)
    FVRManualMovementSettings Settings;
};
