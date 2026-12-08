// MaritimeSim - simple floating crate, the test case for buoyancy.

#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "BuoyantCrate.generated.h"

class UStaticMeshComponent;
class UHullBuoyancyComponent;

/**
 * A 1 m wooden crate that floats. Drop it in the level above the sea and press Play.
 *
 * Test case first, ship later: a box has known numbers (1 m3, 400 kg), so the result can be checked by hand.
 * Archimedes says it floats when the water it displaces weighs as much as the crate:
 *     submerged volume = mass / water density = 400 / 1025 = 0.39 m3  ->  ~39 cm under water.
 * If the crate settles about 39 cm deep in calm water, the buoyancy code is right.
 */
UCLASS()
class MARITIMESIM_API ABuoyantCrate : public AActor
{
	GENERATED_BODY()

public:
	ABuoyantCrate();

	/** Wood is ~400-700 kg/m3. Try 1100 (denser than sea water): the crate should sink. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Crate", meta = (ClampMin = "1.0", Units = "kg"))
	float MassKg = 400.0f;

	virtual void OnConstruction(const FTransform& Transform) override;

private:
	UPROPERTY(VisibleAnywhere, Category = "Crate")
	TObjectPtr<UStaticMeshComponent> Mesh;

	UPROPERTY(VisibleAnywhere, Category = "Crate")
	TObjectPtr<UHullBuoyancyComponent> Buoyancy;
};
