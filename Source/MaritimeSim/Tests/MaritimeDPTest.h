// MaritimeSim - automatic check of the dynamic positioning in a strong current.

#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "MaritimeDPTest.generated.h"

/**
 * Runs only with -MaritimeDPTest (see Tools/run_dp_test.ps1). Strong current; the ship drifts freely for 30 s,
 * then DP holds it for two minutes. Logs every 5 s how far it is from the set point, its heading error and the
 * thrust used, then quits.
 */
UCLASS()
class MARITIMESIM_API UMaritimeDPTestSubsystem : public UTickableWorldSubsystem
{
	GENERATED_BODY()

public:
	virtual bool ShouldCreateSubsystem(UObject* Outer) const override;
	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override;

private:
	double Clock = 0.0;
	double NextLog = 0.0;
	int32 Step = 0;
	FVector Start = FVector::ZeroVector;
	bool bModerate = false;
};
