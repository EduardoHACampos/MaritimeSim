// MaritimeSim - automatic check of the sea states and the wind.

#include "Tests/MaritimeSeaTest.h"
#include "Vessels/VesselPawn.h"
#include "Vessels/ResearchVessel.h"
#include "Vessels/DynamicPositioningComponent.h"
#include "Vessels/MarinePropulsionComponent.h"
#include "Vessels/WindLoadComponent.h"
#include "Subsea/LarsSystem.h"
#include "Environment/OceanSurface.h"
#include "Environment/OceanSubsystem.h"
#include "Environment/SeaSpectrum.h"
#include "Camera/CameraActor.h"
#include "Camera/CameraComponent.h"
#include "GameFramework/PlayerController.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "HAL/FileManager.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"
#include "UnrealClient.h"

namespace
{
	const ESeaStatePreset TestSeas[] = { ESeaStatePreset::Calm, ESeaStatePreset::Slight, ESeaStatePreset::Moderate, ESeaStatePreset::Rough, ESeaStatePreset::VeryRough };
	const TCHAR* TestNames[] = { TEXT("smooth"), TEXT("slight"), TEXT("moderate"), TEXT("rough"), TEXT("very_rough") };
	constexpr int32 NumSeas = UE_ARRAY_COUNT(TestSeas);
	constexpr int32 DPPhase = NumSeas;	// after the sea states
	constexpr double PhaseLength = 75.0;	// s per sea state
	constexpr double SettleTime = 15.0;		// s before measuring (the ship settles into the new sea)
	constexpr double DPLength = 300.0;		// s of DP at the end
	constexpr double PointSpacing = 4000.0;	// cm between the 9 wave-measuring points

	AVesselPawn* FindShip(UWorld* World)
	{
		for (TActorIterator<AResearchVessel> It(World); It; ++It)
		{
			return *It;
		}
		for (TActorIterator<AVesselPawn> It(World); It; ++It)
		{
			return *It;
		}
		return nullptr;
	}

	AOceanSurface* FindSurface(UWorld* World)
	{
		for (TActorIterator<AOceanSurface> It(World); It; ++It)
		{
			return *It;
		}
		return nullptr;
	}

	double Deg360(double Deg) { return FMath::Fmod(Deg + 720.0, 360.0); }
}

bool UMaritimeSeaTestSubsystem::ShouldCreateSubsystem(UObject* Outer) const
{
	const UWorld* World = Cast<UWorld>(Outer);
	FString Mode;
	return World && World->WorldType == EWorldType::Game
		&& (FParse::Param(FCommandLine::Get(), TEXT("MaritimeSeaTest")) || FParse::Value(FCommandLine::Get(), TEXT("MaritimeSeaTest="), Mode));
}

TStatId UMaritimeSeaTestSubsystem::GetStatId() const
{
	RETURN_QUICK_DECLARE_CYCLE_STAT(UMaritimeSeaTestSubsystem, STATGROUP_Tickables);
}

void UMaritimeSeaTestSubsystem::Aim(const AActor* Ship)
{
	// An outside camera off the ship's quarter, 14 m above the sea: shows the waves and how the ship moves in them.
	APlayerController* PC = GetWorld()->GetFirstPlayerController();
	if (!PC)
	{
		return;
	}
	if (!Viewer.IsValid())
	{
		Viewer = GetWorld()->SpawnActor<ACameraActor>();
		if (Viewer.IsValid())
		{
			Viewer->GetCameraComponent()->SetFieldOfView(70.0f);
			Viewer->GetCameraComponent()->bConstrainAspectRatio = false;
		}
	}
	if (Viewer.IsValid())
	{
		const UOceanSubsystem* Ocean = GetWorld()->GetSubsystem<UOceanSubsystem>();
		const FVector Target = Ship->GetActorLocation() + FVector(0, 0, 300);
		FVector From = Ship->GetActorLocation() + FRotator(0.0, Ship->GetActorRotation().Yaw + 125.0, 0.0).Vector() * 6000.0;
		From.Z = (Ocean ? Ocean->GetSeaLevel() : 0.0) + 1400.0;
		Viewer->SetActorLocationAndRotation(From, (Target - From).Rotation());
		if (PC->GetViewTarget() != Viewer.Get())
		{
			PC->SetViewTarget(Viewer.Get());
		}
	}
}

void UMaritimeSeaTestSubsystem::StartPhase(int32 Index)
{
	UWorld* World = GetWorld();
	AVesselPawn* Ship = FindShip(World);
	AOceanSurface* Surface = FindSurface(World);
	Phase = Index;
	PhaseStart = Clock;
	bShot = false;
	NextLog = Clock;
	FMemory::Memzero(Sum);
	FMemory::Memzero(SumSq);
	Samples = 0;
	MaxRoll = MaxPitch = HeaveSum = HeaveSumSq = FrameSum = SurfaceMsSum = 0.0;
	Frames = 0;
	DriftStartTime = -1.0;
	WindLoadSum = FVector::ZeroVector;
	RelAngleSum = 0.0;
	HeadingAtStart = Ship->GetActorRotation().Yaw;
	Center = FVector2D(Ship->GetActorLocation()) + FVector2D(15000.0, 0.0);	// 150 m away: undisturbed water

	if (Index < NumSeas)
	{
		Surface->SetSeaStatePreset(TestSeas[Index]);
		const FSeaState Sea = Surface->GetSeaStateSettings();
		UE_LOG(LogTemp, Display, TEXT("[SeaTest] --- %s: Hs %.1f m Tp %.1f s (gamma %.2f) + swell %.1f m %.0f s, wind %.0f kn from %03.0f ---"),
			TestNames[Index], Sea.SignificantWaveHeight, Sea.PeakPeriod, MaritimeSea::GetGamma(Sea), Sea.SwellHeight, Sea.SwellPeriod, Sea.WindSpeedKn, Sea.WindFromDeg);
	}
	else if (Index == DPPhase)
	{
		Surface->SetSeaStatePreset(ESeaStatePreset::Rough);
		Surface->SetCurrentPreset(ECurrentPreset::Moderate);
		if (UDynamicPositioningComponent* DP = Ship->FindComponentByClass<UDynamicPositioningComponent>())
		{
			DP->Engage();
		}
		DPMaxOffset = DPOffsetSum = 0.0;
		DPSamples = 0;
		UE_LOG(LogTemp, Display, TEXT("[SeaTest] --- DP: rough sea, wind 24 kn, moderate current; DP engaged ---"));
	}
}

void UMaritimeSeaTestSubsystem::FinishPhase()
{
	UWorld* World = GetWorld();
	AVesselPawn* Ship = FindShip(World);
	AOceanSurface* Surface = FindSurface(World);
	const UOceanSubsystem* Ocean = World->GetSubsystem<UOceanSubsystem>();
	const FSeaState Sea = Surface->GetSeaStateSettings();

	// Hs measured like a wave buoy: 4 x standard deviation of the surface elevation, at each of the 9 points.
	double HsMin = 1e9, HsMax = 0.0, HsMean = 0.0;
	for (int32 i = 0; i < 9; ++i)
	{
		const double Mean = Sum[i] / FMath::Max(Samples, 1);
		const double Hs = 4.0 * FMath::Sqrt(FMath::Max(SumSq[i] / FMath::Max(Samples, 1) - Mean * Mean, 0.0));
		HsMin = FMath::Min(HsMin, Hs);
		HsMax = FMath::Max(HsMax, Hs);
		HsMean += Hs / 9.0;
	}
	const double HeaveMean = HeaveSum / FMath::Max(Frames, 1);
	const double HeaveSd = FMath::Sqrt(FMath::Max(HeaveSumSq / FMath::Max(Frames, 1) - HeaveMean * HeaveMean, 0.0));

	// Drift over the last 30 s, and the speed a beam-on hull would settle at: wind side force = sway drag
	// (0.5 rho Cy A Urel^2 = SwayDrag v^2, with Urel = U - v: a few rounds of substitution).
	const FVector Drift = (Ship->GetActorLocation() - DriftStart) / FMath::Max(Clock - DriftStartTime, 1.0) / 100.0;
	const UWindLoadComponent* Wind = Ship->FindComponentByClass<UWindLoadComponent>();
	const UMarinePropulsionComponent* Prop = Ship->FindComponentByClass<UMarinePropulsionComponent>();
	double Expected = 0.0;
	if (Wind && Prop)
	{
		const double U = MaritimeSea::WindAtHeight(Sea.WindSpeedKn * 0.51444, Wind->AreaHeightM);
		for (int32 k = 0; k < 6; ++k)
		{
			Expected = FMath::Sqrt(0.5 * 1.226 * Wind->SwayCoefficient * Wind->LateralAreaM2 * FMath::Square(U - Expected) / (Prop->SwayDrag * 1000.0));
		}
	}
	const FVector Load = WindLoadSum / FMath::Max(Frames, 1) / 1000.0;
	const ALarsSystem* Lars = Ship->GetLars();

	UE_LOG(LogTemp, Display, TEXT("[SeaTest] %s: Hs set %.2f m, measured %.2f m (9 points: %.2f..%.2f)  |  ship roll max %.1f deg, pitch max %.1f deg, heave sd %.2f m"),
		TestNames[Phase], Sea.GetTotalHs(), HsMean, HsMin, HsMax, MaxRoll, MaxPitch, HeaveSd);
	UE_LOG(LogTemp, Display, TEXT("[SeaTest] %s: wind %.0f kn, mean load fwd %+.1f kN side %+.1f kN yaw %+.0f kNm, relative wind %.0f deg off the bow  |  drift %.2f kn toward %03.0f (wind toward %03.0f), heading %05.1f -> %05.1f, beam-on drift expected %.2f kn"),
		TestNames[Phase], Sea.WindSpeedKn, Load.X, Load.Y, Load.Z, RelAngleSum / FMath::Max(Frames, 1), Drift.Size2D() / 0.51444,
		Deg360(FMath::RadiansToDegrees(FMath::Atan2(Drift.Y, Drift.X))), Deg360(Sea.WindFromDeg + 180.0), Deg360(HeadingAtStart),
		Deg360(Ship->GetActorRotation().Yaw), Expected / 0.51444);
	UE_LOG(LogTemp, Display, TEXT("[SeaTest] %s: LARS %s %s  |  frame %.1f ms, ocean mesh update %.2f ms, %d wave components"),
		TestNames[Phase], Lars && Lars->IsGo() ? TEXT("GO") : TEXT("NO-GO"), Lars ? *Lars->GetNoGoReason() : TEXT("(no LARS)"),
		FrameSum / FMath::Max(Frames, 1) * 1000.0, SurfaceMsSum / FMath::Max(Frames, 1), Ocean ? Ocean->GetWaves().Num() : 0);
}

void UMaritimeSeaTestSubsystem::Tick(float DeltaTime)
{
	Super::Tick(DeltaTime);
	Clock += DeltaTime;
	UWorld* World = GetWorld();
	AVesselPawn* Ship = FindShip(World);
	AOceanSurface* Surface = FindSurface(World);
	const UOceanSubsystem* Ocean = World->GetSubsystem<UOceanSubsystem>();
	if (!Ship || !Surface || !Ocean || Clock < 3.0 || Phase > DPPhase)
	{
		return;
	}
	if (Phase < 0)
	{
		// -MaritimeSeaTest=dp: only the DP part, from rest (quick check of the DP); otherwise everything.
		FString Mode;
		FParse::Value(FCommandLine::Get(), TEXT("MaritimeSeaTest="), Mode);
		Surface->SetCurrentPreset(ECurrentPreset::None);	// wind and waves only, so the drift is the wind's
		StartPhase(Mode.Equals(TEXT("dp"), ESearchCase::IgnoreCase) ? DPPhase : 0);
	}
	Aim(Ship);
	const double T = Clock - PhaseStart;
	const double Time = Ocean->GetOceanTime();
	const double SeaLevel = Ocean->GetSeaLevel();
	const UWindLoadComponent* Wind = Ship->FindComponentByClass<UWindLoadComponent>();

	if (Phase < NumSeas)
	{
		if (T >= SettleTime)
		{
			for (int32 i = 0; i < 9; ++i)
			{
				const FVector2D P = Center + FVector2D((i % 3) - 1, (i / 3) - 1) * PointSpacing;
				const double H = (Ocean->GetWaterHeightAt(P, Time) - SeaLevel) / 100.0;
				Sum[i] += H;
				SumSq[i] += H * H;
			}
			++Samples;
			const FRotator R = Ship->GetActorRotation();
			MaxRoll = FMath::Max(MaxRoll, double(FMath::Abs(R.Roll)));
			MaxPitch = FMath::Max(MaxPitch, double(FMath::Abs(R.Pitch)));
			const double Z = (Ship->GetActorLocation().Z - SeaLevel) / 100.0;
			HeaveSum += Z;
			HeaveSumSq += Z * Z;
			FrameSum += DeltaTime;
			SurfaceMsSum += Surface->GetLastSurfaceUpdateMs();
			++Frames;
			if (Wind)
			{
				WindLoadSum += Wind->GetLoad();
				RelAngleSum += FMath::Abs(Wind->GetRelativeWindAngleDeg());
			}
			if (DriftStartTime < 0.0 && T >= PhaseLength - 30.0)
			{
				DriftStart = Ship->GetActorLocation();
				DriftStartTime = Clock;
			}
		}
		if (!bShot && T >= PhaseLength - 4.0)
		{
			const FString Dir = FPaths::ProjectSavedDir() / TEXT("SeaTest");
			IFileManager::Get().MakeDirectory(*Dir, true);
			const FString File = Dir / FString::Printf(TEXT("%d_%s.png"), Phase + 1, TestNames[Phase]);
			FScreenshotRequest::RequestScreenshot(File, false, false);
			bShot = true;
		}
		if (T >= PhaseLength)
		{
			FinishPhase();
			StartPhase(Phase + 1);
		}
		return;
	}

	// Last phase: DP in wind, waves and current.
	const UDynamicPositioningComponent* DP = Ship->FindComponentByClass<UDynamicPositioningComponent>();
	if (!DP)
	{
		Phase = DPPhase + 1;
		return;
	}
	if (T > 60.0)
	{
		DPMaxOffset = FMath::Max(DPMaxOffset, double(DP->GetPositionErrorM()));
		DPOffsetSum += DP->GetPositionErrorM();
		++DPSamples;
	}
	if (Clock >= NextLog)
	{
		NextLog += 10.0;
		const FVector F = DP->GetThrustFraction() * 100.0f;
		const FVector Load = Wind ? Wind->GetLoad() / 1000.0 : FVector::ZeroVector;
		UE_LOG(LogTemp, Display, TEXT("[SeaTest] DP t=%5.1f  off station %5.2f m  heading %05.1f (set %05.1f)  thrust fwd %+4.0f%% side %+4.0f%% turn %+4.0f%%  wind now %.0f kn, rel %.0f deg, load fwd %+.1f side %+.1f kN"),
			T, DP->GetPositionErrorM(), Deg360(Ship->GetActorRotation().Yaw), Deg360(DP->GetTargetHeading()), F.X, F.Y, F.Z,
			Ocean->GetWindNowKn(), Wind ? Wind->GetRelativeWindAngleDeg() : 0.0f, Load.X, Load.Y);
	}
	if (T >= DPLength)
	{
		const ALarsSystem* Lars = Ship->GetLars();
		UE_LOG(LogTemp, Display, TEXT("[SeaTest] DP result (after the first minute): mean off station %.2f m, max %.2f m  |  LARS %s %s"),
			DPOffsetSum / FMath::Max(DPSamples, 1), DPMaxOffset, Lars && Lars->IsGo() ? TEXT("GO") : TEXT("NO-GO"), Lars ? *Lars->GetNoGoReason() : TEXT(""));
		UE_LOG(LogTemp, Display, TEXT("[SeaTest] done"));
		Phase = DPPhase + 1;
		if (APlayerController* PC = World->GetFirstPlayerController())
		{
			PC->ConsoleCommand(TEXT("quit"));
		}
	}
}
