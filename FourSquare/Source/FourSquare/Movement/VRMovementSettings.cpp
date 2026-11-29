#include "VRMovementSettings.h"

#include "Misc/ConfigCacheIni.h"
#include "UObject/UObjectGlobals.h"

void FVRManualMovementSettings::Sanitize()
{
    HorizontalSensitivity = FMath::IsFinite(HorizontalSensitivity)
        ? FMath::Clamp(HorizontalSensitivity, 1.0f, 2.0f) : 1.0f;
    VerticalSensitivity = FMath::IsFinite(VerticalSensitivity)
        ? FMath::Clamp(VerticalSensitivity, 0.75f, 1.5f) : 1.0f;
    RotationSpeed = FMath::Clamp(RotationSpeed, 1, 10);
    CalibrationSafetyMarginCm = FMath::IsFinite(CalibrationSafetyMarginCm)
        ? FMath::Clamp(CalibrationSafetyMarginCm, 25.0f, 100.0f) : 50.0f;
    MaxAdaptiveSensitivity = FMath::IsFinite(MaxAdaptiveSensitivity)
        ? FMath::Clamp(MaxAdaptiveSensitivity, 1.0f, 2.0f) : 2.0f;

    if (DragHand != EVRDragHand::Left && DragHand != EVRDragHand::Right && DragHand != EVRDragHand::Either)
    {
        DragHand = EVRDragHand::Either;
    }
    if (RotateHand != EVRControllerHand::Left && RotateHand != EVRControllerHand::Right)
    {
        RotateHand = EVRControllerHand::Right;
    }
    if (RotationMode != EVRRotationMode::SnapTurn && RotationMode != EVRRotationMode::SmoothTurn)
    {
        RotationMode = EVRRotationMode::SnapTurn;
    }
}

float FVRManualMovementSettings::GetHorizontalGain() const
{
    return bEnableHorizontalSensitivity ? HorizontalSensitivity : 1.0f;
}

float FVRManualMovementSettings::GetVerticalGain() const
{
    return bEnableVerticalSensitivity ? VerticalSensitivity : 1.0f;
}

bool FVRManualMovementSettings::AllowsDragHand(EVRControllerHand Hand) const
{
    return bEnableSpaceDrag && (DragHand == EVRDragHand::Either ||
        (DragHand == EVRDragHand::Left && Hand == EVRControllerHand::Left) ||
        (DragHand == EVRDragHand::Right && Hand == EVRControllerHand::Right));
}

FVRManualMovementSettings UVRMovementSettings::GetMovementSettings()
{
    FVRManualMovementSettings Result = GetDefault<UVRMovementSettings>()->Settings;
    Result.Sanitize();
    return Result;
}

void UVRMovementSettings::ApplyMovementSettings(const FVRManualMovementSettings& NewSettings, bool bSaveToDisk)
{
    UVRMovementSettings* Defaults = GetMutableDefault<UVRMovementSettings>();
    Defaults->Settings = NewSettings;
    Defaults->Settings.Sanitize();
    if (bSaveToDisk)
    {
        SaveMovementSettings();
    }
}

void UVRMovementSettings::SaveMovementSettings()
{
    UVRMovementSettings* Defaults = GetMutableDefault<UVRMovementSettings>();
    Defaults->Settings.Sanitize();
    if (!GConfig || GGameUserSettingsIni.IsEmpty())
    {
        UE_LOG(LogTemp, Warning, TEXT("VR movement settings: GameUserSettings.ini is unavailable."));
        return;
    }
    Defaults->SaveConfig(CPF_Config, *GGameUserSettingsIni);
    GConfig->Flush(false, GGameUserSettingsIni);
}

void UVRMovementSettings::ResetMovementSettings(bool bSaveToDisk)
{
    ApplyMovementSettings(FVRManualMovementSettings(), bSaveToDisk);
}

float UVRMovementSettings::GetSnapAngle(int32 Speed)
{
    static constexpr float Angles[] = { 15, 20, 30, 35, 45, 50, 60, 70, 80, 90 };
    return Angles[FMath::Clamp(Speed, 1, 10) - 1];
}

float UVRMovementSettings::GetSmoothTurnRate(int32 Speed)
{
    return FMath::Lerp(30.0f, 180.0f, (FMath::Clamp(Speed, 1, 10) - 1) / 9.0f);
}
