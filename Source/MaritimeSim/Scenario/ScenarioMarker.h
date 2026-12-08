// MaritimeSim - a target on the seabed or in mid-water for the demo scenarios.

#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "ScenarioMarker.generated.h"

class UStaticMeshComponent;
class UStaticMesh;
class UMaterialInterface;

/**
 * A survey marker of the kind dropped to mark a subsea worksite: a weighted yellow post with a reflective top
 * (painted so lamps pick it out). Placed by the scenario director; replicated so every player sees it.
 */
UCLASS()
class MARITIMESIM_API AScenarioMarker : public AActor
{
	GENERATED_BODY()

public:
	AScenarioMarker();

protected:
	virtual void BeginPlay() override;

private:
	UPROPERTY(VisibleAnywhere, Category = "Marker")
	TObjectPtr<UStaticMeshComponent> Post;

	UPROPERTY(VisibleAnywhere, Category = "Marker")
	TObjectPtr<UStaticMeshComponent> Top;

	UPROPERTY(VisibleAnywhere, Category = "Marker")
	TObjectPtr<UStaticMeshComponent> Base;

	UPROPERTY()
	TObjectPtr<UMaterialInterface> ShapeMaterial;
};
