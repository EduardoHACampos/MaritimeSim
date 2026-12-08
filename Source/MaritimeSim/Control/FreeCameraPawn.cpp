// MaritimeSim - free-flying observer camera (not part of the simulation).

#include "Control/FreeCameraPawn.h"
#include "UI/MaritimeHud.h"
#include "Control/PawnSwitch.h"
#include "Components/SphereComponent.h"
#include "Components/StaticMeshComponent.h"
#include "GameFramework/FloatingPawnMovement.h"
#include "GameFramework/PlayerController.h"
#include "Engine/Engine.h"
#include "Engine/LocalPlayer.h"
#include "EnhancedInputComponent.h"
#include "EnhancedInputSubsystems.h"
#include "InputMappingContext.h"
#include "InputAction.h"
#include "InputActionValue.h"

AFreeCameraPawn::AFreeCameraPawn()
{
	PrimaryActorTick.bCanEverTick = true;

	// A ghost: no collision (goes through ships and the seabed), nothing drawn.
	if (USphereComponent* Sphere = GetCollisionComponent())
	{
		Sphere->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	}
	if (UStaticMeshComponent* Visual = GetMeshComponent())
	{
		// The DefaultPawn's sphere mesh collides as a pawn on its own. Hidden, it still did: parked in the water ahead of
		// the ship, it was an immovable ball the bow ran onto at 6 kn - a 4.9 million kg m/s push down on the bow, and the
		// ship dived and capsized (playtest monkey, stage 21, seed 3 at 65 s).
		Visual->SetVisibility(false);
		Visual->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		Visual->SetCollisionResponseToAllChannels(ECR_Ignore);
		Visual->SetGenerateOverlapEvents(false);
		Visual->SetCanEverAffectNavigation(false);
	}
	if (UFloatingPawnMovement* Movement = Cast<UFloatingPawnMovement>(GetMovementComponent()))
	{
		Movement->MaxSpeed = 3000.0f;		// 30 m/s: cross the scene quickly
		Movement->Acceleration = 6000.0f;
		Movement->Deceleration = 8000.0f;
	}
}

void AFreeCameraPawn::SetupPlayerInputComponent(UInputComponent* PlayerInputComponent)
{
	// The parent binds the classic WASD / Q-E / mouse movement.
	Super::SetupPlayerInputComponent(PlayerInputComponent);

	if (!InputContext)
	{
		InputContext = NewObject<UInputMappingContext>(this, TEXT("IMC_FreeCamera"));
		ReturnAction = NewObject<UInputAction>(this, TEXT("IA_FreeCameraReturn"));
		ReturnAction->ValueType = EInputActionValueType::Boolean;
		InputContext->MapKey(ReturnAction, EKeys::Insert);
	}
	if (const APlayerController* PC = Cast<APlayerController>(GetController()))
	{
		if (UEnhancedInputLocalPlayerSubsystem* Subsystem = ULocalPlayer::GetSubsystem<UEnhancedInputLocalPlayerSubsystem>(PC->GetLocalPlayer()))
		{
			Subsystem->AddMappingContext(InputContext, 0);
		}
	}
	if (UEnhancedInputComponent* Input = Cast<UEnhancedInputComponent>(PlayerInputComponent))
	{
		Input->BindAction(ReturnAction, ETriggerEvent::Started, this, &AFreeCameraPawn::OnReturn);
	}
}

void AFreeCameraPawn::OnReturn(const FInputActionValue& Value)
{
	MaritimeControl::ToggleFreeCamera(this, InputContext);
}

void AFreeCameraPawn::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	if (GEngine && IsLocallyControlled())
	{
		UMaritimeHudSubsystem::Line(this, 1000, 0.0f, FColor::Orange,
			TEXT("FREE CAMERA (not realistic)  -  WASD move, Q/E down/up, mouse look  -  Insert: back to the vehicle"));
	}
}
