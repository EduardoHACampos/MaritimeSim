// MaritimeSim - interface for anything whose data is logged during a simulation run.

#pragma once

#include "CoreMinimal.h"
#include "UObject/Interface.h"
#include "SimRecordable.generated.h"

UINTERFACE(MinimalAPI, meta = (CannotImplementInterfaceInBlueprint))
class USimRecordable : public UInterface
{
	GENERATED_BODY()
};

/**
 * Implemented by every actor whose state is recorded to the simulation logs (vessels, ROV, LARS).
 *
 * An interface is a contract: "anything that can tell me X". The recorder doesn't know (or include) any
 * vehicle class; it just finds the actors that implement this and asks them. New vehicles join the logs by
 * implementing it, without touching the recorder. (Unreal interfaces come in two halves: the U-class above
 * for the reflection system, the I-class below with the actual functions.)
 */
class MARITIMESIM_API ISimRecordable
{
	GENERATED_BODY()

public:
	/** File name for this object's log, without extension (e.g. "vessel_SupportVessel"). */
	virtual FString GetRecordName() const = 0;

	/** One sample: column names and values. Same names in the same order every call (they become the CSV header). */
	virtual void GetRecordFields(TArray<FString>& Names, TArray<double>& Values) const = 0;

	/** Fixed facts written once at the start (dimensions, mass, limits), as "key=value" lines. */
	virtual void GetRecordInfo(TArray<FString>& Lines) const {}
};
