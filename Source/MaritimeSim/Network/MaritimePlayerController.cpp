// MaritimeSim - the player's controller: switching vehicles through the server, hosting and joining.

#include "Network/MaritimePlayerController.h"
#include "UI/MaritimeHud.h"
#include "Control/PawnSwitch.h"
#include "Control/FreeCameraPawn.h"
#include "Environment/OceanSurface.h"
#include "Camera/PlayerCameraManager.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerState.h"
#include "Engine/Engine.h"
#include "Engine/LocalPlayer.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "EnhancedInputSubsystems.h"
#include "Scenario/ScenarioDirector.h"
#include "UI/ScenarioWidgets.h"
#include "UI/NavPanel.h"
#include "UI/ConsoleOverlay.h"
#include "Subsea/LarsSystem.h"
#include "Subsea/ManipulatorArmComponent.h"
#include "Vessels/VesselPawn.h"
#include "Net/UnrealNetwork.h"
#include "Subsea/RovPawn.h"
#include "Subsea/ForwardSonarComponent.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/SOverlay.h"
#include "Engine/GameViewportClient.h"
#include "Framework/Application/SlateApplication.h"
#include "Misc/App.h"

namespace
{
	// Names for the messages, written out: an enum's UMETA(DisplayName) exists only in the editor, so a packaged game
	// would print the raw names ("VeryRough").
	const TCHAR* SeaPresetName(ESeaStatePreset P)
	{
		switch (P)
		{
		case ESeaStatePreset::Manual:		return TEXT("Manual (the measured day of the Gunnerus)");
		case ESeaStatePreset::Calm:			return TEXT("Smooth, sea state 2 (Hs 0.5 m, wind 8 kn)");
		case ESeaStatePreset::Slight:		return TEXT("Slight, sea state 3 (Hs 0.9 m, wind 12 kn)");
		case ESeaStatePreset::Moderate:		return TEXT("Moderate, sea state 4 (Hs 1.6 m, wind 16 kn)");
		case ESeaStatePreset::Rough:		return TEXT("Rough, sea state 5 (Hs 2.9 m, wind 24 kn)");
		case ESeaStatePreset::VeryRough:	return TEXT("Very rough, sea state 6 (Hs 4.6 m, wind 32 kn)");
		default:							return TEXT("Custom");
		}
	}

	const TCHAR* CurrentPresetName(ECurrentPreset P)
	{
		switch (P)
		{
		case ECurrentPreset::None:		return TEXT("No current");
		case ECurrentPreset::Calm:		return TEXT("Calm (0.3 kn tide)");
		case ECurrentPreset::Moderate:	return TEXT("Moderate (1 kn tide + 0.3 kn drift)");
		case ECurrentPreset::Strong:	return TEXT("Strong (2 kn tide + 0.5 kn drift)");
		default:						return TEXT("Custom");
		}
	}
}

void AMaritimePlayerController::BeginPlay()
{
	Super::BeginPlay();
	if (IsLocalController() && GEngine)
	{
		const ENetMode Mode = GetNetMode();
		const FString How = Mode == NM_Client ? TEXT("connected to a host")
			: Mode == NM_ListenServer ? TEXT("HOSTING: others can join with  Join <this PC's IP>")
			: TEXT("single player.  Console (`): Host = open for others,  Join <ip> = join a host");
		UMaritimeHudSubsystem::Line(this, 1097, 12.0f, FColor::Cyan, TEXT("MULTIPLAYER  ") + How);
	}
	if (IsLocalController())
	{
		// Objective panel (top right) for every player; the scenario menu opens by itself for whoever runs the
		// session (single player or host), unless this is an automatic test run.
		if (UGameViewportClient* Viewport = GetWorld()->GetGameViewport())
		{
			ScenarioPanel = SNew(SScenarioPanel).World(GetWorld());
			Viewport->AddViewportWidgetContent(ScenarioPanel.ToSharedRef(), 5);
			// The operator screen over the whole view (pilot overlay, conning display, LARS panel); the data page (I) on
			// the left; the navigation display (sonar + USBL) bottom right, above the screen's data strip.
			ConsoleOverlay = SNew(SConsoleOverlay).World(GetWorld());
			Viewport->AddViewportWidgetContent(ConsoleOverlay.ToSharedRef(), 2);
			HudPanel = SNew(SMaritimeHud).World(GetWorld());
			HudLayer = SNew(SOverlay) + SOverlay::Slot().HAlign(HAlign_Left).VAlign(VAlign_Top).Padding(FMargin(12.0f, 12.0f, 0.0f, 0.0f))[HudPanel.ToSharedRef()];
			Viewport->AddViewportWidgetContent(HudLayer.ToSharedRef(), 3);
			NavPanel = SNew(SNavPanel).World(GetWorld());
			NavLayer = SNew(SOverlay) + SOverlay::Slot().HAlign(HAlign_Right).VAlign(VAlign_Bottom).Padding(FMargin(0.0f, 0.0f, 12.0f, 12.0f + SConsoleOverlay::StripHeight))[NavPanel.ToSharedRef()];
			Viewport->AddViewportWidgetContent(NavLayer.ToSharedRef(), 4);
		}
		if (GetNetMode() != NM_Client && !FApp::IsUnattended())
		{
			MenuDelay = 1.0f;
		}
	}
}

void AMaritimePlayerController::EndPlay(const EEndPlayReason::Type Reason)
{
	if (UGameViewportClient* Viewport = GetWorld() ? GetWorld()->GetGameViewport() : nullptr)
	{
		if (ScenarioPanel.IsValid())
		{
			Viewport->RemoveViewportWidgetContent(ScenarioPanel.ToSharedRef());
		}
		if (ScenarioMenu.IsValid())
		{
			Viewport->RemoveViewportWidgetContent(ScenarioMenu.ToSharedRef());
		}
		if (HudLayer.IsValid())
		{
			Viewport->RemoveViewportWidgetContent(HudLayer.ToSharedRef());
		}
		if (ConsoleOverlay.IsValid())
		{
			Viewport->RemoveViewportWidgetContent(ConsoleOverlay.ToSharedRef());
		}
		if (NavLayer.IsValid())
		{
			Viewport->RemoveViewportWidgetContent(NavLayer.ToSharedRef());
		}
	}
	ScenarioPanel.Reset();
	ScenarioMenu.Reset();
	Super::EndPlay(Reason);
}

void AMaritimePlayerController::PlayerTick(float DeltaTime)
{
	Super::PlayerTick(DeltaTime);
	if (MenuDelay > 0.0f)
	{
		MenuDelay -= DeltaTime;
		if (MenuDelay <= 0.0f && !ScenarioMenu.IsValid())
		{
			ToggleScenarioMenu();
		}
	}
	if (!ScenarioMenu.IsValid() && WasInputKeyJustPressed(EKeys::O))
	{
		ToggleScenarioMenu();
	}
	if (!ScenarioMenu.IsValid())
	{
		RunStation(DeltaTime);
	}
	// Navigation display: N shows/hides it, comma and period step the sonar range.
	if (UMaritimeHudSubsystem* HudSystem = GetWorld()->GetSubsystem<UMaritimeHudSubsystem>(); HudSystem && !ScenarioMenu.IsValid())
	{
		if (WasInputKeyJustPressed(EKeys::N))
		{
			HudSystem->bNavPanel = !HudSystem->bNavPanel;
		}
		if (WasInputKeyJustPressed(EKeys::I))
		{
			HudSystem->CycleDetail();	// operator screen -> all data and keys -> off
		}
		if (ARovPawn* Rov = SNavPanel::FindRov(GetWorld()); Rov && Rov->GetSonar())
		{
			if (WasInputKeyJustPressed(EKeys::Comma)) { Rov->GetSonar()->StepRange(-1); }
			if (WasInputKeyJustPressed(EKeys::Period)) { Rov->GetSonar()->StepRange(1); }
		}
	}
}

// --- Crew stations ------------------------------------------------------------------------------------------------

void AMaritimePlayerController::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);
	DOREPLIFETIME_CONDITION(AMaritimePlayerController, CrewStation, COND_OwnerOnly);
	DOREPLIFETIME_CONDITION(AMaritimePlayerController, StationTarget, COND_OwnerOnly);
}

void AMaritimePlayerController::Station(const FString& Name)
{
	const FString N = Name.ToLower();
	ChooseStation(N.StartsWith(TEXT("a")) ? ECrewStation::ArmCoPilot : N.StartsWith(TEXT("l")) ? ECrewStation::LarsOperator : ECrewStation::Vehicle);
}

void AMaritimePlayerController::ChooseStation(ECrewStation NewStation)
{
	if (HasAuthority())
	{
		SetStationOnServer(NewStation);
	}
	else
	{
		ServerSetStation(NewStation);
	}
}

void AMaritimePlayerController::ServerSetStation_Implementation(ECrewStation NewStation)
{
	SetStationOnServer(NewStation);
}

void AMaritimePlayerController::SetStationOnServer(ECrewStation NewStation)
{
	if (NewStation == ECrewStation::Vehicle)
	{
		PossessNextFreeDrivable();
		return;
	}
	// Which vehicle to assist: one that another player drives, if any; otherwise the ship with the LARS / its ROV.
	AActor* Target = nullptr;
	if (NewStation == ECrewStation::ArmCoPilot)
	{
		ARovPawn* Fallback = nullptr;
		for (TActorIterator<ARovPawn> It(GetWorld()); It && !Target; ++It)
		{
			if (It->HasCoPilot())
			{
				continue;	// that arm already has a co-pilot
			}
			if (It->GetController() && It->GetController() != this)
			{
				Target = *It;
			}
			Fallback = (!Fallback || It->GetHomeVessel()) ? *It : Fallback;
		}
		Target = Target ? Target : Fallback;
	}
	else
	{
		for (TActorIterator<AVesselPawn> It(GetWorld()); It; ++It)
		{
			if (It->GetLars() && (!Target || (It->GetController() && It->GetController() != this)))
			{
				Target = *It;
			}
		}
	}
	if (!Target)
	{
		ClientMessage(NewStation == ECrewStation::ArmCoPilot ? TEXT("No ROV to assist") : TEXT("No vessel with a LARS to operate"));
		return;
	}
	// Leave the current vehicle (it keeps running for whoever takes it) and watch the assisted one.
	APawn* Current = GetPawn();
	if (Current)
	{
		UnPossess();
		if (AFreeCameraPawn* Free = Cast<AFreeCameraPawn>(Current))
		{
			Free->Destroy();
		}
	}
	CrewStation = NewStation;
	StationTarget = Target;
	SetViewTarget(Target);
	OnRep_Station();
}

void AMaritimePlayerController::OnRep_Station()
{
	if (!IsLocalController())
	{
		return;
	}
	if (CrewStation != ECrewStation::Vehicle && StationTarget)
	{
		// No vehicle of our own: no key mappings of a previous one, and the view on the assisted vehicle.
		if (UEnhancedInputLocalPlayerSubsystem* Subsystem = ULocalPlayer::GetSubsystem<UEnhancedInputLocalPlayerSubsystem>(GetLocalPlayer()))
		{
			Subsystem->ClearAllMappings();
		}
		SetViewTarget(StationTarget);
		bJawView = true;
		if (ARovPawn* Rov = Cast<ARovPawn>(StationTarget))
		{
			Rov->ShowJawView(true);
		}
	}
}

void AMaritimePlayerController::ServerArmInput_Implementation(const FRovPilotInput& In)
{
	if (ARovPawn* Rov = CrewStation == ECrewStation::ArmCoPilot ? Cast<ARovPawn>(StationTarget) : nullptr)
	{
		Rov->ApplyCoPilotInput(In);
	}
}

void AMaritimePlayerController::ServerLarsWinch_Implementation(int8 Winch)
{
	if (AVesselPawn* Vessel = CrewStation == ECrewStation::LarsOperator ? Cast<AVesselPawn>(StationTarget) : nullptr)
	{
		Vessel->SetOperatorWinch(Winch / 127.0f);
	}
}

void AMaritimePlayerController::ServerStationAction_Implementation(uint8 Action)
{
	if (ARovPawn* Rov = CrewStation == ECrewStation::ArmCoPilot ? Cast<ARovPawn>(StationTarget) : nullptr)
	{
		Rov->RequestAction(ERovAction::ArmStow);	// the only button on the arm station
	}
	else if (AVesselPawn* Vessel = CrewStation == ECrewStation::LarsOperator ? Cast<AVesselPawn>(StationTarget) : nullptr)
	{
		FString Message;
		Vessel->LarsCommand(static_cast<EVesselAction>(Action), Message);
		ClientMessage(Message);
	}
}

void AMaritimePlayerController::ScriptedStationAction(uint8 Action)
{
	if (HasAuthority())
	{
		ServerStationAction_Implementation(Action);
	}
	else
	{
		ServerStationAction(Action);
	}
}

void AMaritimePlayerController::RunStation(float DeltaTime)
{
	if (CrewStation == ECrewStation::Vehicle || !StationTarget || !IsLocalController())
	{
		return;
	}
	const FColor Info(140, 220, 255);
	auto Axis = [this](const FKey& Plus, const FKey& Minus) { return (IsInputKeyDown(Plus) ? 1.0f : 0.0f) - (IsInputKeyDown(Minus) ? 1.0f : 0.0f); };
	if (WasInputKeyJustPressed(EKeys::Tab))
	{
		ChooseStation(ECrewStation::Vehicle);
		return;
	}
	StationSendTimer += DeltaTime;

	if (ARovPawn* Rov = Cast<ARovPawn>(StationTarget))
	{
		// Arm station: the same switches as the pilot's arm keys, sent to the server for that ROV.
		FRovPilotInput In;
		In.Arm[0] = FRovPilotInput::Pack(Axis(EKeys::Right, EKeys::Left));
		In.Arm[1] = FRovPilotInput::Pack(Axis(EKeys::Down, EKeys::Up));
		In.Arm[2] = FRovPilotInput::Pack(Axis(EKeys::PageUp, EKeys::PageDown));
		In.Arm[3] = FRovPilotInput::Pack(Axis(EKeys::Home, EKeys::End));
		In.Arm[4] = FRovPilotInput::Pack(Axis(EKeys::T, EKeys::R));
		In.Jaw = FRovPilotInput::Pack(Axis(EKeys::Z, EKeys::X));
		if (ScriptedArmInput.IsSet())
		{
			In = ScriptedArmInput.GetValue();
		}
		const bool bChanged = !(In == LastArmSent);
		if ((bChanged && StationSendTimer >= 1.0f / 30.0f) || StationSendTimer >= 0.25f)
		{
			HasAuthority() ? ServerArmInput_Implementation(In) : ServerArmInput(In);
			LastArmSent = In;
			StationSendTimer = 0.0f;
		}
		if (WasInputKeyJustPressed(EKeys::B))
		{
			HasAuthority() ? ServerStationAction_Implementation(0) : ServerStationAction(0);
		}
		if (WasInputKeyJustPressed(EKeys::V))
		{
			bJawView = !bJawView;
			Rov->ShowJawView(bJawView);
		}
		const UManipulatorArmComponent* Arm = Rov->GetManipulator();
		const AController* Pilot = Rov->GetController();
		UMaritimeHudSubsystem::Line(this, 1002, 0.0f, FColor::Silver, TEXT("Left/Right swing  Up/Down shoulder  PgUp/PgDn elbow  Home/End wrist  R/T rotate  Z open  X close  B stow  V camera  |  Tab: leave the station"));
		UMaritimeHudSubsystem::Line(this, 1001, 0.0f, Info, FString::Printf(
			TEXT("ARM       swing %+4.0f  shoulder %+4.0f  elbow %+4.0f  wrist %+4.0f  rotate %+4.0f deg  jaw %4.1f cm   depth %.1f m"),
			Arm->GetJointAngle(EArmJoint::Slew), Arm->GetJointAngle(EArmJoint::Shoulder), Arm->GetJointAngle(EArmJoint::Elbow),
			Arm->GetJointAngle(EArmJoint::WristPitch), FMath::UnwindDegrees(Arm->GetJointAngle(EArmJoint::WristRotate)), Arm->GetJawOpeningCm(), Rov->GetDepthM()));
		UMaritimeHudSubsystem::Line(this, 1000, 0.0f, FColor::Orange, FString::Printf(TEXT("ARM CO-PILOT  -  %s  (pilot: %s)"), *Rov->GetName(),
			Pilot && Pilot->PlayerState ? *Pilot->PlayerState->GetPlayerName() : TEXT("nobody")));
	}
	else if (AVesselPawn* Vessel = Cast<AVesselPawn>(StationTarget))
	{
		// LARS console: launch, recover, heave compensation and the winch lever.
		const int8 Winch = FRovPilotInput::Pack(Axis(EKeys::Up, EKeys::Down));
		if (Winch != 0 && StationSendTimer >= 0.1f)
		{
			HasAuthority() ? ServerLarsWinch_Implementation(Winch) : ServerLarsWinch(Winch);
			StationSendTimer = 0.0f;
		}
		const TPair<FKey, EVesselAction> Buttons[] = { { EKeys::L, EVesselAction::LarsLaunch }, { EKeys::K, EVesselAction::LarsRecover }, { EKeys::P, EVesselAction::LarsHeaveCompensation } };
		for (const auto& Button : Buttons)
		{
			if (WasInputKeyJustPressed(Button.Key))
			{
				HasAuthority() ? ServerStationAction_Implementation(uint8(Button.Value)) : ServerStationAction(uint8(Button.Value));
			}
		}
		UMaritimeHudSubsystem::Line(this, 1030, 0.0f, FColor::Silver, TEXT("L launch   K recover   P heave compensation   Up/Down: winch haul in / pay out   |  Tab: leave the station"));
		if (const ALarsSystem* Lars = Vessel->GetLars())
		{
			TArray<FString> Lines;
			TArray<FColor> Colors;
			Lars->GetStatusLines(Lines, Colors);
			if (Lines.Num() > 0 && Lines.Last().StartsWith(TEXT("LARS keys")))
			{
				Lines.Pop();	// the station's own key line (1030) says it already
				Colors.Pop();
			}
			for (int32 i = Lines.Num() - 1; i >= 0; --i)
			{
				UMaritimeHudSubsystem::Line(this, 1019 - i, 0.0f, Colors[i], Lines[i]);
			}
		}
		const AController* Helm = Vessel->GetController();
		UMaritimeHudSubsystem::Line(this, 1000, 0.0f, FColor::Orange, FString::Printf(TEXT("LARS OPERATOR  -  %s  (helm: %s)"), *Vessel->GetName(),
			Helm && Helm->PlayerState ? *Helm->PlayerState->GetPlayerName() : TEXT("nobody")));
	}
}

// --- Scenarios ----------------------------------------------------------------------------------------------------

void AMaritimePlayerController::Hud()
{
	if (UMaritimeHudSubsystem* HudSystem = GetWorld()->GetSubsystem<UMaritimeHudSubsystem>())
	{
		HudSystem->bVisible = !HudSystem->bVisible;
	}
}

void AMaritimePlayerController::ToggleScenarioMenu()
{
	if (WeatherPanel.IsValid())
	{
		CloseWeatherPanel();
		return;
	}
	if (ScenarioMenu.IsValid())
	{
		CloseScenarioMenu();
		return;
	}
	UGameViewportClient* Viewport = GetWorld()->GetGameViewport();
	if (!Viewport || !IsLocalController())
	{
		return;
	}
	const ENetMode Net = GetNetMode();
	ScenarioMenu = SNew(SScenarioMenu)
		.bCanPickScenario(Net != NM_Client)
		.SessionText(Net == NM_Client ? TEXT("connected to a host") : Net == NM_ListenServer ? TEXT("hosting (others join with this PC's IP)") : TEXT("single player"))
		.bInSession(Net == NM_Client || Net == NM_ListenServer)
		.LeaveText(Net == NM_Client ? TEXT("Leave the session (back to single player)") : TEXT("Stop hosting (back to single player)"))
		.OnChosen(FOnScenarioChosen::CreateUObject(this, &AMaritimePlayerController::ChooseScenario))
		.OnHost(FSimpleDelegate::CreateWeakLambda(this, [this]() { CloseScenarioMenu(); Host(); }))
		.OnLeave(FSimpleDelegate::CreateWeakLambda(this, [this]() { CloseScenarioMenu(); Leave(); }))
		.OnJoin(FOnJoinAddress::CreateWeakLambda(this, [this](const FString& Address) { CloseScenarioMenu(); Join(Address); }))
		.OnStation(FOnStationChosen::CreateWeakLambda(this, [this](int32 Which) { CloseScenarioMenu(); ChooseStation(static_cast<ECrewStation>(Which)); }))
		.OnClose(FSimpleDelegate::CreateUObject(this, &AMaritimePlayerController::CloseScenarioMenu))
		.WeatherText(WeatherIsChanging() ? TEXT("Changing (fronts pass)  ->  make it steady") : TEXT("Steady  ->  let it change (fronts, wind, sea)"))
		.OnWeather(FSimpleDelegate::CreateWeakLambda(this, [this]() { CloseScenarioMenu(); ToggleWeather(); }))
		.OnWeatherMore(FSimpleDelegate::CreateWeakLambda(this, [this]() { CloseScenarioMenu(); OpenWeatherPanel(); }));
	Viewport->AddViewportWidgetContent(ScenarioMenu.ToSharedRef(), 20);
	FInputModeUIOnly Mode;
	Mode.SetWidgetToFocus(ScenarioMenu);
	SetInputMode(Mode);
	SetShowMouseCursor(true);
}

void AMaritimePlayerController::CloseScenarioMenu()
{
	if (UGameViewportClient* Viewport = GetWorld()->GetGameViewport(); Viewport && ScenarioMenu.IsValid())
	{
		Viewport->RemoveViewportWidgetContent(ScenarioMenu.ToSharedRef());
	}
	ScenarioMenu.Reset();
	SetInputMode(FInputModeGameOnly());
	SetShowMouseCursor(false);
}

void AMaritimePlayerController::OpenWeatherPanel()
{
	UGameViewportClient* Viewport = GetWorld()->GetGameViewport();
	if (!Viewport || !IsLocalController() || WeatherPanel.IsValid())
	{
		return;
	}
	WeatherPanel = SNew(SWeatherPanel)
		.World(GetWorld())
		.bCanEdit(GetNetMode() != NM_Client)
		.OnCommand(FOnWeatherCommand::CreateWeakLambda(this, [this](const FString& Command)
		{
			// The same console commands as typed by hand (and by the tests); '!' first closes the panel.
			if (Command.StartsWith(TEXT("!")))
			{
				CloseWeatherPanel();
				ConsoleCommand(Command.Mid(1));
				return;
			}
			ConsoleCommand(Command);
		}))
		.OnClose(FSimpleDelegate::CreateUObject(this, &AMaritimePlayerController::CloseWeatherPanel));
	Viewport->AddViewportWidgetContent(WeatherPanel.ToSharedRef(), 21);
	FInputModeUIOnly Mode;
	Mode.SetWidgetToFocus(WeatherPanel);
	SetInputMode(Mode);
	SetShowMouseCursor(true);
}

void AMaritimePlayerController::CloseWeatherPanel()
{
	if (UGameViewportClient* Viewport = GetWorld()->GetGameViewport(); Viewport && WeatherPanel.IsValid())
	{
		Viewport->RemoveViewportWidgetContent(WeatherPanel.ToSharedRef());
	}
	WeatherPanel.Reset();
	SetInputMode(FInputModeGameOnly());
	SetShowMouseCursor(false);
}

void AMaritimePlayerController::ChooseScenario(EMaritimeScenario Which)
{
	CloseScenarioMenu();
	ServerStartScenario(static_cast<uint8>(Which));
}

void AMaritimePlayerController::Scenario(const FString& Name)
{
	EMaritimeScenario Which;
	if (!AScenarioDirector::ParseName(Name, Which))
	{
		ClientMessage(TEXT("Scenario launch | deep | valve | current | dp | joint | free"));
		return;
	}
	ServerStartScenario(static_cast<uint8>(Which));
}

void AMaritimePlayerController::ServerStartScenario_Implementation(uint8 Which)
{
	// Only the host (or single player) runs scenarios: they move everybody's ship and weather.
	if (!IsLocalController() && GetNetMode() != NM_Standalone)
	{
		return;
	}
	if (AScenarioDirector* Director = AScenarioDirector::FindOrSpawn(GetWorld()))
	{
		Director->StartScenario(Which < uint8(EMaritimeScenario::Count) ? static_cast<EMaritimeScenario>(Which) : EMaritimeScenario::Free, this);
	}
}

void AMaritimePlayerController::AcknowledgePossession(APawn* P)
{
	// The old vehicle's key mappings would fight with the new one's (same keys, different actions): drop them all;
	// the new pawn adds its own right after, in SetupPlayerInputComponent.
	if (UEnhancedInputLocalPlayerSubsystem* Subsystem = ULocalPlayer::GetSubsystem<UEnhancedInputLocalPlayerSubsystem>(GetLocalPlayer()))
	{
		Subsystem->ClearAllMappings();
	}
	Super::AcknowledgePossession(P);
}

// --- Vehicle switching --------------------------------------------------------------------------------------------

void AMaritimePlayerController::RequestNextDrivable()
{
	if (HasAuthority())
	{
		PossessNextFreeDrivable();
	}
	else
	{
		ServerNextDrivable();
	}
}

void AMaritimePlayerController::ServerNextDrivable_Implementation()
{
	PossessNextFreeDrivable();
}

void AMaritimePlayerController::PossessNextFreeDrivable()
{
	// Taking a vehicle means leaving an assist station.
	CrewStation = ECrewStation::Vehicle;
	StationTarget = nullptr;

	TArray<APawn*> Drivable;
	for (TActorIterator<APawn> It(GetWorld()); It; ++It)
	{
		// A vehicle driven by another player is not available.
		const AController* Other = It->GetController();
		if (It->Tags.Contains(MaritimeControl::DrivableTag) && (!Other || Other == this))
		{
			Drivable.Add(*It);
		}
	}
	if (Drivable.Num() == 0)
	{
		return;
	}
	APawn* Current = GetPawn();
	const int32 Index = Drivable.IndexOfByKey(Current);
	APawn* Next = Drivable[(Index + 1) % Drivable.Num()];
	if (Next == Current)
	{
		return;
	}
	// The pawn left behind keeps running (a vessel keeps its throttle and autopilot, the ROV its auto modes),
	// like a real vehicle whose crew stays on watch.
	Possess(Next);
	SetControlRotation(FRotator(-12.0f, Next->GetActorRotation().Yaw, 0.0f));
	if (AFreeCameraPawn* Free = Cast<AFreeCameraPawn>(Current))
	{
		Free->Destroy();
	}
}

void AMaritimePlayerController::RequestFreeCamera()
{
	if (HasAuthority())
	{
		ToggleFreeCameraOnServer();
	}
	else
	{
		ServerFreeCamera();
	}
}

void AMaritimePlayerController::ServerFreeCamera_Implementation()
{
	ToggleFreeCameraOnServer();
}

void AMaritimePlayerController::ToggleFreeCameraOnServer()
{
	APawn* Current = GetPawn();
	if (AFreeCameraPawn* Free = Cast<AFreeCameraPawn>(Current))
	{
		// Back to the vehicle, which kept running while we were away (unless someone else took it meanwhile).
		APawn* Back = Free->ReturnPawn.Get();
		if (Back && (!Back->GetController() || Back->GetController() == this))
		{
			Possess(Back);
			SetControlRotation(FRotator(-12.0f, Back->GetActorRotation().Yaw, 0.0f));
			Free->Destroy();
		}
		else
		{
			PossessNextFreeDrivable();
		}
		return;
	}

	// Start the free camera exactly where the current view is, looking the same way.
	const FVector Location = PlayerCameraManager ? PlayerCameraManager->GetCameraLocation() : (Current ? Current->GetActorLocation() : FVector::ZeroVector);
	const FRotator Rotation = PlayerCameraManager ? PlayerCameraManager->GetCameraRotation() : FRotator::ZeroRotator;
	FActorSpawnParameters Params;
	Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	Params.Owner = this;
	if (AFreeCameraPawn* Free = GetWorld()->SpawnActor<AFreeCameraPawn>(AFreeCameraPawn::StaticClass(), Location, Rotation, Params))
	{
		Free->ReturnPawn = Current;
		Possess(Free);
		SetControlRotation(Rotation);
	}
}

// --- Hosting and joining -----------------------------------------------------------------------------------------

void AMaritimePlayerController::Host()
{
	// "?listen" reopens the map as a listen server: this PC plays and hosts at the same time.
	ConsoleCommand(TEXT("open /Game/Maps/L_Ocean?listen"));
}

void AMaritimePlayerController::Leave()
{
	// Opening the map without "?listen" (and without an address) is a plain single-player game again.
	ConsoleCommand(TEXT("open /Game/Maps/L_Ocean"));
}

void AMaritimePlayerController::Join(const FString& Address)
{
	if (Address.IsEmpty())
	{
		ClientMessage(TEXT("Join <ip>   e.g.  Join 192.168.0.10"));
		return;
	}
	ClientTravel(Address, TRAVEL_Absolute);
}

void AMaritimePlayerController::Current(const FString& Preset)
{
	const FString P = Preset.ToLower();
	const ECurrentPreset Which = P.StartsWith(TEXT("n")) ? ECurrentPreset::None : P.StartsWith(TEXT("c")) ? ECurrentPreset::Calm
		: P.StartsWith(TEXT("s")) ? ECurrentPreset::Strong : ECurrentPreset::Moderate;
	if (HasAuthority())
	{
		ServerSetCurrent_Implementation(static_cast<uint8>(Which));
	}
	else
	{
		ServerSetCurrent(static_cast<uint8>(Which));
	}
}

void AMaritimePlayerController::ServerSetCurrent_Implementation(uint8 Preset)
{
	for (TActorIterator<AOceanSurface> It(GetWorld()); It; ++It)
	{
		It->SetCurrentPreset(static_cast<ECurrentPreset>(FMath::Min<uint8>(Preset, uint8(ECurrentPreset::Custom))));
		const FString Name = CurrentPresetName(static_cast<ECurrentPreset>(Preset));
		if (GEngine)
		{
			UMaritimeHudSubsystem::Line(this, 1096, 6.0f, FColor::Cyan, TEXT("CURRENT set to ") + Name);
		}
	}
}

void AMaritimePlayerController::Sea(const FString& Preset)
{
	const FString P = Preset.ToLower();
	const ESeaStatePreset Which = P.StartsWith(TEXT("sl")) ? ESeaStatePreset::Slight
		: P.StartsWith(TEXT("c")) || P.StartsWith(TEXT("s")) ? ESeaStatePreset::Calm
		: P.StartsWith(TEXT("v")) ? ESeaStatePreset::VeryRough : P.StartsWith(TEXT("r")) ? ESeaStatePreset::Rough
		: P.StartsWith(TEXT("ma")) ? ESeaStatePreset::Manual : ESeaStatePreset::Moderate;
	if (HasAuthority())
	{
		ServerSetSea_Implementation(static_cast<uint8>(Which));
	}
	else
	{
		ServerSetSea(static_cast<uint8>(Which));
	}
}

void AMaritimePlayerController::ServerSetSea_Implementation(uint8 Preset)
{
	for (TActorIterator<AOceanSurface> It(GetWorld()); It; ++It)
	{
		It->SetSeaStatePreset(static_cast<ESeaStatePreset>(FMath::Min<uint8>(Preset, uint8(ESeaStatePreset::Custom))));
		if (GEngine)
		{
			UMaritimeHudSubsystem::Line(this, 1096, 6.0f, FColor::Cyan, FString(TEXT("SEA STATE set to ")) + SeaPresetName(static_cast<ESeaStatePreset>(Preset)));
		}
	}
}

void AMaritimePlayerController::Weather(const FString& Mode)
{
	const bool bChanging = !Mode.ToLower().StartsWith(TEXT("s")) && !Mode.ToLower().StartsWith(TEXT("off"));
	HasAuthority() ? ServerSetWeather_Implementation(bChanging) : ServerSetWeather(bChanging);
}

bool AMaritimePlayerController::WeatherIsChanging() const
{
	for (TActorIterator<AOceanSurface> It(GetWorld()); It; ++It)
	{
		return It->IsDynamicWeather();
	}
	return false;
}

void AMaritimePlayerController::ToggleWeather()
{
	const bool bNow = WeatherIsChanging();
	HasAuthority() ? ServerSetWeather_Implementation(!bNow) : ServerSetWeather(!bNow);
}

void AMaritimePlayerController::ServerSetWeather_Implementation(bool bChanging)
{
	for (TActorIterator<AOceanSurface> It(GetWorld()); It; ++It)
	{
		It->SetDynamicWeather(bChanging);
		UMaritimeHudSubsystem::Line(this, 1096, 8.0f, FColor::Cyan, bChanging
			? FString(TEXT("WEATHER: changing - fronts pass by themselves (wind, sea, clouds); the LARS panel shows the forecast"))
			: FString(TEXT("WEATHER: steady - stays as it is now")));
		break;
	}
}

void AMaritimePlayerController::RealWeather(const FString& Where)
{
	if (!HasAuthority())
	{
		UMaritimeHudSubsystem::Line(this, 1096, 6.0f, FColor::Orange, TEXT("Only the host sets the weather"));
		return;
	}
	AOceanSurface* Ocean = nullptr;
	for (TActorIterator<AOceanSurface> It(GetWorld()); It; ++It)
	{
		Ocean = *It;
		break;
	}
	const TArrayView<const FRealWeatherSite> Sites = GetRealWeatherSites();
	TArray<FString> Words;
	Where.Replace(TEXT(","), TEXT(" ")).ParseIntoArrayWS(Words);
	if (!Ocean || Words.Num() == 0)
	{
		FString List;
		for (int32 i = 0; i < Sites.Num(); ++i)
		{
			List += FString::Printf(TEXT("%d %s   "), i + 1, Sites[i].Name);
		}
		UMaritimeHudSubsystem::Line(this, 1096, 10.0f, FColor::Cyan, TEXT("RealWeather <number> or <latitude> <longitude>:  ") + List);
		return;
	}
	if (Words.Num() >= 2 && Words[0].IsNumeric() && Words[1].IsNumeric())
	{
		const double Lat = FCString::Atod(*Words[0]);
		const double Lon = FCString::Atod(*Words[1]);
		if (FMath::Abs(Lat) > 90.0 || FMath::Abs(Lon) > 180.0)
		{
			UMaritimeHudSubsystem::Line(this, 1096, 6.0f, FColor::Orange, TEXT("Latitude -90..90, longitude -180..180"));
			return;
		}
		Ocean->StartRealWeather(FString::Printf(TEXT("%.2f, %.2f"), Lat, Lon), Lat, Lon);
	}
	else
	{
		const int32 Index = FCString::Atoi(*Words[0]) - 1;
		const FRealWeatherSite* Site = Sites.IsValidIndex(Index) ? &Sites[Index] : nullptr;
		for (const FRealWeatherSite& S : Sites)
		{
			Site = Site ? Site : (FString(S.Name).Contains(Words[0]) ? &S : nullptr);
		}
		if (!Site)
		{
			UMaritimeHudSubsystem::Line(this, 1096, 6.0f, FColor::Orange, TEXT("No such place: RealWeather lists them"));
			return;
		}
		Ocean->StartRealWeather(Site->Name, Site->Latitude, Site->Longitude);
	}
	UMaritimeHudSubsystem::Line(this, 1096, 6.0f, FColor::Cyan, TEXT("REAL WEATHER: ") + Ocean->GetRealWeatherStatus());
}

void AMaritimePlayerController::CustomWeather(const FString& Field, float Delta)
{
	if (!HasAuthority())
	{
		UMaritimeHudSubsystem::Line(this, 1096, 6.0f, FColor::Orange, TEXT("Only the host sets the weather"));
		return;
	}
	const FString F = Field.ToLower();
	const ECustomWeather Which = F == TEXT("windfrom") ? ECustomWeather::WindFrom : F.StartsWith(TEXT("wind")) ? ECustomWeather::WindKn
		: F == TEXT("period") ? ECustomWeather::WaveTp : F.StartsWith(TEXT("wave")) ? ECustomWeather::WaveHs
		: F == TEXT("swellfrom") ? ECustomWeather::SwellFrom : F.StartsWith(TEXT("swell")) ? ECustomWeather::SwellHs
		: F == TEXT("currentto") ? ECustomWeather::CurrentTo : ECustomWeather::CurrentKn;
	for (TActorIterator<AOceanSurface> It(GetWorld()); It; ++It)
	{
		It->AdjustCustom(Which, Delta);
		break;
	}
}

void AMaritimePlayerController::Wind(float SpeedKn, float FromDeg)
{
	if (HasAuthority())
	{
		ServerSetWind_Implementation(SpeedKn, FromDeg);
	}
	else
	{
		ServerSetWind(SpeedKn, FromDeg);
	}
}

void AMaritimePlayerController::ServerSetWind_Implementation(float SpeedKn, float FromDeg)
{
	for (TActorIterator<AOceanSurface> It(GetWorld()); It; ++It)
	{
		// Same Hs and Tp: a new speed leaves the waves as they are; a new direction turns the wind sea with it.
		FSeaState Sea = It->GetSeaStateSettings();
		Sea.WindSpeedKn = FMath::Clamp(SpeedKn, 0.0f, 70.0f);
		if (FromDeg >= 0.0f)
		{
			Sea.WindFromDeg = FromDeg;
		}
		It->SetCustomSeaState(Sea);
		if (GEngine)
		{
			UMaritimeHudSubsystem::Line(this, 1096, 6.0f, FColor::Cyan, FString::Printf(TEXT("WIND set to %.0f kn from %03.0f deg"), Sea.WindSpeedKn, Sea.WindFromDeg));
		}
	}
}

void AMaritimePlayerController::Players()
{
	for (TActorIterator<APawn> It(GetWorld()); It; ++It)
	{
		if (!It->Tags.Contains(MaritimeControl::DrivableTag))
		{
			continue;
		}
		const AController* C = It->GetController();
		const FString Who = C && C->PlayerState ? C->PlayerState->GetPlayerName() : FString(TEXT("(free)"));
		ClientMessage(FString::Printf(TEXT("%s  <-  %s"), *It->GetName(), *Who));
		if (GEngine)
		{
			UMaritimeHudSubsystem::Line(this, -1, 8.0f, FColor::Cyan, FString::Printf(TEXT("%s  <-  %s"), *It->GetName(), *Who));
		}
	}
}
