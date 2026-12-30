// MaritimeSim - sensor telemetry over UDP, in the formats real offshore equipment uses.

#include "Data/TelemetrySubsystem.h"
#include "Subsea/UsblComponent.h"
#include "Vessels/VesselPawn.h"
#include "Subsea/RovPawn.h"
#include "Subsea/ManipulatorArmComponent.h"
#include "Subsea/LarsSystem.h"
#include "Environment/Seabed.h"
#include "Components/PrimitiveComponent.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "Sockets.h"
#include "SocketSubsystem.h"
#include "IPAddress.h"
#include "HAL/PlatformProcess.h"
#include "Misc/Paths.h"
#include "HAL/FileManager.h"
#include "UI/MaritimeHud.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "GameFramework/PlayerController.h"

namespace
{
	// Reference position: Breisundet, west of Alesund (Norway), where R/V Gunnerus' wave data was recorded.
	constexpr double OriginLat = 62.4463;
	constexpr double OriginLon = 5.9262;
	constexpr double MetersPerDegLat = 111320.0;

	// "ddmm.mmmm,N" / "dddmm.mmmm,E": NMEA writes degrees and decimal minutes, not decimal degrees.
	FString FormatLatLon(double Degrees, bool bLatitude)
	{
		const double Abs = FMath::Abs(Degrees);
		const int32 Whole = FMath::FloorToInt(Abs);
		const double Minutes = (Abs - Whole) * 60.0;
		const TCHAR Hemisphere = bLatitude ? (Degrees >= 0 ? TEXT('N') : TEXT('S')) : (Degrees >= 0 ? TEXT('E') : TEXT('W'));
		return bLatitude ? FString::Printf(TEXT("%02d%07.4f,%c"), Whole, Minutes, Hemisphere)
			: FString::Printf(TEXT("%03d%07.4f,%c"), Whole, Minutes, Hemisphere);
	}

	FString UtcTime(const FDateTime& Now)
	{
		return FString::Printf(TEXT("%02d%02d%02d.%02d"), Now.GetHour(), Now.GetMinute(), Now.GetSecond(), Now.GetMillisecond() / 10);
	}

	double Heading(const AActor* Actor)
	{
		return FMath::Fmod(Actor->GetActorRotation().Yaw + 360.0, 360.0);
	}

	TCHAR Sign(double Value) { return Value < 0.0 ? TEXT('-') : TEXT(' '); }

	const TCHAR* LarsStateCode(ELarsState State)
	{
		static const TCHAR* Codes[] = { TEXT("STOWED"), TEXT("LIFT"), TEXT("OVERBOARD"), TEXT("LOWER"), TEXT("ATDEPTH"),
			TEXT("RECOVER"), TEXT("INBOARD"), TEXT("SETDOWN") };
		return Codes[FMath::Clamp(int32(State), 0, 7)];
	}
}

bool UTelemetrySubsystem::ShouldCreateSubsystem(UObject* Outer) const
{
	const UWorld* World = Cast<UWorld>(Outer);
	return World && (World->WorldType == EWorldType::PIE || World->WorldType == EWorldType::Game);
}

void UTelemetrySubsystem::OnWorldBeginPlay(UWorld& InWorld)
{
	Super::OnWorldBeginPlay(InWorld);

	ISocketSubsystem* Sockets = ISocketSubsystem::Get(PLATFORM_SOCKETSUBSYSTEM);
	Socket = Sockets->CreateSocket(NAME_DGram, TEXT("MaritimeSim telemetry"), false);
	Target = Sockets->CreateInternetAddr();
	bool bValidIp = false;
	Target->SetIp(TEXT("127.0.0.1"), bValidIp);

	// If nobody is listening on the GNSS port yet, open the telemetry console in its own cmd window, as soon as the
	// simulation starts: on a real vessel the instrument network and the surface computer are up long before the ROV
	// goes over the side (pre-dive checks are done on deck). Not during the automatic underwater lighting test and the
	// network test, which run unattended, nor with -NoTelemetryConsole.
	FString NetTest;
	if (IsPortFree(PortGnss) && !FParse::Param(FCommandLine::Get(), TEXT("UnderwaterTest"))
		&& !FParse::Param(FCommandLine::Get(), TEXT("NoTelemetryConsole"))
		&& !FParse::Value(FCommandLine::Get(), TEXT("MaritimeNetTest="), NetTest))
	{
		LaunchConsole();
	}
}

bool UTelemetrySubsystem::IsPortFree(int32 Port)
{
	// Try to bind the port ourselves: if the console already holds it, the bind fails.
	ISocketSubsystem* Sockets = ISocketSubsystem::Get(PLATFORM_SOCKETSUBSYSTEM);
	FSocket* Probe = Sockets->CreateSocket(NAME_DGram, TEXT("MaritimeSim port probe"), false);
	if (!Probe)
	{
		return false;
	}
	// The same address the console listens on (loopback only, so the Windows Firewall never has to ask).
	TSharedRef<FInternetAddr> Address = Sockets->CreateInternetAddr();
	bool bValidIp = false;
	Address->SetIp(TEXT("127.0.0.1"), bValidIp);
	Address->SetPort(Port);
	const bool bFree = Probe->Bind(*Address);
	Probe->Close();
	Sockets->DestroySocket(Probe);
	return bFree;
}

void UTelemetrySubsystem::LaunchConsole()
{
	// Unreal ships its own Python, so the console works without installing anything. The packaged game carries a
	// minimal copy of it and the script at the same relative places (RuntimeDependencies in MaritimeSim.Build.cs).
	const FString Python = FPaths::ConvertRelativePathToFull(FPaths::EngineDir() / TEXT("Binaries/ThirdParty/Python3/Win64/python.exe"));
	const FString Script = FPaths::ConvertRelativePathToFull(FPaths::ProjectDir() / TEXT("Tools/telemetry_console.py"));
	IFileManager& Files = IFileManager::Get();
	if (!Files.FileExists(*Python) || !Files.FileExists(*Script))
	{
		UE_LOG(LogTemp, Warning, TEXT("[Telemetry] console not opened: %s is missing. Likely cause: a package made without the "
			"RuntimeDependencies of MaritimeSim.Build.cs, or files removed from the game folder. The UDP streams (ports %d-%d) still run, "
			"so the console can be started by hand with any Python 3: python Tools/telemetry_console.py"),
			Files.FileExists(*Python) ? *Script : *Python, PortGnss, PortLars);
		UMaritimeHudSubsystem::Line(this, 1094, 10.0f, FColor::Orange,
			TEXT("Telemetry console not found next to the game (UDP telemetry still streaming): see the log"));
		return;
	}
	// -I: isolated, so a Python installed on the machine (PYTHONPATH, PYTHONHOME) can't interfere. -B: no .pyc files.
	// --parent: the console closes itself when this process ends (the editor, or the game).
	const FString Args = FString::Printf(TEXT("/c start \"MaritimeSim Telemetry\" \"%s\" -I -B \"%s\" --parent %u"),
		*Python, *Script, FPlatformProcess::GetCurrentProcessId());
	FPlatformProcess::CreateProc(TEXT("cmd.exe"), *Args, true, false, false, nullptr, 0, nullptr, nullptr);
	bConsoleLaunched = true;
	UE_LOG(LogTemp, Display, TEXT("[Telemetry] console opened in its own cmd window (%s)"), *Script);
}

void UTelemetrySubsystem::Deinitialize()
{
	if (Socket)
	{
		Socket->Close();
		ISocketSubsystem::Get(PLATFORM_SOCKETSUBSYSTEM)->DestroySocket(Socket);
		Socket = nullptr;
	}
	Super::Deinitialize();
}

FString UTelemetrySubsystem::Nmea(const FString& Body)
{
	uint8 Checksum = 0;
	for (const TCHAR C : Body)
	{
		Checksum ^= uint8(C);
	}
	return FString::Printf(TEXT("$%s*%02X\r\n"), *Body, Checksum);
}

void UTelemetrySubsystem::Send(int32 Port, const FString& Line)
{
	if (!Socket || !Target)
	{
		return;
	}
	Target->SetPort(Port);
	const FTCHARToUTF8 Utf8(*Line);
	int32 Sent = 0;
	Socket->SendTo(reinterpret_cast<const uint8*>(Utf8.Get()), Utf8.Length(), Sent, *Target);
}

void UTelemetrySubsystem::FindSources()
{
	// The "own ship" is the one carrying the LARS; otherwise the first vessel.
	if (!Lars.IsValid())
	{
		for (TActorIterator<ALarsSystem> It(GetWorld()); It; ++It) { Lars = *It; break; }
	}
	if (!Ship.IsValid())
	{
		if (Lars.IsValid())
		{
			Ship = Cast<AVesselPawn>(Lars->GetParentActor());
		}
		if (!Ship.IsValid())
		{
			for (TActorIterator<AVesselPawn> It(GetWorld()); It; ++It) { Ship = *It; break; }
		}
	}
	// The ROV this player is flying (several in a joint operation); otherwise the first one.
	const APlayerController* PC = GetWorld()->GetFirstPlayerController();
	if (ARovPawn* Mine = PC ? Cast<ARovPawn>(PC->GetPawn()) : nullptr)
	{
		Rov = Mine;
	}
	if (!Rov.IsValid())
	{
		for (TActorIterator<ARovPawn> It(GetWorld()); It; ++It) { Rov = *It; break; }
	}
}

void UTelemetrySubsystem::Tick(float DeltaTime)
{
	Super::Tick(DeltaTime);
	if (!Socket)
	{
		return;
	}
	FindSources();

	const double Now = GetWorld()->GetTimeSeconds();
	if (Now >= NextSlow)
	{
		NextSlow = Now + 1.0;
		SendGnssAndEcho();
		Send(PortRovMux, FString::Printf(TEXT("MUX:00:HB,%d\r\n"), Heartbeat++));	// heartbeat channel (watchdog)
	}
	if (Now >= NextFast)
	{
		NextFast = Now + 0.1;
		SendGyroAndMru(LastFastTime > 0.0 ? Now - LastFastTime : 0.1);
		LastFastTime = Now;
		SendRov();
	}
	if (Now >= NextLars)
	{
		NextLars = Now + 0.2;
		SendLars();
	}
}

void UTelemetrySubsystem::SendGnssAndEcho()
{
	const AVesselPawn* Vessel = Ship.Get();
	if (!Vessel)
	{
		return;
	}
	const FVector Location = Vessel->GetActorLocation() / 100.0;	// m; +X north, +Y east
	const double Lat = OriginLat + Location.X / MetersPerDegLat;
	const double Lon = OriginLon + Location.Y / (MetersPerDegLat * FMath::Cos(FMath::DegreesToRadians(OriginLat)));
	const FDateTime Utc = FDateTime::UtcNow();
	const FString Time = UtcTime(Utc);

	// GGA: fix quality 2 = differential GNSS (DGNSS, what DP vessels use), 12 satellites, HDOP 0.7, antenna 15 m up.
	Send(PortGnss, Nmea(FString::Printf(TEXT("GPGGA,%s,%s,%s,2,12,0.7,15.0,M,41.0,M,1.0,0105"),
		*Time, *FormatLatLon(Lat, true), *FormatLatLon(Lon, false))));

	// VTG: course and speed over the ground.
	const FVector Velocity = Vessel->GetVelocity() / 100.0;
	const double Sog = FVector2D(Velocity).Size();
	double Cog = FMath::RadiansToDegrees(FMath::Atan2(Velocity.Y, Velocity.X));
	Cog = FMath::Fmod(Cog + 360.0, 360.0);
	Send(PortGnss, Nmea(FString::Printf(TEXT("GPVTG,%.1f,T,,M,%.2f,N,%.2f,K,D"), Cog, Sog * 1.94384, Sog * 3.6)));

	Send(PortGnss, Nmea(FString::Printf(TEXT("GPZDA,%s,%02d,%02d,%04d,00,00"), *Time, Utc.GetDay(), Utc.GetMonth(), Utc.GetYear())));

	// DPT: depth below the transducer (on the keel) and the transducer's depth below the waterline.
	for (TActorIterator<ASeabed> It(GetWorld()); It; ++It)
	{
		const double Draft = Vessel->GetDesignDraftM();
		const double Depth = It->GetDepthAt(FVector2D(Vessel->GetActorLocation()));
		Send(PortEcho, Nmea(FString::Printf(TEXT("SDDPT,%.1f,%.1f"), FMath::Max(Depth - Draft, 0.0), Draft)));
		break;
	}
}

void UTelemetrySubsystem::SendGyroAndMru(double DeltaTime)
{
	const AVesselPawn* Vessel = Ship.Get();
	if (!Vessel)
	{
		return;
	}

	// Gyro compass: true heading and rate of turn (ROT is in degrees per MINUTE, + = turning to starboard).
	double YawRate = 0.0;
	if (const UPrimitiveComponent* Body = Cast<UPrimitiveComponent>(Vessel->GetRootComponent()))
	{
		YawRate = Body->GetPhysicsAngularVelocityInDegrees().Z;
	}
	Send(PortGyro, Nmea(FString::Printf(TEXT("HEHDT,%.1f,T"), Heading(Vessel))));
	Send(PortGyro, Nmea(FString::Printf(TEXT("HEROT,%.1f,A"), YawRate * 60.0)));

	// MRU in TSS1 format: ":XXAAAA MHHHHQMRRRR MPPPP"
	//   XX   horizontal acceleration, hex, 3.83 cm/s^2 units      AAAA vertical acceleration, hex, 0.0625 cm/s^2 units
	//   M    sign (space = +)   HHHH heave in cm (+ up)   Q status (F = fully aided, settled)
	//   RRRR roll, 0.01 deg     PPPP pitch, 0.01 deg
	// Heave is the motion around the mean height: the MRU high-pass filters its vertical position.
	const double Z = Vessel->GetActorLocation().Z;
	if (!bHeaveInitialised)
	{
		HeaveMeanZ = Z;
		bHeaveInitialised = true;
	}
	HeaveMeanZ += (Z - HeaveMeanZ) * (1.0 - FMath::Exp(-DeltaTime / 60.0));
	const double HeaveCm = Z - HeaveMeanZ;

	const FVector Velocity = Vessel->GetVelocity();
	const double VerticalAccel = DeltaTime > 0.0 ? (Velocity.Z - PrevShipVz) / DeltaTime : 0.0;	// cm/s^2
	PrevShipVz = Velocity.Z;

	const FRotator Attitude = Vessel->GetActorRotation();
	const int32 Horizontal = 0;
	const int32 Vertical = FMath::Clamp(FMath::RoundToInt(VerticalAccel / 0.0625), -32768, 32767) & 0xFFFF;
	Send(PortMru, FString::Printf(TEXT(":%02X%04X %c%04dF%c%04d %c%04d\r\n"), Horizontal, Vertical,
		Sign(HeaveCm), FMath::Min(FMath::Abs(FMath::RoundToInt(HeaveCm)), 9999),
		Sign(Attitude.Roll), FMath::Min(FMath::Abs(FMath::RoundToInt(Attitude.Roll * 100.0)), 9999),
		Sign(Attitude.Pitch), FMath::Min(FMath::Abs(FMath::RoundToInt(Attitude.Pitch * 100.0)), 9999)));
}

void UTelemetrySubsystem::SendRov()
{
	const ARovPawn* Vehicle = Rov.Get();
	if (!Vehicle)
	{
		return;
	}
	auto Mux = [this](int32 Channel, const FString& Payload)
	{
		Send(PortRovMux, FString::Printf(TEXT("MUX:%02d:%s"), Channel, *Payload.TrimEnd()) + TEXT("\r\n"));
	};

	const FRotator Attitude = Vehicle->GetActorRotation();
	const double Depth = Vehicle->GetDepthM();
	const double Altitude = Vehicle->GetAltitudeM();

	// CH01 AHRS / fibre-optic gyro: heading, plus pitch and roll in the common $PRDID attitude sentence.
	Mux(1, Nmea(FString::Printf(TEXT("HEHDT,%.1f,T"), Heading(Vehicle))));
	Mux(1, Nmea(FString::Printf(TEXT("PRDID,%.2f,%.2f,%.2f"), Attitude.Pitch, Attitude.Roll, Heading(Vehicle))));

	// CH02 depth sensor (Paroscientific Digiquartz style "*0001" + reading). Pressure in decibar: in sea water
	// 1 dbar is ~1 m of depth (0.993 m), which is why oceanographers like the unit.
	Mux(2, FString::Printf(TEXT("*0001%.4f"), Depth / 0.9929));

	// CH03 DVL, Teledyne RDI "PD6" format. BI = bottom-track velocity in the vehicle frame, mm/s
	// (transverse + to starboard, longitudinal + forward, normal + up), A = valid / V = no bottom lock.
	// BD = distance travelled east/north/up since start (m), range to the bottom (m), time since last good fix.
	const FVector Body = Attitude.UnrotateVector(Vehicle->GetVelocity()) * 10.0;	// cm/s -> mm/s
	const bool bBottomLock = Altitude >= 0.0 && Altitude < 150.0;
	Mux(3, FString::Printf(TEXT(":BI,%+06d,%+06d,%+06d,%c"), FMath::RoundToInt(Body.Y), FMath::RoundToInt(Body.X),
		FMath::RoundToInt(Body.Z), bBottomLock ? TEXT('A') : TEXT('V')));
	if (Vehicle->IsDocked())
	{
		bRovWasDocked = true;
	}
	else if (bRovWasDocked)
	{
		RovStart = Vehicle->GetActorLocation();
		bRovWasDocked = false;
	}
	const FVector Moved = (Vehicle->GetActorLocation() - RovStart) / 100.0;
	Mux(3, FString::Printf(TEXT(":BD,%+011.2f,%+011.2f,%+08.2f,%07.2f,%07.2f"), Moved.Y, Moved.X, Moved.Z,
		bBottomLock ? Altitude : 0.0, bBottomLock ? 0.0 : 99.99));

	// CH04 altimeter (Tritech PA-style "xxx.xxxm").
	Mux(4, FString::Printf(TEXT("%07.3fm"), FMath::Max(Altitude, 0.0)));

	// CH05 thruster feedback from the vehicle control system (proprietary), newtons.
	float Horizontal[4];
	float Vertical = 0.0f;
	Vehicle->GetThrusterOutputs(Horizontal, Vertical);
	Mux(5, Nmea(FString::Printf(TEXT("PTHR,%.0f,%.0f,%.0f,%.0f,%.0f"), Horizontal[0], Horizontal[1], Horizontal[2], Horizontal[3], Vertical)));

	// CH06 manipulator position feedback (proprietary, like the arm controller's own serial line): joint angles
	// in degrees (0 = stowed), jaw opening in cm, stowed flag. The surface uses it to show the arm pose and to
	// block docking while the arm is out.
	if (const UManipulatorArmComponent* Arm = Vehicle->GetManipulator())
	{
		Mux(6, Nmea(FString::Printf(TEXT("PMANIP,%.1f,%.1f,%.1f,%.1f,%.1f,%.1f,%d"),
			Arm->GetJointAngle(EArmJoint::Slew), Arm->GetJointAngle(EArmJoint::Shoulder), Arm->GetJointAngle(EArmJoint::Elbow),
			Arm->GetJointAngle(EArmJoint::WristPitch), FMath::UnwindDegrees(Arm->GetJointAngle(EArmJoint::WristRotate)),
			Arm->GetJawOpeningCm(), Arm->IsStowed() ? 1 : 0)));
	}

	// USBL fix of the ROV, from the ship's acoustic positioning system on the navigation port: Kongsberg HiPAP's
	// PSIMSSB telegram (time, transponder B01, status A = ok, cartesian C, north-oriented N, measured M, north,
	// east and depth in metres from the transceiver, expected accuracy). One per new fix.
	if (const UUsblComponent* Usbl = Vehicle->GetUsbl(); Usbl && Usbl->HasFix() && Usbl->GetLastFix().Time > LastUsblFixTime && Usbl->GetVessel())
	{
		const FUsblFix& Fix = Usbl->GetLastFix();
		LastUsblFixTime = Fix.Time;
		const FVector Offset = (Fix.Position - Usbl->GetVessel()->GetActorLocation()) / 100.0;
		const FDateTime Utc = FDateTime::UtcNow();
		Send(PortGnss, Nmea(FString::Printf(TEXT("PSIMSSB,%02d%02d%02d.%02d,B01,%s,,C,N,M,%.2f,%.2f,%.2f,%.2f,N,,"), Utc.GetHour(), Utc.GetMinute(), Utc.GetSecond(),
			Utc.GetMillisecond() / 10, Fix.bOutlier ? TEXT("V") : TEXT("A"), Offset.X, Offset.Y, Fix.DepthM, Usbl->GetExpectedErrorM())));
	}
}

void UTelemetrySubsystem::SendLars()
{
	const ALarsSystem* System = Lars.Get();
	if (!System)
	{
		return;
	}
	Send(PortLars, Nmea(FString::Printf(TEXT("PLARS,%d,%s,%.1f,%.1f,%.1f,%.1f,%d,%d"),
		int32(System->GetState()), LarsStateCode(System->GetState()), System->GetAFrameAngle(), System->GetUmbilicalLengthM(),
		System->GetLiftPointDepthM(), System->GetTensionKN(), System->bHeaveCompensation ? 1 : 0, System->IsGo() ? 1 : 0)));
}

TStatId UTelemetrySubsystem::GetStatId() const
{
	RETURN_QUICK_DECLARE_CYCLE_STAT(UTelemetrySubsystem, STATGROUP_Tickables);
}
