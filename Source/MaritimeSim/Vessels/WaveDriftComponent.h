// MaritimeSim - mean wave drift force on a ship.

#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "WaveDriftComponent.generated.h"

class UPrimitiveComponent;
class UMarinePropulsionComponent;

/**
 * Waves do two things to a floating ship. The first-order forces rock it back and forth at the wave period and
 * average to zero (the buoyancy probes give those). The SECOND-ORDER force is small but does not average out: a
 * hull reflects part of each wave, and reflecting a wave means being pushed by it. This steady "mean wave drift
 * force" is what makes a ship drift down-wave, and together with wind and current it is what a DP system has to
 * hold against.
 *
 * Model (Maruo's far-field formula for a reflecting wall, per wave component of amplitude A):
 *     F = 1/2 * rho * g * A^2 * (wall length) * R^2 * cos^2(angle of incidence),   pushing square to the wall
 * The hull is taken as two walls: its SIDE (length L) is pushed sideways by the part of the wave coming across,
 * its END (width B) along the axis by the part coming along it. So a wave on the quarter pushes mostly sideways,
 * as on a real hull, and only a little ahead.
 * R^2 = how much of the wave the wall reflects. Short waves are stopped; long swell passes: under the hull if it
 * is deep against the draft T, and "through" it if it is long against the hull's thickness b behind that wall
 * (the ship rides it instead of reflecting it): R^2 = (1 - exp(-2 k T)) * (k b / 2)^2 / (1 + (k b / 2)^2).
 * In an irregular sea the components add up: F = rho g L R^2 m0, i.e. proportional to Hs^2.
 * Not modelled: the slowly varying part (wave groups), which makes real DP footprints wander.
 */
UCLASS(ClassGroup = (Maritime), meta = (BlueprintSpawnableComponent))
class MARITIMESIM_API UWaveDriftComponent : public UActorComponent
{
	GENERATED_BODY()

public:
	UWaveDriftComponent();

	virtual void BeginPlay() override;
	virtual void TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction) override;

	/** Hull draft (m). 0 = ask the vessel (design draft). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Wave drift", meta = (ClampMin = "0.0", Units = "m"))
	float DraftM = 0.0f;

	/** Multiplier on the force (1 = the formula above; a fine-lined hull reflects less than a wall). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Wave drift", meta = (ClampMin = "0.0", ClampMax = "2.0"))
	float Scale = 1.0f;

	/** Mean drift force right now in the ship's axes: surge (N), sway (N). */
	FVector2D GetForce() const { return Force; }

private:
	TWeakObjectPtr<UPrimitiveComponent> Body;
	TWeakObjectPtr<UMarinePropulsionComponent> Propulsion;
	double LengthM = 30.0;
	double BeamM = 8.0;
	FVector2D Force = FVector2D::ZeroVector;
};
