// MaritimeSim - switching the player between the vehicles in the level.

#include "Control/PawnSwitch.h"
#include "Control/FreeCameraPawn.h"
#include "Network/MaritimePlayerController.h"
#include "Camera/PlayerCameraManager.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "Engine/LocalPlayer.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "EnhancedInputSubsystems.h"
#include "InputMappingContext.h"

void MaritimeControl::PossessNextDrivable(APawn* Current, UInputMappingContext* CurrentContext)
{
	if (!Current)
	{
		return;
	}
	APlayerController* PC = Cast<APlayerController>(Current->GetController());
	if (!PC)
	{
		return;
	}
	// With our player controller the server decides (networked games: only it may hand out vehicles, and it
	// skips the ones other players are driving). The key mappings are swapped when the new pawn arrives.
	if (AMaritimePlayerController* MPC = Cast<AMaritimePlayerController>(PC))
	{
		MPC->RequestNextDrivable();
		return;
	}

	TArray<APawn*> Drivable;
	for (TActorIterator<APawn> It(Current->GetWorld()); It; ++It)
	{
		if (It->Tags.Contains(DrivableTag))
		{
			Drivable.Add(*It);
		}
	}
	if (Drivable.Num() < 2)
	{
		return;
	}
	APawn* Next = Drivable[(Drivable.IndexOfByKey(Current) + 1) % Drivable.Num()];

	if (CurrentContext)
	{
		if (UEnhancedInputLocalPlayerSubsystem* Subsystem = ULocalPlayer::GetSubsystem<UEnhancedInputLocalPlayerSubsystem>(PC->GetLocalPlayer()))
		{
			Subsystem->RemoveMappingContext(CurrentContext);
		}
	}

	// The pawn left behind keeps running (a vessel keeps its throttle and autopilot, the ROV its auto modes),
	// like a real vehicle whose crew stays on watch. Its new controller becomes nobody.
	PC->Possess(Next);
	PC->SetControlRotation(FRotator(-12.0f, Next->GetActorRotation().Yaw, 0.0f));
}

void MaritimeControl::ToggleFreeCamera(APawn* Current, UInputMappingContext* CurrentContext)
{
	APlayerController* PC = Current ? Cast<APlayerController>(Current->GetController()) : nullptr;
	if (!PC)
	{
		return;
	}
	if (AMaritimePlayerController* MPC = Cast<AMaritimePlayerController>(PC))
	{
		MPC->RequestFreeCamera();
		return;
	}
	if (CurrentContext)
	{
		if (UEnhancedInputLocalPlayerSubsystem* Subsystem = ULocalPlayer::GetSubsystem<UEnhancedInputLocalPlayerSubsystem>(PC->GetLocalPlayer()))
		{
			Subsystem->RemoveMappingContext(CurrentContext);
		}
	}

	if (AFreeCameraPawn* Free = Cast<AFreeCameraPawn>(Current))
	{
		// Back to the vehicle, which kept running while we were away.
		if (APawn* Back = Free->ReturnPawn.Get())
		{
			PC->Possess(Back);
			PC->SetControlRotation(FRotator(-12.0f, Back->GetActorRotation().Yaw, 0.0f));
		}
		Free->Destroy();
		return;
	}

	// Start the free camera exactly where the current view is, looking the same way.
	const FVector Location = PC->PlayerCameraManager ? PC->PlayerCameraManager->GetCameraLocation() : Current->GetActorLocation();
	const FRotator Rotation = PC->PlayerCameraManager ? PC->PlayerCameraManager->GetCameraRotation() : Current->GetActorRotation();
	FActorSpawnParameters Params;
	Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	if (AFreeCameraPawn* Free = Current->GetWorld()->SpawnActor<AFreeCameraPawn>(AFreeCameraPawn::StaticClass(), Location, Rotation, Params))
	{
		Free->ReturnPawn = Current;
		PC->Possess(Free);
		PC->SetControlRotation(Rotation);
	}
}