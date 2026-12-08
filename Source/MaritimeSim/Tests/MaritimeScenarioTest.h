// MaritimeSim - automatic check that every demo scenario can be completed.

#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "Scenario/ScenarioDirector.h"
#include "MaritimeScenarioTest.generated.h"

class ARovPawn;

/**
 * Runs only with -MaritimeScenarioTest (all) or -MaritimeScenarioTest=valve (one; names as the Scenario command).
 * Starts each scenario and plays it with a scripted pilot through the same inputs a player uses (sticks, arm
 * switches, LARS and DP commands), logging when each objective completes, and PASS / FAIL with the time.
 * Pictures at the start and at the end of each one in Saved/ScenarioTest. Results: Saved/Logs/ScenarioTest.log.
 */
UCLASS()
class MARITIMESIM_API UMaritimeScenarioTestSubsystem : public UTickableWorldSubsystem
{
	GENERATED_BODY()

public:
	virtual bool ShouldCreateSubsystem(UObject* Outer) const override;
	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override;

private:
	void StartNext();
	void Shot(const TCHAR* Suffix) const;
	void Bot(float DeltaTime);
	bool ValveBot(ARovPawn* Rov, int32 FirstStage);
	bool Fly(ARovPawn* Rov, const FVector& Target, float FinalYaw, float ToleranceCm);
	void Hold(ARovPawn* Rov);
	void NextStage() { ++Stage; StageStart = Clock; }

	TArray<EMaritimeScenario> Queue;
	int32 Index = -1;
	double Clock = 0.0;
	double ScenarioStart = 0.0;
	double StageStart = 0.0;
	double DoneAt = -1.0;
	int32 Stage = 0;
	int32 LastObjective = 0;
	bool bStartShot = false;
	bool bDoneShot = false;
	TArray<FString> Summary;
};
