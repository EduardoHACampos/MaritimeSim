// MaritimeSim - records simulation data to CSV files for analysis and validation.

#include "Data/SimRecorderSubsystem.h"
#include "UI/MaritimeHud.h"
#include "Data/SimRecordable.h"
#include "Environment/OceanSubsystem.h"
#include "Engine/World.h"
#include "Engine/Engine.h"
#include "EngineUtils.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "HAL/FileManager.h"

bool USimRecorderSubsystem::ShouldCreateSubsystem(UObject* Outer) const
{
	// Only when the simulation actually runs (Play in editor or a packaged game), not in the editor's world.
	const UWorld* World = Cast<UWorld>(Outer);
	return World && (World->WorldType == EWorldType::PIE || World->WorldType == EWorldType::Game);
}

void USimRecorderSubsystem::OnWorldBeginPlay(UWorld& InWorld)
{
	Super::OnWorldBeginPlay(InWorld);
	if (InWorld.GetNetMode() == NM_Client)
	{
		return;	// a client only shows copies of the server's vehicles: the server records the simulation
	}

	Folder = FPaths::ProjectSavedDir() / TEXT("SimLogs") / FDateTime::Now().ToString(TEXT("%Y-%m-%d_%H-%M-%S"));
	IFileManager::Get().MakeDirectory(*Folder, true);
	StartTime = InWorld.GetTimeSeconds();
	NextSampleTime = StartTime;
	NextFlushTime = StartTime + FlushInterval;
	bRecording = true;

	Pending.Add(TEXT("events"), TEXT("t_s,source,event,detail\n"));
	// session.txt is written at the first sample, not here: some actors (the ROV, spawned by the LARS) only
	// appear during their owners' BeginPlay, which can run after this.

	if (GEngine)
	{
		UMaritimeHudSubsystem::Line(this, 1098, 8.0f, FColor::Silver,
			TEXT("Recording simulation data (10 Hz) to Saved/SimLogs/") + FPaths::GetCleanFilename(Folder));
	}
}

void USimRecorderSubsystem::WriteSessionInfo()
{
	// Everything needed to interpret the logs later: the sea state and each recorded object's fixed data.
	FString Text = FString::Printf(TEXT("date=%s\nmap=%s\nsample_rate_hz=%.0f\n"),
		*FDateTime::Now().ToString(), *GetWorld()->GetMapName(), 1.0 / SampleInterval);

	if (const UOceanSubsystem* Ocean = GetWorld()->GetSubsystem<UOceanSubsystem>())
	{
		Text += FString::Printf(TEXT("ocean.hs_m=%.3f\nocean.sea_level_m=%.3f\n"), Ocean->GetSignificantWaveHeight(), Ocean->GetSeaLevel() / 100.0);
		const FSeaState& Sea = Ocean->GetSeaState();
		Text += FString::Printf(TEXT("ocean.sea_state=%s;wind_sea_hs_m:%.2f;tp_s:%.2f;swell_hs_m:%.2f;swell_tp_s:%.2f;swell_from_deg:%.0f;seed:%d\n"),
			Ocean->IsSpectralSea() ? TEXT("jonswap") : TEXT("manual"), Sea.SignificantWaveHeight, Sea.PeakPeriod, Sea.SwellHeight, Sea.SwellPeriod, Sea.SwellFromDeg, Sea.Seed);
		Text += FString::Printf(TEXT("ocean.wind=mean_kn:%.1f;from_deg:%.0f;gustiness:%.2f\n"), Sea.WindSpeedKn, Sea.WindFromDeg, Sea.Gustiness);
		int32 Index = 0;
		for (const FOceanWave& Wave : Ocean->GetWaves())
		{
			// Wave period from deep-water dispersion: T = sqrt(2*pi*L / g).
			const double Period = FMath::Sqrt(UE_DOUBLE_TWO_PI * Wave.Wavelength / 9.81);
			Text += FString::Printf(TEXT("ocean.wave%d=amplitude_m:%.2f;wavelength_m:%.1f;period_s:%.2f;direction_deg:%.0f;steepness:%.2f\n"),
				Index++, Wave.Amplitude, Wave.Wavelength, Period, Wave.DirectionDeg, Wave.Steepness);
		}
	}

	for (TActorIterator<AActor> It(GetWorld()); It; ++It)
	{
		if (const ISimRecordable* Recordable = Cast<ISimRecordable>(*It))
		{
			TArray<FString> Lines;
			Recordable->GetRecordInfo(Lines);
			const FString Prefix = Recordable->GetRecordName() + TEXT(".");
			for (const FString& Line : Lines)
			{
				Text += Prefix + Line + TEXT("\n");
			}
		}
	}
	FFileHelper::SaveStringToFile(Text, *(Folder / TEXT("session.txt")), FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM);
}

void USimRecorderSubsystem::Tick(float DeltaTime)
{
	Super::Tick(DeltaTime);
	if (!bRecording)
	{
		return;
	}

	const double Now = GetWorld()->GetTimeSeconds();
	if (Now >= NextSampleTime)
	{
		Sample();
		// Fixed sample times (not "now + interval") so the rate doesn't drift with the frame rate.
		NextSampleTime += SampleInterval * FMath::Max(1.0, FMath::FloorToDouble((Now - NextSampleTime) / SampleInterval) + 1.0);
	}
	if (Now >= NextFlushTime)
	{
		Flush();
		NextFlushTime = Now + FlushInterval;
	}
}

void USimRecorderSubsystem::Sample()
{
	if (!bSessionWritten)
	{
		WriteSessionInfo();
		bSessionWritten = true;
	}

	const double T = GetWorld()->GetTimeSeconds() - StartTime;
	TArray<FString> Names;
	TArray<double> Values;

	for (TActorIterator<AActor> It(GetWorld()); It; ++It)
	{
		const ISimRecordable* Recordable = Cast<ISimRecordable>(*It);
		if (!Recordable)
		{
			continue;
		}
		Names.Reset();
		Values.Reset();
		Recordable->GetRecordFields(Names, Values);
		const FString File = Recordable->GetRecordName();
		FString& Text = Pending.FindOrAdd(File);

		if (!HeaderWritten.Contains(File))
		{
			Text += TEXT("t_s,") + FString::Join(Names, TEXT(",")) + TEXT("\n");
			HeaderWritten.Add(File);
		}
		Text += FString::Printf(TEXT("%.2f"), T);
		for (const double V : Values)
		{
			Text += FString::Printf(TEXT(",%.4f"), V);
		}
		Text += TEXT("\n");
	}
}

void USimRecorderSubsystem::Flush()
{
	for (TPair<FString, FString>& Entry : Pending)
	{
		if (Entry.Value.IsEmpty())
		{
			continue;
		}
		FFileHelper::SaveStringToFile(Entry.Value, *(Folder / (Entry.Key + TEXT(".csv"))),
			FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM, &IFileManager::Get(), FILEWRITE_Append);
		Entry.Value.Reset();
	}
}

void USimRecorderSubsystem::LogEvent(const FString& Source, const FString& Event, const FString& Detail)
{
	if (!bRecording)
	{
		return;
	}
	// Commas would break the CSV columns.
	const FString Clean = Detail.Replace(TEXT(","), TEXT(";"));
	Pending.FindOrAdd(TEXT("events")) += FString::Printf(TEXT("%.2f,%s,%s,%s\n"),
		GetWorld()->GetTimeSeconds() - StartTime, *Source, *Event, *Clean);
}

void USimRecorderSubsystem::Event(const UObject* WorldContext, const FString& Source, const FString& Event, const FString& Detail)
{
	const UWorld* World = WorldContext ? WorldContext->GetWorld() : nullptr;
	if (USimRecorderSubsystem* Recorder = World ? World->GetSubsystem<USimRecorderSubsystem>() : nullptr)
	{
		Recorder->LogEvent(Source, Event, Detail);
	}
}

void USimRecorderSubsystem::Deinitialize()
{
	if (bRecording)
	{
		Flush();	// write what is left when Play stops
		bRecording = false;
	}
	Super::Deinitialize();
}

TStatId USimRecorderSubsystem::GetStatId() const
{
	RETURN_QUICK_DECLARE_CYCLE_STAT(USimRecorderSubsystem, STATGROUP_Tickables);
}
