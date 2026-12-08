// MaritimeSim - sends a physics vehicle's state from the server and replays it smoothly on clients.

#include "Network/MaritimeNetSync.h"
#include "Network/MaritimeNetClock.h"
#include "Components/PrimitiveComponent.h"
#include "GameFramework/Actor.h"
#include "Engine/World.h"
#include "Net/UnrealNetwork.h"

UMaritimeNetSyncComponent::UMaritimeNetSyncComponent()
{
	PrimaryComponentTick.bCanEverTick = true;
	PrimaryComponentTick.TickGroup = TG_PostPhysics;	// server: capture after this frame's physics step
	SetIsReplicatedByDefault(true);
}

void UMaritimeNetSyncComponent::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);
	DOREPLIFETIME(UMaritimeNetSyncComponent, Snapshot);
}

bool UMaritimeNetSyncComponent::IsRemoteCopy() const
{
	const UWorld* World = GetWorld();
	return World && World->GetNetMode() == NM_Client;
}

void UMaritimeNetSyncComponent::BeginPlay()
{
	Super::BeginPlay();
	if (IsRemoteCopy())
	{
		// The client only shows the vehicle: the server's simulation is the truth. Physics off here, and this
		// component moves first each frame so the vehicle's own Tick (lamps, cameras, readouts) sees the new pose.
		SetTickGroup(TG_PrePhysics);
		if (UPrimitiveComponent* Body = Cast<UPrimitiveComponent>(GetOwner()->GetRootComponent()))
		{
			Body->SetSimulatePhysics(false);
		}
		GetOwner()->PrimaryActorTick.AddPrerequisite(this, PrimaryComponentTick);
	}
}

void UMaritimeNetSyncComponent::TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction)
{
	Super::TickComponent(DeltaTime, TickType, ThisTickFunction);
	if (IsRemoteCopy())
	{
		Replay();
		return;
	}
	if (GetOwner()->HasAuthority() && GetWorld()->GetNetMode() != NM_Standalone)
	{
		SendTimer += DeltaTime;
		if (SendTimer >= 1.0 / SendRateHz)
		{
			SendTimer = FMath::Fmod(SendTimer, 1.0 / SendRateHz);
			Capture();
		}
	}
}

void UMaritimeNetSyncComponent::Capture()
{
	const AActor* Owner = GetOwner();
	const UWorld* World = GetWorld();
	const UMaritimeNetClock* Clock = World->GetSubsystem<UMaritimeNetClock>();
	const double Now = Clock ? Clock->GetServerTime() : World->GetTimeSeconds();

	Snapshot.ServerTime = Now;
	Snapshot.Location = Owner->GetActorLocation();
	Snapshot.Rotation = Owner->GetActorQuat();

	// Velocity from the physics body while it simulates; otherwise (an ROV docked and carried by the ship) from
	// how far it moved since the last snapshot.
	const UPrimitiveComponent* Body = Cast<UPrimitiveComponent>(Owner->GetRootComponent());
	if (Body && Body->IsSimulatingPhysics())
	{
		Snapshot.Velocity = Body->GetPhysicsLinearVelocity();
	}
	else if (LastCapturedTime >= 0.0 && Now > LastCapturedTime)
	{
		Snapshot.Velocity = (Owner->GetActorLocation() - LastCapturedLocation) / (Now - LastCapturedTime);
	}
	LastCapturedLocation = Owner->GetActorLocation();
	LastCapturedTime = Now;
	Snapshot.Extras = ExtrasToSend;
}

void UMaritimeNetSyncComponent::OnRep_Snapshot()
{
	if (Buffer.Num() > 0 && Snapshot.ServerTime <= Buffer.Last().ServerTime)
	{
		return;	// stale or duplicate
	}
	Buffer.Add(Snapshot);
	if (UMaritimeNetClock* Clock = GetWorld()->GetSubsystem<UMaritimeNetClock>())
	{
		Clock->OnSnapshotReceived(Snapshot.ServerTime);
	}
}

void UMaritimeNetSyncComponent::Replay()
{
	AActor* Owner = GetOwner();
	UPrimitiveComponent* Body = Cast<UPrimitiveComponent>(Owner->GetRootComponent());
	if (Body && Body->IsSimulatingPhysics())
	{
		Body->SetSimulatePhysics(false);	// someone (docking code, an editor default) turned it back on
	}
	if (Buffer.Num() == 0)
	{
		return;
	}
	const UMaritimeNetClock* Clock = GetWorld()->GetSubsystem<UMaritimeNetClock>();
	const double T = Clock ? Clock->GetRenderTime() : Buffer.Last().ServerTime;

	// Forget snapshots that are well behind the render time (keep two to blend from).
	while (Buffer.Num() > 2 && Buffer[1].ServerTime < T - 0.5)
	{
		Buffer.RemoveAt(0);
	}

	FVector Location, Velocity;
	FQuat Rotation;
	CurrentExtras.Reset();
	const FMaritimeBodySnapshot& Last = Buffer.Last();
	if (T >= Last.ServerTime)
	{
		// Past the newest snapshot (a late packet): carry on with its velocity for a moment, then wait.
		const double Ahead = FMath::Min(T - Last.ServerTime, 0.25);
		Location = Last.Location + Last.Velocity * Ahead;
		Velocity = Last.Velocity;
		Rotation = Last.Rotation;
		CurrentExtras = Last.Extras;
	}
	else if (T <= Buffer[0].ServerTime)
	{
		Location = Buffer[0].Location;
		Velocity = Buffer[0].Velocity;
		Rotation = Buffer[0].Rotation;
		CurrentExtras = Buffer[0].Extras;
	}
	else
	{
		int32 i = 0;
		while (Buffer[i + 1].ServerTime < T)
		{
			++i;
		}
		const FMaritimeBodySnapshot& A = Buffer[i];
		const FMaritimeBodySnapshot& B = Buffer[i + 1];
		const double H = B.ServerTime - A.ServerTime;
		const double S = (T - A.ServerTime) / H;
		if (H < 0.5)
		{
			// Cubic Hermite: passes through both positions with both velocities, so the path has no kinks.
			const double S2 = S * S, S3 = S2 * S;
			const double H00 = 2 * S3 - 3 * S2 + 1, H10 = S3 - 2 * S2 + S, H01 = -2 * S3 + 3 * S2, H11 = S3 - S2;
			Location = FVector(A.Location) * H00 + FVector(A.Velocity) * (H10 * H) + FVector(B.Location) * H01 + FVector(B.Velocity) * (H11 * H);
			Velocity = (FVector(A.Location) * (6 * S2 - 6 * S) + FVector(B.Location) * (6 * S - 6 * S2)) / H
				+ FVector(A.Velocity) * (3 * S2 - 4 * S + 1) + FVector(B.Velocity) * (3 * S2 - 2 * S);
		}
		else
		{
			// A long gap (lost packets): a straight line is safer than a curve that could overshoot.
			Location = FMath::Lerp(FVector(A.Location), FVector(B.Location), S);
			Velocity = (FVector(B.Location) - FVector(A.Location)) / H;
		}
		Rotation = FQuat::Slerp(A.Rotation, B.Rotation, S);
		const int32 N = FMath::Min(A.Extras.Num(), B.Extras.Num());
		CurrentExtras.SetNum(N);
		for (int32 k = 0; k < N; ++k)
		{
			CurrentExtras[k] = FMath::Lerp(A.Extras[k], B.Extras[k], float(S));
		}
	}

	Owner->SetActorLocationAndRotation(Location, Rotation, false, nullptr, ETeleportType::TeleportPhysics);
	if (Body)
	{
		Body->ComponentVelocity = Velocity;	// so GetVelocity() (wake, readouts, telemetry) works on clients too
	}
}
