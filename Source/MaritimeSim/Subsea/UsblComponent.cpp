// MaritimeSim - USBL acoustic positioning of an ROV from its support vessel.

#include "Subsea/UsblComponent.h"
#include "Subsea/RovPawn.h"
#include "Vessels/VesselPawn.h"
#include "Environment/OceanSubsystem.h"
#include "Engine/World.h"
#include "EngineUtils.h"

namespace
{
	constexpr double SoundSpeed = 1500.0;	// m/s in sea water
}

UUsblComponent::UUsblComponent()
{
	PrimaryComponentTick.bCanEverTick = true;
	PrimaryComponentTick.TickInterval = 0.05f;
	Random.Initialize(FMath::Rand());
}

void UUsblComponent::FindVessel()
{
	const ARovPawn* Rov = Cast<ARovPawn>(GetOwner());
	if (Rov && Rov->GetHomeVessel())
	{
		Vessel = Rov->GetHomeVessel();
		return;
	}
	// A free-flying ROV (launched from a vessel that isn't simulated): tracked by the nearest ship.
	double Best = TNumericLimits<double>::Max();
	for (TActorIterator<AVesselPawn> It(GetWorld()); It; ++It)
	{
		const double D = FVector::DistSquared(It->GetActorLocation(), GetOwner()->GetActorLocation());
		if (D < Best)
		{
			Best = D;
			Vessel = *It;
		}
	}
}

FVector UUsblComponent::TransceiverLocation() const
{
	// On a pole through the hull amidships, 1 m below the keel: clear of the hull's noise and bubbles.
	const AActor* Ship = Vessel.Get();
	const UOceanSubsystem* Ocean = GetWorld()->GetSubsystem<UOceanSubsystem>();
	FVector P = Ship->GetActorLocation();
	P.Z = FMath::Min(P.Z, (Ocean ? Ocean->GetSeaLevel() : 0.0)) - 500.0;
	return P;
}

float UUsblComponent::GetFixAge() const
{
	return HasFix() && GetWorld() ? float(GetWorld()->GetTimeSeconds() - Fixes.Last().Time) : 1.0e6f;
}

float UUsblComponent::GetExpectedErrorM() const
{
	return HasFix() ? Fixes.Last().SlantRangeM * AngularErrorFraction * 1.41f + RangeErrorM : 0.0f;
}

void UUsblComponent::TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction)
{
	Super::TickComponent(DeltaTime, TickType, ThisTickFunction);
	const ARovPawn* Rov = Cast<ARovPawn>(GetOwner());
	if (!Rov)
	{
		return;
	}
	if (!Vessel.IsValid())
	{
		FindVessel();
		if (!Vessel.IsValid())
		{
			Status = TEXT("no vessel in range");
			return;
		}
	}
	const FVector Head = TransceiverLocation();
	const FVector Offset = Rov->GetActorLocation() - Head;	// cm
	const double Slant = Offset.Size() / 100.0;

	// One ping at a time: the next goes out when the reply is back (2 x range / c), at best once per MinInterval.
	Timer += DeltaTime;
	if (Timer < FMath::Max(double(MinInterval), 2.0 * Slant / SoundSpeed + 0.1))
	{
		return;
	}
	Timer = 0.0f;

	// No fix above the transceiver's horizon: on deck, or at the surface beside the ship.
	if (Rov->IsDocked() || Offset.Z > -100.0)
	{
		Status = Rov->IsDocked() ? TEXT("transponder on deck") : TEXT("transponder above the ship's transceiver");
		return;
	}
	Status.Reset();

	// The measurement is range + two angles, each with its own error; the reported position is rebuilt from them.
	const bool bOutlier = Random.FRand() < OutlierChance;
	const double AngleSigma = AngularErrorFraction * (bOutlier ? 12.0 : 1.0);	// rad (small angles: fraction of range)
	const FVector Dir = Offset.GetSafeNormal();
	FVector Side1, Side2;
	Dir.FindBestAxisVectors(Side1, Side2);
	auto Gauss = [this]()
	{
		// Box-Muller: two uniform random numbers -> one from the normal distribution.
		return FMath::Sqrt(-2.0 * FMath::Loge(FMath::Max(double(Random.FRand()), 1e-9))) * FMath::Cos(UE_DOUBLE_TWO_PI * Random.FRand());
	};
	const FVector MeasuredDir = (Dir + Side1 * (Gauss() * AngleSigma) + Side2 * (Gauss() * AngleSigma)).GetSafeNormal();
	const double MeasuredRange = Slant + Gauss() * RangeErrorM * (bOutlier ? 20.0 : 1.0);

	FUsblFix Fix;
	Fix.Time = GetWorld()->GetTimeSeconds();
	Fix.Position = Head + MeasuredDir * MeasuredRange * 100.0;
	Fix.SlantRangeM = MeasuredRange;
	Fix.BearingDeg = FMath::Fmod(FMath::RadiansToDegrees(FMath::Atan2(MeasuredDir.Y, MeasuredDir.X)) + 360.0, 360.0);
	const UOceanSubsystem* Ocean = GetWorld()->GetSubsystem<UOceanSubsystem>();
	Fix.DepthM = ((Ocean ? Ocean->GetSeaLevel() : 0.0) - Fix.Position.Z) / 100.0;
	Fix.bOutlier = bOutlier;
	Fixes.Add(Fix);
	if (Fixes.Num() > MaxFixes)
	{
		Fixes.RemoveAt(0, Fixes.Num() - MaxFixes, EAllowShrinking::No);
	}
}
