// MaritimeSim - the sea surface, shared by physics and visuals.
//
// Wave model: sum of Gerstner (trochoidal) waves.
//
// A plain sine wave only moves water up and down, which looks like jelly: round crests and round troughs.
// In a Gerstner wave every bit of water moves in a circle (up, forward, down, back). Points bunch up at the
// crest and spread out in the trough, giving sharp crests and wide troughs, which is how real ocean waves
// look (linear wave theory). Several waves with different sizes and directions are added together.
//
// For each wave, with D = travel direction, k = wave number, w = angular speed, P = rest position:
//     theta      = k * dot(D, P) - w * t + phase
//     horizontal = Q * A * D * cos(theta)
//     vertical   = A * sin(theta)
//
// Reference: Tessendorf, "Simulating Ocean Water" (2001); GPU Gems 1, chapter 1 "Effective Water Simulation
// from Physical Models".

#include "Environment/OceanSubsystem.h"
#include "Engine/World.h"
#include "Network/MaritimeNetClock.h"
#include "Environment/Seabed.h"
#include "Environment/SeaSpectrum.h"
#include "Environment/WaterParticlesComponent.h"
#include "EngineUtils.h"
#include "Components/SpotLightComponent.h"

// Anonymous namespace: these names are visible only inside this .cpp file (internal constants).
namespace
{
	constexpr double Gravity = 9.81;		// m/s^2
	constexpr double CmPerMeter = 100.0;	// Unreal works in centimeters

	// GetWaterHeightAt inverts the horizontal motion by repeated guessing. Each round shrinks the error a lot,
	// so 4 rounds is plenty as long as the steepness doesn't fold the surface over.
	constexpr int32 HeightSolveIterations = 4;
}

void UOceanSubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
	Super::Initialize(Collection);	// always let the parent class run its own setup first

	// A default sea, so anything that floats works even before an ocean actor configures the weather:
	// slight sea state (Hs ~0.9 m) from the JONSWAP spectrum, same as AOceanSurface's default.
	SetSeaState(FSeaState::ForPreset(ESeaStatePreset::Slight), true);
}

void UOceanSubsystem::SetWaves(const TArray<FOceanWave>& InWaves)
{
	Waves = InWaves;
	FadeFromWaves.Reset();	// a plain set: no blend
	FadeSeconds = 0.0;
	FadeWeight = 1.0;
	RebuildTerms();	// keep the precomputed terms in sync with the settings
}

void UOceanSubsystem::BlendToWaves(const TArray<FOceanWave>& InWaves, double Seconds)
{
	if (Seconds <= 0.0 || Waves.Num() == 0)
	{
		SetWaves(InWaves);
		return;
	}
	// The set on screen now fades out (if a blend was still running, its new set is what mostly shows: take that).
	FadeFromWaves = Waves;
	Waves = InWaves;
	FadeStart = GetOceanTime();
	FadeSeconds = Seconds;
	FadeWeight = 0.0;
	RebuildTerms();
}

void UOceanSubsystem::TickBlend()
{
	if (FadeSeconds <= 0.0)
	{
		return;
	}
	const double X = FMath::Clamp((GetOceanTime() - FadeStart) / FadeSeconds, 0.0, 1.0);
	FadeWeight = X * X * (3.0 - 2.0 * X);	// smoothstep: no kink at either end
	if (X >= 1.0)
	{
		FadeSeconds = 0.0;
		FadeWeight = 1.0;
		FadeFromWaves.Reset();
	}
	RebuildTerms();
}

void UOceanSubsystem::RebuildTerms()
{
	Terms.Reset(Waves.Num() + FadeFromWaves.Num());	// empties the array but keeps the memory, avoids a reallocation

	// Each set of waves with its own weight. Amplitudes scale with the square root of the weight, so the energy (A^2)
	// of the two sets adds up to a constant through a blend (the sets are unrelated waves, their energies add). The
	// horizontal "bunching" scales with the amplitude too: a fading wave fades completely.
	auto AddSet = [this](const TArray<FOceanWave>& Set, double Weight)
	{
		const int32 Count = FMath::Max(Set.Num(), 1);
		const double Scale = FMath::Sqrt(FMath::Max(Weight, 0.0));
		for (const FOceanWave& Wave : Set)
		{
			// A flat or zero-length wave adds nothing and would divide by zero below.
			if (Wave.Amplitude <= 0.0f || Wave.Wavelength <= 0.0f || Scale <= 0.0)
			{
				continue;
			}

			FWaveTerms T;
			const double DirRad = FMath::DegreesToRadians(Wave.DirectionDeg);
			T.Direction = FVector2D(FMath::Cos(DirRad), FMath::Sin(DirRad));

			// Deep-water dispersion relation: w^2 = g * k. Computed in meters because g is in m/s^2.
			// Consequence: speed = w / k = sqrt(g * wavelength / 2pi), so a 60 m wave runs at ~9.7 m/s and a
			// 17 m wave at ~5.2 m/s. Wave speed is physics, not a tuning knob.
			const double KMeters = UE_DOUBLE_TWO_PI / Wave.Wavelength;
			T.Omega = FMath::Sqrt(Gravity * KMeters);

			// Everything else in cm, to work directly with engine positions.
			T.K = KMeters / CmPerMeter;
			const double FullAmplitude = Wave.Amplitude * CmPerMeter;
			T.Amplitude = FullAmplitude * Scale;
			T.Phase = FMath::DegreesToRadians(Wave.PhaseDeg);

			// Q * k * A = how far the circles bunch up. If the sum over all waves passes 1, the surface loops over
			// itself at the crest. Dividing by the wave count keeps Steepness = 1 at that limit for the whole sea.
			T.Q = Wave.Steepness / (T.K * FullAmplitude * Count);

			Terms.Add(T);
		}
	};
	AddSet(Waves, FadeWeight);
	if (FadeWeight < 1.0)
	{
		AddSet(FadeFromWaves, 1.0 - FadeWeight);
	}
}

double UOceanSubsystem::GetOceanTime() const
{
	// GetWorld() can be null very early or very late in the subsystem's life; never assume it is valid.
	const UWorld* World = GetWorld();
	if (World && World->GetNetMode() == NM_Client)
	{
		// Multiplayer client: the server's clock, at the same slightly delayed moment the vehicles are shown at,
		// so everybody sees the same waves and the ships sit on them (see UMaritimeNetClock).
		if (const UMaritimeNetClock* Clock = World->GetSubsystem<UMaritimeNetClock>())
		{
			return Clock->GetRenderTime();
		}
	}
	return World ? World->GetTimeSeconds() : 0.0;
}

FVector UOceanSubsystem::GetDisplacement(const FVector2D& RestXY, double Time) const
{
	FVector Result = FVector::ZeroVector;

	for (const FWaveTerms& T : Terms)
	{
		// Where this point is in the wave cycle (radians). dot(D, P) = distance along the travel direction.
		const double Theta = T.K * FVector2D::DotProduct(T.Direction, RestXY) - T.Omega * Time + T.Phase;

		double Sin, Cos;
		FMath::SinCos(&Sin, &Cos, Theta);	// computes both at once, cheaper than calling Sin and Cos

		// Circular motion: back and forth along the travel direction, and up and down.
		Result.X += T.Q * T.Amplitude * T.Direction.X * Cos;
		Result.Y += T.Q * T.Amplitude * T.Direction.Y * Cos;
		Result.Z += T.Amplitude * Sin;
	}

	return Result;
}

float UOceanSubsystem::GetSignificantWaveHeight() const
{
	double M0 = 0.0;	// variance of the sea surface, m^2 (during a blend, each set by its share)
	for (const FOceanWave& Wave : Waves)
	{
		M0 += 0.5 * Wave.Amplitude * Wave.Amplitude * FadeWeight;
	}
	for (const FOceanWave& Wave : FadeFromWaves)
	{
		M0 += 0.5 * Wave.Amplitude * Wave.Amplitude * (1.0 - FadeWeight);
	}
	return 4.0 * FMath::Sqrt(M0);
}

void UOceanSubsystem::SetSeaState(const FSeaState& InSea, bool bBuildWaves, double BlendSeconds)
{
	Sea = InSea;
	bSpectralSea = bBuildWaves;
	if (bBuildWaves)
	{
		TArray<FOceanWave> Generated;
		MaritimeSea::BuildWaves(Sea, Generated);
		BlendToWaves(Generated, BlendSeconds);
	}
}

FVector UOceanSubsystem::GetWindVelocity(const FVector& WorldLocation, double Time) const
{
	const double Height = (WorldLocation.Z - SeaLevel) / CmPerMeter;
	if (Height < 0.0 || Sea.WindSpeedKn <= 0.0f)
	{
		return FVector::ZeroVector;
	}
	constexpr double KnotToCmS = 51.444;
	const double Speed = MaritimeSea::WindAtHeight(Sea.WindSpeedKn * KnotToCmS, Height) * MaritimeSea::GustFactor(Sea, Time);
	return FRotator(0.0, Sea.WindFromDeg + 180.0, 0.0).Vector() * Speed;	// air moves toward the opposite of "from"
}

float UOceanSubsystem::GetWindNowKn() const
{
	return Sea.WindSpeedKn * MaritimeSea::GustFactor(Sea, GetOceanTime());
}

FVector UOceanSubsystem::GetCurrentVelocity(const FVector& WorldLocation, double Time) const
{
	constexpr double KnotToCmS = 51.444;
	const double Depth = (SeaLevel - WorldLocation.Z) / 100.0;	// m below the calm surface
	if (Depth < 0.0 || (Current.TidalSpeedKn <= 0.0f && Current.SurfaceDriftKn <= 0.0f))
	{
		return FVector::ZeroVector;
	}
	if (!bSeabedSearched)
	{
		bSeabedSearched = true;
		for (TActorIterator<ASeabed> It(GetWorld()); It; ++It)
		{
			CachedSeabed = *It;
			break;
		}
	}
	const double WaterDepth = CachedSeabed.IsValid() ? FMath::Max(double(CachedSeabed->GetDepthAt(FVector2D(WorldLocation))), 1.0) : 500.0;

	auto Toward = [](float Deg) { return FRotator(0.0, Deg, 0.0).Vector(); };	// 0 = +X, clockwise seen from above

	// Tide: the flood flows one way, the ebb the other; in between, slack water.
	const double Cycle = Current.TidalPhase + Time * Current.TideTimeScale / (Current.TidalPeriodHours * 3600.0);
	const double Tide = FMath::Sin(2.0 * PI * Cycle);
	const double TidalProfile = FMath::Pow(FMath::Clamp((WaterDepth - Depth) / WaterDepth, 0.0, 1.0), 1.0 / 7.0);
	FVector Velocity = Toward(Current.TidalDirectionDeg) * (Current.TidalSpeedKn * KnotToCmS * Tide * TidalProfile);

	// Wind drift: only in the top 50 m.
	const double DriftProfile = FMath::Clamp((50.0 - Depth) / 50.0, 0.0, 1.0);
	Velocity += Toward(Current.SurfaceDriftDirectionDeg) * (Current.SurfaceDriftKn * KnotToCmS * DriftProfile);
	return Velocity;
}

FVector UOceanSubsystem::GetWaterVelocity(const FVector& WorldLocation, double Time) const
{
	// The water's own motion: the steady ocean current plus the waves' orbits.
	FVector Velocity = GetCurrentVelocity(WorldLocation, Time);
	const FVector2D XY(WorldLocation.X, WorldLocation.Y);

	for (const FWaveTerms& T : Terms)
	{
		const double Theta = T.K * FVector2D::DotProduct(T.Direction, XY) - T.Omega * Time + T.Phase;
		double Sin, Cos;
		FMath::SinCos(&Sin, &Cos, Theta);

		// Linear (Airy) wave theory, deep water: particles move on circles of radius A*exp(k*z), so the speed
		// is A*omega*exp(k*z). At half a wavelength below the surface the motion is down to ~4%: that's why
		// submarines ride out storms by diving. Uses the physical circular orbit (A), not the visual
		// steepness Q of the mesh.
		const double Decay = FMath::Exp(FMath::Min(T.K * (WorldLocation.Z - SeaLevel), 0.0));
		const double Speed = T.Amplitude * T.Omega * Decay;

		// Time derivative of the displacement (dTheta/dt = -Omega): forward under the crest, back in the trough,
		// up on the front face, down on the back.
		Velocity.X += T.Direction.X * Speed * Sin;
		Velocity.Y += T.Direction.Y * Speed * Sin;
		Velocity.Z -= Speed * Cos;
	}
	return Velocity;
}

float UOceanSubsystem::GetWaterHeightAt(const FVector2D& WorldXY, double Time) const
{
	// GetDisplacement goes "rest point -> where the water is now". Physics needs the opposite:
	// "which water is above WorldXY now?". That water came from somewhere else, because it moved sideways.
	//
	// Fixed-point iteration: guess the rest point is WorldXY, see where that water lands, shift the guess back
	// by the miss, repeat. The sideways motion is small compared with the wavelength, so it converges fast.
	FVector2D Rest = WorldXY;
	for (int32 i = 0; i < HeightSolveIterations; ++i)
	{
		const FVector D = GetDisplacement(Rest, Time);
		Rest = WorldXY - FVector2D(D.X, D.Y);
	}

	return SeaLevel + GetDisplacement(Rest, Time).Z;
}

float UOceanSubsystem::GetPressureHeightAt(const FVector2D& WorldXY, double DepthCm, double Time) const
{
	// Plain (Airy) waves at the point itself: the sideways shuffle of the Gerstner surface doesn't matter for the
	// pressure a metre or more down.
	double Height = 0.0;
	for (const FWaveTerms& T : Terms)
	{
		const double Theta = T.K * FVector2D::DotProduct(T.Direction, WorldXY) - T.Omega * Time + T.Phase;
		Height += T.Amplitude * FMath::Exp(-T.K * FMath::Max(DepthCm, 0.0)) * FMath::Sin(Theta);
	}
	return SeaLevel + Height;
}

float UOceanSubsystem::GetWaterHeight(const FVector& WorldLocation) const
{
	// Convenience version for Blueprints and gameplay code: current time, only X and Y matter.
	return GetWaterHeightAt(FVector2D(WorldLocation.X, WorldLocation.Y), GetOceanTime());
}

void UOceanSubsystem::RegisterWaterLight(USpotLightComponent* Light)
{
	if (Light)
	{
		WaterLights.AddUnique(Light);
	}
}

void UOceanSubsystem::GetWaterLights(TArray<USpotLightComponent*>& OutLights) const
{
	OutLights.Reset();
	for (const TWeakObjectPtr<USpotLightComponent>& Light : WaterLights)
	{
		if (Light.IsValid())
		{
			OutLights.Add(Light.Get());
		}
	}
}

void UOceanSubsystem::RegisterWaterParticles(UWaterParticlesComponent* Particles)
{
	if (Particles)
	{
		WaterParticles.RemoveAll([](const TWeakObjectPtr<UWaterParticlesComponent>& P) { return !P.IsValid(); });
		WaterParticles.AddUnique(Particles);
	}
}

int32 UOceanSubsystem::CountSiltNear(const FVector& At, double RadiusCm) const
{
	int32 Count = 0;
	for (const TWeakObjectPtr<UWaterParticlesComponent>& P : WaterParticles)
	{
		if (P.IsValid() && P->Kind == EWaterParticleKind::Silt)
		{
			Count += P->CountNear(At, RadiusCm);
		}
	}
	return Count;
}
