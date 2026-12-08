// MaritimeSim - dynamic positioning (DP): holds a vessel on a spot and heading with its thrusters.

#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "DynamicPositioningComponent.generated.h"

class UPrimitiveComponent;
class UMarinePropulsionComponent;
class UWindLoadComponent;

/**
 * What a DP system does on an offshore vessel during ROV work: keep the ship over the worksite (position and
 * heading) against current, wind and waves using its thrusters, without anchors. Same structure as a real
 * system (Kongsberg K-Pos and the like), simplified:
 *  1. Measurement + WAVE FILTER: position and heading are smoothed so the thrusters don't chase every wave
 *     (the wave-frequency motion is too fast and too big to fight; real systems use a Kalman filter).
 *  2. CONTROLLER: one PID per axis in the ship's own axes (surge, sway, yaw). Gains come from the ship's mass
 *     (plus added mass) and a chosen natural period (~1 min, typical DP tuning): Kp = M w^2, Kd = 2 zeta M w.
 *     The integral term builds up the steady push of the current, so the ship ends up exactly on the spot.
 *  3. THRUST ALLOCATION: forward/back force, sideways force and turning moment, limited by what the thrusters can
 *     give (two azimuths aft + a bow tunnel thruster); if one axis asks too much, all are scaled together so
 *     the push keeps its direction. Thrusters spin up with a lag of a few seconds.
 *  4. WIND FEED-FORWARD: the measured wind load is added to the thrust demand directly (see bWindFeedForward).
 * Server only (it simulates); its state is replicated for the readouts.
 */
UCLASS(ClassGroup = (Maritime), meta = (BlueprintSpawnableComponent))
class MARITIMESIM_API UDynamicPositioningComponent : public UActorComponent
{
	GENERATED_BODY()

public:
	UDynamicPositioningComponent();

	virtual void BeginPlay() override;
	virtual void TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction) override;
	virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const override;

	/** Starts holding the current position and heading. */
	void Engage();
	void Disengage();
	bool IsEngaged() const { return bEngaged; }

	/** Horizontal distance from the set point (m) and heading error (deg), after the wave filter. */
	float GetPositionErrorM() const { return PositionErrorM; }
	float GetHeadingErrorDeg() const { return HeadingErrorDeg; }
	/** Thrust in use as a fraction of the maximum: surge, sway, yaw (-1..1). */
	FVector GetThrustFraction() const { return ThrustFraction; }
	FVector2D GetTarget() const { return Target; }
	float GetTargetHeading() const { return TargetHeading; }

	/** Total forward/astern thrust of the main (azimuth) thrusters. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "DP", meta = (ClampMin = "1.0"))
	float MaxSurgeKN = 110.0f;

	/** Sideways thrust: azimuths turned sideways plus the bow tunnel thruster. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "DP", meta = (ClampMin = "1.0"))
	float MaxSwayKN = 50.0f;

	/** Turning moment (kN*m): bow thruster and the azimuths working against each other. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "DP", meta = (ClampMin = "1.0"))
	float MaxYawKNm = 900.0f;

	/** Natural period of the position loop (s). Longer = softer, less thruster work; shorter = tighter. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "DP|Tuning", meta = (ClampMin = "10.0", Units = "s"))
	float PositionPeriod = 60.0f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "DP|Tuning", meta = (ClampMin = "10.0", Units = "s"))
	float HeadingPeriod = 40.0f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "DP|Tuning", meta = (ClampMin = "0.3", ClampMax = "2.0"))
	float Damping = 0.9f;

	/** Wave filter time constant (s): motion faster than this is not fought. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "DP|Tuning", meta = (ClampMin = "0.0", Units = "s"))
	float WaveFilterTime = 4.0f;

	/**
	 * Minimum-power heading ("weathervaning"): the set heading turns slowly so the bow points into the RESULTANT
	 * environmental force: the current's drag on the hull (from the ship's current meter) plus the wind's push
	 * (from the anemometer). A hull takes ~20x less drag head-on than broadside, so a ship that can't hold a beam
	 * current can hold the same current bow-on. Real DP systems offer this mode; the operator can also fix the heading.
	 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "DP")
	bool bMinimumPowerHeading = true;

	/**
	 * Wind feed-forward: the wind load measured by the anemometer is countered right away, before the ship has
	 * moved (standard on real DP systems; without it a gust has to push the ship off before the PID reacts).
	 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "DP")
	bool bWindFeedForward = true;

	/** Fastest the set heading turns in minimum-power mode (deg/s). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "DP", meta = (ClampMin = "0.05", ClampMax = "3.0"))
	float HeadingTurnRate = 0.5f;

	/** Thruster spin-up/azimuth turning lag (s). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "DP|Tuning", meta = (ClampMin = "0.1", Units = "s"))
	float ThrusterLag = 3.0f;

private:
	TWeakObjectPtr<UPrimitiveComponent> Body;
	TWeakObjectPtr<UMarinePropulsionComponent> Propulsion;
	TWeakObjectPtr<UWindLoadComponent> Wind;

	UPROPERTY(Replicated)
	bool bEngaged = false;

	UPROPERTY(Replicated)
	FVector2D Target = FVector2D::ZeroVector;	// world XY, cm

	UPROPERTY(Replicated)
	float TargetHeading = 0.0f;

	UPROPERTY(Replicated)
	float PositionErrorM = 0.0f;

	UPROPERTY(Replicated)
	float HeadingErrorDeg = 0.0f;

	UPROPERTY(Replicated)
	FVector ThrustFraction = FVector::ZeroVector;

	FVector2D FilteredXY = FVector2D::ZeroVector;	// cm
	float FilteredHeading = 0.0f;
	FVector Integral = FVector::ZeroVector;			// world X/Y wanted acceleration (m/s^2), yaw moment (N*m)
	FVector Thrust = FVector::ZeroVector;			// N, N, N*m actually delivered (after the lag)
	FVector WindFeedForward = FVector::ZeroVector;	// N, N, N*m: the measured wind load, lightly smoothed
	bool bSaturatedXY = false;						// last allocation had to scale the horizontal push down
	bool bSaturatedYaw = false;
};
