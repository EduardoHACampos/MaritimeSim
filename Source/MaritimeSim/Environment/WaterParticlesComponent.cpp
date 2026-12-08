// MaritimeSim - small things carried by the water: air bubbles and stirred-up silt, drawn as instanced specks.

#include "Environment/WaterParticlesComponent.h"
#include "Environment/OceanSubsystem.h"
#include "Environment/OceanSurface.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialInterface.h"
#include "UObject/ConstructorHelpers.h"
#include "EngineUtils.h"

namespace
{
	// A dead particle: a speck far under a pixel at the pool's base point (the instance stays, it just isn't seen).
	const FTransform Hidden(FQuat::Identity, FVector::ZeroVector, FVector(1.0e-4));
}

UWaterParticlesComponent::UWaterParticlesComponent(const FObjectInitializer& ObjectInitializer)
	: Super(ObjectInitializer)
{
	PrimaryComponentTick.bCanEverTick = true;
	PrimaryComponentTick.TickGroup = TG_PostPhysics;	// after the vehicles moved: the jets are where the thrusters are now
	Mobility = EComponentMobility::Movable;
	SetUsingAbsoluteLocation(true);
	SetUsingAbsoluteRotation(true);
	SetUsingAbsoluteScale(true);
	SetCollisionEnabled(ECollisionEnabled::NoCollision);
	SetGenerateOverlapEvents(false);
	SetCanEverAffectNavigation(false);
	CastShadow = false;
	bReceivesDecals = false;

	static ConstructorHelpers::FObjectFinder<UStaticMesh> Flake(TEXT("/Game/Models/Environment/SM_SnowFlake.SM_SnowFlake"));
	static ConstructorHelpers::FObjectFinder<UMaterialInterface> FlakeMaterial(TEXT("/Game/Materials/M_MarineSnow.M_MarineSnow"));
	if (Flake.Succeeded())
	{
		SetStaticMesh(Flake.Object);
	}
	if (FlakeMaterial.Succeeded())
	{
		BaseMaterial = FlakeMaterial.Object;
	}
}

void UWaterParticlesComponent::BeginPlay()
{
	Super::BeginPlay();
	if (GetNetMode() == NM_DedicatedServer)
	{
		SetComponentTickEnabled(false);	// nobody looks
		return;
	}
	Random.Initialize(int32(GetUniqueID() % 100000) * 31 + 7);
	if (BaseMaterial)
	{
		MID = UMaterialInstanceDynamic::Create(BaseMaterial, this);
		MID->SetVectorParameterValue(TEXT("Color"), Color);
		MID->SetVectorParameterValue(TEXT("Transmission"), Transmission);
		SetMaterial(0, MID);
	}
	Particles.SetNum(MaxParticles);
	Transforms.Init(Hidden, MaxParticles);
	ClearInstances();
	AddInstances(Transforms, false, false, false);
	SetVisibility(false);
	bShown = false;
	for (TActorIterator<AOceanSurface> It(GetWorld()); It; ++It)
	{
		OceanSurface = *It;
		break;
	}
	if (UOceanSubsystem* Ocean = GetWorld()->GetSubsystem<UOceanSubsystem>())
	{
		Ocean->RegisterWaterParticles(this);
	}
}

int32 UWaterParticlesComponent::CountNear(const FVector& At, double RadiusCm) const
{
	if (Live == 0)
	{
		return 0;
	}
	const double R2 = RadiusCm * RadiusCm;
	int32 Count = 0;
	for (const FParticle& P : Particles)
	{
		if (P.bAlive && FVector::DistSquared(P.Location, At) < R2)
		{
			++Count;
		}
	}
	return Count;
}

void UWaterParticlesComponent::Clear()
{
	for (FParticle& P : Particles)
	{
		P.bAlive = false;
	}
	Live = 0;
}

void UWaterParticlesComponent::Emit(const FVector& Location, const FVector& Velocity, float DiameterCm, float LifeSeconds, double FloorZ)
{
	if (Particles.Num() == 0 || !GetWorld())
	{
		return;
	}
	FParticle& P = Particles[Next];
	Next = (Next + 1) % Particles.Num();
	if (!P.bAlive)
	{
		++Live;
	}
	const UOceanSubsystem* Ocean = GetWorld()->GetSubsystem<UOceanSubsystem>();
	const double SeaLevel = Ocean ? Ocean->GetSeaLevel() : 0.0;
	P.Location = Location;
	P.Velocity = Velocity;
	P.Diameter = FMath::Max(DiameterCm, 0.05f);
	P.Age = 0.0f;
	P.Life = FMath::Max(LifeSeconds, 0.1f);
	P.Phase = Random.FRandRange(0.0f, UE_TWO_PI);
	P.Floor = FloorZ;
	P.StartDepth = float(FMath::Max(0.0, (SeaLevel - Location.Z) / 100.0));
	P.Surface = (Ocean && Kind == EWaterParticleKind::Bubbles && Location.Z > SeaLevel - 800.0) ? Ocean->GetWaterHeight(Location) : SeaLevel;
	P.bAlive = true;
	if (!bShown)
	{
		SetVisibility(true);
		bShown = true;
	}
}

void UWaterParticlesComponent::TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction)
{
	Super::TickComponent(DeltaTime, TickType, ThisTickFunction);
	++Frame;
	if (Live == 0)
	{
		if (bShown)
		{
			SetVisibility(false);
			bShown = false;
		}
		Jets.Reset();
		return;
	}
	UWorld* World = GetWorld();
	const UOceanSubsystem* Ocean = World->GetSubsystem<UOceanSubsystem>();
	const double Time = Ocean ? Ocean->GetOceanTime() : World->GetTimeSeconds();
	const double SeaLevel = Ocean ? Ocean->GetSeaLevel() : 0.0;
	const bool bBubbles = Kind == EWaterParticleKind::Bubbles;
	const float Dt = FMath::Clamp(DeltaTime, 0.0f, 0.1f);

	// The instances are drawn relative to a point near the particles (small numbers in the instance transforms).
	const FVector OwnerAt = GetOwner() ? GetOwner()->GetActorLocation() : FVector::ZeroVector;
	const FVector Base(FMath::RoundToDouble(OwnerAt.X / 100.0) * 100.0, FMath::RoundToDouble(OwnerAt.Y / 100.0) * 100.0, FMath::RoundToDouble(OwnerAt.Z / 100.0) * 100.0);
	SetWorldLocation(Base);

	// One sample of the current for the whole cloud: it changes over tens of metres, a cloud spans a few.
	const FVector Current = Ocean ? Ocean->GetCurrentVelocity(Base, Time) : FVector::ZeroVector;
	// How quickly the water takes a particle along: a bubble has almost no inertia; a silt grain thrown up by a jet
	// coasts a metre or two before the water stops it.
	const float Keep = FMath::Exp(-Dt / (bBubbles ? 0.25f : 1.2f));

	for (int32 i = 0; i < Particles.Num(); ++i)
	{
		FParticle& P = Particles[i];
		if (!P.bAlive)
		{
			Transforms[i] = Hidden;
			continue;
		}
		P.Age += Dt;
		if (P.Age >= P.Life)
		{
			P.bAlive = false;
			--Live;
			Transforms[i] = Hidden;
			continue;
		}

		// The water around it: the current, plus any thruster jet it is in. A round jet keeps its speed for ~6 duct
		// diameters (1.8 m here), then slows as 1/distance while it spreads (~11 degrees each side).
		FVector Water = Current;
		for (const FWaterJet& J : Jets)
		{
			const FVector Rel = P.Location - J.Origin;
			const double Along = Rel | J.Direction;
			if (Along <= 0.0 || Along > 1500.0)
			{
				continue;
			}
			const double Radius = 15.0 + 0.2 * Along;
			const double Radial2 = Rel.SizeSquared() - Along * Along;
			if (Radial2 >= Radius * Radius)
			{
				continue;
			}
			const double U = J.SpeedMs * FMath::Min(1.0, 180.0 / Along) * (1.0 - FMath::Sqrt(FMath::Max(Radial2, 0.0)) / Radius);
			Water += J.Direction * (U * 100.0);
		}

		// Its own motion through that water.
		FVector Own;
		float Size = P.Diameter;
		if (bBubbles)
		{
			// Boyle: the air expands as the pressure drops (10.1 m of sea water = one atmosphere).
			const double DepthM = FMath::Max((SeaLevel - P.Location.Z) / 100.0, 0.0);
			Size = P.Diameter * float(FMath::Pow((10.1 + P.StartDepth) / (10.1 + DepthM), 1.0 / 3.0));
			// Rise speed: tiny bubbles ~0.15 m/s; 2 mm - 2 cm ones wobble up at ~0.23-0.25 m/s; bigger, cap-shaped ones go
			// as 0.71 * sqrt(g * d). The wobbling ones also zigzag.
			const double Dm = Size / 100.0;
			const double Rise = Dm < 0.0015 ? 0.15 : FMath::Clamp(0.71 * FMath::Sqrt(9.81 * Dm), 0.23, 0.5);
			const double Wobble = (Dm > 0.002 && Dm < 0.02) ? 5.0 : 1.0;
			Own = FVector(Wobble * FMath::Sin(P.Phase + P.Age * 18.0f), Wobble * FMath::Cos(1.3f * P.Phase + P.Age * 15.0f), Rise * 100.0);
			if (Ocean && P.Location.Z > SeaLevel - 800.0 && (Frame + uint32(i)) % 6 == 0)
			{
				P.Surface = Ocean->GetWaterHeight(P.Location);
			}
		}
		else
		{
			// Silt flocs settle at ~0.5-1.5 cm/s and billow in the turbulence the jet left behind.
			const double Settle = 0.5 + P.Phase / UE_TWO_PI;
			Own = FVector(3.0 * FMath::Sin(2.0f * P.Phase + 0.9f * P.Age), 3.0 * FMath::Cos(3.0f * P.Phase + 0.7f * P.Age), -Settle + 1.5 * FMath::Sin(P.Phase + 0.5f * P.Age));
		}
		const FVector Target = Water + Own;
		P.Velocity = Target + (P.Velocity - Target) * Keep;
		P.Location += P.Velocity * Dt;

		if (bBubbles && P.Location.Z >= P.Surface)
		{
			P.bAlive = false;	// bursts at the surface
			--Live;
			Transforms[i] = Hidden;
			continue;
		}
		if (!bBubbles && P.Location.Z < P.Floor + 0.5 * Size)
		{
			P.Location.Z = P.Floor + 0.5 * Size;	// back on the bottom: gone into the seabed's look in a moment
			P.Velocity.Z = FMath::Max(P.Velocity.Z, 0.0);
			P.Life = FMath::Min(P.Life, P.Age + 2.0f);
		}

		// Grows in over a quarter second; shrinks away at the end (a bubble pops quickly, silt thins out slowly).
		const float In = FMath::Clamp(P.Age / 0.25f, 0.0f, 1.0f);
		const float Out = FMath::Clamp((P.Life - P.Age) / (bBubbles ? 0.3f : 4.0f), 0.0f, 1.0f);
		const float Drawn = FMath::Max(Size * In * Out, 0.01f) / 100.0f;	// the flake mesh is 1 m across
		Transforms[i] = FTransform(FRotator(P.Phase * 57.3f, P.Phase * 131.0f, P.Phase * 23.0f), P.Location - Base, FVector(Drawn));
	}
	Jets.Reset();

	if (MID && OceanSurface.IsValid())
	{
		MID->SetVectorParameterValue(TEXT("AmbientLight"), OceanSurface->GetWaterAmbient());
	}
	BatchUpdateInstancesTransforms(0, Transforms, false, true, true);
}
