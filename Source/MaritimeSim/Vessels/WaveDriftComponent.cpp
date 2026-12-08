// MaritimeSim - mean wave drift force on a ship.

#include "Vessels/WaveDriftComponent.h"
#include "Vessels/MarinePropulsionComponent.h"
#include "Vessels/VesselPawn.h"
#include "Environment/OceanSubsystem.h"
#include "Components/PrimitiveComponent.h"
#include "Engine/World.h"

UWaveDriftComponent::UWaveDriftComponent()
{
	PrimaryComponentTick.bCanEverTick = true;
	PrimaryComponentTick.TickGroup = TG_PrePhysics;	// forces must be in before this frame's physics step
}

void UWaveDriftComponent::BeginPlay()
{
	Super::BeginPlay();
	Body = Cast<UPrimitiveComponent>(GetOwner()->GetRootComponent());
	Propulsion = GetOwner()->FindComponentByClass<UMarinePropulsionComponent>();
	if (const UPrimitiveComponent* Hull = Body.Get())
	{
		const FVector Extent = Hull->CalcBounds(FTransform::Identity).BoxExtent * Hull->GetComponentScale();
		LengthM = Extent.X * 2.0 / 100.0;
		BeamM = Extent.Y * 2.0 / 100.0;
	}
	if (DraftM <= 0.0f)
	{
		const AVesselPawn* Vessel = Cast<AVesselPawn>(GetOwner());
		DraftM = Vessel ? float(Vessel->GetDesignDraftM()) : 3.0f;
	}
}

void UWaveDriftComponent::TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction)
{
	Super::TickComponent(DeltaTime, TickType, ThisTickFunction);
	UPrimitiveComponent* Hull = Body.Get();
	const UOceanSubsystem* Ocean = GetWorld()->GetSubsystem<UOceanSubsystem>();
	if (!Hull || !Ocean)
	{
		return;
	}
	constexpr double Rho = 1025.0;
	constexpr double G = 9.81;
	const double Yaw = FMath::DegreesToRadians(Hull->GetComponentRotation().Yaw);

	// Each wave component pushes along its own travel direction; add them up in the ship's axes.
	FVector2D Sum = FVector2D::ZeroVector;
	for (const FOceanWave& Wave : Ocean->GetWaves())
	{
		if (Wave.Amplitude <= 0.0f || Wave.Wavelength <= 0.0f)
		{
			continue;
		}
		const double K = UE_DOUBLE_TWO_PI / Wave.Wavelength;
		const double Relative = FMath::DegreesToRadians(Wave.DirectionDeg) - Yaw;	// travel direction relative to the bow
		const double Along = FMath::Cos(Relative);	// share of the wave running along the ship's axis
		const double Across = FMath::Sin(Relative);	// share hitting the side
		// A wall is pushed square to itself, whatever angle the wave comes from. The hull is two walls: its side
		// (length L, facing sideways) takes the part of the wave coming across, and its end (width B, facing along
		// the axis) the part coming along it. For each: how much of the wave it reflects. Two things let a wave
		// through: being deeper than the hull (draft T), and being much LONGER than the hull is thick behind that
		// wall (the beam behind the side, the length behind the end): then the ship just rides up and down with
		// the wave and sends almost nothing back.
		auto Reflected = [K, this](double Thickness)
		{
			const double KB = 0.5 * K * Thickness;
			return (1.0 - FMath::Exp(-2.0 * K * DraftM)) * (KB * KB) / (1.0 + KB * KB);
		};
		const double Pressure = 0.5 * Rho * G * Wave.Amplitude * Wave.Amplitude * Scale;	// N per metre of wall
		Sum.X += Pressure * BeamM * Reflected(LengthM) * Along * FMath::Abs(Along);
		Sum.Y += Pressure * LengthM * Reflected(BeamM) * Across * FMath::Abs(Across);
	}
	Force = Sum;

	if (!GetOwner()->HasAuthority() || !Hull->IsSimulatingPhysics())
	{
		return;	// a multiplayer client's copy: readout only
	}
	const UMarinePropulsionComponent* Prop = Propulsion.Get();
	const double SurgeScale = 1.0 / (1.0 + (Prop ? Prop->AddedMassSurge : 0.05));
	const double SwayScale = 1.0 / (1.0 + (Prop ? Prop->AddedMassSway : 0.9));
	const FQuat Heading = FRotator(0.0, Hull->GetComponentRotation().Yaw, 0.0).Quaternion();
	Hull->AddForce(Heading.RotateVector(FVector(Force.X * SurgeScale, Force.Y * SwayScale, 0.0)) * 100.0);	// N -> kg*cm/s^2
}
