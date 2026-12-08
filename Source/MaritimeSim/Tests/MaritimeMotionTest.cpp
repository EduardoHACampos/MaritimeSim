// MaritimeSim - automatic check of the ship's wave motions against R/V Gunnerus' measured data.

#include "Tests/MaritimeMotionTest.h"
#include "Vessels/VesselPawn.h"
#include "Vessels/ResearchVessel.h"
#include "Vessels/DynamicPositioningComponent.h"
#include "Environment/OceanSurface.h"
#include "Environment/OceanSubsystem.h"
#include "Components/PrimitiveComponent.h"
#include "GameFramework/PlayerController.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"

namespace
{
	// Measured on the real ship (Tools/gunnerus_reference.py): RMS and mean period per heading case.
	struct FMeasured
	{
		const TCHAR* Name;
		float AngleToWave1;	// deg: 90 = wave 1 on the beam, 180 = along the ship's axis
		float RollRms, RollT, PitchRms, PitchT, HeaveRms, HeaveT;
	};
	const FMeasured Cases[] = {
		{ TEXT("case 1 (wave 1 abeam)"),      90.0f, 2.79f, 6.2f, 0.47f, 5.5f, 0.146f, 6.5f },
		{ TEXT("case 4 (wave 1 at 135 deg)"), 135.0f, 1.45f, 6.1f, 0.76f, 5.8f, 0.141f, 7.1f },
		{ TEXT("case 7 (wave 1 end-on)"),     180.0f, 1.19f, 6.1f, 0.65f, 6.1f, 0.129f, 7.0f } };
	constexpr double Settle = 30.0;
	constexpr double Measure = 150.0;

	AVesselPawn* FindShip(UWorld* World)
	{
		for (TActorIterator<AResearchVessel> It(World); It; ++It)
		{
			return *It;
		}
		return nullptr;
	}

	/** RMS about the mean, and the mean period between upward crossings of the mean. */
	void Statistics(const TArray<float>& T, const TArray<float>& V, float& OutRms, float& OutPeriod)
	{
		double Mean = 0.0;
		for (const float X : V) { Mean += X; }
		Mean /= FMath::Max(V.Num(), 1);
		double Sq = 0.0;
		int32 Crossings = 0;
		float First = 0.0f, Last = 0.0f;
		for (int32 i = 0; i < V.Num(); ++i)
		{
			Sq += FMath::Square(V[i] - Mean);
			if (i > 0 && V[i - 1] < Mean && V[i] >= Mean)
			{
				First = Crossings == 0 ? T[i] : First;
				Last = T[i];
				++Crossings;
			}
		}
		OutRms = FMath::Sqrt(Sq / FMath::Max(V.Num(), 1));
		OutPeriod = Crossings > 1 ? (Last - First) / (Crossings - 1) : 0.0f;
	}
}

bool UMaritimeMotionTestSubsystem::ShouldCreateSubsystem(UObject* Outer) const
{
	const UWorld* World = Cast<UWorld>(Outer);
	FString Value;
	return World && World->WorldType == EWorldType::Game
		&& (FParse::Param(FCommandLine::Get(), TEXT("MaritimeMotionTest")) || FParse::Value(FCommandLine::Get(), TEXT("MaritimeMotionTest="), Value));
}

void UMaritimeMotionTestSubsystem::StartDecay(int32 Which)
{
	// Still water, no wind, no DP: heel (or trim) the ship and let go. The way the motion dies out gives its
	// natural period and its damping, the two numbers that decide how it answers the waves (a "decay test", done
	// on real ships and models the same way).
	Decay = Which;
	CaseStart = Clock;
	Time.Reset();
	Roll.Reset();
	Pitch.Reset();
	Heave.Reset();
	AVesselPawn* Ship = FindShip(GetWorld());
	Ship->StopEngines();
	Ship->SetActorLocationAndRotation(Home, Which == 0 ? FRotator(0.0, 70.0, 8.0) : FRotator(4.0, 70.0, 0.0), false, nullptr, ETeleportType::TeleportPhysics);
	if (UPrimitiveComponent* Hull = Cast<UPrimitiveComponent>(Ship->GetRootComponent()))
	{
		Hull->SetPhysicsLinearVelocity(FVector::ZeroVector);
		Hull->SetPhysicsAngularVelocityInRadians(FVector::ZeroVector);
	}
}

void UMaritimeMotionTestSubsystem::FinishDecay()
{
	// Period: mean time between upward zero crossings. Damping ratio from two successive peaks on the same side:
	// logarithmic decrement d = ln(x1 / x2), zeta = d / sqrt(4 pi^2 + d^2).
	const TArray<float>& V = Decay == 0 ? Roll : Pitch;
	float Rms, Period;
	Statistics(Time, V, Rms, Period);
	TArray<float> Peaks;
	for (int32 i = 1; i + 1 < V.Num(); ++i)
	{
		if (V[i] > 0.05f && V[i] >= V[i - 1] && V[i] > V[i + 1] && (Peaks.Num() == 0 || Time[i] - Time[0] > 0.0f))
		{
			if (Peaks.Num() == 0 || FMath::Abs(V[i] - Peaks.Last()) > 1.0e-4f)
			{
				Peaks.Add(V[i]);
			}
		}
	}
	// The curve itself, one value per second (to see the shape: oscillating, creeping, or stuck at a list).
	FString Curve;
	float NextSecond = 0.0f;
	for (int32 i = 0; i < V.Num(); ++i)
	{
		if (Time[i] >= NextSecond)
		{
			Curve += FString::Printf(TEXT("%.2f "), V[i]);
			NextSecond += 1.0f;
		}
	}
	UE_LOG(LogTemp, Display, TEXT("[MotionTest] %s curve (deg, 1 per s): %s"), Decay == 0 ? TEXT("roll") : TEXT("pitch"), *Curve);
	float Zeta = 1.0f;
	if (Peaks.Num() >= 2 && Peaks[1] > 0.0f)
	{
		const float D = FMath::Loge(Peaks[0] / Peaks[1]);
		Zeta = D / FMath::Sqrt(4.0f * PI * PI + D * D);
	}
	UE_LOG(LogTemp, Display, TEXT("[MotionTest] %s decay: natural period %.2f s, damping ratio %.3f (peaks: %s)%s"), Decay == 0 ? TEXT("ROLL") : TEXT("PITCH"), Period, Zeta,
		*FString::JoinBy(Peaks, TEXT(" "), [](float P) { return FString::Printf(TEXT("%.2f"), P); }).Left(60),
		Decay == 0 ? TEXT("   [real ship: roll period ~6.1 s]") : TEXT(""));
	Summary.Add(FString::Printf(TEXT("%s decay: period %.2f s, damping ratio %.3f"), Decay == 0 ? TEXT("roll") : TEXT("pitch"), Period, Zeta));
}

TStatId UMaritimeMotionTestSubsystem::GetStatId() const
{
	RETURN_QUICK_DECLARE_CYCLE_STAT(UMaritimeMotionTestSubsystem, STATGROUP_Tickables);
}

void UMaritimeMotionTestSubsystem::StartCase(int32 Index)
{
	Case = Index;
	CaseStart = Clock;
	Time.Reset();
	Roll.Reset();
	Pitch.Reset();
	Heave.Reset();
	AVesselPawn* Ship = FindShip(GetWorld());
	// Wave 1 comes from 340 deg, wave 2 from 80 deg (see sea_preset in setup_water_scene.py). Heading 70 puts
	// wave 1 on the beam and wave 2 on the bow, the trial's case 1; each further case turns the ship 15 deg.
	const float Heading = 70.0f + (Cases[Index].AngleToWave1 - 90.0f);
	Ship->StopEngines();
	Ship->SetActorLocationAndRotation(Home, FRotator(0.0, Heading, 0.0), false, nullptr, ETeleportType::TeleportPhysics);
	if (UPrimitiveComponent* Hull = Cast<UPrimitiveComponent>(Ship->GetRootComponent()))
	{
		Hull->SetPhysicsLinearVelocity(FVector::ZeroVector);
		Hull->SetPhysicsAngularVelocityInRadians(FVector::ZeroVector);
	}
	if (UDynamicPositioningComponent* DP = Ship->FindComponentByClass<UDynamicPositioningComponent>())
	{
		DP->bMinimumPowerHeading = false;	// the trial held each heading on purpose
		DP->Engage();
	}
	UE_LOG(LogTemp, Display, TEXT("[MotionTest] --- %s: heading %03.0f, DP on ---"), Cases[Index].Name, Heading);
}

void UMaritimeMotionTestSubsystem::FinishCase()
{
	float RollRms, RollT, PitchRms, PitchT, HeaveRms, HeaveT;
	Statistics(Time, Roll, RollRms, RollT);
	Statistics(Time, Pitch, PitchRms, PitchT);
	Statistics(Time, Heave, HeaveRms, HeaveT);
	const FMeasured& M = Cases[Case];
	const FString Line = FString::Printf(TEXT("%-28s roll %.2f deg / %.1f s (real %.2f / %.1f)   pitch %.2f deg / %.1f s (real %.2f / %.1f)   heave %.3f m / %.1f s (real %.3f / %.1f)"),
		M.Name, RollRms, RollT, M.RollRms, M.RollT, PitchRms, PitchT, M.PitchRms, M.PitchT, HeaveRms, HeaveT, M.HeaveRms, M.HeaveT);
	UE_LOG(LogTemp, Display, TEXT("[MotionTest] %s"), *Line);
	Summary.Add(Line);
}

void UMaritimeMotionTestSubsystem::Tick(float DeltaTime)
{
	Super::Tick(DeltaTime);
	Clock += DeltaTime;
	UWorld* World = GetWorld();
	AVesselPawn* Ship = FindShip(World);
	const UOceanSubsystem* Ocean = World->GetSubsystem<UOceanSubsystem>();
	if (!Ship || !Ocean || Clock < 3.0 || Case >= int32(UE_ARRAY_COUNT(Cases)))
	{
		return;
	}
	if (Case == -1)
	{
		// The measured day's sea (the level's manual wave list), light wind, no current.
		for (TActorIterator<AOceanSurface> It(World); It; ++It)
		{
			FSeaState Sea = FSeaState::ForPreset(ESeaStatePreset::Calm);
			Sea.WindSpeedKn = 6.0f;
			It->SetCustomSeaState(Sea);
			It->SetSeaStatePreset(ESeaStatePreset::Manual);
			It->SetCurrentPreset(ECurrentPreset::None);
		}
		Home = Ship->GetActorLocation();
		UE_LOG(LogTemp, Display, TEXT("[MotionTest] sea of the trial day: Hs %.2f m from %d wave components"), Ocean->GetSignificantWaveHeight(), Ocean->GetWaves().Num());
		if (const UPrimitiveComponent* Hull = Cast<UPrimitiveComponent>(Ship->GetRootComponent()))
		{
			// What the physics engine really uses: mass, radii of gyration (sqrt(I / m)) and the centre of mass.
			const FVector I = Hull->GetInertiaTensor();	// kg cm^2, in the body's principal axes
			const double M = Hull->GetMass();
			const FVector Com = Ship->GetActorTransform().InverseTransformPosition(Hull->GetCenterOfMass());
			UE_LOG(LogTemp, Display, TEXT("[MotionTest] body: mass %.0f t, radii of gyration roll %.2f m pitch %.2f m yaw %.2f m, centre of mass (%.2f, %.2f, %.2f) m from the box centre"),
				M / 1000.0, FMath::Sqrt(I.X / M) / 100.0, FMath::Sqrt(I.Y / M) / 100.0, FMath::Sqrt(I.Z / M) / 100.0, Com.X / 100.0, Com.Y / 100.0, Com.Z / 100.0);
		}
		// Decay tests first, in still water (the waves come back for the heading cases).
		World->GetSubsystem<UOceanSubsystem>()->SetWaves(TArray<FOceanWave>());
		for (TActorIterator<AOceanSurface> It(World); It; ++It)
		{
			FSeaState Still = It->GetSeaStateSettings();
			Still.WindSpeedKn = 0.0f;
			It->CustomSeaState = Still;
		}
		FSeaState NoWind;
		NoWind.WindSpeedKn = 0.0f;
		World->GetSubsystem<UOceanSubsystem>()->SetSeaState(NoWind, false);
		Case = -2;
		StartDecay(0);
		return;
	}
	if (Case == -2)
	{
		const double Td = Clock - CaseStart;
		const FRotator R = Ship->GetActorRotation();
		Time.Add(float(Td));
		Roll.Add(R.Roll);
		Pitch.Add(R.Pitch);
		if (Td >= (Decay == 0 ? 45.0 : 25.0))
		{
			FinishDecay();
			if (Decay == 0)
			{
				StartDecay(1);
				return;
			}
			FString Only;
			if (FParse::Value(FCommandLine::Get(), TEXT("MaritimeMotionTest="), Only) && Only.StartsWith(TEXT("decay")))
			{
				Case = UE_ARRAY_COUNT(Cases);
				UE_LOG(LogTemp, Display, TEXT("[MotionTest] done"));
				World->GetFirstPlayerController()->ConsoleCommand(TEXT("quit"));
				return;
			}
			// Waves and light wind back on for the heading cases.
			for (TActorIterator<AOceanSurface> It(World); It; ++It)
			{
				FSeaState Sea = FSeaState::ForPreset(ESeaStatePreset::Calm);
				Sea.WindSpeedKn = 6.0f;
				It->SetCustomSeaState(Sea);
				It->SetSeaStatePreset(ESeaStatePreset::Manual);
			}
			StartCase(0);
		}
		return;
	}
	const double T = Clock - CaseStart;
	if (T >= Settle)
	{
		const FRotator R = Ship->GetActorRotation();
		Time.Add(float(T));
		Roll.Add(R.Roll);
		Pitch.Add(R.Pitch);
		Heave.Add(float((Ship->GetActorLocation().Z - Ocean->GetSeaLevel()) / 100.0));
	}
	if (T >= Settle + Measure)
	{
		FinishCase();
		if (Case + 1 < int32(UE_ARRAY_COUNT(Cases)))
		{
			StartCase(Case + 1);
		}
		else
		{
			Case = UE_ARRAY_COUNT(Cases);
			for (const FString& Line : Summary)
			{
				UE_LOG(LogTemp, Display, TEXT("[MotionTest] SUMMARY %s"), *Line);
			}
			UE_LOG(LogTemp, Display, TEXT("[MotionTest] done"));
			if (APlayerController* PC = World->GetFirstPlayerController())
			{
				PC->ConsoleCommand(TEXT("quit"));
			}
		}
	}
}
