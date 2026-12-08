// MaritimeSim - wind force and moment on a ship's hull and superstructure.

#include "Vessels/WindLoadComponent.h"
#include "Vessels/MarinePropulsionComponent.h"
#include "Environment/OceanSubsystem.h"
#include "Components/PrimitiveComponent.h"
#include "GameFramework/Actor.h"
#include "Engine/World.h"

namespace
{
	constexpr double AirDensity = 1.226;	// kg/m^3 at 15 C, sea level
}

UWindLoadComponent::UWindLoadComponent()
{
	PrimaryComponentTick.bCanEverTick = true;
	PrimaryComponentTick.TickGroup = TG_PrePhysics;	// forces must be in before this frame's physics step
}

void UWindLoadComponent::BeginPlay()
{
	Super::BeginPlay();
	Body = Cast<UPrimitiveComponent>(GetOwner()->GetRootComponent());
	Propulsion = GetOwner()->FindComponentByClass<UMarinePropulsionComponent>();
	if (const UPrimitiveComponent* Hull = Body.Get())
	{
		LengthM = Hull->CalcBounds(FTransform::Identity).BoxExtent.X * Hull->GetComponentScale().X * 2.0 / 100.0;
	}
}

void UWindLoadComponent::TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction)
{
	Super::TickComponent(DeltaTime, TickType, ThisTickFunction);
	UPrimitiveComponent* Hull = Body.Get();
	const UOceanSubsystem* Ocean = GetWorld()->GetSubsystem<UOceanSubsystem>();
	if (!Hull || !Ocean)
	{
		return;
	}

	// Relative wind in the ship's axes (m/s): the air's velocity minus the ship's, taken at the height of the side
	// area. Wind = the way the air moves, so a head wind is a negative X here.
	const FTransform Ship = Hull->GetComponentTransform();
	const FVector Probe(Ship.GetLocation().X, Ship.GetLocation().Y, Ocean->GetSeaLevel() + AreaHeightM * 100.0);
	const FVector ShipVelocity = Hull->IsSimulatingPhysics() ? Hull->GetPhysicsLinearVelocity() : GetOwner()->GetVelocity();
	FVector Air = Ship.InverseTransformVectorNoScale(Ocean->GetWindVelocity(Probe, Ocean->GetOceanTime()) - ShipVelocity) / 100.0;
	Air.Z = 0.0;
	const double Speed = Air.Size();
	// Where it comes FROM, relative to the bow: the opposite of where the air goes (0 = ahead, +90 = starboard).
	const double FromRad = Speed > 0.01 ? FMath::Atan2(-Air.Y, -Air.X) : 0.0;
	RelativeWindKn = Speed / 0.51444;
	RelativeWindAngleDeg = FMath::RadiansToDegrees(FromRad);

	// Forces in the direction the air moves (|V| V keeps the sign); the moment turns the ship beam-on.
	const double Q = 0.5 * AirDensity;
	Load.X = Q * SurgeCoefficient * FrontalAreaM2 * Speed * Air.X;
	Load.Y = Q * SwayCoefficient * LateralAreaM2 * Speed * Air.Y;
	Load.Z = -Q * YawCoefficient * LateralAreaM2 * LengthM * Speed * Speed * FMath::Sin(2.0 * FromRad);

	if (!GetOwner()->HasAuthority() || !Hull->IsSimulatingPhysics())
	{
		return;	// a multiplayer client's copy: readouts only, the server pushes the hull
	}
	const UMarinePropulsionComponent* Prop = Propulsion.Get();
	const double SurgeScale = 1.0 / (1.0 + (Prop ? Prop->AddedMassSurge : 0.05));
	const double SwayScale = 1.0 / (1.0 + (Prop ? Prop->AddedMassSway : 0.9));
	const double YawScale = 1.0 / (1.0 + (Prop ? Prop->AddedInertiaYaw : 0.6));
	Hull->AddForce(Ship.TransformVectorNoScale(FVector(Load.X * SurgeScale, Load.Y * SwayScale, 0.0)) * 100.0);	// N -> kg*cm/s^2
	Hull->AddTorqueInRadians(FVector(0.0, 0.0, Load.Z * YawScale * 10000.0));								// N*m -> kg*cm^2/s^2

	// Heel: the side force acts high up on the superstructure and the water resists low down, at about half the draft, so a
	// beam wind leans the ship over; the hull's buoyancy rights it. 30 kn on the beam gives the Gunnerus ~1.5-2 deg.
	const FVector Arm = Ship.GetUnitAxis(EAxis::Z) * double(AreaHeightM + HeelResistanceDepthM);
	const FVector Side = Ship.GetUnitAxis(EAxis::Y) * Load.Y;
	Hull->AddTorqueInRadians(FVector::CrossProduct(Arm, Side) * 10000.0);	// N*m -> kg*cm^2/s^2
}
