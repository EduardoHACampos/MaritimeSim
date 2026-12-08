// MaritimeSim - one clock for everybody in a networked session.

#include "Network/MaritimeNetClock.h"
#include "Engine/World.h"

bool UMaritimeNetClock::IsClient() const
{
	const UWorld* World = GetWorld();
	return World && World->GetNetMode() == NM_Client;
}

double UMaritimeNetClock::GetServerTime() const
{
	const UWorld* World = GetWorld();
	const double Local = World ? World->GetTimeSeconds() : 0.0;
	return IsClient() ? Local + Offset : Local;
}

double UMaritimeNetClock::GetRenderTime() const
{
	return IsClient() ? GetServerTime() - RenderDelay : GetServerTime();
}

void UMaritimeNetClock::OnSnapshotReceived(double ServerTime)
{
	const UWorld* World = GetWorld();
	if (!World)
	{
		return;
	}
	// Each sample = server stamp - local arrival time = clock offset minus that packet's travel time. Packets that
	// travelled fast give the best estimate, so the offset rises quickly toward a better (larger) sample and sinks
	// only slowly when a packet was late; a big jump (first packet, a hitch) resynchronises at once.
	const double Sample = ServerTime - World->GetTimeSeconds();
	if (!bHasOffset || FMath::Abs(Sample - Offset) > 0.5)
	{
		Offset = Sample;
		bHasOffset = true;
	}
	else
	{
		Offset += (Sample - Offset) * (Sample > Offset ? 0.1 : 0.01);
	}
}
