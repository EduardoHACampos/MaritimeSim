// MaritimeSim - visible ocean surface.

#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "Environment/OceanTypes.h"
#include "Environment/DynamicWeather.h"
#include "Environment/RealWeather.h"
#include "OceanSurface.generated.h"

/** What the menu's custom-weather editor can change (AOceanSurface::AdjustCustom). */
enum class ECustomWeather : uint8 { WindKn, WindFrom, WaveHs, WaveTp, SwellHs, SwellFrom, CurrentKn, CurrentTo };

// Forward declarations: the header only stores pointers to these classes, so it only needs to know they
// exist. The full headers are included in the .cpp. This keeps compile times down: files that include
// OceanSurface.h don't also have to parse the procedural mesh and material headers.
class UProceduralMeshComponent;
class UMaterialInterface;
class UMaterialInstanceDynamic;
class UPostProcessComponent;
class UInstancedStaticMeshComponent;
class ULightComponent;
class USkyLightComponent;
class UExponentialHeightFogComponent;

/**
 * Place one in a level to get a visible sea.
 *
 * Responsibilities, kept small on purpose:
 *  1. configure the sea: sends its wave settings and its height (sea level) to UOceanSubsystem;
 *  2. draw it: a grid mesh whose vertices follow the subsystem every frame.
 * It does not compute waves itself and nothing in the physics depends on it existing.
 *
 * The grid is moved on the CPU with a UProceduralMeshComponent, which is simple to read and debug.
 * A large production ocean would move the vertices in a material on the GPU instead (World Position Offset)
 * with the same formula, and use a mesh that follows the camera with less detail far away.
 *
 * Limitation: the actor's rotation and scale are ignored (the sea is always flat and level).
 */
UCLASS()
class MARITIMESIM_API AOceanSurface : public AActor
{
	GENERATED_BODY()

public:
	/** Constructor: creates the components. Runs for the class default object too, so no world access here. */
	AOceanSurface();

	/** Runs in the editor whenever the actor is placed, moved or edited (editor preview). */
	virtual void OnConstruction(const FTransform& Transform) override;

	/** Runs once when the simulation starts. */
	virtual void BeginPlay() override;

	/** Runs every frame. DeltaSeconds = time since the previous frame. */
	virtual void Tick(float DeltaSeconds) override;

	/**
	 * Sea state and wind. A preset (or Custom) builds the waves from the JONSWAP spectrum for its Hs and Tp;
	 * Manual uses the Waves list below as it is (with the wind of Custom Sea State).
	 */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, ReplicatedUsing = OnRep_Current, Category = "Ocean|Weather")
	ESeaStatePreset SeaStatePreset = ESeaStatePreset::Slight;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, ReplicatedUsing = OnRep_Current, Category = "Ocean|Weather")
	FSeaState CustomSeaState;

	/** Changes the weather while playing (server; clients follow through replication). */
	void SetSeaStatePreset(ESeaStatePreset NewPreset);

	/** Switches to Custom with these settings (server). */
	void SetCustomSeaState(const FSeaState& NewSea);

	FSeaState GetSeaStateSettings() const
	{
		return SeaStatePreset == ESeaStatePreset::Custom || SeaStatePreset == ESeaStatePreset::Manual ? CustomSeaState : FSeaState::ForPreset(SeaStatePreset);
	}

	/** Time the last surface mesh update took on the CPU (ms), for performance checks. */
	float GetLastSurfaceUpdateMs() const { return LastSurfaceUpdateMs; }

	/** Hand-made waves, used when the sea state preset is Manual (sent to the ocean subsystem). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Ocean")
	TArray<FOceanWave> Waves;

	/** Ocean current (tide + wind drift). Pushes the ship, the ROV and its umbilical. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, ReplicatedUsing = OnRep_Current, Category = "Ocean|Current")
	ECurrentPreset CurrentPreset = ECurrentPreset::Calm;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, ReplicatedUsing = OnRep_Current, Category = "Ocean|Current")
	FOceanCurrent CustomCurrent;

	/** Changes the current while playing (server; clients follow through replication). */
	void SetCurrentPreset(ECurrentPreset NewPreset);

	FOceanCurrent GetCurrentSettings() const { return CurrentPreset == ECurrentPreset::Custom ? CustomCurrent : FOceanCurrent::ForPreset(CurrentPreset); }

	// --- Dynamic weather ---------------------------------------------------------------------------------------------
	/**
	 * Weather that changes by itself, fronts passing (FDynamicWeather), starting from the sea state on now. Server;
	 * clients compute the same weather from the replicated seed and start. Choosing a sea state preset turns it off
	 * (scenarios want repeatable weather); turning it off keeps the weather of that moment (as Custom).
	 */
	void SetDynamicWeather(bool bOn);
	bool IsDynamicWeather() const { return bDynamicWeather; }

	/** The weather now (while dynamic). */
	const FWeatherSample& GetWeatherNow() const { return WeatherNow; }

	/** A free session (not a test) starts with the weather changing. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Ocean|Weather")
	bool bDynamicWeatherAtStart = true;

	// --- Real weather -------------------------------------------------------------------------------------------------
	/**
	 * Server: the weather at a real place now (Open-Meteo): wind, gusts, wind sea, swell, surface current, cloud and
	 * visibility, followed along the forecast on the real clock (every 10 min; fetched again every 30 min). The LARS
	 * forecast then looks hours ahead. Choosing a preset, the changing weather or the editor ends it.
	 */
	void StartRealWeather(const FString& Place, double Latitude, double Longitude);
	void StopRealWeather();
	bool IsRealWeather() const { return RealWeather.bActive; }
	const FRealWeatherInfo& GetRealWeather() const { return RealWeather; }
	/** The last fetch's result (or what is being asked), for the menu. */
	FString GetRealWeatherStatus() const;
	/** One line: which weather is on (steady preset, changing, real place, custom). */
	FString GetWeatherModeText() const;

	/** Server: the menu's editor: one setting up or down from the weather as it is now; from then on a steady custom sea. */
	void AdjustCustom(ECustomWeather Field, float Delta);
	/** The current a few metres down, as it flows now (kn, toward deg). */
	void GetLiveCurrent(float& OutKn, float& OutToDeg) const;

	/**
	 * The light the water scatters around a small matte thing under water (the marine snow material's AmbientLight),
	 * at the camera's depth: bubbles and stirred-up silt (UWaterParticlesComponent) use the same, so they match the flakes.
	 */
	FLinearColor GetWaterAmbient() const { return WaterAmbient; }

	virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const override;

	/** Width of the square patch of sea that is drawn. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Ocean|Mesh", meta = (ClampMin = "10.0", Units = "m"))
	float SizeMeters = 400.0f;

	/**
	 * Grid cells per side. More = smoother waves, more CPU work each frame (the cost grows with the square:
	 * 160 cells = ~26k vertices). Cells must stay well shorter than the shortest wave or it gets skipped.
	 */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Ocean|Mesh", meta = (ClampMin = "8", ClampMax = "512"))
	int32 Resolution = 160;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Ocean|Mesh")
	TObjectPtr<UMaterialInterface> WaterMaterial;	// TObjectPtr = engine-tracked pointer to a UObject

	/**
	 * While playing, keep the patch centered under the camera so the sea looks endless.
	 * Nothing has to be generated or stored: the waves are a formula of (x, y, time), so the grid can be
	 * evaluated anywhere. Only the drawn patch moves; the physics never depended on it.
	 */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Ocean|Mesh")
	bool bFollowCamera = true;

	/**
	 * Post-process material applied while the camera is under water (M_Underwater). It runs before tone mapping,
	 * on real luminance, and adds what the engine's lights cannot: absorption per colour along the light's path,
	 * the water's own glow, and the lamps' light scattered by the water (beams).
	 */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Ocean|Underwater")
	TObjectPtr<UMaterialInterface> UnderwaterMaterial;

	/**
	 * Marine snow flakes (M_MarineSnow): translucent, lit by the lamps, the daylight and the water's own glow.
	 * Applied to the flakes at BeginPlay. A property here (not only on the component) so that rebuilding the
	 * material asset can't leave the flakes with the engine's default grey material.
	 */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Ocean|Underwater")
	TObjectPtr<UMaterialInterface> MarineSnowMaterial;

	/**
	 * Underwater look in use. Presets are visual approximations; pick Custom to edit every number. Replicated: a
	 * scenario can set it on the server (the deep dive uses the dark, lamps-only look) and everybody sees the same.
	 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, ReplicatedUsing = OnRep_Preset, Category = "Ocean|Underwater")
	EUnderwaterPreset Preset = EUnderwaterPreset::ClearShallow;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Ocean|Underwater", meta = (EditCondition = "Preset == EUnderwaterPreset::Custom"))
	FUnderwaterLook CustomLook;

	/** Horizontal visibility of the look in use, ~4.8 / c in green (read only). */
	UPROPERTY(VisibleAnywhere, Category = "Ocean|Underwater", meta = (Units = "m"))
	float VisibilityMeters = 0.0f;

	/** Copies the selected preset into Custom Look and switches to Custom, to fine-tune starting from a preset. */
	UFUNCTION(CallInEditor, Category = "Ocean|Underwater")
	void CopyPresetToCustom();

	/** The look in use (the preset's values, or Custom Look). */
	FUnderwaterLook GetLook() const
	{
		return bLocalArcade ? FUnderwaterLook::ForPreset(EUnderwaterPreset::Arcade)
			: Preset == EUnderwaterPreset::Custom ? CustomLook : FUnderwaterLook::ForPreset(Preset);
	}

	/** Switches the look while playing (rebuilds the marine snow for the new density). */
	void SetPreset(EUnderwaterPreset NewPreset);

	/**
	 * Multiplier on the lamp beams in the water. 1 = physical single scattering with the look's turbidity,
	 * which in clear water is faint; 2.5 (default) reads more like ROV video, where camera gain makes the
	 * lamps' veil easy to see. An artistic choice, not a measurement.
	 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Ocean|Underwater", meta = (ClampMin = "0.0"))
	float BeamScale = 2.5f;

	/**
	 * Sun shafts (god rays) in the water near the surface: sunlight carrying the surface's caustic pattern,
	 * scattered toward the camera. 1 = physical single scattering with the look's turbidity; artists usually
	 * push it a little (games exaggerate them: real water needs a calm surface and particles to show them).
	 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Ocean|Underwater", meta = (ClampMin = "0.0"))
	float SunShaftScale = 1.0f;

	/**
	 * Camera gain with the lamps on (EV, auto exposure only): a real ROV camera raises its gain when the pilot
	 * switches the lamps on in dark water, so what they light is visible. Lowers the look's Auto Min EV100 by this
	 * much while a lit lamp is at the camera. In daylight it changes nothing (the metering isn't at its limit).
	 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Ocean|Underwater", meta = (ClampMin = "0.0", ClampMax = "4.0"))
	float LampCameraGainEV = 1.5f;

	/** How far along the view the beams are traced (m); beyond this the light has been absorbed anyway. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Ocean|Underwater", meta = (ClampMin = "1.0", Units = "m"))
	float BeamMaxRange = 30.0f;

	/**
	 * Marine snow: flakes of organic debris drifting everywhere in the sea. Lit by daylight or the ROV's lamps,
	 * invisible in the dark: the most recognisable look of ROV video. Density comes from the look.
	 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Ocean|Underwater")
	bool bMarineSnow = true;

	/** Tests: when set, the underwater exposure is locked at this EV100 whatever the look says. */
	TOptional<float> ForcedExposureEV100;

#if WITH_EDITOR
	virtual void PostEditChangeProperty(FPropertyChangedEvent& Event) override;
#endif

private:
	void PushWavesToSubsystem();
	void BuildMesh();
	void UpdateSurface(double Time);
	void FollowCamera();
	void UpdateUnderwater();
	void UpdateWaterLights(const FVector& Camera, const FRotator& CameraRotation);
	void UpdateDaylight(bool bUnder, double DaylightDepthM, const FUnderwaterLook& Look);
	void ApplyExposure(const FUnderwaterLook& Look);
	void BuildMarineSnow(float PerCubicMeter);
	void UpdateMarineSnow(const FVector& Camera, bool bUnder, float DeltaSeconds);
	void UpdateShipShadow(const FVector& Camera);
	void UpdateWeather(double Time);

	UFUNCTION()
	void OnRep_Current();

	UFUNCTION()
	void OnRep_Weather();

	// Dynamic weather: switched by the server; every machine computes it from the seed and the start (no other traffic).
	UPROPERTY(ReplicatedUsing = OnRep_Weather)
	bool bDynamicWeather = false;

	UPROPERTY(Replicated)
	int32 WeatherSeed = 1;

	UPROPERTY(Replicated)
	double WeatherStartTime = 0.0;	// ocean time

	UPROPERTY(Replicated)
	FSeaState WeatherBase;			// the sea state it started from (swell, spreading, base wind)

	UPROPERTY(Replicated)
	float WeatherLatitude = 63.4f;	// where the changing weather is: the side the wind's drift turns to (Trondheim by default)

	UPROPERTY(Replicated)
	FRealWeatherInfo RealWeather;

	UPROPERTY(Transient)
	TObjectPtr<URealWeatherService> RealService;	// server

	FString RealStatus;
	double NextRealApply = 0.0;		// real clock (s)
	double NextRealFetch = 0.0;
	void ApplyRealNow();
	void UpdateRealWeather();
	bool bWavesPushed = false;

	FDynamicWeather Weather;
	FWeatherSample WeatherNow;
	double LastWaveStep = -1.0;		// index of the last 20 s step the waves were rebuilt for
	double NextOutlook = 0.0;
	float CloudCover = 0.0f;		// 0 clear .. 1 overcast: dims the sun and sky, thickens the haze
	float AppliedCloud = 0.0f;

	UFUNCTION()
	void OnRep_Preset() { SetPreset(Preset); }

	/** Flakes in a 3 x 3 x 3 block of identical 6 m tiles that follows the camera tile by tile (no popping). */
	UPROPERTY(VisibleAnywhere, Category = "Ocean|Underwater")
	TObjectPtr<UInstancedStaticMeshComponent> MarineSnow;

	/** Unbound = applies to the whole world (no volume to be inside of). Weight 0 above water, 1 below. */
	UPROPERTY(VisibleAnywhere, Category = "Ocean|Underwater")
	TObjectPtr<UPostProcessComponent> Underwater;

	/** Runtime copies of materials whose parameters are set every frame. */
	UPROPERTY(Transient)
	TObjectPtr<UMaterialInstanceDynamic> UnderwaterMID;

	UPROPERTY(Transient)
	TObjectPtr<UMaterialInstanceDynamic> WaterMID;		// the surface: nearly clear when seen from below

	UPROPERTY(Transient)
	TObjectPtr<UMaterialInstanceDynamic> SeabedMID;	// its own caustics are off: the sun's light function does them

	UPROPERTY(Transient)
	TObjectPtr<UMaterialInstanceDynamic> CausticsMID;	// light function on the sun (M_UnderwaterCaustics)

	UPROPERTY(Transient)
	TObjectPtr<UMaterialInstanceDynamic> SnowMID;		// marine snow: lit by the water's own diffuse light

	// The level's sun, sky light and height fog, with their settings above water, to dim and restore them.
	TWeakObjectPtr<ULightComponent> Sun;
	TWeakObjectPtr<USkyLightComponent> Sky;
	TWeakObjectPtr<UExponentialHeightFogComponent> Fog;
	float SunBaseIntensity = 100000.0f;	// lux
	float SkyBaseIntensity = 1.0f;
	float FogBaseDensity = 0.0f;
	FLinearColor SunBaseColor = FLinearColor::White;
	FLinearColor SkyBaseColor = FLinearColor::White;
	bool bDaylightDimmed = false;
	float BuiltSnowDensity = -1.0f;
	float SnowTime = 0.0f;
	FLinearColor WaterAmbient = FLinearColor::Black;
	float SiltScattering = 0.0f;	// extra murk from stirred-up silt around the camera (1/m), eased
	float StormScattering = 0.0f;	// extra murk from sediment the waves stir up on the bottom (1/m), slow
	float StormTarget = 0.0f;		// what the sea now would stir up (1/m), and StormLevel easing toward it
	float StormLevel = 0.0f;
	bool bStormStarted = false;
	TWeakObjectPtr<class ASeabed> TurbiditySeabed;
	void UpdateStormTurbidity(const FVector& Camera, const class UOceanSubsystem& Ocean);
public:
	/** Extra scattering from stirred-up silt around the camera now (1/m): how silted-out the view is. For tests. */
	float GetSiltScattering() const { return SiltScattering; }
	/** Extra scattering from sediment the waves stir up on a shallow bottom (1/m), at the camera now. */
	float GetStormScattering() const { return StormScattering; }
	/** Bottom wave orbital velocity under the camera the turbidity is worked out from (m/s). */
	float GetBottomOrbitalSpeed() const { return BottomOrbital; }
private:
	float BottomOrbital = 0.0f;
	bool bLocalArcade = false;	// the player on THIS machine flies an ROV in arcade mode: clear water for them only
	float LastSurfaceUpdateMs = 0.0f;
	float LampGain = 0.0f;	// 0..1: a lit lamp is at the camera (eased over ~1.5 s, like a camera's gain control)

	// Ships shade the water under them (no sun shafts there): each one's box in its own frame, found at start.
	TArray<TWeakObjectPtr<AActor>> ShadowCasters;
	TArray<FBox> ShadowCasterBoxes;

	// VisibleAnywhere: shown in the Details panel (to set material, shadows...) but the pointer itself
	// can't be swapped for another component.
	UPROPERTY(VisibleAnywhere, Category = "Ocean|Mesh")
	TObjectPtr<UProceduralMeshComponent> Mesh;

	// Grid at rest (local XY, cm) plus the buffers sent to the mesh. Kept as members and reused every frame:
	// allocating ~26k-element arrays 60 times per second would waste time and fragment memory.
	TArray<FVector2D> RestPoints;
	TArray<FVector> Vertices;
	TArray<FVector> Normals;
	TArray<FVector2D> UVs;
	TArray<int32> Triangles;
	int32 PointsPerSide = 0;
};
