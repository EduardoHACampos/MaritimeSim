// MaritimeSim - buoyancy (floating) for any physics-simulated actor.

#include "Physics/HullBuoyancyComponent.h"
#include "Environment/OceanSubsystem.h"
#include "Components/PrimitiveComponent.h"
#include "DrawDebugHelpers.h"
#include "Engine/World.h"

namespace
{
	constexpr double Gravity = 9.81;		// m/s^2
	constexpr double CmPerMeter = 100.0;
}

UHullBuoyancyComponent::UHullBuoyancyComponent()
{
	PrimaryComponentTick.bCanEverTick = true;

	// Tick groups decide WHEN in the frame this runs. PrePhysics = before the physics step, so the forces
	// added here are used by this frame's simulation instead of arriving one frame late.
	PrimaryComponentTick.TickGroup = TG_PrePhysics;
}

void UHullBuoyancyComponent::BeginPlay()
{
	Super::BeginPlay();

	// Push the actor's root. It must simulate physics, otherwise forces are ignored.
	Body = Cast<UPrimitiveComponent>(GetOwner()->GetRootComponent());
	if (!Body || !Body->IsSimulatingPhysics())
	{
		UE_LOG(LogTemp, Warning,
			TEXT("HullBuoyancyComponent on '%s': the root component does not simulate physics, so it cannot float. ")
			TEXT("Fix: select the root component and tick Physics > Simulate Physics."),
			*GetOwner()->GetName());
		SetComponentTickEnabled(false);
		return;
	}

	SetupProbes();
}

void UHullBuoyancyComponent::SetupProbes()
{
	// Local (unrotated, unscaled-by-actor) bounding box of the body, used for defaults.
	const FBox LocalBox = Body->CalcBounds(FTransform::Identity).GetBox();
	const FVector Scale = Body->GetComponentScale();
	const FVector Min = LocalBox.Min * Scale;
	const FVector Max = LocalBox.Max * Scale;
	const FVector Size = Max - Min;

	// The hull is split into two horizontal slabs (lower half, upper half); each probe sits at the middle of its
	// slab and stands for that slab's volume. ProbeHeight = slab height.
	//
	// Why two layers: with probes only on the bottom face, a crate that tumbles past 90 degrees (dropped from
	// high up, hit by a big wave) ends up with every probe on top, gets lift only at its top face and hangs
	// upside down under the surface. Probes spread through the volume push correctly in any orientation,
	// like real water pushing on every part of the hull.
	ProbeHeight = FMath::Max(Size.Z * 0.5, 1.0);

	// Bounding box volume in m^3 (sizes are in cm, so divide by 100^3).
	VolumeM3 = DisplacedVolume > 0.0f ? DisplacedVolume : (Size.X * Size.Y * Size.Z) / (CmPerMeter * CmPerMeter * CmPerMeter);

	if (Probes.Num() == 0)
	{
		// Grid across X/Y on each slab. Probes at the corners matter most: they give the lever arm that rights
		// the body when it tilts. The inner points smooth out the force over waves shorter than the hull.
		for (int32 Layer = 0; Layer < 2; ++Layer)
		{
			const double Z = Min.Z + ProbeHeight * (0.5 + Layer);
			for (int32 iy = 0; iy < ProbesPerSide; ++iy)
			{
				for (int32 ix = 0; ix < ProbesPerSide; ++ix)
				{
					const double U = double(ix) / (ProbesPerSide - 1);
					const double V = double(iy) / (ProbesPerSide - 1);
					Probes.Add(FVector(FMath::Lerp(Min.X, Max.X, U), FMath::Lerp(Min.Y, Max.Y, V), Z));
				}
			}
		}
	}
}

void UHullBuoyancyComponent::TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction)
{
	Super::TickComponent(DeltaTime, TickType, ThisTickFunction);

	const UOceanSubsystem* Ocean = GetWorld()->GetSubsystem<UOceanSubsystem>();
	if (!Ocean || !Body || Probes.Num() == 0)
	{
		return;
	}
	// Without physics (an ROV docked on its LARS, in arcade mode, or a multiplayer client's copy) there is nothing
	// to push, but how much of the body is under water is still worked out: lamps and thrusters ask for it.
	const bool bSimulating = Body->IsSimulatingPhysics();

	const FTransform ActorTransform = GetOwner()->GetActorTransform();
	const double Time = Ocean->GetOceanTime();
	const double Mass = bSimulating ? Body->GetMass() : 0.0;

	// Each probe stands for a slice of the hull. With weights, a probe in the fine bow carries less volume
	// than one amidships; without, all slices are equal.
	const bool bWeighted = ProbeWeights.Num() == Probes.Num();
	double WeightSum = 0.0;
	for (int32 i = 0; i < Probes.Num(); ++i)
	{
		WeightSum += bWeighted ? FMath::Max(ProbeWeights[i], 0.0f) : 1.0;
	}
	if (WeightSum <= 0.0)
	{
		return;
	}

	// Full buoyant force if the whole hull were under water: rho * g * V, in Newtons.
	// Unreal force units are kg*cm/s^2, i.e. Newtons * 100.
	const double FullLift = WaterDensity * Gravity * VolumeM3 * CmPerMeter;

	double WetSum = 0.0;
	for (int32 i = 0; i < Probes.Num(); ++i)
	{
		const double Share = (bWeighted ? FMath::Max(ProbeWeights[i], 0.0f) : 1.0) / WeightSum;
		const FVector P = ActorTransform.TransformPosition(Probes[i]);
		const double WaterZ = PressureDepthM > 0.0f
			? Ocean->GetPressureHeightAt(FVector2D(P.X, P.Y), PressureDepthM * CmPerMeter, Time)	// what the hull's bottom feels
			: Ocean->GetWaterHeightAt(FVector2D(P.X, P.Y), Time);									// the surface itself

		// How much of this probe's slab is under water: 0 = slab fully above, 1 = fully below. The slab spans
		// half a ProbeHeight below and above the probe (measured along world Z, a fair approximation for a
		// hull that isn't tilted much).
		const double SlabBottom = P.Z - ProbeHeight * 0.5;
		const double Wet = FMath::Clamp((WaterZ - SlabBottom) / ProbeHeight, 0.0, 1.0);
		WetSum += Wet * Share;

		if (Wet > 0.0 && bSimulating)
		{
			// Archimedes: lift straight up, proportional to how much of this slice is under water.
			const FVector Lift(0.0, 0.0, FullLift * Share * Wet);

			// Drag: opposes the velocity of this point RELATIVE TO THE WATER, only while wet. The water moves in
			// the waves' orbits, so a crate at rest gets pushed back and forth and slowly drifts, and heave is
			// damped relative to the moving surface instead of relative to the world.
			// Scaling by mass makes LinearDrag mean "fraction of the relative speed lost per second", the same
			// for a 10 kg crate and a 6000 t ship.
			FVector Relative = Body->GetPhysicsLinearVelocityAtPoint(P) - Ocean->GetWaterVelocity(P, Time);
			Relative.X *= HorizontalDragScale;
			Relative.Y *= HorizontalDragScale;
			if (bSeparateDamping)
			{
				Relative.Z = 0.0;	// heave is damped once, at the centre (below), not at every probe
			}
			const FVector Drag = -Relative * (Mass * LinearDrag * Share * Wet);

			// AddForceAtLocation = force applied at a point, not at the center of mass, so it also creates
			// torque (rotation). This is what tilts the body with the wave slope.
			Body->AddForceAtLocation(Lift + Drag, P);
		}

		if (bDrawProbes)
		{
			DrawDebugSphere(GetWorld(), P, 8.0f, 6, Wet > 0.0 ? FColor::Blue : FColor::Red, false, -1.0f, 0, 1.5f);
		}
	}

	SubmergedFraction = WetSum;

	// Rotational drag, again scaled by how much of the hull is wet. bAccelChange = true means "this is an
	// angular acceleration", so mass and inertia don't need to be included by hand.
	if (!bSimulating)
	{
		return;
	}
	if (SubmergedFraction > 0.0 && bSeparateDamping)
	{
		// Ship: one rate per motion. Heave against the water's own vertical motion at the hull's centre; roll,
		// pitch and yaw in the hull's own axes (X = roll, Y = pitch, Z = yaw).
		const double Afloat = FMath::Clamp(SubmergedFraction * 4.0, 0.0, 1.0);
		const FVector Centre = Body->GetCenterOfMass();
		const double RelativeVz = Body->GetPhysicsLinearVelocity().Z - Ocean->GetWaterVelocity(Centre, Time).Z;
		Body->AddForce(FVector(0.0, 0.0, -Mass * HeaveDamping * RelativeVz * Afloat));
		const FVector Rates = ActorTransform.InverseTransformVectorNoScale(Body->GetPhysicsAngularVelocityInRadians());
		const FVector Damping(-Rates.X * (RollDamping + RollQuadraticDamping * FMath::Abs(Rates.X)), -Rates.Y * PitchDamping, -Rates.Z * YawDamping);
		Body->AddTorqueInRadians(ActorTransform.TransformVectorNoScale(Damping) * Afloat, NAME_None, /*bAccelChange*/ true);
	}
	else if (SubmergedFraction > 0.0)
	{
		const FVector AngularVelocity = Body->GetPhysicsAngularVelocityInRadians();
		Body->AddTorqueInRadians(-AngularVelocity * AngularDrag * SubmergedFraction, NAME_None, /*bAccelChange*/ true);
	}
}
