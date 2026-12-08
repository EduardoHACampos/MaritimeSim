// MaritimeSim - the real weather at a real place, from Open-Meteo (weather and marine forecast models, free, no key).

#include "Environment/RealWeather.h"
#include "HttpModule.h"
#include "Interfaces/IHttpRequest.h"
#include "Interfaces/IHttpResponse.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

namespace
{
	const FRealWeatherSite Sites[] = {
		{ TEXT("Rio de Janeiro (off Copacabana)"), -23.10, -43.20 },
		{ TEXT("Campos Basin, Brazil"), -22.40, -40.10 },
		{ TEXT("Santos Basin pre-salt, Brazil"), -25.50, -43.00 },
		{ TEXT("Frohavet, Norway (Gunnerus)"), 63.90, 9.30 },
		{ TEXT("Monterey Bay (Doc Ricketts)"), 36.80, -121.95 },
		{ TEXT("North Sea, Ekofisk"), 56.55, 3.21 },
		{ TEXT("Gulf of Mexico, Mississippi Canyon"), 28.20, -88.50 },
		{ TEXT("West of Shetland"), 60.30, -4.20 },
	};

	bool Valid(float V) { return FMath::IsFinite(V); }

	float Number(const TSharedPtr<FJsonObject>& Obj, const TCHAR* Field)
	{
		double V = 0.0;
		return Obj.IsValid() && Obj->TryGetNumberField(Field, V) ? float(V) : NAN;
	}

	float NumberAt(const TSharedPtr<FJsonObject>& Hourly, const TCHAR* Field, int32 Index)
	{
		const TArray<TSharedPtr<FJsonValue>>* Values = nullptr;
		if (!Hourly.IsValid() || !Hourly->TryGetArrayField(Field, Values) || !Values->IsValidIndex(Index))
		{
			return NAN;
		}
		double V = 0.0;
		return (*Values)[Index].IsValid() && (*Values)[Index]->TryGetNumber(V) ? float(V) : NAN;
	}

	/** Linear in between; a missing value on one side takes the other; directions go the short way round. */
	float Mix(float A, float B, float T)
	{
		return !Valid(A) ? B : !Valid(B) ? A : FMath::Lerp(A, B, T);
	}

	float MixDeg(float A, float B, float T)
	{
		return !Valid(A) ? B : !Valid(B) ? A : FMath::Fmod(A + FMath::FindDeltaAngleDegrees(A, B) * T + 360.0f, 360.0f);
	}

	FRealWeatherInfo Lerp(const FRealWeatherInfo& A, const FRealWeatherInfo& B, float T)
	{
		FRealWeatherInfo R = A;
		R.UnixTime = int64(FMath::Lerp(double(A.UnixTime), double(B.UnixTime), double(T)));
		R.WindKn = Mix(A.WindKn, B.WindKn, T);
		R.WindFromDeg = MixDeg(A.WindFromDeg, B.WindFromDeg, T);
		R.GustKn = Mix(A.GustKn, B.GustKn, T);
		R.Cloud = Mix(A.Cloud, B.Cloud, T);
		R.VisibilityM = Mix(A.VisibilityM, B.VisibilityM, T);
		R.PrecipitationMm = Mix(A.PrecipitationMm, B.PrecipitationMm, T);
		R.AirC = Mix(A.AirC, B.AirC, T);
		R.WaveHs = Mix(A.WaveHs, B.WaveHs, T);
		R.WindWaveHs = Mix(A.WindWaveHs, B.WindWaveHs, T);
		R.WindWaveTp = Mix(A.WindWaveTp, B.WindWaveTp, T);
		R.WindWaveFromDeg = MixDeg(A.WindWaveFromDeg, B.WindWaveFromDeg, T);
		R.SwellHs = Mix(A.SwellHs, B.SwellHs, T);
		R.SwellTp = Mix(A.SwellTp, B.SwellTp, T);
		R.SwellFromDeg = MixDeg(A.SwellFromDeg, B.SwellFromDeg, T);
		R.CurrentKn = Mix(A.CurrentKn, B.CurrentKn, T);
		R.CurrentToDeg = MixDeg(A.CurrentToDeg, B.CurrentToDeg, T);
		R.WaterC = Mix(A.WaterC, B.WaterC, T);
		return R;
	}

	TSharedPtr<FJsonObject> Parse(const FString& Body)
	{
		TSharedPtr<FJsonObject> Root;
		const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(Body);
		return FJsonSerializer::Deserialize(Reader, Root) ? Root : nullptr;
	}
}

TArrayView<const FRealWeatherSite> GetRealWeatherSites()
{
	return MakeArrayView(Sites);
}

// --- The values as the simulation's sea, current and weather samples ---------------------------------------------------

FSeaState FRealWeatherInfo::ToSeaState(const FSeaState& Base) const
{
	FSeaState S = Base;
	S.WindSpeedKn = Valid(WindKn) ? FMath::Clamp(WindKn, 0.0f, 70.0f) : Base.WindSpeedKn;
	S.WindFromDeg = Valid(WindFromDeg) ? WindFromDeg : Base.WindFromDeg;
	// The wind sea: the service's wind-wave height and period; without them (no marine data) the sea that wind builds.
	float Hs = WindWaveHs, Tp = WindWaveTp;
	if (!Valid(Hs) && Valid(WaveHs) && !Valid(SwellHs))
	{
		Hs = WaveHs;
	}
	if (!Valid(Hs))
	{
		FDynamicWeather::SeaForWind(S.WindSpeedKn, Hs, Tp);
	}
	S.SignificantWaveHeight = FMath::Clamp(Hs, 0.05f, 8.0f);
	S.PeakPeriod = FMath::Clamp(Valid(Tp) && Tp > 0.5f ? Tp : FDynamicWeather::PeriodForHeight(S.SignificantWaveHeight), 3.0f, 16.0f);
	S.PeakEnhancement = 0.0f;
	S.SwellHeight = Valid(SwellHs) ? FMath::Clamp(SwellHs, 0.0f, 5.0f) : 0.0f;
	S.SwellPeriod = Valid(SwellTp) ? FMath::Clamp(SwellTp, 5.0f, 20.0f) : Base.SwellPeriod;
	S.SwellFromDeg = Valid(SwellFromDeg) ? SwellFromDeg : Base.SwellFromDeg;
	// Gusts: a 3 s gust is about the mean wind times (1 + 2.5 x turbulence intensity).
	S.Gustiness = Valid(GustKn) && Valid(WindKn) && WindKn > 1.0f ? FMath::Clamp((GustKn / WindKn - 1.0f) / 2.5f, 0.05f, 0.3f) : 0.12f;
	return S;
}

FOceanCurrent FRealWeatherInfo::ToCurrent() const
{
	// The forecast's surface current already holds the tide and the wind's drift: no separate tide on top.
	FOceanCurrent C;
	C.TidalSpeedKn = 0.0f;
	C.SurfaceDriftKn = Valid(CurrentKn) ? FMath::Clamp(CurrentKn, 0.0f, 3.0f) : 0.0f;
	C.SurfaceDriftDirectionDeg = Valid(CurrentToDeg) ? CurrentToDeg : 0.0f;
	return C;
}

FWeatherSample FRealWeatherInfo::ToSample() const
{
	const FSeaState Sea = ToSeaState(FSeaState());
	FWeatherSample S;
	S.WindKn = Sea.WindSpeedKn;
	S.WindFromDeg = Sea.WindFromDeg;
	S.Hs = Sea.SignificantWaveHeight;
	S.Tp = Sea.PeakPeriod;
	S.Cloud = Valid(Cloud) ? Cloud : 0.2f;
	S.SwellHs = Sea.SwellHeight;
	S.SwellTp = Sea.SwellPeriod;
	S.SwellFromDeg = Sea.SwellFromDeg;
	S.HsTotal = Valid(WaveHs) ? WaveHs : FMath::Sqrt(S.Hs * S.Hs + S.SwellHs * S.SwellHs);
	S.Gustiness = Sea.Gustiness;
	S.DriftKn = Valid(CurrentKn) ? CurrentKn : 0.0f;
	S.DriftToDeg = Valid(CurrentToDeg) ? CurrentToDeg : 0.0f;
	return S;
}

FString FRealWeatherInfo::Describe() const
{
	// (Format strings are checked at compile time: one small function per format.)
	auto N0 = [](float V) { return Valid(V) ? FString::Printf(TEXT("%.0f"), V) : FString(TEXT("-")); };
	auto N1 = [](float V) { return Valid(V) ? FString::Printf(TEXT("%.1f"), V) : FString(TEXT("-")); };
	auto Deg = [](float V) { return Valid(V) ? FString::Printf(TEXT("%03.0f"), V) : FString(TEXT("-")); };
	const FDateTime When = FDateTime::FromUnixTimestamp(UnixTime);
	return FString::Printf(TEXT("%s, %02d:%02d UTC: wind %s kn from %s (gusts %s), waves %s m, swell %s m %s s from %s, current %s kn to %s, water %s C, air %s C, cloud %s %%, visibility %s km"),
		*Place, When.GetHour(), When.GetMinute(), *N0(WindKn), *Deg(WindFromDeg), *N0(GustKn),
		*N1(WaveHs), *N1(SwellHs), *N0(SwellTp), *Deg(SwellFromDeg),
		*N1(CurrentKn), *Deg(CurrentToDeg), *N1(WaterC), *N0(AirC),
		*N0(Valid(Cloud) ? Cloud * 100.0f : NAN), *N0(Valid(VisibilityM) ? VisibilityM / 1000.0f : NAN));
}

// --- Fetching ---------------------------------------------------------------------------------------------------------

void URealWeatherService::Fetch(const FString& InPlace, double InLatitude, double InLongitude, FOnFetched Done)
{
	if (Pending > 0)
	{
		Done.ExecuteIfBound(false, TEXT("still waiting for the last answer"));
		return;
	}
	Place = InPlace;
	Latitude = InLatitude;
	Longitude = InLongitude;
	OnDone = Done;
	Pending = 2;
	bFailed = false;
	Problem.Reset();
	NewWeather.Reset();
	NewMarine.Reset();
	const FString Point = FString::Printf(TEXT("latitude=%.3f&longitude=%.3f"), Latitude, Longitude);
	const FString WeatherVars = TEXT("wind_speed_10m,wind_direction_10m,wind_gusts_10m,cloud_cover,precipitation,visibility,temperature_2m");
	const FString MarineVars = TEXT("wave_height,wind_wave_height,wind_wave_period,wind_wave_direction,swell_wave_height,swell_wave_period,swell_wave_direction,ocean_current_velocity,ocean_current_direction,sea_surface_temperature");
	const FString Common = TEXT("&timezone=UTC&timeformat=unixtime&forecast_days=2");
	auto Request = [this](const FString& Url, TFunction<void(bool, const FString&)> Then)
	{
		const TSharedRef<IHttpRequest, ESPMode::ThreadSafe> R = FHttpModule::Get().CreateRequest();
		R->SetURL(Url);
		R->SetVerb(TEXT("GET"));
		R->SetTimeout(15.0f);
		TWeakObjectPtr<URealWeatherService> Self(this);
		R->OnProcessRequestComplete().BindLambda([Self, Then](FHttpRequestPtr, FHttpResponsePtr Response, bool bConnected)
		{
			if (!Self.IsValid())
			{
				return;
			}
			const bool bOk = bConnected && Response.IsValid() && Response->GetResponseCode() == 200;
			Then(bOk, Response.IsValid() ? Response->GetContentAsString() : FString());
		});
		R->ProcessRequest();
	};
	Request(FString::Printf(TEXT("https://api.open-meteo.com/v1/forecast?%s&current=%s&hourly=%s&wind_speed_unit=kn%s"), *Point, *WeatherVars, *WeatherVars, *Common),
		[this](bool bOk, const FString& Body) { OnWeather(bOk, Body); });
	Request(FString::Printf(TEXT("https://marine-api.open-meteo.com/v1/marine?%s&current=%s&hourly=%s%s"), *Point, *MarineVars, *MarineVars, *Common),
		[this](bool bOk, const FString& Body) { OnMarine(bOk, Body); });
}

void URealWeatherService::OnWeather(bool bOk, const FString& Body)
{
	const TSharedPtr<FJsonObject> Root = bOk ? Parse(Body) : nullptr;
	if (!Root.IsValid())
	{
		bFailed = true;
		Problem = TEXT("no answer from the weather service (offline?)");
	}
	else
	{
		const TSharedPtr<FJsonObject> Current = Root->GetObjectField(TEXT("current"));
		NewNowWeather = FRealWeatherInfo();
		NewNowWeather.UnixTime = int64(Number(Current, TEXT("time")));
		NewNowWeather.WindKn = Number(Current, TEXT("wind_speed_10m"));
		NewNowWeather.WindFromDeg = Number(Current, TEXT("wind_direction_10m"));
		NewNowWeather.GustKn = Number(Current, TEXT("wind_gusts_10m"));
		NewNowWeather.Cloud = Number(Current, TEXT("cloud_cover")) / 100.0f;
		NewNowWeather.PrecipitationMm = Number(Current, TEXT("precipitation"));
		NewNowWeather.VisibilityM = Number(Current, TEXT("visibility"));
		NewNowWeather.AirC = Number(Current, TEXT("temperature_2m"));
		const TSharedPtr<FJsonObject> Hourly = Root->GetObjectField(TEXT("hourly"));
		const TArray<TSharedPtr<FJsonValue>>* Times = nullptr;
		if (Hourly.IsValid() && Hourly->TryGetArrayField(TEXT("time"), Times))
		{
			for (int32 i = 0; i < Times->Num(); ++i)
			{
				FRealWeatherInfo H;
				H.UnixTime = int64((*Times)[i]->AsNumber());
				H.WindKn = NumberAt(Hourly, TEXT("wind_speed_10m"), i);
				H.WindFromDeg = NumberAt(Hourly, TEXT("wind_direction_10m"), i);
				H.GustKn = NumberAt(Hourly, TEXT("wind_gusts_10m"), i);
				H.Cloud = NumberAt(Hourly, TEXT("cloud_cover"), i) / 100.0f;
				H.PrecipitationMm = NumberAt(Hourly, TEXT("precipitation"), i);
				H.VisibilityM = NumberAt(Hourly, TEXT("visibility"), i);
				H.AirC = NumberAt(Hourly, TEXT("temperature_2m"), i);
				NewWeather.Add(H);
			}
		}
	}
	Finish();
}

void URealWeatherService::OnMarine(bool bOk, const FString& Body)
{
	const TSharedPtr<FJsonObject> Root = bOk ? Parse(Body) : nullptr;
	if (!Root.IsValid())
	{
		bFailed = true;
		Problem = Problem.IsEmpty() ? FString(TEXT("no answer from the marine service (offline?)")) : Problem;
	}
	else
	{
		auto Marine = [](const TSharedPtr<FJsonObject>& Obj, int32 Index, FRealWeatherInfo& M)
		{
			auto Get = [&](const TCHAR* Field) { return Index < 0 ? Number(Obj, Field) : NumberAt(Obj, Field, Index); };
			M.WaveHs = Get(TEXT("wave_height"));
			M.WindWaveHs = Get(TEXT("wind_wave_height"));
			M.WindWaveTp = Get(TEXT("wind_wave_period"));
			M.WindWaveFromDeg = Get(TEXT("wind_wave_direction"));
			M.SwellHs = Get(TEXT("swell_wave_height"));
			M.SwellTp = Get(TEXT("swell_wave_period"));
			M.SwellFromDeg = Get(TEXT("swell_wave_direction"));
			M.CurrentKn = Get(TEXT("ocean_current_velocity")) / 1.852f;	// km/h -> kn
			M.CurrentToDeg = Get(TEXT("ocean_current_direction"));
			M.WaterC = Get(TEXT("sea_surface_temperature"));
		};
		NewNowMarine = FRealWeatherInfo();
		Marine(Root->GetObjectField(TEXT("current")), -1, NewNowMarine);
		const TSharedPtr<FJsonObject> Hourly = Root->GetObjectField(TEXT("hourly"));
		const TArray<TSharedPtr<FJsonValue>>* Times = nullptr;
		if (Hourly.IsValid() && Hourly->TryGetArrayField(TEXT("time"), Times))
		{
			for (int32 i = 0; i < Times->Num(); ++i)
			{
				FRealWeatherInfo H;
				H.UnixTime = int64((*Times)[i]->AsNumber());
				Marine(Hourly, i, H);
				NewMarine.Add(H);
			}
		}
		if (!Valid(NewNowMarine.WaveHs) && !Valid(NewNowMarine.SwellHs))
		{
			Problem = TEXT("no marine data at this point (on land or too close to the coast?): waves from the wind");
		}
	}
	Finish();
}

void URealWeatherService::Finish()
{
	if (--Pending > 0)
	{
		return;
	}
	if (bFailed && NewWeather.Num() == 0)
	{
		OnDone.ExecuteIfBound(false, Problem + TEXT(": the sea stays as it was"));
		return;
	}
	// Merge: the weather's hours, with the marine values of the same hour.
	Hours.Reset();
	for (const FRealWeatherInfo& W : NewWeather)
	{
		FRealWeatherInfo H = W;
		if (const FRealWeatherInfo* M = NewMarine.FindByPredicate([&W](const FRealWeatherInfo& X) { return X.UnixTime == W.UnixTime; }))
		{
			H.WaveHs = M->WaveHs; H.WindWaveHs = M->WindWaveHs; H.WindWaveTp = M->WindWaveTp; H.WindWaveFromDeg = M->WindWaveFromDeg;
			H.SwellHs = M->SwellHs; H.SwellTp = M->SwellTp; H.SwellFromDeg = M->SwellFromDeg;
			H.CurrentKn = M->CurrentKn; H.CurrentToDeg = M->CurrentToDeg; H.WaterC = M->WaterC;
		}
		H.bActive = true;
		H.Place = Place;
		H.Latitude = float(Latitude);
		H.Longitude = float(Longitude);
		Hours.Add(H);
	}
	Now = NewNowWeather;
	const FRealWeatherInfo& M = NewNowMarine;
	Now.WaveHs = M.WaveHs; Now.WindWaveHs = M.WindWaveHs; Now.WindWaveTp = M.WindWaveTp; Now.WindWaveFromDeg = M.WindWaveFromDeg;
	Now.SwellHs = M.SwellHs; Now.SwellTp = M.SwellTp; Now.SwellFromDeg = M.SwellFromDeg;
	Now.CurrentKn = M.CurrentKn; Now.CurrentToDeg = M.CurrentToDeg; Now.WaterC = M.WaterC;
	Now.bActive = true;
	Now.Place = Place;
	Now.Latitude = float(Latitude);
	Now.Longitude = float(Longitude);
	OnDone.ExecuteIfBound(true, Problem.IsEmpty() ? Now.Describe() : Problem);
}

FRealWeatherInfo URealWeatherService::At(const FDateTime& UtcTime) const
{
	const int64 T = UtcTime.ToUnixTimestamp();
	// Right after a fetch the services' "now" is the best value; later, the hourly forecast around the moment.
	if (Hours.Num() < 2 || FMath::Abs(T - Now.UnixTime) < 15 * 60)
	{
		FRealWeatherInfo R = Now;
		R.UnixTime = T;
		return R;
	}
	for (int32 i = 0; i + 1 < Hours.Num(); ++i)
	{
		if (T >= Hours[i].UnixTime && T <= Hours[i + 1].UnixTime)
		{
			const float A = float(double(T - Hours[i].UnixTime) / double(FMath::Max<int64>(Hours[i + 1].UnixTime - Hours[i].UnixTime, 1)));
			return Lerp(Hours[i], Hours[i + 1], A);
		}
	}
	return T < Hours[0].UnixTime ? Hours[0] : Hours.Last();
}
