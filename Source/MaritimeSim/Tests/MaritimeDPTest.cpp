// MaritimeSim - automatic check of the dynamic positioning in a strong current.

#include "Tests/MaritimeDPTest.h"
#include "Vessels/VesselPawn.h"
#include "Vessels/DynamicPositioningComponent.h"
#include "Environment/OceanSurface.h"
#include "Environment/OceanSubsystem.h"
#include "GameFramework/PlayerController.h"
#include "Engine/World.h"
#include "Engine/Engine.h"
#include "EngineUtils.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"

bool UMaritimeDPTestSubsystem::ShouldCreateSubsystem(UObject* Outer) const
{
	const UWorld* World = Cast<UWorld>(Outer);
	FString Mode;
	return World && World->WorldType == EWorldType::Game
		&& (FParse::Param(FCommandLine::Get(), TEXT("MaritimeDPTest")) || FParse::Value(FCommandLine::Get(), TEXT("MaritimeDPTest="), Mode));
}

TStatId UMaritimeDPTestSubsystem::GetStatId() const
{
	RETURN_QUICK_DECLARE_CYCLE_STAT(UMaritimeDPTestSubsystem, STATGROUP_Tickables);
}

void UMaritimeDPTestSubsystem::Tick(float DeltaTime)
{
	Super::Tick(DeltaTime);
	Clock += DeltaTime;
	UWorld* World = GetWorld();
	AVesselPawn* Ship = nullptr;
	for (TActorIterator<AVesselPawn> It(World); It; ++It)
	{
		Ship = *It;
		break;
	}
	if (!Ship || Clock < 3.0)
	{
		return;
	}
	UDynamicPositioningComponent* DP = Ship->FindComponentByClass<UDynamicPositioningComponent>();
	const UOceanSubsystem* Ocean = World->GetSubsystem<UOceanSubsystem>();
	if (Step == 0)
	{
		// -MaritimeDPTest=moderate: 1 kn current and DP from the start (everyday case); default: strong current,
		// 30 s of free drift first (the hard case: beam-on, already moving).
		FString Mode;
		FParse::Value(FCommandLine::Get(), TEXT("MaritimeDPTest="), Mode);
		bModerate = Mode.Equals(TEXT("moderate"), ESearchCase::IgnoreCase);
		for (TActorIterator<AOceanSurface> It(World); It; ++It)
		{
			It->SetCurrentPreset(bModerate ? ECurrentPreset::Moderate : ECurrentPreset::Strong);
		}
		Start = Ship->GetActorLocation();
		NextLog = Clock;
		UE_LOG(LogTemp, Display, TEXT("[DPTest] strong current on, ship drifting freely"));
		Step = 1;
	}
	else if (Step == 1 && Clock > (bModerate ? 3.5 : 33.0) && DP)
	{
		DP->Engage();
		UE_LOG(LogTemp, Display, TEXT("[DPTest] DP engaged after %.1f m of drift"), FVector::Dist2D(Ship->GetActorLocation(), Start) / 100.0);
		Step = 2;
	}
	if (Clock >= NextLog && DP && Ocean)
	{
		NextLog += 5.0;
		const FVector Flow = Ocean->GetCurrentVelocity(Ship->GetActorLocation() - FVector(0, 0, 300), Ocean->GetOceanTime()) / 51.444;
		const FVector F = DP->GetThrustFraction() * 100.0f;
		UE_LOG(LogTemp, Display, TEXT("[DPTest] t=%5.1f  DP %s  drift from start %6.1f m  off station %5.2f m  heading %05.1f (set %05.1f, err %+5.2f)  speed %.2f m/s  thrust fwd %+4.0f%% side %+4.0f%% turn %+4.0f%%  current %.2f kn"),
			Clock, DP->IsEngaged() ? TEXT("ON ") : TEXT("off"), FVector::Dist2D(Ship->GetActorLocation(), Start) / 100.0,
			DP->GetPositionErrorM(), FMath::Fmod(Ship->GetActorRotation().Yaw + 360.0, 360.0), FMath::Fmod(DP->GetTargetHeading() + 360.0f, 360.0f), DP->GetHeadingErrorDeg(), Ship->GetVelocity().Size2D() / 100.0, F.X, F.Y, F.Z, Flow.Size2D());
	}
	if (Clock > (bModerate ? 200.0 : 330.0))
	{
		UE_LOG(LogTemp, Display, TEXT("[DPTest] done"));
		if (APlayerController* PC = World->GetFirstPlayerController())
		{
			PC->ConsoleCommand(TEXT("quit"));
		}
	}
}
