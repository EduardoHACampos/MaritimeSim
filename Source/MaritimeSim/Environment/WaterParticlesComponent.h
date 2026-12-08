// MaritimeSim - small things carried by the water: air bubbles and stirred-up silt, drawn as instanced specks.

#pragma once

#include "CoreMinimal.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "WaterParticlesComponent.generated.h"

class UMaterialInstanceDynamic;
class UMaterialInterface;
class AOceanSurface;

UENUM()
enum class EWaterParticleKind : uint8
{
	/** Air: rises faster the bigger it is, swells as the pressure drops, bursts at the surface. */
	Bubbles,
	/** Sediment: thrown up by a thruster jet, slowed by the water, carried by the current, settles back slowly. */
	Silt
};

/** A thruster's jet this frame: where the water leaves the duct, which way it goes, how fast (m/s). */
struct FWaterJet
{
	FVector Origin = FVector::ZeroVector;
	FVector Direction = FVector::ForwardVector;
	float SpeedMs = 0.0f;
};

/**
 * A pool of small particles, each an instance of the marine snow flake (a lumpy sphere 1 m across, scaled down) with the
 * marine snow material. They are lit like the flakes: by the lamps, by the daylight near the surface and by the water's
 * own glow, so in the deep only what the lamps reach shows, as in real ROV video. Thruster jets passing through push them.
 * Only a picture: no collision, nothing replicated, every machine that draws runs its own. Positions in world space.
 */
UCLASS(ClassGroup = (Maritime), meta = (BlueprintSpawnableComponent))
class MARITIMESIM_API UWaterParticlesComponent : public UInstancedStaticMeshComponent
{
	GENERATED_BODY()

public:
	UWaterParticlesComponent(const FObjectInitializer& ObjectInitializer);

	virtual void BeginPlay() override;
	virtual void TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction) override;

	UPROPERTY(EditAnywhere, Category = "Water Particles")
	EWaterParticleKind Kind = EWaterParticleKind::Bubbles;

	/** Particles alive at most; when the pool is full the oldest one is reused. */
	UPROPERTY(EditAnywhere, Category = "Water Particles", meta = (ClampMin = "16", ClampMax = "8192"))
	int32 MaxParticles = 600;

	UPROPERTY(EditAnywhere, Category = "Water Particles")
	FLinearColor Color = FLinearColor(0.9f, 0.95f, 1.0f);

	/** Light passing through a particle from behind (the material's subsurface colour). */
	UPROPERTY(EditAnywhere, Category = "Water Particles")
	FLinearColor Transmission = FLinearColor(0.9f, 0.95f, 1.0f);

	/**
	 * Adds one particle: world location (cm), velocity (cm/s), diameter (cm), how long it may live (s). Silt also takes the
	 * seabed height under it (cm), where it comes to rest.
	 */
	void Emit(const FVector& Location, const FVector& Velocity, float DiameterCm, float LifeSeconds, double FloorZ = -1.0e9);

	/** The jets that push the particles this frame (replaced on every call). */
	void SetJets(const TArray<FWaterJet>& InJets) { Jets = InJets; }

	int32 GetLiveCount() const { return Live; }
	/** Particles alive within a radius (cm) of a point. */
	int32 CountNear(const FVector& At, double RadiusCm) const;
	void Clear();

private:
	struct FParticle
	{
		FVector Location = FVector::ZeroVector;
		FVector Velocity = FVector::ZeroVector;	// cm/s
		double Floor = -1.0e9;		// silt: the seabed under it (cm)
		double Surface = 0.0;		// bubbles: the water surface above, refreshed every few frames (cm)
		float Diameter = 1.0f;		// cm, at emission
		float Age = 0.0f;
		float Life = 1.0f;
		float Phase = 0.0f;			// its own wobble, settling speed and orientation
		float StartDepth = 0.0f;	// bubbles: depth at emission (m), for the swelling
		bool bAlive = false;
	};

	TArray<FParticle> Particles;	// a ring: Next is always the oldest one
	TArray<FWaterJet> Jets;
	TArray<FTransform> Transforms;
	int32 Next = 0;
	int32 Live = 0;
	uint32 Frame = 0;
	bool bShown = false;
	FRandomStream Random;

	UPROPERTY(Transient)
	TObjectPtr<UMaterialInstanceDynamic> MID;

	UPROPERTY()
	TObjectPtr<UMaterialInterface> BaseMaterial;

	TWeakObjectPtr<AOceanSurface> OceanSurface;
};
