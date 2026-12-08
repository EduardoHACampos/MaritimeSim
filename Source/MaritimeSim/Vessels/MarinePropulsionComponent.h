// MaritimeSim - propeller, rudder and hull drag for a surface vessel.

#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "MarinePropulsionComponent.generated.h"

class UPrimitiveComponent;

/**
 * Moves a floating hull in the horizontal plane: propeller thrust, rudder force and water resistance.
 * Vertical motion (floating, heave, roll, pitch) is UHullBuoyancyComponent's job; the two run side by side.
 *
 * Model (a simplified version of the standard ship manoeuvring models, e.g. Fossen's 3-DOF model):
 * forces are computed in the ship's own axes, because a hull behaves very differently along each one:
 *  - surge (forward/back, X): streamlined, low resistance;
 *  - sway (sideways, Y): a flat wall of hull, ~20x more resistance, which is what makes a ship go where it
 *    points instead of sliding like a puck on ice;
 *  - yaw (turning about Z): damped by the water around the hull.
 * Resistance grows with speed squared (quadratic drag), like real hydrodynamic drag.
 *
 * Inputs are normalized commands (-1..1), set by whoever drives the ship: the player, an autopilot or a
 * dynamic-positioning controller. This component doesn't care which, that keeps control separate from physics.
 */
UCLASS(ClassGroup = (MaritimeSim), meta = (BlueprintSpawnableComponent))
class MARITIMESIM_API UMarinePropulsionComponent : public UActorComponent
{
	GENERATED_BODY()

public:
	UMarinePropulsionComponent();

	/** -1 = full astern, 0 = stop, 1 = full ahead. */
	UFUNCTION(BlueprintCallable, Category = "Propulsion")
	void SetThrottle(float Value) { Throttle = FMath::Clamp(Value, -1.0f, 1.0f); }

	/** -1 = hard to port (left), 1 = hard to starboard (right). */
	UFUNCTION(BlueprintCallable, Category = "Propulsion")
	void SetRudder(float Value) { Rudder = FMath::Clamp(Value, -1.0f, 1.0f); }

	UFUNCTION(BlueprintPure, Category = "Propulsion")
	float GetThrottle() const { return Throttle; }

	UFUNCTION(BlueprintPure, Category = "Propulsion")
	float GetRudderAngleDeg() const { return Rudder * MaxRudderAngle; }

	/** Speed through the water along the bow direction, in knots (1 kn = 1 nautical mile/h = 0.514 m/s). */
	UFUNCTION(BlueprintPure, Category = "Propulsion")
	float GetSpeedKnots() const { return SurgeSpeed * 1.94384f; }

	/** Compass-style heading, 0-360, clockwise. In this project +X is north. */
	UFUNCTION(BlueprintPure, Category = "Propulsion")
	float GetHeadingDeg() const;

	/** Turning rate in degrees per second, positive = turning to starboard. */
	UFUNCTION(BlueprintPure, Category = "Propulsion")
	float GetYawRateDeg() const { return YawRateDeg; }

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Propulsion", meta = (ClampMin = "0.0", DisplayName = "Max Thrust (kN)"))
	float MaxThrustKN = 400.0f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Propulsion", meta = (ClampMin = "0.0", ClampMax = "60.0", Units = "deg"))
	float MaxRudderAngle = 35.0f;

	/** Rudder side force at full rudder, per (m/s)^2 of water flowing past it. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Propulsion|Rudder", meta = (ClampMin = "0.0", DisplayName = "Rudder Force (kN per (m/s)^2)"))
	float RudderForceCoefficient = 4.0f;

	/**
	 * Part of the propeller thrust that hits the rudder as fast water (prop wash). It lets a ship turn even
	 * when nearly stopped, as long as the propeller is turning ahead.
	 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Propulsion|Rudder", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	float PropWashFraction = 0.25f;

	/** Forward resistance per (m/s)^2. With 400 kN of thrust, 8.2 gives a top speed of ~7 m/s (~13.6 kn). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Propulsion|Hull", meta = (ClampMin = "0.0", DisplayName = "Surge Drag (kN per (m/s)^2)"))
	float SurgeDrag = 8.2f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Propulsion|Hull", meta = (ClampMin = "0.0", DisplayName = "Sway Drag (kN per (m/s)^2)"))
	float SwayDrag = 160.0f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Propulsion|Hull", meta = (ClampMin = "0.0", DisplayName = "Yaw Damping (MN*m per rad/s)"))
	float YawDamping = 130.0f;

	/**
	 * Added mass: to accelerate a hull you also have to accelerate the water around it, so it behaves as if
	 * it were heavier. Given as a fraction of the ship's own mass (or inertia, for yaw). A streamlined hull
	 * pushes little water forward (~5%), but sideways it drags along a huge slab of water (~80-100%).
	 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Propulsion|Added Mass", meta = (ClampMin = "0.0", ClampMax = "3.0"))
	float AddedMassSurge = 0.05f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Propulsion|Added Mass", meta = (ClampMin = "0.0", ClampMax = "3.0"))
	float AddedMassSway = 0.9f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Propulsion|Added Mass", meta = (ClampMin = "0.0", ClampMax = "3.0"))
	float AddedInertiaYaw = 0.6f;

protected:
	virtual void BeginPlay() override;
	virtual void TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction) override;

private:
	UPROPERTY()
	TObjectPtr<UPrimitiveComponent> Body;

	float Throttle = 0.0f;
	float Rudder = 0.0f;

	double HalfLengthCm = 3000.0;	// distance from the middle of the hull to the rudder, taken from its bounds
	float SurgeSpeed = 0.0f;		// m/s
	float YawRateDeg = 0.0f;
	float LastHeadingDeg = -1.0f;	// multiplayer client: turn rate from the heading change
};
