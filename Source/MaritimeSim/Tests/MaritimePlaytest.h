// MaritimeSim - playtest robot: plays the game through the same keyboard, mouse and gamepad path a person uses.

#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "InputCoreTypes.h"
#include "MaritimePlaytest.generated.h"

class ARovPawn;
class AVesselPawn;
class ALarsSystem;
class AMaritimePlayerController;
class SWidget;
enum class EMaritimeScenario : uint8;

/**
 * Runs only with -MaritimePlaytest=<mode>. The other automatic tests call the vehicles' functions directly; this one
 * only presses keys, moves gamepad sticks and clicks the menu, as events fed to Slate (the UI framework): from there
 * they take exactly the way a real key press takes (focused widget -> game viewport -> player controller -> Enhanced
 * Input -> the vehicle). So it also checks the key bindings, the menu, which widget has the focus, the Tab order...
 *
 * Modes:
 *   controls   every key of the ship, the LARS, the ROV, the arm, the gamepad, the menu and the crew stations, one by
 *              one, each with the effect it must have (PASS / FAIL with the numbers).
 *   scenarios  the six demo scenarios played with the keyboard only (keys held in pulses for partial thrust, as a
 *              person taps them); times, key presses, frame rate and pictures in 1080p.
 *   mphost / mpjoin   two copies: one clicks "Host a session", the other types 127.0.0.1 and clicks "Join", then
 *              takes the arm co-pilot and LARS operator stations from the menu.
 * Results: lines with [Playtest] in the log; pictures in Saved/Playtest.
 */
UCLASS()
class MARITIMESIM_API UMaritimePlaytestSubsystem : public UTickableWorldSubsystem
{
	GENERATED_BODY()

public:
	virtual bool ShouldCreateSubsystem(UObject* Outer) const override;
	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override;
	virtual void Deinitialize() override;

private:
	// --- Input as a person gives it ------------------------------------------------------------------------------
	void KeyDown(const FKey& Key);
	void KeyUp(const FKey& Key);
	void Tap(const FKey& Key);
	/** Keyboard keys are on/off: partial thrust = holding the key part of the time (pulses of 0.25 s). */
	void Switch(const FKey& Plus, const FKey& Minus, float Value);
	void Analog(const FKey& Axis, float Value);
	void FlushAnalog();
	void ReleaseAll();
	void UpdateInput();
	/** A click in the middle of the game view: the window captures the mouse, as when a player clicks into it. */
	bool ClickViewport();
	/** Moves the mouse by (Dx, Dy) screen pixels, spread over a few frames as a hand does (+Dy = down). */
	void MouseMove(float Dx, float Dy) { MousePending += FVector2D(Dx, Dy); }
	void MouseButtonTap(const FKey& Button);
	void FlushMouse();
	/** Clicks the menu button whose text contains Label (mouse moved there, pressed and released). */
	bool Click(const FString& Label, bool bSimulateOnly = false);
	/** Clicks the menu's text box and types Text, one character at a time. */
	bool TypeIntoMenu(const FString& Text, FString& OutBoxText);
	TSharedPtr<SWidget> MenuWidget() const;

	// --- Steps of a scripted session -------------------------------------------------------------------------------
	struct FStep
	{
		FString Label;
		TFunction<void()> Start;
		TFunction<bool(FString&)> Check;	// none = an action without a check
		float Seconds = 0.5f;				// check after this long (bUntil: give up after this long)
		bool bUntil = false;				// check every frame, pass as soon as it holds
		bool bCritical = false;				// the following steps make no sense if this one fails
	};
	void Add(const FString& Label, TFunction<void()> Start, TFunction<bool(FString&)> Check, float Seconds = 0.5f, bool bUntil = false, bool bCritical = false);
	void Act(const FString& Label, TFunction<void()> Start, float Seconds = 0.5f) { Add(Label, MoveTemp(Start), nullptr, Seconds); }
	void RunSteps();
	void BuildControls();
	void BuildMpHost();
	void BuildMpJoin();
	void BuildMpJoinConnected();
	void BuildCable();
	void BuildWeather();
	void BuildFx();
	// --- Effects: bubbles and silt, and what they cost ------------------------------------------------------------------
	int32 FxPeak = 0;
	double FxFrameSum = 0.0;
	int32 FxFrames = 0;
	double FxBaseFrameMs = 0.0;
	bool bFxShot = false;
	TWeakObjectPtr<AActor> FxLookCamera;	// a camera in front of the ROV for one picture

	// --- Weather: what the dynamic weather does over minutes -----------------------------------------------------------
	struct FWeatherWatch
	{
		FVector Point = FVector::ZeroVector;	// a fixed spot of open water
		float WindMin = 1e9f, WindMax = -1e9f, HsMin = 1e9f, HsMax = -1e9f, CloudMax = 0.0f, ShotCloud = -1.0f;
		float DriftMin = 1e9f, DriftMax = -1e9f, SwellMax = 0.0f, GustMax = 0.0f, DriftRatioWorst = 0.0f;	// the current, swell and gusts following the fronts
		double RollSum = 0.0;
		int32 RollSamples = 0;
		double MaxSurfaceSpeed = 0.0;			// m/s, how fast the sea surface there moves up or down
		double LastZ = 0.0, LastClock = 0.0, NextLog = 0.0;
		bool bHaveZ = false;
	};
	FWeatherWatch WeatherWatch;

	// --- Cable: how the umbilical and the ROV move after the release and during the recovery -------------------------
	struct FCableWatch
	{
		double MaxStretch = 0.0;		// drawn length / cable length - 1
		double SagMin = 1e9;			// middle point below the straight line between the ends, cm
		double SagMax = -1e9;
		double SagPeak = 0.0;
		int32 SagDir = 0;
		int32 Reversals = 0;			// the middle point turning up / down by more than 5 cm: bouncing
		double MaxWhip = 0.0;			// fastest point relative to the ends, m/s
		double WindowWhip = 0.0;		// the same over the last logged second, and where along the cable (0 = A-frame, 1 = ROV)
		double WindowWhipAt = 0.0;
		int32 SpikeLogs = 0;
		double LastDt = 0.0;
		double MaxRovUp = 0.0;			// m/s
		double MaxRovSpeed2D = 0.0;		// m/s
		double MaxRovAcrossShip = 0.0;	// m/s, sideways relative to the ship (the A-frame moves with it)
		double LastClock = 0.0;
		double NextLog = 0.0;
		bool bStarted = false;
		TArray<FVector> Last;
	};
	FCableWatch Watch;
	void ResetWatch() { Watch = FCableWatch(); Watch.LastClock = Clock; }
	void WatchCable(const TCHAR* Phase);
	FString WatchSummary() const;

	// --- Monkey: random keys, sticks and mouse for minutes, with a watchdog on everything that moves --------------
	void TickMonkey(float DeltaTime);
	void MonkeyAct();
	/** Checks every frame what must never happen (NaN, through the seabed or the hull, impossible speeds...). */
	void Watchdog(float DeltaTime);
	void Flag(const FString& Kind, const FString& Detail);
	UFUNCTION()
	void OnShipHit(UPrimitiveComponent* HitComponent, AActor* OtherActor, UPrimitiveComponent* OtherComponent, FVector NormalImpulse, const FHitResult& Hit);
	TMap<FString, double> HitLastLog;
	void Remember(const FString& Input);
	FRandomStream Random;
	double MonkeyEnd = 0.0;
	double NextActionAt = 0.0;
	double NextScenarioAt = 0.0;
	double GraceUntil = 0.0;			// after a scenario start or a teleport: positions jump on purpose
	int32 ScenarioCycle = 0;
	int32 MonkeyActions = 0;
	int32 LoggedFlags = 0;
	int32 FlagShots = 0;
	TMap<FString, int32> FlagCounts;
	TMap<FString, double> FlagLastLog;
	TArray<FString> RecentInputs;
	TMap<TWeakObjectPtr<AActor>, FVector> LastPositions;
	double WorstFrame = 0.0;
	double LongestDocking = 0.0;	// cable test: the longest the ROV spent easing into the latch
	bool bMenuPoke = false;

	// --- Scenarios with the keyboard -------------------------------------------------------------------------------
	void TickScenarios(float DeltaTime);
	void StartNextScenario();
	void ScenarioBot();
	bool Fly(ARovPawn* Rov, const FVector& Target, float FinalYaw, float ToleranceCm);
	void Hold(ARovPawn* Rov);
	bool ValveBot(ARovPawn* Rov, int32 FirstStage);
	/** Taps Tab (no faster than a person reading the screen) until the player drives Target. */
	bool TabTo(const APawn* Target);
	void NextStage() { ++Stage; StageStart = Clock; }

	// --- Helpers -----------------------------------------------------------------------------------------------------
	AMaritimePlayerController* PC() const;
	APawn* Pawn() const;
	AVesselPawn* Ship() const;
	ALarsSystem* Lars() const;
	ARovPawn* ShipRov() const;
	FVector RovLocalVelocity(const ARovPawn* Rov) const;	// m/s in the ROV's axes
	void Shot(const FString& Name);
	void RecordFrame();
	void Log(const FString& Line) const;
	void LogNewMessages();
	void Quit();

	bool ConsoleFocusSettled();

	FString Mode;
	double Clock = 0.0;
	bool bStarted = false;
	bool bAppWasActive = true;			// focus watch while the telemetry console window opens (ConsoleFocusSettled)
	bool bConsoleTookFocus = false;
	bool bConsoleSettled = false;
	double LastActivationChange = 0.0;
	bool bQuitting = false;
	double QuitAt = -1.0;

	TSet<FKey> Held;
	TMap<FKey, double> ReleaseAt;		// taps: when to let go
	TMap<FKey, float> AnalogHeld;		// gamepad axes currently deflected
	int32 KeyPresses = 0;

	TArray<FStep> Steps;
	int32 StepIndex = -1;
	double StepStart = 0.0;
	int32 Passed = 0;
	TArray<FString> Failed;
	// Values a step's Start remembers for its Check (before/after comparisons).
	double Before = 0.0;
	double Before2 = 0.0;
	FVector BeforeVector = FVector::ZeroVector;
	int32 Counter = 0;
	double LastTab = -10.0;
	FString TabTrail;

	// Scenarios.
	TArray<EMaritimeScenario> Queue;
	int32 ScenarioIndex = -1;
	double ScenarioStart = 0.0;
	double StageStart = 0.0;
	double DoneAt = -1.0;
	int32 Stage = 0;
	int32 LastObjective = 0;
	int32 ScenarioKeyPresses = 0;
	bool bStartShot = false;
	bool bDoneShot = false;
	TArray<float> FrameTimes;
	double LastRealTime = 0.0;
	double LastShot = -10.0;
	// -PlaytestRecord: a picture every frame while the step matches (README animations).
	TArray<FString> RecordWords;
	bool bRecordParsed = false;
	int32 RecordEvery = 1;
	int32 RecordTicks = 0;
	int32 RecordedFrames = 0;
	TArray<FString> Summary;

	TSet<FString> SeenMessages;

	// Mouse.
	FVector2D MousePending = FVector2D::ZeroVector;
	FKey MouseUpButton;
	double MouseUpAt = -1.0;

	// Network quality as seen on a client (mpjoin): where its own ROV is drawn, frame by frame.
	TArray<FVector> Track;
	TArray<double> TrackTimes;
	double FirstMoveAt = -1.0;

	// Soak: the scenarios over and over for an hour, memory and frame rate every minute.
	bool bSoak = false;
	double SoakEnd = 0.0;
	int32 SoakLoops = 0;
	int32 SoakPassed = 0;
	int32 SoakFailed = 0;
	double NextMemoryLog = 0.0;
	TArray<float> MinuteFrames;
	double FirstMemoryMB = -1.0;
	int32 FirstObjects = -1;
};
