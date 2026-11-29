#include "VRRotationComponent.h"

UVRRotationComponent::UVRRotationComponent()
{
    PrimaryComponentTick.bCanEverTick = false;
    SetIsReplicatedByDefault(false);
}

void UVRRotationComponent::SetRotationAxis(EVRControllerHand Hand, float Axis)
{
    Axis = FMath::IsFinite(Axis) ? FMath::Clamp(Axis, -1.0f, 1.0f) : 0.0f;
    if (Hand == EVRControllerHand::Left)
    {
        LeftAxis = Axis;
    }
    else if (Hand == EVRControllerHand::Right)
    {
        RightAxis = Axis;
    }
}

void UVRRotationComponent::ClearRotationInput()
{
    LeftAxis = RightAxis = 0.0f;
    bNeedsNeutral = false;
    bHasPreviousPolicy = false;
}

void UVRRotationComponent::SetAdaptiveLock(bool bLocked)
{
    if (bAdaptiveLocked == bLocked) { return; }
    bAdaptiveLocked = bLocked;
    // Keep axis samples to require neutral after leaving adaptive mode.
    bNeedsNeutral = true;
}

float UVRRotationComponent::ConsumeYawDelta(float DeltaTime, const FVRManualMovementSettings& Settings,
    bool bAllowed, bool& bOutSnapTurn)
{
    bOutSnapTurn = false;
    const float Axis = Settings.RotateHand == EVRControllerHand::Left ? LeftAxis : RightAxis;
    const float AbsAxis = FMath::Abs(Axis);
    const float Neutral = FMath::Clamp(NeutralThreshold, 0.0f, 0.49f);
    const bool bPolicyChanged = bHasPreviousPolicy &&
        (PreviousHand != Settings.RotateHand || PreviousMode != Settings.RotationMode || bPreviousEnabled != Settings.bRotate);
    bHasPreviousPolicy = true;
    PreviousHand = Settings.RotateHand;
    PreviousMode = Settings.RotationMode;
    bPreviousEnabled = Settings.bRotate;

    if (bAdaptiveLocked || !bAllowed || !Settings.bRotate || bPolicyChanged)
    {
        // A held stick cannot cause a turn immediately after unlocking rotation.
        bNeedsNeutral = AbsAxis > Neutral;
        return 0.0f;
    }
    if (bNeedsNeutral)
    {
        if (AbsAxis <= Neutral)
        {
            bNeedsNeutral = false;
        }
        return 0.0f;
    }

    if (Settings.RotationMode == EVRRotationMode::SnapTurn)
    {
        if (AbsAxis >= FMath::Clamp(SnapThreshold, 0.5f, 1.0f))
        {
            bNeedsNeutral = true;
            bOutSnapTurn = true;
            return FMath::Sign(Axis) * UVRMovementSettings::GetSnapAngle(Settings.RotationSpeed);
        }
        return 0.0f;
    }

    const float DeadZone = FMath::Clamp(SmoothDeadZone, 0.0f, 0.9f);
    if (AbsAxis <= DeadZone || !FMath::IsFinite(DeltaTime) || DeltaTime <= 0.0f)
    {
        return 0.0f;
    }
    const float Strength = (AbsAxis - DeadZone) / (1.0f - DeadZone);
    // Bound a single smooth-turn step after an unexpected game-thread hitch.
    return FMath::Sign(Axis) * Strength * UVRMovementSettings::GetSmoothTurnRate(Settings.RotationSpeed)
        * FMath::Min(DeltaTime, 0.05f);
}
