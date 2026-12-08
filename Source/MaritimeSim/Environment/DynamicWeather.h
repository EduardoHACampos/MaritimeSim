// MaritimeSim - weather that changes by itself: fronts passing over, the wind rising and veering, the sea following.

#pragma once

#include "CoreMinimal.h"
#include "Environment/OceanTypes.h"

/** The weather at one moment. */
struct FWeatherSample
{
	float WindKn = 0.0f;		// mean wind at 10 m
	float WindFromDeg = 0.0f;
	float Hs = 0.0f;			// wind sea significant wave height, m
	float Tp = 0.0f;			// its peak period, s
	float Cloud = 0.0f;			// 0 clear .. 1 overcast with rain
	float HsTotal = 0.0f;		// wind sea and swell together: what a wave buoy (and a weather limit) reports
	float SwellHs = 0.0f;		// swell: the starting one plus what each front sends ahead of it
	float SwellTp = 10.0f;
	float SwellFromDeg = 270.0f;
	float Gustiness = 0.1f;		// gusts: stronger in the squalls along a front
	float DriftKn = 0.0f;		// wind-driven surface current (follows the wind with a lag)
	float DriftToDeg = 0.0f;	// where it flows to: right of downwind (Coriolis, northern hemisphere)
};

/**
 * Weather fronts passing one after another: ahead of each the wind rises (6-18 kn over 8-16 minutes) and veers, the
 * clouds thicken, and it eases off behind; a few minutes of calmer weather, then the next. Timescales are compressed
 * (a real front takes hours) so a session sees the cycle.
 *
 * The sea does not follow the wind at once: a wind sea grows toward the height that wind would build (from the same
 * table as the sea state presets) with a lag of a few minutes, and dies down the same way. That lag is what makes the
 * weather windows of offshore work: the wind can already be easing while the sea is still too high to recover an ROV.
 *
 * Ahead of each front comes its swell (long-period waves from the storm, from the direction its wind will blow): the sea
 * starts to heave before the wind arrives, as at sea. Along the front the gusts get stronger (squalls). The wind also
 * drags the surface water along: a drift current of ~3 % of the wind, 30 degrees to the right of downwind (Coriolis,
 * northern hemisphere), building up and dying down more slowly than the waves. It pushes the ship, the ROV and the cable.
 *
 * Everything is a function of the start conditions, a random seed and the ocean time, and the sea and the drift are
 * integrated in fixed 5 s steps from the start: every machine in a multiplayer session computes exactly the same
 * weather, with nothing sent but the seed and the start.
 */
class MARITIMESIM_API FDynamicWeather
{
public:
	/** Latitude (deg): the hemisphere decides which way the Earth's rotation turns the wind's drift. */
	void Start(int32 Seed, const FSeaState& InBase, double InStartTime, float Latitude = 63.4f);
	void Stop() { bRunning = false; }
	bool IsRunning() const { return bRunning; }

	/** The weather at Time (ocean time). Moves the sea's growth forward to it. */
	FWeatherSample Evaluate(double Time);

	/** The weather SecondsAhead after the last Evaluate, without changing anything: a forecast. */
	FWeatherSample Forecast(double SecondsAhead) const;

	/** The sea state to build the waves from: the starting one (swell, spreading) with this moment's wind and wind sea. */
	FSeaState ToSeaState(const FWeatherSample& Sample) const;

	/** The wind sea a steady wind builds once it has blown long enough: Hs and Tp (the presets' table, interpolated). */
	static void SeaForWind(float WindKn, float& OutHs, float& OutTp);

	/** Peak period that goes with a wind sea of this height (same table). */
	static float PeriodForHeight(float Hs);

	/** The drift current a steady wind of this strength and direction drives (kn, toward north and east). Hemisphere: +1 north (turns right), -1 south (left). */
	static FVector2D DriftForWind(float WindKn, float FromDeg, float Hemisphere = 1.0f);

private:
	float Hemisphere = 1.0f;
	struct FFront
	{
		double Start = 0.0;
		double Duration = 0.0;
		float PeakKn = 0.0f;
		float VeerDeg = 0.0f;
		float SwellHs = 0.0f;		// the swell it sends ahead
		float SwellTp = 11.0f;
		float SwellFromDeg = 0.0f;
	};
	/** The sea and the drift current, integrated together. */
	struct FState
	{
		double Time = 0.0;
		float Hs = 0.0f;
		FVector2D Drift = FVector2D::ZeroVector;	// kn, toward (north = +X, east = +Y)
	};
	float WindAt(double Time) const;
	float FromAt(double Time) const;
	float CloudAt(double Time) const;
	void SwellAt(double Time, float& OutHs, float& OutTp, float& OutFromDeg) const;
	float GustinessAt(double Time) const;
	/** Grows the sea and the drift from InOut to ToTime in fixed steps. */
	void Grow(FState& InOut, double ToTime) const;
	FWeatherSample Sample(double Time, const FState& At) const;

	TArray<FFront> Fronts;
	FSeaState Base;
	double StartTime = 0.0;
	FState State;
	double LastTime = 0.0;
	bool bRunning = false;

	static constexpr double StepSeconds = 5.0;
	static constexpr double GrowthSeconds = 150.0;	// how fast the sea catches up with the wind (compressed, as the fronts)
	static constexpr double DriftSeconds = 300.0;	// the current spins up and down more slowly than the waves
};
