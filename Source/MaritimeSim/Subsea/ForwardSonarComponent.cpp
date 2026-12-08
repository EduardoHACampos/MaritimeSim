// MaritimeSim - forward-looking multibeam imaging sonar of an ROV.

#include "Subsea/ForwardSonarComponent.h"
#include "Environment/Seabed.h"
#include "Environment/OceanSubsystem.h"
#include "Engine/Texture2D.h"
#include "Engine/World.h"
#include "TextureResource.h"

namespace
{
	constexpr int32 VerticalSlices = 7;				// rays across the fan's vertical opening, per beam
	constexpr double SoundSpeed = 1500.0;			// m/s in sea water
	const float Ranges[] = { 10.0f, 20.0f, 40.0f, 80.0f, 120.0f };
}

UForwardSonarComponent::UForwardSonarComponent()
{
	PrimaryComponentTick.bCanEverTick = true;
	Noise.Initialize(9173);
}

void UForwardSonarComponent::KeepAlive()
{
	if (const UWorld* World = GetWorld())
	{
		LastKeepAlive = World->GetRealTimeSeconds();
	}
}

void UForwardSonarComponent::StepRange(int32 Direction)
{
	int32 Index = 0;
	for (int32 i = 0; i < UE_ARRAY_COUNT(Ranges); ++i)
	{
		if (FMath::Abs(Ranges[i] - RangeM) < FMath::Abs(Ranges[Index] - RangeM))
		{
			Index = i;
		}
	}
	RangeM = Ranges[FMath::Clamp(Index + Direction, 0, int32(UE_ARRAY_COUNT(Ranges)) - 1)];
	Glow.Reset();	// the old picture is at another scale
}

void UForwardSonarComponent::TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction)
{
	Super::TickComponent(DeltaTime, TickType, ThisTickFunction);
	const UWorld* World = GetWorld();
	if (!World || World->GetRealTimeSeconds() - LastKeepAlive > 0.5)
	{
		return;	// nobody is looking at the display
	}
	// A ping can't be sent before the last one's farthest echo is back: 2 x range / speed of sound.
	const float Interval = FMath::Max(1.0f / PingRateHz, float(2.0 * RangeM / SoundSpeed) + 0.02f);
	PingTimer += DeltaTime;
	if (PingTimer >= Interval)
	{
		PingTimer = 0.0f;
		Ping();
		RenderImage();
	}
}

void UForwardSonarComponent::Ping()
{
	const UWorld* World = GetWorld();
	Echo.Init(0.0f, NumBeams * RangeBins);
	if (Glow.Num() != Echo.Num())
	{
		Glow.Init(0.0f, Echo.Num());
	}

	FCollisionQueryParams Params(SCENE_QUERY_STAT(ForwardSonar), false, GetOwner());
	const FVector Origin = GetComponentLocation();
	// Sound needs water: a transducer in air (ROV on deck, or broached at the surface) hears nothing back. The
	// picture just fades out instead of showing the deck.
	const UOceanSubsystem* Ocean = World ? World->GetSubsystem<UOceanSubsystem>() : nullptr;
	bInAir = Ocean && Origin.Z > Ocean->GetWaterHeight(Origin);
	if (bInAir)
	{
		RangeAheadM = -1.0f;
		return;
	}
	const FQuat Rotation = GetComponentQuat();
	const double RangeCm = RangeM * 100.0;
	float Ahead = -1.0f;

	for (int32 B = 0; B < NumBeams; ++B)
	{
		const float Azimuth = ((B + 0.5f) / NumBeams - 0.5f) * FieldOfViewDeg;
		for (int32 S = 0; S < VerticalSlices; ++S)
		{
			const float Elevation = ((S + 0.5f) / VerticalSlices - 0.5f) * VerticalApertureDeg;
			const FVector Direction = Rotation.RotateVector(FRotator(Elevation, Azimuth, 0.0f).Vector());
			FHitResult Hit;
			if (!World->LineTraceSingleByChannel(Hit, Origin, Origin + Direction * RangeCm, ECC_Visibility, Params))
			{
				continue;	// open water: nothing comes back
			}
			// Echo strength: surfaces square to the beam return the most; sand scatters sound in all directions
			// (weak, even return), steel and concrete reflect it (strong).
			const float Facing = FMath::Abs(FVector::DotProduct(Direction, Hit.ImpactNormal));
			const bool bSeabed = Hit.GetActor() && Hit.GetActor()->IsA<ASeabed>();
			const float Strength = (bSeabed ? 0.22f : 1.0f) * (0.25f + 0.75f * Facing);
			const float Bin = Hit.Distance / RangeCm * RangeBins;
			const int32 Bin0 = FMath::Clamp(FMath::FloorToInt(Bin), 0, RangeBins - 1);
			Echo[B * RangeBins + Bin0] += Strength;
			if (Bin0 + 1 < RangeBins)
			{
				Echo[B * RangeBins + Bin0 + 1] += Strength * 0.5f;	// the pulse has a length: the echo smears a little in range
			}
			if (FMath::Abs(Azimuth) < 10.0f && FMath::Abs(Elevation) < VerticalApertureDeg * 0.3f && (Ahead < 0.0f || Hit.Distance / 100.0f < Ahead))
			{
				Ahead = Hit.Distance / 100.0f;
			}
		}
	}
	RangeAheadM = Ahead;

	// Persistence: a display holds each echo for a few pings, which also steadies the speckle.
	for (int32 i = 0; i < Echo.Num(); ++i)
	{
		Glow[i] = FMath::Max(Echo[i], Glow[i] * 0.55f);
	}
}

void UForwardSonarComponent::RenderImage()
{
	if (!Image)
	{
		Image = UTexture2D::CreateTransient(ImageWidth, ImageHeight, PF_B8G8R8A8);
		Image->SRGB = true;
		Image->Filter = TF_Bilinear;
		Image->AddressX = TA_Clamp;
		Image->AddressY = TA_Clamp;
	}
	Pixels.SetNumUninitialized(ImageWidth * ImageHeight);
	const float HalfFov = FieldOfViewDeg * 0.5f;
	const float RangePixels = GetRangePixels();

	for (int32 Y = 0; Y < ImageHeight; ++Y)
	{
		for (int32 X = 0; X < ImageWidth; ++X)
		{
			// Polar picture: this pixel's range (0..1 of the full range) and bearing from dead ahead.
			const float Dx = X + 0.5f - ApexX;
			const float Dy = ApexY - (Y + 0.5f);
			const float Range = FMath::Sqrt(Dx * Dx + Dy * Dy) / RangePixels;
			const float Bearing = FMath::RadiansToDegrees(FMath::Atan2(Dx, Dy));
			FColor& Pixel = Pixels[Y * ImageWidth + X];
			if (Range > 1.0f || Dy <= 0.0f || FMath::Abs(Bearing) > HalfFov)
			{
				Pixel = FColor(0, 0, 0, 0);	// outside the fan: see-through
				continue;
			}
			const int32 Beam = FMath::Clamp(FMath::FloorToInt((Bearing / FieldOfViewDeg + 0.5f) * NumBeams), 0, NumBeams - 1);
			const int32 Bin = FMath::Clamp(FMath::FloorToInt(Range * RangeBins), 0, RangeBins - 1);
			// Speckle: echoes from a rough surface add up with random phases, so the brightness of each cell jumps
			// around its mean (multiplicative noise), plus a little electronic noise everywhere.
			float V = Glow[Beam * RangeBins + Bin] * (0.55f + 0.9f * Noise.FRand()) + 0.035f * Noise.FRand();
			V *= FMath::SmoothStep(0.0f, 0.04f, Range);	// blanking right at the transducer
			const float T = FMath::Clamp(V, 0.0f, 1.0f);
			// "Copper" palette, the usual one on these displays: black - brown - orange - yellow - white.
			Pixel.R = uint8(255.0f * FMath::Clamp(0.03f + T * 2.2f, 0.0f, 1.0f));
			Pixel.G = uint8(255.0f * FMath::Clamp(0.035f + T * 1.5f - 0.12f, 0.02f, 1.0f));
			Pixel.B = uint8(255.0f * FMath::Clamp(0.05f + (T - 0.75f) * 3.0f, 0.04f, 1.0f));
			Pixel.A = 255;
		}
	}

	FTexture2DMipMap& Mip = Image->GetPlatformData()->Mips[0];
	void* Data = Mip.BulkData.Lock(LOCK_READ_WRITE);
	FMemory::Memcpy(Data, Pixels.GetData(), Pixels.Num() * sizeof(FColor));
	Mip.BulkData.Unlock();
	Image->UpdateResource();
}
