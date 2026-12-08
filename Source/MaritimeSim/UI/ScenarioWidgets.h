// MaritimeSim - scenario menu and objective panel (Slate, built in code: no widget assets needed).

#pragma once

#include "CoreMinimal.h"
#include "Widgets/SCompoundWidget.h"
#include "Scenario/ScenarioDirector.h"

DECLARE_DELEGATE_OneParam(FOnScenarioChosen, EMaritimeScenario);
DECLARE_DELEGATE_OneParam(FOnJoinAddress, const FString&);
DECLARE_DELEGATE_OneParam(FOnStationChosen, int32);	// ECrewStation as a number (0 drive, 1 arm, 2 LARS)

class SEditableTextBox;

/**
 * The session menu: multiplayer (host, or join by address), the crew station to sit at, and the scenario
 * selector: one button per demo scenario with a line on what it shows, plus "free run" and close.
 * Slate is the UI framework the editor itself is made of; UMG (the Blueprint UI designer) is built on top of it.
 * Here it is used directly so the menu exists in C++ alone.
 */
class SScenarioMenu : public SCompoundWidget
{
public:
	SLATE_BEGIN_ARGS(SScenarioMenu) : _bCanPickScenario(true), _bInSession(false) {}
		/** False on a client: scenarios move everybody's ship and weather, so only the host picks them. */
		SLATE_ARGUMENT(bool, bCanPickScenario)
		/** "single player", "hosting" or "connected to a host". */
		SLATE_ARGUMENT(FString, SessionText)
		/** Hosting or connected: instead of Host / Join, one button to leave (back to single player). */
		SLATE_ARGUMENT(bool, bInSession)
		SLATE_ARGUMENT(FString, LeaveText)
		SLATE_EVENT(FOnScenarioChosen, OnChosen)
		SLATE_EVENT(FSimpleDelegate, OnHost)
		SLATE_EVENT(FSimpleDelegate, OnLeave)
		SLATE_EVENT(FOnJoinAddress, OnJoin)
		SLATE_EVENT(FOnStationChosen, OnStation)
		SLATE_EVENT(FSimpleDelegate, OnClose)
		/** Weather: the button text (what pressing it does) and what it does; only the host changes the weather. */
		SLATE_ARGUMENT(FString, WeatherText)
		SLATE_EVENT(FSimpleDelegate, OnWeather)
		/** Opens the weather panel (real weather, custom editor, presets). */
		SLATE_EVENT(FSimpleDelegate, OnWeatherMore)
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs);

	virtual bool SupportsKeyboardFocus() const override { return true; }
	virtual FReply OnKeyDown(const FGeometry& MyGeometry, const FKeyEvent& InKeyEvent) override;

private:
	FOnScenarioChosen OnChosen;
	FSimpleDelegate OnHost;
	FSimpleDelegate OnLeave;
	FOnJoinAddress OnJoin;
	FOnStationChosen OnStation;
	FSimpleDelegate OnClose;
	FSimpleDelegate OnWeather;
	FSimpleDelegate OnWeatherMore;
	TSharedPtr<SEditableTextBox> AddressBox;
	bool bCanPickScenario = true;
};

DECLARE_DELEGATE_OneParam(FOnWeatherCommand, const FString&);
class AOceanSurface;

/**
 * The weather panel (from the menu): which weather is on, the steady presets and currents, the changing weather, the real
 * weather of a place now (a list of offshore places or a typed latitude/longitude; Open-Meteo), and an editor that sets
 * wind, waves, swell and current one step at a time from the weather as it is. Every button runs a console command
 * (Sea, Current, Weather, RealWeather, CustomWeather), so the menu, the console and the tests do the same thing.
 */
class SWeatherPanel : public SCompoundWidget
{
public:
	SLATE_BEGIN_ARGS(SWeatherPanel) : _bCanEdit(true) {}
		SLATE_ARGUMENT(TWeakObjectPtr<UWorld>, World)
		/** False on a client: the host sets the weather; the panel only shows it. */
		SLATE_ARGUMENT(bool, bCanEdit)
		/** A console command to run; one starting with '!' closes the panel first. */
		SLATE_EVENT(FOnWeatherCommand, OnCommand)
		SLATE_EVENT(FSimpleDelegate, OnClose)
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs);

	virtual bool SupportsKeyboardFocus() const override { return true; }
	virtual FReply OnKeyDown(const FGeometry& MyGeometry, const FKeyEvent& InKeyEvent) override;

private:
	AOceanSurface* Ocean() const;
	FText Value(int32 Field) const;
	TWeakObjectPtr<UWorld> World;
	FOnWeatherCommand OnCommand;
	FSimpleDelegate OnClose;
	TSharedPtr<SEditableTextBox> PointBox;
	int32 Site = 0;
};

/** Top-right panel: scenario name, timer, the objectives ([x] done, [>] current) and the progress line. */
class SScenarioPanel : public SCompoundWidget
{
public:
	SLATE_BEGIN_ARGS(SScenarioPanel) {}
		SLATE_ARGUMENT(TWeakObjectPtr<UWorld>, World)
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs);

private:
	FText GetHeader() const;
	FText GetBody() const;
	FText GetProgress() const;
	EVisibility GetPanelVisibility() const;
	EVisibility GetHintVisibility() const;
	FSlateColor GetHeaderColor() const;
	const AScenarioDirector* Director() const;

	TWeakObjectPtr<UWorld> World;
};
