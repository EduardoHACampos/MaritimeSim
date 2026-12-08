// MaritimeSim - automatic multiplayer check: a host and a client on the same PC.

#include "Network/MaritimeNetTest.h"
#include "Network/MaritimeNetClock.h"
#include "Network/MaritimePlayerController.h"
#include "Environment/OceanSubsystem.h"
#include "Subsea/RovPawn.h"
#include "Subsea/ManipulatorArmComponent.h"
#include "Subsea/LarsSystem.h"
#include "Vessels/VesselPawn.h"
#include "Camera/CameraActor.h"
#include "Camera/CameraComponent.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/GameStateBase.h"
#include "Engine/World.h"
#include "Engine/Engine.h"
#include "EngineUtils.h"
#include "HAL/FileManager.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"
#include "UnrealClient.h"

bool UMaritimeNetTestSubsystem::ShouldCreateSubsystem(UObject* Outer) const
{
	const UWorld* World = Cast<UWorld>(Outer);
	FString Value;
	return World && World->WorldType == EWorldType::Game && FParse::Value(FCommandLine::Get(), TEXT("MaritimeNetTest="), Value);
}

TStatId UMaritimeNetTestSubsystem::GetStatId() const
{
	RETURN_QUICK_DECLARE_CYCLE_STAT(UMaritimeNetTestSubsystem, STATGROUP_Tickables);
}

void UMaritimeNetTestSubsystem::Log(const FString& Line) const
{
	UE_LOG(LogTemp, Display, TEXT("[NetTest %s] %s"), *Mode, *Line);
}

ARovPawn* UMaritimeNetTestSubsystem::FindTestRov() const
{
	// The extra ROV (no home vessel) is the one the client flies.
	for (TActorIterator<ARovPawn> It(GetWorld()); It; ++It)
	{
		if (!It->GetHomeVessel())
		{
			return *It;
		}
	}
	return nullptr;
}

void UMaritimeNetTestSubsystem::LookAt(ARovPawn* Rov)
{
	// The same outside camera on both machines: 9 m to the side and a little above, looking at the ROV.
	APlayerController* PC = GetWorld()->GetFirstPlayerController();
	if (!Rov || !PC)
	{
		return;
	}
	if (!Viewer.IsValid())
	{
		Viewer = GetWorld()->SpawnActor<ACameraActor>();
		if (Viewer.IsValid())
		{
			Viewer->GetCameraComponent()->SetFieldOfView(70.0f);
			Viewer->GetCameraComponent()->bConstrainAspectRatio = false;
		}
	}
	if (Viewer.IsValid())
	{
		const FVector Target = Rov->GetActorLocation();
		const FVector From = Target + FRotator(0.0, Rov->GetActorRotation().Yaw + 70.0, 0.0).Vector() * 900.0 + FVector(0, 0, 250);
		Viewer->SetActorLocationAndRotation(From, (Target - From).Rotation());
		PC->SetViewTarget(Viewer.Get());
	}
}

void UMaritimeNetTestSubsystem::Tick(float DeltaTime)
{
	Super::Tick(DeltaTime);
	if (Mode.IsEmpty())
	{
		FParse::Value(FCommandLine::Get(), TEXT("MaritimeNetTest="), Mode);
		if (GEngine)
		{
			GEngine->bEnableOnScreenDebugMessages = false;	// clean pictures
		}
	}
	Clock += DeltaTime;
	UWorld* World = GetWorld();
	const bool bHost = Mode == TEXT("host");

	// Give up after a while whatever happens (e.g. the client never connected).
	if (Clock > (bHost ? 90.0 : 75.0))
	{
		Log(TEXT("timeout, quitting"));
		if (APlayerController* PC = World->GetFirstPlayerController())
		{
			PC->ConsoleCommand(TEXT("quit"));
		}
		return;
	}

	ARovPawn* Rov = FindTestRov();
	if (StartTime < 0.0)
	{
		const AGameStateBase* GameState = World->GetGameState();
		const bool bReady = bHost
			? (GameState && GameState->PlayerArray.Num() >= 2 && Rov)
			: (World->GetFirstPlayerController() && Cast<ARovPawn>(World->GetFirstPlayerController()->GetPawn()) != nullptr);
		if (bReady)
		{
			StartTime = Clock;
			Log(FString::Printf(TEXT("ready at %.1f s (net mode %d)"), Clock, int32(World->GetNetMode())));
			if (bHost)
			{
				// Strong current for everybody: once the client lets go, its ROV must drift with the water.
				if (AMaritimePlayerController* PC = Cast<AMaritimePlayerController>(World->GetFirstPlayerController()))
				{
					PC->Current(TEXT("strong"));
				}
			}
		}
		return;
	}
	const double T = Clock - StartTime;

	// -NetTestRoles: the client leaves its ROV and sits at the crew stations instead: arm co-pilot of the ship's
	// ROV (shoulder out, then stow), then LARS operator (launch). Both machines log that ROV's arm and the LARS.
	if (FParse::Param(FCommandLine::Get(), TEXT("NetTestRoles")))
	{
		AMaritimePlayerController* PC = Cast<AMaritimePlayerController>(World->GetFirstPlayerController());
		if (!bHost && PC)
		{
			FRovPilotInput Arm;
			if (Step == 0 && T > 2.0) { PC->Station(TEXT("arm")); Log(TEXT("client: taking the ARM CO-PILOT station")); Step = 1; }
			else if (Step == 1 && T > 4.0) { Arm.Arm[1] = 127; PC->ScriptedArmInput = Arm; Log(TEXT("client: shoulder switch held (reach out)")); Step = 2; }
			else if (Step == 2 && T > 9.0) { PC->ScriptedArmInput = Arm; PC->ScriptedStationAction(0); Log(TEXT("client: switch released, STOW pressed")); Step = 3; }
			else if (Step == 3 && T > 17.0) { PC->ScriptedArmInput.Reset(); PC->Station(TEXT("lars")); Log(TEXT("client: taking the LARS OPERATOR station")); Step = 4; }
			else if (Step == 4 && T > 19.0) { PC->ScriptedStationAction(uint8(EVesselAction::LarsLaunch)); Log(TEXT("client: LAUNCH pressed")); Step = 5; }
		}
		if (T >= NextLog)
		{
			NextLog = FMath::FloorToDouble(T) + 1.0;
			const ARovPawn* ShipRov = nullptr;
			for (TActorIterator<ARovPawn> It(World); It; ++It)
			{
				ShipRov = It->GetHomeVessel() ? *It : ShipRov;
			}
			const ALarsSystem* Lars = nullptr;
			for (TActorIterator<ALarsSystem> It(World); It; ++It)
			{
				Lars = *It;
			}
			Log(FString::Printf(TEXT("t=%4.1f  ship ROV shoulder %5.1f deg  co-pilot %s  LARS %s  A-frame %.1f deg  my station %d  my pawn %s"), T,
				ShipRov ? ShipRov->GetManipulator()->GetJointAngle(EArmJoint::Shoulder) : -1.0f, ShipRov && ShipRov->HasCoPilot() ? TEXT("yes") : TEXT("no"),
				Lars ? *Lars->GetStateText() : TEXT("-"), Lars ? Lars->GetAFrameAngle() : 0.0f, PC ? int32(PC->GetStation()) : -1,
				PC && PC->GetPawn() ? *PC->GetPawn()->GetName() : TEXT("none")));
		}
		if (T > (bHost ? 32.0 : 30.0))
		{
			Log(TEXT("done, quitting"));
			if (PC)
			{
				PC->ConsoleCommand(TEXT("quit"));
			}
		}
		return;
	}

	// The client drives: forward and turning gently, lamps on, shoulder and jaw moving; then lets go.
	if (!bHost)
	{
		ARovPawn* Mine = World->GetFirstPlayerController() ? Cast<ARovPawn>(World->GetFirstPlayerController()->GetPawn()) : nullptr;
		if (Mine)
		{
			if (Step == 0 && T > 2.0)
			{
				Mine->SetLocalPilotAxes(1.0f, 0.0f, 0.0f, 0.25f);
				Mine->SetLocalArmCommand(1, 1.0f);	// shoulder: reach out
				Mine->RequestAction(ERovAction::ToggleLights);
				if (FParse::Param(FCommandLine::Get(), TEXT("NetTestArcade")))
				{
					Mine->RequestAction(ERovAction::ToggleArcade);
					Log(TEXT("client: ARCADE mode on"));
				}
				Log(TEXT("client: full ahead, turning, lamps on, shoulder out"));
				Step = 1;
			}
			else if (Step == 1 && T > 9.0)
			{
				Mine->SetLocalPilotAxes(0.0f, 0.0f, 0.0f, 0.0f);
				Mine->SetLocalArmCommand(1, 0.0f);
				Log(TEXT("client: sticks released"));
				Step = 2;
			}
		}
	}

	if (Rov && T >= NextLog)
	{
		NextLog = FMath::FloorToDouble(T) + 1.0;
		const FVector P = Rov->GetActorLocation();
		const UManipulatorArmComponent* Arm = Rov->GetManipulator();
		const UMaritimeNetClock* NetClock = World->GetSubsystem<UMaritimeNetClock>();
		const UOceanSubsystem* Ocean = World->GetSubsystem<UOceanSubsystem>();
		const FVector Flow = Ocean ? Ocean->GetCurrentVelocity(P, Ocean->GetOceanTime()) / 100.0 : FVector::ZeroVector;
		const FVector V = Rov->GetVelocity() / 100.0;
		Log(FString::Printf(TEXT("t=%4.1f server_t=%.2f  %s at (%.1f, %.1f, %.1f) m  yaw %.1f  vel (%.2f, %.2f) m/s  current (%.2f, %.2f) m/s  shoulder %.1f deg  controller %s"),
			T, NetClock ? NetClock->GetServerTime() : 0.0, *Rov->GetName(), P.X / 100.0, P.Y / 100.0, P.Z / 100.0,
			Rov->GetActorRotation().Yaw, V.X, V.Y, Flow.X, Flow.Y, Arm ? Arm->GetJointAngle(EArmJoint::Shoulder) : 0.0f,
			Rov->GetController() ? *Rov->GetController()->GetName() : TEXT("-")));
	}

	if (Rov && T > 10.0)
	{
		LookAt(Rov);
	}
	if (Step < 3 && T > 11.5)
	{
		const FString Dir = FPaths::ProjectSavedDir() / TEXT("NetTest");
		IFileManager::Get().MakeDirectory(*Dir, true);
		const FString File = Dir / FString::Printf(TEXT("%s.png"), *Mode);
		FScreenshotRequest::RequestScreenshot(File, false, false);
		Log(TEXT("screenshot ") + File);
		Step = 3;
	}
	if (T > (bHost ? 32.0 : 30.0))
	{
		Log(TEXT("done, quitting"));
		if (APlayerController* PC = World->GetFirstPlayerController())
		{
			PC->ConsoleCommand(TEXT("quit"));
		}
	}
}
