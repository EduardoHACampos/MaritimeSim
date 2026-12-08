// MaritimeSim - one clock for everybody in a networked session.

#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "MaritimeNetClock.generated.h"

/**
 * Multiplayer model of this project: the SERVER simulates everything (physics, autopilots, LARS) and sends
 * snapshots of each vehicle stamped with its own clock. A client never simulates a vehicle; it shows the world
 * slightly in the past (RenderDelay) so that it always has two snapshots to blend between, and remote vehicles
 * move smoothly even though updates arrive ~30 times a second and not evenly spaced (classic "snapshot
 * interpolation", as in Source/Valve's netcode). The waves use the same delayed time on clients, so a ship drawn
 * 0.12 s in the past also floats on the waves of 0.12 s ago and never sinks into them.
 *
 * Not a problem for an ROV simulator: real ROV video and telemetry arrive 100-300 ms late too.
 */
UCLASS()
class MARITIMESIM_API UMaritimeNetClock : public UWorldSubsystem
{
	GENERATED_BODY()

public:
	/** How far in the past clients show the world (s): about three snapshot intervals at 30 Hz. */
	static constexpr double RenderDelay = 0.12;

	/** True on a connected client (it shows copies of what the server simulates). */
	bool IsClient() const;

	/** Server: its own world time. Client: the estimate of the server's time right now. */
	double GetServerTime() const;

	/** The moment the world is shown at: the server's present, or on a client the server time minus RenderDelay. */
	double GetRenderTime() const;

	/** Clients: every snapshot received refines the estimate of the server's clock. */
	void OnSnapshotReceived(double ServerTime);

private:
	double Offset = 0.0;	// server time - local time, s
	bool bHasOffset = false;
};
