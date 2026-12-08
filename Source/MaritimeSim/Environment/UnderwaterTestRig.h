// MaritimeSim - automatic underwater lighting test bench.

#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "Subsystems/WorldSubsystem.h"
#include "Environment/OceanTypes.h"
#include "UnderwaterTestRig.generated.h"

class UCameraComponent;
class USpotLightComponent;
class UStaticMeshComponent;
class UMaterialInterface;
class AOceanSurface;

/**
 * Validation scene for the underwater lighting. Start the game with -UnderwaterTest (see Tools/run_underwater_test.ps1):
 * a camera with two lamps placed like the ROV's, white/red/green/blue targets at 1, 3, 5, 10 and 20 m and a grey
 * floor 2 m below. It steps through water looks, depths and lamp settings with the exposure LOCKED (so darkness
 * stays dark), saves a screenshot of each to Saved/UnderwaterTest/ and quits. Comparing the pictures shows
 * visibility vs distance, colour loss, the lamp beams, and lamps on vs off.
 */
UCLASS(NotPlaceable)
class MARITIMESIM_API AUnderwaterTestRig : public AActor
{
	GENERATED_BODY()

public:
	AUnderwaterTestRig();
	virtual void BeginPlay() override;
	virtual void Tick(float DeltaSeconds) override;

private:
	struct FShot
	{
		FString Name;
		EUnderwaterPreset Preset;
		float DepthM;
		float LampFraction;	// 0 = off, 1 = full
		float ExposureEV100;	// <= 0: the look's own exposure (auto)
		FVector Location;
		FRotator Rotation;
		bool bProps;			// show the distance targets and floor
	};

	void BuildScene();
	void StartShot(int32 Index);

	UPROPERTY()
	TObjectPtr<UCameraComponent> Camera;

	UPROPERTY()
	TObjectPtr<USpotLightComponent> LampPort;

	UPROPERTY()
	TObjectPtr<USpotLightComponent> LampStarboard;

	UPROPERTY()
	TArray<TObjectPtr<UStaticMeshComponent>> Props;

	TWeakObjectPtr<AOceanSurface> Ocean;
	TArray<FShot> Shots;
	int32 Current = -1;
	float Timer = 0.0f;
	bool bCaptured = false;
	FVector2D Site = FVector2D::ZeroVector;
	FString OutputDir;
	float LampCandela = 14000.0f;
};

/** Spawns the test rig when the game runs with -UnderwaterTest; does nothing otherwise. */
UCLASS()
class MARITIMESIM_API UUnderwaterTestSubsystem : public UWorldSubsystem
{
	GENERATED_BODY()

public:
	virtual bool ShouldCreateSubsystem(UObject* Outer) const override;
	virtual void OnWorldBeginPlay(UWorld& InWorld) override;
};
