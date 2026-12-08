// MaritimeSim - the sea surface, shared by physics and visuals.

#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "Environment/OceanTypes.h"
#include "Environment/DynamicWeather.h"
#include "OceanSubsystem.generated.h"

class USpotLightComponent;

/**
 * Single source of truth for the sea surface.
 *
 * Buoyancy (physics) and the ocean mesh (visuals) both ask this object where the water is, so what is drawn
 * is exactly what the hulls feel. If each of them had its own copy of the wave formula, they would drift
 * apart the first time someone changed one and not the other.
 *
 * Why a World Subsystem:
 *  - the engine creates one per world (level) and destroys it with the world, so there is no global
 *    variable to reset between play sessions;
 *  - anything can reach it without holding a reference: GetWorld()->GetSubsystem<UOceanSubsystem>();
 *  - the sea exists even if no ocean actor was placed (Initialize sets a default sea).
 *
 * Units: positions in cm (engine units), time in seconds, wave settings in meters (FOceanWave).
 *
 * MARITIMESIM_API exports the class from this module so other modules (e.g. tests) can use it.
 */
UCLASS()
class MARITIMESIM_API UOceanSubsystem : public UWorldSubsystem
{
	GENERATED_BODY()

public:
	/** Called by the engine when the world is created. */
	virtual void Initialize(FSubsystemCollectionBase& Collection) override;

	// UFUNCTION flags used here:
	//   BlueprintCallable - shows up as a node with an execution pin (it changes something)
	//   BlueprintPure     - node without execution pin (only reads, no side effects)

	/** Replaces the waves that make up the sea surface. */
	UFUNCTION(BlueprintCallable, Category = "Ocean")
	void SetWaves(const TArray<FOceanWave>& InWaves);

	UFUNCTION(BlueprintPure, Category = "Ocean")
	const TArray<FOceanWave>& GetWaves() const { return Waves; }

	/** World Z (cm) of the calm sea. */
	UFUNCTION(BlueprintCallable, Category = "Ocean")
	void SetSeaLevel(float InSeaLevel) { SeaLevel = InSeaLevel; }

	UFUNCTION(BlueprintPure, Category = "Ocean")
	float GetSeaLevel() const { return SeaLevel; }

	/**
	 * Simulation time used by the waves (seconds). Uses the world clock, so the sea stops when the game is
	 * paused and follows time dilation (slow motion) like the rest of the simulation.
	 */
	double GetOceanTime() const;

	/** Water surface height (world Z, cm) straight above or below a world location, now. */
	UFUNCTION(BlueprintPure, Category = "Ocean")
	float GetWaterHeight(const FVector& WorldLocation) const;

	/** Water surface height (world Z, cm) at a world XY position and a given time. */
	float GetWaterHeightAt(const FVector2D& WorldXY, double Time) const;

	/**
	 * The wave elevation as the water at a depth feels it (world Z, cm): each wave's height shrunk by exp(-k d),
	 * the way its pressure fades with depth (linear wave theory). A hull is pushed up by the pressure on its
	 * bottom, not by the surface it can see, so it "feels" short waves much less than long ones: the SMITH EFFECT
	 * (W. E. Smith, 1883). At 2.7 m depth a 60 m wave still pushes with 75 % of its height, a 15 m wave with 32 %.
	 */
	float GetPressureHeightAt(const FVector2D& WorldXY, double DepthCm, double Time) const;

	/**
	 * Where the bit of water that rests at RestXY (cm) has moved to at Time: horizontal shift in X/Y and
	 * height above sea level in Z, all in cm.
	 *
	 * Note the question this answers: "where did the water from RestXY go", not "what is the height at XY".
	 * Gerstner water moves sideways too, so those are different points. GetWaterHeightAt answers the second.
	 */
	FVector GetDisplacement(const FVector2D& RestXY, double Time) const;

	/**
	 * Velocity of the water itself (cm/s) at a world location, from the waves: in a wave, water particles move
	 * in circles (forward on the crest, back in the trough), and the circles shrink with depth. Hull drag uses
	 * the hull's speed RELATIVE to this, so waves push floating things around and make them drift.
	 * Includes the ocean current (GetCurrentVelocity).
	 */
	FVector GetWaterVelocity(const FVector& WorldLocation, double Time) const;

	/** The ocean current (see FOceanCurrent), set by AOceanSurface. */
	void SetCurrent(const FOceanCurrent& InCurrent) { Current = InCurrent; }
	const FOceanCurrent& GetCurrent() const { return Current; }

	/**
	 * Current velocity at a point (cm/s, horizontal): tidal profile (1/7 power law over the local water depth,
	 * reversing with the tide) plus the wind drift of the top 50 m. Part of GetWaterVelocity.
	 */
	FVector GetCurrentVelocity(const FVector& WorldLocation, double Time) const;

	/**
	 * Weather: the sea state and wind (see FSeaState). With bBuildWaves the waves are generated from its
	 * spectrum (JONSWAP wind sea + swell); without, the waves set by SetWaves stay and only the wind is used.
	 */
	void SetSeaState(const FSeaState& InSea, bool bBuildWaves, double BlendSeconds = 0.0);

	/**
	 * Replaces the waves gradually: over Seconds the old set fades out and the new one fades in, with the energy (the
	 * sum of A^2) carried across, so a changing sea never jumps. Used by the dynamic weather (AOceanSurface).
	 */
	void BlendToWaves(const TArray<FOceanWave>& InWaves, double Seconds);

	/** Only the wind (no new waves): the dynamic weather moves it every frame, the waves follow in steps. */
	void SetWind(float SpeedKn, float FromDeg) { Sea.WindSpeedKn = SpeedKn; Sea.WindFromDeg = FromDeg; }

	/** Advances a wave blend in progress; the ocean actor calls it every frame. */
	void TickBlend();
	const FSeaState& GetSeaState() const { return Sea; }

	/**
	 * Dynamic weather (AOceanSurface): the next 30 minutes, one sample a minute, [0] = in 1 minute. Empty while the
	 * weather is steady. The LARS uses it for its forecast (when the weather window closes).
	 */
	TArray<FWeatherSample> WeatherOutlook;
	/** Minutes between the outlook's samples: 1 for the changing weather, 10 for the real forecast (five hours ahead). */
	int32 OutlookStepMinutes = 1;

	/** True when the waves come from the sea state's spectrum (false = a hand-made list of waves). */
	bool IsSpectralSea() const { return bSpectralSea; }

	/**
	 * Wind velocity (cm/s, horizontal, the way the air moves) at a point and time: mean wind with the offshore
	 * height profile, times the gusts. Zero below the sea surface.
	 */
	FVector GetWindVelocity(const FVector& WorldLocation, double Time) const;

	/** Mean wind (kn) at 10 m: the number a forecast and a weather limit use. */
	float GetMeanWindKn() const { return Sea.WindSpeedKn; }

	/** Wind at 10 m right now, with the gust (kn): what the ship's anemometer reads. */
	float GetWindNowKn() const;

	/**
	 * Significant wave height Hs (m): the standard single number for "how rough is the sea", the one in
	 * forecasts, buoy reports and the weather limits of offshore operations. Statistically it is the mean of the
	 * highest third of the waves (about what an experienced observer would estimate by eye).
	 * From the wave components: Hs = 4 * sqrt(m0), with m0 = sum(A^2 / 2) the variance of the surface.
	 */
	UFUNCTION(BlueprintPure, Category = "Ocean")
	float GetSignificantWaveHeight() const;

	/**
	 * Underwater floodlights (ROV lamps). Unreal lights only light surfaces; the glow of their beams in the water
	 * itself (light scattered back by the water and particles) is added by the underwater post-process, which
	 * reads the lights registered here.
	 */
	void RegisterWaterLight(USpotLightComponent* Light);

	/** The registered lights that still exist. */
	void GetWaterLights(TArray<USpotLightComponent*>& OutLights) const;

	/** Bubble and silt pools (UWaterParticlesComponent) register here, so the water's look can tell how murky it is. */
	void RegisterWaterParticles(class UWaterParticlesComponent* Particles);

	/** Stirred-up silt specks within a radius (cm) of a point, from every pool on this machine. */
	int32 CountSiltNear(const FVector& At, double RadiusCm) const;

private:
	/**
	 * A wave converted to engine units, with everything the formula needs computed once.
	 * GetDisplacement runs thousands of times per frame (every mesh vertex, every buoyancy probe), so
	 * conversions, square roots and the direction vector are done in RebuildTerms instead of in there.
	 */
	struct FWaveTerms
	{
		FVector2D Direction;	// unit vector the wave travels toward
		double K;				// wave number, radians per cm (2*pi / wavelength)
		double Omega;			// angular speed, radians per second
		double Amplitude;		// cm
		double Q;				// how far water is pulled toward the crest (from Steepness)
		double Phase;			// radians
	};

	void RebuildTerms();

	// UPROPERTY() with no flags: not shown in the editor, but known to the engine (garbage collection,
	// debugging tools). Good habit for any member that holds engine types.
	UPROPERTY()
	TArray<FOceanWave> Waves;

	// Plain C++ member (no UPROPERTY): derived data, rebuilt from Waves whenever they change.
	TArray<FWaveTerms> Terms;

	// A blend in progress (BlendToWaves): the old waves, fading out while Waves fades in. Weight = share of the new set.
	UPROPERTY()
	TArray<FOceanWave> FadeFromWaves;
	double FadeStart = 0.0;
	double FadeSeconds = 0.0;
	double FadeWeight = 1.0;

	float SeaLevel = 0.0f;

	UPROPERTY()
	FOceanCurrent Current = FOceanCurrent::ForPreset(ECurrentPreset::None);

	UPROPERTY()
	FSeaState Sea;

	bool bSpectralSea = false;

	mutable TWeakObjectPtr<class ASeabed> CachedSeabed;
	mutable bool bSeabedSearched = false;

	// Weak: a light may be destroyed with its vehicle; the subsystem must not keep it alive.
	TArray<TWeakObjectPtr<USpotLightComponent>> WaterLights;
	TArray<TWeakObjectPtr<class UWaterParticlesComponent>> WaterParticles;
};
