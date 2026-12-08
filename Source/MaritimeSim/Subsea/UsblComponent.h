// MaritimeSim - USBL acoustic positioning of an ROV from its support vessel.

#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "UsblComponent.generated.h"

/** One acoustic position fix of the ROV. */
struct FUsblFix
{
	double Time = 0.0;				// world time it was received
	FVector Position = FVector::ZeroVector;	// world, cm (what the system reports, with its error)
	float SlantRangeM = 0.0f;
	float BearingDeg = 0.0f;		// from the ship's transceiver, true (0 = north / +X)
	float DepthM = 0.0f;
	bool bOutlier = false;			// a bad fix (multipath): real systems flag or filter these
};

/**
 * USBL (Ultra-Short BaseLine): how a ship knows where its ROV is. GPS doesn't work under water, so a transceiver
 * under the hull pings a transponder on the ROV and measures the RANGE (from the two-way travel time of sound,
 * 1500 m/s) and the DIRECTION the reply comes from (from the phase differences across its tiny array, hence
 * "ultra-short baseline"). Systems like the Kongsberg HiPAP or Sonardyne Ranger.
 *
 * What makes it different from a perfect position, and is modelled here:
 *  - the error is in ANGLE, so the position error grows with distance: ~0.2 % of the slant range (plus a few cm
 *    in range itself);
 *  - the update rate is limited by the travel time: one fix per second at best, slower at long range;
 *  - now and then a fix is far off (sound bouncing off the hull or the surface: multipath), flagged as an outlier;
 *  - it only works with the transponder below the transceiver's horizon (not at the surface beside the ship).
 * The ROV's own navigation (heading, depth, DVL speeds) is smooth but drifts; USBL is jumpy but doesn't drift.
 * Real systems blend the two (INS); here the plot shows the raw fixes.
 *
 * Runs on every machine for its own display (the noise differs per machine, as it would between two screens fed
 * by two receivers; the truth is the replicated ROV).
 */
UCLASS(ClassGroup = (MaritimeSim), meta = (BlueprintSpawnableComponent))
class MARITIMESIM_API UUsblComponent : public UActorComponent
{
	GENERATED_BODY()

public:
	UUsblComponent();

	virtual void TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction) override;

	/** The ship carrying the transceiver (the ROV's home vessel; if none, the nearest vessel). */
	AActor* GetVessel() const { return Vessel.Get(); }

	bool HasFix() const { return Fixes.Num() > 0; }
	const FUsblFix& GetLastFix() const { return Fixes.Last(); }
	/** Recent fixes, oldest first (for the track plot). */
	const TArray<FUsblFix>& GetFixes() const { return Fixes; }
	/** Seconds since the last fix. */
	float GetFixAge() const;
	/** 1-sigma horizontal accuracy expected at the current range (m). */
	float GetExpectedErrorM() const;
	/** Why there is no (recent) fix, or empty. */
	const FString& GetStatus() const { return Status; }

	/** Angular accuracy as a fraction of slant range (0.002 = 0.2 %, a good modern system). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "USBL", meta = (ClampMin = "0.0", ClampMax = "0.05"))
	float AngularErrorFraction = 0.002f;

	/** Range accuracy (m). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "USBL", meta = (ClampMin = "0.0", Units = "m"))
	float RangeErrorM = 0.05f;

	/** Fastest update (s between fixes). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "USBL", meta = (ClampMin = "0.2", Units = "s"))
	float MinInterval = 1.0f;

	/** Chance of a bad fix (multipath). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "USBL", meta = (ClampMin = "0.0", ClampMax = "0.5"))
	float OutlierChance = 0.02f;

	/** Fixes kept for the track (the plot shows the last few minutes). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "USBL", meta = (ClampMin = "10", ClampMax = "2000"))
	int32 MaxFixes = 240;

private:
	void FindVessel();
	FVector TransceiverLocation() const;

	TWeakObjectPtr<AActor> Vessel;
	TArray<FUsblFix> Fixes;
	float Timer = 0.0f;
	FString Status;
	FRandomStream Random;
};
