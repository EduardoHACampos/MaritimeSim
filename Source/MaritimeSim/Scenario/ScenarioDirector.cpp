// MaritimeSim - demo scenarios: each starts at the right spot with a list of objectives and a timer.

#include "Scenario/ScenarioDirector.h"
#include "Scenario/ValveManifold.h"
#include "Scenario/ScenarioMarker.h"
#include "Vessels/VesselPawn.h"
#include "Vessels/ResearchVessel.h"
#include "Vessels/DynamicPositioningComponent.h"
#include "Subsea/LarsSystem.h"
#include "Subsea/RovPawn.h"
#include "Subsea/ManipulatorArmComponent.h"
#include "Environment/OceanSurface.h"
#include "Environment/OceanSubsystem.h"
#include "Environment/Seabed.h"
#include "Network/MaritimeNetClock.h"
#include "Data/SimRecorderSubsystem.h"
#include "Components/PrimitiveComponent.h"
#include "GameFramework/PlayerController.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Net/UnrealNetwork.h"

// Slew 0, shoulder 60 (lean forward), elbow 120 (unfold: forearm level), wrist pitch 30 (jaws pointing straight
// ahead), wrist rotate 0: the arm reaching ~1.9 m forward with the wrist axis horizontal, the natural pose for a
// valve on a vertical panel.
const float AScenarioDirector::WorkArmPose[5] = { 0.0f, 60.0f, 120.0f, 30.0f, 0.0f };

namespace
{
	template <class T>
	T* FindFirst(const UWorld* World)
	{
		for (TActorIterator<T> It(const_cast<UWorld*>(World)); It; ++It)
		{
			return *It;
		}
		return nullptr;
	}

	FString Clock(float Seconds)
	{
		const int32 S = FMath::Max(0, FMath::FloorToInt(Seconds));
		return FString::Printf(TEXT("%d:%02d"), S / 60, S % 60);
	}
}

AScenarioDirector::AScenarioDirector()
{
	PrimaryActorTick.bCanEverTick = true;
	bReplicates = true;
	bAlwaysRelevant = true;
	SetNetUpdateFrequency(5.0f);
}

void AScenarioDirector::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);
	DOREPLIFETIME(AScenarioDirector, Scenario);
	DOREPLIFETIME(AScenarioDirector, Objectives);
	DOREPLIFETIME(AScenarioDirector, Current);
	DOREPLIFETIME(AScenarioDirector, StartTime);
	DOREPLIFETIME(AScenarioDirector, FinishedElapsed);
	DOREPLIFETIME(AScenarioDirector, Progress);
}

AScenarioDirector* AScenarioDirector::Find(const UWorld* World)
{
	return World ? FindFirst<AScenarioDirector>(World) : nullptr;
}

AScenarioDirector* AScenarioDirector::FindOrSpawn(UWorld* World)
{
	if (AScenarioDirector* Existing = Find(World))
	{
		return Existing;
	}
	return World && World->GetNetMode() != NM_Client ? World->SpawnActor<AScenarioDirector>() : nullptr;
}

FString AScenarioDirector::GetTitle(EMaritimeScenario S)
{
	// Written out here, not read from the enum's UMETA(DisplayName): that metadata exists only in the editor, and the
	// packaged game showed "LaunchRecovery", "DeepDive"... in the menu (found by the playtest robot on the .exe).
	switch (S)
	{
	case EMaritimeScenario::LaunchRecovery:	return TEXT("Launch and recovery");
	case EMaritimeScenario::DeepDive:		return TEXT("Deep dive");
	case EMaritimeScenario::ManifoldValve:	return TEXT("Manifold valve");
	case EMaritimeScenario::StrongCurrent:	return TEXT("Strong current");
	case EMaritimeScenario::DPHold:			return TEXT("DP station keeping");
	case EMaritimeScenario::JointOps:		return TEXT("Joint operation (2 ROVs)");
	default:								return TEXT("Free run");
	}
}

FString AScenarioDirector::GetDescription(EMaritimeScenario S)
{
	switch (S)
	{
	case EMaritimeScenario::LaunchRecovery:	return TEXT("From the deck to 20 m and back: A-frame, splash zone, heave compensation, recovery. Slight sea.");
	case EMaritimeScenario::DeepDive:		return TEXT("ROV already at 40 m over 100 m of water: dive into the dark with the lamps and find a marker on the seabed.");
	case EMaritimeScenario::ManifoldValve:	return TEXT("ROV in front of a subsea manifold at 40 m: take the T-handle with the manipulator and open the valve.");
	case EMaritimeScenario::StrongCurrent:	return TEXT("2 kn tidal current: fly up-current to a marker and hold station while the umbilical drags.");
	case EMaritimeScenario::DPHold:			return TEXT("On the ship, 25 kn wind and 1.2 kn current, ROV working below: engage DP and hold position.");
	case EMaritimeScenario::JointOps:		return TEXT("Two ROVs: one opens the manifold valve, the other films it (Tab between them, or a second player).");
	default:								return TEXT("No objectives: everything as it is now, free to explore.");
	}
}

bool AScenarioDirector::ParseName(const FString& Name, EMaritimeScenario& Out)
{
	const FString N = Name.ToLower();
	struct FEntry { const TCHAR* Prefix; EMaritimeScenario Scenario; };
	static const FEntry Entries[] = {
		{ TEXT("launch"), EMaritimeScenario::LaunchRecovery }, { TEXT("recover"), EMaritimeScenario::LaunchRecovery },
		{ TEXT("deep"), EMaritimeScenario::DeepDive }, { TEXT("dive"), EMaritimeScenario::DeepDive },
		{ TEXT("valve"), EMaritimeScenario::ManifoldValve }, { TEXT("manifold"), EMaritimeScenario::ManifoldValve },
		{ TEXT("current"), EMaritimeScenario::StrongCurrent }, { TEXT("dp"), EMaritimeScenario::DPHold },
		{ TEXT("joint"), EMaritimeScenario::JointOps }, { TEXT("two"), EMaritimeScenario::JointOps },
		{ TEXT("free"), EMaritimeScenario::Free }, { TEXT("none"), EMaritimeScenario::Free } };
	for (const FEntry& E : Entries)
	{
		if (!N.IsEmpty() && FString(E.Prefix).StartsWith(N))
		{
			Out = E.Scenario;
			return true;
		}
	}
	return false;
}

float AScenarioDirector::GetElapsedSeconds() const
{
	if (FinishedElapsed >= 0.0f)
	{
		return FinishedElapsed;
	}
	const UWorld* World = GetWorld();
	double Now = World ? World->GetTimeSeconds() : 0.0;
	if (World && World->GetNetMode() == NM_Client)
	{
		if (const UMaritimeNetClock* NetClock = World->GetSubsystem<UMaritimeNetClock>())
		{
			Now = NetClock->GetServerTime();
		}
	}
	return FMath::Max(float(Now - StartTime), 0.0f);
}

// --- Helpers -------------------------------------------------------------------------------------------------------

double AScenarioDirector::SeaLevel() const
{
	const UOceanSubsystem* Ocean = GetWorld()->GetSubsystem<UOceanSubsystem>();
	return Ocean ? Ocean->GetSeaLevel() : 0.0;
}

double AScenarioDirector::SeabedZ(const FVector2D& XY) const
{
	const ASeabed* Bed = FindFirst<ASeabed>(GetWorld());
	return SeaLevel() - (Bed ? Bed->GetDepthAt(XY) : 30.0) * 100.0;
}

FVector2D AScenarioDirector::FindSpotWithDepth(double DepthM) const
{
	// The seabed slopes down along +X from the shallow shelf: walk from the shallow edge of the drawn seabed (on
	// the ship's home line) toward deep water and take the first spot deep enough.
	const ASeabed* Bed = FindFirst<ASeabed>(GetWorld());
	const FVector2D Home(ShipHome.GetLocation());
	if (!Bed)
	{
		return Home;
	}
	const double Half = Bed->SizeMeters * 50.0 - 2000.0;	// cm, 20 m inside the edge
	for (double X = Bed->GetActorLocation().X - Half; X < Bed->GetActorLocation().X + Half; X += 200.0)
	{
		const FVector2D P(X, Home.Y);
		if (Bed->GetDepthAt(P) >= DepthM)
		{
			return P;
		}
	}
	return Home;
}

FVector AScenarioDirector::SternPoint(double DepthM) const
{
	// Under the A-frame: the LARS stands on the stern; its sheave swings ~4 m further aft when outboard.
	const AVesselPawn* Vessel = Ship.Get();
	const ALarsSystem* L = Lars.Get();
	const FVector Base = L ? L->GetActorLocation() : (Vessel ? Vessel->GetActorLocation() : FVector::ZeroVector);
	const FVector Aft = Vessel ? -Vessel->GetActorForwardVector().GetSafeNormal2D() : FVector::BackwardVector;
	const FVector P = Base + Aft * 450.0;
	return FVector(P.X, P.Y, SeaLevel() - DepthM * 100.0);
}

void AScenarioDirector::SetWeather(int32 SeaPreset, int32 CurrentPreset, float WindKn)
{
	AOceanSurface* S = Surface.Get();
	if (!S)
	{
		return;
	}
	S->SetCurrentPreset(static_cast<ECurrentPreset>(CurrentPreset));
	// -ScenarioSea=rough on the command line (calm, slight, moderate, rough, veryrough): every scenario starts in that
	// sea instead of its own, with the preset's wind. For demos in heavier weather; the objectives stay the same.
	FString SeaOverride;
	if (FParse::Value(FCommandLine::Get(), TEXT("ScenarioSea="), SeaOverride))
	{
		SeaOverride = SeaOverride.ToLower();
		SeaPreset = int32(SeaOverride.StartsWith(TEXT("v")) ? ESeaStatePreset::VeryRough
			: SeaOverride.StartsWith(TEXT("r")) ? ESeaStatePreset::Rough
			: SeaOverride.StartsWith(TEXT("m")) ? ESeaStatePreset::Moderate
			: SeaOverride.StartsWith(TEXT("s")) ? ESeaStatePreset::Slight : ESeaStatePreset::Calm);
		WindKn = -1.0f;
	}
	if (WindKn >= 0.0f)
	{
		FSeaState Sea = FSeaState::ForPreset(static_cast<ESeaStatePreset>(SeaPreset));
		Sea.WindSpeedKn = WindKn;
		S->SetCustomSeaState(Sea);
	}
	else
	{
		S->SetSeaStatePreset(static_cast<ESeaStatePreset>(SeaPreset));
	}
}

void AScenarioDirector::PlaceShip(const FVector2D& XY, float YawDeg, bool bEngageDP)
{
	AVesselPawn* Vessel = Ship.Get();
	if (!Vessel)
	{
		return;
	}
	Vessel->StopEngines();
	Vessel->SetActorLocationAndRotation(FVector(XY, ShipHome.GetLocation().Z), FRotator(0.0, YawDeg, 0.0), false, nullptr, ETeleportType::TeleportPhysics);
	if (UPrimitiveComponent* Hull = Cast<UPrimitiveComponent>(Vessel->GetRootComponent()))
	{
		Hull->SetPhysicsLinearVelocity(FVector::ZeroVector);
		Hull->SetPhysicsAngularVelocityInRadians(FVector::ZeroVector);
	}
	if (UDynamicPositioningComponent* DP = Vessel->FindComponentByClass<UDynamicPositioningComponent>(); DP && bEngageDP)
	{
		DP->Engage();
	}
}

void AScenarioDirector::Hand(APlayerController* Player, APawn* Pawn)
{
	if (Player && Pawn && Player->GetPawn() != Pawn && (!Pawn->GetController() || Pawn->GetController() == Player))
	{
		Player->Possess(Pawn);
		Player->SetControlRotation(FRotator(-10.0f, Pawn->GetActorRotation().Yaw, 0.0f));
	}
}

void AScenarioDirector::ClearProps()
{
	if (AValveManifold* M = Manifold.Get())
	{
		M->Destroy();
	}
	if (AScenarioMarker* K = Marker.Get())
	{
		K->Destroy();
	}
	if (ARovPawn* Cam = CameraRov.Get())
	{
		if (APlayerController* PC = Cast<APlayerController>(Cam->GetController()))
		{
			PC->UnPossess();
			Hand(PC, Ship.Get());
		}
		Cam->Destroy();
	}
	Manifold.Reset();
	Marker.Reset();
	CameraRov.Reset();
}

void AScenarioDirector::AddObjective(const FString& Text, TFunction<bool(float)> Check)
{
	FScenarioObjective O;
	O.Text = Text;
	Objectives.Add(O);
	Checks.Add(MoveTemp(Check));
}

void AScenarioDirector::PlaceManifoldForWorkRov(const FVector2D& WorkXY, float WorkYaw)
{
	// The manifold is built around the arm, not the other way round: with the ROV at the work spot, see where its
	// finger tips and wrist axis would be in the working pose, and put the T-handle there with the stem along the
	// wrist axis. Then the ROV starts 5 m back, facing the panel: flying in and finding the pose is the pilot's job.
	ARovPawn* Rov = WorkRov.Get();
	if (!Rov || !Rov->GetManipulator())
	{
		return;
	}
	const double Floor = SeabedZ(WorkXY);
	const FVector Work(WorkXY, Floor + 260.0);	// vehicle centre ~2.6 m above the sand (skids ~1.6 m)
	// The start 5 m back, at the same height over ITS seabed (the bottom is not flat: with the work spot's height it
	// started 0.4 m off the sand).
	const FVector2D StartXY = WorkXY - FVector2D(FRotator(0.0, WorkYaw, 0.0).Vector()) * 500.0;
	const FVector Start(StartXY, SeabedZ(StartXY) + 260.0);
	WorkPosition = FTransform(FRotator(0.0, WorkYaw, 0.0), Work);

	Rov->PlaceAt(Work, WorkYaw);
	FVector Tip, Axis;
	Rov->GetManipulator()->PredictJawTip(WorkArmPose, Tip, Axis);
	Rov->PlaceAt(Start, WorkYaw);

	FActorSpawnParameters Params;
	Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	if (AValveManifold* M = GetWorld()->SpawnActor<AValveManifold>(AValveManifold::StaticClass(), FTransform(Tip), Params))
	{
		M->Configure(Tip, -Axis, Floor);
		Manifold = M;
	}
	UE_LOG(LogTemp, Display, TEXT("[Scenario] manifold: T-handle %.1f m above the seabed at %.0f m depth, %.2f m from the ROV's work spot"),
		(Tip.Z - Floor) / 100.0, (SeaLevel() - Floor) / 100.0, FVector::Dist(Tip, Work) / 100.0);
}

bool AScenarioDirector::CameraRovSeesWorkRov() const
{
	const ARovPawn* Cam = CameraRov.Get();
	const ARovPawn* Work = WorkRov.Get();
	if (!Cam || !Work)
	{
		return false;
	}
	const FVector D = Work->GetActorLocation() - Cam->GetActorLocation();
	return D.Size() < 1200.0 && FVector::DotProduct(Cam->GetActorForwardVector(), D.GetSafeNormal()) > FMath::Cos(FMath::DegreesToRadians(35.0f));
}

// --- Scenarios -----------------------------------------------------------------------------------------------------

void AScenarioDirector::StartScenario(EMaritimeScenario NewScenario, APlayerController* Starter)
{
	if (!HasAuthority())
	{
		return;
	}
	UWorld* World = GetWorld();
	AVesselPawn* Vessel = FindFirst<AResearchVessel>(World);
	if (!Vessel)
	{
		for (TActorIterator<AVesselPawn> It(World); It && !Vessel; ++It)
		{
			Vessel = It->GetLars() ? *It : nullptr;
		}
	}
	Ship = Vessel;
	Lars = Vessel ? Vessel->GetLars() : nullptr;
	WorkRov = Lars.IsValid() ? Lars->GetRov() : nullptr;
	Surface = FindFirst<AOceanSurface>(World);
	StartedBy = Starter;
	if (Vessel && !bShipHomeKnown)
	{
		ShipHome = Vessel->GetActorTransform();
		bShipHomeKnown = true;
	}

	ClearProps();
	Checks.Reset();
	Objectives.Reset();
	Current = 0;
	HoldTimer = 0.0f;
	FinishedElapsed = -1.0f;
	Progress.Reset();
	Scenario = NewScenario;
	StartTime = World->GetTimeSeconds();

	if (NewScenario != EMaritimeScenario::Free)
	{
		if (!Vessel || !Lars.IsValid() || !WorkRov.IsValid() || !Surface.IsValid())
		{
			UE_LOG(LogTemp, Warning, TEXT("[Scenario] can't start '%s': this level needs the LARS ship with its ROV and an ocean surface. Found ship=%d LARS=%d ROV=%d ocean=%d."),
				*GetTitle(NewScenario), Vessel != nullptr, Lars.IsValid(), WorkRov.IsValid(), Surface.IsValid());
			Scenario = EMaritimeScenario::Free;
			return;
		}
		Surface->SetPreset(EUnderwaterPreset::ClearShallow);	// the deep dive switches to the dark look
		switch (NewScenario)
		{
		case EMaritimeScenario::LaunchRecovery:	SetupLaunchRecovery(); break;
		case EMaritimeScenario::DeepDive:		SetupDeepDive(); break;
		case EMaritimeScenario::ManifoldValve:	SetupManifold(false); break;
		case EMaritimeScenario::StrongCurrent:	SetupStrongCurrent(); break;
		case EMaritimeScenario::DPHold:			SetupDPHold(); break;
		case EMaritimeScenario::JointOps:		SetupManifold(true); break;
		default: break;
		}
	}
	UE_LOG(LogTemp, Display, TEXT("[Scenario] started '%s' (%d objectives); ship over %.0f m of water"), *GetTitle(Scenario), Objectives.Num(),
		Ship.IsValid() ? (SeaLevel() - SeabedZ(FVector2D(Ship->GetActorLocation()))) / 100.0 : 0.0);
	USimRecorderSubsystem::Event(this, TEXT("scenario"), TEXT("Start"), GetTitle(Scenario));
}

void AScenarioDirector::SetupLaunchRecovery()
{
	ALarsSystem* L = Lars.Get();
	ARovPawn* Rov = WorkRov.Get();
	SetWeather(int32(ESeaStatePreset::Slight), int32(ECurrentPreset::Calm));
	// Home spot (30 m shelf), bow into the wind: the stern, where the A-frame works, is in the ship's lee.
	PlaceShip(FVector2D(ShipHome.GetLocation()), 225.0f, true);
	Rov->PrepareForScenario(false);
	L->ResetStowed();
	Hand(StartedBy.Get(), Ship.Get());

	AddObjective(TEXT("Launch the ROV: on the ship press L. The LARS lifts it, swings the A-frame out and lowers it slowly through the splash zone."),
		[this](float) { return Lars.IsValid() && Lars->GetState() == ELarsState::AtDepth; });
	AddObjective(TEXT("Release the ROV from the docking head: Tab to the ROV, then L."),
		[this](float) { return WorkRov.IsValid() && !WorkRov->IsDocked(); });
	AddObjective(TEXT("Dive to 20 m (the winch pays out umbilical by itself)."),
		[this](float) { return WorkRov.IsValid() && WorkRov->GetDepthM() >= 20.0f; });
	AddObjective(TEXT("Recover: fly back up into the yellow ring under the A-frame (RING on the compass), then L to call for recovery (or K on the ship). Keep it in the ring while the slack comes in: then the winch takes its weight, lifts it straight up and latches it."),
		[this](float)
		{
			const ELarsState S = Lars.IsValid() ? Lars->GetState() : ELarsState::Stowed;
			return S == ELarsState::Recovering || S == ELarsState::Inboarding || S == ELarsState::LoweringToDeck || (S == ELarsState::Stowed && WorkRov.IsValid() && WorkRov->IsDocked());
		});
	AddObjective(TEXT("ROV back on deck: the A-frame swings in and sets it down (LARS stowed)."),
		[this](float) { return Lars.IsValid() && Lars->GetState() == ELarsState::Stowed && WorkRov.IsValid() && WorkRov->IsDocked(); });
}

void AScenarioDirector::SetupDeepDive()
{
	ARovPawn* Rov = WorkRov.Get();
	SetWeather(int32(ESeaStatePreset::Slight), int32(ECurrentPreset::Calm));
	const FVector2D Spot = FindSpotWithDepth(100.0);
	PlaceShip(Spot, 225.0f, true);
	// Deep dark water: no daylight at all, camera at a fixed exposure for lamp-lit scenes (what a real ROV camera
	// does down there: gain up, lamps on). The clear-water look's exposure floor would leave even lit sand black.
	Surface->SetPreset(EUnderwaterPreset::DeepDark);
	Rov->PrepareForScenario(false);
	const float Yaw = Ship->GetActorRotation().Yaw;
	Lars->QuickDeploy(SternPoint(40.0), Yaw);

	// A survey marker on the seabed 25 m to starboard of the ship.
	const FVector2D MarkerXY = Spot + FVector2D(FRotator(0.0, Yaw + 90.0, 0.0).Vector()) * 2500.0;
	Marker = GetWorld()->SpawnActor<AScenarioMarker>(AScenarioMarker::StaticClass(), FVector(MarkerXY, SeabedZ(MarkerXY)), FRotator::ZeroRotator);
	Hand(StartedBy.Get(), Rov);

	AddObjective(TEXT("Switch the lamps on (F; [ and ] dim). Below ~60 m almost no daylight is left."),
		[this](float) { return WorkRov.IsValid() && WorkRov->AreLightsOn(); });
	AddObjective(TEXT("Dive until the altimeter reads less than 5 m (C or the stick down)."),
		[this](float) { const float A = WorkRov.IsValid() ? WorkRov->GetAltitudeM() : -1.0f; return A >= 0.0f && A < 5.0f; });
	AddObjective(TEXT("Find the yellow survey marker on the seabed (about 25 m to starboard of the ship) and come within 4 m of it."),
		[this](float)
		{
			if (!WorkRov.IsValid() || !Marker.IsValid())
			{
				return false;
			}
			const float D = FVector::Dist(WorkRov->GetActorLocation(), Marker->GetActorLocation() + FVector(0, 0, 150)) / 100.0f;
			Progress = FString::Printf(TEXT("marker %.0f m away"), D);
			return D < 4.0f;
		});
}

void AScenarioDirector::SetupManifold(bool bJoint)
{
	ARovPawn* Rov = WorkRov.Get();
	SetWeather(int32(ESeaStatePreset::Slight), int32(ECurrentPreset::None));
	const FVector2D Spot = FindSpotWithDepth(40.0);
	PlaceShip(Spot, 225.0f, true);
	Rov->PrepareForScenario(true);

	// Work spot 15 m to starboard of the ship, the ROV facing away from it (the umbilical trails behind).
	const float ShipYaw = Ship->GetActorRotation().Yaw;
	const float WorkYaw = ShipYaw + 90.0f;
	const FVector2D WorkXY = Spot + FVector2D(FRotator(0.0, WorkYaw, 0.0).Vector()) * 1500.0;
	const FVector2D StartXY = WorkXY - FVector2D(FRotator(0.0, WorkYaw, 0.0).Vector()) * 500.0;
	Lars->QuickDeploy(FVector(StartXY, SeabedZ(StartXY) + 260.0), WorkYaw);
	PlaceManifoldForWorkRov(WorkXY, WorkYaw);
	Hand(StartedBy.Get(), Rov);

	auto ValveDone = [this]() { return Manifold.IsValid() && Manifold->IsOpen(); };
	auto Stowed = [this]() { return Manifold.IsValid() && !Manifold->IsGrabbed() && WorkRov.IsValid() && WorkRov->GetManipulator()->IsStowed(); };

	if (bJoint)
	{
		// The camera ROV: free-flying (launched from another vessel, not simulated), 16 m to the side of the work
		// spot, facing the same way as the work ROV, so it has to turn and close in to film it.
		// 4.5 m over the seabed where IT is (16 m away the bottom can be 3 m higher than at the work spot: it used to start
		// 0.3 m off the sand, and once rocks lay there it started wedged among them and never moved).
		const FVector2D CamXY = WorkXY + FVector2D(FRotator(0.0, WorkYaw - 90.0, 0.0).Vector()) * 1600.0;
		const FVector CamAt(CamXY, SeabedZ(CamXY) + 450.0);
		FActorSpawnParameters Params;
		Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AdjustIfPossibleButAlwaysSpawn;
		if (ARovPawn* Cam = GetWorld()->SpawnActor<ARovPawn>(ARovPawn::StaticClass(), CamAt, FRotator(0.0, WorkYaw, 0.0), Params))
		{
			CameraRov = Cam;
			Cam->PrepareForScenario(true);
		}
		// A second player (if any) gets the camera ROV.
		for (FConstPlayerControllerIterator It = GetWorld()->GetPlayerControllerIterator(); It; ++It)
		{
			if (APlayerController* PC = It->Get(); PC && PC != StartedBy.Get())
			{
				Hand(PC, CameraRov.Get());
				break;
			}
		}
		AddObjective(TEXT("Camera ROV (Tab to it): get within 12 m of the work ROV with it in front of your camera."),
			[this](float) { return CameraRovSeesWorkRov(); });
		AddObjective(TEXT("Work ROV: take the T-handle (Z open, X close around it) and turn the valve open (wrist T) while the camera ROV films it."),
			[this, ValveDone](float)
			{
				Progress = FString::Printf(TEXT("valve %.0f / 90 deg   camera %s"), Manifold.IsValid() ? Manifold->GetValveAngle() : 0.0f,
					CameraRovSeesWorkRov() ? TEXT("on target") : TEXT("NOT on target"));
				return ValveDone() && CameraRovSeesWorkRov();
			});
		AddObjective(TEXT("Work ROV: let go (Z) and stow the arm (B)."), [Stowed](float) { return Stowed(); });
		return;
	}

	AddObjective(TEXT("Fly to the manifold: bring the ROV within 3.5 m of the valve's T-handle (orange)."),
		[this](float) { return WorkRov.IsValid() && Manifold.IsValid() && FVector::Dist(WorkRov->GetActorLocation(), Manifold->GetHandleLocation()) < 360.0; });
	AddObjective(TEXT("Take the T-handle: open the jaw (Z), reach out (arrows, PgUp/PgDn, Home/End), close it around the handle (X). V = jaw camera; G holds station."),
		[this](float)
		{
			if (WorkRov.IsValid() && Manifold.IsValid())
			{
				Progress = FString::Printf(TEXT("finger tips %.0f cm from the handle"), FVector::Dist(WorkRov->GetManipulator()->GetJawTipLocation(), Manifold->GetHandleLocation()));
			}
			return Manifold.IsValid() && Manifold->IsGrabbed();
		});
	AddObjective(TEXT("Open the valve: a quarter turn of the wrist (T) until the indicator turns green."),
		[this, ValveDone](float)
		{
			Progress = FString::Printf(TEXT("valve %.0f / 90 deg%s"), Manifold.IsValid() ? Manifold->GetValveAngle() : 0.0f,
				Manifold.IsValid() && !Manifold->IsGrabbed() ? TEXT("   (handle not in the jaw)") : TEXT(""));
			return ValveDone();
		});
	AddObjective(TEXT("Let go (Z) and stow the arm (B)."), [Stowed](float) { return Stowed(); });
}

void AScenarioDirector::SetupStrongCurrent()
{
	ARovPawn* Rov = WorkRov.Get();
	SetWeather(int32(ESeaStatePreset::Slight), int32(ECurrentPreset::Strong));
	const FVector2D Spot = FindSpotWithDepth(30.0);	// on the shelf: a marker on the seabed within reach
	const UOceanSubsystem* Ocean = GetWorld()->GetSubsystem<UOceanSubsystem>();
	const FVector Flow = Ocean ? Ocean->GetCurrentVelocity(FVector(Spot, SeaLevel() - 300.0), Ocean->GetOceanTime()) : FVector::ForwardVector;
	const FVector Up = (-Flow).GetSafeNormal2D();	// up-current
	const float FromDeg = Up.Rotation().Yaw;

	// Bow into the current (how a DP ship sits in a strong current), ROV 5 m down-current of the stern at 15 m.
	PlaceShip(Spot, FromDeg, true);
	Rov->PrepareForScenario(true);
	Lars->QuickDeploy(SternPoint(15.0) - Up * 500.0, FromDeg);

	// Marker on the seabed 5 m up-current of the ship's centre: ~25 m to fly against the flow.
	const FVector2D MarkerXY = Spot + FVector2D(Up) * 500.0;
	Marker = GetWorld()->SpawnActor<AScenarioMarker>(AScenarioMarker::StaticClass(), FVector(MarkerXY, SeabedZ(MarkerXY)), FRotator::ZeroRotator);
	Hand(StartedBy.Get(), Rov);

	auto Distance = [this]()
	{
		return WorkRov.IsValid() && Marker.IsValid() ? FVector::Dist(WorkRov->GetActorLocation(), Marker->GetActorLocation() + FVector(0, 0, 200)) / 100.0 : 1.0e3;
	};
	AddObjective(TEXT("Fly up-current to the marker on the seabed (within 4 m of its top). ~2 kn of current, and the umbilical drags too."),
		[this, Distance](float)
		{
			Progress = FString::Printf(TEXT("marker %.0f m away   umbilical drag %.0f N"), Distance(), WorkRov.IsValid() ? WorkRov->GetTetherDragN() : 0.0f);
			return Distance() < 4.0;
		});
	AddObjective(TEXT("Hold station within 4 m of the marker for 60 s (G = automatic station keeping, H heading, J depth)."),
		[this, Distance](float Dt)
		{
			const bool bIn = Distance() < 4.0;
			HoldTimer = bIn ? HoldTimer + Dt : 0.0f;
			Progress = FString::Printf(TEXT("holding %.0f / 60 s%s"), HoldTimer, bIn ? TEXT("") : TEXT("   (out of range: timer reset)"));
			return HoldTimer >= 60.0f;
		});
}

void AScenarioDirector::SetupDPHold()
{
	ARovPawn* Rov = WorkRov.Get();
	SetWeather(int32(ESeaStatePreset::Slight), int32(ECurrentPreset::Moderate), 25.0f);
	PlaceShip(FVector2D(ShipHome.GetLocation()), 225.0f, false);	// drifting until the operator engages DP
	Rov->PrepareForScenario(true);
	Lars->QuickDeploy(SternPoint(20.0), Ship->GetActorRotation().Yaw);
	Hand(StartedBy.Get(), Ship.Get());

	auto DP = [this]() { return Ship.IsValid() ? Ship->FindComponentByClass<UDynamicPositioningComponent>() : nullptr; };
	AddObjective(TEXT("Engage DP (G) to hold the ship over the working ROV."),
		[DP](float) { return DP() && DP()->IsEngaged(); });
	AddObjective(TEXT("Hold position: stay within 3 m of the set point for 2 minutes (25 kn wind, 1.2 kn current)."),
		[this, DP](float Dt)
		{
			const UDynamicPositioningComponent* D = DP();
			const bool bIn = D && D->IsEngaged() && D->GetPositionErrorM() < 3.0f;
			HoldTimer = bIn ? HoldTimer + Dt : 0.0f;
			Progress = FString::Printf(TEXT("holding %.0f / 120 s   off station %.1f m"), HoldTimer, D ? D->GetPositionErrorM() : 0.0f);
			return HoldTimer >= 120.0f;
		});
}

// --- Running -------------------------------------------------------------------------------------------------------

void AScenarioDirector::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	if (!HasAuthority() || Scenario == EMaritimeScenario::Free || Current >= Checks.Num())
	{
		return;
	}
	if (Checks[Current](DeltaSeconds))
	{
		Objectives[Current].bDone = true;
		UE_LOG(LogTemp, Display, TEXT("[Scenario] '%s' objective %d/%d done at %s: %s"), *GetTitle(Scenario), Current + 1, Objectives.Num(),
			*Clock(GetElapsedSeconds()), *Objectives[Current].Text);
		USimRecorderSubsystem::Event(this, TEXT("scenario"), TEXT("Objective"), FString::Printf(TEXT("%d %s"), Current + 1, *Clock(GetElapsedSeconds())));
		++Current;
		HoldTimer = 0.0f;
		Progress.Reset();
		if (Current >= Objectives.Num())
		{
			FinishedElapsed = GetWorld()->GetTimeSeconds() - StartTime;
			UE_LOG(LogTemp, Display, TEXT("[Scenario] '%s' COMPLETE in %s"), *GetTitle(Scenario), *Clock(FinishedElapsed));
			USimRecorderSubsystem::Event(this, TEXT("scenario"), TEXT("Complete"), Clock(FinishedElapsed));
		}
	}
}
