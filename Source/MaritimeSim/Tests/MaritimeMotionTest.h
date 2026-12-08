// MaritimeSim - automatic check of the ship's wave motions against R/V Gunnerus' measured data.

#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "MaritimeMotionTest.generated.h"

/**
 * Runs only with -MaritimeMotionTest (see Tools/run_motion_test.ps1). Reproduces the sea trial of 31 Oct 2023
 * (Wang et al. 2025; Tools/gunnerus_reference.py reads the measured logs): the ship on DP at a fixed heading in
 * the sea of that day (the level's manual waves: two wind seas ~6 s, 90 deg apart, Hs ~0.7 m), at three of the
 * trial's headings. For each it measures the RMS and the mean zero-crossing period of roll, pitch and heave over
 * 150 s and prints them next to the measured ones. Results in Saved/Logs/MotionTest.log (lines with [MotionTest]).
 */
UCLASS()
class MARITIMESIM_API UMaritimeMotionTestSubsystem : public UTickableWorldSubsystem
{
	GENERATED_BODY()

public:
	virtual bool ShouldCreateSubsystem(UObject* Outer) const override;
	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override;

private:
	void StartCase(int32 Index);
	void FinishCase();
	void StartDecay(int32 Which);
	void FinishDecay();

	double Clock = 0.0;
	double CaseStart = 0.0;
	int32 Case = -1;
	int32 Decay = -1;		// 0 = roll, 1 = pitch: still-water decay tests before the wave cases
	FVector Home = FVector::ZeroVector;
	TArray<float> Time, Roll, Pitch, Heave;
	TArray<FString> Summary;
};
