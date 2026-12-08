// MaritimeSim - dynamic positioning (DP): holds a vessel on a spot and heading with its thrusters.

#include "Vessels/DynamicPositioningComponent.h"
#include "Vessels/MarinePropulsionComponent.h"
#include "Vessels/WindLoadComponent.h"
#include "Environment/OceanSubsystem.h"
#include "Components/PrimitiveComponent.h"
#include "GameFramework/Actor.h"
#include "Engine/World.h"
#include "Net/UnrealNetwork.h"

UDynamicPositioningComponent::UDynamicPositioningComponent()
{
	PrimaryComponentTick.bCanEverTick = true;
	PrimaryComponentTick.TickGroup = TG_PrePhysics;	// forces must be in before the physics step
	SetIsReplicatedByDefault(true);
}

void UDynamicPositioningComponent::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);
	DOREPLIFETIME(UDynamicPositioningComponent, bEngaged);
	DOREPLIFETIME(UDynamicPositioningComponent, Target);
	DOREPLIFETIME(UDynamicPositioningComponent, TargetHeading);
	DOREPLIFETIME(UDynamicPositioningComponent, PositionErrorM);
	DOREPLIFETIME(UDynamicPositioningComponent, HeadingErrorDeg);
	DOREPLIFETIME(UDynamicPositioningComponent, ThrustFraction);
}

void UDynamicPositioningComponent::BeginPlay()
{
	Super::BeginPlay();
	Body = Cast<UPrimitiveComponent>(GetOwner()->GetRootComponent());
	Propulsion = GetOwner()->FindComponentByClass<UMarinePropulsionComponent>();
	Wind = GetOwner()->FindComponentByClass<UWindLoadComponent>();
}

void UDynamicPositioningComponent::Engage()
{
	const AActor* Owner = GetOwner();
	Target = FVector2D(Owner->GetActorLocation());
	TargetHeading = Owner->GetActorRotation().Yaw;
	FilteredXY = Target;
	FilteredHeading = TargetHeading;
	Integral = FVector::ZeroVector;
	bEngaged = true;
}

void UDynamicPositioningComponent::Disengage()
{
	bEngaged = false;
	Integral = FVector::ZeroVector;
	WindFeedForward = FVector::ZeroVector;
	ThrustFraction = FVector::ZeroVector;
}

void UDynamicPositioningComponent::TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction)
{
	Super::TickComponent(DeltaTime, TickType, ThisTickFunction);
	UPrimitiveComponent* Hull = Body.Get();
	const AActor* Owner = GetOwner();
	const float Lag = 1.0f - FMath::Exp(-DeltaTime / ThrusterLag);
	if (!Hull || !Owner->HasAuthority() || !Hull->IsSimulatingPhysics() || DeltaTime <= 0.0f)
	{
		return;
	}
	if (!bEngaged)
	{
		Thrust *= 1.0f - Lag;	// thrusters spin down
		return;
	}

	// --- 1. Measurement and wave filter -----------------------------------------------------------------------
	const FVector Location = Owner->GetActorLocation();
	const float Heading = Owner->GetActorRotation().Yaw;
	const float Alpha = WaveFilterTime > 0.0f ? 1.0f - FMath::Exp(-DeltaTime / WaveFilterTime) : 1.0f;
	FilteredXY += (FVector2D(Location) - FilteredXY) * Alpha;
	FilteredHeading += FMath::FindDeltaAngleDegrees(FilteredHeading, Heading) * Alpha;

	const FQuat Yaw = FRotator(0.0, FilteredHeading, 0.0).Quaternion();
	const UMarinePropulsionComponent* Prop = Propulsion.Get();
	const UWindLoadComponent* WindLoad = Wind.Get();
	const float Smooth = 1.0f - FMath::Exp(-DeltaTime / 2.0f);
	WindFeedForward += ((bWindFeedForward && WindLoad ? WindLoad->GetLoad() : FVector::ZeroVector) - WindFeedForward) * Smooth;

	// Minimum-power heading: the set heading turns, slowly, toward where the resultant environmental force comes
	// FROM. Current: its drag on the hull at this heading, from the current meter (ADCP) at mid-draft and the hull's
	// drag coefficients (head-on ~20x less than broadside). Wind: the load from the anemometer. At the heading
	// where the push is straight on the bow, the target stops moving. Only while the ship keeps up (within 10 deg).
	const float PreviousTarget = TargetHeading;
	if (bMinimumPowerHeading)
	{
		if (const UOceanSubsystem* Ocean = GetWorld()->GetSubsystem<UOceanSubsystem>())
		{
			const FVector Flow = Yaw.UnrotateVector(Ocean->GetCurrentVelocity(Location - FVector(0.0, 0.0, 200.0), Ocean->GetOceanTime()) / 100.0);	// m/s, ship axes
			const FVector CurrentDrag(1000.0 * (Prop ? Prop->SurgeDrag : 8.2) * Flow.X * FMath::Abs(Flow.X),
				1000.0 * (Prop ? Prop->SwayDrag : 160.0) * Flow.Y * FMath::Abs(Flow.Y), 0.0);	// N, the way the water pushes
			const FVector Environment = Yaw.RotateVector(CurrentDrag + FVector(WindLoad ? WindLoad->GetLoad().X : 0.0, WindLoad ? WindLoad->GetLoad().Y : 0.0, 0.0));
			// The target may lead the ship by 10 deg, or 25 deg while the thrusters are saturated (a harder pull on
			// the heading: the turn is what gets the ship out of trouble).
			const bool bKeepingUp = FMath::Abs(FMath::FindDeltaAngleDegrees(FilteredHeading, TargetHeading)) < (bSaturatedXY ? 25.0f : 10.0f);
			if (Environment.Size2D() > 2000.0 && bKeepingUp)	// above ~2 kN
			{
				const float IntoForce = FMath::RadiansToDegrees(FMath::Atan2(-Environment.Y, -Environment.X));
				const float Delta = FMath::FindDeltaAngleDegrees(TargetHeading, IntoForce);
				// Losing ground (thrusters saturated): turn the bow in at up to three times the normal rate, as an
				// operator would. Every second beam-on to a current it can't hold is metres of drift.
				const float Rate = HeadingTurnRate * (bSaturatedXY ? 3.0f : 1.0f) * DeltaTime;
				TargetHeading = FRotator::NormalizeAxis(TargetHeading + FMath::Clamp(Delta, -Rate, Rate));
			}
		}
	}

	// How fast the set heading is turning (rad/s): the ship is asked to turn at that rate, so the damping term must
	// not brake it, and the hull's own yaw damping at that rate is pushed against directly (feed-forward).
	// Otherwise the integral builds up during a long turn and the heading overshoots when the target stops.
	const double TargetRate = FMath::DegreesToRadians(FMath::FindDeltaAngleDegrees(PreviousTarget, TargetHeading)) / DeltaTime;

	const FVector ErrorWorld(FVector2D(Target - FilteredXY) / 100.0, 0.0);	// m
	const FVector VelocityWorld = Hull->GetPhysicsLinearVelocity() / 100.0;	// m/s
	const float HeadingError = FMath::FindDeltaAngleDegrees(FilteredHeading, TargetHeading);
	const double YawRate = Hull->GetPhysicsAngularVelocityInRadians().Z;	// rad/s

	PositionErrorM = ErrorWorld.Size2D();
	HeadingErrorDeg = HeadingError;

	// --- 2. Controller: a second-order response with the chosen natural period ----------------------------------
	// Position in WORLD axes as a wanted acceleration (w^2 e - 2 zeta w v + integral), so the integral (the steady
	// push of the current, as an acceleration) stays right while the ship turns; then turned into the ship's axes
	// and multiplied by the mass (plus added mass) of each axis. Heading as a moment.
	const double Mass = Hull->GetMass();
	const double Izz = FMath::Max(Hull->GetInertiaTensor().Z / 10000.0, 1.0);	// kg*cm^2 -> kg*m^2
	const double MSurge = Mass * (1.0 + (Prop ? Prop->AddedMassSurge : 0.05));
	const double MSway = Mass * (1.0 + (Prop ? Prop->AddedMassSway : 0.9));
	const double IYaw = Izz * (1.0 + (Prop ? Prop->AddedInertiaYaw : 0.6));
	const double Wp = 2.0 * PI / PositionPeriod;
	const double Wy = 2.0 * PI / HeadingPeriod;
	const FVector Max(MaxSurgeKN * 1000.0, MaxSwayKN * 1000.0, MaxYawKNm * 1000.0);

	// Anti-windup: the integral never asks for more than the strongest axis could give, and it stops building
	// while the thrusters are saturated (conditional integration). Otherwise, during a long saturation (beam-on
	// in a strong current), it piles up a push the ship no longer needs once it has turned its bow into the
	// weather, and drives it past the set point.
	const double MaxAccel = FMath::Max(Max.X / MSurge, Max.Y / MSway);
	const double Ki = bSaturatedXY ? 0.0 : Wp * Wp * Wp / 8.0;
	const FVector2D IntegralXY = (FVector2D(Integral.X, Integral.Y) + FVector2D(ErrorWorld) * (Ki * DeltaTime)).ClampAxes(-MaxAccel, MaxAccel);
	Integral.X = IntegralXY.X;
	Integral.Y = IntegralXY.Y;
	const FVector AccelWorld = ErrorWorld * (Wp * Wp) - VelocityWorld * (2.0 * Damping * Wp) + FVector(IntegralXY, 0.0);
	const FVector AccelBody = Yaw.UnrotateVector(AccelWorld);

	const double KpYaw = IYaw * Wy * Wy;
	// Heading integral: only while the set heading stands still (and the moment isn't saturated). It is there for
	// steady disturbances at a fixed heading; during a turn the lag comes from the hull's damping, which stops
	// with the turn, so integrating it would leave a push that overshoots the new heading.
	const bool bTargetTurning = FMath::Abs(TargetRate) > 0.5 * FMath::DegreesToRadians(HeadingTurnRate);	// a real turn, not the slow drift of the target
	// ...and only near the set heading (within 5 deg): a big error is a turn in progress, not a steady push.
	const bool bIntegrateYaw = !bSaturatedYaw && !bTargetTurning && FMath::Abs(HeadingError) < 5.0f;
	Integral.Z = FMath::Clamp(Integral.Z + (bIntegrateYaw ? KpYaw * Wy / 8.0 : 0.0) * FMath::DegreesToRadians(HeadingError) * DeltaTime, -Max.Z, Max.Z);
	FVector Wanted(MSurge * AccelBody.X, MSway * AccelBody.Y,
		KpYaw * FMath::DegreesToRadians(HeadingError) - 2.0 * Damping * IYaw * Wy * (YawRate - TargetRate) + Integral.Z
		+ (Prop ? Prop->YawDamping : 60.0) * 1.0e6 * TargetRate);
	Wanted -= WindFeedForward;	// push back against the wind as it is measured (same units: thrust before added mass)

	// --- 3. Allocation: heading first, then position ------------------------------------------------------------
	// Like real DP allocation weights: the turning moment is guaranteed (a ship that can't control its heading
	// can't turn its bow into the current either), then the horizontal push is scaled to fit, keeping its direction.
	bSaturatedYaw = FMath::Abs(Wanted.Z) >= Max.Z;
	Wanted.Z = FMath::Clamp(Wanted.Z, -Max.Z, Max.Z);
	const double Over = FMath::Max(FMath::Abs(Wanted.X) / Max.X, FMath::Abs(Wanted.Y) / Max.Y);
	bSaturatedXY = Over > 1.0;
	if (Over > 1.0)
	{
		Wanted.X /= Over;
		Wanted.Y /= Over;
	}
	Thrust += (Wanted - Thrust) * Lag;
	ThrustFraction = FVector(Thrust.X / Max.X, Thrust.Y / Max.Y, Thrust.Z / Max.Z);

	// Applied like the propulsion's forces: divided by (1 + added mass) per axis (see UMarinePropulsionComponent).
	const FVector Force = Yaw.RotateVector(FVector(Thrust.X * Mass / MSurge, Thrust.Y * Mass / MSway, 0.0));
	Hull->AddForce(Force * 100.0);																	// N -> kg*cm/s^2
	Hull->AddTorqueInRadians(FVector(0.0, 0.0, Thrust.Z * Izz / IYaw * 10000.0));					// N*m -> kg*cm^2/s^2
}
