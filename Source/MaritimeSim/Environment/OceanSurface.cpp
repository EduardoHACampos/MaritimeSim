// MaritimeSim - visible ocean surface.

#include "Environment/OceanSurface.h"
#include "Environment/OceanSubsystem.h"
#include "ProceduralMeshComponent.h"
#include "Materials/MaterialInterface.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Components/PostProcessComponent.h"
#include "Components/SpotLightComponent.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Components/SkyLightComponent.h"
#include "Engine/DirectionalLight.h"
#include "Engine/SkyLight.h"
#include "Engine/ExponentialHeightFog.h"
#include "Components/ExponentialHeightFogComponent.h"
#include "Environment/Seabed.h"
#include "Subsea/RovPawn.h"
#include "Vessels/VesselPawn.h"
#include "Engine/StaticMesh.h"
#include "EngineUtils.h"
#include "UObject/ConstructorHelpers.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "Camera/PlayerCameraManager.h"
#include "Net/UnrealNetwork.h"
#include "Async/ParallelFor.h"
#include "Misc/CommandLine.h"
#include "HAL/PlatformTime.h"
#include "UI/MaritimeHud.h"

AOceanSurface::AOceanSurface()
{
	// Replicated only for the current setting (the waves are the same everywhere: same numbers, same clock).
	bReplicates = true;
	bAlwaysRelevant = true;
	SetNetUpdateFrequency(2.0f);

	// Actors don't tick by default (saves CPU); this one must, to animate the mesh.
	PrimaryActorTick.bCanEverTick = true;

	// Components are created in the constructor with CreateDefaultSubobject. The text is the component's
	// name, shown in the editor and used to find it again when the level is loaded.
	Mesh = CreateDefaultSubobject<UProceduralMeshComponent>(TEXT("Mesh"));
	RootComponent = Mesh;

	// Floating is computed by the buoyancy code from the wave formula, not by colliding with this mesh.
	// Collision on a mesh that changes every frame would also be expensive to rebuild.
	Mesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Mesh->bUseAsyncCooking = true;

	Underwater = CreateDefaultSubobject<UPostProcessComponent>(TEXT("Underwater"));
	Underwater->SetupAttachment(Mesh);
	Underwater->bUnbound = true;
	Underwater->Priority = 10.0f;		// above the level's own post-process volume
	Underwater->BlendWeight = 0.0f;		// switched on only while the camera is below the surface
	Underwater->Settings.bOverride_VignetteIntensity = true;
	Underwater->Settings.VignetteIntensity = 0.0f;	// a lens effect, not a water effect
	Underwater->Settings.bOverride_BloomIntensity = true;
	Underwater->Settings.BloomIntensity = 0.9f;		// light spreads in water: a soft glow around lamps and the sun

	MarineSnow = CreateDefaultSubobject<UInstancedStaticMeshComponent>(TEXT("MarineSnow"));
	MarineSnow->SetupAttachment(Mesh);
	MarineSnow->SetUsingAbsoluteLocation(true);
	MarineSnow->SetUsingAbsoluteRotation(true);
	MarineSnow->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	MarineSnow->SetCastShadow(false);
	MarineSnow->SetVisibility(false);
	// 80-triangle lumpy icosphere (Tools/make_snow_flake.py): reads as a soft round speck under a lamp.
	static ConstructorHelpers::FObjectFinder<UStaticMesh> Flake(TEXT("/Game/Models/Environment/SM_SnowFlake.SM_SnowFlake"));
	static ConstructorHelpers::FObjectFinder<UMaterialInterface> FlakeMaterial(TEXT("/Game/Materials/M_MarineSnow.M_MarineSnow"));	// lit, fades out at the lens
	if (Flake.Succeeded())
	{
		MarineSnow->SetStaticMesh(Flake.Object);
	}
	if (FlakeMaterial.Succeeded())
	{
		MarineSnowMaterial = FlakeMaterial.Object;
	}

	// Same sea as the default in UOceanSubsystem, so placing the actor doesn't change anything until edited.
	FOceanWave A; A.Amplitude = 0.6f;  A.Wavelength = 60.0f; A.DirectionDeg = 0.0f;   A.Steepness = 0.4f;
	FOceanWave B; B.Amplitude = 0.3f;  B.Wavelength = 31.0f; B.DirectionDeg = 30.0f;  B.Steepness = 0.4f; B.PhaseDeg = 70.0f;
	FOceanWave C; C.Amplitude = 0.15f; C.Wavelength = 17.0f; C.DirectionDeg = -25.0f; C.Steepness = 0.3f; C.PhaseDeg = 140.0f;
	Waves = { A, B, C };
}

void AOceanSurface::OnConstruction(const FTransform& Transform)
{
	Super::OnConstruction(Transform);

	// Editor preview: show the waves frozen at time 0 while the level is being edited.
	PushWavesToSubsystem();
	BuildMesh();
	UpdateSurface(0.0);
	VisibilityMeters = GetLook().GetVisibilityMeters();
}

void AOceanSurface::BeginPlay()
{
	Super::BeginPlay();

	// Playing runs in a separate copy of the world (with its own subsystem), so configure it again here.
	PushWavesToSubsystem();
	BuildMesh();

	// Material Instance Dynamics are runtime copies of materials whose parameters can be changed from code
	// every frame (camera depth, lamps...), without recompiling the shader.
	if (UnderwaterMaterial)
	{
		UnderwaterMID = UMaterialInstanceDynamic::Create(UnderwaterMaterial, this);
		Underwater->Settings.WeightedBlendables.Array.Add(FWeightedBlendable(1.0f, UnderwaterMID));
	}
	if (WaterMaterial)
	{
		WaterMID = Mesh->CreateAndSetMaterialInstanceDynamic(0);
		Mesh->SetMaterial(1, WaterMID);	// far ring: same surface
	}
	for (TActorIterator<ASeabed> It(GetWorld()); It; ++It)
	{
		if (UPrimitiveComponent* SeabedMesh = It->FindComponentByClass<UProceduralMeshComponent>())
		{
			SeabedMID = SeabedMesh->CreateAndSetMaterialInstanceDynamic(0);
		}
		break;
	}

	// The level's sun, sky and height fog, remembered as they are above water (changed while underwater).
	for (TActorIterator<ADirectionalLight> It(GetWorld()); It; ++It)
	{
		Sun = It->GetLightComponent();
		SunBaseIntensity = Sun->Intensity;
		SunBaseColor = FLinearColor(Sun->LightColor);	// stored as an sRGB FColor
		if (UMaterialInterface* Caustics = Sun->LightFunctionMaterial)
		{
			CausticsMID = UMaterialInstanceDynamic::Create(Caustics, this);
			Sun->SetLightFunctionMaterial(CausticsMID);
		}
		break;
	}
	for (TActorIterator<ASkyLight> It(GetWorld()); It; ++It)
	{
		Sky = It->GetLightComponent();
		SkyBaseIntensity = Sky->Intensity;
		SkyBaseColor = FLinearColor(Sky->LightColor);
		break;
	}
	for (TActorIterator<AExponentialHeightFog> It(GetWorld()); It; ++It)
	{
		Fog = It->GetComponent();
		FogBaseDensity = Fog->FogDensity;
		break;
	}
	for (TActorIterator<AVesselPawn> It(GetWorld()); It; ++It)
	{
		ShadowCasters.Add(*It);
		ShadowCasterBoxes.Add(It->CalculateComponentsBoundingBoxInLocalSpace(true, false));
	}
	BuildMarineSnow(GetLook().MarineSnowPerCubicMeter);
	if (MarineSnowMaterial)
	{
		SnowMID = UMaterialInstanceDynamic::Create(MarineSnowMaterial, this);
		MarineSnow->SetMaterial(0, SnowMID);
	}

	// A free session starts with the weather changing (fronts, the sea and the current following them): the sea is never
	// quite the same twice, as at sea. The automated tests start steady so they can be repeated (scenarios fix their own).
	const FString CommandLine = FCommandLine::Get();
	const bool bTestRun = CommandLine.Contains(TEXT("-Maritime")) || CommandLine.Contains(TEXT("-UnderwaterTest"));
	if (HasAuthority() && bDynamicWeatherAtStart && !bTestRun)
	{
		SetDynamicWeather(true);
	}
}

void AOceanSurface::CopyPresetToCustom()
{
	CustomLook = FUnderwaterLook::ForPreset(Preset == EUnderwaterPreset::Custom ? EUnderwaterPreset::TurbidCoastal : Preset);
	Preset = EUnderwaterPreset::Custom;
	VisibilityMeters = CustomLook.GetVisibilityMeters();
}

#if WITH_EDITOR
void AOceanSurface::PostEditChangeProperty(FPropertyChangedEvent& Event)
{
	Super::PostEditChangeProperty(Event);
	VisibilityMeters = GetLook().GetVisibilityMeters();
}
#endif

void AOceanSurface::SetPreset(EUnderwaterPreset NewPreset)
{
	Preset = NewPreset;
	VisibilityMeters = GetLook().GetVisibilityMeters();
	if (!FMath::IsNearlyEqual(BuiltSnowDensity, GetLook().MarineSnowPerCubicMeter))
	{
		BuildMarineSnow(GetLook().MarineSnowPerCubicMeter);
	}
}

void AOceanSurface::UpdateUnderwater()
{
	const APlayerController* PC = GetWorld()->GetFirstPlayerController();
	const UOceanSubsystem* Ocean = GetWorld()->GetSubsystem<UOceanSubsystem>();
	if (!PC || !PC->PlayerCameraManager || !Ocean || !UnderwaterMID)
	{
		return;
	}

	// Compare the camera with the actual (wavy) surface right above it, not the flat sea level, so the effect
	// switches exactly when a wave closes over the camera.
	const FVector Camera = PC->PlayerCameraManager->GetCameraLocation();
	const double WaterZ = Ocean->GetWaterHeight(Camera);

	// Arcade mode is a local view setting: whoever flies in arcade sees clear water, the others keep the real look.
	const ARovPawn* Mine = Cast<ARovPawn>(PC->GetPawn());
	const bool bArcadeNow = Mine && Mine->IsArcade();
	if (bArcadeNow != bLocalArcade)
	{
		bLocalArcade = bArcadeNow;
		BuildMarineSnow(GetLook().MarineSnowPerCubicMeter);
	}
	const bool bUnder = Camera.Z < WaterZ - 5.0;
	const FUnderwaterLook Look = GetLook();

	// Daylight depth: how much water the daylight crossed to reach the camera (plus the preview offset).
	const double DepthM = FMath::Max(0.0, (WaterZ - Camera.Z) / 100.0);
	const double DaylightDepthM = bUnder ? DepthM + Look.ExtraDaylightDepth : 0.0;

	Underwater->BlendWeight = bUnder ? 1.0f : 0.0f;
	UpdateDaylight(bUnder, DaylightDepthM, Look);
	UpdateMarineSnow(Camera, bUnder, GetWorld()->GetDeltaSeconds());
	if (WaterMID)
	{
		WaterMID->SetScalarParameterValue(TEXT("ViewFromBelow"), bUnder ? 1.0f : 0.0f);

		// The wind's look on the surface (short-wave slopes from Cox & Munk, whitecaps from Monahan): mean wind,
		// so the foam doesn't flicker with every gust.
		const FSeaState& Sea = Ocean->GetSeaState();
		WaterMID->SetScalarParameterValue(TEXT("WindSpeed"), Ocean->GetMeanWindKn() * 0.51444f);
		WaterMID->SetVectorParameterValue(TEXT("WindToward"), FLinearColor(FRotator(0.0, Sea.WindFromDeg + 180.0, 0.0).Vector()));
		WaterMID->SetScalarParameterValue(TEXT("SeaLevelZ"), Ocean->GetSeaLevel());
		WaterMID->SetScalarParameterValue(TEXT("WaveHs"), Ocean->GetSignificantWaveHeight());
	}
	if (SeabedMID)
	{
		SeabedMID->SetScalarParameterValue(TEXT("CausticStrength"), 0.0f);	// the sun's light function does them
	}
	if (CausticsMID)
	{
		// Caustics are sunlight focused by the waves: the stronger the look's value, the brighter the net; it
		// fades over a depth tied to the water's clarity (murkier water blurs it out sooner).
		CausticsMID->SetScalarParameterValue(TEXT("CausticStrength"), Look.CausticStrength);
		CausticsMID->SetScalarParameterValue(TEXT("CausticFadeDepth"), FMath::Clamp(0.5f * Look.GetVisibilityMeters(), 3.0f, 25.0f));
	}
	UpdateStormTurbidity(Camera, *Ocean);	// the bottom keeps stirring up (or settling) while the camera is above water too
	if (!bUnder)
	{
		return;
	}

	ApplyExposure(Look);
	if (SnowMID)
	{
		// Under water, light comes from every direction (the water scatters the daylight), not only from the
		// sun and sky above; the engine's lights don't model that. A matte flake in an even light field shows
		// about its albedo times the light around it: the water's sideways glow, the same as the post-process
		// draws behind it. It fades with the daylight, so in the deep only the lamps light the flakes.
		const FLinearColor Day = Look.GetDaylightAt(DaylightDepthM);
		const float Glow = SunBaseIntensity * 1.2f * Look.AmbientScale * 0.3183f * 0.64f;
		WaterAmbient = FLinearColor(Look.WaterColor.R * Day.R * Glow, Look.WaterColor.G * Day.G * Glow, Look.WaterColor.B * Day.B * Glow, 1.0f);
		SnowMID->SetVectorParameterValue(TEXT("AmbientLight"), WaterAmbient);
	}
	UnderwaterMID->SetScalarParameterValue(TEXT("CameraDepth"), DaylightDepthM);
	UnderwaterMID->SetVectorParameterValue(TEXT("Absorption"), Look.Absorption);			// a, 1/m (c = a + b in the shader)
	// Silt the thrusters stirred up around the camera turns the water there murky: a "silt-out", why pilots lift off the
	// bottom gently. The specks drawn stand for a cloud of far finer grains; ~250 of them within 3 m of the camera make
	// the water several times murkier than clear coastal water (visibility down to a metre or two). Eased in and out.
	const int32 SiltNear = bLocalArcade ? 0 : Ocean->CountSiltNear(Camera, 300.0);
	const float SiltTarget = 3.0f * (1.0f - FMath::Exp(-float(SiltNear) / 250.0f));	// extra scattering, 1/m
	SiltScattering += (SiltTarget - SiltScattering) * (1.0f - FMath::Exp(-GetWorld()->GetDeltaSeconds() / 0.7f));
	UnderwaterMID->SetScalarParameterValue(TEXT("Scattering"), Look.Scattering + SiltScattering + (bLocalArcade ? 0.0f : StormScattering));	// b, 1/m
	UnderwaterMID->SetVectorParameterValue(TEXT("DiffuseAtten"), Look.DiffuseAttenuation);	// Kd, 1/m
	UnderwaterMID->SetScalarParameterValue(TEXT("DeepGreenShare"), Look.DeepGreenShare);
	// Sun shafts are the caustic pattern carried down by the sunlight; like the caustics, the pattern blurs
	// with depth (the waves' focusing spreads out), so the shafts fade smoothly instead of switching off.
	UnderwaterMID->SetScalarParameterValue(TEXT("ShaftFadeDepth"), FMath::Clamp(0.35f * Look.GetVisibilityMeters(), 3.0f, 18.0f));
	// The colour the water glows with turns toward the sediment's as it takes over the scattering: stirred-up silt reads
	// tan-grey (lit by the lamps), the sediment a blow lifts off the shelf a greener brown. Same brightness, other colour.
	{
		const float Storm = bLocalArcade ? 0.0f : StormScattering;
		const float Total = FMath::Max(Look.Scattering + SiltScattering + Storm, 1.0e-3f);
		auto Luma = [](const FLinearColor& C) { return 0.2126f * C.R + 0.7152f * C.G + 0.0722f * C.B; };
		const float L = Luma(Look.WaterColor);
		const FLinearColor Silt = FLinearColor(1.0f, 0.86f, 0.62f) * (L / Luma(FLinearColor(1.0f, 0.86f, 0.62f)));
		const FLinearColor Mud = FLinearColor(0.70f, 0.80f, 0.45f) * (L / Luma(FLinearColor(0.70f, 0.80f, 0.45f)));
		FLinearColor Glow = FMath::Lerp(Look.WaterColor, Silt, 0.85f * SiltScattering / Total);
		Glow = FMath::Lerp(Glow, Mud, 0.6f * Storm / Total);
		Glow.A = Look.WaterColor.A;
		UnderwaterMID->SetVectorParameterValue(TEXT("WaterColor"), Glow);
	}
	UnderwaterMID->SetScalarParameterValue(TEXT("AmbientScale"), Look.AmbientScale);
	// Daylight on the sea surface (lux): the sun plus roughly a fifth more from the sky.
	UnderwaterMID->SetScalarParameterValue(TEXT("SurfaceLux"), SunBaseIntensity * 1.2f);
	UnderwaterMID->SetScalarParameterValue(TEXT("SunLux"), SunBaseIntensity);
	UnderwaterMID->SetScalarParameterValue(TEXT("SkyLum"), SunBaseIntensity * 0.06f);	// clear sky ~6,000 cd/m2 at 100,000 lux
	UnderwaterMID->SetScalarParameterValue(TEXT("ShaftScale"), SunShaftScale);
	UnderwaterMID->SetScalarParameterValue(TEXT("RealDepth"), DepthM);
	UnderwaterMID->SetVectorParameterValue(TEXT("CamPos"), FLinearColor(Camera.X / 100.0, Camera.Y / 100.0, Camera.Z / 100.0, 0.0f));
	if (const ULightComponent* SunLight = Sun.Get())
	{
		// Sunlight bends at the surface (Snell's law, water n = 1.333): under water it comes down steeper.
		const FVector F = SunLight->GetComponentTransform().GetUnitAxis(EAxis::X);	// direction the light travels
		const double SinAir = FMath::Min(FVector2D(F.X, F.Y).Size(), 1.0);
		const double SinWater = SinAir / 1.333;
		const FVector2D H = SinAir > 1e-4 ? FVector2D(F.X, F.Y) / SinAir : FVector2D::ZeroVector;
		const FVector InWater(H.X * SinWater, H.Y * SinWater, -FMath::Sqrt(1.0 - SinWater * SinWater));
		UnderwaterMID->SetVectorParameterValue(TEXT("SunDir"), FLinearColor(InWater.X, InWater.Y, InWater.Z, 0.0f));
	}
	UpdateShipShadow(Camera);
	UpdateWaterLights(Camera, PC->PlayerCameraManager->GetCameraRotation());
}

void AOceanSurface::UpdateShipShadow(const FVector& Camera)
{
	// The nearest ship's footprint on the water (centre, half size and heading, in m): sunlight entering the
	// sea inside it is blocked by the hull, so the shafts under the ship are missing (a shadow in the water).
	int32 Best = INDEX_NONE;
	double BestDist = TNumericLimits<double>::Max();
	for (int32 i = 0; i < ShadowCasters.Num(); ++i)
	{
		if (const AActor* Ship = ShadowCasters[i].Get())
		{
			const double D = FVector::DistSquared2D(Ship->GetActorLocation(), Camera);
			if (D < BestDist && ShadowCasterBoxes[i].IsValid)
			{
				Best = i;
				BestDist = D;
			}
		}
	}
	if (Best == INDEX_NONE)
	{
		UnderwaterMID->SetVectorParameterValue(TEXT("ShadowBox"), FLinearColor(0.0f, 0.0f, 0.0f, 0.0f));
		return;
	}
	const AActor* Ship = ShadowCasters[Best].Get();
	const FBox& Box = ShadowCasterBoxes[Best];
	const FTransform& Xf = Ship->GetActorTransform();
	const FVector Centre = Xf.TransformPosition(Box.GetCenter());
	const FVector Half = Box.GetExtent() * Xf.GetScale3D();
	const FVector Forward = Xf.GetUnitAxis(EAxis::X).GetSafeNormal2D();
	// The hull tapers to the bow and stern: a box a little narrower than its widest point fits it better.
	UnderwaterMID->SetVectorParameterValue(TEXT("ShadowBox"), FLinearColor(Centre.X / 100.0, Centre.Y / 100.0, Half.X / 100.0 * 0.92, Half.Y / 100.0 * 0.8));
	UnderwaterMID->SetVectorParameterValue(TEXT("ShadowAxis"), FLinearColor(Forward.X, Forward.Y, 0.0f, 0.0f));
}

void AOceanSurface::UpdateDaylight(bool bUnder, double DaylightDepthM, const FUnderwaterLook& Look)
{
	// Cloud cover (dynamic weather): an overcast sky cuts most of the direct sun and some of the sky light, and a front
	// brings haze (rain, spray). The camera's exposure brings the brightness back up, so what shows is what overcast
	// looks like: soft or no shadows, flat light, a hazy horizon.
	const float SunScale = 1.0f - 0.75f * CloudCover;
	const float SkyScale = 1.0f - 0.3f * CloudCover;
	// Real weather: the reported visibility too (rain, mist, fog banks), against ~20 km of a clear day.
	const float Visibility = RealWeather.bActive && FMath::IsFinite(RealWeather.VisibilityM) ? FMath::Max(RealWeather.VisibilityM, 200.0f) : 20000.0f;
	const float FogScale = (1.0f + 3.0f * CloudCover) * FMath::Clamp(20000.0f / Visibility, 1.0f, 12.0f);
	const bool bCloudChanged = FMath::Abs(CloudCover - AppliedCloud) > 0.005f;
	AppliedCloud = bCloudChanged ? CloudCover : AppliedCloud;
	if (bUnder)
	{
		// Daylight left at this depth, per colour: E = exp(-Kd * z). Brightness follows the luminance of what
		// is left; the colour is what is left, normalised (blue-green, then deep blue, then nothing). This dims
		// the light ARRIVING at objects; the object-to-camera path is the post-process's job.
		const FLinearColor Left = Look.GetDaylightAt(DaylightDepthM);
		const float Luminance = (0.2126f * Left.R + 0.7152f * Left.G + 0.0722f * Left.B) * Look.AmbientScale;
		const float Peak = FMath::Max3(Left.R, Left.G, Left.B);
		const FLinearColor Tint = Peak > KINDA_SMALL_NUMBER ? Left * (1.0f / Peak) : FLinearColor::Black;
		if (ULightComponent* SunLight = Sun.Get())
		{
			SunLight->SetIntensity(SunBaseIntensity * SunScale * Luminance);
			SunLight->SetLightColor(SunBaseColor * Tint);
		}
		if (USkyLightComponent* SkyLight = Sky.Get())
		{
			SkyLight->SetIntensity(SkyBaseIntensity * SkyScale * Luminance);
			SkyLight->SetLightColor(SkyBaseColor * Tint);
		}
		// The height fog is an above-water (air) effect; under water the post-process does the fading, and
		// leaving the fog on would fade everything twice.
		if (UExponentialHeightFogComponent* HeightFog = Fog.Get())
		{
			HeightFog->SetFogDensity(0.0f);
		}
		bDaylightDimmed = true;
	}
	else if (bDaylightDimmed || bCloudChanged)
	{
		if (ULightComponent* SunLight = Sun.Get())
		{
			SunLight->SetIntensity(SunBaseIntensity * SunScale);
			SunLight->SetLightColor(SunBaseColor);
		}
		if (USkyLightComponent* SkyLight = Sky.Get())
		{
			SkyLight->SetIntensity(SkyBaseIntensity * SkyScale);
			SkyLight->SetLightColor(SkyBaseColor);
		}
		if (UExponentialHeightFogComponent* HeightFog = Fog.Get())
		{
			HeightFog->SetFogDensity(FogBaseDensity * FogScale);
		}
		bDaylightDimmed = false;
	}
}

void AOceanSurface::ApplyExposure(const FUnderwaterLook& Look)
{
	// Fixed: the engine's manual exposure without the physical-camera term is EV100 0, shifted by the bias,
	// so a bias of -EV gives exposure EV (higher EV = darker picture). Auto: histogram metering clamped to
	// [min, max] EV100, so a dark scene can't be brightened beyond Min.
	FPostProcessSettings& S = Underwater->Settings;
	const bool bFixed = ForcedExposureEV100.IsSet() || Look.ExposureMode == EUnderwaterExposure::Fixed;
	S.bOverride_AutoExposureMethod = true;
	S.bOverride_AutoExposureBias = true;
	S.bOverride_AutoExposureApplyPhysicalCameraExposure = true;
	S.AutoExposureApplyPhysicalCameraExposure = false;
	if (bFixed)
	{
		S.AutoExposureMethod = EAutoExposureMethod::AEM_Manual;
		S.AutoExposureBias = -(ForcedExposureEV100.IsSet() ? ForcedExposureEV100.GetValue() : Look.ExposureEV100);
	}
	else
	{
		S.AutoExposureMethod = EAutoExposureMethod::AEM_Histogram;
		S.AutoExposureBias = 0.0f;
		S.bOverride_AutoExposureMinBrightness = true;
		S.bOverride_AutoExposureMaxBrightness = true;
		S.AutoExposureMinBrightness = Look.AutoMinEV100 - LampCameraGainEV * LampGain;
		S.AutoExposureMaxBrightness = FMath::Max(Look.AutoMaxEV100, Look.AutoMinEV100);
	}
}

void AOceanSurface::BuildMarineSnow(float PerCubicMeter)
{
	MarineSnow->ClearInstances();
	BuiltSnowDensity = PerCubicMeter;
	if (!bMarineSnow || PerCubicMeter <= 0.0f)
	{
		return;
	}
	// One 6 m tile of random flakes, repeated 3 x 3 x 3. Because every tile is identical, moving the block by
	// exactly one tile looks like nothing moved, so it can follow the camera without flakes popping in and out.
	// Mixed sizes, 0.8-2.6 cm. Real flakes are often smaller, but a camera focused a few metres out blurs the
	// near ones into bigger soft specks (no depth of field here), and smaller ones fall under a pixel and just
	// flicker (no AA). Lit by the lamps they are what shows the light in the water, as in real ROV video.
	constexpr double Tile = 600.0;
	const int32 PerTile = FMath::RoundToInt(PerCubicMeter * 216.0f);
	FRandomStream Random(1977);
	TArray<FTransform> OneTile;
	for (int32 i = 0; i < PerTile; ++i)
	{
		const FVector At(Random.FRandRange(0.0, Tile), Random.FRandRange(0.0, Tile), Random.FRandRange(0.0, Tile));
		const double Size = 0.008 * FMath::Pow(Random.FRandRange(1.0, 2.2), 1.5);	// 0.8-2.6 cm: many small, a few large
		OneTile.Add(FTransform(FRotator(Random.FRandRange(0.0, 360.0), Random.FRandRange(0.0, 360.0), 0.0), At, FVector(Size)));
	}
	TArray<FTransform> All;
	for (int32 X = 0; X < 3; ++X)
	{
		for (int32 Y = 0; Y < 3; ++Y)
		{
			for (int32 Z = 0; Z < 3; ++Z)
			{
				for (const FTransform& T : OneTile)
				{
					All.Add(FTransform(T.GetRotation(), T.GetLocation() + FVector(X, Y, Z) * Tile, T.GetScale3D()));
				}
			}
		}
	}
	MarineSnow->AddInstances(All, false);
}

void AOceanSurface::UpdateMarineSnow(const FVector& Camera, bool bUnder, float DeltaSeconds)
{
	const bool bShow = bUnder && bMarineSnow && MarineSnow->GetInstanceCount() > 0;
	MarineSnow->SetVisibility(bShow);
	if (!bShow)
	{
		return;
	}
	// Slow sinking plus a gentle sway of the water: smooth, never jittery.
	constexpr double Tile = 600.0;
	SnowTime += DeltaSeconds;
	const FVector Drift(15.0 * FMath::Sin(SnowTime * 0.11), 15.0 * FMath::Cos(SnowTime * 0.07), -FMath::Fmod(SnowTime * 0.6, Tile));
	const FVector Rel = Camera - Drift;
	const FVector Snapped(FMath::FloorToDouble(Rel.X / Tile) * Tile, FMath::FloorToDouble(Rel.Y / Tile) * Tile, FMath::FloorToDouble(Rel.Z / Tile) * Tile);
	MarineSnow->SetWorldLocation(Snapped - FVector(Tile) + Drift);	// camera always inside the middle tile
}

void AOceanSurface::UpdateStormTurbidity(const FVector& Camera, const UOceanSubsystem& Ocean)
{
	// Waves move the water all the way down in shallow water: the orbit at the bottom is pi * H / (T * sinh(k * h)) (linear
	// wave theory). Once it passes ~0.1 m/s it lifts fine sediment off the seabed, and on a 30-40 m shelf a blow of a
	// couple of metres (or a long swell) leaves the water near the bottom murky; it clears slowly after the sea goes down
	// (the grains have to settle). The wind sea and the swell each stir it; their orbits add as energies.
	if (!TurbiditySeabed.IsValid())
	{
		for (TActorIterator<ASeabed> It(GetWorld()); It; ++It)
		{
			TurbiditySeabed = *It;
			break;
		}
	}
	const ASeabed* Bottom = TurbiditySeabed.Get();
	if (!Bottom)
	{
		StormScattering = 0.0f;
		return;
	}
	const double DepthM = FMath::Max(double(Bottom->GetDepthAt(FVector2D(Camera))), 1.0);
	auto Orbit = [DepthM](double H, double T)
	{
		if (H <= 0.0 || T <= 0.5)
		{
			return 0.0;
		}
		// Wavenumber at this depth: Eckart's approximation of the dispersion relation (within a few %).
		const double Omega2 = FMath::Square(2.0 * PI / T);
		const double K = Omega2 / 9.81 / FMath::Sqrt(FMath::Tanh(Omega2 * DepthM / 9.81));
		return PI * H / (T * FMath::Sinh(FMath::Min(K * DepthM, 30.0)));
	};
	const FSeaState& Sea = Ocean.GetSeaState();
	BottomOrbital = float(FMath::Sqrt(FMath::Square(Orbit(Sea.SignificantWaveHeight, Sea.PeakPeriod)) + FMath::Square(Orbit(Sea.SwellHeight, Sea.SwellPeriod))));
	StormTarget = 2.5f * FMath::Clamp((BottomOrbital - 0.08f) / 0.25f, 0.0f, 1.0f);	// extra scattering, 1/m

	if (!bStormStarted)
	{
		StormLevel = StormTarget;	// the sea has been like this for a while
		bStormStarted = true;
	}
	const float Tau = StormTarget > StormLevel ? 120.0f : 600.0f;	// stirs up in ~2 min, settles over ~10
	StormLevel += (StormTarget - StormLevel) * (1.0f - FMath::Exp(-GetWorld()->GetDeltaSeconds() / Tau));

	// Thickest near the bottom (a "nepheloid layer"), thinner up in the water column.
	const double FloorZ = Bottom->GetActorLocation().Z - DepthM * 100.0;
	const double AboveBottomM = FMath::Max((Camera.Z - FloorZ) / 100.0, 0.0);
	StormScattering = StormLevel * float(0.3 + 0.7 * FMath::Exp(-AboveBottomM / 8.0));
}

void AOceanSurface::UpdateWaterLights(const FVector& Camera, const FRotator& CameraRotation)
{
	// The post-process traces each pixel's view ray through the water and adds the light the water scatters
	// toward the camera from up to four lamps. It works with the camera at the origin, so it gets the lamps'
	// positions RELATIVE to the camera: small numbers, exact in the shader's 32-bit floats.
	TArray<USpotLightComponent*> Lights;
	if (const UOceanSubsystem* Ocean = GetWorld()->GetSubsystem<UOceanSubsystem>())
	{
		Ocean->GetWaterLights(Lights);
	}
	Lights.RemoveAll([](const USpotLightComponent* L) { return !L->IsVisible() || L->Intensity <= 0.0f; });
	// Is one of them at the camera (the pilot's own lamps)? Then the camera's gain comes up (see LampCameraGainEV).
	bool bLampAtCamera = false;
	for (const USpotLightComponent* L : Lights)
	{
		bLampAtCamera |= FVector::DistSquared(L->GetComponentLocation(), Camera) < FMath::Square(600.0);
	}
	LampGain = FMath::FInterpConstantTo(LampGain, bLampAtCamera ? 1.0f : 0.0f, GetWorld()->GetDeltaSeconds(), 1.0f / 1.5f);
	// Up to four lamps (two ROVs in a joint operation): the nearest ones light the water in view.
	Lights.Sort([&Camera](const USpotLightComponent& A, const USpotLightComponent& B)
	{
		return FVector::DistSquared(A.GetComponentLocation(), Camera) < FVector::DistSquared(B.GetComponentLocation(), Camera);
	});

	// Luminous intensity in candela (cd) on the beam axis: what the shader's light-transport sums need.
	auto Candela = [](const USpotLightComponent* L) -> float
	{
		switch (L->IntensityUnits)
		{
		case ELightUnits::Candelas:	return L->Intensity;
		case ELightUnits::Lumens:	return L->Intensity / (2.0f * PI * (1.0f - FMath::Cos(FMath::DegreesToRadians(L->OuterConeAngle))));
		default:					return L->Intensity / 625.0f;	// unitless: 625 units = 1 cd (engine convention)
		}
	};

	const TCHAR* PosNames[4] = { TEXT("Beam0Pos"), TEXT("Beam1Pos"), TEXT("Beam2Pos"), TEXT("Beam3Pos") };
	const TCHAR* DirNames[4] = { TEXT("Beam0Dir"), TEXT("Beam1Dir"), TEXT("Beam2Dir"), TEXT("Beam3Dir") };
	for (int32 i = 0; i < 4; ++i)
	{
		if (Lights.IsValidIndex(i))
		{
			const FVector Rel = Lights[i]->GetComponentLocation() - Camera;
			const FVector Dir = Lights[i]->GetForwardVector();
			UnderwaterMID->SetVectorParameterValue(PosNames[i], FLinearColor(Rel.X, Rel.Y, Rel.Z, Candela(Lights[i])));	// w = cd, 0 = off
			UnderwaterMID->SetVectorParameterValue(DirNames[i], FLinearColor(Dir.X, Dir.Y, Dir.Z, 0.0f));
		}
		else
		{
			UnderwaterMID->SetVectorParameterValue(PosNames[i], FLinearColor(0.0f, 0.0f, 0.0f, 0.0f));
		}
	}
	if (Lights.Num() > 0)
	{
		// Cone shape from the first lamp (both ROV lamps are the same model), as cosines for the shader.
		const USpotLightComponent* L = Lights[0];
		const float CosInner = FMath::Cos(FMath::DegreesToRadians(L->InnerConeAngle));
		const float CosOuter = FMath::Cos(FMath::DegreesToRadians(L->OuterConeAngle));
		UnderwaterMID->SetVectorParameterValue(TEXT("BeamParams"), FLinearColor(CosInner, CosOuter, BeamScale, BeamMaxRange));
		const FLinearColor Colour = L->bUseTemperature ? FLinearColor::MakeFromColorTemperature(L->Temperature) * FLinearColor(L->LightColor) : FLinearColor(L->LightColor);
		UnderwaterMID->SetVectorParameterValue(TEXT("BeamColor"), Colour);
	}
	const FVector Forward = CameraRotation.Vector();
	UnderwaterMID->SetVectorParameterValue(TEXT("CamFwd"), FLinearColor(Forward.X, Forward.Y, Forward.Z, 0.0f));
}

void AOceanSurface::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);

	// DeltaSeconds isn't needed: the waves are a function of absolute time, not something that accumulates
	// frame by frame. Same time in = same surface out, whatever the frame rate.
	if (bFollowCamera)
	{
		FollowCamera();
	}
	if (UOceanSubsystem* Ocean = GetWorld()->GetSubsystem<UOceanSubsystem>())
	{
		UpdateWeather(Ocean->GetOceanTime());	// before the underwater light, which applies its cloud cover
		UpdateRealWeather();
		Ocean->TickBlend();
	}
	UpdateUnderwater();

	if (const UOceanSubsystem* Ocean = GetWorld()->GetSubsystem<UOceanSubsystem>())
	{
		UpdateSurface(Ocean->GetOceanTime());
	}
}

void AOceanSurface::FollowCamera()
{
	const APlayerController* PC = GetWorld()->GetFirstPlayerController();
	if (!PC || !PC->PlayerCameraManager || Resolution <= 0)
	{
		return;
	}

	// Move in whole grid cells only. If the patch slid by half a cell, every vertex would sample a different
	// rest point than last frame and the waves would visibly "swim". Snapping keeps the same world-space
	// rest points under the camera, so moving the patch is invisible.
	const double Spacing = (SizeMeters * 100.0) / Resolution;
	const FVector Camera = PC->PlayerCameraManager->GetCameraLocation();
	const double X = FMath::RoundToDouble(Camera.X / Spacing) * Spacing;
	const double Y = FMath::RoundToDouble(Camera.Y / Spacing) * Spacing;

	// Z stays: the actor's height is the sea level.
	SetActorLocation(FVector(X, Y, GetActorLocation().Z));
}

void AOceanSurface::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);
	DOREPLIFETIME(AOceanSurface, CurrentPreset);
	DOREPLIFETIME(AOceanSurface, CustomCurrent);
	DOREPLIFETIME(AOceanSurface, SeaStatePreset);
	DOREPLIFETIME(AOceanSurface, Preset);
	DOREPLIFETIME(AOceanSurface, CustomSeaState);
	DOREPLIFETIME(AOceanSurface, bDynamicWeather);
	DOREPLIFETIME(AOceanSurface, WeatherSeed);
	DOREPLIFETIME(AOceanSurface, WeatherStartTime);
	DOREPLIFETIME(AOceanSurface, WeatherBase);
	DOREPLIFETIME(AOceanSurface, WeatherLatitude);
	DOREPLIFETIME(AOceanSurface, RealWeather);
}

// --- Real weather (Open-Meteo) ------------------------------------------------------------------------------------------

void AOceanSurface::StartRealWeather(const FString& Place, double Latitude, double Longitude)
{
	if (!HasAuthority())
	{
		return;
	}
	if (!RealService)
	{
		RealService = NewObject<URealWeatherService>(this);
	}
	RealStatus = FString::Printf(TEXT("asking Open-Meteo for the weather at %s ..."), *Place);
	TWeakObjectPtr<AOceanSurface> Self(this);
	RealService->Fetch(Place, Latitude, Longitude, URealWeatherService::FOnFetched::CreateLambda([Self, Latitude](bool bOk, const FString& Status)
	{
		if (!Self.IsValid())
		{
			return;
		}
		Self->RealStatus = Status;
		UMaritimeHudSubsystem::Line(Self.Get(), 1096, 10.0f, bOk ? FColor::Cyan : FColor::Orange, TEXT("REAL WEATHER: ") + Status);
		if (!bOk)
		{
			return;
		}
		// Real weather replaces the changing (and any steady) weather; the Coriolis side for a later "let it change" is
		// this place's hemisphere.
		Self->WeatherLatitude = float(Latitude);
		if (Self->bDynamicWeather)
		{
			Self->bDynamicWeather = false;
			Self->Weather.Stop();
		}
		Self->RealWeather.bActive = true;
		Self->ApplyRealNow();
		const double Now = FPlatformTime::Seconds();
		Self->NextRealApply = Now + 600.0;
		Self->NextRealFetch = Now + 1800.0;
	}));
}

void AOceanSurface::StopRealWeather()
{
	RealWeather.bActive = false;
	if (UOceanSubsystem* Ocean = GetWorld() ? GetWorld()->GetSubsystem<UOceanSubsystem>() : nullptr)
	{
		Ocean->OutlookStepMinutes = 1;
		Ocean->WeatherOutlook.Reset();
	}
}

void AOceanSurface::ApplyRealNow()
{
	if (!RealService)
	{
		return;
	}
	// The weather at this moment of the real clock, as the custom sea and current (replicated as they are), blended in.
	const FRealWeatherInfo Info = RealService->At(FDateTime::UtcNow());
	const bool bWasActive = RealWeather.bActive;
	RealWeather = Info;
	RealWeather.bActive = bWasActive;
	CustomSeaState = Info.ToSeaState(GetSeaStateSettings());
	SeaStatePreset = ESeaStatePreset::Custom;
	CustomCurrent = Info.ToCurrent();
	CurrentPreset = ECurrentPreset::Custom;
	PushWavesToSubsystem();
	// The LARS forecast: the next five hours, every ten minutes, from the hourly forecast.
	if (UOceanSubsystem* Ocean = GetWorld()->GetSubsystem<UOceanSubsystem>())
	{
		Ocean->OutlookStepMinutes = 10;
		Ocean->WeatherOutlook.Reset(30);
		for (int32 Step = 1; Step <= 30; ++Step)
		{
			Ocean->WeatherOutlook.Add(RealService->At(FDateTime::UtcNow() + FTimespan::FromMinutes(10.0 * Step)).ToSample());
		}
	}
}

void AOceanSurface::UpdateRealWeather()
{
	if (RealWeather.bActive)
	{
		CloudCover = FMath::IsFinite(RealWeather.Cloud) ? FMath::Clamp(RealWeather.Cloud, 0.0f, 1.0f) : 0.2f;
	}
	if (!HasAuthority() || !RealWeather.bActive || !RealService)
	{
		return;
	}
	// Every 10 minutes the sea moves on along the forecast (the real clock); every 30 the forecast is fetched again.
	const double Now = FPlatformTime::Seconds();
	if (Now >= NextRealFetch && !RealService->IsBusy())
	{
		NextRealFetch = Now + 1800.0;
		NextRealApply = Now + 600.0;
		StartRealWeather(RealWeather.Place, RealWeather.Latitude, RealWeather.Longitude);
	}
	else if (Now >= NextRealApply)
	{
		NextRealApply = Now + 600.0;
		ApplyRealNow();
	}
}

FString AOceanSurface::GetRealWeatherStatus() const
{
	// The host's last fetch result; a client shows what it was sent.
	return HasAuthority() || RealStatus.Len() > 0 ? RealStatus : (RealWeather.bActive ? RealWeather.Describe() : FString());
}

FString AOceanSurface::GetWeatherModeText() const
{
	if (RealWeather.bActive)
	{
		const FDateTime When = FDateTime::FromUnixTimestamp(RealWeather.UnixTime);
		return FString::Printf(TEXT("Real weather: %s (%02d:%02d UTC, data: Open-Meteo.com)"), *RealWeather.Place, When.GetHour(), When.GetMinute());
	}
	if (bDynamicWeather)
	{
		return TEXT("Changing: fronts pass, the sea and the current follow");
	}
	if (SeaStatePreset == ESeaStatePreset::Custom)
	{
		return TEXT("Custom (steady)");
	}
	// Written out: enum display names are editor-only metadata, a packaged game would show "VeryRough".
	const TCHAR* Name = SeaStatePreset == ESeaStatePreset::Calm ? TEXT("calm") : SeaStatePreset == ESeaStatePreset::Slight ? TEXT("slight")
		: SeaStatePreset == ESeaStatePreset::Moderate ? TEXT("moderate") : SeaStatePreset == ESeaStatePreset::Rough ? TEXT("rough")
		: SeaStatePreset == ESeaStatePreset::VeryRough ? TEXT("very rough") : TEXT("hand-made");
	return FString::Printf(TEXT("Steady: %s sea"), Name);
}

void AOceanSurface::AdjustCustom(ECustomWeather Field, float Delta)
{
	UOceanSubsystem* Ocean = GetWorld()->GetSubsystem<UOceanSubsystem>();
	if (!HasAuthority() || !Ocean)
	{
		return;
	}
	// Start from the weather as it is now (whatever the mode), change one thing, and keep it steady from there.
	FSeaState Sea = Ocean->GetSeaState();
	FOceanCurrent Flow;
	GetLiveCurrent(Flow.TidalSpeedKn, Flow.TidalDirectionDeg);
	Flow.SurfaceDriftKn = 0.0f;
	Flow.TidalPhase = 0.25f;	// a steady current: the "tide" frozen at its full flood
	Flow.TideTimeScale = 0.0f;
	auto Wrap = [](float Deg) { return FMath::Fmod(Deg + 360.0f, 360.0f); };
	switch (Field)
	{
	case ECustomWeather::WindKn:		Sea.WindSpeedKn = FMath::Clamp(Sea.WindSpeedKn + Delta, 0.0f, 60.0f); break;
	case ECustomWeather::WindFrom:		Sea.WindFromDeg = Wrap(Sea.WindFromDeg + Delta); break;
	case ECustomWeather::WaveHs:		Sea.SignificantWaveHeight = FMath::Clamp(Sea.SignificantWaveHeight + Delta, 0.05f, 8.0f); break;
	case ECustomWeather::WaveTp:		Sea.PeakPeriod = FMath::Clamp(Sea.PeakPeriod + Delta, 3.0f, 16.0f); break;
	case ECustomWeather::SwellHs:		Sea.SwellHeight = FMath::Clamp(Sea.SwellHeight + Delta, 0.0f, 5.0f); break;
	case ECustomWeather::SwellFrom:		Sea.SwellFromDeg = Wrap(Sea.SwellFromDeg + Delta); break;
	case ECustomWeather::CurrentKn:		Flow.TidalSpeedKn = FMath::Clamp(Flow.TidalSpeedKn + Delta, 0.0f, 4.0f); break;
	case ECustomWeather::CurrentTo:		Flow.TidalDirectionDeg = Wrap(Flow.TidalDirectionDeg + Delta); break;
	}
	RealWeather.bActive = false;
	StopRealWeather();
	CustomSeaState = Sea;
	SeaStatePreset = ESeaStatePreset::Custom;
	CustomCurrent = Flow;
	CurrentPreset = ECurrentPreset::Custom;
	if (bDynamicWeather)
	{
		bDynamicWeather = false;
		OnRep_Weather();	// stops the fronts, blends into this sea
	}
	else
	{
		PushWavesToSubsystem();
	}
}

void AOceanSurface::GetLiveCurrent(float& OutKn, float& OutToDeg) const
{
	// The current a few metres down, as it flows now (tide, drift, real data or custom).
	OutKn = 0.0f;
	OutToDeg = 0.0f;
	if (const UOceanSubsystem* Ocean = GetWorld() ? GetWorld()->GetSubsystem<UOceanSubsystem>() : nullptr)
	{
		const FVector Flow = Ocean->GetCurrentVelocity(FVector(GetActorLocation().X, GetActorLocation().Y, Ocean->GetSeaLevel() - 500.0), Ocean->GetOceanTime());
		OutKn = float(Flow.Size2D() / 51.444);
		OutToDeg = OutKn > 0.01f ? float(FMath::Fmod(FMath::RadiansToDegrees(FMath::Atan2(Flow.Y, Flow.X)) + 360.0, 360.0)) : 0.0f;
	}
}

void AOceanSurface::SetDynamicWeather(bool bOn)
{
	UOceanSubsystem* Ocean = GetWorld()->GetSubsystem<UOceanSubsystem>();
	if (bOn && !bDynamicWeather && Ocean)
	{
		// Starts from what is on now: a preset, the custom sea, or the real weather (let it change from there).
		StopRealWeather();
		WeatherBase = SeaStatePreset == ESeaStatePreset::Manual ? FSeaState::ForPreset(ESeaStatePreset::Slight) : GetSeaStateSettings();
		WeatherSeed = FMath::Rand();
		WeatherStartTime = Ocean->GetOceanTime();
		bDynamicWeather = true;
		Ocean->OutlookStepMinutes = 1;
		OnRep_Weather();
	}
	else if (!bOn && bDynamicWeather)
	{
		// Stays as it is now: the weather of this moment becomes the custom sea state.
		CustomSeaState = Weather.ToSeaState(WeatherNow);
		SeaStatePreset = ESeaStatePreset::Custom;
		bDynamicWeather = false;
		OnRep_Weather();
	}
}

void AOceanSurface::OnRep_Weather()
{
	if (bDynamicWeather)
	{
		Weather.Start(WeatherSeed, WeatherBase, WeatherStartTime, WeatherLatitude);
		LastWaveStep = -1.0;
		NextOutlook = 0.0;
	}
	else
	{
		const bool bWasRunning = Weather.IsRunning();
		Weather.Stop();
		CloudCover = 0.0f;
		UOceanSubsystem* Ocean = GetWorld()->GetSubsystem<UOceanSubsystem>();
		if (Ocean)
		{
			Ocean->WeatherOutlook.Reset();
		}
		if (Ocean && bWasRunning && SeaStatePreset != ESeaStatePreset::Manual)
		{
			// From changing to steady: the sea of that moment, built fresh, blended in so it doesn't jump.
			Ocean->SetSeaState(GetSeaStateSettings(), true, 18.0);
			Ocean->SetCurrent(GetCurrentSettings());
		}
		else
		{
			PushWavesToSubsystem();
		}
	}
}

void AOceanSurface::UpdateWeather(double Time)
{
	UOceanSubsystem* Ocean = GetWorld()->GetSubsystem<UOceanSubsystem>();
	if (!Ocean || !bDynamicWeather)
	{
		return;
	}
	if (!Weather.IsRunning())
	{
		Weather.Start(WeatherSeed, WeatherBase, WeatherStartTime, WeatherLatitude);	// a client that joined late: grows the sea from the start
	}
	WeatherNow = Weather.Evaluate(Time);
	CloudCover = WeatherNow.Cloud;

	// The wind moves every frame; the waves follow in steps, on a 20 s grid of ocean time (the same steps on every
	// machine), each new set blended in over 18 s so the sea changes without ever jumping.
	Ocean->SetWind(WeatherNow.WindKn, WeatherNow.WindFromDeg);
	const double Step = FMath::FloorToDouble((Time - WeatherStartTime) / 20.0);
	if (Step != LastWaveStep)
	{
		Ocean->SetSeaState(Weather.ToSeaState(WeatherNow), true, LastWaveStep < 0.0 ? 0.0 : 18.0);
		LastWaveStep = Step;
	}

	// The current: the tide of the chosen current preset (at least 0.6 kn), turning once an hour like the compressed fronts
	// (slack water, then the flow the other way: the windows real crews plan dives around), plus the wind's drift. The
	// tide's phase is shifted so it carries on smoothly from where it was when the weather started changing.
	FOceanCurrent Flow = GetCurrentSettings();
	const double Scale = 12.42;	// one 12.42 h tide per hour
	Flow.TidalPhase = float(FMath::Fmod(double(Flow.TidalPhase) + WeatherStartTime * (Flow.TideTimeScale - Scale) / (Flow.TidalPeriodHours * 3600.0) + 10.0, 1.0));
	Flow.TideTimeScale = float(Scale);
	Flow.TidalSpeedKn = FMath::Max(Flow.TidalSpeedKn, 0.6f);
	Flow.SurfaceDriftKn = WeatherNow.DriftKn;
	Flow.SurfaceDriftDirectionDeg = WeatherNow.DriftToDeg;
	Ocean->SetCurrent(Flow);

	// The outlook for the LARS forecast: the next 30 minutes, refreshed every 5 s.
	if (Time >= NextOutlook)
	{
		NextOutlook = Time + 5.0;
		Ocean->WeatherOutlook.Reset(30);
		for (int32 Minute = 1; Minute <= 30; ++Minute)
		{
			Ocean->WeatherOutlook.Add(Weather.Forecast(Minute * 60.0));
		}
	}
}

void AOceanSurface::SetCurrentPreset(ECurrentPreset NewPreset)
{
	StopRealWeather();
	CurrentPreset = NewPreset;
	PushWavesToSubsystem();
}

void AOceanSurface::SetSeaStatePreset(ESeaStatePreset NewPreset)
{
	if (NewPreset == ESeaStatePreset::Custom && SeaStatePreset != ESeaStatePreset::Custom && SeaStatePreset != ESeaStatePreset::Manual)
	{
		CustomSeaState = FSeaState::ForPreset(SeaStatePreset);	// Custom starts from what is on now
	}
	SeaStatePreset = NewPreset;
	StopRealWeather();
	bDynamicWeather = false;	// a chosen sea state is a steady one
	OnRep_Weather();			// stops the weather (if it ran) and builds the chosen sea
}

void AOceanSurface::SetCustomSeaState(const FSeaState& NewSea)
{
	StopRealWeather();
	CustomSeaState = NewSea;
	SeaStatePreset = ESeaStatePreset::Custom;
	bDynamicWeather = false;
	OnRep_Weather();
}

void AOceanSurface::OnRep_Current()
{
	PushWavesToSubsystem();
}

void AOceanSurface::PushWavesToSubsystem()
{
	// "if (Type* X = ...)" declares X and checks it for null in one line: common Unreal style.
	if (UOceanSubsystem* Ocean = GetWorld() ? GetWorld()->GetSubsystem<UOceanSubsystem>() : nullptr)
	{
		// Waves from the sea state's spectrum, or the hand-made list (Manual). The wind comes from the sea state.
		const bool bManual = SeaStatePreset == ESeaStatePreset::Manual;
		if (bManual && !bDynamicWeather)
		{
			Ocean->SetWaves(Waves);
		}
		if (!bDynamicWeather)	// the dynamic weather sets the sea itself (UpdateWeather)
		{
			// A custom sea (the menu's editor, the real weather) changes while playing: blend into it. Presets (scenario
			// starts) are built at once so a scenario starts on exactly its sea.
			const bool bBlend = SeaStatePreset == ESeaStatePreset::Custom && bWavesPushed;
			Ocean->SetSeaState(GetSeaStateSettings(), !bManual, bBlend ? 12.0 : 0.0);
			bWavesPushed = true;
		}
		Ocean->SetCurrent(GetCurrentSettings());
		Ocean->SetSeaLevel(GetActorLocation().Z);	// the actor's height is the calm sea level
	}
}

void AOceanSurface::BuildMesh()
{
	PointsPerSide = Resolution + 1;	// N cells need N+1 points per side
	const int32 NumPoints = PointsPerSide * PointsPerSide;
	const double SizeCm = SizeMeters * 100.0;
	const double Spacing = SizeCm / Resolution;
	const double Half = SizeCm * 0.5;	// center the grid on the actor

	RestPoints.SetNumUninitialized(NumPoints);	// every element is written below, no need to zero it first
	UVs.SetNumUninitialized(NumPoints);
	Vertices.SetNumZeroed(NumPoints);
	Normals.Init(FVector::UpVector, NumPoints);

	// Row-major grid: index = X + Y * PointsPerSide (same layout as the engine's own grid helper,
	// UKismetProceduralMeshLibrary::CreateGridMeshWelded).
	for (int32 Y = 0; Y < PointsPerSide; ++Y)
	{
		for (int32 X = 0; X < PointsPerSide; ++X)
		{
			const int32 I = X + Y * PointsPerSide;
			RestPoints[I] = FVector2D(X * Spacing - Half, Y * Spacing - Half);
			Vertices[I] = FVector(RestPoints[I], 0.0);
			UVs[I] = FVector2D(RestPoints[I] / 1000.0);	// texture coordinates: repeats every 10 m
		}
	}

	// Two triangles per grid cell. The vertex order (winding) decides which side is the front face;
	// this order makes the front face point up, so the sea is visible from above.
	Triangles.Reset(Resolution * Resolution * 6);
	for (int32 Y = 0; Y < Resolution; ++Y)
	{
		for (int32 X = 0; X < Resolution; ++X)
		{
			const int32 I = X + Y * PointsPerSide;
			Triangles.Append({ I, I + PointsPerSide, I + 1 });
			Triangles.Append({ I + 1, I + PointsPerSide, I + PointsPerSide + 1 });
		}
	}

	// Section 0 = the detailed, animated patch. Empty arrays = no vertex colors / tangents. false = no collision.
	Mesh->CreateMeshSection(0, Vertices, Triangles, Normals, UVs, TArray<FColor>(), TArray<FProcMeshTangent>(), false);

	// Section 1 = "far ocean": a flat square ring from the patch edge out to the horizon. Waves far away are
	// too small on screen to matter, so a few big flat triangles are enough; without it the sea would end at
	// the patch edge and the floor would show through as dry land. Same idea as the coarse outer rings of a
	// clipmap/LOD ocean. UpdateSurface fades the waves out near the patch edge so the two meet without a step.
	{
		constexpr double FarHalf = 1000000.0;	// 10 km each way
		const double In = Half;
		const TArray<FVector> RingVerts = {
			{ -FarHalf, -FarHalf, 0 }, { FarHalf, -FarHalf, 0 }, { FarHalf, FarHalf, 0 }, { -FarHalf, FarHalf, 0 },	// outer 0-3
			{ -In, -In, 0 }, { In, -In, 0 }, { In, In, 0 }, { -In, In, 0 }													// inner 4-7
		};
		// Four trapezoids (two triangles each) around the hole, wound so the front faces up like section 0.
		const TArray<int32> RingTris = {
			0, 4, 1,  1, 4, 5,		// -Y side
			1, 5, 2,  2, 5, 6,		// +X side
			2, 6, 3,  3, 6, 7,		// +Y side
			3, 7, 0,  0, 7, 4		// -X side
		};
		TArray<FVector> RingNormals;
		RingNormals.Init(FVector::UpVector, RingVerts.Num());
		TArray<FVector2D> RingUVs;
		for (const FVector& V : RingVerts)
		{
			RingUVs.Add(FVector2D(V.X, V.Y) / 1000.0);
		}
		Mesh->CreateMeshSection(1, RingVerts, RingTris, RingNormals, RingUVs, TArray<FColor>(), TArray<FProcMeshTangent>(), false);
	}

	if (WaterMaterial)
	{
		Mesh->SetMaterial(0, WaterMaterial);
		Mesh->SetMaterial(1, WaterMaterial);
	}
}

void AOceanSurface::UpdateSurface(double Time)
{
	const UOceanSubsystem* Ocean = GetWorld() ? GetWorld()->GetSubsystem<UOceanSubsystem>() : nullptr;
	if (!Ocean || Vertices.Num() != RestPoints.Num() || PointsPerSide < 2)
	{
		return;	// nothing built yet or no ocean: skip quietly, next frame will try again
	}

	// The subsystem works in world coordinates; the mesh vertices are relative to the actor.
	// So: rest point + actor position -> query the ocean -> result stays relative to the actor.
	const FVector2D Origin(GetActorLocation().X, GetActorLocation().Y);

	// Edge fade: waves shrink to zero over the outer 20% of the patch, so the patch edge is flat and meets the
	// flat far-ocean ring (section 1) without a gap. The patch follows the camera, so the faded edge is always
	// ~200 m away, where the difference is barely visible. Physics is unaffected: it uses the full waves.
	const double Half = SizeMeters * 100.0 * 0.5;
	const double FadeWidth = Half * 0.2;
	const double StartSeconds = FPlatformTime::Seconds();

	// ~26k vertices x ~20 waves: the rows are shared out over the CPU cores (ParallelFor). Safe because each row
	// writes only its own vertices and the ocean is only read.
	ParallelFor(PointsPerSide, [&](int32 Row)
	{
		for (int32 I = Row * PointsPerSide; I < (Row + 1) * PointsPerSide; ++I)
		{
			const double EdgeDist = FMath::Min(Half - FMath::Abs(RestPoints[I].X), Half - FMath::Abs(RestPoints[I].Y));
			const double Fade = FMath::SmoothStep(0.0, FadeWidth, EdgeDist);

			const FVector D = Ocean->GetDisplacement(RestPoints[I] + Origin, Time) * Fade;
			Vertices[I] = FVector(RestPoints[I].X + D.X, RestPoints[I].Y + D.Y, D.Z);
		}
	});

	// Normals = which way each point of the surface faces. Lighting depends on them; without correct normals
	// the moving mesh would look flat. For each point, take the slope along X and along Y from its neighbours
	// (central difference); the cross product of the two slopes is perpendicular to the surface.
	// (Starts after ALL vertices are in: the neighbours of a row belong to other rows.)
	ParallelFor(PointsPerSide, [&](int32 Y)
	{
		for (int32 X = 0; X < PointsPerSide; ++X)
		{
			// At the edges there is no neighbour on one side, so use the point itself.
			const int32 X0 = FMath::Max(X - 1, 0), X1 = FMath::Min(X + 1, PointsPerSide - 1);
			const int32 Y0 = FMath::Max(Y - 1, 0), Y1 = FMath::Min(Y + 1, PointsPerSide - 1);
			const FVector AlongX = Vertices[X1 + Y * PointsPerSide] - Vertices[X0 + Y * PointsPerSide];
			const FVector AlongY = Vertices[X + Y1 * PointsPerSide] - Vertices[X + Y0 * PointsPerSide];
			Normals[X + Y * PointsPerSide] = FVector::CrossProduct(AlongX, AlongY).GetSafeNormal();
		}
	});
	LastSurfaceUpdateMs = float((FPlatformTime::Seconds() - StartSeconds) * 1000.0);

	// Update keeps the triangles and only sends new positions/normals: much cheaper than rebuilding the mesh.
	Mesh->UpdateMeshSection(0, Vertices, Normals, UVs, TArray<FColor>(), TArray<FProcMeshTangent>());
}
