// MaritimeSim - irregular sea from a wave spectrum (JONSWAP), and the wind field.
//
// A real sea is not a few regular waves: it is the sum of many waves of different periods and directions with
// random phases, which is why waves come in groups and no two are alike. Oceanography describes it with a
// SPECTRUM: how the wave energy is spread over the frequencies. Forecasts give its two key numbers, Hs and Tp.
// Here the spectrum is cut into slices of equal energy; each slice becomes one Gerstner wave (FOceanWave).
//
// Reference: DNV-RP-C205 "Environmental conditions and environmental loads", sections 2 (wind) and 3 (waves).

#pragma once

#include "CoreMinimal.h"
#include "Environment/OceanTypes.h"

namespace MaritimeSea
{
	/**
	 * JONSWAP spectral density S(w) (m^2 s / rad) at angular frequency w (rad/s), DNV-RP-C205 3.5.5:
	 *   S_PM(w) = 5/16 Hs^2 wp^4 w^-5 exp(-5/4 (w/wp)^-4)            (Pierson-Moskowitz: fully developed sea)
	 *   S_J(w)  = (1 - 0.287 ln gamma) S_PM(w) gamma^exp(-0.5 ((w - wp) / (sigma wp))^2)
	 * with sigma = 0.07 below the peak and 0.09 above. JONSWAP = "Joint North Sea Wave Project" (1973): a sea
	 * still growing under the wind has a sharper peak than a fully developed one; gamma sets how sharp.
	 */
	MARITIMESIM_API double Jonswap(double Omega, double Hs, double Tp, double Gamma);

	/** Peak enhancement gamma for an Hs/Tp pair when none is given (DNV-RP-C205 3.5.5.5). */
	MARITIMESIM_API double DefaultGamma(double Hs, double Tp);

	/** Gamma in use for a sea state (its own value, or the automatic one). */
	MARITIMESIM_API double GetGamma(const FSeaState& Sea);

	/**
	 * The Gerstner waves for a sea state: wind sea then swell. Deterministic for a given sea state (seeded), so
	 * every machine in a multiplayer session builds exactly the same sea from the same replicated settings.
	 * Their variance sum(A^2/2) is scaled to the requested Hs exactly: Hs = 4 sqrt(m0).
	 */
	MARITIMESIM_API void BuildWaves(const FSeaState& Sea, TArray<FOceanWave>& OutWaves);

	/**
	 * Gust factor at a time (1 = mean wind): a few slow oscillations (8 s to 2 min) with random phases, sized
	 * so their standard deviation is the sea state's Gustiness. A stand-in for a real wind spectrum (DNV uses the
	 * Froya spectrum offshore) that is cheap, smooth and the same on every machine for the same time.
	 */
	MARITIMESIM_API double GustFactor(const FSeaState& Sea, double Time);

	/** Mean wind speed at a height above the sea from the 10 m value: U(z) = U10 (z / 10)^0.12 (DNV-RP-C205 2.3.2). */
	MARITIMESIM_API double WindAtHeight(double U10, double HeightM);
}
