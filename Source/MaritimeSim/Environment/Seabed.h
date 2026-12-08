// MaritimeSim - procedural sea floor.

#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "Seabed.generated.h"

class UProceduralMeshComponent;
class UMaterialInterface;

/**
 * The sea floor: a shallow shelf around the origin that slopes down into deep water along +X.
 *
 * Why it matters:
 *  - visuals: a transparent water material needs something behind it. The water color depends on how much
 *    water the light crosses, so shallow areas look clear/turquoise and deep areas dark blue;
 *  - physics: it has collision, so things that sink land on it (and later the mini-sub can't dive through);
 *  - simulation: GetDepthAt() gives the water depth anywhere, like an echo sounder or a nautical chart.
 *
 * The floor height is a formula of (x, y): a smooth slope plus Perlin noise for bumps. Same position in =
 * same height out, so it never needs to be stored. Real projects often load bathymetry data instead
 * (survey grids, GEBCO, nautical charts) and sample it the same way.
 */
UCLASS()
class MARITIMESIM_API ASeabed : public AActor
{
	GENERATED_BODY()

public:
	ASeabed();

	virtual void OnConstruction(const FTransform& Transform) override;

	/** Depth of the sheltered shelf around the origin (anchorage depths near the coast are typically 20-50 m). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Seabed", meta = (ClampMin = "0.5", Units = "m"))
	float ShallowDepth = 30.0f;

	/** Depth far out along +X. Offshore ROV work happens in hundreds to thousands of meters. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Seabed", meta = (ClampMin = "1.0", Units = "m"))
	float DeepDepth = 300.0f;

	/** Where the slope starts and ends, measured along X from the actor. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Seabed", meta = (Units = "m"))
	float SlopeStart = 200.0f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Seabed", meta = (Units = "m"))
	float SlopeEnd = 1000.0f;

	/** Height of the random bumps (sand ripples, rocks). 0 = perfectly smooth. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Seabed", meta = (ClampMin = "0.0", Units = "m"))
	float BumpHeight = 3.0f;

	/** Size of the drawn (and collidable) floor. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Seabed|Mesh", meta = (ClampMin = "100.0", Units = "m"))
	float SizeMeters = 4000.0f;

	/** Grid cells per side. 200 over 4 km = one vertex every 20 m. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Seabed|Mesh", meta = (ClampMin = "8", ClampMax = "512"))
	int32 Resolution = 200;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Seabed|Mesh")
	TObjectPtr<UMaterialInterface> SeabedMaterial;

	/** Water depth (m) below the calm sea at a world XY position. Positive number, like a chart. */
	UFUNCTION(BlueprintPure, Category = "Seabed")
	float GetDepthAt(const FVector2D& WorldXY) const;

private:
	/** Floor height relative to the actor (cm, negative = below), at a position relative to the actor (cm). */
	double FloorHeightLocal(double X, double Y) const;

	void BuildMesh();

	UPROPERTY(VisibleAnywhere, Category = "Seabed|Mesh")
	TObjectPtr<UProceduralMeshComponent> Mesh;

	/** Stones and boulders, made around the vehicles as they go. */
	UPROPERTY(VisibleAnywhere, Category = "Seabed|Rocks")
	TObjectPtr<class USeabedRocksComponent> Rocks;

public:
	USeabedRocksComponent* GetRocks() const { return Rocks; }
};
