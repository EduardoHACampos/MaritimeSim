// MaritimeSim - sensor telemetry over UDP, in the formats real offshore equipment uses.

#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "TelemetrySubsystem.generated.h"

class FSocket;
class FInternetAddr;
class AVesselPawn;
class ARovPawn;
class ALarsSystem;

/**
 * Streams the simulated sensors as a real vessel's instrument network would: one UDP port per device, each
 * talking its own standard format, so any real-world tool (or Tools/telemetry_console.py, opened automatically in a
 * cmd window) can listen.
 *
 *   10110  GNSS          NMEA 0183  $GPGGA position, $GPVTG course/speed, $GPZDA time      1 Hz
 *   10111  Gyro compass  NMEA 0183  $HEHDT true heading, $HEROT rate of turn              10 Hz
 *   10112  MRU           TSS1       heave, roll, pitch (fixed-width ASCII, no checksum)   10 Hz
 *   10113  Echo sounder  NMEA 0183  $SDDPT depth below the transducer                     1 Hz
 *   10120  ROV           MUX        all ROV channels multiplexed on one stream             10 Hz
 *   10130  LARS          $PLARS     proprietary: state, A-frame, umbilical, tension       5 Hz
 *
 * NMEA 0183: "$" + talker (who) + sentence (what) + comma-separated fields + "*" + checksum (XOR of every
 * character between $ and *, in hex). Standardised for Ethernet as IEC 61162-450 (NMEA over UDP).
 *
 * The ROV stream imitates the umbilical multiplexer: on a real ROV every sensor has its own serial line (RS-232/485)
 * and a fibre-optic MUX carries them all up one fibre; the surface MUX splits them out again. Here each datagram is
 * "MUX:<channel>:<what that serial line would carry>", plus a heartbeat channel the surface uses as a watchdog.
 *
 * Position is given in latitude/longitude around Breisundet, Norway (where Gunnerus' measured data was taken):
 * the simulation's +X is north and +Y is east.
 */
UCLASS()
class MARITIMESIM_API UTelemetrySubsystem : public UTickableWorldSubsystem
{
	GENERATED_BODY()

public:
	static constexpr int32 PortGnss = 10110;
	static constexpr int32 PortGyro = 10111;
	static constexpr int32 PortMru = 10112;
	static constexpr int32 PortEcho = 10113;
	static constexpr int32 PortRovMux = 10120;
	static constexpr int32 PortLars = 10130;

	virtual bool ShouldCreateSubsystem(UObject* Outer) const override;
	virtual void OnWorldBeginPlay(UWorld& InWorld) override;
	virtual void Deinitialize() override;
	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override;

	/** Wraps a sentence body as NMEA 0183: "$" + body + "*" + checksum + CR LF. */
	static FString Nmea(const FString& Body);

	/** True once this world opened the telemetry console window (it takes the keyboard focus when it appears). */
	bool HasLaunchedConsole() const { return bConsoleLaunched; }

private:
	void FindSources();
	void SendGnssAndEcho();
	void SendGyroAndMru(double DeltaTime);
	void SendRov();
	void SendLars();
	void Send(int32 Port, const FString& Line);
	static bool IsPortFree(int32 Port);
	void LaunchConsole();

	FSocket* Socket = nullptr;
	TSharedPtr<FInternetAddr> Target;
	bool bConsoleLaunched = false;

	TWeakObjectPtr<AVesselPawn> Ship;
	TWeakObjectPtr<ARovPawn> Rov;
	TWeakObjectPtr<ALarsSystem> Lars;

	double NextSlow = 0.0;		// 1 Hz
	double NextFast = 0.0;		// 10 Hz
	double NextLars = 0.0;		// 5 Hz
	double LastFastTime = 0.0;
	int32 Heartbeat = 0;

	// MRU: heave is measured around a slowly moving mean (the MRU's high-pass filter).
	double HeaveMeanZ = 0.0;
	bool bHeaveInitialised = false;
	double PrevShipVz = 0.0;

	// DVL bottom-track distance since the ROV left the deck.
	bool bRovWasDocked = true;
	double LastUsblFixTime = -1.0;
	FVector RovStart = FVector::ZeroVector;
};
