// MaritimeSim - buoyancy (floating) for any physics-simulated actor.
//
// Named "Hull..." because the engine's Water plugin already has a BuoyancyComponent.h / UBuoyancyComponent,
// and both header file names and reflected type names must be unique across the whole engine.

#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "HullBuoyancyComponent.generated.h"

class UPrimitiveComponent;
class UOceanSubsystem;

/**
 * Makes the owning actor float on the ocean.
 *
 * Add it to any actor whose root component simulates physics (a crate, a buoy, later the ship hull).
 * The component doesn't move anything directly: it only pushes the body with forces every frame and lets
 * the physics engine integrate them, so collisions, mass and inertia keep working as usual.
 *
 * How it works: a few probe points are spread under the hull. Each frame, every probe asks UOceanSubsystem
 * how high the water is above it:
 *  - probe under water  -> push up (Archimedes: the water pushes with the weight of the water displaced)
 *                          and slow down (water drag);
 *  - probe above water  -> nothing.
 * Because each probe pushes at its own position, a hull that is deeper on one side gets more lift on that
 * side, which tilts it back. That is what makes it roll and pitch with the waves instead of only bobbing.
 *
 * This is the standard "probe/pontoon" approach used in games and real-time simulators. Engineering tools
 * integrate pressure over every triangle of the hull instead: more exact, much more expensive.
 */
UCLASS(ClassGroup = (MaritimeSim), meta = (BlueprintSpawnableComponent))
class MARITIMESIM_API UHullBuoyancyComponent : public UActorComponent
{
	GENERATED_BODY()

public:
	UHullBuoyancyComponent();

	/**
	 * Volume of water the hull pushes away when fully under water. Together with the body's mass it decides
	 * how deep it floats: it sinks until the water displaced weighs as much as the body.
	 * 0 = take it from the size of the body's bounding box (fine for a box, too much for a pointed hull).
	 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Buoyancy", meta = (ClampMin = "0.0", DisplayName = "Displaced Volume (m3)"))
	float DisplacedVolume = 0.0f;

	/** Sea water is ~1025 kg/m3 (salt makes it denser than fresh water, 1000). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Buoyancy", meta = (ClampMin = "1.0"))
	float WaterDensity = 1025.0f;

	/**
	 * How strongly the water slows the body down (per second). Higher = calmer, stops bobbing sooner.
	 * Without it the body would bounce on the water forever, like a spring with nothing to stop it.
	 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Buoyancy", meta = (ClampMin = "0.0"))
	float LinearDrag = 1.5f;

	/**
	 * How much of LinearDrag also applies sideways/forward (1 = same as vertical). Set it to 0 when another
	 * component models horizontal resistance properly, like UMarinePropulsionComponent on a ship (a hull slides
	 * forward far more easily than sideways, which one uniform number can't express).
	 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Buoyancy", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	float HorizontalDragScale = 1.0f;

	/** Same idea for rotation: stops it from rocking forever. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Buoyancy", meta = (ClampMin = "0.0"))
	float AngularDrag = 1.0f;

	/**
	 * Smith effect (ships): depth at which the wave pressure is taken, about the hull's draft. 0 = the visible
	 * surface height (right for small things that ride every wave, like a crate; too much for a hull, which feels
	 * the pressure on its bottom, weaker than at the surface). See UOceanSubsystem::GetPressureHeightAt.
	 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Buoyancy|Ship", meta = (ClampMin = "0.0", Units = "m"))
	float PressureDepthM = 0.0f;

	/**
	 * Ships: damp heave, roll, pitch and yaw each with its own rate (1/s) instead of one number for all. A real
	 * hull is very different on each: heave and pitch make big waves and die out in a cycle or two (damping
	 * ratio 0.3-0.5), while roll makes almost none and goes on for many cycles (0.05-0.1) - which is why ships
	 * roll so much when the waves come at their natural roll period. Rate = 2 x damping ratio x natural frequency.
	 * Replaces Linear Drag (vertically) and Angular Drag.
	 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Buoyancy|Ship")
	bool bSeparateDamping = false;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Buoyancy|Ship", meta = (ClampMin = "0.0", EditCondition = "bSeparateDamping"))
	float HeaveDamping = 1.5f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Buoyancy|Ship", meta = (ClampMin = "0.0", EditCondition = "bSeparateDamping"))
	float RollDamping = 0.2f;

	/**
	 * Roll damping that grows with the roll rate (1/rad): angular deceleration = RollDamping * p + this * p * |p|.
	 * Mostly the bilge keels: the fins along the turn of the bilge shed vortices, and that drag grows with the square
	 * of their speed through the water (Ikeda's roll damping components). Small rolls feel almost only the linear
	 * part; large rolls near resonance are held down much harder, as on a real hull. Equivalent linear rate at a roll
	 * of amplitude A and frequency w: RollDamping + 8 / (3 pi) * this * w * A.
	 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Buoyancy|Ship", meta = (ClampMin = "0.0", EditCondition = "bSeparateDamping"))
	float RollQuadraticDamping = 0.0f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Buoyancy|Ship", meta = (ClampMin = "0.0", EditCondition = "bSeparateDamping"))
	float PitchDamping = 1.0f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Buoyancy|Ship", meta = (ClampMin = "0.0", EditCondition = "bSeparateDamping"))
	float YawDamping = 0.4f;

	/**
	 * Probe positions relative to the actor (cm). Leave empty to generate a grid filling the body's bounding
	 * box (two layers of ProbesPerSide x ProbesPerSide points). A ship fills them in to follow its hull shape.
	 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Buoyancy|Probes")
	TArray<FVector> Probes;

	/**
	 * Optional: how much hull volume each probe stands for (any scale, only the ratios matter). Must have one
	 * entry per probe, otherwise all probes count the same. A probe in the narrow bow gets a small weight,
	 * one amidships a big one, so the lift is distributed like on the real hull.
	 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Buoyancy|Probes")
	TArray<float> ProbeWeights;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Buoyancy|Probes", meta = (ClampMin = "2", ClampMax = "8"))
	int32 ProbesPerSide = 3;

	/** Draws the probes while playing: blue = under water, red = in the air. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Buoyancy|Debug")
	bool bDrawProbes = true;

	/** Fraction of the hull currently under water (0 = flying, 1 = fully submerged). */
	UFUNCTION(BlueprintPure, Category = "Buoyancy")
	float GetSubmergedFraction() const { return SubmergedFraction; }

protected:
	virtual void BeginPlay() override;
	virtual void TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction) override;

private:
	void SetupProbes();

	UPROPERTY()
	TObjectPtr<UPrimitiveComponent> Body;	// the physics body we push (the actor's root)

	// Height (cm) over which a probe goes from "dry" to "fully wet": the height of the hull.
	float ProbeHeight = 100.0f;
	float VolumeM3 = 1.0f;
	float SubmergedFraction = 0.0f;
};
