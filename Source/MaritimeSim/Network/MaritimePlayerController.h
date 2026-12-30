// MaritimeSim - the player's controller: switching vehicles through the server, hosting and joining.

#pragma once

#include "CoreMinimal.h"
#include "GameFramework/PlayerController.h"
#include "Subsea/RovPawn.h"
#include "MaritimePlayerController.generated.h"

/** Where a player sits. Driving a vehicle (or the free camera) is the default; the others assist a vehicle. */
UENUM()
enum class ECrewStation : uint8
{
	Vehicle,		// pilot of an ROV, helm of a ship, or the free camera (supervisor)
	ArmCoPilot,		// runs the manipulator of an ROV somebody else flies
	LarsOperator	// runs the launch and recovery system of a ship somebody else steers
};

class SScenarioMenu;
class SScenarioPanel;
class SMaritimeHud;
class SNavPanel;
class SConsoleOverlay;
enum class EMaritimeScenario : uint8;

/**
 * In a networked game only the server may hand a vehicle to a player (Possess), so "next vehicle" (Tab) and the
 * free camera (Insert) are requests sent to the server, which also refuses vehicles another player is driving.
 * In a single-player game the same code runs locally.
 *
 * Console commands (open with the ` key):  Host  -> reopens the map as a listen server (others can join);
 * Join 192.168.0.10 -> connects to a host (port 7777 must be reachable: same network, or a forwarded port).
 */
UCLASS()
class MARITIMESIM_API AMaritimePlayerController : public APlayerController
{
	GENERATED_BODY()
	friend class UMaritimePlaytestSubsystem;	// the playtest robot finds the open menu to click its buttons

public:
	/** Tab: move to the next vehicle nobody else is driving. */
	void RequestNextDrivable();

	/** Insert: fly a free camera (or return to the vehicle). */
	void RequestFreeCamera();

	/** Possesses the next free drivable pawn after the current one. Server only. */
	void PossessNextFreeDrivable();

	UFUNCTION(Exec)
	void Host();

	UFUNCTION(Exec)
	void Join(const FString& Address);

	/** Leaves the session (a client disconnects; a host stops hosting, which ends it for everybody): single player again. */
	UFUNCTION(Exec)
	void Leave();

	/** Ocean current: Current none | calm | moderate | strong  (applied by the server for everybody). */
	UFUNCTION(Exec)
	void Current(const FString& Preset);

	/** Sea state and wind: Sea calm | slight | moderate | rough | veryrough | manual (manual = the measured day of the Gunnerus)  (server, for everybody). */
	UFUNCTION(Exec)
	void Sea(const FString& Preset);

	/** Wind: Wind <kn> [from deg]  e.g. "Wind 30 270" (switches the sea state to Custom, keeping its waves). */
	UFUNCTION(Exec)
	void Wind(float SpeedKn, float FromDeg = -1.0f);

	/** Weather changing | steady: fronts passing by themselves (wind, sea, clouds), or the sea state as it is now (server). */
	UFUNCTION(Exec)
	void Weather(const FString& Mode);

	/**
	 * RealWeather 1..8 (a place from the list), RealWeather -23.1 -43.2 (latitude longitude), RealWeather (the list): the
	 * real weather there now, from Open-Meteo, followed along the forecast (host).
	 */
	UFUNCTION(Exec)
	void RealWeather(const FString& Where);

	/** CustomWeather wind|windfrom|waves|period|swell|swellfrom|current|currentto <change>: the menu's editor (host). */
	UFUNCTION(Exec)
	void CustomWeather(const FString& Field, float Delta);

	/** The menu's weather button: steady <-> changing. */
	void ToggleWeather();
	bool WeatherIsChanging() const;

	/** Demo scenario: Scenario launch | deep | valve | current | dp | joint | free  (O opens the menu). */
	UFUNCTION(Exec)
	void Scenario(const FString& Name);

	/** Opens or closes the scenario menu (O). Only the host/single player picks scenarios. */
	void ToggleScenarioMenu();

	/**
	 * Crew station: Station arm | lars | drive. "arm" and "lars" assist a vehicle another player drives (as on a
	 * real ROV spread: pilot + co-pilot on the arm, a winch operator on deck); "drive" (or Tab) takes a free vehicle.
	 */
	UFUNCTION(Exec)
	void Station(const FString& Name);

	ECrewStation GetStation() const { return CrewStation; }

	// Automatic tests: the station's switches and buttons, as if pressed on the keyboard.
	TOptional<FRovPilotInput> ScriptedArmInput;
	void ScriptedStationAction(uint8 Action);
	AActor* GetStationTarget() const { return StationTarget; }

	virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const override;

	/** Shows or hides all the on-screen panels (console: Hud). */
	UFUNCTION(Exec)
	void Hud();

	/** Lists who is driving what (console). */
	UFUNCTION(Exec)
	void Players();

	/**
	 * Set by the playtest robot (Tests/MaritimePlaytest): keep the pressed keys when another window takes the focus.
	 * The engine flushes them on focus loss so a physical key released in another window can't stay stuck; the robot's
	 * keys are injected, so nothing can stick, and a flush would only make the game miss its next key presses (the
	 * telemetry console's window takes the focus when it opens, and so does anything the person at the PC clicks on).
	 */
	bool bKeepKeysOnFocusLoss = false;
	virtual bool ShouldFlushKeysWhenViewportFocusChanges() const override
	{
		return !bKeepKeysOnFocusLoss && Super::ShouldFlushKeysWhenViewportFocusChanges();
	}

protected:
	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type Reason) override;
	virtual void PlayerTick(float DeltaTime) override;

	/** Client side of taking a new pawn: clear the old vehicle's key mappings before the new one adds its own. */
	virtual void AcknowledgePossession(APawn* P) override;

private:
	UFUNCTION(Server, Reliable)
	void ServerNextDrivable();

	UFUNCTION(Server, Reliable)
	void ServerFreeCamera();

	UFUNCTION(Server, Reliable)
	void ServerSetCurrent(uint8 Preset);

	UFUNCTION(Server, Reliable)
	void ServerStartScenario(uint8 Which);

	// Crew stations.
	UFUNCTION(Server, Reliable)
	void ServerSetStation(ECrewStation NewStation);

	UFUNCTION(Server, Unreliable)
	void ServerArmInput(const FRovPilotInput& In);

	UFUNCTION(Server, Reliable)
	void ServerStationAction(uint8 Action);

	UFUNCTION(Server, Unreliable)
	void ServerLarsWinch(int8 Winch);

	UFUNCTION()
	void OnRep_Station();

	void SetStationOnServer(ECrewStation NewStation);
	void RunStation(float DeltaTime);
	void ChooseStation(ECrewStation NewStation);

	UPROPERTY(ReplicatedUsing = OnRep_Station)
	ECrewStation CrewStation = ECrewStation::Vehicle;

	UPROPERTY(ReplicatedUsing = OnRep_Station)
	TObjectPtr<AActor> StationTarget;

	FRovPilotInput LastArmSent;
	float StationSendTimer = 0.0f;
	bool bJawView = true;

	void ChooseScenario(EMaritimeScenario Which);
	void CloseScenarioMenu();
	/** The weather panel (from the menu): presets, changing, real weather of a place, the custom editor. */
	void OpenWeatherPanel();
	void CloseWeatherPanel();

	TSharedPtr<SScenarioMenu> ScenarioMenu;
	TSharedPtr<class SWeatherPanel> WeatherPanel;
	TSharedPtr<SScenarioPanel> ScenarioPanel;
	TSharedPtr<SMaritimeHud> HudPanel;
	TSharedPtr<SNavPanel> NavPanel;
	TSharedPtr<SWidget> HudLayer;
	TSharedPtr<SWidget> NavLayer;
	TSharedPtr<SConsoleOverlay> ConsoleOverlay;	// the operator screen: pilot overlay, conning display, LARS panel
	float MenuDelay = -1.0f;	// opens the menu shortly after the start (single player / host)

	UFUNCTION(Server, Reliable)
	void ServerSetSea(uint8 Preset);

	UFUNCTION(Server, Reliable)
	void ServerSetWind(float SpeedKn, float FromDeg);

	UFUNCTION(Server, Reliable)
	void ServerSetWeather(bool bChanging);

	void ToggleFreeCameraOnServer();
};
