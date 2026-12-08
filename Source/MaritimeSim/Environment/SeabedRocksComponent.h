// MaritimeSim - stones and boulders lying on the sea floor, made around the vehicles as they go.

#pragma once

#include "CoreMinimal.h"
#include "Components/SceneComponent.h"
#include "SeabedRocksComponent.generated.h"

class UProceduralMeshComponent;
class UMaterialInstanceDynamic;

/**
 * Stones and boulders on the seabed: many fist-sized stones, fewer large ones, some in clumps, half buried and dusted with
 * sediment (the seabed's own sand material, darker). The floor is 4 km across, so rocks are made only where someone can
 * see them: in 32 m tiles within ~60 m of every ROV and of the camera, each tile from its own fixed random seed, so a tile
 * always gets the same rocks and every machine in a network game makes the same ones. They have collision (a ROV lands on
 * them, the sonar sees them). None lie within a few metres of the work sites the scenarios place (actors tagged
 * KeepSeabedClear: the valve manifold, the survey marker).
 */
UCLASS(ClassGroup = (Maritime), meta = (BlueprintSpawnableComponent))
class MARITIMESIM_API USeabedRocksComponent : public USceneComponent
{
	GENERATED_BODY()

public:
	USeabedRocksComponent();

	virtual void TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction) override;

	/** Rocks per 100 m^2 of seabed. 0 = none. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Rocks", meta = (ClampMin = "0.0", ClampMax = "50.0"))
	float RocksPer100m2 = 8.0f;

	/** The largest boulder, across (m). Most are far smaller. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Rocks", meta = (ClampMin = "0.2", ClampMax = "5.0", Units = "m"))
	float MaxSizeM = 1.8f;

	/** Rocks are made within this distance of every ROV and of the camera (beyond what anyone sees under water). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Rocks", meta = (ClampMin = "20.0", Units = "m"))
	float RadiusM = 60.0f;

	/** No rocks this close to an actor tagged KeepSeabedClear. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Rocks", meta = (ClampMin = "0.0", Units = "m"))
	float ClearRadiusM = 8.0f;

	/** Sediment-dusted rock: the seabed's sand, darker. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Rocks")
	FLinearColor RockTint = FLinearColor(0.30f, 0.28f, 0.25f);

	/** Tag for actors that need clear seabed around them (work sites). */
	static const FName KeepClearTag;

	/** Rocks there now within a radius (cm) of a point, seen from above (for tests). */
	int32 CountRocksNear(const FVector2D& At, double RadiusCm) const;
	int32 GetRockCount() const;

private:
	void BuildTile(const FIntPoint& Tile);
	UProceduralMeshComponent* TakeMesh();

	UPROPERTY(Transient)
	TArray<TObjectPtr<UProceduralMeshComponent>> Pool;	// tile meshes, reused as the vehicles move on

	UPROPERTY(Transient)
	TObjectPtr<UMaterialInstanceDynamic> RockMID;

	TMap<FIntPoint, int32> TileMesh;					// tile -> its mesh in Pool
	TMap<FIntPoint, double> TileLastNeeded;
	TMap<FIntPoint, TArray<FVector2D>> TileRocks;		// where each tile's rocks are (centres), for tests
	TArray<int32> FreeMeshes;
	TArray<FVector2D> KeepClear;
	double NextUpdate = 0.0;
	static constexpr double TileCm = 3200.0;
};
