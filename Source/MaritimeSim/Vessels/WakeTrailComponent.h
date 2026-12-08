// MaritimeSim - foam wake left behind a moving vessel.

#pragma once

#include "CoreMinimal.h"
#include "ProceduralMeshComponent.h"
#include "WakeTrailComponent.generated.h"

/**
 * A ribbon of foam on the water behind a vessel. It records where the stern has been, draws a strip along
 * that path that follows the waves, widens with distance and fades out with age.
 *
 * The strip widens at the Kelvin angle: a ship's wake always spreads at about 19.5 degrees each side of the
 * track, whatever the speed or size of the ship (Lord Kelvin, 1887; the same V behind a duck and a tanker).
 * Across the strip the foam is strongest in the middle (propeller wash) and along the two arms of the V.
 *
 * It is a component that draws itself in world space (absolute location), so the trail stays where it was
 * left instead of moving with the ship. Production games usually do wakes with particles (Niagara) and/or by
 * writing into a render target that the water material reads; this is the simple, readable version.
 */
UCLASS(ClassGroup = (MaritimeSim), meta = (BlueprintSpawnableComponent))
class MARITIMESIM_API UWakeTrailComponent : public UProceduralMeshComponent
{
	GENERATED_BODY()

public:
	UWakeTrailComponent(const FObjectInitializer& ObjectInitializer);

	/** Where the wake starts, relative to the owning actor (cm): the stern. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Wake")
	FVector SternOffset = FVector(-4250.0, 0.0, 0.0);

	/** Width of the trail right behind the stern (about the ship's beam). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Wake", meta = (ClampMin = "10.0", Units = "cm"))
	float StartWidth = 1500.0f;

	/** How long a piece of trail stays visible. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Wake", meta = (ClampMin = "1.0", Units = "s"))
	float Lifetime = 50.0f;

	/** A new trail point is added every time the stern moves this far. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Wake", meta = (ClampMin = "50.0", Units = "cm"))
	float PointSpacing = 500.0f;

	/** Speed at which the foam is at full strength; slower = fainter. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Wake", meta = (ClampMin = "0.1", Units = "m/s"))
	float FullFoamSpeed = 6.0f;

	/** Below this speed through the water (ahead or astern) there is no foam trail. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Wake", meta = (ClampMin = "0.0", Units = "m/s"))
	float MinFoamSpeed = 1.0f;

protected:
	virtual void TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction) override;

private:
	struct FTrailPoint
	{
		FVector2D Position;	// world XY, cm
		double BornTime;	// world time when it was laid down
		float Strength;		// 0-1, from the speed at that moment
	};

	void RebuildMesh(const FVector2D& Head, float HeadStrength, double Now);

	TArray<FTrailPoint> Points;	// oldest first
	float SmoothedSpeed = 0.0f;	// m/s along the ship's axis
};
