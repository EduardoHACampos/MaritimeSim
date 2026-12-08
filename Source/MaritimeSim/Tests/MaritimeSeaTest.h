// MaritimeSim - automatic check of the sea states and the wind.

#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "MaritimeSeaTest.generated.h"

class ACameraActor;

/**
 * Runs only with -MaritimeSeaTest (see Tools/run_sea_test.ps1). No current. For each sea state preset (smooth,
 * slight, moderate, rough, very rough) the ship drifts freely for 75 s while the test measures:
 *  - Hs from the water height time series at 9 points (4 x standard deviation) against the Hs that was set;
 *  - the ship's roll, pitch and heave, its drift under the wind and the wind load;
 *  - the LARS weather verdict (GO / NO-GO and why);
 *  - the frame time and the cost of the ocean mesh update;
 * and saves a picture (Saved/SeaTest/<preset>.png). Then DP holds the ship in a rough sea with wind and a
 * moderate current for five minutes. Results in Saved/Logs/SeaTest.log (lines with [SeaTest]).
 */
UCLASS()
class MARITIMESIM_API UMaritimeSeaTestSubsystem : public UTickableWorldSubsystem
{
	GENERATED_BODY()

public:
	virtual bool ShouldCreateSubsystem(UObject* Outer) const override;
	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override;

private:
	void StartPhase(int32 Index);
	void FinishPhase();
	void Aim(const AActor* Ship);

	double Clock = 0.0;
	double PhaseStart = 0.0;
	int32 Phase = -1;		// sea states, then DP, then done
	bool bShot = false;
	double NextLog = 0.0;

	// Measurements of the running phase.
	FVector2D Center = FVector2D::ZeroVector;
	double Sum[9] = {}, SumSq[9] = {};
	int32 Samples = 0;
	double MaxRoll = 0.0, MaxPitch = 0.0, HeaveSum = 0.0, HeaveSumSq = 0.0;
	double FrameSum = 0.0, SurfaceMsSum = 0.0;
	int32 Frames = 0;
	FVector DriftStart = FVector::ZeroVector;
	double DriftStartTime = -1.0;
	FVector WindLoadSum = FVector::ZeroVector;
	double RelAngleSum = 0.0;
	float HeadingAtStart = 0.0f;

	// DP phase.
	double DPMaxOffset = 0.0, DPOffsetSum = 0.0;
	int32 DPSamples = 0;

	TWeakObjectPtr<ACameraActor> Viewer;
};
