// MaritimeSim - automatic multiplayer check: a host and a client on the same PC.

#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "MaritimeNetTest.generated.h"

class ARovPawn;
class ACameraActor;

/**
 * Runs only with -MaritimeNetTest=host or -MaritimeNetTest=client (see Tools/run_net_test.ps1).
 * The client takes the extra ROV, flies it forward and turning, switches its lamps on and moves the arm; both
 * sides log where they see that ROV every second and take a picture of it from the same outside camera, then quit.
 * Same positions, lamps and arm pose on both pictures = the replication works.
 */
UCLASS()
class MARITIMESIM_API UMaritimeNetTestSubsystem : public UTickableWorldSubsystem
{
	GENERATED_BODY()

public:
	virtual bool ShouldCreateSubsystem(UObject* Outer) const override;
	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override;

private:
	ARovPawn* FindTestRov() const;
	void Log(const FString& Line) const;
	void LookAt(ARovPawn* Rov);

	FString Mode;
	double Clock = 0.0;
	double StartTime = -1.0;	// when the client got its ROV (client) / when the second player joined (host)
	double NextLog = 0.0;
	int32 Step = 0;
	TWeakObjectPtr<ACameraActor> Viewer;
};
