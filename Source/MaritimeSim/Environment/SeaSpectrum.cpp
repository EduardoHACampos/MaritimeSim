// MaritimeSim - irregular sea from a wave spectrum (JONSWAP), and the wind field.

#include "Environment/SeaSpectrum.h"
#include "Math/RandomStream.h"

namespace
{
	constexpr double Gravity = 9.81;	// m/s^2

	/** Inverts a cumulative table: the x where Cum reaches Target (linear between the samples). */
	double InvertCumulative(const TArray<double>& X, const TArray<double>& Cum, double Target)
	{
		for (int32 i = 1; i < Cum.Num(); ++i)
		{
			if (Cum[i] >= Target)
			{
				const double Span = Cum[i] - Cum[i - 1];
				const double T = Span > 0.0 ? (Target - Cum[i - 1]) / Span : 0.0;
				return FMath::Lerp(X[i - 1], X[i], T);
			}
		}
		return X.Last();
	}

	/**
	 * Adds one wave system (wind sea or swell) as N Gerstner waves of EQUAL ENERGY:
	 *  - frequencies: the spectrum is cut into N slices holding the same energy and each wave sits in the middle
	 *    of its slice, so the waves crowd around the peak where the energy is (no wasted components in the
	 *    tails) and their frequencies are uneven, so the pattern never visibly repeats;
	 *  - directions: one per wave, from the cos^n spreading, spread evenly over the distribution (stratified)
	 *    and shuffled so direction and frequency aren't linked. One direction per frequency avoids the fixed
	 *    "checkerboard" a grid of crossing waves would make;
	 *  - phases: random.
	 */
	void AddWaveSystem(TArray<FOceanWave>& Out, FRandomStream& Rand, double Hs, double Tp, double Gamma, double TowardDeg,
		double Spreading, int32 Count, double LowFactor, double HighFactor, double OmegaCut, float Steepness)
	{
		if (Hs <= 0.001 || Count <= 0 || Tp <= 0.0)
		{
			return;
		}
		const double Wp = UE_DOUBLE_TWO_PI / Tp;
		const double WHigh = FMath::Min(HighFactor * Wp, OmegaCut);
		const double WLow = FMath::Min(LowFactor * Wp, WHigh / 1.1);	// a peak shorter than the grid can draw: keep a band below the cut

		// Cumulative energy over frequency (trapezoids on a fine grid).
		constexpr int32 Steps = 400;
		TArray<double> Omega, Energy;
		Omega.SetNum(Steps + 1);
		Energy.SetNum(Steps + 1);
		double Previous = 0.0;
		for (int32 i = 0; i <= Steps; ++i)
		{
			Omega[i] = FMath::Lerp(WLow, WHigh, double(i) / Steps);
			const double S = MaritimeSea::Jonswap(Omega[i], Hs, Tp, Gamma);
			Energy[i] = i == 0 ? 0.0 : Energy[i - 1] + 0.5 * (S + Previous) * (Omega[i] - Omega[i - 1]);
			Previous = S;
		}
		if (Energy.Last() <= 0.0)
		{
			return;
		}

		// Cumulative directional spreading D(theta) ~ cos^n(theta) over -90..+90 deg around the mean direction.
		constexpr int32 DirSteps = 180;
		TArray<double> Angle, Spread;
		Angle.SetNum(DirSteps + 1);
		Spread.SetNum(DirSteps + 1);
		for (int32 i = 0; i <= DirSteps; ++i)
		{
			Angle[i] = -90.0 + 180.0 * i / DirSteps;
			const double D = FMath::Pow(FMath::Max(FMath::Cos(FMath::DegreesToRadians(Angle[i])), 0.0), Spreading);
			Spread[i] = i == 0 ? 0.0 : Spread[i - 1] + D;
		}

		// Shuffled direction slots (Fisher-Yates with the seeded stream).
		TArray<int32> Slot;
		for (int32 i = 0; i < Count; ++i)
		{
			Slot.Add(i);
		}
		for (int32 i = Count - 1; i > 0; --i)
		{
			Slot.Swap(i, Rand.RandRange(0, i));
		}

		// Equal energy: each wave carries m0 / N, and a wave of amplitude A carries A^2 / 2. m0 = (Hs / 4)^2.
		const double M0 = FMath::Square(Hs / 4.0);
		const double Amplitude = FMath::Sqrt(2.0 * M0 / Count);
		for (int32 k = 0; k < Count; ++k)
		{
			const double W = InvertCumulative(Omega, Energy, (k + 0.5) / Count * Energy.Last());
			const double Offset = InvertCumulative(Angle, Spread, (Slot[k] + 0.5) / Count * Spread.Last());
			FOceanWave Wave;
			Wave.Amplitude = Amplitude;
			Wave.Wavelength = UE_DOUBLE_TWO_PI * Gravity / (W * W);	// deep water: w^2 = g k
			Wave.DirectionDeg = FRotator::NormalizeAxis(TowardDeg + Offset);
			Wave.Steepness = Steepness;
			Wave.PhaseDeg = Rand.FRandRange(0.0f, 360.0f);
			Out.Add(Wave);
		}
	}
}

double MaritimeSea::Jonswap(double Omega, double Hs, double Tp, double Gamma)
{
	if (Omega <= 0.0 || Tp <= 0.0)
	{
		return 0.0;
	}
	const double Wp = UE_DOUBLE_TWO_PI / Tp;
	const double R = Omega / Wp;
	const double PiersonMoskowitz = 5.0 / 16.0 * Hs * Hs * FMath::Pow(Wp, 4.0) * FMath::Pow(Omega, -5.0) * FMath::Exp(-1.25 * FMath::Pow(R, -4.0));
	const double Sigma = Omega <= Wp ? 0.07 : 0.09;
	const double PeakShape = FMath::Exp(-0.5 * FMath::Square((Omega - Wp) / (Sigma * Wp)));
	return (1.0 - 0.287 * FMath::Loge(Gamma)) * PiersonMoskowitz * FMath::Pow(Gamma, PeakShape);
}

double MaritimeSea::DefaultGamma(double Hs, double Tp)
{
	if (Hs <= 0.0)
	{
		return 1.0;
	}
	// Steep, young seas (short Tp for their height) have a sharp peak; long-period seas are fully developed.
	const double Phi = Tp / FMath::Sqrt(Hs);
	return Phi <= 3.6 ? 5.0 : Phi < 5.0 ? FMath::Exp(5.75 - 1.15 * Phi) : 1.0;
}

double MaritimeSea::GetGamma(const FSeaState& Sea)
{
	return Sea.PeakEnhancement >= 1.0f ? double(Sea.PeakEnhancement) : DefaultGamma(Sea.SignificantWaveHeight, Sea.PeakPeriod);
}

void MaritimeSea::BuildWaves(const FSeaState& Sea, TArray<FOceanWave>& OutWaves)
{
	OutWaves.Reset();
	FRandomStream Rand(Sea.Seed);
	const double OmegaCut = FMath::Sqrt(Gravity * UE_DOUBLE_TWO_PI / FMath::Max(double(Sea.MinWavelength), 1.0));

	// Wind sea: travels the way the wind blows (from WindFromDeg toward the opposite side), 0.6 to 3.5 x wp.
	AddWaveSystem(OutWaves, Rand, Sea.SignificantWaveHeight, Sea.PeakPeriod, GetGamma(Sea), Sea.WindFromDeg + 180.0,
		Sea.SpreadingExponent, Sea.WindSeaComponents, 0.6, 3.5, OmegaCut, Sea.Steepness);

	// Swell: narrow in frequency (gamma 6) and direction (cos^16, ~ +-25 deg), long crests from far away.
	AddWaveSystem(OutWaves, Rand, Sea.SwellHeight, Sea.SwellPeriod, 6.0, Sea.SwellFromDeg + 180.0,
		16.0, Sea.SwellComponents, 0.85, 1.3, OmegaCut, Sea.Steepness);
}

double MaritimeSea::GustFactor(const FSeaState& Sea, double Time)
{
	if (Sea.Gustiness <= 0.0f)
	{
		return 1.0;
	}
	// Periods from 2 min down to 8 s; amplitudes ~ f^(-1/3), the slope of a wind spectrum's energy per octave
	// (S(f) ~ f^(-5/3), Kolmogorov) sampled at log-spaced frequencies.
	static const double Periods[] = { 120.0, 70.0, 40.0, 24.0, 14.0, 8.0 };
	FRandomStream Rand(Sea.Seed * 31 + 5);
	double Sum = 0.0, Variance = 0.0;
	for (const double P : Periods)
	{
		const double Weight = FMath::Pow(1.0 / P, -1.0 / 3.0);
		Sum += Weight * FMath::Sin(UE_DOUBLE_TWO_PI * Time / P + Rand.FRandRange(0.0f, UE_TWO_PI));
		Variance += 0.5 * Weight * Weight;
	}
	return FMath::Max(1.0 + Sea.Gustiness * Sum / FMath::Sqrt(Variance), 0.0);
}

double MaritimeSea::WindAtHeight(double U10, double HeightM)
{
	return U10 * FMath::Pow(FMath::Max(HeightM, 1.0) / 10.0, 0.12);
}
