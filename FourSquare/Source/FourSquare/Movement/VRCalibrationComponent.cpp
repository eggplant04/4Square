#include "VRCalibrationComponent.h"
#include "VRMovementComponent.h"
#include "Components/SceneComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/Actor.h"
#include "IXRTrackingSystem.h"
#include "Materials/MaterialInterface.h"
#include "UObject/ConstructorHelpers.h"
#include "DrawDebugHelpers.h"

namespace
{
    FQuat YawQuat(double Degrees) { return FQuat(FVector::UpVector, FMath::DegreesToRadians(Degrees)); }
    FVector Flat(FVector V) { V.Z = 0; return V; }
    const FVector Signs[4] = { FVector(-1,-1,0), FVector(1,-1,0), FVector(1,1,0), FVector(-1,1,0) };
    bool ValidCourt(const FVector& Center, float Yaw, float Size)
    {
        return !Center.ContainsNaN() && FMath::IsFinite(Yaw) && FMath::IsFinite(Size) && Size > 0;
    }
}

bool FVRCalibrationResult::BuildOriginTransform(const FVector& RawHead, FTransform& OutOrigin) const
{
    if (Status != EVRCalibrationStatus::Ready || RawHead.ContainsNaN() || PhysicalCenter.ContainsNaN() ||
        !ValidCourt(CourtCenter, CourtYaw, CourtSizeCm) || !FMath::IsFinite(PhysicalYaw) ||
        !FMath::IsFinite(HorizontalGain) || HorizontalGain < 1.0f) {
        return false;
    }
    const FQuat R = YawQuat(CourtYaw - PhysicalYaw);
    FVector Offset = RawHead - PhysicalCenter;
    Offset.X *= HorizontalGain;
    Offset.Y *= HorizontalGain;
    const FVector DesiredHead = CourtCenter + R.RotateVector(Offset);
    OutOrigin = FTransform(R, DesiredHead - R.RotateVector(RawHead), FVector::OneVector);
    return !OutOrigin.ContainsNaN();
}

bool FVRCalibrationResult::IsInsideActiveSquare(const FVector& RawPosition) const
{
    const FVector Local = YawQuat(PhysicalYaw).UnrotateVector(RawPosition - PhysicalCenter);
    const double Half = ActivePhysicalSquareSizeCm * 0.5;
    return !Local.ContainsNaN() && FMath::Abs(Local.X) <= Half && FMath::Abs(Local.Y) <= Half;
}

float FVRCalibrationResult::GetBoundaryClearance(const FVector& RawPosition) const
{
    const FVector Local = YawQuat(PhysicalYaw).UnrotateVector(RawPosition - PhysicalCenter);
    return static_cast<float>(UsableSquareSizeCm * 0.5 - FMath::Max(FMath::Abs(Local.X), FMath::Abs(Local.Y)));
}

UVRCalibrationComponent::UVRCalibrationComponent()
{
    PrimaryComponentTick.bCanEverTick = false;
    SetIsReplicatedByDefault(false);
    static ConstructorHelpers::FObjectFinder<UStaticMesh> Mesh(TEXT("/Engine/BasicShapes/Cube.Cube"));
    CubeMesh = Mesh.Object;
}

UVRMovementComponent* UVRCalibrationComponent::FindMovement() const
{
    return GetOwner() ? GetOwner()->FindComponentByClass<UVRMovementComponent>() : nullptr;
}

void UVRCalibrationComponent::BeginPlay()
{
    Super::BeginPlay();
    Movement = FindMovement();
    if (IsValid(Movement.Get())) { Movement->OnLocomotionUpdated.AddUniqueDynamic(this, &UVRCalibrationComponent::UpdateCalibrationFrame); }
}

void UVRCalibrationComponent::EndPlay(const EEndPlayReason::Type Reason)
{
    if (IsValid(Movement.Get()))
    {
        Movement->OnLocomotionUpdated.RemoveDynamic(this, &UVRCalibrationComponent::UpdateCalibrationFrame);
        if (bEditing) { Movement->SetCalibrationEditing(false); }
    }
    bEditing = false;
    DestroyVisuals();
    Super::EndPlay(Reason);
}

EVRCalibrationStatus UVRCalibrationComponent::CheckTrackingSpace() const
{
    if (!IsInGameThread() || !GEngine || !GEngine->XRSystem.IsValid()) { return EVRCalibrationStatus::NoXRTracking; }
    IXRTrackingSystem* XR = GEngine->XRSystem.Get();
    if (!XR->HasValidTrackingPosition()) { return EVRCalibrationStatus::NoXRTracking; }
    // Stage supplies a floor reference only; no bounds query is made.
    if (XR->GetTrackingOrigin() != EHMDTrackingOrigin::Stage) { return EVRCalibrationStatus::RequiresStageOrigin; }
    if (!XR->GetBasePosition().IsNearlyZero(0.001) || !XR->GetBaseOrientation().Equals(FQuat::Identity, 0.0001))
    {
        return EVRCalibrationStatus::RequiresUnmodifiedTrackingOrigin;
    }
    if (!FMath::IsNearlyEqual(XR->GetWorldToMetersScale(), 100.0f, 0.01f)) { return EVRCalibrationStatus::UnsupportedWorldScale; }
    return EVRCalibrationStatus::Ready;
}

bool UVRCalibrationComponent::BeginCustomCalibration(FVector CourtFloorCenter, float CourtYawDegrees, float CourtSizeCm,
    USceneComponent* LeftAim, USceneComponent* RightAim, EVRCalibrationStatus& OutStatus)
{
    OutStatus = EVRCalibrationStatus::InvalidCourt;
    if (!ValidCourt(CourtFloorCenter, CourtYawDegrees, CourtSizeCm)) { return false; }
    OutStatus = EVRCalibrationStatus::MovementNotReady;
    if (bEditing || !IsValid(Movement.Get()) || !Movement->CanCalibrate() || !IsValid(CubeMesh.Get())) { return false; }
    OutStatus = CheckTrackingSpace();
    if (OutStatus != EVRCalibrationStatus::Ready) { return false; }
    FVector Head; FTransform Origin;
    if (!Movement->GetCalibrationTracking(Origin, Head)) { OutStatus = EVRCalibrationStatus::NoXRTracking; return false; }
    if (!Movement->SetCalibrationEditing(true)) { OutStatus = EVRCalibrationStatus::MovementNotReady; return false; }
    PendingCourtCenter = CourtFloorCenter;
    PendingCourtYaw = FRotator::NormalizeAxis(CourtYawDegrees);
    PendingCourtSize = CourtSizeCm;
    AimLeft = LeftAim; AimRight = RightAim;
    EditCenter = Flat(Head);
    EditYaw = 0;
    const float MinSize = FMath::Max(10.0f, MinSquareSizeCm);
    EditSize = FMath::Clamp(InitialSquareSizeCm, MinSize, FMath::Max(MinSize, MaxSquareSizeCm));
    bEditing = true;
    EndInteraction();
    CreateVisuals();
    UpdateVisuals(Origin);
    OnCalibrationEditingChanged.Broadcast(true);
    return true;
}

FVector UVRCalibrationComponent::Corner(int32 Index) const
{
    return EditCenter + YawQuat(EditYaw).RotateVector(Signs[Index] * (EditSize * 0.5));
}

int32 UVRCalibrationComponent::PickCorner(const FVector& Hit) const
{
    int32 Best = INDEX_NONE;
    double Dist = FMath::Square(static_cast<double>(FMath::Clamp(CornerPickRadiusCm, 2.0f, EditSize * 0.4f)));
    for (int32 I = 0; I < 4; ++I)
    {
        const double D = FVector::DistSquared2D(Hit, Corner(I));
        if (D <= Dist) { Dist = D; Best = I; }
    }
    return Best;
}

bool UVRCalibrationComponent::RayFloor(EVRControllerHand Hand, FVector& Hit, FVector* Start, FVector* End) const
{
    FVector P, D;
    if (!IsValid(Movement.Get()) || !Movement->GetCalibrationRay(Hand, Hand == EVRControllerHand::Left ? AimLeft.Get() : AimRight.Get(), P, D)) { return false; }
    const double Limit = FMath::Max(10.0f, RayLengthCm);
    if (Start) { *Start = P; }
    if (End) { *End = P + D * Limit; }
    const double PlaneZ = FMath::Max(0.0f, DebugFloorOffsetCm);
    if (D.Z >= -0.001 || P.Z <= PlaneZ) { return false; }
    const double T = (PlaneZ - P.Z) / D.Z;
    if (T < 0 || T > Limit) { return false; }
    Hit = Flat(P + T * D);
    if (End) { *End = P + T * D; }
    return !Hit.ContainsNaN();
}

void UVRCalibrationComponent::SetCalibrationGrip(EVRControllerHand Hand, bool bPressed)
{
    if (!bEditing) { return; }
    if (bPressed) { BeginInteraction(Hand, false); }
    else if (EditingHand == Hand && (Interaction == EVRCalibrationInteraction::Move || Interaction == EVRCalibrationInteraction::Resize)) { EndInteraction(); }
}
void UVRCalibrationComponent::SetCalibrationTrigger(EVRControllerHand Hand, bool bPressed)
{
    if (!bEditing) { return; }
    if (bPressed) { BeginInteraction(Hand, true); }
    else if (EditingHand == Hand && Interaction == EVRCalibrationInteraction::Rotate) { EndInteraction(); }
}
void UVRCalibrationComponent::BeginInteraction(EVRControllerHand Hand, bool bTrigger)
{
    if (Interaction != EVRCalibrationInteraction::None) { return; }
    FVector Hit;
    if (!RayFloor(Hand, Hit)) { return; }
    const int32 I = PickCorner(Hit);
    const FVector Local = YawQuat(EditYaw).UnrotateVector(Hit - EditCenter);
    if (bTrigger && I == INDEX_NONE) { return; }
    if (!bTrigger && I == INDEX_NONE && (FMath::Abs(Local.X) > EditSize * 0.5 || FMath::Abs(Local.Y) > EditSize * 0.5)) { return; }
    EditingHand = Hand; SelectedCorner = I;
    StartHit = Hit; StartCenter = EditCenter; StartSize = EditSize; StartYaw = EditYaw;
    if (bTrigger) { Interaction = EVRCalibrationInteraction::Rotate; }
    else if (I != INDEX_NONE)
    {
        Interaction = EVRCalibrationInteraction::Resize;
        FixedCorner = Corner((I + 2) % 4);
        Diagonal = (Corner(I) - FixedCorner).GetSafeNormal();
    }
    else { Interaction = EVRCalibrationInteraction::Move; }
}
void UVRCalibrationComponent::EndInteraction()
{
    Interaction = EVRCalibrationInteraction::None; SelectedCorner = INDEX_NONE;
}
void UVRCalibrationComponent::UpdateInteraction()
{
    if (Interaction == EVRCalibrationInteraction::None) { return; }
    FVector Hit;
    if (!RayFloor(EditingHand, Hit)) { EndInteraction(); return; }
    if (Interaction == EVRCalibrationInteraction::Move) { EditCenter = Flat(StartCenter + Hit - StartHit); }
    else if (Interaction == EVRCalibrationInteraction::Resize)
    {
        // Project onto the original diagonal, keeping orientation and opposite corner fixed.
        const double Root2 = FMath::Sqrt(2.0);
        const double MinSize = FMath::Max(10.0f, MinSquareSizeCm);
        const double MaxSize = FMath::Max(MinSize, static_cast<double>(MaxSquareSizeCm));
        EditSize = static_cast<float>(FMath::Clamp(StartSize + FVector::DotProduct(Hit - StartHit, Diagonal) / Root2, MinSize, MaxSize));
        EditCenter = Flat(FixedCorner + Diagonal * (EditSize / Root2));
    }
    else if (Interaction == EVRCalibrationInteraction::Rotate)
    {
        const FVector A = StartHit - StartCenter, B = Hit - StartCenter;
        if (B.SizeSquared2D() < 4.0 || A.SizeSquared2D() < 4.0) { return; }
        const double Delta = FMath::Atan2(A.X * B.Y - A.Y * B.X, A.X * B.X + A.Y * B.Y);
        EditYaw = FRotator::NormalizeAxis(StartYaw + FMath::RadiansToDegrees(Delta));
    }
}

float UVRCalibrationComponent::GetPreviewHorizontalGain() const
{
    return EditSize > 0 ? FMath::Max(1.0f, PendingCourtSize / EditSize) : 1.0f;
}
FVRCalibrationResult UVRCalibrationComponent::PreviewCalibration(FVector CourtFloorCenter, float CourtYawDegrees, float CourtSizeCm) const
{
    FVRCalibrationResult R;
    if (!bEditing) { R.Status = EVRCalibrationStatus::NotEditing; return R; }
    if (!ValidCourt(CourtFloorCenter, CourtYawDegrees, CourtSizeCm)) { R.Status = EVRCalibrationStatus::InvalidCourt; return R; }
    R.Status = CheckTrackingSpace();
    if (R.Status != EVRCalibrationStatus::Ready) { return R; }
    if (!IsValid(Movement.Get()) || !Movement->CanCalibrate()) { R.Status = EVRCalibrationStatus::MovementNotReady; return R; }
    R.CourtCenter = CourtFloorCenter; R.CourtYaw = FRotator::NormalizeAxis(CourtYawDegrees); R.CourtSizeCm = CourtSizeCm;
    R.PhysicalCenter = EditCenter; R.PhysicalYaw = EditYaw;
    R.UsableSquareSizeCm = EditSize; R.BoundarySizeCm = FVector2D(EditSize, EditSize);
    // User selects an already-safe square. No hidden margin is subtracted.
    R.SafetyMarginCm = 0;
    if (!FMath::IsFinite(EditSize) || EditSize <= 0) { R.Status = EVRCalibrationStatus::InsufficientSpace; return R; }
    R.ActivePhysicalSquareSizeCm = FMath::Min(EditSize, CourtSizeCm);
    R.HorizontalGain = FMath::Max(1.0f, CourtSizeCm / EditSize);
    if (R.HorizontalGain > UVRMovementSettings::GetMovementSettings().MaxAdaptiveSensitivity + KINDA_SMALL_NUMBER)
    {
        R.Status = EVRCalibrationStatus::GainTooHigh; return R;
    }
    FVector Head; FTransform Origin;
    if (!Movement->GetCalibrationTracking(Origin, Head)) { R.Status = EVRCalibrationStatus::NoXRTracking; return R; }
    if (!R.IsInsideActiveSquare(Head)) { R.Status = EVRCalibrationStatus::HeadOutsideSquare; }
    return R;
}

bool UVRCalibrationComponent::CalibrateCourt(FVector CourtFloorCenter, float CourtYawDegrees, float CourtSizeCm, FVRCalibrationResult& OutResult)
{
    OutResult = PreviewCalibration(CourtFloorCenter, CourtYawDegrees, CourtSizeCm);
    if (OutResult.Status != EVRCalibrationStatus::Ready) { return false; }
    if (!Movement->ActivateAdaptiveCalibration(this, OutResult)) { OutResult.Status = EVRCalibrationStatus::ActivationFailed; return false; }
    ActiveResult = OutResult;
    UE_LOG(LogTemp, Display, TEXT("Custom calibration: Center=%s Yaw=%.2f Side=%.2f Gain=%.3f"), *EditCenter.ToString(), EditYaw, EditSize, OutResult.HorizontalGain);
    EndEditing();
    return true;
}
bool UVRCalibrationComponent::FinishCustomCalibration(FVRCalibrationResult& OutResult)
{
    return CalibrateCourt(PendingCourtCenter, PendingCourtYaw, PendingCourtSize, OutResult);
}
void UVRCalibrationComponent::EndEditing()
{
    if (!bEditing) { return; }
    bEditing = false;
    EndInteraction(); DestroyVisuals(); AimLeft = nullptr; AimRight = nullptr;
    if (IsValid(Movement.Get())) { Movement->SetCalibrationEditing(false); }
    OnCalibrationEditingChanged.Broadcast(false);
}
void UVRCalibrationComponent::CancelCustomCalibration() { EndEditing(); }
void UVRCalibrationComponent::NotifyTrackingSpaceChanged()
{
    CancelCustomCalibration();
    if (UVRMovementComponent* M = FindMovement()) { M->ResetTrackingHistory(); }
}
bool UVRCalibrationComponent::IsRuntimeAlignmentValid(bool /*bCheckBounds*/) const
{
    return ActiveResult.Status == EVRCalibrationStatus::Ready && CheckTrackingSpace() == EVRCalibrationStatus::Ready;
}
bool UVRCalibrationComponent::BuildOriginTransform(const FVector& RawHead, FTransform& OutOrigin) const
{
    return ActiveResult.BuildOriginTransform(RawHead, OutOrigin);
}

void UVRCalibrationComponent::CreateVisuals()
{
    DestroyVisuals();
    // Four edges, four corner handles, centre marker, two pointer beams, four inner edges.
    for (int32 I = 0; I < 15; ++I)
    {
        UStaticMeshComponent* C = NewObject<UStaticMeshComponent>(GetOwner(), NAME_None, RF_Transient);
        C->SetMobility(EComponentMobility::Movable);
        C->SetStaticMesh(CubeMesh.Get());
        C->SetCollisionEnabled(ECollisionEnabled::NoCollision);
        C->SetGenerateOverlapEvents(false); C->SetCastShadow(false);
        C->SetIsReplicated(false);
        if (SquareMaterial) { C->SetMaterial(0, SquareMaterial.Get()); }
        C->RegisterComponent();
        Visuals.Add(C);
    }
}
void UVRCalibrationComponent::DestroyVisuals()
{
    for (UStaticMeshComponent* C : Visuals) { if (IsValid(C)) { C->DestroyComponent(); } }
    Visuals.Reset();
}
void UVRCalibrationComponent::UpdateVisuals(const FTransform& Origin)
{
    if (Visuals.Num() != 15) { return; }
    const double Lift = FMath::Max(0.0f, DebugFloorOffsetCm);
    const double Width = FMath::Max(0.5f, DebugLineThickness);
    const auto WorldPoint = [&](FVector P) { P.Z += Lift; return Origin.TransformPosition(P); };
    const auto Bar = [&](int32 I, FVector A, FVector B, double Thickness)
        {
            UStaticMeshComponent* C = Visuals[I].Get();
            if (!IsValid(C)) { return; }
            const FVector Delta = B - A;
            if (Delta.IsNearlyZero()) { C->SetVisibility(false); return; }
            C->SetVisibility(true);
            C->SetWorldTransform(FTransform(Delta.Rotation(), (A + B) * 0.5, FVector(Delta.Size(), Thickness, Thickness) / 100.0));
        };
    FVector Hits[2]; bool bHits[2] = { false,false };
    for (int32 H = 0; H < 2; ++H)
    {
        FVector Start, End;
        bHits[H] = RayFloor(H == 0 ? EVRControllerHand::Left : EVRControllerHand::Right, Hits[H], &Start, &End);
        if (bHits[H]) { Bar(9 + H, Origin.TransformPosition(Start), Origin.TransformPosition(End), 0.7); }
        else { Visuals[9 + H]->SetVisibility(false); }
    }
    for (int32 I = 0; I < 4; ++I)
    {
        Bar(I, WorldPoint(Corner(I)), WorldPoint(Corner((I + 1) % 4)), Width);
        UStaticMeshComponent* Handle = Visuals[4 + I].Get();
        const bool bHighlight = SelectedCorner == I || (bHits[0] && PickCorner(Hits[0]) == I) || (bHits[1] && PickCorner(Hits[1]) == I);
        const double Size = bHighlight ? 10.0 : 7.0;
        Handle->SetWorldTransform(FTransform(Origin.GetRotation() * YawQuat(EditYaw), WorldPoint(Corner(I)), FVector(Size, Size, 2.5) / 100.0));
        Handle->SetMaterial(0, bHighlight && HighlightMaterial ? HighlightMaterial.Get() : (SquareMaterial ? SquareMaterial.Get() : CubeMesh->GetMaterial(0)));
        const double Active = FMath::Min(EditSize, PendingCourtSize);
        if (Active + 0.1 < EditSize)
        {
            const FVector A = EditCenter + YawQuat(EditYaw).RotateVector(Signs[I] * (Active * 0.5));
            const FVector B = EditCenter + YawQuat(EditYaw).RotateVector(Signs[(I + 1) % 4] * (Active * 0.5));
            Bar(11 + I, WorldPoint(A), WorldPoint(B), Width * 0.5);
        }
        else { Visuals[11 + I]->SetVisibility(false); }
    }
    Visuals[8]->SetWorldTransform(FTransform(Origin.GetRotation(), WorldPoint(EditCenter), FVector(8, 8, 2) / 100.0));
}
void UVRCalibrationComponent::UpdateCalibrationFrame()
{
    if (!IsValid(Movement.Get())) { return; }
    if (bEditing)
    {
        FTransform Origin; FVector Head;
        if (!Movement->IsCalibrationEditing() || CheckTrackingSpace() != EVRCalibrationStatus::Ready ||
            !Movement->GetCalibrationTracking(Origin, Head)) {
            CancelCustomCalibration(); return;
        }
        UpdateInteraction(); UpdateVisuals(Origin);
    }
    else if (bDrawCalibrationDebug && Movement->IsAdaptiveCalibrationReady()) { DrawActiveDebug(); }
}
void UVRCalibrationComponent::DrawActiveDebug()
{
#if ENABLE_DRAW_DEBUG
    const FVRLocomotionFrame Frame = Movement->GetLastLocomotionFrame();
    if (!Frame.bHeadTracked || !Frame.bAdaptiveReady || !GetWorld()) { return; }
    const FVRCalibrationResult& R = ActiveResult;
    const auto DrawSquare = [&](const FTransform& T, FVector Center, float Yaw, float Size, FColor Color, float Lift)
        {
            for (int32 I = 0; I < 4; ++I)
            {
                const FVector A = Center + YawQuat(Yaw).RotateVector(Signs[I] * (Size * 0.5)) + FVector(0, 0, Lift);
                const FVector B = Center + YawQuat(Yaw).RotateVector(Signs[(I + 1) % 4] * (Size * 0.5)) + FVector(0, 0, Lift);
                DrawDebugLine(GetWorld(), T.TransformPosition(A), T.TransformPosition(B), Color, false, 0, 0, DebugLineThickness);
            }
        };
    DrawSquare(Frame.OriginTransform, R.PhysicalCenter, R.PhysicalYaw, R.UsableSquareSizeCm, FColor::Yellow, DebugFloorOffsetCm);
    DrawSquare(Frame.OriginTransform, R.PhysicalCenter, R.PhysicalYaw, R.ActivePhysicalSquareSizeCm, FColor::Green, DebugFloorOffsetCm + 2);
    DrawSquare(FTransform::Identity, R.CourtCenter, R.CourtYaw, R.CourtSizeCm, FColor::White, DebugFloorOffsetCm + 4);
#endif
}
