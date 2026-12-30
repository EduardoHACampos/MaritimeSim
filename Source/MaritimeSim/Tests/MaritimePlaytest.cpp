// MaritimeSim - playtest robot: plays the game through the same keyboard, mouse and gamepad path a person uses.

#include "Tests/MaritimePlaytest.h"
#include "Network/MaritimePlayerController.h"
#include "Control/FreeCameraPawn.h"
#include "Scenario/ScenarioDirector.h"
#include "Scenario/ValveManifold.h"
#include "Scenario/ScenarioMarker.h"
#include "Subsea/RovPawn.h"
#include "Subsea/LarsSystem.h"
#include "Subsea/ManipulatorArmComponent.h"
#include "Subsea/ForwardSonarComponent.h"
#include "Vessels/VesselPawn.h"
#include "Vessels/DynamicPositioningComponent.h"
#include "Vessels/MarinePropulsionComponent.h"
#include "UI/MaritimeHud.h"
#include "UI/ScenarioWidgets.h"
#include "UI/ConsoleOverlay.h"
#include "Data/TelemetrySubsystem.h"
#include "Environment/OceanSubsystem.h"
#include "Environment/OceanSurface.h"
#include "Environment/Seabed.h"
#include "Environment/SeabedRocksComponent.h"
#include "Components/BoxComponent.h"
#include "Components/SpotLightComponent.h"
#include "Camera/CameraComponent.h"
#include "Camera/CameraActor.h"
#include "ProceduralMeshComponent.h"
#include "Materials/MaterialInterface.h"
#include "Framework/Application/SlateApplication.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Input/SEditableTextBox.h"
#include "Widgets/Text/STextBlock.h"
#include "GenericPlatform/GenericPlatformInputDeviceMapper.h"
#include "GameFramework/GameStateBase.h"
#include "GameFramework/PlayerState.h"
#include "Components/PrimitiveComponent.h"
#include "Engine/GameViewportClient.h"
#include "Widgets/SViewport.h"
#include "UObject/UObjectArray.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformTime.h"
#include "Misc/App.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"
#include "UnrealClient.h"

namespace
{
	float TimeLimit(EMaritimeScenario S)
	{
		// The scripted pilot's limits plus a margin: keys are coarser than its sticks.
		switch (S)
		{
		case EMaritimeScenario::LaunchRecovery:	return 600.0f;
		case EMaritimeScenario::StrongCurrent:	return 400.0f;
		case EMaritimeScenario::JointOps:		return 420.0f;
		case EMaritimeScenario::DPHold:			return 300.0f;
		default:								return 360.0f;
		}
	}

	FString Short(EMaritimeScenario S)
	{
		switch (S)
		{
		case EMaritimeScenario::LaunchRecovery:	return TEXT("launch");
		case EMaritimeScenario::DeepDive:		return TEXT("deep");
		case EMaritimeScenario::ManifoldValve:	return TEXT("valve");
		case EMaritimeScenario::StrongCurrent:	return TEXT("current");
		case EMaritimeScenario::DPHold:			return TEXT("dp");
		case EMaritimeScenario::JointOps:		return TEXT("joint");
		default:								return TEXT("free");
		}
	}

	// Survives the map reload of "Leave the session" (same process, new world): the client then only checks it is
	// back in single player instead of joining again.
	bool GLeftSession = false;

	FInputDeviceId Keyboard()
	{
		return IPlatformInputDeviceMapper::Get().GetDefaultInputDevice();
	}

	// --- Finding widgets in the menu by their text (what a person reads on the button) ----------------------------
	bool HasText(const TSharedRef<SWidget>& W, const FString& Label, bool bExact)
	{
		if (W->GetType() == FName(TEXT("STextBlock")))
		{
			const FString Text = StaticCastSharedRef<STextBlock>(W)->GetText().ToString();
			if (bExact ? Text == Label : Text.Contains(Label))
			{
				return true;
			}
		}
		FChildren* Children = W->GetChildren();
		for (int32 i = 0; Children && i < Children->Num(); ++i)
		{
			if (HasText(Children->GetChildAt(i), Label, bExact))
			{
				return true;
			}
		}
		return false;
	}

	TSharedPtr<SWidget> FindWidget(const TSharedRef<SWidget>& W, FName Type, const FString& Label, bool bExact)
	{
		if (W->GetType() == Type && (Label.IsEmpty() || HasText(W, Label, bExact)))
		{
			return W;
		}
		FChildren* Children = W->GetChildren();
		for (int32 i = 0; Children && i < Children->Num(); ++i)
		{
			if (TSharedPtr<SWidget> Found = FindWidget(Children->GetChildAt(i), Type, Label, bExact))
			{
				return Found;
			}
		}
		return nullptr;
	}

	/** Mouse to the middle of the widget as it is on screen, press and release the left button. */
	bool MouseClick(const TSharedRef<SWidget>& Widget, FVector2D& OutWhere)
	{
		FSlateApplication& Slate = FSlateApplication::Get();
		FWidgetPath Path;
		if (!Slate.FindPathToWidget(Widget, Path) || !Path.IsValid())
		{
			return false;
		}
		const FGeometry& G = Path.Widgets.Last().Geometry;
		const FVector2f Abs = FVector2f(G.LocalToAbsolute(FVector2f(G.GetLocalSize()) * 0.5f));
		OutWhere = FVector2D(Abs.X, Abs.Y);
		const uint32 User = FSlateApplicationBase::CursorUserIndex;
		const uint32 Pointer = FSlateApplicationBase::CursorPointerIndex;
		Slate.ProcessMouseMoveEvent(FPointerEvent(User, Pointer, OutWhere, OutWhere, TSet<FKey>(), EKeys::Invalid, 0.0f, FModifierKeysState()));
		Slate.ProcessMouseButtonDownEvent(nullptr, FPointerEvent(User, Pointer, OutWhere, OutWhere, TSet<FKey>({ EKeys::LeftMouseButton }), EKeys::LeftMouseButton, 0.0f, FModifierKeysState()));
		Slate.ProcessMouseButtonUpEvent(FPointerEvent(User, Pointer, OutWhere, OutWhere, TSet<FKey>(), EKeys::LeftMouseButton, 0.0f, FModifierKeysState()));
		return true;
	}
}

bool UMaritimePlaytestSubsystem::ShouldCreateSubsystem(UObject* Outer) const
{
	const UWorld* World = Cast<UWorld>(Outer);
	FString Value;
	return World && World->WorldType == EWorldType::Game && FParse::Value(FCommandLine::Get(), TEXT("MaritimePlaytest="), Value);
}

TStatId UMaritimePlaytestSubsystem::GetStatId() const
{
	RETURN_QUICK_DECLARE_CYCLE_STAT(UMaritimePlaytestSubsystem, STATGROUP_Tickables);
}

void UMaritimePlaytestSubsystem::Deinitialize()
{
	// The world is going away (map reload after Host / Join). No events now (the player controller is being torn
	// down); the next world's player input starts with every key up anyway.
	Held.Reset();
	ReleaseAt.Reset();
	AnalogHeld.Reset();
	Super::Deinitialize();
}

void UMaritimePlaytestSubsystem::Log(const FString& Line) const
{
	UE_LOG(LogTemp, Display, TEXT("[Playtest %s] %s"), *Mode, *Line);
}

void UMaritimePlaytestSubsystem::Shot(const FString& Name)
{
	if (bSoak)
	{
		return;	// an hour of pictures would fill the disk and every one stalls a frame
	}
	const FString Dir = FPaths::ProjectSavedDir() / TEXT("Playtest");
	IFileManager::Get().MakeDirectory(*Dir, true);
	FScreenshotRequest::RequestScreenshot(Dir / Name + TEXT(".png"), true, false);
	LastShot = Clock;
	Log(TEXT("picture ") + Name + TEXT(".png"));
}

void UMaritimePlaytestSubsystem::RecordFrame()
{
	// -PlaytestRecord=<words>: a picture every frame (or every -PlaytestRecordEvery=N frames) while the current step's
	// label contains one of the comma-separated words ("all" = the whole run), into Saved/Playtest/rec, for the
	// README's animated pictures. Run it with -UseFixedTimeStep: every frame is then exactly 1/30 s of simulated time,
	// however long saving the picture takes, so the frames play back smoothly.
	if (!bRecordParsed)
	{
		bRecordParsed = true;
		FString Words;
		if (FParse::Value(FCommandLine::Get(), TEXT("PlaytestRecord="), Words, false))
		{
			Words.ParseIntoArray(RecordWords, TEXT(","));
			FParse::Value(FCommandLine::Get(), TEXT("PlaytestRecordEvery="), RecordEvery);
			RecordEvery = FMath::Max(1, RecordEvery);
			Log(FString::Printf(TEXT("recording frames while the step contains: %s (every %d frames)"), *Words, RecordEvery));
		}
	}
	if (RecordWords.Num() == 0 || Clock - LastShot < 0.05)
	{
		return;	// nothing to record, or a named picture was asked this frame: it keeps the one request
	}
	const FString Label = Steps.IsValidIndex(StepIndex) ? Steps[StepIndex].Label : FString();
	if (!RecordWords.ContainsByPredicate([&Label](const FString& Word) { return Word == TEXT("all") || Label.Contains(Word); }))
	{
		return;
	}
	if (ARovPawn* R = Cast<ARovPawn>(Pawn()))
	{
		// The robot keeps the game window in front, so a mouse moved over it would turn the pilot camera mid-shot:
		// hold the camera at its home pose while recording.
		R->CameraPan = 0.0f;
		R->CameraTilt = -10.0f;
		R->ApplyCameraPose();
	}
	if (RecordTicks++ % RecordEvery != 0)
	{
		return;
	}
	const FString Dir = FPaths::ProjectSavedDir() / TEXT("Playtest") / TEXT("rec");
	if (RecordedFrames == 0)
	{
		IFileManager::Get().MakeDirectory(*Dir, true);
	}
	FScreenshotRequest::RequestScreenshot(Dir / FString::Printf(TEXT("f_%06d.png"), RecordedFrames++), true, false);
}

void UMaritimePlaytestSubsystem::Quit()
{
	if (!bQuitting)
	{
		bQuitting = true;
		QuitAt = Clock + 3.0;	// let the last picture be written
		ReleaseAll();
	}
}

// --- Helpers ---------------------------------------------------------------------------------------------------------

AMaritimePlayerController* UMaritimePlaytestSubsystem::PC() const
{
	return Cast<AMaritimePlayerController>(GetWorld()->GetFirstPlayerController());
}

APawn* UMaritimePlaytestSubsystem::Pawn() const
{
	const AMaritimePlayerController* P = PC();
	return P ? P->GetPawn() : nullptr;
}

AVesselPawn* UMaritimePlaytestSubsystem::Ship() const
{
	for (TActorIterator<AVesselPawn> It(GetWorld()); It; ++It)
	{
		if (It->GetLars())
		{
			return *It;
		}
	}
	return nullptr;
}

ALarsSystem* UMaritimePlaytestSubsystem::Lars() const
{
	const AVesselPawn* S = Ship();
	return S ? S->GetLars() : nullptr;
}

ARovPawn* UMaritimePlaytestSubsystem::ShipRov() const
{
	// The LARS knows its ROV on the server; a client finds it as the ROV with a home vessel.
	if (const ALarsSystem* L = Lars(); L && L->GetRov())
	{
		return L->GetRov();
	}
	for (TActorIterator<ARovPawn> It(GetWorld()); It; ++It)
	{
		if (It->GetHomeVessel())
		{
			return *It;
		}
	}
	return nullptr;
}

FVector UMaritimePlaytestSubsystem::RovLocalVelocity(const ARovPawn* Rov) const
{
	return Rov ? FRotator(0.0, Rov->GetActorRotation().Yaw, 0.0).UnrotateVector(Rov->GetVelocity()) / 100.0 : FVector::ZeroVector;
}

void UMaritimePlaytestSubsystem::LogNewMessages()
{
	// What the game told the player (refusals, confirmations): part of what a person would notice.
	if (UMaritimeHudSubsystem* Hud = GetWorld()->GetSubsystem<UMaritimeHudSubsystem>())
	{
		TArray<FMaritimeHudLine> Messages;
		Hud->GetMessages(Messages);
		for (const FMaritimeHudLine& M : Messages)
		{
			if (!SeenMessages.Contains(M.Text))
			{
				SeenMessages.Add(M.Text);
				Log(TEXT("  screen message: ") + M.Text);
			}
		}
	}
}

bool UMaritimePlaytestSubsystem::ConsoleFocusSettled()
{
	// The telemetry console opens in its own cmd window when Play starts and takes the keyboard focus from the game, as
	// any new window does. On focus loss the engine flushes the pressed keys (so a physical key let go in another window
	// can't stay stuck), which would swallow a key the robot injects at that moment. The robot's keys can't stick, so it
	// turns that flush off for its player (AMaritimePlayerController::bKeepKeysOnFocusLoss), then waits for the console
	// window to take the focus (or 15 s) and 1 s more, so every run starts from the same desktop state.
	if (bConsoleSettled)
	{
		return true;
	}
	if (AMaritimePlayerController* P = PC())
	{
		P->bKeepKeysOnFocusLoss = true;
	}
	const UTelemetrySubsystem* Telemetry = GetWorld()->GetSubsystem<UTelemetrySubsystem>();
	if (!Telemetry || !Telemetry->HasLaunchedConsole())
	{
		bConsoleSettled = true;
		return true;
	}
	const bool bActive = FSlateApplication::Get().IsActive();
	if (bActive != bAppWasActive)
	{
		bAppWasActive = bActive;
		LastActivationChange = Clock;
		bConsoleTookFocus |= !bActive;
	}
	if ((bConsoleTookFocus && Clock - LastActivationChange > 1.0) || Clock > 15.0)
	{
		bConsoleSettled = true;
		Log(bConsoleTookFocus ? TEXT("the telemetry console window took the focus: carrying on (the robot's keys still reach the game)")
			: TEXT("no focus change seen while the telemetry console opened: carrying on"));
	}
	return bConsoleSettled;
}

// --- Input -------------------------------------------------------------------------------------------------------------

void UMaritimePlaytestSubsystem::KeyDown(const FKey& Key)
{
	if (Held.Contains(Key))
	{
		return;
	}
	Held.Add(Key);
	++KeyPresses;
	++ScenarioKeyPresses;
	FSlateApplication::Get().ProcessKeyDownEvent(FKeyEvent(Key, FModifierKeysState(), Keyboard(), false, 0, 0));
}

void UMaritimePlaytestSubsystem::KeyUp(const FKey& Key)
{
	ReleaseAt.Remove(Key);
	if (Held.Remove(Key) == 0)
	{
		return;
	}
	FSlateApplication::Get().ProcessKeyUpEvent(FKeyEvent(Key, FModifierKeysState(), Keyboard(), false, 0, 0));
}

void UMaritimePlaytestSubsystem::Tap(const FKey& Key)
{
	KeyUp(Key);
	KeyDown(Key);
	ReleaseAt.Add(Key, Clock + 0.12);	// a short press, several frames long
}

void UMaritimePlaytestSubsystem::Switch(const FKey& Plus, const FKey& Minus, float Value)
{
	constexpr double Period = 0.25;
	const double Phase = FMath::Fmod(Clock, Period) / Period;
	const float Duty = FMath::Abs(Value) < 0.05f ? 0.0f : FMath::Abs(Value);
	const bool bOn = Duty >= 0.95f || Phase < Duty;
	if (bOn && Value > 0.0f)
	{
		KeyUp(Minus);
		KeyDown(Plus);
	}
	else if (bOn && Value < 0.0f)
	{
		KeyUp(Plus);
		KeyDown(Minus);
	}
	else
	{
		KeyUp(Plus);
		KeyUp(Minus);
	}
}

void UMaritimePlaytestSubsystem::Analog(const FKey& Axis, float Value)
{
	// Only recorded here: FlushAnalog sends one sample per axis per frame, as a real pad does. (The engine ADDS up the
	// samples of a frame: "1" then "0" in the same frame would read as 1, a stick stuck at full.)
	AnalogHeld.Add(Axis, Value);
}

void UMaritimePlaytestSubsystem::FlushAnalog()
{
	TArray<FKey> Centred;
	for (const TPair<FKey, float>& Pair : AnalogHeld)
	{
		FSlateApplication::Get().ProcessAnalogInputEvent(FAnalogInputEvent(Pair.Key, FModifierKeysState(), Keyboard(), false, 0, 0, Pair.Value));
		if (FMath::IsNearlyZero(Pair.Value))
		{
			Centred.Add(Pair.Key);	// back in the middle: reported once, then quiet (the pad sends changes only)
		}
	}
	for (const FKey& Key : Centred)
	{
		AnalogHeld.Remove(Key);
	}
}

void UMaritimePlaytestSubsystem::ReleaseAll()
{
	for (const FKey& Key : Held.Array())
	{
		KeyUp(Key);
	}
	for (TPair<FKey, float>& Pair : AnalogHeld)
	{
		Pair.Value = 0.0f;
	}
}

void UMaritimePlaytestSubsystem::UpdateInput()
{
	TArray<FKey> Due;
	for (const TPair<FKey, double>& Pair : ReleaseAt)
	{
		if (Clock >= Pair.Value)
		{
			Due.Add(Pair.Key);
		}
	}
	for (const FKey& Key : Due)
	{
		KeyUp(Key);
	}
	if (MouseUpAt > 0.0 && Clock >= MouseUpAt)
	{
		const FVector2D At = FSlateApplication::Get().GetCursorPos();
		FSlateApplication::Get().ProcessMouseButtonUpEvent(FPointerEvent(FSlateApplicationBase::CursorUserIndex, FSlateApplicationBase::CursorPointerIndex,
			At, At, TSet<FKey>(), MouseUpButton, 0.0f, FModifierKeysState()));
		MouseUpAt = -1.0;
	}
}

TSharedPtr<SWidget> UMaritimePlaytestSubsystem::MenuWidget() const
{
	const AMaritimePlayerController* P = PC();
	if (P && P->WeatherPanel.IsValid())
	{
		return TSharedPtr<SWidget>(P->WeatherPanel);	// the weather panel opened from the menu
	}
	return P && P->ScenarioMenu.IsValid() ? TSharedPtr<SWidget>(P->ScenarioMenu) : nullptr;
}

bool UMaritimePlaytestSubsystem::Click(const FString& Label, bool bSimulateOnly)
{
	const TSharedPtr<SWidget> Menu = MenuWidget();
	if (!Menu.IsValid())
	{
		Log(FString::Printf(TEXT("  click '%s': the menu is not open"), *Label));
		return false;
	}
	const bool bExact = Label.StartsWith(TEXT("="));
	const FString Text = bExact ? Label.Mid(1) : Label;
	const TSharedPtr<SWidget> Button = FindWidget(Menu.ToSharedRef(), FName(TEXT("SButton")), Text, bExact);
	if (!Button.IsValid())
	{
		Log(FString::Printf(TEXT("  click '%s': no such button in the menu"), *Text));
		return false;
	}
	if (bSimulateOnly)
	{
		StaticCastSharedPtr<SButton>(Button)->SimulateClick();
		Log(FString::Printf(TEXT("  '%s' pressed directly (not with the mouse)"), *Text));
		return true;
	}
	FVector2D Where = FVector2D::ZeroVector;
	const bool CaptorBefore = FSlateApplication::Get().HasAnyMouseCaptor();
	const int32 ButtonsBefore = FSlateApplication::Get().GetPressedMouseButtons().Num();
	const bool bWasActive = FSlateApplication::Get().IsActive();
	if (!bWasActive)
	{
		// Windows activates a window on a real click; with the game window in the background (someone using the PC while
		// the robot plays) the menu click did nothing: the packaged weather test missed the "Real weather" button.
		FSlateApplication::Get().ProcessApplicationActivationEvent(true);
	}
	if (!MouseClick(Button.ToSharedRef(), Where))
	{
		Log(FString::Printf(TEXT("  click '%s': the button is not on screen"), *Text));
		return false;
	}
	Log(FString::Printf(TEXT("  mouse click on '%s' at (%.0f, %.0f)   [before: mouse captured by a widget %s, buttons held %d, window active %s]"), *Text, Where.X, Where.Y,
		CaptorBefore ? TEXT("yes") : TEXT("no"), ButtonsBefore, bWasActive ? TEXT("yes") : TEXT("no (activated, as a real click does)")));
	return true;
}

bool UMaritimePlaytestSubsystem::TypeIntoMenu(const FString& Text, FString& OutBoxText)
{
	const TSharedPtr<SWidget> Menu = MenuWidget();
	const TSharedPtr<SWidget> Box = Menu.IsValid() ? FindWidget(Menu.ToSharedRef(), FName(TEXT("SEditableTextBox")), FString(), false) : nullptr;
	if (!Box.IsValid())
	{
		return false;
	}
	FVector2D Where = FVector2D::ZeroVector;
	MouseClick(Box.ToSharedRef(), Where);	// a click puts the text cursor in the box
	for (const TCHAR C : Text)
	{
		FSlateApplication::Get().ProcessKeyCharEvent(FCharacterEvent(C, FModifierKeysState(), Keyboard(), false));
	}
	OutBoxText = StaticCastSharedPtr<SEditableTextBox>(Box)->GetText().ToString();
	Log(FString::Printf(TEXT("  clicked the address box at (%.0f, %.0f), typed '%s', the box shows '%s'"), Where.X, Where.Y, *Text, *OutBoxText));
	return true;
}

bool UMaritimePlaytestSubsystem::ClickViewport()
{
	UGameViewportClient* Viewport = GetWorld()->GetGameViewport();
	const TSharedPtr<SViewport> Widget = Viewport ? Viewport->GetGameViewportWidget() : nullptr;
	if (!FSlateApplication::Get().IsActive())
	{
		// The game window only takes the mouse while it is the active window. With nobody at the PC it usually is not;
		// a real click would activate it first (Windows does that), so do the same here.
		Log(TEXT("  the game window was not the active one: activating it, as Windows does on a real click"));
		FSlateApplication::Get().ProcessApplicationActivationEvent(true);
	}
	FVector2D Where = FVector2D::ZeroVector;
	if (!Widget.IsValid() || !MouseClick(StaticCastSharedRef<SWidget>(Widget.ToSharedRef()), Where))
	{
		Log(TEXT("  click into the game view: no viewport on screen"));
		return false;
	}
	Log(FString::Printf(TEXT("  mouse click in the game view at (%.0f, %.0f); viewport has the mouse: %s"), Where.X, Where.Y,
		Widget->HasMouseCapture() ? TEXT("yes") : TEXT("no")));
	return true;
}

void UMaritimePlaytestSubsystem::FlushMouse()
{
	if (MousePending.IsNearlyZero(0.5))
	{
		MousePending = FVector2D::ZeroVector;
		return;
	}
	// A real mouse reports small steps many times a second, not one big jump.
	const FVector2D Step(FMath::Clamp(MousePending.X, -25.0, 25.0), FMath::Clamp(MousePending.Y, -25.0, 25.0));
	MousePending -= Step;
	const FVector2D Last = FSlateApplication::Get().GetCursorPos();
	FSlateApplication::Get().ProcessMouseMoveEvent(FPointerEvent(FSlateApplicationBase::CursorUserIndex, FSlateApplicationBase::CursorPointerIndex,
		Last + Step, Last, TSet<FKey>(), EKeys::Invalid, 0.0f, FModifierKeysState()));
}

void UMaritimePlaytestSubsystem::MouseButtonTap(const FKey& Button)
{
	const FVector2D At = FSlateApplication::Get().GetCursorPos();
	FSlateApplication::Get().ProcessMouseButtonDownEvent(nullptr, FPointerEvent(FSlateApplicationBase::CursorUserIndex, FSlateApplicationBase::CursorPointerIndex,
		At, At, TSet<FKey>({ Button }), Button, 0.0f, FModifierKeysState()));
	MouseUpButton = Button;
	MouseUpAt = Clock + 0.12;
}

bool UMaritimePlaytestSubsystem::TabTo(const APawn* Target)
{
	if (!Target)
	{
		return false;
	}
	if (Pawn() == Target)
	{
		return true;
	}
	if (Clock - LastTab >= 0.9)
	{
		ReleaseAll();
		Tap(EKeys::Tab);
		LastTab = Clock;
		++Counter;
		TabTrail += TEXT(" -> Tab");
	}
	return false;
}

// --- Steps ---------------------------------------------------------------------------------------------------------------

void UMaritimePlaytestSubsystem::Add(const FString& Label, TFunction<void()> Start, TFunction<bool(FString&)> Check, float Seconds, bool bUntil, bool bCritical)
{
	FStep S;
	S.Label = Label;
	S.Start = MoveTemp(Start);
	S.Check = MoveTemp(Check);
	S.Seconds = Seconds;
	S.bUntil = bUntil;
	S.bCritical = bCritical;
	Steps.Add(MoveTemp(S));
}

void UMaritimePlaytestSubsystem::RunSteps()
{
	auto Begin = [this]()
	{
		StepStart = Clock;
		if (Steps[StepIndex].Start)
		{
			Steps[StepIndex].Start();
		}
	};
	auto Finish = [this]()
	{
		Log(FString::Printf(TEXT("RESULT: %d passed, %d failed, %d key presses"), Passed, Failed.Num(), KeyPresses));
		for (const FString& F : Failed)
		{
			Log(TEXT("  FAILED: ") + F);
		}
		Log(TEXT("done"));
		Quit();
	};
	if (Steps.Num() == 0 || StepIndex >= Steps.Num())
	{
		return;
	}
	if (StepIndex < 0)
	{
		StepIndex = 0;
		Begin();
	}
	FStep& S = Steps[StepIndex];
	const double T = Clock - StepStart;
	bool bDone = false;
	bool bPass = true;
	FString Detail;
	if (!S.Check)
	{
		bDone = T >= S.Seconds;
	}
	else if (S.bUntil)
	{
		if (S.Check(Detail))
		{
			bDone = true;
		}
		else if (T >= S.Seconds)
		{
			bDone = true;
			bPass = false;
		}
	}
	else if (T >= S.Seconds)
	{
		bPass = S.Check(Detail);
		bDone = true;
	}
	if (!bDone)
	{
		return;
	}
	if (S.Check)
	{
		Log(FString::Printf(TEXT("%s  %-58s %s"), bPass ? TEXT("PASS") : TEXT("FAIL"), *S.Label, *Detail));
		if (bPass)
		{
			++Passed;
		}
		else
		{
			Failed.Add(S.Label + TEXT("  ") + Detail);
		}
	}
	ReleaseAll();
	if (!bPass && S.bCritical)
	{
		Log(TEXT("that step was needed for the rest: stopping here"));
		StepIndex = Steps.Num();
		Finish();
		return;
	}
	++StepIndex;
	if (StepIndex < Steps.Num())
	{
		Begin();
	}
	else
	{
		Finish();
	}
}

// --- Tick ----------------------------------------------------------------------------------------------------------------

void UMaritimePlaytestSubsystem::Tick(float DeltaTime)
{
	Super::Tick(DeltaTime);
	if (Mode.IsEmpty())
	{
		FParse::Value(FCommandLine::Get(), TEXT("MaritimePlaytest="), Mode);
	}
	Clock += DeltaTime;
	ON_SCOPE_EXIT { FlushAnalog(); FlushMouse(); };	// whatever this frame did to the sticks and mouse goes out once, at the end
	if (bQuitting)
	{
		if (Clock >= QuitAt && QuitAt > 0.0)
		{
			QuitAt = -1.0;
			if (APlayerController* P = GetWorld()->GetFirstPlayerController())
			{
				P->ConsoleCommand(TEXT("quit"));
			}
		}
		return;
	}
	UpdateInput();
	LogNewMessages();
	bSoak = Mode == TEXT("soak");
	if (bSoak && SoakEnd <= 0.0)
	{
		int32 Minutes = 60;
		FParse::Value(FCommandLine::Get(), TEXT("SoakMinutes="), Minutes);
		SoakEnd = 4.0 + Minutes * 60.0;
		Log(FString::Printf(TEXT("soak: the six scenarios over and over for %d minutes, memory and frame rate every minute"), Minutes));
	}
	const double Limit = bSoak ? SoakEnd + 900.0 : Mode == TEXT("scenarios") ? 4000.0 : Mode == TEXT("controls") ? 1500.0 : Mode == TEXT("cable") ? 1200.0 : Mode == TEXT("monkey") ? 7200.0 : Mode == TEXT("weather") ? 900.0 : Mode == TEXT("fx") ? 900.0 : 240.0;
	if (Clock > Limit)
	{
		Log(TEXT("time limit for the whole run: quitting"));
		Quit();
		return;
	}
	if (Clock < 4.0 || !ConsoleFocusSettled())
	{
		return;	// let the level settle and the player take a vehicle
	}
	RecordFrame();
	if (Mode == TEXT("monkey"))
	{
		TickMonkey(DeltaTime);
		return;
	}
	if (Mode == TEXT("scenarios") || bSoak)
	{
		TickScenarios(DeltaTime);
		return;
	}
	if (!bStarted)
	{
		bStarted = true;
		Log(FString::Printf(TEXT("start (net mode %d)"), int32(GetWorld()->GetNetMode())));
		if (Mode == TEXT("controls"))
		{
			BuildControls();
		}
		else if (Mode == TEXT("cable"))
		{
			BuildCable();
		}
		else if (Mode == TEXT("weather"))
		{
			BuildWeather();
		}
		else if (Mode == TEXT("fx"))
		{
			BuildFx();
		}
		else if (Mode == TEXT("mphost"))
		{
			BuildMpHost();
		}
		else if (Mode == TEXT("mpjoin"))
		{
			if (GetWorld()->GetNetMode() == NM_Client)
			{
				BuildMpJoinConnected();
			}
			else
			{
				BuildMpJoin();
			}
		}
	}
	RunSteps();
}

// --- Controls: every key, one by one -----------------------------------------------------------------------------------

void UMaritimePlaytestSubsystem::BuildControls()
{
	auto Rov = [this]() { return ShipRov(); };
	auto Arm = [this]() { return ShipRov() ? ShipRov()->GetManipulator() : nullptr; };
	auto OpenMenu = [this](const FString& Why)
	{
		Add(TEXT("O opens the menu") + Why, [this]() { Tap(EKeys::O); }, [this](FString& D) { return MenuWidget().IsValid(); }, 0.7f);
	};
	auto Toggle = [this](const FString& Label, const FKey& Key, TFunction<bool()> State, bool bWant)
	{
		Add(Label, [this, Key]() { Tap(Key); }, [State, bWant](FString& D) { const bool bNow = State(); D = bNow ? TEXT("on") : TEXT("off"); return bNow == bWant; }, 0.7f);
	};

	// ---------- Start and the menu ----------
	Add(TEXT("start: the player is at the helm of the ship"), nullptr, [this](FString& D)
	{
		D = Pawn() ? Pawn()->GetName() : FString(TEXT("no vehicle"));
		return Pawn() && Pawn() == Ship() && Lars() && ShipRov();
	}, 0.1f, false, true);
	Act(TEXT("picture: start"), [this]() { Shot(TEXT("c00_start")); }, 1.0f);
	OpenMenu(TEXT(""));
	Act(TEXT("picture: menu"), [this]() { Shot(TEXT("c01_menu")); }, 1.0f);
	Add(TEXT("Esc closes the menu"), [this]() { Tap(EKeys::Escape); }, [this](FString& D) { return !MenuWidget().IsValid(); }, 0.7f);
	OpenMenu(TEXT(" again"));
	Add(TEXT("O closes the menu"), [this]() { Tap(EKeys::O); }, [this](FString& D) { return !MenuWidget().IsValid(); }, 0.7f);

	// ---------- Ship ----------
	Add(TEXT("ship: W held 2 s = throttle lever ahead"), [this]() { KeyDown(EKeys::W); }, [this](FString& D)
	{
		D = FString::Printf(TEXT("lever %.2f"), Ship()->ThrottleSetpoint);
		return Ship()->ThrottleSetpoint > 0.3f;
	}, 2.0f);
	Add(TEXT("ship: X = all stop"), [this]() { Tap(EKeys::X); }, [this](FString& D)
	{
		D = FString::Printf(TEXT("lever %.2f"), Ship()->ThrottleSetpoint);
		return FMath::Abs(Ship()->ThrottleSetpoint) < 0.05f;
	}, 0.7f);
	Add(TEXT("ship: D held 1.5 s = rudder to starboard"), [this]() { KeyDown(EKeys::D); }, [this](FString& D)
	{
		D = FString::Printf(TEXT("rudder %.2f"), Ship()->RudderPosition);
		return Ship()->RudderPosition > 0.05f;
	}, 1.5f);
	Add(TEXT("ship: A held 3 s = rudder to port"), [this]() { KeyDown(EKeys::A); }, [this](FString& D)
	{
		D = FString::Printf(TEXT("rudder %.2f"), Ship()->RudderPosition);
		return Ship()->RudderPosition < -0.05f;
	}, 3.0f);
	Toggle(TEXT("ship: H = autopilot on"), EKeys::H, [this]() { return Ship()->bAutopilot; }, true);
	Toggle(TEXT("ship: H = autopilot off"), EKeys::H, [this]() { return Ship()->bAutopilot; }, false);
	Toggle(TEXT("ship: G = dynamic positioning on"), EKeys::G, [this]() { return Ship()->FindComponentByClass<UDynamicPositioningComponent>()->IsEngaged(); }, true);
	Toggle(TEXT("ship: G = dynamic positioning off"), EKeys::G, [this]() { return Ship()->FindComponentByClass<UDynamicPositioningComponent>()->IsEngaged(); }, false);
	Add(TEXT("ship: Insert = free camera"), [this]() { Tap(EKeys::Insert); }, [this](FString& D) { return Cast<AFreeCameraPawn>(Pawn()) != nullptr; }, 0.8f);
	Add(TEXT("free camera: Insert = back to the ship"), [this]() { Tap(EKeys::Insert); }, [this](FString& D) { return Pawn() == Ship(); }, 0.8f);
	Act(TEXT("click into the game view (the window takes the mouse)"), [this]() { ClickViewport(); }, 0.5f);
	Add(TEXT("ship: mouse 300 px right = camera orbits the ship"), [this]() { Before = PC()->GetControlRotation().Yaw; MouseMove(300.0f, 0.0f); }, [this](FString& D)
	{
		const float Turn = FMath::FindDeltaAngleDegrees(float(Before), PC()->GetControlRotation().Yaw);
		D = FString::Printf(TEXT("view yaw moved %+.1f deg"), Turn);
		return Turn > 5.0f;
	}, 0.8f);
	Add(TEXT("Tab goes round the vehicles and back to the ship"), [this]() { Counter = 0; LastTab = -10.0; TabTrail = Pawn()->GetName(); Before = 0.0; }, [this](FString& D)
	{
		if (Counter > 0 && Clock - LastTab > 0.8 && Before < Counter)
		{
			TabTrail += TEXT(" -> ") + (Pawn() ? Pawn()->GetName() : FString(TEXT("nothing")));
			Before = Counter;
			if (Pawn() == Ship())
			{
				D = FString::Printf(TEXT("%d presses: %s"), Counter, *TabTrail);
				return true;
			}
		}
		if (Clock - LastTab > 0.9 && Before >= Counter)
		{
			Tap(EKeys::Tab);
			LastTab = Clock;
			++Counter;
		}
		D = TabTrail;
		return false;
	}, 12.0f, true);

	// ---------- LARS from the bridge ----------
	Add(TEXT("LARS: P = heave compensation off"), [this]() { Tap(EKeys::P); }, [this](FString& D) { return !Lars()->bHeaveCompensation; }, 0.7f);
	Add(TEXT("LARS: P = heave compensation on"), [this]() { Tap(EKeys::P); }, [this](FString& D) { return Lars()->bHeaveCompensation; }, 0.7f);
	Add(TEXT("LARS: L = launch starts"), [this]() { Tap(EKeys::L); }, [this](FString& D)
	{
		D = Lars()->GetStateText();
		return Lars()->GetState() != ELarsState::Stowed;
	}, 1.0f, false, true);
	Act(TEXT("picture: launch"), [this]() { Shot(TEXT("c02_lars_launch")); }, 8.0f);
	Add(TEXT("LARS: reaches working depth (waiting)"), nullptr, [this](FString& D)
	{
		D = FString::Printf(TEXT("%s, %.0f s"), *Lars()->GetStateText(), Clock - StepStart);
		return Lars()->GetState() == ELarsState::AtDepth;
	}, 300.0f, true, true);
	Add(TEXT("LARS: Down held 3 s = winch pays out"), [this]() { Before = Lars()->GetUmbilicalLengthM(); KeyDown(EKeys::Down); }, [this](FString& D)
	{
		D = FString::Printf(TEXT("umbilical %.1f -> %.1f m"), Before, Lars()->GetUmbilicalLengthM());
		return Lars()->GetUmbilicalLengthM() > Before + 0.3;
	}, 3.0f);
	Add(TEXT("LARS: Up held 3 s = winch hauls in"), [this]() { Before = Lars()->GetUmbilicalLengthM(); KeyDown(EKeys::Up); }, [this](FString& D)
	{
		D = FString::Printf(TEXT("umbilical %.1f -> %.1f m"), Before, Lars()->GetUmbilicalLengthM());
		return Lars()->GetUmbilicalLengthM() < Before - 0.3;
	}, 3.0f);

	// ---------- ROV ----------
	Add(TEXT("Tab until the ROV"), [this]() { Counter = 0; LastTab = -10.0; TabTrail = TEXT("ship"); }, [this](FString& D)
	{
		D = FString::Printf(TEXT("%d presses"), Counter);
		return TabTo(ShipRov());
	}, 12.0f, true, true);
	Act(TEXT("picture: ROV pilot camera, still hanging from the A-frame"), [this]() { Shot(TEXT("c03_rov_docked")); }, 1.0f);
	Add(TEXT("ROV: L = leaves the docking head"), [this]() { Tap(EKeys::L); }, [this](FString& D) { return !ShipRov()->IsDocked(); }, 1.5f, false, true);
	Add(TEXT("ROV: C held 4 s = dive"), [this, Rov]() { Before = Rov()->GetDepthM(); KeyDown(EKeys::C); }, [this, Rov](FString& D)
	{
		D = FString::Printf(TEXT("depth %.1f -> %.1f m"), Before, Rov()->GetDepthM());
		return Rov()->GetDepthM() > Before + 0.5;
	}, 4.0f);
	Add(TEXT("ROV: W held 3 s = ahead"), [this]() { KeyDown(EKeys::W); }, [this, Rov](FString& D)
	{
		const FVector V = RovLocalVelocity(Rov());
		D = FString::Printf(TEXT("surge %.2f m/s"), V.X);
		return V.X > 0.15;
	}, 3.0f);
	Add(TEXT("ROV: S held 3 s = astern"), [this, Rov]() { Before = RovLocalVelocity(Rov()).X; KeyDown(EKeys::S); }, [this, Rov](FString& D)
	{
		const FVector V = RovLocalVelocity(Rov());
		D = FString::Printf(TEXT("surge %.2f -> %.2f m/s"), Before, V.X);
		return V.X < Before - 0.15;
	}, 3.0f);
	Add(TEXT("ROV: E held 3 s = sideways to starboard"), [this, Rov]() { Before = RovLocalVelocity(Rov()).Y; KeyDown(EKeys::E); }, [this, Rov](FString& D)
	{
		const FVector V = RovLocalVelocity(Rov());
		D = FString::Printf(TEXT("sway %.2f -> %.2f m/s"), Before, V.Y);
		return V.Y > Before + 0.1;
	}, 3.0f);
	Add(TEXT("ROV: Q held 3 s = sideways to port"), [this, Rov]() { Before = RovLocalVelocity(Rov()).Y; KeyDown(EKeys::Q); }, [this, Rov](FString& D)
	{
		const FVector V = RovLocalVelocity(Rov());
		D = FString::Printf(TEXT("sway %.2f -> %.2f m/s"), Before, V.Y);
		return V.Y < Before - 0.1;
	}, 3.0f);
	Add(TEXT("ROV: Space held 3 s = rise"), [this, Rov]() { Before = Rov()->GetDepthM(); KeyDown(EKeys::SpaceBar); }, [this, Rov](FString& D)
	{
		D = FString::Printf(TEXT("depth %.2f -> %.2f m"), Before, Rov()->GetDepthM());
		return Rov()->GetDepthM() < Before - 0.1;
	}, 3.0f);
	Add(TEXT("ROV: D held 2 s = turn to starboard"), [this, Rov]() { Before = Rov()->GetActorRotation().Yaw; KeyDown(EKeys::D); }, [this, Rov](FString& D)
	{
		const float Turn = FMath::FindDeltaAngleDegrees(float(Before), Rov()->GetActorRotation().Yaw);
		D = FString::Printf(TEXT("turned %+.1f deg"), Turn);
		return Turn > 3.0f;
	}, 2.0f);
	// Still swinging to starboard from D: what A must do is reverse the turn rate (heading alone can still be ahead).
	auto YawRate = [](const ARovPawn* R)
	{
		const UPrimitiveComponent* Body = Cast<UPrimitiveComponent>(R->GetRootComponent());
		return Body && Body->IsSimulatingPhysics() ? double(Body->GetPhysicsAngularVelocityInDegrees().Z) : 0.0;
	};
	Add(TEXT("ROV: A held 2 s = turn to port"), [this, Rov, YawRate]() { Before = YawRate(Rov()); Before2 = Rov()->GetActorRotation().Yaw; KeyDown(EKeys::A); }, [this, Rov, YawRate](FString& D)
	{
		const double Rate = YawRate(Rov());
		D = FString::Printf(TEXT("turn rate %+.1f -> %+.1f deg/s (heading moved %+.1f deg meanwhile)"), Before, Rate, FMath::FindDeltaAngleDegrees(float(Before2), Rov()->GetActorRotation().Yaw));
		return Rate < Before - 10.0;
	}, 2.0f);
	struct FAuto { FKey Key; const TCHAR* Name; bool ARovPawn::* Flag; };
	const FAuto Autos[] = {
		{ EKeys::H, TEXT("auto heading"), &ARovPawn::bAutoHeading }, { EKeys::J, TEXT("auto depth"), &ARovPawn::bAutoDepth },
		{ EKeys::K, TEXT("auto altitude"), &ARovPawn::bAutoAltitude }, { EKeys::G, TEXT("station keeping"), &ARovPawn::bStationKeeping } };
	for (const FAuto& A : Autos)
	{
		bool ARovPawn::* Flag = A.Flag;
		Toggle(FString::Printf(TEXT("ROV: %s = %s on"), *A.Key.ToString(), A.Name), A.Key, [Rov, Flag]() { return Rov()->*Flag; }, true);
		Toggle(FString::Printf(TEXT("ROV: %s = %s off"), *A.Key.ToString(), A.Name), A.Key, [Rov, Flag]() { return Rov()->*Flag; }, false);
	}
	// The one-hour run lost the depth hold twice: J pressed in the very frame C was let go, and that last instant of
	// "stick down" switched the hold straight off. Same thing on purpose here, then a real override.
	Add(TEXT("C held, J pressed with C still down, C let go 0.2 s later = depth hold stays on"), [this]() { Counter = 0; KeyDown(EKeys::C); }, [this, Rov](FString& D)
	{
		const double T = Clock - StepStart;
		if (Counter == 0 && T >= 1.0)
		{
			Tap(EKeys::J);							// C is still down here
			ReleaseAt.Add(EKeys::C, Clock + 0.2);	// and comes up a moment later, as fingers do
			Counter = 1;
		}
		D = Rov()->bAutoDepth ? FString::Printf(TEXT("holding %.1f m"), Rov()->TargetDepth) : FString(TEXT("switched itself off"));
		return Counter == 1 && T >= 2.5 && Rov()->bAutoDepth;
	}, 3.0f, true);
	Add(TEXT("C held 1 s with the depth hold on = pilot override switches it off"), [this]() { KeyDown(EKeys::C); }, [Rov](FString& D)
	{
		return !Rov()->bAutoDepth;
	}, 1.0f);
	Toggle(TEXT("ROV: F = lamps on"), EKeys::F, [Rov]() { return Rov()->AreLightsOn(); }, true);
	Add(TEXT("ROV: ] = lamps brighter"), [this, Rov]() { Before = Rov()->LightLevel; Tap(EKeys::RightBracket); }, [this, Rov](FString& D)
	{
		D = FString::Printf(TEXT("dimmer %.0f -> %d"), Before, Rov()->LightLevel);
		return Rov()->LightLevel > Before;
	}, 0.7f);
	Add(TEXT("ROV: [ = lamps dimmer"), [this, Rov]() { Before = Rov()->LightLevel; Tap(EKeys::LeftBracket); }, [this, Rov](FString& D)
	{
		D = FString::Printf(TEXT("dimmer %.0f -> %d"), Before, Rov()->LightLevel);
		return Rov()->LightLevel < Before;
	}, 0.7f);
	Add(TEXT("ROV: = = stick gain up"), [this, Rov]() { Before = Rov()->PilotGain; Tap(EKeys::Equals); }, [this, Rov](FString& D)
	{
		D = FString::Printf(TEXT("gain %.0f%% -> %.0f%%"), Before * 100.0, Rov()->PilotGain * 100.0f);
		return Rov()->PilotGain > Before + 0.01;
	}, 0.7f);
	Add(TEXT("ROV: - = stick gain down"), [this, Rov]() { Before = Rov()->PilotGain; Tap(EKeys::Hyphen); }, [this, Rov](FString& D)
	{
		D = FString::Printf(TEXT("gain %.0f%% -> %.0f%%"), Before * 100.0, Rov()->PilotGain * 100.0f);
		return Rov()->PilotGain < Before - 0.01;
	}, 0.7f);
	Add(TEXT("ROV: V = jaw camera"), [this]() { Tap(EKeys::V); }, [Rov](FString& D) { return Rov()->View == ARovPawn::ERovView::Jaw; }, 0.7f);
	Act(TEXT("picture: jaw camera"), [this]() { Shot(TEXT("c04_jaw_camera")); }, 1.0f);
	Add(TEXT("ROV: V = chase camera"), [this]() { Tap(EKeys::V); }, [Rov](FString& D) { return Rov()->View == ARovPawn::ERovView::Chase; }, 0.7f);
	Act(TEXT("picture: chase camera"), [this]() { Shot(TEXT("c05_chase_camera")); }, 1.0f);
	Add(TEXT("ROV: V = back to the pilot camera"), [this]() { Tap(EKeys::V); }, [Rov](FString& D) { return Rov()->View == ARovPawn::ERovView::Pilot; }, 0.7f);

	// ---------- Mouse: the pilot camera's pan-and-tilt ----------
	Act(TEXT("click into the game view (the window takes the mouse)"), [this]() { ClickViewport(); }, 0.5f);
	Add(TEXT("mouse 300 px right = pilot camera pans to starboard"), [this, Rov]() { Before = Rov()->CameraPan; MouseMove(300.0f, 0.0f); }, [this, Rov](FString& D)
	{
		D = FString::Printf(TEXT("pan %+.1f -> %+.1f deg"), Before, Rov()->CameraPan);
		return Rov()->CameraPan > Before + 5.0;
	}, 0.8f);
	Add(TEXT("mouse 150 px up = camera tilts up"), [this, Rov]() { Before = Rov()->CameraTilt; MouseMove(0.0f, -150.0f); }, [this, Rov](FString& D)
	{
		D = FString::Printf(TEXT("tilt %+.1f -> %+.1f deg"), Before, Rov()->CameraTilt);
		return Rov()->CameraTilt > Before + 5.0;
	}, 0.8f);
	Act(TEXT("picture: camera panned with the mouse"), [this]() { Shot(TEXT("c04b_mouse_pan")); }, 1.0f);
	Add(TEXT("middle mouse button = camera centred"), [this]() { MouseButtonTap(EKeys::MiddleMouseButton); }, [Rov](FString& D)
	{
		D = FString::Printf(TEXT("pan %+.1f  tilt %+.1f deg"), Rov()->CameraPan, Rov()->CameraTilt);
		return FMath::Abs(Rov()->CameraPan) < 0.5f && FMath::Abs(Rov()->CameraTilt + 10.0f) < 0.5f;
	}, 0.7f);
	Add(TEXT("V = jaw camera (the mouse does nothing there: fixed to the wrist)"), [this]() { Tap(EKeys::V); }, [Rov](FString& D) { return Rov()->View == ARovPawn::ERovView::Jaw; }, 0.4f);
	Add(TEXT("V = chase camera"), [this]() { Tap(EKeys::V); }, [Rov](FString& D) { return Rov()->View == ARovPawn::ERovView::Chase; }, 0.4f);
	Add(TEXT("chase camera: mouse 300 px left = view orbits"), [this]() { Before = PC()->GetControlRotation().Yaw; MouseMove(-300.0f, 0.0f); }, [this](FString& D)
	{
		const float Turn = FMath::FindDeltaAngleDegrees(float(Before), PC()->GetControlRotation().Yaw);
		D = FString::Printf(TEXT("view yaw moved %+.1f deg"), Turn);
		return Turn < -5.0f;
	}, 0.8f);
	Add(TEXT("V = back to the pilot camera"), [this]() { Tap(EKeys::V); }, [Rov](FString& D) { return Rov()->View == ARovPawn::ERovView::Pilot; }, 0.7f);
	Toggle(TEXT("ROV: M = arm mode on (gamepad sticks on the arm)"), EKeys::M, [Rov]() { return Rov()->bArmMode; }, true);
	Toggle(TEXT("ROV: M = arm mode off"), EKeys::M, [Rov]() { return Rov()->bArmMode; }, false);

	// ---------- Manipulator ----------
	struct FJointKeys { FKey Plus; FKey Minus; EArmJoint Joint; const TCHAR* Name; };
	const FJointKeys Joints[] = {
		{ EKeys::Down, EKeys::Up, EArmJoint::Shoulder, TEXT("shoulder") }, { EKeys::PageUp, EKeys::PageDown, EArmJoint::Elbow, TEXT("elbow") },
		{ EKeys::Right, EKeys::Left, EArmJoint::Slew, TEXT("swing") }, { EKeys::Home, EKeys::End, EArmJoint::WristPitch, TEXT("wrist") },
		{ EKeys::T, EKeys::R, EArmJoint::WristRotate, TEXT("rotate") } };
	for (const FJointKeys& J : Joints)
	{
		const EArmJoint Joint = J.Joint;
		const FKey Plus = J.Plus;
		const FKey Minus = J.Minus;
		Add(FString::Printf(TEXT("arm: %s held 2 s = %s +"), *Plus.ToString(), J.Name), [this, Arm, Joint, Plus]() { Before = Arm()->GetJointAngle(Joint); KeyDown(Plus); }, [this, Arm, Joint](FString& D)
		{
			const float A = Arm()->GetJointAngle(Joint);
			D = FString::Printf(TEXT("%.1f -> %.1f deg"), Before, A);
			return A > Before + 1.0;
		}, 2.0f);
		Add(FString::Printf(TEXT("arm: %s held 1 s = %s -"), *Minus.ToString(), J.Name), [this, Arm, Joint, Minus]() { Before = Arm()->GetJointAngle(Joint); KeyDown(Minus); }, [this, Arm, Joint](FString& D)
		{
			const float A = Arm()->GetJointAngle(Joint);
			D = FString::Printf(TEXT("%.1f -> %.1f deg"), Before, A);
			return A < Before - 1.0;
		}, 1.0f);
	}
	Add(TEXT("arm: Z held 2 s = jaw opens"), [this, Arm]() { Before = Arm()->GetJawOpeningCm(); KeyDown(EKeys::Z); }, [this, Arm](FString& D)
	{
		D = FString::Printf(TEXT("jaw %.1f -> %.1f cm"), Before, Arm()->GetJawOpeningCm());
		return Arm()->GetJawOpeningCm() > Before + 0.5;
	}, 2.0f);
	Act(TEXT("picture: arm out, pilot camera"), [this]() { Shot(TEXT("c06_arm_out")); }, 1.0f);
	Add(TEXT("arm: X held 2 s = jaw closes"), [this, Arm]() { Before = Arm()->GetJawOpeningCm(); KeyDown(EKeys::X); }, [this, Arm](FString& D)
	{
		D = FString::Printf(TEXT("jaw %.1f -> %.1f cm"), Before, Arm()->GetJawOpeningCm());
		return Arm()->GetJawOpeningCm() < Before - 0.5;
	}, 2.0f);
	Add(TEXT("arm: B = stow (waiting until folded)"), [this]() { Tap(EKeys::B); }, [this, Arm](FString& D)
	{
		D = FString::Printf(TEXT("%.0f s"), Clock - StepStart);
		return Arm()->IsStowed();
	}, 30.0f, true);

	// ---------- Navigation display ----------
	auto NavOn = [this]() { const UMaritimeHudSubsystem* H = GetWorld()->GetSubsystem<UMaritimeHudSubsystem>(); return H && H->bNavPanel; };
	Toggle(TEXT("N = navigation panel off"), EKeys::N, NavOn, false);
	Toggle(TEXT("N = navigation panel on"), EKeys::N, NavOn, true);
	auto HudDetail = [this]() { const UMaritimeHudSubsystem* H = GetWorld()->GetSubsystem<UMaritimeHudSubsystem>(); return H ? int32(H->Detail) : -1; };
	Act(TEXT("picture: pilot screen (operator overlay)"), [this]() { Shot(TEXT("c06b_pilot_screen")); }, 1.0f);
	Add(TEXT("I = all data and keys"), [this]() { Tap(EKeys::I); }, [HudDetail](FString& D) { return HudDetail() == int32(UMaritimeHudSubsystem::EDetail::Data); }, 0.7f);
	Act(TEXT("picture: data page"), [this]() { Shot(TEXT("c06c_data_page")); }, 1.0f);
	Add(TEXT("I = readouts off"), [this]() { Tap(EKeys::I); }, [HudDetail](FString& D) { return HudDetail() == int32(UMaritimeHudSubsystem::EDetail::Off); }, 0.7f);
	Add(TEXT("I = operator screen again"), [this]() { Tap(EKeys::I); }, [HudDetail](FString& D) { return HudDetail() == int32(UMaritimeHudSubsystem::EDetail::Console); }, 0.7f);
	Add(TEXT(". = sonar range up"), [this, Rov]() { Before = Rov()->GetSonar()->RangeM; Tap(EKeys::Period); }, [this, Rov](FString& D)
	{
		D = FString::Printf(TEXT("%.0f -> %.0f m"), Before, Rov()->GetSonar()->RangeM);
		return Rov()->GetSonar()->RangeM > Before;
	}, 0.7f);
	Add(TEXT(", = sonar range down"), [this, Rov]() { Before = Rov()->GetSonar()->RangeM; Tap(EKeys::Comma); }, [this, Rov](FString& D)
	{
		D = FString::Printf(TEXT("%.0f -> %.0f m"), Before, Rov()->GetSonar()->RangeM);
		return Rov()->GetSonar()->RangeM < Before;
	}, 0.7f);

	// ---------- Arcade ----------
	Toggle(TEXT("ROV: P = arcade mode on"), EKeys::P, [Rov]() { return Rov()->IsArcade(); }, true);
	Add(TEXT("arcade: W held 2 s = fast ahead"), [this]() { KeyDown(EKeys::W); }, [this, Rov](FString& D)
	{
		const FVector V = RovLocalVelocity(Rov());
		D = FString::Printf(TEXT("surge %.2f m/s"), V.X);
		return V.X > 1.0;
	}, 2.0f);
	Act(TEXT("picture: arcade"), [this]() { Shot(TEXT("c07_arcade")); }, 1.0f);
	Toggle(TEXT("ROV: P = arcade mode off (physics back)"), EKeys::P, [Rov]() { return Rov()->IsArcade(); }, false);

	// ---------- Gamepad (events as an Xbox pad sends them) ----------
	Add(TEXT("gamepad: left stick forward 2 s = ahead"), [this, Rov]() { Before = RovLocalVelocity(Rov()).X; Analog(EKeys::Gamepad_LeftY, 1.0f); }, [this, Rov](FString& D)
	{
		const FVector V = RovLocalVelocity(Rov());
		D = FString::Printf(TEXT("surge %.2f -> %.2f m/s"), Before, V.X);
		return V.X > Before + 0.1;
	}, 2.0f);
	Add(TEXT("gamepad: right stick right 2 s = turn"), [this, Rov]() { Before = Rov()->GetActorRotation().Yaw; Analog(EKeys::Gamepad_RightX, 1.0f); }, [this, Rov](FString& D)
	{
		const float Turn = FMath::FindDeltaAngleDegrees(float(Before), Rov()->GetActorRotation().Yaw);
		D = FString::Printf(TEXT("turned %+.1f deg"), Turn);
		return Turn > 3.0f;
	}, 2.0f);
	Toggle(TEXT("gamepad: Y = auto heading on"), EKeys::Gamepad_FaceButton_Top, [Rov]() { return Rov()->bAutoHeading; }, true);
	Toggle(TEXT("gamepad: Y = auto heading off"), EKeys::Gamepad_FaceButton_Top, [Rov]() { return Rov()->bAutoHeading; }, false);
	Toggle(TEXT("gamepad: View = sticks on the arm"), EKeys::Gamepad_Special_Left, [Rov]() { return Rov()->bArmMode; }, true);
	Add(TEXT("gamepad (arm mode): left stick up 2 s = shoulder"), [this, Arm]() { Before = Arm()->GetJointAngle(EArmJoint::Shoulder); Analog(EKeys::Gamepad_LeftY, -1.0f); }, [this, Arm](FString& D)
	{
		const float A = Arm()->GetJointAngle(EArmJoint::Shoulder);
		D = FString::Printf(TEXT("%.1f -> %.1f deg"), Before, A);
		return FMath::Abs(A - Before) > 1.0;
	}, 2.0f);
	Add(TEXT("gamepad (arm mode): left stick right 2 s = swing"), [this, Arm]() { Before = Arm()->GetJointAngle(EArmJoint::Slew); Analog(EKeys::Gamepad_LeftX, 1.0f); }, [this, Arm](FString& D)
	{
		const float A = Arm()->GetJointAngle(EArmJoint::Slew);
		D = FString::Printf(TEXT("%.1f -> %.1f deg"), Before, A);
		return FMath::Abs(A - Before) > 1.0;
	}, 2.0f);
	Add(TEXT("gamepad (arm mode): D-pad down = stow"), [this]() { Tap(EKeys::Gamepad_DPad_Down); }, [this, Arm](FString& D)
	{
		D = FString::Printf(TEXT("%.0f s"), Clock - StepStart);
		return Arm()->IsStowed();
	}, 30.0f, true);
	Toggle(TEXT("gamepad: View = sticks back on the vehicle"), EKeys::Gamepad_Special_Left, [Rov]() { return Rov()->bArmMode; }, false);

	// ---------- Free camera and menu while flying ----------
	Add(TEXT("ROV: Insert = free camera"), [this]() { Tap(EKeys::Insert); }, [this](FString& D) { return Cast<AFreeCameraPawn>(Pawn()) != nullptr; }, 0.8f);
	Add(TEXT("free camera: Insert = back to the ROV"), [this]() { Tap(EKeys::Insert); }, [this](FString& D) { return Pawn() == ShipRov(); }, 0.8f);
	OpenMenu(TEXT(" while flying"));
	Add(TEXT("Esc closes it"), [this]() { Tap(EKeys::Escape); }, [this](FString& D) { return !MenuWidget().IsValid(); }, 0.7f);
	Add(TEXT("ROV keys work after the menu (W held 2 s)"), [this, Rov]() { Before = RovLocalVelocity(Rov()).X; KeyDown(EKeys::W); }, [this, Rov](FString& D)
	{
		const FVector V = RovLocalVelocity(Rov());
		D = FString::Printf(TEXT("surge %.2f -> %.2f m/s"), Before, V.X);
		return V.X > Before + 0.08;
	}, 2.0f);

	// ---------- Recovery ----------
	// The LARS lifts the ROV only from the recovery ring under the A-frame: fly there first, with the keys.
	Add(TEXT("ROV: fly into the recovery ring under the A-frame"), nullptr, [this, Rov](FString& D)
	{
		FVector Centre;
		double Radius = 0.0, HalfHeight = 0.0;
		if (!Lars()->GetRecoveryZone(Centre, Radius, HalfHeight))
		{
			D = TEXT("no ring shown");
			return false;
		}
		Fly(Rov(), Centre, Ship()->GetActorRotation().Yaw, 150.0f);
		D = FString::Printf(TEXT("%.1f m from the ring, %.0f s"), Lars()->GetRovDistanceToRecoveryZone(), Clock - StepStart);
		return Lars()->IsRovInRecoveryZone() && (Rov()->GetVelocity() - Ship()->GetVelocity()).Size() < 25.0;
	}, 240.0f, true, true);
	Add(TEXT("pilot screen: the prompt says the ROV is in the ring"), [this]() { ReleaseAll(); }, [](FString& D)
	{
		D = SConsoleOverlay::GetLastPrompt();
		return D.Contains(TEXT("RECOVERY RING"));
	}, 1.0f);
	Act(TEXT("picture: ROV in the recovery ring"), [this]() { Shot(TEXT("c07b_recovery_ring")); }, 1.0f);
	Add(TEXT("Tab back to the ship"), [this]() { Counter = 0; LastTab = -10.0; }, [this](FString& D)
	{
		D = FString::Printf(TEXT("%d presses"), Counter);
		return TabTo(Ship());
	}, 12.0f, true, true);
	Add(TEXT("LARS: K = recovery starts"), [this]() { Tap(EKeys::K); }, [this](FString& D)
	{
		D = Lars()->GetStateText();
		return Lars()->GetState() != ELarsState::AtDepth;
	}, 1.0f);
	Act(TEXT("picture: recovery"), [this]() { Shot(TEXT("c08_recovery")); }, 5.0f);
	Add(TEXT("LARS: ROV back on deck (waiting)"), nullptr, [this](FString& D)
	{
		D = FString::Printf(TEXT("%s, ROV docked %d, %.0f s"), *Lars()->GetStateText(), ShipRov()->IsDocked() ? 1 : 0, Clock - StepStart);
		return Lars()->GetState() == ELarsState::Stowed && ShipRov()->IsDocked();
	}, 300.0f, true);

	// ---------- Crew stations from the menu (single player) ----------
	OpenMenu(TEXT(" (crew stations)"));
	Add(TEXT("click 'Arm co-pilot'"), [this]() { Click(TEXT("Arm co-pilot")); }, [this](FString& D)
	{
		D = PC()->GetStationTarget() ? PC()->GetStationTarget()->GetName() : FString(TEXT("no target"));
		return PC()->GetStation() == ECrewStation::ArmCoPilot;
	}, 1.0f);
	Act(TEXT("picture: arm co-pilot station"), [this]() { Shot(TEXT("c09_arm_station")); }, 1.0f);
	Add(TEXT("arm station: Down held 2 s = shoulder"), [this, Arm]() { Before = Arm()->GetJointAngle(EArmJoint::Shoulder); KeyDown(EKeys::Down); }, [this, Arm](FString& D)
	{
		const float A = Arm()->GetJointAngle(EArmJoint::Shoulder);
		D = FString::Printf(TEXT("%.1f -> %.1f deg"), Before, A);
		return A > Before + 1.0;
	}, 2.0f);
	Add(TEXT("arm station: B = stow"), [this]() { Tap(EKeys::B); }, [this, Arm](FString& D) { return Arm()->IsStowed(); }, 30.0f, true);
	Add(TEXT("arm station: Tab = leave, drive a vehicle"), [this]() { Tap(EKeys::Tab); }, [this](FString& D)
	{
		D = Pawn() ? Pawn()->GetName() : FString(TEXT("no vehicle"));
		return PC()->GetStation() == ECrewStation::Vehicle && Pawn() != nullptr;
	}, 1.0f);
	OpenMenu(TEXT(" (crew stations)"));
	Add(TEXT("click 'LARS operator'"), [this]() { Click(TEXT("LARS operator")); }, [this](FString& D) { return PC()->GetStation() == ECrewStation::LarsOperator; }, 1.0f);
	Act(TEXT("picture: LARS operator station"), [this]() { Shot(TEXT("c10_lars_station")); }, 1.0f);
	Add(TEXT("LARS station: L = launch"), [this]() { Tap(EKeys::L); }, [this](FString& D)
	{
		D = Lars()->GetStateText();
		return Lars()->GetState() != ELarsState::Stowed;
	}, 1.0f);
	Add(TEXT("LARS station: Tab = leave, drive a vehicle"), [this]() { Tap(EKeys::Tab); }, [this](FString& D)
	{
		D = Pawn() ? Pawn()->GetName() : FString(TEXT("no vehicle"));
		return PC()->GetStation() == ECrewStation::Vehicle && Pawn() != nullptr;
	}, 1.0f);

	// ---------- Scenarios from the menu ----------
	auto Scenario = [this]() { const AScenarioDirector* D = AScenarioDirector::Find(GetWorld()); return D ? D->GetScenario() : EMaritimeScenario::Free; };
	OpenMenu(TEXT(" (scenarios)"));
	const FString Deep = FString::Printf(TEXT("2   %s"), *AScenarioDirector::GetTitle(EMaritimeScenario::DeepDive));
	Add(TEXT("click '") + Deep + TEXT("'"), [this, Deep]() { Click(Deep); }, [Scenario](FString& D) { return Scenario() == EMaritimeScenario::DeepDive; }, 2.0f);
	Act(TEXT("picture: deep dive start"), [this]() { Shot(TEXT("c11_deep_dive")); }, 6.0f);
	OpenMenu(TEXT(" (scenarios)"));
	Add(TEXT("key 3 = manifold valve scenario"), [this]() { Tap(EKeys::Three); }, [Scenario](FString& D) { return Scenario() == EMaritimeScenario::ManifoldValve; }, 2.0f);
	Act(TEXT("picture: valve scenario start"), [this]() { Shot(TEXT("c12_valve")); }, 6.0f);
	OpenMenu(TEXT(" (scenarios)"));
	const FString Free = TEXT("=") + AScenarioDirector::GetTitle(EMaritimeScenario::Free);
	Add(TEXT("click '") + Free.Mid(1) + TEXT("'"), [this, Free]() { Click(Free); }, [Scenario](FString& D) { return Scenario() == EMaritimeScenario::Free; }, 2.0f);
	Act(TEXT("end"), nullptr, 1.0f);
}

// --- Multiplayer through the menu ----------------------------------------------------------------------------------------

// --- Cable: the umbilical and the ROV after the release, in flight and during the recovery -----------------------------

void UMaritimePlaytestSubsystem::WatchCable(const TCHAR* Phase)
{
	const double Dt = Clock - Watch.LastClock;
	Watch.LastClock = Clock;
	ALarsSystem* L = Lars();
	ARovPawn* Rov = ShipRov();
	if (!L || !Rov || Dt <= 0.0 || Dt > 0.5)
	{
		return;
	}
	TArray<FVector> P;
	double LengthCm = 0.0;
	L->GetUmbilicalShape(P, LengthCm);
	if (P.Num() < 3 || LengthCm <= 1.0)
	{
		return;
	}
	double Drawn = 0.0;
	for (int32 i = 1; i < P.Num(); ++i)
	{
		Drawn += (P[i] - P[i - 1]).Size();
	}
	// Stretch only counts with slack in the cable: pulled taut, the drawn line has to reach the ROV however far the
	// tether limit lets it go (that is the ROV leaning on the limit, not the cable being elastic).
	if (FVector::Dist(P[0], P.Last()) < 0.98 * LengthCm)
	{
		Watch.MaxStretch = FMath::Max(Watch.MaxStretch, Drawn / LengthCm - 1.0);
	}

	// Sag of the middle point below the straight line between the ends: a cable that bounces swings it up and down.
	const int32 M = P.Num() / 2;
	const double Sag = (P[0] + (P.Last() - P[0]) * (double(M) / (P.Num() - 1))).Z - P[M].Z;
	Watch.SagMin = FMath::Min(Watch.SagMin, Sag);
	Watch.SagMax = FMath::Max(Watch.SagMax, Sag);
	if (!Watch.bStarted)
	{
		Watch.SagPeak = Sag;
		Watch.bStarted = true;
	}
	else if (Watch.SagDir == 0)
	{
		Watch.SagDir = Sag > Watch.SagPeak + 5.0 ? 1 : Sag < Watch.SagPeak - 5.0 ? -1 : 0;
		Watch.SagPeak = Watch.SagDir != 0 ? Sag : Watch.SagPeak;
	}
	else if (Watch.SagDir > 0)
	{
		if (Sag > Watch.SagPeak) { Watch.SagPeak = Sag; }
		else if (Sag < Watch.SagPeak - 5.0) { ++Watch.Reversals; Watch.SagDir = -1; Watch.SagPeak = Sag; }
	}
	else
	{
		if (Sag < Watch.SagPeak) { Watch.SagPeak = Sag; }
		else if (Sag > Watch.SagPeak + 5.0) { ++Watch.Reversals; Watch.SagDir = 1; Watch.SagPeak = Sag; }
	}

	// Whip: the fastest point of the cable, minus what the ends do (the ship's heave and the ROV moving it as a whole).
	// The robot ticks before the cable component in a frame, so what it sees moving now moved during the PREVIOUS frame:
	// divide by that frame's time. (Dividing by this frame's made every long frame - each picture stalls one by ~0.4 s -
	// look like a 60 m/s whip.) The cable never simulates more than 0.1 s in one frame.
	const double SimDt = FMath::Min(Watch.LastDt, 0.1);
	Watch.LastDt = Dt;
	if (Watch.Last.Num() == P.Num() && SimDt > 1.0e-3)
	{
		const FVector V0 = (P[0] - Watch.Last[0]) / SimDt;
		const FVector V1 = (P.Last() - Watch.Last.Last()) / SimDt;
		for (int32 i = 1; i < P.Num() - 1; ++i)
		{
			const double S = double(i) / (P.Num() - 1);
			const FVector V = (P[i] - Watch.Last[i]) / SimDt - (V0 + (V1 - V0) * S);
			if (V.Size() > 500.0 && Watch.SpikeLogs < 6)
			{
				// A point jumping more than 5 m/s: say exactly what moved, to tell a real whip from a measuring artefact.
				++Watch.SpikeLogs;
				Log(FString::Printf(TEXT("[cable spike] frame %llu  dt %.4f s  point %d/%d moved %.1f cm (start %.1f cm, end %.1f cm)  chord %.0f cm  length %.0f cm"),
					GFrameCounter, SimDt, i, P.Num() - 1, FVector::Dist(P[i], Watch.Last[i]), FVector::Dist(P[0], Watch.Last[0]),
					FVector::Dist(P.Last(), Watch.Last.Last()), FVector::Dist(P[0], P.Last()), LengthCm));
			}
			Watch.MaxWhip = FMath::Max(Watch.MaxWhip, V.Size() / 100.0);
			if (V.Size() / 100.0 > Watch.WindowWhip)
			{
				Watch.WindowWhip = V.Size() / 100.0;
				Watch.WindowWhipAt = S;
			}
		}
	}
	Watch.Last = P;
	Watch.MaxRovUp = FMath::Max(Watch.MaxRovUp, Rov->GetVelocity().Z / 100.0);
	Watch.MaxRovSpeed2D = FMath::Max(Watch.MaxRovSpeed2D, Rov->GetVelocity().Size2D() / 100.0);
	Watch.MaxRovAcrossShip = FMath::Max(Watch.MaxRovAcrossShip, (Rov->GetVelocity() - (Ship() ? Ship()->GetVelocity() : FVector::ZeroVector)).Size2D() / 100.0);

	if (Clock >= Watch.NextLog)
	{
		Watch.NextLog = Clock + 1.0;
		const FVector Sheave = L->GetSheaveLocation();
		Log(FString::Printf(TEXT("[cable %s] t %4.1f s  ROV vz %+5.2f m/s  from A-frame %5.1f m (across %5.1f m)  cable %5.1f m drawn %5.1f m  sag %5.2f m  whip %.2f m/s at %.2f  %s"),
			Phase, Clock - StepStart, Rov->GetVelocity().Z / 100.0, (Rov->GetActorLocation() - Sheave).Size() / 100.0,
			FVector::Dist2D(Rov->GetActorLocation(), Sheave) / 100.0, LengthCm / 100.0, Drawn / 100.0, Sag / 100.0, Watch.WindowWhip, Watch.WindowWhipAt, *L->GetStateText()));
		Watch.WindowWhip = 0.0;
	}
}

FString UMaritimePlaytestSubsystem::WatchSummary() const
{
	return FString::Printf(TEXT("stretch max %.1f %%  sag %.2f..%.2f m  bounces %d  whip max %.2f m/s  ROV up max %.2f m/s  ROV across max %.2f m/s (%.2f relative to the ship)"),
		Watch.MaxStretch * 100.0, Watch.SagMin / 100.0, Watch.SagMax / 100.0, Watch.Reversals, Watch.MaxWhip, Watch.MaxRovUp, Watch.MaxRovSpeed2D, Watch.MaxRovAcrossShip);
}

void UMaritimePlaytestSubsystem::BuildCable()
{
	auto Rov = [this]() { return ShipRov(); };
	Add(TEXT("start: the player is at the helm of the ship"), nullptr, [this](FString& D)
	{
		return Pawn() && Pawn() == Ship() && Lars() && ShipRov();
	}, 0.1f, false, true);
	Add(TEXT("ship: L = launch, wait for the ROV in the water"), [this]() { Tap(EKeys::L); }, [this](FString& D)
	{
		D = Lars()->GetStateText();
		return Lars()->GetState() == ELarsState::AtDepth;
	}, 300.0f, true, true);
	Add(TEXT("Tab to the ROV"), [this]() { LastTab = -10.0; }, [this, Rov](FString& D) { return TabTo(Rov()); }, 12.0f, true, true);
	Add(TEXT("V to the chase camera (sees the cable)"), nullptr, [this, Rov](FString& D)
	{
		if (Rov()->View == ARovPawn::ERovView::Chase)
		{
			return true;
		}
		if (Clock - LastTab > 0.6)
		{
			Tap(EKeys::V);
			LastTab = Clock;
		}
		return false;
	}, 5.0f, true);
	Add(TEXT("ROV: L = release; watch the umbilical 20 s"), [this]() { Tap(EKeys::L); ResetWatch(); }, [this, Rov](FString& D)
	{
		WatchCable(TEXT("release"));
		if (FMath::IsNearlyEqual(Clock - StepStart, 3.0, 0.02))
		{
			Shot(TEXT("k01_release"));
		}
		D = WatchSummary();
		return Clock - StepStart >= 20.0 && !Rov()->IsDocked();
	}, 24.0f, true);
	// Before the drag-damped cable (stage 21) this read: stretch 6.7 %, 16 bounces. Whip: the part of the cable still in
	// the air above the waves falls freely when the release adds slack (~3 m/s after half a second, as a real rope does).
	Add(TEXT("after the release the cable hangs calm (stretch < 1 %, <= 3 bounces, whip < 5 m/s)"), nullptr, [this](FString& D)
	{
		D = WatchSummary();
		return Watch.MaxStretch < 0.01 && Watch.Reversals <= 3 && Watch.MaxWhip < 5.0;
	}, 0.1f);
	Add(TEXT("after the release the ROV holds its depth (not drifting up)"), nullptr, [this, Rov](FString& D)
	{
		D = FString::Printf(TEXT("ROV up max %.2f m/s, depth hold %s"), Watch.MaxRovUp, Rov()->bAutoDepth ? TEXT("on") : TEXT("off"));
		return Watch.MaxRovUp < 0.15 && Rov()->bAutoDepth;
	}, 0.1f);
	Add(TEXT("dive 10 s (C held)"), [this]() { KeyDown(EKeys::C); ResetWatch(); }, [this](FString& D)
	{
		WatchCable(TEXT("dive"));
		D = WatchSummary();
		return Clock - StepStart >= 10.0;
	}, 12.0f, true);
	Add(TEXT("fly ahead 15 s (W held)"), [this]() { KeyDown(EKeys::W); ResetWatch(); }, [this](FString& D)
	{
		WatchCable(TEXT("fly"));
		if (FMath::IsNearlyEqual(Clock - StepStart, 12.0, 0.02))
		{
			Shot(TEXT("k02_flying"));
		}
		D = WatchSummary();
		return Clock - StepStart >= 15.0;
	}, 17.0f, true);
	Add(TEXT("hands off 12 s: the cable settles"), [this]() { ResetWatch(); }, [this](FString& D)
	{
		WatchCable(TEXT("settle"));
		D = WatchSummary();
		return Clock - StepStart >= 12.0;
	}, 14.0f, true);
	Add(TEXT("Tab back to the ship"), [this]() { LastTab = -10.0; }, [this](FString& D) { return TabTo(Ship()); }, 12.0f, true, true);
	// The monkey once steamed off with the ROV in the water and towed it at 4.8 m/s: with the ROV out, the ship only creeps.
	Add(TEXT("ship: W held 20 s with the ROV in the water = speed held under 2.2 kn"), [this]() { KeyDown(EKeys::W); Before = 0.0; }, [this](FString& D)
	{
		const float Kn = Ship()->Propulsion->GetSpeedKnots();
		Before = FMath::Max(Before, double(Kn));
		D = FString::Printf(TEXT("lever %.2f, speed %.2f kn (max %.2f), umbilical tension %.1f kN"), Ship()->ThrottleSetpoint, Kn, Before, Lars()->GetTensionKN());
		return Before > 0.8 && Before < 2.2 && Lars()->GetTensionKN() < Lars()->SafeWorkingLoadKN;
	}, 20.0f);
	Add(TEXT("ship: X = all stop again"), [this]() { Tap(EKeys::X); }, [this](FString& D) { return FMath::Abs(Ship()->ThrottleSetpoint) < 0.05f; }, 1.0f);
	Add(TEXT("ship: K with the ROV far away = refused (not in the recovery position)"), [this]() { Tap(EKeys::K); }, [this](FString& D)
	{
		D = FString::Printf(TEXT("ROV %.1f m from the zone, LARS: %s"), Lars()->GetRovDistanceToRecoveryZone(), *Lars()->GetStateText());
		return Lars()->GetState() == ELarsState::AtDepth && !Lars()->IsRovInRecoveryZone();
	}, 1.5f);
	Add(TEXT("Tab to the ROV again"), [this]() { LastTab = -10.0; }, [this, Rov](FString& D) { return TabTo(Rov()); }, 12.0f, true, true);
	Add(TEXT("fly into the recovery ring under the A-frame (keys)"), [this]() { ResetWatch(); }, [this, Rov](FString& D)
	{
		FVector Centre;
		double Radius = 0.0, HalfHeight = 0.0;
		if (!Lars()->GetRecoveryZone(Centre, Radius, HalfHeight))
		{
			D = TEXT("no zone shown");
			return false;
		}
		WatchCable(TEXT("to the ring"));
		if (FMath::IsNearlyEqual(Clock - StepStart, 8.0, 0.02))
		{
			Shot(TEXT("k03_ring_ahead"));
		}
		Fly(Rov(), Centre, Ship()->GetActorRotation().Yaw, 150.0f);
		if (FMath::Fmod(Clock - StepStart, 4.0) < 0.02)
		{
			// What the marker and the flight are doing, to tell a drawing problem from a flying one.
			const UProceduralMeshComponent* Marker = Lars()->RecoveryMarker;
			const FVector Local = FRotator(0.0, Rov()->GetActorRotation().Yaw, 0.0).UnrotateVector(Centre - Rov()->GetActorLocation()) / 100.0;
			Log(FString::Printf(TEXT("[ring] marker visible %d at %s scale %s material %s | ROV to centre fwd %+.1f side %+.1f up %+.1f m, speed %.2f m/s, yaw %.0f (ship %.0f), keys %s"),
				Marker && Marker->IsVisible() ? 1 : 0, Marker ? *Marker->GetComponentLocation().ToCompactString() : TEXT("-"),
				Marker ? *Marker->GetComponentScale().ToCompactString() : TEXT("-"), Marker && Marker->GetMaterial(0) ? *Marker->GetMaterial(0)->GetName() : TEXT("none"),
				Local.X, Local.Y, Local.Z, Rov()->GetVelocity().Size() / 100.0, Rov()->GetActorRotation().Yaw, Ship()->GetActorRotation().Yaw,
				*FString::JoinBy(Held, TEXT(","), [](const FKey& K) { return K.ToString(); })));
		}
		D = FString::Printf(TEXT("%.1f m from the zone, inside %d, speed %.2f m/s, %.0f s"), Lars()->GetRovDistanceToRecoveryZone(), Lars()->IsRovInRecoveryZone() ? 1 : 0,
			Rov()->GetVelocity().Size() / 100.0, Clock - StepStart);
		// As a person does: steer for the middle, stop once the ring turns green. Speed relative to the ship: without DP it
		// drifts (~0.25 m/s here) and the ring, under its A-frame, drifts with it.
		return Lars()->IsRovInRecoveryZone() && (Rov()->GetVelocity() - Ship()->GetVelocity()).Size() < 25.0;
	}, 180.0f, true, true);
	Act(TEXT("picture: inside the ring"), [this]() { ReleaseAll(); Shot(TEXT("k04_in_ring")); }, 1.0f);
	Add(TEXT("ROV: L = the pilot calls for recovery"), [this]() { Tap(EKeys::L); ResetWatch(); Before = -1.0; Before2 = -1.0; LongestDocking = 0.0; Counter = 0; }, [this, Rov](FString& D)
	{
		if (Before < 0.0 && Lars()->GetState() == ELarsState::Recovering)
		{
			Before = FVector::Dist2D(Rov()->GetActorLocation(), Lars()->GetSheaveLocation()) / 100.0;
			Log(FString::Printf(TEXT("[cable] recovery started with the ROV %.1f m from under the A-frame"), Before));
		}
		// While the slack comes in the pilot keeps the ROV in the ring (the LARS takes its weight only there); once the winch
		// has it, hands off. The sideways speed that counts is the lift's, measured from that moment.
		if (Lars()->GetState() == ELarsState::Recovering && !Lars()->IsRecoveryLifting() && !Rov()->IsDocked() && !Rov()->IsDocking()
			&& Clock - StepStart > 1.0)
		{
			FVector Centre;
			double Radius = 0.0, HalfHeight = 0.0;
			if (Lars()->GetRecoveryZone(Centre, Radius, HalfHeight))
			{
				Fly(Rov(), Centre, Ship()->GetActorRotation().Yaw, 100.0f);
			}
		}
		else if (Lars()->IsRecoveryLifting() && Counter == 0)
		{
			Counter = 1;
			ReleaseAll();
			Watch.MaxRovAcrossShip = 0.0;
			Log(FString::Printf(TEXT("[cable] the winch took the weight with the ROV %.1f m from under the A-frame, %.0f s after the call"),
				FVector::Dist2D(Rov()->GetActorLocation(), Lars()->GetSheaveLocation()) / 100.0, Clock - StepStart));
		}
		if (Lars()->GetState() == ELarsState::Recovering)
		{
			WatchCable(TEXT("recovery"));	// the lift itself; afterwards the cable is a few cm inside the docking head
		}
		// How long the ROV eases into the latch: 2 s by design. Before stage 21 the LARS restarted the ease every frame and
		// the ROV hung "docking" 2-3 m off the latch for ~20 s of the lift.
		if (Rov()->IsDocking())
		{
			Before2 = Before2 < 0.0 ? Clock : Before2;
			LongestDocking = FMath::Max(LongestDocking, Clock - Before2);
		}
		else
		{
			Before2 = -1.0;
		}
		if (FMath::IsNearlyEqual(Clock - StepStart, 12.0, 0.02))
		{
			Shot(TEXT("k05_recovery"));
		}
		D = FString::Printf(TEXT("started %.1f m across, %s, %.0f s: %s"), Before, *Lars()->GetStateText(), Clock - StepStart, *WatchSummary());
		return Lars()->GetState() == ELarsState::Stowed && Rov()->IsDocked();
	}, 400.0f, true);
	Add(TEXT("the recovery lifted the ROV instead of dragging it (across < 0.6 m/s)"), nullptr, [this](FString& D)
	{
		D = WatchSummary();
		return Watch.MaxRovAcrossShip < 0.6;	// relative to the ship: a ship coasting at 2 kn carries the ring (and the ROV) along
	}, 0.1f);
	Add(TEXT("the ROV latched in one go (ease into the latch < 3 s)"), nullptr, [this](FString& D)
	{
		D = FString::Printf(TEXT("longest ease %.1f s"), LongestDocking);
		return LongestDocking > 0.5 && LongestDocking < 3.0;
	}, 0.1f);
}

// --- Weather: the dynamic weather switched on from the menu, watched for minutes --------------------------------------

void UMaritimePlaytestSubsystem::BuildWeather()
{
	auto Surface = [this]() -> AOceanSurface*
	{
		for (TActorIterator<AOceanSurface> It(GetWorld()); It; ++It)
		{
			return *It;
		}
		return nullptr;
	};
	auto Ocean = [this]() { return GetWorld()->GetSubsystem<UOceanSubsystem>(); };
	Add(TEXT("start: the player is at the helm of the ship"), nullptr, [this, Surface](FString& D)
	{
		return Pawn() && Pawn() == Ship() && Surface() != nullptr;
	}, 0.1f, false, true);
	Add(TEXT("O opens the menu"), [this]() { Tap(EKeys::O); }, [this](FString& D) { return MenuWidget().IsValid(); }, 0.8f, false, true);
	Add(TEXT("menu: click the weather button (steady -> changing)"), [this]() { Click(TEXT("let it change")); }, [this, Surface](FString& D)
	{
		D = Surface()->IsDynamicWeather() ? TEXT("changing") : TEXT("still steady");
		return Surface()->IsDynamicWeather() && !MenuWidget().IsValid();
	}, 1.5f, false, true);
	Act(TEXT("picture: weather at the start"), [this]() { Shot(TEXT("w01_start")); }, 1.0f);
	Add(TEXT("watch 8 min: the wind, the sea and the clouds change, and the sea never jumps"), [this, Ocean]()
	{
		WeatherWatch = FWeatherWatch();
		WeatherWatch.Point = FVector(Ship()->GetActorLocation().X + 6000.0, Ship()->GetActorLocation().Y, 0.0);	// open water ahead
		WeatherWatch.LastClock = Clock;
	}, [this, Surface, Ocean](FString& D)
	{
		UOceanSubsystem* O = Ocean();
		FWeatherWatch& W = WeatherWatch;
		const float Wind = O->GetMeanWindKn();
		const float Hs = O->GetSignificantWaveHeight();
		const float Cloud = Surface()->GetWeatherNow().Cloud;
		W.WindMin = FMath::Min(W.WindMin, Wind);
		W.WindMax = FMath::Max(W.WindMax, Wind);
		W.HsMin = FMath::Min(W.HsMin, Hs);
		W.HsMax = FMath::Max(W.HsMax, Hs);
		W.CloudMax = FMath::Max(W.CloudMax, Cloud);
		// The drift current, the swell and the gusts follow the fronts too; the current is never far from ~3 % of the wind
		// it has been blowing (it lags, so the ratio is checked loosely: 0.3..2 x).
		const FWeatherSample& Now = Surface()->GetWeatherNow();
		W.DriftMin = FMath::Min(W.DriftMin, Now.DriftKn);
		W.DriftMax = FMath::Max(W.DriftMax, Now.DriftKn);
		W.SwellMax = FMath::Max(W.SwellMax, Now.SwellHs);
		W.GustMax = FMath::Max(W.GustMax, Now.Gustiness);
		const float Ratio = Wind > 3.0f ? Now.DriftKn / (0.03f * Wind) : 1.0f;
		W.DriftRatioWorst = FMath::Max(W.DriftRatioWorst, FMath::Max(Ratio, 1.0f / FMath::Max(Ratio, 0.01f)));
		// The surface at a fixed point: how fast it moves up and down. Waves of a few metres move it ~1 m/s; a set of
		// waves swapped without a blend would jump it by decimetres in one frame (tens of m/s).
		const double Dt = Clock - W.LastClock;
		const double Z = O->GetWaterHeight(W.Point);
		if (W.bHaveZ && Dt > 1.0e-3 && Dt < 0.1)
		{
			W.MaxSurfaceSpeed = FMath::Max(W.MaxSurfaceSpeed, FMath::Abs(Z - W.LastZ) / Dt / 100.0);
		}
		W.LastZ = Z;
		W.bHaveZ = true;
		W.LastClock = Clock;
		if (Clock >= W.NextLog)
		{
			W.NextLog = Clock + 30.0;
			FString Why;
			const int32 Window = Lars() ? Lars()->GetWeatherWindowMinutes(&Why) : -3;
			Log(FString::Printf(TEXT("[weather] t %3.0f s  wind %4.1f kn from %03.0f  Hs %.2f m  swell %.2f m from %03.0f  gusts %.2f  drift %.2f kn to %03.0f  cloud %.2f  LARS %s  forecast window %d min %s  surface speed max %.2f m/s"),
				Clock - StepStart, Wind, O->GetSeaState().WindFromDeg, Hs, Now.SwellHs, Now.SwellFromDeg, Now.Gustiness, Now.DriftKn, Now.DriftToDeg, Cloud,
				Lars() && Lars()->IsGo() ? TEXT("GO") : TEXT("NO-GO"), Window, *Why, W.MaxSurfaceSpeed));
		}
		if (Cloud > W.ShotCloud + 0.25f)
		{
			W.ShotCloud = Cloud;
			Shot(FString::Printf(TEXT("w02_cloud_%02.0f"), Cloud * 10.0f));
		}
		D = FString::Printf(TEXT("wind %.1f..%.1f kn, Hs %.2f..%.2f m, cloud max %.2f, surface speed max %.2f m/s, drift %.2f..%.2f kn (worst %.1fx off 3 %% of the wind), swell max %.2f m, gusts max %.2f"),
			W.WindMin, W.WindMax, W.HsMin, W.HsMax, W.CloudMax, W.MaxSurfaceSpeed, W.DriftMin, W.DriftMax, W.DriftRatioWorst, W.SwellMax, W.GustMax);
		return Clock - StepStart >= 480.0 && W.WindMax - W.WindMin > 3.0f && W.HsMax - W.HsMin > 0.15f && W.MaxSurfaceSpeed < 4.0
			&& W.DriftMax - W.DriftMin > 0.05f && W.DriftRatioWorst < 2.0f && W.GustMax > 0.12f;
	}, 490.0f, true);
	Add(TEXT("console: Weather steady = it stops changing and the sea stays as it was"), [this, Ocean]()
	{
		Before = Ocean()->GetSignificantWaveHeight();
		PC()->ConsoleCommand(TEXT("Weather steady"));
	}, [this, Surface, Ocean](FString& D)
	{
		const float Hs = Ocean()->GetSignificantWaveHeight();
		D = FString::Printf(TEXT("Hs %.2f -> %.2f m, changing %d"), Before, Hs, Surface()->IsDynamicWeather() ? 1 : 0);
		return !Surface()->IsDynamicWeather() && FMath::Abs(Hs - Before) < 0.15;
	}, 3.0f);
	Act(TEXT("picture: after"), [this]() { Shot(TEXT("w03_steady")); }, 1.0f);

	// A blow on the shelf stirs the bottom: very rough sea, then the water near the seabed grows murky (slowly).
	// (The blow on the shelf is checked at the end, at the bottom of the valve scenario: here the water is too deep for
	// the waves to reach the sand, which is right - the first run measured 0.009 m/s at the bottom.)

	// Beam wind on a calm sea: the ship takes a small list (the side force high up, the water's grip low down).
	// 0.3-3 deg: 30 kn on the beam of a 544 t ship with a metre or two of GM, less a little as it drifts off with the wind
	// (the first run: 0.68 deg).
	Add(TEXT("console: Sea calm + 30 kn on the beam -> the ship lists 0.3-3 deg (mean over 20 s)"), [this]()
	{
		PC()->ConsoleCommand(TEXT("Sea calm"));
		const float Beam = FMath::Fmod(Ship()->GetActorRotation().Yaw + 90.0f + 360.0f, 360.0f);
		PC()->ConsoleCommand(FString::Printf(TEXT("Wind 30 %.0f"), Beam));
		WeatherWatch.RollSum = 0.0;
		WeatherWatch.RollSamples = 0;
	}, [this](FString& D)
	{
		if (Clock - StepStart > 15.0)
		{
			WeatherWatch.RollSum += Ship()->GetActorRotation().Roll;
			++WeatherWatch.RollSamples;
		}
		const double Mean = WeatherWatch.RollSamples > 0 ? WeatherWatch.RollSum / WeatherWatch.RollSamples : 0.0;
		D = FString::Printf(TEXT("mean roll %.2f deg over %d frames"), Mean, WeatherWatch.RollSamples);
		return Clock - StepStart > 35.0 && FMath::Abs(Mean) > 0.3 && FMath::Abs(Mean) < 3.0;
	}, 40.0f, true);

	// The real weather of a place (needs the internet: without it the step says so).
	Add(TEXT("console: RealWeather 1 (Rio de Janeiro) -> the sea, wind and current from Open-Meteo"), [this]()
	{
		PC()->ConsoleCommand(TEXT("RealWeather 1"));
	}, [this, Surface, Ocean](FString& D)
	{
		const FRealWeatherInfo& R = Surface()->GetRealWeather();
		D = Surface()->GetRealWeatherStatus();
		if (!R.bActive)
		{
			return false;
		}
		const bool bWindOk = !FMath::IsFinite(R.WindKn) || FMath::Abs(Ocean()->GetSeaState().WindSpeedKn - R.WindKn) < 1.0f;
		D = FString::Printf(TEXT("%s | mode: %s | LARS outlook every %d min"), *R.Describe(), *Surface()->GetWeatherModeText(), Ocean()->OutlookStepMinutes);
		return bWindOk && Ocean()->OutlookStepMinutes == 10 && Ocean()->WeatherOutlook.Num() == 30;
	}, 25.0f, true);
	Act(TEXT("picture: the real weather"), [this]() { Shot(TEXT("w04_real")); }, 1.0f);

	// The weather panel: open it from the menu, step the wind up with its "+" (the custom editor).
	Add(TEXT("O, then 'Real weather, custom...' opens the weather panel"), [this]() { Tap(EKeys::O); Counter = 0; }, [this](FString& D)
	{
		if (Counter == 0 && MenuWidget().IsValid() && Clock - StepStart > 0.6)
		{
			Counter = 1;
			Click(TEXT("Real weather, custom"));
		}
		const AMaritimePlayerController* P = PC();
		return P && P->WeatherPanel.IsValid();
	}, 4.0f, true);
	Act(TEXT("picture: the weather panel"), [this]() { Shot(TEXT("w05_panel")); }, 1.0f);
	Add(TEXT("panel: '+' on the wind = 2 kn more, and the weather is custom (steady)"), [this, Ocean]()
	{
		Before = Ocean()->GetSeaState().WindSpeedKn;
		Click(TEXT("=+"));
	}, [this, Surface, Ocean](FString& D)
	{
		const float Wind = Ocean()->GetSeaState().WindSpeedKn;
		D = FString::Printf(TEXT("wind %.1f -> %.1f kn, %s"), Before, Wind, *Surface()->GetWeatherModeText());
		return FMath::IsNearlyEqual(Wind, float(Before) + 2.0f, 0.3f) && !Surface()->IsRealWeather() && !Surface()->IsDynamicWeather();
	}, 2.0f, true);
	Add(TEXT("panel: Close"), [this]() { Click(TEXT("=Close")); }, [this](FString& D)
	{
		const AMaritimePlayerController* P = PC();
		return P && !P->WeatherPanel.IsValid();
	}, 2.0f, true);

	// A blow on the shelf: at the valve's work site (40 m of water) a very rough sea moves the water at the bottom
	// (linear wave theory: ~0.5 m/s) and the water near the sand turns murky over a couple of minutes.
	Add(TEXT("console: Scenario valve, then Sea veryrough -> at 40 m the waves reach the sand (orbit > 0.2 m/s) and the bottom water clouds up"), [this]()
	{
		PC()->ConsoleCommand(TEXT("Scenario valve"));
		Counter = 0;
	}, [this, Surface](FString& D)
	{
		if (Counter == 0 && Clock - StepStart > 3.0)
		{
			Counter = 1;
			PC()->ConsoleCommand(TEXT("Sea veryrough"));
			Before = Clock;
		}
		D = FString::Printf(TEXT("bottom orbit %.2f m/s, extra murk at the camera %.2f /m"), Surface()->GetBottomOrbitalSpeed(), Surface()->GetStormScattering());
		return Counter == 1 && Clock - Before > 25.0 && Surface()->GetBottomOrbitalSpeed() > 0.2f && Surface()->GetStormScattering() > 0.2f;
	}, 40.0f, true);
	Act(TEXT("picture: the bottom water after the blow"), [this]() { Shot(TEXT("w06_storm_murk")); }, 1.0f);
}

// --- Effects: the air a launched ROV lets out, the silt its thrusters stir up, the umbilical's drag, what it all costs --

void UMaritimePlaytestSubsystem::BuildFx()
{
	auto Rov = [this]() { return ShipRov(); };
	// Average frame time, leaving out the pictures (each one holds a frame for ~0.4 s).
	auto CountFrame = [this]()
	{
		const double Dt = FApp::GetDeltaTime();
		if (Dt > 0.0 && Dt < 0.1)
		{
			FxFrameSum += Dt;
			++FxFrames;
		}
	};
	auto ViewStep = [this, Rov](const TCHAR* Label, ARovPawn::ERovView Want)
	{
		Add(Label, nullptr, [this, Rov, Want](FString& D)
		{
			if (Rov()->View == Want)
			{
				return true;
			}
			if (Clock - LastTab > 0.6)
			{
				Tap(EKeys::V);
				LastTab = Clock;
			}
			return false;
		}, 5.0f, true);
	};

	Add(TEXT("start: the player is at the helm of the ship"), nullptr, [this](FString& D)
	{
		return Pawn() && Pawn() == Ship() && Lars() && ShipRov();
	}, 0.1f, false, true);
	Add(TEXT("ship: L = launch, wait for the ROV in the water (counting the bubbles on the way down)"), [this]() { Tap(EKeys::L); FxPeak = 0; bFxShot = false; }, [this, Rov](FString& D)
	{
		const int32 N = Rov()->GetBubbleCount();
		FxPeak = FMath::Max(FxPeak, N);
		if (!bFxShot && N > 120)
		{
			bFxShot = true;
			Shot(TEXT("x01_splash"));
		}
		D = FString::Printf(TEXT("%s, bubbles %d (most %d)"), *Lars()->GetStateText(), N, FxPeak);
		return Lars()->GetState() == ELarsState::AtDepth;
	}, 300.0f, true, true);
	Add(TEXT("going under, the frame let out its trapped air (a burst of >= 80 bubbles)"), nullptr, [this](FString& D)
	{
		D = FString::Printf(TEXT("most %d at once"), FxPeak);
		return FxPeak >= 80;	// the peak depends on how the waves dip the ROV in (each dip lets out only the air that got back in): 99-127 seen
	}, 0.1f);
	Add(TEXT("Tab to the ROV"), [this]() { LastTab = -10.0; }, [this, Rov](FString& D) { return TabTo(Rov()); }, 12.0f, true, true);
	ViewStep(TEXT("V to the chase camera"), ARovPawn::ERovView::Chase);
	Add(TEXT("air still trickling out of the top"), nullptr, [this, Rov](FString& D)
	{
		D = FString::Printf(TEXT("bubbles %d"), Rov()->GetBubbleCount());
		return Rov()->GetBubbleCount() > 20;
	}, 0.5f);
	Act(TEXT("picture: the air trickling out"), [this]() { Shot(TEXT("x02_air_trickle")); }, 1.0f);

	Add(TEXT("console: Scenario valve (the ROV 2.6 m over the seabed, 40 m down)"), [this]() { PC()->ConsoleCommand(TEXT("Scenario valve")); }, [this, Rov](FString& D)
	{
		const float A = Rov()->GetAltitudeM();
		D = FString::Printf(TEXT("player in %s, altitude %.1f m"), Pawn() ? *Pawn()->GetName() : TEXT("nothing"), A);
		return Pawn() == Rov() && !Rov()->IsDocked() && A > 0.0f && A < 4.0f;
	}, 10.0f, true, true);

	// The lamps: one at each of the model's six lamp heads, all lit, aimed forward or down (never back or up).
	Add(TEXT("lamps: six heads lit (the scenario switches them on), all aimed forward/down"), nullptr, [this, Rov](FString& D)
	{
		const ARovPawn* R = Rov();
		int32 Lit = 0, Aimed = 0;
		for (const TPair<USpotLightComponent*, float>& L : R->FittedLamps())
		{
			Lit += L.Key->IsVisible() ? 1 : 0;
			const FVector Dir = R->GetActorTransform().InverseTransformVectorNoScale(L.Key->GetForwardVector());
			Aimed += (Dir.X > 0.3 && Dir.Z < 0.2) ? 1 : 0;
		}
		D = FString::Printf(TEXT("%d lamps fitted, %d lit, %d aimed forward/down"), R->FittedLamps().Num(), Lit, Aimed);
		return R->FittedLamps().Num() == 6 && Lit == 6 && Aimed == 6;
	}, 2.0f, true);

	// The pilot camera on its pan-and-tilt: it turns, stops at its end stops, and the housing turns with it.
	Add(TEXT("camera: pan right to the stop (120), tilt down to the stop (-70): the view and the housing follow"), [this, Rov]()
	{
		ARovPawn* R = Rov();
		R->CameraPan = 500.0f;		// way past the stop: ApplyCameraPose clamps
		R->CameraTilt = -500.0f;
		R->ApplyCameraPose();
	}, [this, Rov](FString& D)
	{
		ARovPawn* R = Rov();
		const FVector View = R->GetActorTransform().InverseTransformVectorNoScale(R->PilotCamera->GetForwardVector());
		const float Yaw = FMath::RadiansToDegrees(FMath::Atan2(View.Y, View.X));
		const float Pitch = FMath::RadiansToDegrees(FMath::Asin(FMath::Clamp(View.Z, -1.0, 1.0)));
		const bool bPanTilt = R->HasPanTilt();
		D = FString::Printf(TEXT("pan %.0f tilt %.0f (asked 500/-500): view yaw %.0f pitch %.0f in the ROV's axes, pan-and-tilt model %s"),
			R->CameraPan, R->CameraTilt, Yaw, Pitch, bPanTilt ? TEXT("yes") : TEXT("no (meshes not imported)"));
		// The view, seen from the ROV: 120 to starboard; tilting the housing down 70 turns the line of sight down too.
		return FMath::IsNearlyEqual(R->CameraPan, ARovPawn::PanLimitDeg) && FMath::IsNearlyEqual(R->CameraTilt, ARovPawn::TiltDownDeg)
			&& FMath::Abs(Yaw - 120.0f) < 8.0f && Pitch < -40.0f;
	}, 1.0f);
	Act(TEXT("picture: the camera turned to its stops"), [this]() { Shot(TEXT("x07_pan_tilt")); }, 1.0f);
	// The ROV seen from ahead and to starboard: the six lamps lit and the camera housing turned to its stops.
	Act(TEXT("a camera ahead and to starboard of the ROV, looking back at it"), [this, Rov]()
	{
		ARovPawn* R = Rov();
		const FVector At = R->GetActorLocation();
		const FVector Eye = At + R->GetActorForwardVector() * 330.0 + R->GetActorRightVector() * 300.0 + FVector(0.0, 0.0, -30.0);
		if (ACameraActor* Look = GetWorld()->SpawnActor<ACameraActor>(Eye, (At + FVector(0.0, 0.0, -40.0) - Eye).Rotation()))
		{
			FxLookCamera = Look;
			PC()->SetViewTarget(Look);
		}
	}, 1.5f);
	Act(TEXT("picture: the ROV from ahead"), [this]() { Shot(TEXT("x08_rov_lamps")); }, 1.0f);
	Act(TEXT("back to the ROV's view"), [this, Rov]()
	{
		PC()->SetViewTarget(Rov());
		if (FxLookCamera.IsValid())
		{
			FxLookCamera->Destroy();
		}
	}, 0.5f);
	Act(TEXT("camera back to centre (Home)"), [this, Rov]() { Rov()->CameraPan = 0.0f; Rov()->CameraTilt = -10.0f; Rov()->ApplyCameraPose(); }, 0.5f);
	ViewStep(TEXT("V to the pilot camera"), ARovPawn::ERovView::Pilot);
	Add(TEXT("hover 4 s: no silt (no jet reaches the bottom)"), [this]() { FxFrameSum = 0.0; FxFrames = 0; }, [this, Rov, CountFrame](FString& D)
	{
		CountFrame();
		FxBaseFrameMs = FxFrames > 0 ? FxFrameSum / FxFrames * 1000.0 : 0.0;
		D = FString::Printf(TEXT("silt %d, altitude %.1f m, frame %.2f ms"), Rov()->GetSiltCount(), Rov()->GetAltitudeM(), FxBaseFrameMs);
		return Clock - StepStart >= 4.0 && Rov()->GetSiltCount() < 30;
	}, 4.5f, true);
	Add(TEXT("C held 3 s: down onto the bottom (the vertical jets go UP: still no silt)"), [this]() { KeyDown(EKeys::C); }, [this, Rov](FString& D)
	{
		D = FString::Printf(TEXT("altitude %.1f m, silt %d"), Rov()->GetAltitudeM(), Rov()->GetSiltCount());
		return Clock - StepStart >= 3.0 && Rov()->GetSiltCount() < 30;
	}, 3.5f, true);
	Act(TEXT("let go of C (on the bottom)"), [this]() { KeyUp(EKeys::C); }, 0.2f);
	auto Surface = [this]() -> AOceanSurface*
	{
		for (TActorIterator<AOceanSurface> It(GetWorld()); It; ++It)
		{
			return *It;
		}
		return nullptr;
	};
	Add(TEXT("Space held 4 s: lift off on the verticals (their jets hit the bottom)"), [this]()
	{
		KeyDown(EKeys::SpaceBar);
		FxPeak = 0;
		FxFrameSum = 0.0;
		FxFrames = 0;
		bFxShot = false;
		Before2 = 0.0;
	}, [this, Rov, CountFrame, Surface](FString& D)
	{
		CountFrame();
		const int32 N = Rov()->GetSiltCount();
		FxPeak = FMath::Max(FxPeak, N);
		Before2 = FMath::Max(Before2, double(Surface() ? Surface()->GetSiltScattering() : 0.0f));
		if (!bFxShot && Clock - StepStart >= 2.5)
		{
			bFxShot = true;
			Shot(TEXT("x03_silt_pilot"));
		}
		D = FString::Printf(TEXT("altitude %.1f m, silt %d (most %d)"), Rov()->GetAltitudeM(), N, FxPeak);
		return Clock - StepStart >= 4.0;
	}, 4.5f, true);
	Add(TEXT("the lift-off raised a silt cloud (> 150 specks)"), [this, Rov]() { KeyUp(EKeys::SpaceBar); Rov()->EngageDepthHold(); }, [this](FString& D)
	{
		D = FString::Printf(TEXT("most %d at once"), FxPeak);
		return FxPeak > 150;
	}, 0.3f);
	Add(TEXT("the camera in the cloud silted out (the water around it > 0.3 /m murkier)"), nullptr, [this](FString& D)
	{
		D = FString::Printf(TEXT("extra scattering at most %.2f /m"), Before2);
		return Before2 > 0.3;
	}, 0.1f);
	ViewStep(TEXT("V to the chase camera (the cloud from outside)"), ARovPawn::ERovView::Chase);
	Act(TEXT("picture: the silt cloud from the chase camera"), [this]() { Shot(TEXT("x04_silt_chase")); }, 1.0f);
	Add(TEXT("50 s: the cloud drifts and settles (under a quarter left), the water clears; the cloud costs < 2 ms a frame"), [this]()
	{
		Before = FxFrames > 0 ? FxFrameSum / FxFrames * 1000.0 : 0.0;
	}, [this, Rov, Surface](FString& D)
	{
		const int32 N = Rov()->GetSiltCount();
		const float Murk = Surface() ? Surface()->GetSiltScattering() : 0.0f;
		D = FString::Printf(TEXT("silt %d of %d at most, extra murk %.2f /m; frame %.2f ms hovering, %.2f ms in the cloud"), N, FxPeak, Murk, FxBaseFrameMs, Before);
		return Clock - StepStart >= 50.0 && N < FxPeak / 4 && Murk < 0.15f && Before < FxBaseFrameMs + 2.0;
	}, 55.0f, true);

	Add(TEXT("console: Current strong; the umbilical feels it (50 N - 3 kN, from the simulated cable's shape)"), [this]() { PC()->ConsoleCommand(TEXT("Current strong")); }, [this, Rov](FString& D)
	{
		const float N = Rov()->GetTetherDragN();
		D = FString::Printf(TEXT("umbilical drag %.0f N at the ROV"), N);
		return Clock - StepStart >= 10.0 && N > 50.0f && N < 3000.0f;
	}, 15.0f, true);
	Act(TEXT("console: Current none"), [this]() { PC()->ConsoleCommand(TEXT("Current none")); }, 1.0f);

	auto Rocks = [this]() -> USeabedRocksComponent*
	{
		for (TActorIterator<ASeabed> It(GetWorld()); It; ++It)
		{
			return It->GetRocks();
		}
		return nullptr;
	};
	Add(TEXT("rocks on the seabed around the ROV (> 20 within 30 m), none within 7 m of the manifold"), nullptr, [this, Rov, Rocks](FString& D)
	{
		const USeabedRocksComponent* R = Rocks();
		const AScenarioDirector* Director = AScenarioDirector::Find(GetWorld());
		const AValveManifold* M = Director ? Director->GetManifold() : nullptr;
		if (!R || !M)
		{
			D = TEXT("no rocks component or no manifold");
			return false;
		}
		const int32 Around = R->CountRocksNear(FVector2D(Rov()->GetActorLocation()), 3000.0);
		const int32 AtSite = R->CountRocksNear(FVector2D(M->GetActorLocation()), 700.0);
		D = FString::Printf(TEXT("%d rocks made, %d within 30 m of the ROV, %d within 7 m of the manifold"), R->GetRockCount(), Around, AtSite);
		return Around > 20 && AtSite == 0;
	}, 3.0f, true);
	Add(TEXT("12 m toward the ship, over open seabed: the rocks under the lamps"), [this, Rov]()
	{
		ARovPawn* R = Rov();
		const FVector2D Here(R->GetActorLocation());
		const FVector2D Toward = (FVector2D(Lars()->GetSheaveLocation()) - Here).GetSafeNormal();
		const FVector2D There = Here + Toward * 1200.0;
		double FloorZ = R->GetActorLocation().Z - 300.0;
		for (TActorIterator<ASeabed> It(GetWorld()); It; ++It)
		{
			FloorZ = It->GetActorLocation().Z - It->GetDepthAt(There) * 100.0;
		}
		R->PlaceAt(FVector(There, FloorZ + 250.0), R->GetActorRotation().Yaw);
		R->EngageDepthHold();
		// The picture through the pilot camera tilted down at the seabed (from the chase camera, 7 m up, the bottom is lost
		// in the haze).
		R->SetView(ARovPawn::ERovView::Pilot);
		R->CameraPan = 0.0f;
		R->CameraTilt = -35.0f;
		R->ApplyCameraPose();
		bFxShot = false;
	}, [this, Rov, Rocks](FString& D)
	{
		const USeabedRocksComponent* R = Rocks();
		const int32 Near = R ? R->CountRocksNear(FVector2D(Rov()->GetActorLocation()), 800.0) : 0;
		D = FString::Printf(TEXT("%d rocks within 8 m, altitude %.1f m"), Near, Rov()->GetAltitudeM());
		if (Clock - StepStart >= 2.0 && !bFxShot)
		{
			bFxShot = true;
			Shot(TEXT("x06_rocks"));
		}
		return Clock - StepStart >= 2.5 && Near > 0;
	}, 3.0f, true);

	Add(TEXT("near the surface, W held 3 s: the thrusters suck air down (bubbles in their wash)"), [this, Rov]()
	{
		ARovPawn* R = Rov();
		const double Sea = GetWorld()->GetSubsystem<UOceanSubsystem>()->GetSeaLevel();
		R->PlaceAt(FVector(R->GetActorLocation().X, R->GetActorLocation().Y, Sea - 100.0), R->GetActorRotation().Yaw);
		R->EngageDepthHold();	// hold it up here, as a pilot waiting at the surface would
		R->CameraTilt = -10.0f;
		R->ApplyCameraPose();
		R->SetView(ARovPawn::ERovView::Chase);	// the wash seen from behind
		Before = R->GetBubbleCount();
		FxPeak = 0;
		bFxShot = false;
		KeyDown(EKeys::W);
	}, [this, Rov](FString& D)
	{
		const int32 N = Rov()->GetBubbleCount() - int32(Before);
		FxPeak = FMath::Max(FxPeak, N);
		if (!bFxShot && Clock - StepStart >= 2.0)
		{
			bFxShot = true;
			Shot(TEXT("x05_ventilation"));
		}
		D = FString::Printf(TEXT("depth %.1f m, new bubbles %d"), Rov()->GetDepthM(), FxPeak);
		return Clock - StepStart >= 3.0 && FxPeak >= 40;
	}, 4.0f, true);
	Act(TEXT("let go of W"), [this]() { KeyUp(EKeys::W); }, 0.5f);
}

// --- Monkey: random input for minutes, and a watchdog on the physics, the cables and the LARS ----------------------------

void UMaritimePlaytestSubsystem::Remember(const FString& Input)
{
	RecentInputs.Add(FString::Printf(TEXT("%.1f %s"), Clock, *Input));
	if (RecentInputs.Num() > 8)
	{
		RecentInputs.RemoveAt(0);
	}
}

void UMaritimePlaytestSubsystem::OnShipHit(UPrimitiveComponent* HitComponent, AActor* OtherActor, UPrimitiveComponent* OtherComponent, FVector NormalImpulse, const FHitResult& Hit)
{
	// 1000 kg m/s and up (a 400 kg crate stopped from 2.5 m/s); once a second per pair.
	const double Impulse = NormalImpulse.Size() / 100.0;
	const FString Key = FString::Printf(TEXT("%s|%s"), HitComponent ? *HitComponent->GetOwner()->GetName() : TEXT("?"), OtherActor ? *OtherActor->GetName() : TEXT("?"));
	double& Last = HitLastLog.FindOrAdd(Key, -100.0);
	if (Impulse < 1000.0 || Clock - Last < 1.0 || LoggedFlags >= 80)
	{
		return;
	}
	Last = Clock;
	++LoggedFlags;
	const AActor* Ship = HitComponent ? HitComponent->GetOwner() : nullptr;
	Log(FString::Printf(TEXT("[watchdog] ship hit: %s hit %s (%s, component %s) impulse %.0f kg m/s at %s in the ship's frame, normal %s"),
		Ship ? *Ship->GetName() : TEXT("?"), OtherActor ? *OtherActor->GetName() : TEXT("the world"), OtherActor ? *OtherActor->GetClass()->GetName() : TEXT("-"),
		OtherComponent ? *OtherComponent->GetName() : TEXT("-"), Impulse,
		Ship ? *Ship->GetActorTransform().InverseTransformPosition(Hit.ImpactPoint).ToCompactString() : TEXT("?"), *Hit.ImpactNormal.ToCompactString()));
}

void UMaritimePlaytestSubsystem::Flag(const FString& Kind, const FString& Detail)
{
	++FlagCounts.FindOrAdd(Kind);
	double& Last = FlagLastLog.FindOrAdd(Kind, -100.0);
	if (Clock - Last < 5.0 || LoggedFlags >= 80)
	{
		return;	// one line per kind every 5 s is enough to find it again
	}
	Last = Clock;
	++LoggedFlags;
	const APawn* P = Pawn();
	Log(FString::Printf(TEXT("[watchdog] %s: %s   (driving %s; last inputs: %s)"), *Kind, *Detail, P ? *P->GetName() : TEXT("nothing"),
		*FString::Join(RecentInputs, TEXT(" | "))));
	if (FlagShots < 10 && Clock - LastShot > 2.0)
	{
		++FlagShots;
		const FString Name = Kind.Replace(TEXT(" "), TEXT("_"));
		Shot(FString::Printf(TEXT("monkey%02d_%s"), FlagShots, *Name.Left(30)));
	}
}

void UMaritimePlaytestSubsystem::Watchdog(float DeltaTime)
{
	// A frame that took long, away from the robot's own pictures (each one stalls a frame on purpose).
	if (Clock - LastShot > 1.0)
	{
		if (DeltaTime > 0.3f)
		{
			Flag(TEXT("hitch"), FString::Printf(TEXT("a frame took %.2f s"), DeltaTime));
		}
		WorstFrame = FMath::Max(WorstFrame, double(DeltaTime));
	}
	const UOceanSubsystem* Ocean = GetWorld()->GetSubsystem<UOceanSubsystem>();
	const double SeaLevel = Ocean ? Ocean->GetSeaLevel() : 0.0;
	const ASeabed* Seabed = nullptr;
	for (TActorIterator<ASeabed> It(GetWorld()); It; ++It)
	{
		Seabed = *It;
		break;
	}

	// Teleports (scenario starts, resets) move things on purpose: a jump of 20 m in one frame starts a grace period.
	bool bJumped = false;
	auto Moved = [this, &bJumped](AActor* A)
	{
		FVector& Prev = LastPositions.FindOrAdd(A, A->GetActorLocation());
		if (FVector::Dist(Prev, A->GetActorLocation()) > 2000.0)
		{
			bJumped = true;
		}
		Prev = A->GetActorLocation();
	};
	for (TActorIterator<ARovPawn> It(GetWorld()); It; ++It)
	{
		Moved(*It);
	}
	for (TActorIterator<AVesselPawn> It(GetWorld()); It; ++It)
	{
		Moved(*It);
	}
	if (bJumped)
	{
		GraceUntil = Clock + 3.0;
	}
	if (Clock < GraceUntil)
	{
		return;
	}

	for (TActorIterator<ARovPawn> It(GetWorld()); It; ++It)
	{
		ARovPawn* R = *It;
		const FVector P = R->GetActorLocation();
		const FString Name = R->GetName();
		if (P.ContainsNaN() || R->GetActorRotation().ContainsNaN())
		{
			Flag(TEXT("NaN"), Name + TEXT(" has a NaN position or rotation"));
			continue;
		}
		if (R->bDocked)
		{
			if (R->DockTarget.IsValid() && FVector::Dist(P, R->DockTarget->GetComponentLocation()) > 50.0)
			{
				Flag(TEXT("docked ROV off its dock"), FString::Printf(TEXT("%s %.0f cm from the dock point"), *Name, FVector::Dist(P, R->DockTarget->GetComponentLocation())));
			}
			continue;
		}
		if (R->bDocking)
		{
			continue;
		}
		const float Altitude = R->GetAltitudeM();
		if (Altitude > -100.0f && Altitude < -0.3f)
		{
			Flag(TEXT("ROV through the seabed"), FString::Printf(TEXT("%s altitude %.2f m at depth %.1f m"), *Name, Altitude, R->GetDepthM()));
		}
		const double Speed = R->GetVelocity().Size() / 100.0;
		if (Speed > (R->bArcade ? 9.0 : 4.5))
		{
			Flag(TEXT("ROV too fast"), FString::Printf(TEXT("%s %.1f m/s (arcade %d)"), *Name, Speed, R->bArcade ? 1 : 0));
		}
		if (R->RovBody && R->RovBody->IsSimulatingPhysics() && R->RovBody->GetPhysicsAngularVelocityInRadians().Size() > 2.5)
		{
			Flag(TEXT("ROV spinning"), FString::Printf(TEXT("%s %.1f rad/s"), *Name, R->RovBody->GetPhysicsAngularVelocityInRadians().Size()));
		}
		if (FMath::Abs(R->GetActorRotation().Pitch) > 45.0f || FMath::Abs(R->GetActorRotation().Roll) > 45.0f)
		{
			Flag(TEXT("ROV upside down"), FString::Printf(TEXT("%s pitch %.0f roll %.0f"), *Name, R->GetActorRotation().Pitch, R->GetActorRotation().Roll));
		}
		if (R->TetherAnchor.IsValid())
		{
			const double Out = FVector::Dist(P, R->TetherAnchor->GetComponentLocation());
			if (Out > R->TetherMaxLength + 300.0)
			{
				Flag(TEXT("ROV beyond its cable"), FString::Printf(TEXT("%s %.1f m from the anchor, cable %.1f m"), *Name, Out / 100.0, R->TetherMaxLength / 100.0));
			}
		}
		for (TActorIterator<AVesselPawn> V(GetWorld()); V; ++V)
		{
			if (const UBoxComponent* Hull = V->HullBody)
			{
				const FVector Local = Hull->GetComponentTransform().InverseTransformPosition(P);
				const FVector Extent = Hull->GetUnscaledBoxExtent() * 0.85;
				if (FMath::Abs(Local.X) < Extent.X && FMath::Abs(Local.Y) < Extent.Y && FMath::Abs(Local.Z) < Extent.Z)
				{
					Flag(TEXT("ROV inside a hull"), FString::Printf(TEXT("%s inside %s (local %.0f %.0f %.0f cm)"), *Name, *V->GetName(), Local.X, Local.Y, Local.Z));
				}
			}
		}
	}

	for (TActorIterator<AVesselPawn> It(GetWorld()); It; ++It)
	{
		AVesselPawn* V = *It;
		const FRotator Rot = V->GetActorRotation();
		if (V->GetActorLocation().ContainsNaN() || Rot.ContainsNaN())
		{
			Flag(TEXT("NaN"), V->GetName() + TEXT(" has a NaN position or rotation"));
			continue;
		}
		// Every hard knock on a hull is logged with what it hit (stage 21: the ship at 6 kn pitched 22 deg bow-down in half a
		// second and capsized, with no clue to what it had met).
		if (V->HullBody && !V->HullBody->OnComponentHit.IsAlreadyBound(this, &UMaritimePlaytestSubsystem::OnShipHit))
		{
			V->HullBody->SetNotifyRigidBodyCollision(true);
			V->HullBody->OnComponentHit.AddDynamic(this, &UMaritimePlaytestSubsystem::OnShipHit);
		}
		if (FMath::Abs(Rot.Roll) > 35.0f || FMath::Abs(Rot.Pitch) > 20.0f)
		{
			if (!FlagCounts.Contains(TEXT("ship heeling")))
			{
				// The first time: what is near it.
				for (TActorIterator<AActor> Near(GetWorld()); Near; ++Near)
				{
					const double Dist = FVector::Dist(Near->GetActorLocation(), V->GetActorLocation());
					const UPrimitiveComponent* Body = Cast<UPrimitiveComponent>(Near->GetRootComponent());
					if (*Near != V && Dist < 6000.0 && Body && Body->IsCollisionEnabled())
					{
						Log(FString::Printf(TEXT("[watchdog]   near %s: %s (%s) %.1f m, at %s in the ship's frame, %.1f m/s, physics %d"), *V->GetName(), *Near->GetName(),
							*Near->GetClass()->GetName(), Dist / 100.0, *V->GetActorTransform().InverseTransformPosition(Near->GetActorLocation()).ToCompactString(),
							Near->GetVelocity().Size() / 100.0, Body->IsSimulatingPhysics() ? 1 : 0));
					}
				}
			}
			Flag(TEXT("ship heeling"), FString::Printf(TEXT("%s roll %.1f pitch %.1f"), *V->GetName(), Rot.Roll, Rot.Pitch));
		}
		if (V->HullBody && FMath::Abs(V->HullBody->GetComponentLocation().Z - SeaLevel) > 600.0)
		{
			Flag(TEXT("ship sinking or flying"), FString::Printf(TEXT("%s hull centre %.1f m from sea level"), *V->GetName(), (V->HullBody->GetComponentLocation().Z - SeaLevel) / 100.0));
		}
		if (Seabed && FVector::Dist2D(V->GetActorLocation(), Seabed->GetActorLocation()) > Seabed->SizeMeters * 50.0 - 200.0)
		{
			Flag(TEXT("ship at the edge of the world"), FString::Printf(TEXT("%s %.0f m from the map centre"), *V->GetName(), FVector::Dist2D(V->GetActorLocation(), Seabed->GetActorLocation()) / 100.0));
		}
	}

	if (ALarsSystem* L = Lars())
	{
		if (L->AFrameAngle < L->InboardAngle - 0.5f || L->AFrameAngle > L->OutboardAngle + 0.5f)
		{
			Flag(TEXT("A-frame out of its stroke"), FString::Printf(TEXT("%.1f deg (%.0f..%.0f)"), L->AFrameAngle, L->InboardAngle, L->OutboardAngle));
		}
		if (L->UmbilicalLength < 19.0 || L->UmbilicalLength > L->UmbilicalOnDrum * 100.0 + 100.0)
		{
			Flag(TEXT("umbilical length impossible"), FString::Printf(TEXT("%.1f m (drum %.0f m)"), L->UmbilicalLength / 100.0, L->UmbilicalOnDrum));
		}
		TArray<FVector> Points;
		double Length = 0.0;
		L->GetUmbilicalShape(Points, Length);
		for (const FVector& C : Points)
		{
			if (C.ContainsNaN())
			{
				Flag(TEXT("NaN"), TEXT("a point of the umbilical is NaN"));
				break;
			}
			if (Seabed && C.Z < SeaLevel - Seabed->GetDepthAt(FVector2D(C)) * 100.0 - 50.0)
			{
				Flag(TEXT("cable through the seabed"), FString::Printf(TEXT("a point %.1f m under the seabed"), (SeaLevel - Seabed->GetDepthAt(FVector2D(C)) * 100.0 - C.Z) / 100.0));
				break;
			}
		}
	}
}

void UMaritimePlaytestSubsystem::MonkeyAct()
{
	// What a curious player does: mostly flying and driving, sometimes switches, the arm, the cameras, the menu.
	static const FKey Hold[] = { EKeys::W, EKeys::S, EKeys::A, EKeys::D, EKeys::Q, EKeys::E, EKeys::SpaceBar, EKeys::C,
		EKeys::Up, EKeys::Down, EKeys::Left, EKeys::Right, EKeys::PageUp, EKeys::PageDown, EKeys::Home, EKeys::End,
		EKeys::R, EKeys::T, EKeys::Z, EKeys::X };
	static const FKey Taps[] = { EKeys::H, EKeys::J, EKeys::K, EKeys::G, EKeys::F, EKeys::V, EKeys::M, EKeys::B, EKeys::L,
		EKeys::P, EKeys::N, EKeys::I, EKeys::LeftBracket, EKeys::RightBracket, EKeys::Equals, EKeys::Hyphen, EKeys::Comma,
		EKeys::Period, EKeys::X, EKeys::MiddleMouseButton };
	++MonkeyActions;
	const float Roll = Random.FRand();
	if (Roll < 0.55f)
	{
		const FKey Key = Hold[Random.RandRange(0, UE_ARRAY_COUNT(Hold) - 1)];
		const float Seconds = Random.FRandRange(0.2f, 3.0f);
		KeyDown(Key);
		ReleaseAt.Add(Key, Clock + Seconds);
		Remember(FString::Printf(TEXT("hold %s %.1fs"), *Key.ToString(), Seconds));
		NextActionAt = Clock + Random.FRandRange(0.1f, 1.2f);	// often overlapping: two keys at once
	}
	else if (Roll < 0.85f)
	{
		const FKey Key = Taps[Random.RandRange(0, UE_ARRAY_COUNT(Taps) - 1)];
		Tap(Key);
		Remember(TEXT("tap ") + Key.ToString());
		NextActionAt = Clock + Random.FRandRange(0.3f, 2.0f);
	}
	else if (Roll < 0.91f)
	{
		Tap(EKeys::Tab);
		Remember(TEXT("tap Tab"));
		NextActionAt = Clock + 2.0;
	}
	else if (Roll < 0.94f)
	{
		Tap(EKeys::Insert);
		Remember(TEXT("tap Insert"));
		NextActionAt = Clock + 1.5;
	}
	else if (Roll < 0.97f)
	{
		const float Dx = Random.FRandRange(-400.0f, 400.0f), Dy = Random.FRandRange(-200.0f, 200.0f);
		ClickViewport();
		MouseMove(Dx, Dy);
		Remember(FString::Printf(TEXT("mouse %+.0f %+.0f"), Dx, Dy));
		NextActionAt = Clock + 1.0;
	}
	else
	{
		// The menu, then out again with Esc a moment later, the way people poke at things.
		Tap(EKeys::O);
		Remember(TEXT("O then Esc"));
		NextActionAt = Clock + 1.2;
		bMenuPoke = true;
	}
}

void UMaritimePlaytestSubsystem::TickMonkey(float DeltaTime)
{
	if (MonkeyEnd <= 0.0)
	{
		int32 Minutes = 10, Seed = 1;
		FParse::Value(FCommandLine::Get(), TEXT("SoakMinutes="), Minutes);
		FParse::Value(FCommandLine::Get(), TEXT("MonkeySeed="), Seed);
		Random.Initialize(Seed);
		MonkeyEnd = Clock + Minutes * 60.0;
		NextScenarioAt = Clock;
		Log(FString::Printf(TEXT("monkey: random keys, sticks and mouse for %d minutes (seed %d: the same seed plays the same run); a new scenario every 2.5 min; watchdog every frame"), Minutes, Seed));
	}
	Watchdog(DeltaTime);
	if (Clock >= MonkeyEnd)
	{
		FString Counts;
		for (const TPair<FString, int32>& F : FlagCounts)
		{
			Counts += FString::Printf(TEXT("  %s x%d"), *F.Key, F.Value);
		}
		Log(FString::Printf(TEXT("monkey RESULT: %d actions, %d scenarios, worst frame %.0f ms, watchdog: %s"), MonkeyActions, ScenarioCycle,
			WorstFrame * 1000.0, FlagCounts.Num() == 0 ? TEXT("nothing wrong") : *Counts));
		Log(TEXT("done"));
		Quit();
		return;
	}
	if (Clock >= NextScenarioAt)
	{
		// Every few minutes a fresh scenario (from the console, as the menu does): the transitions get tested too.
		static const TCHAR* Names[] = { TEXT("launch"), TEXT("deep"), TEXT("valve"), TEXT("current"), TEXT("dp"), TEXT("joint"), TEXT("free") };
		ReleaseAll();
		if (MenuWidget().IsValid())
		{
			Tap(EKeys::Escape);
		}
		const FString Command = FString(TEXT("Scenario ")) + Names[ScenarioCycle % UE_ARRAY_COUNT(Names)];
		++ScenarioCycle;
		if (AMaritimePlayerController* P = PC())
		{
			P->ConsoleCommand(Command);
		}
		Remember(Command);
		Log(TEXT("monkey: ") + Command);
		NextScenarioAt = Clock + 150.0;
		NextActionAt = Clock + 3.0;
		GraceUntil = Clock + 3.0;
		return;
	}
	if (MenuWidget().IsValid())
	{
		// Never stay in the menu: close it (Esc) once it has been looked at.
		if (Clock >= NextActionAt)
		{
			Tap(EKeys::Escape);
			bMenuPoke = false;
			NextActionAt = Clock + 1.0;
		}
		return;
	}
	if (Clock >= NextActionAt)
	{
		MonkeyAct();
	}
}

void UMaritimePlaytestSubsystem::BuildMpHost()
{
	if (GetWorld()->GetNetMode() == NM_Standalone)
	{
		Add(TEXT("O opens the menu"), [this]() { Tap(EKeys::O); }, [this](FString& D) { return MenuWidget().IsValid(); }, 0.7f, false, true);
		Act(TEXT("click 'Host a session' (the map reloads)"), [this]() { Click(TEXT("Host a session")); }, 60.0f);
		Add(TEXT("the map reloaded as a listen server"), nullptr, [](FString& D) { return false; }, 0.1f);
		return;
	}
	Add(TEXT("hosting: listen server is up"), nullptr, [this](FString& D) { return GetWorld()->GetNetMode() == NM_ListenServer; }, 0.1f, false, true);
	Add(TEXT("hosting: a second player joins"), nullptr, [this](FString& D)
	{
		const AGameStateBase* GS = GetWorld()->GetGameState();
		D = FString::Printf(TEXT("%d players"), GS ? GS->PlayerArray.Num() : 0);
		return GS && GS->PlayerArray.Num() >= 2;
	}, 150.0f, true, true);
	Add(TEXT("host sees the client's arm co-pilot move the ship ROV's shoulder"), [this]() { Before = ShipRov()->GetManipulator()->GetJointAngle(EArmJoint::Shoulder); Before2 = -10.0; BeforeVector = FVector::ZeroVector; }, [this](FString& D)
	{
		const float A = ShipRov()->GetManipulator()->GetJointAngle(EArmJoint::Shoulder);
		BeforeVector.X = FMath::Max(BeforeVector.X, double(A) - Before);
		if (Clock - Before2 >= 2.0)
		{
			Before2 = Clock;
			Log(FString::Printf(TEXT("  host view: shoulder %.1f deg, co-pilot %s, LARS %s"), A, ShipRov()->HasCoPilot() ? TEXT("yes") : TEXT("no"), *Lars()->GetStateText()));
		}
		D = FString::Printf(TEXT("shoulder moved up to %.1f deg"), BeforeVector.X);
		return BeforeVector.X > 5.0;
	}, 90.0f, true);
	Add(TEXT("host sees the client's LARS operator launch"), [this]() { Before2 = -10.0; }, [this](FString& D)
	{
		if (Clock - Before2 >= 2.0)
		{
			Before2 = Clock;
			Log(FString::Printf(TEXT("  host view: LARS %s, A-frame %.1f deg"), *Lars()->GetStateText(), Lars()->GetAFrameAngle()));
		}
		D = Lars()->GetStateText();
		return Lars()->GetState() != ELarsState::Stowed;
	}, 90.0f, true);
	Act(TEXT("picture: host"), [this]() { Shot(TEXT("mp_host")); }, 1.0f);
	Add(TEXT("O opens the host's menu"), [this]() { Tap(EKeys::O); }, [this](FString& D) { return MenuWidget().IsValid(); }, 0.7f);
	Add(TEXT("the host's menu offers 'Stop hosting' instead of Host / Join"), nullptr, [this](FString& D)
	{
		const TSharedRef<SWidget> Menu = MenuWidget().ToSharedRef();
		return HasText(Menu, TEXT("Stop hosting"), false) && !HasText(Menu, TEXT("Host a session"), false);
	}, 0.1f);
	Add(TEXT("Esc closes it"), [this]() { Tap(EKeys::Escape); }, [this](FString& D) { return !MenuWidget().IsValid(); }, 0.7f);
	Add(TEXT("host sees the client leave the session"), nullptr, [this](FString& D)
	{
		const AGameStateBase* GS = GetWorld()->GetGameState();
		D = FString::Printf(TEXT("%d players"), GS ? GS->PlayerArray.Num() : 0);
		return GS && GS->PlayerArray.Num() == 1;
	}, 90.0f, true);
}

void UMaritimePlaytestSubsystem::BuildMpJoin()
{
	if (GLeftSession)
	{
		Add(TEXT("back in single player after leaving"), nullptr, [this](FString& D)
		{
			D = Pawn() ? Pawn()->GetName() : FString(TEXT("no vehicle yet"));
			return GetWorld()->GetNetMode() == NM_Standalone && Pawn() != nullptr;
		}, 20.0f, true);
		Add(TEXT("O opens the menu: Host / Join are back"), [this]() { Tap(EKeys::O); }, [this](FString& D)
		{
			return MenuWidget().IsValid() && HasText(MenuWidget().ToSharedRef(), TEXT("Host a session"), false);
		}, 0.7f);
		return;
	}
	Add(TEXT("O opens the menu"), [this]() { Tap(EKeys::O); }, [this](FString& D) { return MenuWidget().IsValid(); }, 0.7f, false, true);
	Act(TEXT("picture: menu before joining"), [this]() { Shot(TEXT("mp_client_menu")); }, 1.0f);
	Add(TEXT("type 127.0.0.1 in the address box"), [this]() { TabTrail.Empty(); TypeIntoMenu(TEXT("127.0.0.1"), TabTrail); }, [this](FString& D)
	{
		D = TEXT("box shows '") + TabTrail + TEXT("'");
		return TabTrail == TEXT("127.0.0.1");
	}, 0.5f, false, true);
	Act(TEXT("click 'Join' (travels to the host)"), [this]() { Click(TEXT("Join")); }, 60.0f);
	Add(TEXT("connected to the host"), nullptr, [](FString& D) { return false; }, 0.1f);
}

void UMaritimePlaytestSubsystem::BuildMpJoinConnected()
{
	auto Target = [this]() { return PC() ? Cast<ARovPawn>(PC()->GetStationTarget()) : nullptr; };
	Add(TEXT("connected: playing on the host's session"), nullptr, [this](FString& D)
	{
		D = Pawn() ? Pawn()->GetName() : FString(TEXT("no vehicle yet"));
		return PC() && GetWorld()->GetNetMode() == NM_Client && Pawn() != nullptr;
	}, 30.0f, true, true);
	Act(TEXT("settle"), nullptr, 3.0f);
	// How the network feels: the server runs this client's ROV, so W goes there and the motion comes back in
	// snapshots, drawn 0.12 s behind. Two numbers: how long from the key to the ROV visibly moving, and how evenly it
	// moves frame by frame on this screen (a lost or late packet shows as a stall or a jump).
	Add(TEXT("my ROV: W held 5 s = response and smoothness on this screen"), [this]()
	{
		Track.Reset();
		TrackTimes.Reset();
		FirstMoveAt = -1.0;
		const ARovPawn* Mine = Cast<ARovPawn>(Pawn());
		Before = Mine ? RovLocalVelocity(Mine).X : 0.0;	// it may already drift with the current: measure the change
		KeyDown(EKeys::W);
	},
		[this](FString& D)
	{
		ARovPawn* Mine = Cast<ARovPawn>(Pawn());
		if (!Mine)
		{
			return false;
		}
		const double T = Clock - StepStart;
		Track.Add(Mine->GetActorLocation());
		TrackTimes.Add(FPlatformTime::Seconds());
		if (FirstMoveAt < 0.0 && RovLocalVelocity(Mine).X > Before + 0.1)
		{
			FirstMoveAt = T;	// the forward speed drawn on this screen is up by 0.1 m/s
		}
		if (T < 5.0)
		{
			return false;
		}
		// Speed frame by frame over the last 3 s (moving steadily by then), against its own running average.
		const int32 First = TrackTimes.IndexOfByPredicate([this](double When) { return When >= TrackTimes.Last() - 3.0; });
		TArray<double> Speeds;
		for (int32 i = FMath::Max(First, 1); i < Track.Num(); ++i)
		{
			const double Dt = TrackTimes[i] - TrackTimes[i - 1];
			Speeds.Add(Dt > 1e-4 ? (Track[i] - Track[i - 1]).Size() / Dt : 0.0);
		}
		int32 Uneven = 0;
		double Mean = 0.0;
		for (int32 i = 0; i < Speeds.Num(); ++i)
		{
			double Around = 0.0;
			int32 N = 0;
			for (int32 j = FMath::Max(0, i - 5); j <= FMath::Min(Speeds.Num() - 1, i + 5); ++j) { Around += Speeds[j]; ++N; }
			Around /= FMath::Max(N, 1);
			Mean += Speeds[i];
			Uneven += FMath::Abs(Speeds[i] - Around) > 0.3 * Around + 5.0 ? 1 : 0;	// > 30 % off (and > 5 cm/s)
		}
		Mean /= FMath::Max(Speeds.Num(), 1);
		const float Ping = PC() && PC()->PlayerState ? PC()->PlayerState->GetPingInMilliseconds() : -1.0f;
		const double UnevenPct = 100.0 * Uneven / FMath::Max(Speeds.Num(), 1);
		D = FString::Printf(TEXT("ping %.0f ms; moved %.2f s after the key; %.2f m/s, %.1f %% of %d frames uneven"),
			Ping, FirstMoveAt, Mean / 100.0, UnevenPct, Speeds.Num());
		return FirstMoveAt >= 0.0 && FirstMoveAt < 1.5 && UnevenPct < 5.0;
	}, 6.0f, true);
	Add(TEXT("my ROV: S held 3 s = brakes (stops again)"), [this]() { KeyDown(EKeys::S); }, [this](FString& D)
	{
		const ARovPawn* Mine = Cast<ARovPawn>(Pawn());
		D = Mine ? FString::Printf(TEXT("surge %.2f m/s"), RovLocalVelocity(Mine).X) : FString(TEXT("no ROV"));
		return Mine && RovLocalVelocity(Mine).X < 0.3;
	}, 3.0f);
	Add(TEXT("O opens the menu"), [this]() { Tap(EKeys::O); }, [this](FString& D) { return MenuWidget().IsValid(); }, 0.7f, false, true);
	Add(TEXT("the menu says 'connected to a host' and offers no scenarios"), nullptr, [this](FString& D)
	{
		const TSharedRef<SWidget> Menu = MenuWidget().ToSharedRef();
		return HasText(Menu, TEXT("connected to a host"), false) && !HasText(Menu, FString::Printf(TEXT("1   %s"), *AScenarioDirector::GetTitle(EMaritimeScenario::LaunchRecovery)), false);
	}, 0.1f);
	Act(TEXT("picture: client menu"), [this]() { Shot(TEXT("mp_client_menu_connected")); }, 1.0f);
	Add(TEXT("click 'Arm co-pilot'"), [this]() { Click(TEXT("Arm co-pilot")); }, [this](FString& D)
	{
		return PC()->GetStation() == ECrewStation::ArmCoPilot && PC()->GetStationTarget() != nullptr;
	}, 6.0f, true, true);
	Add(TEXT("arm station: Down held 5 s = shoulder reaches out"), [this, Target]() { Before = Target()->GetManipulator()->GetJointAngle(EArmJoint::Shoulder); KeyDown(EKeys::Down); }, [this, Target](FString& D)
	{
		const float A = Target()->GetManipulator()->GetJointAngle(EArmJoint::Shoulder);
		D = FString::Printf(TEXT("client view: %.1f -> %.1f deg"), Before, A);
		return A > Before + 3.0;
	}, 5.0f);
	Act(TEXT("picture: client at the arm station"), [this]() { Shot(TEXT("mp_client_arm")); }, 1.0f);
	Add(TEXT("arm station: B = stow"), [this]() { Tap(EKeys::B); }, [this, Target](FString& D) { return Target()->GetManipulator()->IsStowed(); }, 30.0f, true);
	Add(TEXT("O opens the menu"), [this]() { Tap(EKeys::O); }, [this](FString& D) { return MenuWidget().IsValid(); }, 0.7f);
	Add(TEXT("click 'LARS operator'"), [this]() { Click(TEXT("LARS operator")); }, [this](FString& D) { return PC()->GetStation() == ECrewStation::LarsOperator; }, 6.0f, true);
	Act(TEXT("LARS station: L = launch (the host checks it)"), [this]() { Tap(EKeys::L); }, 4.0f);
	Act(TEXT("picture: client at the LARS station"), [this]() { Shot(TEXT("mp_client_lars")); }, 1.0f);
	Add(TEXT("Tab = leave the station, drive a vehicle"), [this]() { Tap(EKeys::Tab); }, [this](FString& D)
	{
		D = Pawn() ? Pawn()->GetName() : FString(TEXT("no vehicle"));
		return PC()->GetStation() == ECrewStation::Vehicle && Pawn() != nullptr;
	}, 6.0f, true);
	Add(TEXT("O opens the menu"), [this]() { Tap(EKeys::O); }, [this](FString& D) { return MenuWidget().IsValid(); }, 0.7f, false, true);
	Add(TEXT("the client's menu offers 'Leave the session' instead of Host / Join"), nullptr, [this](FString& D)
	{
		const TSharedRef<SWidget> Menu = MenuWidget().ToSharedRef();
		return HasText(Menu, TEXT("Leave the session"), false) && !HasText(Menu, TEXT("Host a session"), false);
	}, 0.1f);
	Act(TEXT("click 'Leave the session' (the map reloads in single player)"), [this]() { GLeftSession = true; Click(TEXT("Leave the session")); }, 40.0f);
	Add(TEXT("back in single player"), nullptr, [](FString& D) { return false; }, 0.1f);
}

// --- Scenarios with the keyboard ------------------------------------------------------------------------------------------

void UMaritimePlaytestSubsystem::StartNextScenario()
{
	ReleaseAll();
	++ScenarioIndex;
	if (ScenarioIndex >= Queue.Num() && bSoak && Clock < SoakEnd)
	{
		++SoakLoops;
		Log(FString::Printf(TEXT("soak: round %d of the six scenarios done (%d passed, %d failed so far)"), SoakLoops, SoakPassed, SoakFailed));
		ScenarioIndex = 0;
	}
	if (ScenarioIndex >= Queue.Num())
	{
		if (bSoak)
		{
			Log(FString::Printf(TEXT("soak RESULT: %d rounds, %d scenarios passed, %d failed"), SoakLoops, SoakPassed, SoakFailed));
		}
		for (const FString& Line : Summary)
		{
			Log(Line);
		}
		Log(TEXT("done"));
		Quit();
		return;
	}
	// Like a person: O opens the menu, the scenario's number starts it (Stage -2 / -1 below).
	Stage = -2;
	StageStart = Clock;
	Tap(EKeys::O);
}

void UMaritimePlaytestSubsystem::TickScenarios(float DeltaTime)
{
	const double Now = FPlatformTime::Seconds();
	const float FrameMs = LastRealTime > 0.0 ? float(Now - LastRealTime) * 1000.0f : 0.0f;
	if (bSoak && FrameMs > 0.0f)
	{
		MinuteFrames.Add(FrameMs);	// every frame, menus and scenario changes included
	}
	if (LastRealTime > 0.0 && Stage >= 0 && DoneAt < 0.0)
	{
		const float Ms = FrameMs;
		FrameTimes.Add(Ms);
		if (Ms > 100.0f)
		{
			// A hitch: say whether a picture was just taken (saving a 1080p PNG stalls a frame) or not.
			Log(FString::Printf(TEXT("hitch: %.0f ms frame at t=%.1f%s"), Ms, Clock - ScenarioStart, Clock - LastShot < 0.5 ? TEXT(" (right after a picture)") : TEXT("")));
		}
	}
	LastRealTime = Now;

	if (bSoak)
	{
		// Once a minute: memory, live objects and actors (a leak shows as a steady climb across rounds of the same
		// scenarios), and the frame rate over that minute.
		if (Clock >= NextMemoryLog)
		{
			NextMemoryLog = Clock + 60.0;
			const FPlatformMemoryStats Memory = FPlatformMemory::GetStats();
			const double UsedMB = Memory.UsedPhysical / (1024.0 * 1024.0);
			const int32 Objects = GUObjectArray.GetObjectArrayNumMinusAvailable();
			int32 Actors = 0;
			for (TActorIterator<AActor> It(GetWorld()); It; ++It) { ++Actors; }
			if (FirstMemoryMB < 0.0)
			{
				FirstMemoryMB = UsedMB;
				FirstObjects = Objects;
			}
			FString Fps = TEXT("-");
			if (MinuteFrames.Num() > 10)
			{
				TArray<float> Sorted = MinuteFrames;
				Sorted.Sort();
				double Sum = 0.0;
				for (const float F : Sorted) { Sum += F; }
				Fps = FString::Printf(TEXT("%.0f fps, 1%% worst %.1f ms"), 1000.0 * Sorted.Num() / Sum, Sorted[FMath::Min(Sorted.Num() - 1, int32(Sorted.Num() * 0.99))]);
			}
			MinuteFrames.Reset();
			Log(FString::Printf(TEXT("soak %3.0f min: memory %.0f MB (%+.0f since start, peak %.0f), objects %d (%+d), actors %d, %s, round %d"),
				(Clock - 4.0) / 60.0, UsedMB, UsedMB - FirstMemoryMB, Memory.PeakUsedPhysical / (1024.0 * 1024.0), Objects, Objects - FirstObjects,
				Actors, *Fps, SoakLoops + 1));
		}
	}

	if (ScenarioIndex < 0)
	{
		FString Only;
		EMaritimeScenario One;
		if (FParse::Value(FCommandLine::Get(), TEXT("PlaytestOnly="), Only) && AScenarioDirector::ParseName(Only, One))
		{
			Queue.Add(One);
		}
		else
		{
			Queue = { EMaritimeScenario::LaunchRecovery, EMaritimeScenario::DeepDive, EMaritimeScenario::ManifoldValve,
				EMaritimeScenario::StrongCurrent, EMaritimeScenario::DPHold, EMaritimeScenario::JointOps };
		}
		StartNextScenario();
		return;
	}
	if (ScenarioIndex >= Queue.Num())
	{
		return;
	}
	const EMaritimeScenario Which = Queue[ScenarioIndex];
	const FString Name = FString::Printf(TEXT("s%d_%s"), ScenarioIndex + 1, *Short(Which));
	AScenarioDirector* Director = AScenarioDirector::Find(GetWorld());

	if (Stage == -2)
	{
		if (Clock - StageStart > 0.7)
		{
			if (!MenuWidget().IsValid())
			{
				Log(TEXT("the menu did not open with O; trying again"));
				--ScenarioIndex;	// StartNextScenario moves on by one: the same scenario again
				StartNextScenario();
				return;
			}
			static const FKey Numbers[] = { EKeys::One, EKeys::Two, EKeys::Three, EKeys::Four, EKeys::Five, EKeys::Six };
			Tap(Numbers[uint8(Which) - uint8(EMaritimeScenario::LaunchRecovery)]);
			Stage = -1;
			StageStart = Clock;
		}
		return;
	}
	if (Stage == -1)
	{
		if (Director && Director->GetScenario() == Which && !MenuWidget().IsValid())
		{
			Log(FString::Printf(TEXT("===== %s (started from the menu with key %d) ====="), *AScenarioDirector::GetTitle(Which), int32(uint8(Which) - uint8(EMaritimeScenario::LaunchRecovery)) + 1));
			ScenarioStart = StageStart = Clock;
			Stage = 0;
			LastObjective = 0;
			DoneAt = -1.0;
			bStartShot = bDoneShot = false;
			ScenarioKeyPresses = 0;
			FrameTimes.Reset();
			Counter = 0;
			LastTab = -10.0;
		}
		else if (Clock - StageStart > 5.0)
		{
			Log(TEXT("FAIL  the scenario did not start from the menu"));
			Summary.Add(FString::Printf(TEXT("FAIL  %-28s did not start from the menu"), *AScenarioDirector::GetTitle(Which)));
			StartNextScenario();
		}
		return;
	}
	if (!Director)
	{
		return;
	}
	const double T = Clock - ScenarioStart;
	if (!bStartShot && T > 8.0)
	{
		Shot(Name + TEXT("_start"));
		bStartShot = true;
	}
	while (LastObjective < Director->GetCurrentObjective())
	{
		Log(FString::Printf(TEXT("t=%5.1f  objective %d done: %s  (%d key presses so far)"), T, LastObjective + 1, *Director->GetObjectives()[LastObjective].Text, ScenarioKeyPresses));
		++LastObjective;
		if (LastObjective < Director->GetObjectives().Num())
		{
			Shot(FString::Printf(TEXT("%s_obj%d"), *Name, LastObjective));
		}
	}

	if (DoneAt < 0.0)
	{
		auto Frames = [this]()
		{
			if (FrameTimes.Num() < 10)
			{
				return FString(TEXT("no frame data"));
			}
			TArray<float> Sorted = FrameTimes;
			Sorted.Sort();
			double Sum = 0.0;
			for (const float F : Sorted) { Sum += F; }
			const double Mean = Sum / Sorted.Num();
			const float P99 = Sorted[FMath::Min(Sorted.Num() - 1, int32(Sorted.Num() * 0.99))];
			return FString::Printf(TEXT("%.0f fps average (%.1f ms), 1%% worst frames %.1f ms, worst %.0f ms"), 1000.0 / Mean, Mean, P99, Sorted.Last());
		};
		if (Director->IsComplete())
		{
			DoneAt = Clock;
			++SoakPassed;
			Summary.Add(FString::Printf(TEXT("PASS  %-28s %5.0f s  %5d key presses  %s"), *AScenarioDirector::GetTitle(Which), Director->GetElapsedSeconds(), ScenarioKeyPresses, *Frames()));
		}
		else if (T > TimeLimit(Which))
		{
			++SoakFailed;
			const int32 C = Director->GetCurrentObjective();
			Summary.Add(FString::Printf(TEXT("FAIL  %-28s stuck at objective %d (%s) [%s]  %s"), *AScenarioDirector::GetTitle(Which), C + 1,
				Director->GetObjectives().IsValidIndex(C) ? *Director->GetObjectives()[C].Text : TEXT("?"), *Director->GetProgress(), *Frames()));
			Shot(Name + TEXT("_fail"));
			DoneAt = Clock;
			bDoneShot = true;
		}
		else
		{
			ScenarioBot();
		}
	}
	else
	{
		ScenarioBot();	// keeps going for a few seconds (settles where it was heading), then the picture
		if (!bDoneShot && Clock - DoneAt > 4.0)
		{
			Shot(Name + TEXT("_done"));
			bDoneShot = true;
		}
		if (Clock - DoneAt > 7.0)
		{
			StartNextScenario();
		}
	}
}

bool UMaritimePlaytestSubsystem::Fly(ARovPawn* Rov, const FVector& Target, float FinalYaw, float ToleranceCm)
{
	// The scripted pilot's PD law, but on the keys: each axis becomes a pulse on its key pair.
	if (Pawn() != Rov)
	{
		TabTo(Rov);
		return false;
	}
	const FVector Delta = Target - Rov->GetActorLocation();
	const float Yaw = Rov->GetActorRotation().Yaw;
	const float Face = Delta.Size2D() > 400.0 ? Delta.Rotation().Yaw : FinalYaw;
	const float YawError = FMath::FindDeltaAngleDegrees(Yaw, Face);
	const FVector Local = FRotator(0.0, Yaw, 0.0).UnrotateVector(Delta);
	const FVector V = FRotator(0.0, Yaw, 0.0).UnrotateVector(Rov->GetVelocity());
	float Surge = FMath::Clamp(Local.X / 200.0 - V.X / 40.0, -1.0, 1.0);
	const float Sway = FMath::Clamp(Local.Y / 200.0 - V.Y / 40.0, -1.0, 1.0);
	const float Heave = FMath::Clamp(Local.Z / 120.0 - V.Z / 40.0, -1.0, 1.0);
	if (FMath::Abs(YawError) > 30.0f && Delta.Size2D() > 400.0)
	{
		Surge *= 0.2f;
	}
	const UPrimitiveComponent* Body = Cast<UPrimitiveComponent>(Rov->GetRootComponent());
	const float YawRate = Body && Body->IsSimulatingPhysics() ? Body->GetPhysicsAngularVelocityInDegrees().Z : 0.0f;
	Switch(EKeys::W, EKeys::S, Surge);
	Switch(EKeys::E, EKeys::Q, Sway);
	Switch(EKeys::SpaceBar, EKeys::C, Heave);
	Switch(EKeys::D, EKeys::A, FMath::Clamp(YawError / 20.0f - YawRate / 15.0f, -1.0f, 1.0f));
	return Delta.Size() < ToleranceCm && Rov->GetVelocity().Size() < 4.0f && FMath::Abs(YawError) < 1.5f;
}

void UMaritimePlaytestSubsystem::Hold(ARovPawn* Rov)
{
	// Hands off the keys, then heading, depth and station keeping on (only the ones not on yet, read off the HUD).
	ReleaseAll();
	if (!Rov->bAutoHeading) { Tap(EKeys::H); }
	if (!Rov->bAutoDepth) { Tap(EKeys::J); }
	if (!Rov->bStationKeeping) { Tap(EKeys::G); }
}

bool UMaritimePlaytestSubsystem::ValveBot(ARovPawn* Rov, int32 First)
{
	AScenarioDirector* Director = AScenarioDirector::Find(GetWorld());
	AValveManifold* Valve = Director->GetManifold();
	UManipulatorArmComponent* Arm = Rov->GetManipulator();
	if (!Valve || !Arm)
	{
		return false;
	}
	if (Pawn() != Rov)
	{
		TabTo(Rov);
		return false;
	}
	static const FKey Plus[5] = { EKeys::Right, EKeys::Down, EKeys::PageUp, EKeys::Home, EKeys::T };
	static const FKey Minus[5] = { EKeys::Left, EKeys::Up, EKeys::PageDown, EKeys::End, EKeys::R };
	auto Joint = [this](int32 J, float Command) { Switch(Plus[J], Minus[J], Command); };
	const double S = Clock - StageStart;
	const FTransform& Work = Director->GetWorkPosition();
	switch (Stage - First)
	{
	case 0:	// fly to the work spot
		// 20 cm is close enough on the keys: station keeping holds it there and the arm reaches the rest.
		if (Fly(Rov, Work.GetLocation(), Work.Rotator().Yaw, 20.0f) || S > 180.0)
		{
			Hold(Rov);
			Log(FString::Printf(TEXT("at the work spot (%.0f cm off), holding station"), FVector::Dist(Rov->GetActorLocation(), Work.GetLocation())));
			NextStage();
		}
		break;
	case 1:	// let the autopilots settle
		if (S > 4.0)
		{
			NextStage();
		}
		break;
	case 2:	// open the jaw
		KeyDown(EKeys::Z);
		if (S > 3.0)
		{
			KeyUp(EKeys::Z);
			NextStage();
		}
		break;
	case 3:	// reach out to the working pose, joint by joint
	{
		bool bThere = true;
		for (int32 J = 0; J < 4; ++J)
		{
			const float Error = AScenarioDirector::WorkArmPose[J] - Arm->GetJointAngle(static_cast<EArmJoint>(J));
			bThere &= FMath::Abs(Error) < 0.5f;
			Joint(J, FMath::Abs(Error) < 0.5f ? 0.0f : FMath::Clamp(Error / 6.0f, -1.0f, 1.0f));
		}
		if (bThere || S > 40.0)
		{
			ReleaseAll();
			Log(FString::Printf(TEXT("arm in the working pose: finger tips %.1f cm from the T-handle"), FVector::Dist(Arm->GetJawTipLocation(), Valve->GetHandleLocation())));
			NextStage();
		}
		break;
	}
	case 4:	// fine reach (resolved rate, damped least squares), on the switches
	{
		float A[5];
		for (int32 J = 0; J < 5; ++J) { A[J] = Arm->GetJointAngle(static_cast<EArmJoint>(J)); }
		FVector Tip0, Axis;
		Arm->PredictJawTip(A, Tip0, Axis);
		const FVector Error = Valve->GetHandleLocation() - Tip0;
		if (Error.Size() < 5.0 || S > 35.0)
		{
			ReleaseAll();
			Log(FString::Printf(TEXT("fine reach done: finger tips %.1f cm from the T-handle"), Error.Size()));
			NextStage();
			break;
		}
		FVector Col[4];
		for (int32 J = 0; J < 4; ++J)
		{
			float B[5] = { A[0], A[1], A[2], A[3], A[4] };
			B[J] += 1.0f;
			FVector Tip, Unused;
			Arm->PredictJawTip(B, Tip, Unused);
			Col[J] = Tip - Tip0;
		}
		double M[3][3] = {};
		for (int32 J = 0; J < 4; ++J)
		{
			for (int32 r = 0; r < 3; ++r)
			{
				for (int32 c = 0; c < 3; ++c)
				{
					M[r][c] += Col[J][r] * Col[J][c];
				}
			}
		}
		for (int32 r = 0; r < 3; ++r) { M[r][r] += 2.0; }
		auto Det = [](const double X[3][3])
		{
			return X[0][0] * (X[1][1] * X[2][2] - X[1][2] * X[2][1]) - X[0][1] * (X[1][0] * X[2][2] - X[1][2] * X[2][0]) + X[0][2] * (X[1][0] * X[2][1] - X[1][1] * X[2][0]);
		};
		const double D = Det(M);
		FVector Y = FVector::ZeroVector;
		for (int32 k = 0; k < 3 && FMath::Abs(D) > 1e-9; ++k)
		{
			double Mk[3][3];
			FMemory::Memcpy(Mk, M, sizeof(M));
			for (int32 r = 0; r < 3; ++r) { Mk[r][k] = Error[r]; }
			Y[k] = Det(Mk) / D;
		}
		for (int32 J = 0; J < 4; ++J)
		{
			Joint(J, FMath::Clamp(float(FVector::DotProduct(Col[J], Y)) / 8.0f, -0.4f, 0.4f));
		}
		break;
	}
	case 5:	// close the jaw around the handle
		KeyDown(EKeys::X);
		if (Arm->GetJawOpeningCm() <= 0.05f || S > 6.0)
		{
			KeyUp(EKeys::X);
			Log(FString::Printf(TEXT("jaw closed: handle %s"), Valve->IsGrabbed() ? TEXT("IN THE JAW") : TEXT("missed")));
			NextStage();
		}
		break;
	case 6:	// turn the wrist until the valve is open
		Joint(4, 0.5f);
		if (Valve->IsOpen() || S > 25.0)
		{
			ReleaseAll();
			Log(FString::Printf(TEXT("valve at %.0f deg"), Valve->GetValveAngle()));
			NextStage();
		}
		break;
	case 7:	// let go and stow
		KeyDown(EKeys::Z);
		if (S > 2.0)
		{
			KeyUp(EKeys::Z);
			Tap(EKeys::B);
			NextStage();
		}
		break;
	default:
		return Arm->IsStowed();
	}
	return false;
}

void UMaritimePlaytestSubsystem::ScenarioBot()
{
	AScenarioDirector* Director = AScenarioDirector::Find(GetWorld());
	ARovPawn* Rov = Director ? Director->GetWorkRov() : nullptr;
	AVesselPawn* Vessel = Director ? Director->GetShip() : nullptr;
	ALarsSystem* L = Vessel ? Vessel->GetLars() : nullptr;
	if (!Rov || !Vessel || !L)
	{
		return;
	}
	const double S = Clock - StageStart;

	switch (Queue[ScenarioIndex])
	{
	case EMaritimeScenario::LaunchRecovery:
		switch (Stage)
		{
		case 0:	// on the bridge: L launches
			if (S > 2.0 && TabTo(Vessel))
			{
				Tap(EKeys::L);
				NextStage();
			}
			break;
		case 1:
			if (L->GetState() == ELarsState::AtDepth)
			{
				NextStage();
			}
			break;
		case 2:	// Tab to the ROV, L to leave the docking head
			if (TabTo(Rov) && S > 1.0)
			{
				Tap(EKeys::L);
				NextStage();
			}
			break;
		case 3:
			if (!Rov->IsDocked())
			{
				NextStage();
			}
			else if (S > 3.0)
			{
				Tap(EKeys::L);	// again, as a person would if nothing happened
				StageStart = Clock;
			}
			break;
		case 4:	// dive with C
			KeyDown(EKeys::C);
			if (Rov->GetDepthM() >= 21.0f)
			{
				KeyUp(EKeys::C);
				NextStage();
			}
			break;
		case 5:	// back up into the recovery ring under the A-frame (the RING mark on the compass), keys only
		{
			FVector Centre;
			double Radius = 0.0, HalfHeight = 0.0;
			if (L->GetRecoveryZone(Centre, Radius, HalfHeight))
			{
				Fly(Rov, Centre, Vessel->GetActorRotation().Yaw, 150.0f);
				if (L->IsRovInRecoveryZone() && (Rov->GetVelocity() - Vessel->GetVelocity()).Size() < 25.0)
				{
					ReleaseAll();
					NextStage();
				}
			}
			break;
		}
		case 6:	// in the ring: the pilot calls for recovery (L)
			if (S > 1.5)
			{
				Tap(EKeys::L);
				NextStage();
			}
			break;
		case 7:	// the slack comes in: keep the ROV in the ring until the winch has its weight, then hands off
		{
			FVector Centre;
			double Radius = 0.0, HalfHeight = 0.0;
			if (S < 1.0)
			{
				break;	// the L press lands first
			}
			if (L->GetState() == ELarsState::Recovering && !L->IsRecoveryLifting() && !Rov->IsDocked() && !Rov->IsDocking()
				&& L->GetRecoveryZone(Centre, Radius, HalfHeight))
			{
				Fly(Rov, Centre, Vessel->GetActorRotation().Yaw, 100.0f);
			}
			else
			{
				ReleaseAll();
				NextStage();
			}
			break;
		}
		default:
			break;
		}
		break;

	case EMaritimeScenario::DeepDive:
		if (Stage == 0)
		{
			if (TabTo(Rov))
			{
				if (!Rov->AreLightsOn())
				{
					Tap(EKeys::F);
				}
				NextStage();
			}
		}
		else if (Stage == 1 && S < 0.5)
		{
			// wait for the lamp key to be released
		}
		else if (const AScenarioMarker* Marker = Director->GetMarker())
		{
			const FVector Goal = Marker->GetActorLocation() + FVector(0, 0, 220) + (Rov->GetActorLocation() - Marker->GetActorLocation()).GetSafeNormal2D() * 350.0;
			Fly(Rov, Goal, (Marker->GetActorLocation() - Rov->GetActorLocation()).Rotation().Yaw, 50.0f);
		}
		break;

	case EMaritimeScenario::ManifoldValve:
		ValveBot(Rov, 0);
		break;

	case EMaritimeScenario::StrongCurrent:
		if (const AScenarioMarker* Marker = Director->GetMarker())
		{
			const FVector Up = (Marker->GetActorLocation() - Rov->GetActorLocation()).GetSafeNormal2D();
			const FVector Goal = Marker->GetActorLocation() + FVector(0, 0, 350) - Up * 50.0;
			if (Stage == 0 && (Fly(Rov, Goal, Up.Rotation().Yaw, 60.0f) || (FVector::Dist(Rov->GetActorLocation(), Goal) < 80.0 && S > 1.0 && Pawn() == Rov)))
			{
				Hold(Rov);
				Log(FString::Printf(TEXT("at the marker, station keeping on (umbilical drag %.0f N)"), Rov->GetTetherDragN()));
				NextStage();
			}
		}
		break;

	case EMaritimeScenario::DPHold:
		if (const UDynamicPositioningComponent* DP = Vessel->FindComponentByClass<UDynamicPositioningComponent>(); DP && !DP->IsEngaged() && S > 3.0)
		{
			if (TabTo(Vessel) && Clock - LastTab > 0.5 && S > 4.0)
			{
				Tap(EKeys::G);
				StageStart = Clock - 3.0;	// a second chance after 1 s if it did not take
			}
		}
		break;

	case EMaritimeScenario::JointOps:
	{
		ARovPawn* Cam = Director->GetCameraRov();
		if (!Cam)
		{
			break;
		}
		const FTransform& Work = Director->GetWorkPosition();
		const FVector Left = FRotator(0.0, Work.Rotator().Yaw - 90.0, 0.0).Vector();
		const FVector Spot = Work.GetLocation() + Left * 700.0 + FVector(0, 0, 100);
		const FVector LookAt = Work.GetLocation() - Work.Rotator().Vector() * 250.0;
		if (Stage == 0)
		{
			if (Fly(Cam, Spot, (LookAt - Spot).Rotation().Yaw, 50.0f) || (S > 150.0 && Pawn() == Cam))
			{
				Hold(Cam);
				Log(FString::Printf(TEXT("camera ROV in place after %d Tab presses so far"), Counter));
				NextStage();
			}
		}
		else if (Stage == 1)
		{
			if (S > 1.0)
			{
				NextStage();
			}
		}
		else
		{
			ValveBot(Rov, 2);
		}
		break;
	}
	default:
		break;
	}
}
