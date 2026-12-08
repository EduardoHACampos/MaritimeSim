// MaritimeSim - wind force and moment on a ship's hull and superstructure.

#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "WindLoadComponent.generated.h"

class UPrimitiveComponent;
class UMarinePropulsionComponent;

/**
 * Wind load on the part of a ship above the water, the standard way ship manoeuvring models do it (Fossen,
 * "Handbook of Marine Craft Hydrodynamics and Motion Control", ch. 10; coefficients like Isherwood's / OCIMF):
 *
 *   relative wind = true wind - ship velocity (what the ship's anemometer measures)
 *   X (surge) = 1/2 rho_air Vr^2 A_front C_X  cos(angle)     pushes the ship astern in a head wind
 *   Y (sway)  = 1/2 rho_air Vr^2 A_side  C_Y  sin(angle)     the big one: the side of the ship is a sail
 *   N (yaw)   = -1/2 rho_air Vr^2 A_side L C_N sin(2 angle)  turns the ship beam-on to the wind
 *
 * (angle = where the relative wind comes from, 0 = dead ahead, 90 = starboard beam). The sin(2 angle) moment is
 * why a drifting ship lies beam-on to the wind. Forces go in with the same added-mass scaling as the propulsion.
 * Server applies the forces; every machine computes the readouts (anemometer) for the HUD.
 */
UCLASS(ClassGroup = (Maritime), meta = (BlueprintSpawnableComponent))
class MARITIMESIM_API UWindLoadComponent : public UActorComponent
{
	GENERATED_BODY()

public:
	UWindLoadComponent();

	virtual void BeginPlay() override;
	virtual void TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction) override;

	/** Projected area seen from dead ahead (m^2): hull above the waterline plus superstructure. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Wind", meta = (ClampMin = "0.0"))
	float FrontalAreaM2 = 80.0f;

	/** Projected area seen from the side (m^2). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Wind", meta = (ClampMin = "0.0"))
	float LateralAreaM2 = 200.0f;

	/** Height of the centre of the side area above the waterline (m): where the wind speed is taken. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Wind", meta = (ClampMin = "0.5", Units = "m"))
	float AreaHeightM = 5.0f;

	/** Depth below the waterline where the water resists the drift sideways (~half the draft): the heeling lever is the two. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Wind", meta = (ClampMin = "0.0", Units = "m"))
	float HeelResistanceDepthM = 1.35f;

	/** Typical ranges (Fossen): C_X 0.5-0.9, C_Y 0.7-0.95, C_N 0.05-0.2. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Wind|Coefficients", meta = (ClampMin = "0.0"))
	float SurgeCoefficient = 0.7f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Wind|Coefficients", meta = (ClampMin = "0.0"))
	float SwayCoefficient = 0.85f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Wind|Coefficients", meta = (ClampMin = "0.0"))
	float YawCoefficient = 0.1f;

	/** Wind load right now in the ship's axes: surge (N), sway (N), yaw moment (N*m). Also the DP's wind feed-forward. */
	FVector GetLoad() const { return Load; }

	/** Relative (apparent) wind speed (kn) and where it comes from relative to the bow (deg, + = starboard). */
	float GetRelativeWindKn() const { return RelativeWindKn; }
	float GetRelativeWindAngleDeg() const { return RelativeWindAngleDeg; }

private:
	TWeakObjectPtr<UPrimitiveComponent> Body;
	TWeakObjectPtr<UMarinePropulsionComponent> Propulsion;
	double LengthM = 30.0;
	FVector Load = FVector::ZeroVector;
	float RelativeWindKn = 0.0f;
	float RelativeWindAngleDeg = 0.0f;
};
