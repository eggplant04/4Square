#include "VRMovementComponent.h"

#include "VRRotationComponent.h"
#include "VRCalibrationComponent.h"
#include "Components/SceneComponent.h"
#include "Engine/Engine.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "IXRTrackingSystem.h"
#include "MotionControllerComponent.h"

namespace
{
    bool IsValidOriginTransform(const FTransform& Transform)
    {
        return !Transform.ContainsNaN() && Transform.GetScale3D().Equals(FVector::OneVector, 0.001)
            && FVector::DotProduct(Transform.GetRotation().GetUpVector(), FVector::UpVector) > 0.9999;
    }

    // Avoid signed integer overflow; only equality comparisons are meaningful.
    void AdvanceCounter(int32& Counter)
    {
        Counter = Counter == MAX_int32 ? 0 : Counter + 1;
    }
}

UVRMovementComponent::UVRMovementComponent()
{
    PrimaryComponentTick.bCanEverTick = true;
    PrimaryComponentTick.bStartWithTickEnabled = false;
    PrimaryComponentTick.TickGroup = TG_PrePhysics;
    SetIsReplicatedByDefault(false);
}

bool UVRMovementComponent::InitializeMovement(USceneComponent* TrackingOrigin, USceneComponent* HeadCamera,
    USceneComponent* LeftController, USceneComponent* RightController, UVRRotationComponent* InRotationComponent)
{
    AActor* Owner = GetOwner();
    if (!IsValid(Owner) || !IsValid(TrackingOrigin) || !IsValid(HeadCamera) || !IsValid(LeftController)
        || !IsValid(RightController) || !IsValid(InRotationComponent)
        || TrackingOrigin->GetOwner() != Owner || HeadCamera->GetOwner() != Owner
        || LeftController->GetOwner() != Owner || RightController->GetOwner() != Owner
        || InRotationComponent->GetOwner() != Owner || LeftController == RightController
        || HeadCamera == LeftController || HeadCamera == RightController
        || !HeadCamera->IsAttachedTo(TrackingOrigin) || !LeftController->IsAttachedTo(TrackingOrigin)
        || !RightController->IsAttachedTo(TrackingOrigin) || TrackingOrigin->Mobility != EComponentMobility::Movable
        || !IsValidOriginTransform(TrackingOrigin->GetComponentTransform())
        || (bUseLiveXRTracking && HeadCamera->GetAttachParent() != TrackingOrigin))
    {
        UE_LOG(LogTemp, Error, TEXT("VRMovement: invalid component setup. Use a movable, upright, unit-scale origin and its attached camera/controllers."));
        return false;
    }

    if (IsValid(Left.Get())) { RemoveTickPrerequisiteComponent(Left.Get()); }
    if (IsValid(Right.Get())) { RemoveTickPrerequisiteComponent(Right.Get()); }
    if (IsValid(Camera.Get())) { RemoveTickPrerequisiteComponent(Camera.Get()); }
    bCalibrationEditing = false;
    UseManualMovement();
    ResetTrackingHistoryInternal();

    Origin = TrackingOrigin;
    Camera = HeadCamera;
    Left = LeftController;
    Right = RightController;
    Rotation = InRotationComponent;
    Rotation->ClearRotationInput();
    Rotation->SetAdaptiveLock(false);

    // Wait for game-thread controller updates; camera render late-update is separate.
    AddTickPrerequisiteComponent(Left.Get());
    AddTickPrerequisiteComponent(Right.Get());
    AddTickPrerequisiteComponent(Camera.Get());
    bInitialized = true;
    SetComponentTickEnabled(true);
    return true;
}

bool UVRMovementComponent::IsLocalPlayerPawn() const
{
    const APawn* Pawn = Cast<APawn>(GetOwner());
    const APlayerController* PC = Pawn ? Cast<APlayerController>(Pawn->GetController()) : nullptr;
    return PC && PC->IsLocalController() && Pawn->IsLocallyControlled();
}

void UVRMovementComponent::SetDragInput(EVRControllerHand Hand, bool bPressed)
{
    if (bPressed && (bCalibrationEditing || MovementMode != EVRMovementMode::Manual || !bControllerLocomotionEnabled || !IsLocalPlayerPawn())) { return; }
    if (Hand == EVRControllerHand::Left) { bLeftDragPressed = bPressed; }
    else if (Hand == EVRControllerHand::Right) { bRightDragPressed = bPressed; }
}

void UVRMovementComponent::ClearMovementInput()
{
    bLeftDragPressed = bRightDragPressed = false;
    EndDrag();
    if (IsValid(Rotation.Get())) { Rotation->ClearRotationInput(); }
}

void UVRMovementComponent::SetControllerLocomotionEnabled(bool bEnabled)
{
    if (bControllerLocomotionEnabled == bEnabled) { return; }
    bControllerLocomotionEnabled = bEnabled;
    ClearMovementInput();
}

void UVRMovementComponent::SetTrackingAvailability(bool bHeadAvailable, bool bLeftAvailable, bool bRightAvailable)
{
    const bool bHeadWasAvailable = bExternalHeadAvailable;
    bExternalHeadAvailable = bHeadAvailable;
    bExternalLeftAvailable = bLeftAvailable;
    bExternalRightAvailable = bRightAvailable;
    if (!bHeadAvailable && bHeadWasAvailable)
    {
        if (bAdaptiveReady) { UE_LOG(LogTemp, Warning, TEXT("VRCalibration: SetTrackingAvailability reported head unavailable")); }
        ResetTrackingHistory();
    }
    if (!bLeftAvailable)
    {
        bLeftDragPressed = false;
        if (bDragging && ActiveDragHand == EVRControllerHand::Left) { EndDrag(); }
        if (bHaveLeftBaseline) { InvalidateHand(EVRControllerHand::Left); }
        bHaveLeftBaseline = false;
        Frame.bLeftTracked = false;
    }
    if (!bRightAvailable)
    {
        bRightDragPressed = false;
        if (bDragging && ActiveDragHand == EVRControllerHand::Right) { EndDrag(); }
        if (bHaveRightBaseline) { InvalidateHand(EVRControllerHand::Right); }
        bHaveRightBaseline = false;
        Frame.bRightTracked = false;
    }
}

void UVRMovementComponent::ResetTrackingHistory()
{
    if (MovementMode == EVRMovementMode::AdaptiveRoomScale)
    {
        if (bAdaptiveReady) { UE_LOG(LogTemp, Warning, TEXT("VRCalibration: ResetTrackingHistory called")); }
        InvalidateAdaptiveCalibration();
        return;
    }
    ResetTrackingHistoryInternal();
}

void UVRMovementComponent::ResetTrackingHistoryInternal()
{
    ClearMovementInput();
    bHaveHeadBaseline = bHaveLeftBaseline = bHaveRightBaseline = false;
    Frame.bHeadTracked = Frame.bLeftTracked = Frame.bRightTracked = false;
    Frame.bSnapTurn = false;
    Frame.bDragging = false;
    Frame.LeftArtificialDelta = Frame.RightArtificialDelta = FVector::ZeroVector;
    InvalidateBothHands();
}

bool UVRMovementComponent::GetActiveDragHand(EVRControllerHand& OutHand) const
{
    OutHand = ActiveDragHand;
    return bDragging;
}

bool UVRMovementComponent::IsHandBallCollisionAllowed(EVRControllerHand Hand) const
{
    if (bCalibrationEditing || !bInitialized || !IsLocalPlayerPawn() || !Frame.bHeadTracked ||
        (MovementMode == EVRMovementMode::AdaptiveRoomScale && !bAdaptiveReady)) {
        return false;
    }
    const bool bTracked = Hand == EVRControllerHand::Left ? Frame.bLeftTracked : Frame.bRightTracked;
    return bTracked && !(bDragging && ActiveDragHand == Hand);
}

int32 UVRMovementComponent::GetHandCollisionRevision(EVRControllerHand Hand) const
{
    return Hand == EVRControllerHand::Left ? Frame.LeftCollisionRevision : Frame.RightCollisionRevision;
}

bool UVRMovementComponent::ReadHeadPosition(const FTransform& OriginTransform, FVector& OutPosition) const
{
    if (!bExternalHeadAvailable) { return false; }
    if (bUseLiveXRTracking)
    {
        if (!GEngine || !GEngine->XRSystem.IsValid()) { return false; }
        FQuat Orientation = FQuat::Identity;
        if (!GEngine->XRSystem->HasValidTrackingPosition() ||
            !GEngine->XRSystem->GetCurrentPose(IXRTrackingSystem::HMDDeviceId, Orientation, OutPosition))
        {
            return false;
        }
    }
    else
    {
        OutPosition = OriginTransform.InverseTransformPosition(Camera->GetComponentLocation());
    }
    return !OutPosition.ContainsNaN();
}

bool UVRMovementComponent::ReadHandPosition(USceneComponent* Hand, const FTransform& OriginTransform, FVector& OutPosition) const
{
    if (!IsValid(Hand)) { return false; }
    if (bUseLiveXRTracking)
    {
        const UMotionControllerComponent* MotionController = Cast<UMotionControllerComponent>(Hand);
        if (!MotionController || !MotionController->IsTracked()) { return false; }
    }
    OutPosition = OriginTransform.InverseTransformPosition(Hand->GetComponentLocation());
    return !OutPosition.ContainsNaN();
}

void UVRMovementComponent::EndDrag()
{
    if (!bDragging) { return; }
    InvalidateHand(ActiveDragHand);
    bDragging = false;
    Frame.bDragging = false;
}

void UVRMovementComponent::InvalidateHand(EVRControllerHand Hand)
{
    if (Hand == EVRControllerHand::Left) { AdvanceCounter(Frame.LeftCollisionRevision); }
    else { AdvanceCounter(Frame.RightCollisionRevision); }
}

void UVRMovementComponent::InvalidateBothHands()
{
    InvalidateHand(EVRControllerHand::Left);
    InvalidateHand(EVRControllerHand::Right);
}

void UVRMovementComponent::UpdateHandTracking(bool bTracked, const FVector& RawPosition, bool& bHaveBaseline,
    FVector& PreviousPosition, EVRControllerHand Hand)
{
    const bool bLost = !bTracked && bHaveBaseline;
    const bool bRecovered = bTracked && !bHaveBaseline;
    const bool bJump = bTracked && bHaveBaseline &&
        FVector::DistSquared(RawPosition, PreviousPosition) > FMath::Square(FMath::Max(10.0f, HandDiscontinuityDistance));
    if (bLost || bRecovered || bJump)
    {
        InvalidateHand(Hand);
        if (bLost || bJump)
        {
            if (Hand == EVRControllerHand::Left) { bLeftDragPressed = false; }
            else { bRightDragPressed = false; }
            if (bDragging && ActiveDragHand == Hand) { EndDrag(); }
        }
    }
    if (!bTracked)
    {
        if (Hand == EVRControllerHand::Left) { bLeftDragPressed = false; }
        else { bRightDragPressed = false; }
    }
    if (bTracked) { PreviousPosition = RawPosition; }
    bHaveBaseline = bTracked;
}

void UVRMovementComponent::PublishFrame()
{
    Frame.bDragging = bDragging;
    Frame.DragHand = ActiveDragHand;
    Frame.MovementMode = MovementMode;
    Frame.bAdaptiveReady = IsAdaptiveCalibrationReady();
    OnLocomotionUpdated.Broadcast();
}

void UVRMovementComponent::TickComponent(float DeltaTime, ELevelTick TickType,
    FActorComponentTickFunction* ThisTickFunction)
{
    Super::TickComponent(DeltaTime, TickType, ThisTickFunction);
    if (!bInitialized || !IsLocalPlayerPawn())
    {
        if (bCalibrationEditing)
        {
            if (UVRCalibrationComponent* Editor = GetOwner()->FindComponentByClass<UVRCalibrationComponent>()) { Editor->CancelCustomCalibration(); }
        }
        if (bWasLocal)
        {
            if (bAdaptiveReady) { UE_LOG(LogTemp, Warning, TEXT("VRCalibration: Pawn no longer locally controlled or initialized")); }
            ResetTrackingHistory();
        }
        bWasLocal = false;
        return;
    }
    bWasLocal = true;
    AdvanceCounter(Frame.FrameNumber);
    Frame.DeltaSeconds = DeltaTime;
    Frame.bSnapTurn = false;
    Frame.bOutsideCalibratedSquare = false;
    Frame.HeadBoundaryClearanceCm = Frame.LeftBoundaryClearanceCm = Frame.RightBoundaryClearanceCm = 0.0f;
    Frame.EffectiveHorizontalGain = 1.0f;
    Frame.LeftArtificialDelta = Frame.RightArtificialDelta = FVector::ZeroVector;

    if (!IsValid(Origin.Get()) || !IsValid(Camera.Get()) || !IsValid(Left.Get()) || !IsValid(Right.Get()) || !IsValid(Rotation.Get()))
    {
        if (bAdaptiveReady) { UE_LOG(LogTemp, Warning, TEXT("VRCalibration: One or more movement component references became invalid")); }
        if (bHaveHeadBaseline || bAdaptiveReady) { ResetTrackingHistory(); }
        PublishFrame();
        return;
    }

    const FTransform Before = Origin->GetComponentTransform();
    Frame.OriginTransform = Before;
    FVector Head = FVector::ZeroVector;
    if (!IsValidOriginTransform(Before) || !ReadHeadPosition(Before, Head))
    {
        if (bAdaptiveReady)
        {
            UE_LOG(LogTemp, Warning, TEXT("VRCalibration: Invalid origin transform or head tracking. OriginValid=%d ExternalHeadAvailable=%d Origin=%s"),
                IsValidOriginTransform(Before), bExternalHeadAvailable, *Before.ToString());
        }
        if (bHaveHeadBaseline || bDragging || bLeftDragPressed || bRightDragPressed || bAdaptiveReady) { ResetTrackingHistory(); }
        bool bUnusedSnap = false;
        Rotation->ConsumeYawDelta(DeltaTime, UVRMovementSettings::GetMovementSettings(), false, bUnusedSnap);
        PublishFrame();
        return;
    }

    const bool bHeadJump = bHaveHeadBaseline && FVector::DistSquared(Head, PreviousHead) >
        FMath::Square(FMath::Max(10.0f, HeadDiscontinuityDistance));
    if (bHeadJump)
    {
        if (bCalibrationEditing)
        {
            if (UVRCalibrationComponent* Editor = GetOwner()->FindComponentByClass<UVRCalibrationComponent>()) { Editor->NotifyTrackingSpaceChanged(); }
            PublishFrame();
            return;
        }
        if (bAdaptiveReady) { UE_LOG(LogTemp, Warning, TEXT("VRCalibration: Head position discontinuity. Previous=%s Current=%s"), *PreviousHead.ToString(), *Head.ToString()); }
        ResetTrackingHistory();
    }
    const bool bHadHeadBaseline = bHaveHeadBaseline;
    const FVector HeadDelta = bHadHeadBaseline ? Head - PreviousHead : FVector::ZeroVector;
    PreviousHead = Head;
    bHaveHeadBaseline = true;
    Frame.bHeadTracked = true;
    Frame.RawHeadPosition = Head;

    FVector RawLeft = FVector::ZeroVector;
    FVector RawRight = FVector::ZeroVector;
    const bool bLeftTracked = bExternalLeftAvailable && ReadHandPosition(Left.Get(), Before, RawLeft);
    const bool bRightTracked = bExternalRightAvailable && ReadHandPosition(Right.Get(), Before, RawRight);
    UpdateHandTracking(bLeftTracked, RawLeft, bHaveLeftBaseline, PreviousLeft, EVRControllerHand::Left);
    UpdateHandTracking(bRightTracked, RawRight, bHaveRightBaseline, PreviousRight, EVRControllerHand::Right);
    Frame.bLeftTracked = bLeftTracked;
    Frame.bRightTracked = bRightTracked;
    Frame.RawLeftPosition = RawLeft;
    Frame.RawRightPosition = RawRight;

    const FVRManualMovementSettings Settings = UVRMovementSettings::GetMovementSettings();
    if (bCalibrationEditing)
    {
        // Leave the tracking origin fixed: all editing is true room-scale, 1:1.
        bool bUnusedSnap = false;
        Rotation->ConsumeYawDelta(DeltaTime, Settings, false, bUnusedSnap);
        PublishFrame();
        return;
    }
    if (MovementMode == EVRMovementMode::AdaptiveRoomScale)
    {
        bool bUnusedSnap = false;
        Rotation->ConsumeYawDelta(DeltaTime, Settings, false, bUnusedSnap);
        FTransform Target;
        const bool bPollBounds = false; // Custom square: no runtime rectangle polling.
        if (bAdaptiveReady)
        {
            if (!IsValid(Calibration.Get()))
            {
                UE_LOG(LogTemp, Warning, TEXT("VRCalibration: Calibration component reference invalid"));
                InvalidateAdaptiveCalibration();
            }
            else if (!Calibration->IsRuntimeAlignmentValid(bPollBounds))
            {
                UE_LOG(LogTemp, Warning, TEXT("VRCalibration: Runtime alignment check failed (poll bounds=%d)"), bPollBounds);
                InvalidateAdaptiveCalibration();
            }
            else if (!Calibration->BuildOriginTransform(Head, Target))
            {
                UE_LOG(LogTemp, Warning, TEXT("VRCalibration: Failed to build adaptive origin transform"));
                InvalidateAdaptiveCalibration();
            }
        }
        if (bAdaptiveReady)
        {
            if (!Target.Equals(Before, 1.e-6))
            {
                Origin->SetWorldLocationAndRotation(Target.GetTranslation(), Target.GetRotation(), false, nullptr, ETeleportType::TeleportPhysics);
            }
            const FTransform Actual = Origin->GetComponentTransform();
            Frame.OriginTransform = Actual;
            if (!Actual.Equals(Target, 0.01))
            {
                UE_LOG(LogTemp, Warning, TEXT("VRCalibration: Origin transform mismatch. Expected=%s Actual=%s"), *Target.ToString(), *Actual.ToString());
                InvalidateAdaptiveCalibration();
            }
            else
            {
                const FVRCalibrationResult Result = Calibration->GetCalibrationResult();
                Frame.EffectiveHorizontalGain = Result.HorizontalGain;
                Frame.bOutsideCalibratedSquare = !Result.IsInsideActiveSquare(Head);
                Frame.HeadBoundaryClearanceCm = Result.GetBoundaryClearance(Head);
                if (bLeftTracked)
                {
                    Frame.LeftBoundaryClearanceCm = Result.GetBoundaryClearance(RawLeft);
                    Frame.LeftArtificialDelta = Actual.TransformPosition(RawLeft) - Before.TransformPosition(RawLeft);
                }
                if (bRightTracked)
                {
                    Frame.RightBoundaryClearanceCm = Result.GetBoundaryClearance(RawRight);
                    Frame.RightArtificialDelta = Actual.TransformPosition(RawRight) - Before.TransformPosition(RawRight);
                }
            }
        }
        // An invalid adaptive session stays locked until explicit recalibration or manual selection.
        PublishFrame();
        return;
    }
    const bool bCanLeftDrag = bControllerLocomotionEnabled && bLeftTracked && bLeftDragPressed && Settings.AllowsDragHand(EVRControllerHand::Left);
    const bool bCanRightDrag = bControllerLocomotionEnabled && bRightTracked && bRightDragPressed && Settings.AllowsDragHand(EVRControllerHand::Right);
    if (bDragging && !(ActiveDragHand == EVRControllerHand::Left ? bCanLeftDrag : bCanRightDrag))
    {
        EndDrag();
    }
    if (!bDragging && bHadHeadBaseline && (bCanLeftDrag || bCanRightDrag))
    {
        // Active hand retains ownership. Left wins only when both start in the same update.
        ActiveDragHand = bCanLeftDrag ? EVRControllerHand::Left : EVRControllerHand::Right;
        DragAnchorWorld = Before.TransformPosition(ActiveDragHand == EVRControllerHand::Left ? RawLeft : RawRight);
        bDragging = true;
        InvalidateHand(ActiveDragHand);
    }

    FTransform After = Before;
    const FVector WorldHeadDelta = Before.TransformVectorNoScale(HeadDelta);
    // The camera already moves by 1x. Only add the EXTRA displacement.
    // During a drag, horizontal amplification is superseded by the anchor constraint.
    const float HorizontalExtra = bDragging ? 0.0f : Settings.GetHorizontalGain() - 1.0f;
    const float VerticalExtra = Settings.GetVerticalGain() - 1.0f;
    Frame.EffectiveHorizontalGain = HorizontalExtra + 1.0f;
    After.AddToTranslation(FVector(WorldHeadDelta.X * HorizontalExtra,
        WorldHeadDelta.Y * HorizontalExtra, WorldHeadDelta.Z * VerticalExtra));

    if (bDragging)
    {
        const FVector RawDrag = ActiveDragHand == EVRControllerHand::Left ? RawLeft : RawRight;
        FVector Correction = DragAnchorWorld - After.TransformPosition(RawDrag);
        Correction.Z = 0.0; // Never drag vertically.
        After.AddToTranslation(Correction);
    }

    bool bSnap = false;
    const bool bTurnTracked = Settings.RotateHand == EVRControllerHand::Left ? bLeftTracked : bRightTracked;
    const float Yaw = Rotation->ConsumeYawDelta(DeltaTime, Settings,
        bHadHeadBaseline && bControllerLocomotionEnabled && bTurnTracked && !bDragging, bSnap);
    if (!FMath::IsNearlyZero(Yaw))
    {
        // Rotate around the current tracked head, NOT around the pawn's origin.
        const FVector Pivot = After.TransformPosition(Head);
        const FQuat Turn(FVector::UpVector, FMath::DegreesToRadians(static_cast<double>(Yaw)));
        After.SetRotation((Turn * After.GetRotation()).GetNormalized());
        After.SetTranslation(Pivot + Turn.RotateVector(After.GetTranslation() - Pivot));
        if (bSnap)
        {
            Frame.bSnapTurn = true;
            InvalidateBothHands();
        }
    }

    // One transform writer and one update; no inertia, component scaling or Chaos movement.
    if (!After.Equals(Before, 1.e-6))
    {
        Origin->SetWorldLocationAndRotation(After.GetTranslation(), After.GetRotation(), false, nullptr, ETeleportType::TeleportPhysics);
    }
    const FTransform Actual = Origin->GetComponentTransform();
    Frame.OriginTransform = Actual;
    if (bLeftTracked)
    {
        Frame.LeftArtificialDelta = Actual.TransformPosition(RawLeft) - Before.TransformPosition(RawLeft);
    }
    if (bRightTracked)
    {
        Frame.RightArtificialDelta = Actual.TransformPosition(RawRight) - Before.TransformPosition(RawRight);
    }
    PublishFrame();
}

bool UVRMovementComponent::CanCalibrate() const
{
    return IsInGameThread() && bInitialized && bUseLiveXRTracking && IsLocalPlayerPawn() &&
        IsValid(Origin.Get()) && IsValid(Camera.Get()) && IsValid(Left.Get()) && IsValid(Right.Get()) &&
        IsValid(Rotation.Get()) && IsValidOriginTransform(Origin->GetComponentTransform());
}

bool UVRMovementComponent::ActivateAdaptiveCalibration(UVRCalibrationComponent* Source, const FVRCalibrationResult& Result)
{
    if (!CanCalibrate() || !IsValid(Source) || Source->GetOwner() != GetOwner()) { return false; }
    const FTransform Before = Origin->GetComponentTransform();
    FVector Head;
    FTransform Target;
    if (!ReadHeadPosition(Before, Head) || !Result.BuildOriginTransform(Head, Target)) { return false; }

    // Intentional discontinuity: old hand sweeps must not span this alignment.
    ResetTrackingHistoryInternal();
    Origin->SetWorldLocationAndRotation(Target.GetTranslation(), Target.GetRotation(), false, nullptr, ETeleportType::TeleportPhysics);
    if (!Origin->GetComponentTransform().Equals(Target, 0.01))
    {
        Origin->SetWorldLocationAndRotation(Before.GetTranslation(), Before.GetRotation(), false, nullptr, ETeleportType::TeleportPhysics);
        if (MovementMode == EVRMovementMode::AdaptiveRoomScale) { InvalidateAdaptiveCalibration(); }
        return false;
    }
    Calibration = Source;
    MovementMode = EVRMovementMode::AdaptiveRoomScale;
    bAdaptiveReady = true;
    Rotation->SetAdaptiveLock(true);
    Frame.MovementMode = MovementMode;
    Frame.bAdaptiveReady = true;
    Frame.EffectiveHorizontalGain = Result.HorizontalGain;
    Frame.OriginTransform = Origin->GetComponentTransform();
    UE_LOG(LogTemp, Warning, TEXT("VRCalibration: Activated. Gain=%.3f Head=%s Origin=%s"), Result.HorizontalGain, *Head.ToString(), *Frame.OriginTransform.ToString());
    return true;
}

void UVRMovementComponent::InvalidateAdaptiveCalibration()
{
    if (MovementMode != EVRMovementMode::AdaptiveRoomScale) { return; }
    if (bAdaptiveReady) { UE_LOG(LogTemp, Warning, TEXT("VRCalibration: Adaptive calibration invalidated")); }
    bAdaptiveReady = false;
    Frame.bAdaptiveReady = false;
    Frame.bOutsideCalibratedSquare = false;
    Frame.HeadBoundaryClearanceCm = Frame.LeftBoundaryClearanceCm = Frame.RightBoundaryClearanceCm = 0.0f;
    Frame.EffectiveHorizontalGain = 1.0f;
    ResetTrackingHistoryInternal();
}

void UVRMovementComponent::UseManualMovement()
{
    if (MovementMode == EVRMovementMode::Manual) { return; }
    ResetTrackingHistoryInternal();
    MovementMode = EVRMovementMode::Manual;
    bAdaptiveReady = false;
    Calibration = nullptr;
    Frame.MovementMode = MovementMode;
    Frame.bAdaptiveReady = false;
    Frame.bOutsideCalibratedSquare = false;
    Frame.HeadBoundaryClearanceCm = Frame.LeftBoundaryClearanceCm = Frame.RightBoundaryClearanceCm = 0.0f;
    Frame.EffectiveHorizontalGain = 1.0f;
    if (IsValid(Rotation.Get())) { Rotation->SetAdaptiveLock(false); }
}


bool UVRMovementComponent::SetCalibrationEditing(bool bEditing)
{
    if (bEditing && !CanCalibrate()) { return false; }
    if (bCalibrationEditing == bEditing) { return true; }
    if (bEditing) { UseManualMovement(); }
    bCalibrationEditing = bEditing;
    ResetTrackingHistoryInternal();
    if (IsValid(Rotation.Get()))
    {
        Rotation->SetAdaptiveLock(bEditing || MovementMode == EVRMovementMode::AdaptiveRoomScale);
    }
    return true;
}

bool UVRMovementComponent::GetCalibrationTracking(FTransform& OutOrigin, FVector& OutHead) const
{
    if (!CanCalibrate()) { return false; }
    OutOrigin = Origin->GetComponentTransform();
    return ReadHeadPosition(OutOrigin, OutHead);
}

bool UVRMovementComponent::GetCalibrationRay(EVRControllerHand Hand, USceneComponent* Aim,
    FVector& OutStart, FVector& OutDirection) const
{
    if (!CanCalibrate() || !bCalibrationEditing) { return false; }
    const bool bLeft = Hand == EVRControllerHand::Left;
    if (!(bLeft ? bExternalLeftAvailable : bExternalRightAvailable)) { return false; }
    USceneComponent* Controller = bLeft ? Left.Get() : Right.Get();
    const FTransform T = Origin->GetComponentTransform();
    FVector Raw;
    if (!ReadHandPosition(Controller, T, Raw)) { return false; }
    if (!IsValid(Aim)) { Aim = Controller; }
    if (Aim != Controller && !Aim->IsAttachedTo(Origin.Get())) { return false; }
    OutStart = T.InverseTransformPosition(Aim->GetComponentLocation());
    OutDirection = T.InverseTransformVectorNoScale(Aim->GetForwardVector()).GetSafeNormal();
    return !OutStart.ContainsNaN() && !OutDirection.ContainsNaN() && !OutDirection.IsNearlyZero();
}
