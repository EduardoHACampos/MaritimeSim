// MaritimeSim - forward-looking multibeam imaging sonar of an ROV.

#pragma once

#include "CoreMinimal.h"
#include "Components/SceneComponent.h"
#include "ForwardSonarComponent.generated.h"

class UTexture2D;

/**
 * Forward-looking imaging sonar (FLS), the ROV pilot's eyes when the water is too dark or too murky for cameras:
 * instruments like the Tritech Gemini 720i, Teledyne BlueView M900 or Blueprint Oculus. It sends a fan of sound
 * (here 120 deg wide, 20 deg tall) and listens on many narrow beams; each beam gives "how strong an echo, at
 * what range". The picture is a wedge seen from above: range away from the vehicle, bearing left/right. It does
 * NOT tell height: everything inside the 20 deg vertical opening at the same range lands on the same pixel.
 *
 * How it is simulated: each ping casts rays (one per beam and vertical slice) against the scene's collision; a hit
 * adds an echo at its range, stronger for surfaces facing the sonar and for hard structures than for sand. Nothing
 * comes back from behind a hit, which gives the acoustic SHADOWS that make sonar pictures readable: an object on
 * the seabed shows as a bright return with a dark streak behind it. Speckle noise and a little persistence
 * (afterglow) on top. The image is a small texture a widget draws (SNavPanel).
 *
 * Runs on the machine that shows it, only while the display asks for it (KeepAlive).
 */
UCLASS(ClassGroup = (MaritimeSim), meta = (BlueprintSpawnableComponent))
class MARITIMESIM_API UForwardSonarComponent : public USceneComponent
{
	GENERATED_BODY()

public:
	UForwardSonarComponent();

	virtual void TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction) override;

	/** Call every frame the display is on screen: the sonar pings for the next half second. */
	void KeepAlive();

	/** The picture: apex (the sonar) at the bottom centre, range upward. Null until the first ping. */
	UTexture2D* GetImage() const { return Image; }

	/** Next range setting (10, 20, 40, 80, 120 m), up or down. */
	void StepRange(int32 Direction);

	/** Range to the nearest echo within +-10 deg of dead ahead (m), or -1: an obstacle-avoidance readout. */
	float GetRangeAheadM() const { return RangeAheadM; }

	/** The transducer is out of the water (on deck, or at the surface): no echoes. */
	bool IsInAir() const { return bInAir; }

	/** The readout after "range N m": echo ahead / clear ahead / out of the water. */
	FString GetAheadText() const
	{
		return bInAir ? FString(TEXT("out of the water: no echoes")) : RangeAheadM >= 0.0f ? FString::Printf(TEXT("echo ahead %.1f m"), RangeAheadM) : FString(TEXT("clear ahead"));
	}

	/** Maximum range shown (m). Short = more detail and faster pings; long = navigation. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Sonar", meta = (ClampMin = "5.0", ClampMax = "200.0", Units = "m"))
	float RangeM = 20.0f;

	/** Horizontal field of view (deg). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Sonar", meta = (ClampMin = "30.0", ClampMax = "170.0"))
	float FieldOfViewDeg = 120.0f;

	/** Vertical opening of the fan (deg). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Sonar", meta = (ClampMin = "1.0", ClampMax = "40.0"))
	float VerticalApertureDeg = 20.0f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Sonar", meta = (ClampMin = "16", ClampMax = "256"))
	int32 NumBeams = 128;

	/** Pings per second at short range (the two-way travel time of sound limits it at long range). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Sonar", meta = (ClampMin = "1.0", ClampMax = "30.0"))
	float PingRateHz = 8.0f;

	// Picture layout (pixels): a fan is wider than tall, so the texture is too. The sonar sits at the apex, bottom
	// centre; full range is GetRangePixels() up from it.
	static constexpr int32 ImageWidth = 256;
	static constexpr int32 ImageHeight = 160;
	static constexpr int32 RangeBins = 192;
	static constexpr float ApexX = ImageWidth * 0.5f;
	static constexpr float ApexY = ImageHeight - 5.0f;
	/** Pixels from the apex to full range: as much as fits both the height and, at the fan's edges, the width. */
	float GetRangePixels() const
	{
		return FMath::Min(ApexY - 4.0f, (ImageWidth * 0.5f - 2.0f) / FMath::Max(FMath::Sin(FMath::DegreesToRadians(FMath::Min(FieldOfViewDeg * 0.5f, 90.0f))), 0.1f));
	}

private:
	void Ping();
	void RenderImage();

	UPROPERTY(Transient)
	TObjectPtr<UTexture2D> Image;

	TArray<float> Echo;			// NumBeams x RangeBins, this ping
	TArray<float> Glow;			// the same, with persistence (what is drawn)
	TArray<FColor> Pixels;
	double LastKeepAlive = -100.0;
	float PingTimer = 0.0f;
	float RangeAheadM = -1.0f;
	bool bInAir = false;
	FRandomStream Noise;
};
