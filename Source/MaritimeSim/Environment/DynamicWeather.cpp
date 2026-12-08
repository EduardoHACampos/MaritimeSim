// MaritimeSim - weather that changes by itself: fronts passing over, the wind rising and veering, the sea following.

#include "Environment/DynamicWeather.h"
#include "Math/RandomStream.h"

namespace
{
	/** Wind (kn) -> fully grown wind sea (Hs m, Tp s): the sea state presets, with the ends extended. */
	struct FSeaRow { float WindKn, Hs, Tp; };
	const FSeaRow SeaTable[] = {
		{ 0.0f, 0.1f, 3.0f }, { 8.0f, 0.4f, 3.5f }, { 12.0f, 0.8f, 4.5f }, { 16.0f, 1.5f, 6.0f },
		{ 24.0f, 2.8f, 7.5f }, { 32.0f, 4.5f, 9.5f }, { 45.0f, 7.0f, 12.0f } };

	/** Rises fast ahead of the front, eases off slower behind it (0 outside 0..1). */
	double Bump(double X)
	{
		if (X <= 0.0 || X >= 1.0)
		{
			return 0.0;
		}
		const double S = FMath::Sin(PI * FMath::Pow(X, 0.75));
		return S * S;
	}
}

void FDynamicWeather::Start(int32 Seed, const FSeaState& InBase, double InStartTime, float Latitude)
{
	Hemisphere = Latitude >= 0.0f ? 1.0f : -1.0f;
	Base = InBase;
	StartTime = InStartTime;
	State.Time = InStartTime;
	State.Hs = Base.SignificantWaveHeight;
	LastTime = InStartTime;
	bRunning = true;

	// Six hours of fronts, all decided now from the seed.
	Fronts.Reset();
	FRandomStream Random(Seed);
	double T = StartTime + Random.FRandRange(60.0f, 180.0f);	// the first one shows up within a few minutes
	while (T < StartTime + 6.0 * 3600.0)
	{
		FFront F;
		F.Start = T;
		F.Duration = Random.FRandRange(480.0f, 960.0f);
		F.PeakKn = Random.FRandRange(6.0f, 18.0f);
		// Mostly veering (clockwise, as the wind does when a front passes in the northern hemisphere), sometimes backing.
		F.VeerDeg = Random.FRandRange(15.0f, 60.0f) * (Random.FRand() < 0.8f ? 1.0f : -1.0f);
		// Its swell: ~0.2-0.7 m of long waves (10-13 s), a little stronger or weaker at random.
		F.SwellHs = 0.035f * F.PeakKn * Random.FRandRange(0.8f, 1.2f);
		F.SwellTp = 9.0f + F.PeakKn / 4.0f;
		Fronts.Add(F);
		T += F.Duration + Random.FRandRange(180.0f, 480.0f);
	}
	// The swell comes from where the front's wind will blow from at its height (known once all the fronts are laid out).
	for (FFront& F : Fronts)
	{
		F.SwellFromDeg = FromAt(F.Start + 0.4 * F.Duration) + Random.FRandRange(-20.0f, 20.0f);
	}
	State.Drift = DriftForWind(WindAt(StartTime), FromAt(StartTime), Hemisphere);	// the breeze of the start has been blowing a while
}

FVector2D FDynamicWeather::DriftForWind(float WindKn, float FromDeg, float InHemisphere)
{
	// ~3 % of the wind (Ekman drift plus the waves' Stokes drift), 30 degrees off downwind: the Earth's rotation turns moving
	// water to the right in the northern hemisphere (Trondheim, where the Gunnerus works, is at 63 N), to the left in the
	// southern (the Brazilian basins).
	const double To = FMath::DegreesToRadians(double(FromDeg) + 180.0 + 30.0 * InHemisphere);
	return FVector2D(FMath::Cos(To), FMath::Sin(To)) * (0.03 * WindKn);
}

void FDynamicWeather::SwellAt(double Time, float& OutHs, float& OutTp, float& OutFromDeg) const
{
	// The starting swell plus each front's: it arrives ~5 minutes before the front's wind and lingers ~5 minutes after.
	// Energies add (Hs^2); the period and the direction are the energy-weighted average.
	double Energy = Base.SwellHeight * Base.SwellHeight;
	double PeriodSum = Energy * Base.SwellPeriod;
	FVector2D Dir = FVector2D(FMath::Cos(FMath::DegreesToRadians(Base.SwellFromDeg)), FMath::Sin(FMath::DegreesToRadians(Base.SwellFromDeg))) * Energy;
	for (const FFront& F : Fronts)
	{
		const double Bumped = F.SwellHs * FMath::Sqrt(Bump((Time - (F.Start - 300.0)) / (F.Duration + 600.0)));
		const double E = Bumped * Bumped;
		if (E <= 0.0)
		{
			continue;
		}
		Energy += E;
		PeriodSum += E * F.SwellTp;
		Dir += FVector2D(FMath::Cos(FMath::DegreesToRadians(F.SwellFromDeg)), FMath::Sin(FMath::DegreesToRadians(F.SwellFromDeg))) * E;
	}
	OutHs = float(FMath::Sqrt(Energy));
	OutTp = Energy > 1.0e-6 ? float(PeriodSum / Energy) : Base.SwellPeriod;
	OutFromDeg = Energy > 1.0e-6 ? float(FMath::Fmod(FMath::RadiansToDegrees(FMath::Atan2(Dir.Y, Dir.X)) + 360.0, 360.0)) : Base.SwellFromDeg;
}

float FDynamicWeather::GustinessAt(double Time) const
{
	// Squalls along the front: the gusts get stronger while it passes (0.1 -> up to ~0.22).
	double G = Base.Gustiness;
	for (const FFront& F : Fronts)
	{
		G += 0.12 * Bump((Time - F.Start) / F.Duration);
	}
	return float(FMath::Clamp(G, 0.05, 0.3));
}

float FDynamicWeather::WindAt(double Time) const
{
	double Wind = Base.WindSpeedKn;
	for (const FFront& F : Fronts)
	{
		Wind += F.PeakKn * Bump((Time - F.Start) / F.Duration);
	}
	return float(FMath::Max(Wind, 0.0));
}

float FDynamicWeather::FromAt(double Time) const
{
	double From = Base.WindFromDeg;
	for (const FFront& F : Fronts)
	{
		const double X = FMath::Clamp((Time - F.Start) / F.Duration, 0.0, 1.0);
		From += F.VeerDeg * X * X * (3.0 - 2.0 * X);	// turns while the front passes, then stays
	}
	return float(FMath::Fmod(FMath::Fmod(From, 360.0) + 360.0, 360.0));
}

float FDynamicWeather::CloudAt(double Time) const
{
	// A little cloud in a fresh breeze; each front brings its own cover, arriving a couple of minutes before its wind.
	double Cloud = 0.1 + 0.25 * FMath::Clamp((Base.WindSpeedKn - 8.0) / 20.0, 0.0, 1.0);
	for (const FFront& F : Fronts)
	{
		Cloud += 0.85 * FMath::Sqrt(Bump((Time - (F.Start - 120.0)) / (F.Duration + 240.0)));
	}
	return float(FMath::Clamp(Cloud, 0.0, 1.0));
}

void FDynamicWeather::SeaForWind(float WindKn, float& OutHs, float& OutTp)
{
	const int32 N = UE_ARRAY_COUNT(SeaTable);
	if (WindKn <= SeaTable[0].WindKn)
	{
		OutHs = SeaTable[0].Hs;
		OutTp = SeaTable[0].Tp;
		return;
	}
	for (int32 i = 1; i < N; ++i)
	{
		if (WindKn <= SeaTable[i].WindKn)
		{
			const float A = (WindKn - SeaTable[i - 1].WindKn) / (SeaTable[i].WindKn - SeaTable[i - 1].WindKn);
			OutHs = FMath::Lerp(SeaTable[i - 1].Hs, SeaTable[i].Hs, A);
			OutTp = FMath::Lerp(SeaTable[i - 1].Tp, SeaTable[i].Tp, A);
			return;
		}
	}
	OutHs = SeaTable[N - 1].Hs;
	OutTp = SeaTable[N - 1].Tp;
}

float FDynamicWeather::PeriodForHeight(float Hs)
{
	const int32 N = UE_ARRAY_COUNT(SeaTable);
	if (Hs <= SeaTable[0].Hs)
	{
		return SeaTable[0].Tp;
	}
	for (int32 i = 1; i < N; ++i)
	{
		if (Hs <= SeaTable[i].Hs)
		{
			return FMath::Lerp(SeaTable[i - 1].Tp, SeaTable[i].Tp, (Hs - SeaTable[i - 1].Hs) / (SeaTable[i].Hs - SeaTable[i - 1].Hs));
		}
	}
	return SeaTable[N - 1].Tp;
}

void FDynamicWeather::Grow(FState& InOut, double ToTime) const
{
	// First-order growth toward the sea (and the drift) the wind would build, evaluated at each step's wind: exact for a
	// constant target over the step (exp), so the result doesn't depend on the step size in a steady wind.
	const double KeepSea = FMath::Exp(-StepSeconds / GrowthSeconds);
	const double KeepDrift = FMath::Exp(-StepSeconds / DriftSeconds);
	while (InOut.Time + StepSeconds <= ToTime)
	{
		InOut.Time += StepSeconds;
		const float Wind = WindAt(InOut.Time);
		float Target = 0.0f, Tp = 0.0f;
		SeaForWind(Wind, Target, Tp);
		InOut.Hs = float(Target + (InOut.Hs - Target) * KeepSea);
		const FVector2D DriftTarget = DriftForWind(Wind, FromAt(InOut.Time), Hemisphere);
		InOut.Drift = DriftTarget + (InOut.Drift - DriftTarget) * KeepDrift;
	}
}

FWeatherSample FDynamicWeather::Sample(double Time, const FState& At) const
{
	FWeatherSample S;
	S.WindKn = WindAt(Time);
	S.WindFromDeg = FromAt(Time);
	float Target = 0.0f, Tp = 0.0f;
	SeaForWind(S.WindKn, Target, Tp);
	S.Hs = float(Target + (At.Hs - Target) * FMath::Exp(-(Time - At.Time) / GrowthSeconds));	// the part step
	S.Tp = PeriodForHeight(S.Hs);
	S.Cloud = CloudAt(Time);
	SwellAt(Time, S.SwellHs, S.SwellTp, S.SwellFromDeg);
	S.HsTotal = FMath::Sqrt(S.Hs * S.Hs + S.SwellHs * S.SwellHs);	// energies add
	S.Gustiness = GustinessAt(Time);
	const FVector2D DriftTarget = DriftForWind(S.WindKn, S.WindFromDeg, Hemisphere);
	const FVector2D Drift = DriftTarget + (At.Drift - DriftTarget) * FMath::Exp(-(Time - At.Time) / DriftSeconds);
	S.DriftKn = float(Drift.Size());
	S.DriftToDeg = float(FMath::Fmod(FMath::RadiansToDegrees(FMath::Atan2(Drift.Y, Drift.X)) + 360.0, 360.0));
	return S;
}

FWeatherSample FDynamicWeather::Evaluate(double Time)
{
	if (Time < State.Time)
	{
		// The clock went back (a client resynchronising): grow again from the start.
		State.Time = StartTime;
		State.Hs = Base.SignificantWaveHeight;
		State.Drift = DriftForWind(WindAt(StartTime), FromAt(StartTime), Hemisphere);
	}
	Grow(State, Time);
	LastTime = Time;
	return Sample(Time, State);
}

FWeatherSample FDynamicWeather::Forecast(double SecondsAhead) const
{
	FState Ahead = State;
	Grow(Ahead, LastTime + SecondsAhead);
	return Sample(LastTime + SecondsAhead, Ahead);
}

FSeaState FDynamicWeather::ToSeaState(const FWeatherSample& Sample) const
{
	FSeaState Out = Base;
	Out.SignificantWaveHeight = Sample.Hs;
	Out.PeakPeriod = Sample.Tp;
	Out.PeakEnhancement = 0.0f;	// automatic gamma from Hs and Tp
	Out.WindSpeedKn = Sample.WindKn;
	Out.WindFromDeg = Sample.WindFromDeg;
	Out.SwellHeight = Sample.SwellHs;
	Out.SwellPeriod = FMath::Clamp(Sample.SwellTp, 5.0f, 20.0f);
	Out.SwellFromDeg = Sample.SwellFromDeg;
	Out.Gustiness = Sample.Gustiness;
	return Out;
}
