// MaritimeSim - sends a physics vehicle's state from the server and replays it smoothly on clients.

#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "Engine/NetSerialization.h"
#include "MaritimeNetSync.generated.h"

/** One moment of a vehicle as the server simulated it. */
USTRUCT()
struct FMaritimeBodySnapshot
{
	GENERATED_BODY()

	/** Server clock when this was captured (s). */
	UPROPERTY()
	double ServerTime = 0.0;

	/** World position, quantised to 0.01 cm (plenty, and much smaller than 3 full doubles). */
	UPROPERTY()
	FVector_NetQuantize100 Location = FVector::ZeroVector;

	UPROPERTY()
	FQuat Rotation = FQuat::Identity;

	/** cm/s: lets the client blend with a curve instead of straight lines (no corners at each snapshot). */
	UPROPERTY()
	FVector_NetQuantize10 Velocity = FVector::ZeroVector;

	/** Extra numbers that move with the vehicle (arm joints, A-frame angle...), blended like the position. */
	UPROPERTY()
	TArray<float> Extras;
};

/**
 * Put on a replicated physics vehicle (ROV, ship). On the server it captures the body's state ~30 times a second
 * into a replicated property. On a client it turns the vehicle's physics off and moves it along the snapshots,
 * shown UMaritimeNetClock::RenderDelay in the past and blended with a Hermite curve (position + velocity), so it
 * glides even when packets arrive unevenly. A little beyond the newest snapshot it extrapolates with the velocity.
 *
 * Why not the engine's replicated movement? It keeps simulating physics on clients and pulls the bodies toward
 * the server's state; with our own forces (buoyancy, thrusters, waves) that means two simulations fighting.
 * Here the server's simulation is the only one, and every client sees exactly the same motion.
 */
UCLASS(ClassGroup = (Maritime), meta = (BlueprintSpawnableComponent))
class MARITIMESIM_API UMaritimeNetSyncComponent : public UActorComponent
{
	GENERATED_BODY()

public:
	UMaritimeNetSyncComponent();

	virtual void BeginPlay() override;
	virtual void TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction) override;
	virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const override;

	/** Snapshots per second sent by the server. */
	UPROPERTY(EditAnywhere, Category = "Network", meta = (ClampMin = "5.0", ClampMax = "60.0"))
	float SendRateHz = 30.0f;

	/** Server: the extra values to send with the next snapshots. */
	void SetExtras(const TArray<float>& Values) { ExtrasToSend = Values; }

	/** Client: the extra values blended at render time (empty until the first snapshot arrives). */
	const TArray<float>& GetExtras() const { return CurrentExtras; }

	/** True on a client: this actor is a copy that follows the server's snapshots. */
	bool IsRemoteCopy() const;

private:
	UFUNCTION()
	void OnRep_Snapshot();

	void Capture();
	void Replay();

	UPROPERTY(ReplicatedUsing = OnRep_Snapshot)
	FMaritimeBodySnapshot Snapshot;

	TArray<FMaritimeBodySnapshot> Buffer;	// client: received snapshots, oldest first
	TArray<float> ExtrasToSend;
	TArray<float> CurrentExtras;
	double SendTimer = 0.0;
	FVector LastCapturedLocation = FVector::ZeroVector;
	double LastCapturedTime = -1.0;
};
