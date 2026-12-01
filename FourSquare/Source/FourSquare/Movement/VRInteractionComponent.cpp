#include "VRInteractionComponent.h"

#include "VRMovementComponent.h"
#include "Components/SceneComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Components/WidgetComponent.h"
#include "Components/WidgetInteractionComponent.h"
#include "Engine/StaticMesh.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "InputCoreTypes.h"
#include "Materials/MaterialInterface.h"
#include "MotionControllerComponent.h"
#include "UObject/ConstructorHelpers.h"

UVRInteractionComponent::UVRInteractionComponent()
{
    PrimaryComponentTick.bCanEverTick = true;
    PrimaryComponentTick.bStartWithTickEnabled = false;
    PrimaryComponentTick.TickGroup = TG_PostUpdateWork;
    SetIsReplicatedByDefault(false);

    static ConstructorHelpers::FObjectFinder<UStaticMesh> Cube(TEXT("/Engine/BasicShapes/Cube.Cube"));
    static ConstructorHelpers::FObjectFinder<UStaticMesh> Sphere(TEXT("/Engine/BasicShapes/Sphere.Sphere"));
    CubeMesh = Cube.Object;
    SphereMesh = Sphere.Object;
}

bool UVRInteractionComponent::IsLocalPlayerPawn() const
{
    const APawn* Pawn = Cast<APawn>(GetOwner());
    const APlayerController* PC = Pawn ? Cast<APlayerController>(Pawn->GetController()) : nullptr;
    return IsValid(PC) && PC->IsLocalController() && Pawn->IsLocallyControlled();
}

bool UVRInteractionComponent::CanUseUI() const
{
    return bInitialized && !bShuttingDown && IsLocalPlayerPawn() &&
        (!IsValid(Movement.Get()) || !Movement->IsCalibrationEditing());
}

bool UVRInteractionComponent::HasTracking(const FVRUIPointer& Pointer) const
{
    if (!IsValid(Pointer.Aim.Get())) { return false; }
    if (!bRequireControllerTracking) { return true; }
    return IsValid(Pointer.TrackedController.Get()) && Pointer.TrackedController->IsTracked();
}

bool UVRInteractionComponent::InitializeUIInteraction(USceneComponent* LeftAim, USceneComponent* RightAim)
{
    if (!IsInGameThread() || bShuttingDown || !IsLocalPlayerPawn() ||
        !IsValid(LeftAim) || !IsValid(RightAim) || LeftAim == RightAim ||
        LeftAim->GetOwner() != GetOwner() || RightAim->GetOwner() != GetOwner() ||
        !LeftAim->IsRegistered() || !RightAim->IsRegistered())
    {
        UE_LOG(LogTemp, Warning, TEXT("VR UI: initialization needs a locally possessed Pawn and two registered aim components."));
        return false;
    }

    if (bInitialized && LeftPointer.Aim == LeftAim && RightPointer.Aim == RightAim &&
        IsValid(LeftPointer.Interaction.Get()) && IsValid(RightPointer.Interaction.Get()))
    {
        return true;
    }

    SetUIPointersEnabled(false);
    DestroyPointer(LeftPointer);
    DestroyPointer(RightPointer);
    bInitialized = false;
    SetComponentTickEnabled(false);

    Movement = GetOwner()->FindComponentByClass<UVRMovementComponent>();
    if (!CreatePointer(LeftPointer, LeftAim, 0) || !CreatePointer(RightPointer, RightAim, 1))
    {
        DestroyPointer(LeftPointer);
        DestroyPointer(RightPointer);
        return false;
    }

    bInitialized = true;
    SetComponentTickEnabled(true);
    return true;
}

UStaticMeshComponent* UVRInteractionComponent::CreateVisual(USceneComponent* Aim, UStaticMesh* Mesh)
{
    if (!IsValid(Mesh)) { return nullptr; }
    UStaticMeshComponent* Visual = NewObject<UStaticMeshComponent>(GetOwner(), NAME_None, RF_Transient);
    if (!Visual) { return nullptr; }
    Visual->SetMobility(EComponentMobility::Movable);
    Visual->SetStaticMesh(Mesh);
    Visual->SetCollisionEnabled(ECollisionEnabled::NoCollision);
    Visual->SetGenerateOverlapEvents(false);
    Visual->SetCastShadow(false);
    Visual->SetIsReplicated(false);
    Visual->SetVisibility(false);
    Visual->SetupAttachment(Aim);
    if (LaserMaterial) { Visual->SetMaterial(0, LaserMaterial); }
    Visual->RegisterComponent();
    return Visual;
}

bool UVRInteractionComponent::CreatePointer(FVRUIPointer& Pointer, USceneComponent* Aim, int32 Index)
{
    Pointer.Aim = Aim;
    for (USceneComponent* Parent = Aim; IsValid(Parent); Parent = Parent->GetAttachParent())
    {
        if (UMotionControllerComponent* MC = Cast<UMotionControllerComponent>(Parent))
        {
            Pointer.TrackedController = MC;
            break;
        }
    }
    if (bRequireControllerTracking && !Pointer.TrackedController)
    {
        UE_LOG(LogTemp, Warning, TEXT("VR UI: aim %s has no motion-controller ancestor. Check your aim reference."), *GetNameSafe(Aim));
        return false;
    }

    UWidgetInteractionComponent* Interaction = NewObject<UWidgetInteractionComponent>(GetOwner(), NAME_None, RF_Transient);
    if (!Interaction) { return false; }
    Pointer.Interaction = Interaction;
    Interaction->SetupAttachment(Aim);
    Interaction->SetRelativeTransform(FTransform::Identity);
    Interaction->SetAutoActivate(false);
    Interaction->SetIsReplicated(false);
    Interaction->InteractionSource = EWidgetInteractionSource::World;
    Interaction->InteractionDistance = FMath::Max(1.0f, InteractionDistanceCm);
    Interaction->TraceChannel = TraceChannel;
    Interaction->VirtualUserIndex = FMath::Max(0, VirtualUserIndex);
    Interaction->PointerIndex = Index;
    Interaction->bEnableHitTesting = true;
    Interaction->bShowDebug = false;
    Interaction->PrimaryComponentTick.TickGroup = TG_PostUpdateWork;
    Interaction->RegisterComponent();
    Interaction->SetComponentTickEnabled(false);

    // Trace after the tracked pose and locomotion origin are updated; visuals after trace.
    if (Pointer.TrackedController) { Interaction->AddTickPrerequisiteComponent(Pointer.TrackedController.Get()); }
    if (Movement) { Interaction->AddTickPrerequisiteComponent(Movement.Get()); }
    AddTickPrerequisiteComponent(Interaction);

    Pointer.Laser = CreateVisual(Aim, CubeMesh.Get());
    Pointer.Marker = CreateVisual(Aim, SphereMesh.Get());
    if (!Pointer.Laser || !Pointer.Marker)
    {
        UE_LOG(LogTemp, Warning, TEXT("VR UI: could not create laser/marker meshes; check Engine basic shapes."));
        return false;
    }
    return true;
}

void UVRInteractionComponent::ReleaseClick(FVRUIPointer& Pointer)
{
    if (!Pointer.bPressed) { return; }
    Pointer.bPressed = false; // Slate callbacks can synchronously close the menu.
    if (IsValid(Pointer.Interaction.Get()))
    {
        Pointer.Interaction->ReleasePointerKey(EKeys::LeftMouseButton);
    }
}

void UVRInteractionComponent::HideVisuals(FVRUIPointer& Pointer)
{
    if (IsValid(Pointer.Laser.Get())) { Pointer.Laser->SetVisibility(false); }
    if (IsValid(Pointer.Marker.Get())) { Pointer.Marker->SetVisibility(false); }
}

void UVRInteractionComponent::SetPointerActive(FVRUIPointer& Pointer, bool bActive)
{
    if (!IsValid(Pointer.Interaction.Get()))
    {
        Pointer.bActive = false;
        Pointer.bPressed = false;
        Pointer.bHoverSampleReady = false;
        HideVisuals(Pointer);
        return;
    }
    if (Pointer.bActive == bActive) { return; }

    Pointer.bActive = bActive;
    Pointer.bHoverSampleReady = false;
    if (bActive)
    {
        Pointer.Interaction->Activate(true);
        Pointer.Interaction->SetComponentTickEnabled(true);
    }
    else
    {
        ReleaseClick(Pointer);
        // A widget callback may have destroyed this component during ReleasePointerKey.
        if (IsValid(Pointer.Interaction.Get()) && !Pointer.bActive)
        {
            Pointer.Interaction->Deactivate();
            Pointer.Interaction->SetComponentTickEnabled(false);
        }
        if (!Pointer.bActive) { HideVisuals(Pointer); }
    }
}

void UVRInteractionComponent::DestroyPointer(FVRUIPointer& Pointer)
{
    SetPointerActive(Pointer, false);
    ReleaseClick(Pointer);
    if (IsValid(Pointer.Interaction.Get()))
    {
        RemoveTickPrerequisiteComponent(Pointer.Interaction.Get());
        Pointer.Interaction->DestroyComponent();
    }
    if (IsValid(Pointer.Laser.Get())) { Pointer.Laser->DestroyComponent(); }
    if (IsValid(Pointer.Marker.Get())) { Pointer.Marker->DestroyComponent(); }
    Pointer = FVRUIPointer();
}

void UVRInteractionComponent::SetUIPointersEnabled(bool bInEnabled)
{
    bEnabled = bInEnabled && CanUseUI();
    if (bInEnabled && !bEnabled)
    {
        UE_LOG(LogTemp, Warning, TEXT("VR UI: cannot enable pointers before local initialization or while calibrating."));
    }
    SetPointerActive(LeftPointer, bEnabled && HasTracking(LeftPointer));
    SetPointerActive(RightPointer, bEnabled && HasTracking(RightPointer));
}

bool UVRInteractionComponent::AreUIPointersEnabled() const
{
    return bEnabled && CanUseUI();
}

FVRUIPointer& UVRInteractionComponent::SelectPointer(EVRControllerHand Hand)
{
    return Hand == EVRControllerHand::Left ? LeftPointer : RightPointer;
}

const FVRUIPointer& UVRInteractionComponent::SelectPointer(EVRControllerHand Hand) const
{
    return Hand == EVRControllerHand::Left ? LeftPointer : RightPointer;
}

void UVRInteractionComponent::SetUIClick(EVRControllerHand Hand, bool bPressed)
{
    FVRUIPointer& Pointer = SelectPointer(Hand);
    if (!bPressed)
    {
        ReleaseClick(Pointer);
        return;
    }

    if (!AreUIPointersEnabled() || !Pointer.bActive || !HasTracking(Pointer) ||
        !Pointer.bHoverSampleReady || Pointer.bPressed || !IsValid(Pointer.Interaction.Get()) ||
        !Pointer.Interaction->IsOverHitTestVisibleWidget())
    {
        return;
    }

    // Both can hover, but only one hand holds a Slate mouse button at a time.
    if (LeftPointer.bPressed || RightPointer.bPressed) { return; }

    Pointer.bPressed = true;
    Pointer.Interaction->PressPointerKey(EKeys::LeftMouseButton);
}

void UVRInteractionComponent::ScrollUI(EVRControllerHand Hand, float ScrollDelta)
{
    if (!FMath::IsFinite(ScrollDelta) || FMath::IsNearlyZero(ScrollDelta) || !IsPointerOverUI(Hand)) { return; }
    SelectPointer(Hand).Interaction->ScrollWheel(ScrollDelta);
}

bool UVRInteractionComponent::IsPointerOverUI(EVRControllerHand Hand) const
{
    const FVRUIPointer& Pointer = SelectPointer(Hand);
    return AreUIPointersEnabled() && Pointer.bActive && Pointer.bHoverSampleReady && HasTracking(Pointer) &&
        IsValid(Pointer.Interaction.Get()) && Pointer.Interaction->IsOverHitTestVisibleWidget();
}

UWidgetComponent* UVRInteractionComponent::GetHoveredUI(EVRControllerHand Hand) const
{
    return IsPointerOverUI(Hand) ? SelectPointer(Hand).Interaction->GetHoveredWidgetComponent() : nullptr;
}

UWidgetInteractionComponent* UVRInteractionComponent::GetWidgetInteraction(EVRControllerHand Hand) const
{
    return SelectPointer(Hand).Interaction.Get();
}

void UVRInteractionComponent::UpdatePointer(FVRUIPointer& Pointer)
{
    const bool bShouldBeActive = AreUIPointersEnabled() && HasTracking(Pointer);
    if (Pointer.bActive != bShouldBeActive)
    {
        SetPointerActive(Pointer, bShouldBeActive);
        // New activation: wait until the interaction component has ticked before using its hit.
        return;
    }
    if (!Pointer.bActive || !IsValid(Pointer.Interaction.Get())) { HideVisuals(Pointer); return; }
    if (!IsValid(Pointer.Laser.Get()) || !IsValid(Pointer.Marker.Get())) { return; }

    Pointer.bHoverSampleReady = true;
    const FVector Start = Pointer.Interaction->GetComponentLocation();
    const FVector Direction = Pointer.Interaction->GetForwardVector();
    const FHitResult& Hit = Pointer.Interaction->GetLastHitResult();
    const bool bHitWidget = IsValid(Pointer.Interaction->GetHoveredWidgetComponent()) && Hit.bBlockingHit;
    const bool bHover = bHitWidget && Pointer.Interaction->IsOverInteractableWidget();

    const float MaxDistance = FMath::Max(1.0f, InteractionDistanceCm);
    const float MissLength = FMath::Clamp(NoHitLaserLengthCm, 1.0f, MaxDistance);
    FVector End = Start + Direction * MissLength;
    if (bHitWidget) { End = Hit.ImpactPoint; }
    else if (Hit.bBlockingHit && FVector::DistSquared(Start, Hit.ImpactPoint) < FMath::Square(MissLength))
    {
        End = Hit.ImpactPoint;
    }

    const FVector Delta = End - Start;
    const double Length = Delta.Size();
    if (Start.ContainsNaN() || End.ContainsNaN() || Length < 0.1 || (!bHitWidget && !bShowLaserWhenNoHit))
    {
        HideVisuals(Pointer);
        return;
    }

    // Engine basic cube/sphere are 100 units across. Scale in world space, independent of aim scale.
    const float Thickness = FMath::Max(0.05f, LaserThicknessCm) / 100.0f;
    Pointer.Laser->SetWorldTransform(FTransform(Delta.Rotation(), (Start + End) * 0.5,
        FVector(Length / 100.0, Thickness, Thickness)));
    UMaterialInterface* DesiredMaterial = bHover && HoverMaterial ? HoverMaterial.Get() : LaserMaterial.Get();
    // Resolve the mesh default so an unset material does not dirty the render state each frame.
    UMaterialInterface* LaserDesired = DesiredMaterial ? DesiredMaterial : CubeMesh->GetMaterial(0);
    if (Pointer.Laser->GetMaterial(0) != LaserDesired)
    {
        Pointer.Laser->SetMaterial(0, LaserDesired);
    }
    Pointer.Laser->SetVisibility(true);

    Pointer.Marker->SetVisibility(bHitWidget);
    if (bHitWidget)
    {
        const float Diameter = FMath::Max(0.1f, MarkerDiameterCm);
        const FVector MarkerLocation = End - Delta.GetSafeNormal() * (Diameter * 0.5f + 0.1f);
        Pointer.Marker->SetWorldTransform(FTransform(FQuat::Identity, MarkerLocation, FVector(Diameter / 100.0f)));
        UMaterialInterface* MarkerDesired = DesiredMaterial ? DesiredMaterial : SphereMesh->GetMaterial(0);
        if (Pointer.Marker->GetMaterial(0) != MarkerDesired)
        {
            Pointer.Marker->SetMaterial(0, MarkerDesired);
        }
    }
}

void UVRInteractionComponent::TickComponent(float DeltaTime, ELevelTick TickType,
    FActorComponentTickFunction* ThisTickFunction)
{
    Super::TickComponent(DeltaTime, TickType, ThisTickFunction);
    if (!bEnabled) { return; }
    if (!CanUseUI())
    {
        SetUIPointersEnabled(false);
        return;
    }
    UpdatePointer(LeftPointer);
    if (bEnabled && !bShuttingDown) { UpdatePointer(RightPointer); }
}

void UVRInteractionComponent::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
    bShuttingDown = true;
    SetUIPointersEnabled(false);
    DestroyPointer(LeftPointer);
    DestroyPointer(RightPointer);
    bInitialized = false;
    SetComponentTickEnabled(false);
    Super::EndPlay(EndPlayReason);
}