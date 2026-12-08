// MaritimeSim - rules of a session: which vehicle each player gets.

#include "Network/MaritimeGameMode.h"
#include "Network/MaritimePlayerController.h"
#include "Control/FreeCameraPawn.h"
#include "Control/PawnSwitch.h"
#include "Subsea/RovPawn.h"
#include "Vessels/VesselPawn.h"
#include "Environment/Seabed.h"
#include "Environment/OceanSubsystem.h"
#include "GameFramework/PlayerController.h"
#include "Engine/World.h"
#include "EngineUtils.h"

AMaritimeGameMode::AMaritimeGameMode()
{
	PlayerControllerClass = AMaritimePlayerController::StaticClass();
	DefaultPawnClass = AFreeCameraPawn::StaticClass();	// only when there is no vehicle left to give
}

void AMaritimeGameMode::HandleStartingNewPlayer_Implementation(APlayerController* NewPlayer)
{
	if (!NewPlayer || NewPlayer->GetPawn())
	{
		return;	// already in a vehicle (the host's ship, placed in the level for player 0)
	}
	// Networked: every player who joins gets an ROV of their own, already in the water and ready to fly, for a joint
	// operation; the host keeps the ship and the ROV on its LARS (Tab switches to any free vehicle later).
	APawn* Pick = nullptr;
	if (GetNetMode() != NM_Standalone && !NewPlayer->IsLocalController())
	{
		Pick = SpawnExtraRov();
	}
	if (!Pick)
	{
		Pick = FindFreeDrivable();
	}
	if (Pick)
	{
		NewPlayer->Possess(Pick);
		NewPlayer->SetControlRotation(FRotator(-12.0f, Pick->GetActorRotation().Yaw, 0.0f));
		return;
	}
	Super::HandleStartingNewPlayer_Implementation(NewPlayer);	// free camera
}

APawn* AMaritimeGameMode::FindFreeDrivable() const
{
	// A player who joins wants an ROV; a free vessel only if no ROV is left.
	APawn* Vessel = nullptr;
	for (TActorIterator<APawn> It(GetWorld()); It; ++It)
	{
		if (!It->Tags.Contains(MaritimeControl::DrivableTag) || It->GetController())
		{
			continue;
		}
		if (It->IsA<ARovPawn>())
		{
			return *It;
		}
		Vessel = Vessel ? Vessel : *It;
	}
	return Vessel;
}

ARovPawn* AMaritimeGameMode::SpawnExtraRov()
{
	// Beside the ship (40 m to starboard, a little aft, 15 m further per extra ROV), at 12 m depth or 6 m above
	// the seabed if it is shallower there, already in the water and free-flying (no tether: its own ship isn't
	// simulated).
	FVector Origin = FVector::ZeroVector;
	FRotator Facing = FRotator::ZeroRotator;
	for (TActorIterator<AVesselPawn> It(GetWorld()); It; ++It)
	{
		Origin = It->GetActorLocation();
		Facing = FRotator(0.0, It->GetActorRotation().Yaw, 0.0);
		break;
	}
	const FVector Right = Facing.RotateVector(FVector::RightVector);
	const FVector Back = Facing.RotateVector(FVector::BackwardVector);
	FVector At = Origin + Right * (4000.0 + 1500.0 * ExtraRovs) + Back * 1000.0;

	const UOceanSubsystem* Ocean = GetWorld()->GetSubsystem<UOceanSubsystem>();
	const double SeaLevel = Ocean ? Ocean->GetSeaLevel() : 0.0;
	double Depth = 12.0;
	for (TActorIterator<ASeabed> It(GetWorld()); It; ++It)
	{
		Depth = FMath::Min(Depth, double(It->GetDepthAt(FVector2D(At))) - 6.0);
		break;
	}
	At.Z = SeaLevel - FMath::Max(Depth, 3.0) * 100.0;

	FActorSpawnParameters Params;
	Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AdjustIfPossibleButAlwaysSpawn;
	ARovPawn* Rov = GetWorld()->SpawnActor<ARovPawn>(ARovPawn::StaticClass(), At, Facing + FRotator(0.0, -90.0, 0.0), Params);
	if (Rov)
	{
		++ExtraRovs;
		UE_LOG(LogTemp, Display, TEXT("[Maritime] extra ROV %s for a new player at %.0f m depth"), *Rov->GetName(), Depth);
	}
	return Rov;
}
