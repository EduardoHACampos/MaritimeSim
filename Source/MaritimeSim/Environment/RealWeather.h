// MaritimeSim - the real weather at a real place, from Open-Meteo (weather and marine forecast models, free, no key).

#pragma once

#include "CoreMinimal.h"
#include "UObject/Object.h"
#include "Environment/OceanTypes.h"
#include "Environment/DynamicWeather.h"
#include "RealWeather.generated.h"

/** A place to take the weather from. */
struct FRealWeatherSite
{
	const TCHAR* Name;
	double Latitude;
	double Longitude;
};

/** The offshore places offered in the menu (any latitude/longitude can be typed too). */
MARITIMESIM_API TArrayView<const FRealWeatherSite> GetRealWeatherSites();

/**
 * What the real weather is now at the chosen place: replicated (the host fetches it, every machine shows it). NaN = the
 * service had no value for it (e.g. no marine data for a point on land).
 */
USTRUCT()
struct MARITIMESIM_API FRealWeatherInfo
{
	GENERATED_BODY()

	UPROPERTY() bool bActive = false;		// the sea follows this place's weather
	UPROPERTY() FString Place;
	UPROPERTY() float Latitude = 0.0f;
	UPROPERTY() float Longitude = 0.0f;
	UPROPERTY() int64 UnixTime = 0;			// the moment these values are for (UTC)
	UPROPERTY() float WindKn = NAN;
	UPROPERTY() float WindFromDeg = NAN;
	UPROPERTY() float GustKn = NAN;
	UPROPERTY() float Cloud = NAN;			// 0..1
	UPROPERTY() float VisibilityM = NAN;
	UPROPERTY() float PrecipitationMm = NAN;
	UPROPERTY() float AirC = NAN;
	UPROPERTY() float WaveHs = NAN;			// total significant wave height
	UPROPERTY() float WindWaveHs = NAN;
	UPROPERTY() float WindWaveTp = NAN;
	UPROPERTY() float WindWaveFromDeg = NAN;
	UPROPERTY() float SwellHs = NAN;
	UPROPERTY() float SwellTp = NAN;
	UPROPERTY() float SwellFromDeg = NAN;
	UPROPERTY() float CurrentKn = NAN;
	UPROPERTY() float CurrentToDeg = NAN;	// where the current flows TO (oceanographic convention)
	UPROPERTY() float WaterC = NAN;

	/** The sea state these values make (Base supplies what the service doesn't give: spreading, generator settings). */
	FSeaState ToSeaState(const FSeaState& Base) const;
	/** The current: the measured surface current (tides, wind drift and the ocean's own circulation together). */
	FOceanCurrent ToCurrent() const;
	/** As a sample of the weather (the LARS forecast reads these). */
	FWeatherSample ToSample() const;
	/** One line for the screen: place, time, wind, sea, current, temperatures. */
	FString Describe() const;
};

/**
 * Fetches the weather (wind, gusts, cloud, rain, visibility, air temperature) and the marine forecast (waves, wind sea,
 * swell, surface current, water temperature) for a point: what it is now and hour by hour for two days. Two requests to
 * Open-Meteo (open-meteo.com: free for non-commercial use, data credited on screen); nothing about the player is sent,
 * only the point's coordinates.
 */
UCLASS()
class MARITIMESIM_API URealWeatherService : public UObject
{
	GENERATED_BODY()

public:
	DECLARE_DELEGATE_TwoParams(FOnFetched, bool /*bOk*/, const FString& /*Status*/);

	/** Starts fetching; Done runs on the game thread when both answers are in (or one failed). */
	void Fetch(const FString& Place, double Latitude, double Longitude, FOnFetched Done);

	bool IsBusy() const { return Pending > 0; }
	bool HasForecast() const { return Hours.Num() > 1; }

	/** The weather at a moment (UTC), interpolated between the forecast hours (the "now" values right after a fetch). */
	FRealWeatherInfo At(const FDateTime& UtcTime) const;

private:
	void OnWeather(bool bOk, const FString& Body);
	void OnMarine(bool bOk, const FString& Body);
	void Finish();

	FString Place;
	double Latitude = 0.0;
	double Longitude = 0.0;
	int32 Pending = 0;
	bool bFailed = false;
	FString Problem;
	FOnFetched OnDone;
	TArray<FRealWeatherInfo> Hours;			// hourly, both answers merged
	TArray<FRealWeatherInfo> NewWeather;	// parsed answers waiting for the other one
	TArray<FRealWeatherInfo> NewMarine;
	FRealWeatherInfo Now;					// the services' "current" values
	FRealWeatherInfo NewNowWeather;
	FRealWeatherInfo NewNowMarine;
};
