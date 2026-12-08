// MaritimeSim - propeller, rudder and hull drag for a surface vessel.

#include "Vessels/MarinePropulsionComponent.h"
#include "Environment/OceanSubsystem.h"
#include "Engine/World.h"
#include "Components/PrimitiveComponent.h"
#include "GameFramework/Actor.h"

namespace
{
	// Unreal works in cm: force = kg*cm/s^2 = N * 100, torque = kg*cm^2/s^2 = N*m * 10000.
	constexpr double NewtonToUnreal = 100.0;
	constexpr double NewtonMeterToUnreal = 10000.0;
}

UMarinePropulsionComponent::UMarinePropulsionComponent()
{
	PrimaryComponentTick.bCanEverTick = true;
	PrimaryComponentTick.TickGroup = TG_PrePhysics;	// forces must be in before this frame's physics step
}

void UMarinePropulsionComponent::BeginPlay()
{
	Super::BeginPlay();

	Body = Cast<UPrimitiveComponent>(GetOwner()->GetRootComponent());
	if (!Body || !Body->IsSimulatingPhysics())
	{
		UE_LOG(LogTemp, Warning,
			TEXT("MarinePropulsionComponent on '%s': the root component does not simulate physics, so thrust and rudder ")
			TEXT("have nothing to push. Fix: make the root a physics body (Simulate Physics on)."),
			*GetOwner()->GetName());
		SetComponentTickEnabled(false);
		return;
	}

	const FVector Extent = Body->CalcBounds(FTransform::Identity).BoxExtent * Body->GetComponentScale();
	HalfLengthCm = Extent.X;
}

float UMarinePropulsionComponent::GetHeadingDeg() const
{
	return FMath::Fmod(GetOwner()->GetActorRotation().Yaw + 360.0f, 360.0f);
}

void UMarinePropulsionComponent::TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction)
{
	Super::TickComponent(DeltaTime, TickType, ThisTickFunction);
	if (!Body)
	{
		return;
	}

	const FTransform Ship = Body->GetComponentTransform();
	if (!Body->IsSimulatingPhysics())
	{
		// A multiplayer client's copy, moved by the server's snapshots: no forces here, only the readouts, taken
		// from how the hull moves (GetVelocity works on clients; the turn rate from the heading change, smoothed).
		SurgeSpeed = Ship.InverseTransformVectorNoScale(GetOwner()->GetVelocity()).X / 100.0;
		const float Heading = GetHeadingDeg();
		if (LastHeadingDeg >= 0.0f && DeltaTime > 0.0f)
		{
			const float Rate = FMath::FindDeltaAngleDegrees(LastHeadingDeg, Heading) / DeltaTime;
			YawRateDeg += (Rate - YawRateDeg) * FMath::Min(1.0f, DeltaTime / 0.5f);
		}
		LastHeadingDeg = Heading;
		return;
	}
	const FVector Forward = Ship.GetUnitAxis(EAxis::X);
	const FVector Right = Ship.GetUnitAxis(EAxis::Y);
	const FVector BodyVelocity = Body->GetPhysicsLinearVelocity();

	// Hydrodynamic forces depend on the speed THROUGH THE WATER, not over the ground. The water moves (wave
	// orbits now, ocean current later), so subtract its velocity, sampled at the hull's center (mid-draft).
	FVector WaterVelocity = FVector::ZeroVector;
	if (const UOceanSubsystem* Ocean = GetWorld()->GetSubsystem<UOceanSubsystem>())
	{
		WaterVelocity = Ocean->GetWaterVelocity(Ship.GetLocation(), Ocean->GetOceanTime());
	}

	// Relative velocity in the ship's own axes, in m/s: u = surge (forward), v = sway (sideways).
	const FVector Relative = Ship.InverseTransformVectorNoScale(BodyVelocity - WaterVelocity) / 100.0;
	const double U = Relative.X;
	const double V = Relative.Y;
	const double R = Body->GetPhysicsAngularVelocityInRadians().Z;	// yaw rate, rad/s

	SurgeSpeed = Ship.InverseTransformVectorNoScale(BodyVelocity).X / 100.0;	// speed over ground, for display
	YawRateDeg = FMath::RadiansToDegrees(R);

	// Added mass: the physics engine only knows the ship's own mass, so every force in a direction is divided
	// by (1 + added fraction). Same acceleration as if the extra water mass were really there:
	// a = F / (m + m_added) = (F / (1 + m_added/m)) / m.
	const double SurgeScale = 1.0 / (1.0 + AddedMassSurge);
	const double SwayScale = 1.0 / (1.0 + AddedMassSway);
	const double YawScale = 1.0 / (1.0 + AddedInertiaYaw);

	// --- Propeller and hull resistance (N) ---------------------------------------------------------------
	const double ThrustN = Throttle * MaxThrustKN * 1000.0;
	const double SurgeDragN = -SurgeDrag * 1000.0 * U * FMath::Abs(U);	// quadratic: always opposes motion
	const double SwayDragN = -SwayDrag * 1000.0 * V * FMath::Abs(V);

	// --- Rudder -------------------------------------------------------------------------------------------
	// A rudder is a wing: its side force grows with the square of the water speed over it. That water comes
	// from the ship's own motion (U*|U| keeps the sign, so going astern reverses the effect, as on a real
	// ship) plus the propeller wash, which only reaches the rudder when the propeller pushes ahead.
	const double FlowN = RudderForceCoefficient * 1000.0 * U * FMath::Abs(U);
	const double WashN = PropWashFraction * FMath::Max(ThrustN, 0.0);
	const double RudderN = (FlowN + WashN) * Rudder;

	// The rudder sits at the stern: its side force pushes the stern to port (-Right) when turning to starboard,
	// and that force times the lever arm (half the length) is the turning moment. Applied as force + moment
	// separately (instead of AddForceAtLocation) so each can be divided by its own added-mass factor.
	const double RudderMomentNm = RudderN * HalfLengthCm / 100.0;

	Body->AddForce((Forward * (ThrustN + SurgeDragN) * SurgeScale + Right * (SwayDragN - RudderN) * SwayScale) * NewtonToUnreal);

	// --- Yaw: rudder moment and damping --------------------------------------------------------------------
	// Water resists the hull turning; without the damping a ship would keep spinning after the rudder is centered.
	const double YawMomentNm = RudderMomentNm - YawDamping * 1.0e6 * R;
	Body->AddTorqueInRadians(FVector(0.0, 0.0, YawMomentNm * YawScale * NewtonMeterToUnreal));
}
