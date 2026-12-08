// MaritimeSim - records simulation data to CSV files for analysis and validation.

#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "SimRecorderSubsystem.generated.h"

/**
 * Data logger. While playing, samples every ISimRecordable actor 10 times per second and writes one CSV per
 * object, plus an event log and a session description, to Saved/SimLogs/<date_time>/.
 *
 * Why: you can't tell whether a simulation is right by looking at it. Real projects validate against numbers:
 * sea trial results, standard manoeuvres (IMO), model tests, measured ship motions. The logs feed
 * Tools/analyze_simlogs.py, which runs those checks and says what looks off and what to tune.
 * It is also how real vessels work: a data logger records every sensor for later analysis (the Gunnerus open
 * data set is exactly such a log).
 *
 * Written with plain text appends every 2 s (buffered), so a crash loses at most 2 s of data.
 */
UCLASS()
class MARITIMESIM_API USimRecorderSubsystem : public UTickableWorldSubsystem
{
	GENERATED_BODY()

public:
	virtual bool ShouldCreateSubsystem(UObject* Outer) const override;
	virtual void OnWorldBeginPlay(UWorld& InWorld) override;
	virtual void Deinitialize() override;
	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override;

	/** Adds a line to events.csv (state changes, alarms, operator actions). */
	void LogEvent(const FString& Source, const FString& Event, const FString& Detail = FString());

	/** Convenience: log an event from any object in a world, if a recorder is running there. */
	static void Event(const UObject* WorldContext, const FString& Source, const FString& Event, const FString& Detail = FString());

	const FString& GetSessionFolder() const { return Folder; }

private:
	void Sample();
	void Flush();
	void WriteSessionInfo();

	static constexpr double SampleInterval = 0.1;	// s (10 Hz)
	static constexpr double FlushInterval = 2.0;	// s

	FString Folder;
	bool bRecording = false;
	bool bSessionWritten = false;
	double StartTime = 0.0;
	double NextSampleTime = 0.0;
	double NextFlushTime = 0.0;

	TMap<FString, FString> Pending;		// file name -> text not yet written
	TSet<FString> HeaderWritten;
};
