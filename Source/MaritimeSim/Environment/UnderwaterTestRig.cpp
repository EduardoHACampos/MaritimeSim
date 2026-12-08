// MaritimeSim - automatic underwater lighting test bench.

#include "Environment/UnderwaterTestRig.h"
#include "Environment/OceanSurface.h"
#include "Environment/OceanSubsystem.h"
#include "Environment/Seabed.h"
#include "Subsea/RovPawn.h"
#include "Vessels/ResearchVessel.h"
#include "Engine/DirectionalLight.h"
#include "Camera/CameraComponent.h"
#include "Components/SpotLightComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialInterface.h"
#include "ShaderCompiler.h"
#include "UnrealClient.h"
#include "EngineUtils.h"
#include "HAL/FileManager.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"

namespace
{
	constexpr float WarmUpSeconds = 6.0f;		// shaders, lighting and the camera settle before the first picture
	constexpr float SettleSeconds = 1.5f;		// after each change
	constexpr float CaptureGapSeconds = 0.6f;	// time for the screenshot to be written
}

AUnderwaterTestRig::AUnderwaterTestRig()
{
	PrimaryActorTick.bCanEverTick = true;
	RootComponent = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));

	Camera = CreateDefaultSubobject<UCameraComponent>(TEXT("Camera"));
	Camera->SetupAttachment(RootComponent);
	Camera->SetFieldOfView(80.0f);
	Camera->PostProcessSettings.bOverride_VignetteIntensity = true;
	Camera->PostProcessSettings.VignetteIntensity = 0.0f;

	// Lamps where the ROV has them relative to its pilot camera: on the front corners, 0.75 m to each side,
	// 0.35 m above the lens, angled 15 deg down and 10 deg outward.
	auto MakeLamp = [this](const TCHAR* Name, double Side)
	{
		USpotLightComponent* Lamp = CreateDefaultSubobject<USpotLightComponent>(Name);
		Lamp->SetupAttachment(RootComponent);
		Lamp->SetRelativeLocationAndRotation(FVector(-5.0, Side * 75.0, 36.0), FRotator(-15.0, Side * 10.0, 0.0));
		Lamp->SetIntensityUnits(ELightUnits::Candelas);
		Lamp->SetUseTemperature(true);
		Lamp->SetCastShadows(true);
		Lamp->SetSourceRadius(8.0f);
		return Lamp;
	};
	LampPort = MakeLamp(TEXT("LampPort"), -1.0);
	LampStarboard = MakeLamp(TEXT("LampStarboard"), 1.0);
}

void AUnderwaterTestRig::BeginPlay()
{
	Super::BeginPlay();
	OutputDir = FPaths::ConvertRelativePathToFull(FPaths::ProjectSavedDir() / TEXT("UnderwaterTest"));
	IFileManager::Get().MakeDirectory(*OutputDir, true);

	// Same lamps as the ROV (its class defaults).
	const ARovPawn* Rov = GetDefault<ARovPawn>();
	LampCandela = Rov->LampCandela;
	for (USpotLightComponent* Lamp : { LampPort.Get(), LampStarboard.Get() })
	{
		Lamp->SetIntensity(LampCandela);
		Lamp->SetAttenuationRadius(Rov->LampRangeMeters * 100.0f);
		Lamp->SetInnerConeAngle(Rov->LampInnerConeDeg);
		Lamp->SetOuterConeAngle(Rov->LampOuterConeDeg);
		Lamp->SetTemperature(Rov->LampColorTemperature);
	}
	if (UOceanSubsystem* OceanSub = GetWorld()->GetSubsystem<UOceanSubsystem>())
	{
		OceanSub->RegisterWaterLight(LampPort);
		OceanSub->RegisterWaterLight(LampStarboard);
	}
	for (TActorIterator<AOceanSurface> It(GetWorld()); It; ++It)
	{
		Ocean = *It;
		break;
	}

	// A place with deep water under it, away from the ship, so only the test props are in view.
	Site = FVector2D(45000.0, -40000.0);
	for (TActorIterator<ASeabed> It(GetWorld()); It; ++It)
	{
		for (double X = 45000.0; X <= 400000.0; X += 10000.0)
		{
			if (It->GetDepthAt(FVector2D(X, -40000.0)) >= 190.0f)
			{
				Site = FVector2D(X, -40000.0);
				break;
			}
		}
		UE_LOG(LogTemp, Display, TEXT("[UnderwaterTest] site X=%.0f m, seabed %.0f m"), Site.X / 100.0, It->GetDepthAt(Site));
		break;
	}

	BuildScene();

	// Looks x depths x lamps. Exposure is LOCKED per picture: what is dark stays dark (lamps off at depth).
	auto Add = [this](const TCHAR* Name, EUnderwaterPreset Preset, float Depth, float Lamps, float EV)
	{
		Shots.Add({ Name, Preset, Depth, Lamps, EV, FVector(Site.X, Site.Y, -Depth * 100.0), FRotator::ZeroRotator, true });
	};
	// Scenes from the real level (seabed, ship, surface), for judging the look rather than the numbers.
	auto AddScene = [this](const TCHAR* Name, EUnderwaterPreset Preset, const FVector& At, const FRotator& Look, float Lamps, float EV)
	{
		Shots.Add({ Name, Preset, float(-At.Z / 100.0), Lamps, EV, At, Look, false });
	};
	Add(TEXT("00_above_water_auto_exposure"), EUnderwaterPreset::TurbidCoastal, -6.0f, 0.0f, 13.5f);	// air: level exposure (auto)
	Add(TEXT("01_clear_8m_lamps_off"), EUnderwaterPreset::ClearShallow, 8.0f, 0.0f, 13.5f);
	Add(TEXT("02_clear_8m_lamps_on"), EUnderwaterPreset::ClearShallow, 8.0f, 1.0f, 13.5f);
	Add(TEXT("03_clear_40m_lamps_off"), EUnderwaterPreset::ClearShallow, 40.0f, 0.0f, 11.5f);
	Add(TEXT("04_clear_40m_lamps_on"), EUnderwaterPreset::ClearShallow, 40.0f, 1.0f, 11.5f);
	Add(TEXT("05_coastal_8m_lamps_off"), EUnderwaterPreset::TurbidCoastal, 8.0f, 0.0f, 12.5f);
	Add(TEXT("06_coastal_8m_lamps_on"), EUnderwaterPreset::TurbidCoastal, 8.0f, 1.0f, 12.5f);
	Add(TEXT("07_coastal_40m_lamps_off"), EUnderwaterPreset::TurbidCoastal, 40.0f, 0.0f, 8.0f);
	Add(TEXT("08_coastal_40m_lamps_half"), EUnderwaterPreset::TurbidCoastal, 40.0f, 0.5f, 8.0f);
	Add(TEXT("09_coastal_40m_lamps_full"), EUnderwaterPreset::TurbidCoastal, 40.0f, 1.0f, 8.0f);
	Add(TEXT("10_deep_150m_lamps_off"), EUnderwaterPreset::DeepDark, 150.0f, 0.0f, 8.0f);
	Add(TEXT("11_deep_150m_lamps_half"), EUnderwaterPreset::DeepDark, 150.0f, 0.5f, 8.0f);
	Add(TEXT("12_deep_150m_lamps_full"), EUnderwaterPreset::DeepDark, 150.0f, 1.0f, 8.0f);

	// Scenes look toward the sun's side of the sky, where shafts and the bright window show (as a diver would).
	double SunYaw = 30.0;
	for (TActorIterator<ADirectionalLight> It(GetWorld()); It; ++It)
	{
		SunYaw = It->GetActorRotation().Yaw + 180.0;
		break;
	}
	// Shallow shelf: 2.5 m above the sand, looking a little down along the seabed.
	for (TActorIterator<ASeabed> It(GetWorld()); It; ++It)
	{
		for (double X = -150000.0; X <= 400000.0; X += 5000.0)
		{
			const float Depth = It->GetDepthAt(FVector2D(X, -40000.0));
			if (Depth >= 22.0f && Depth <= 35.0f)
			{
				const FVector At(X, -40000.0, -(Depth - 2.5f) * 100.0);
				for (const EUnderwaterPreset P : { EUnderwaterPreset::ClearShallow, EUnderwaterPreset::TurbidCoastal })
				{
					const bool bClear = P == EUnderwaterPreset::ClearShallow;
					AddScene(bClear ? TEXT("20_scene_clear_seabed_lamps_off") : TEXT("22_scene_coastal_seabed_lamps_off"), P, At, FRotator(-12.0, SunYaw, 0.0), 0.0f, 0.0f);
					AddScene(bClear ? TEXT("21_scene_clear_seabed_lamps_on") : TEXT("23_scene_coastal_seabed_lamps_on"), P, At, FRotator(-12.0, SunYaw, 0.0), 1.0f, 0.0f);
				}
				break;
			}
		}
		break;
	}
	// Looking up at the surface and the sun from 6 m, and at the ship's hull from below.
	AddScene(TEXT("24_scene_clear_surface_from_below"), EUnderwaterPreset::ClearShallow, FVector(Site.X, Site.Y, -600.0), FRotator(40.0, SunYaw, 0.0), 0.0f, 0.0f);
	for (TActorIterator<AResearchVessel> It(GetWorld()); It; ++It)
	{
		const FVector Ship = It->GetActorLocation();
		// Under the hull, looking up past it: the ship as a silhouette against the bright surface.
		const FVector At(Ship.X - 1200.0, Ship.Y - 700.0, -1400.0);
		AddScene(TEXT("25_scene_clear_ship_from_below"), EUnderwaterPreset::ClearShallow, At, FRotator(55.0, (Ship - At).Rotation().Yaw, 0.0), 0.0f, 0.0f);
		// Beside the hull at 8 m, looking down and under it: the ship's shadow in the water (no shafts there).
		const FVector Side(Ship.X, Ship.Y - 2500.0, -800.0);
		AddScene(TEXT("29_scene_clear_by_ship_looking_down"), EUnderwaterPreset::ClearShallow, Side, FRotator(-35.0, (Ship - Side).Rotation().Yaw, 0.0), 0.0f, 0.0f);
		break;
	}
	// Open water at 75 m, as in play (auto exposure): lamps off, then on.
	AddScene(TEXT("26_scene_clear_75m_lamps_off"), EUnderwaterPreset::ClearShallow, FVector(Site.X, Site.Y, -7500.0), FRotator(-8.0, SunYaw, 0.0), 0.0f, 0.0f);
	AddScene(TEXT("27_scene_clear_75m_lamps_on"), EUnderwaterPreset::ClearShallow, FVector(Site.X, Site.Y, -7500.0), FRotator(-8.0, SunYaw, 0.0), 1.0f, 0.0f);
	// 7.3 m with the sun behind, looking down: the shafts converge below (they used to make an X).
	AddScene(TEXT("28_scene_clear_7m_looking_down"), EUnderwaterPreset::ClearShallow, FVector(Site.X, Site.Y, -730.0), FRotator(-65.0, SunYaw + 180.0, 0.0), 0.0f, 0.0f);
	// A descent looking a little up toward the sun: the shafts must fade out smoothly, not switch off.
	int32 Step = 30;
	for (const float Depth : { 10.0f, 25.0f, 40.0f, 55.0f, 70.0f })
	{
		const FString Name = FString::Printf(TEXT("%d_scene_clear_descent_%02.0fm"), Step++, Depth);
		AddScene(*Name, EUnderwaterPreset::ClearShallow, FVector(Site.X, Site.Y, -Depth * 100.0), FRotator(15.0, SunYaw, 0.0), 0.0f, 0.0f);
	}

	if (GEngine)
	{
		GEngine->bEnableOnScreenDebugMessages = false;	// clean pictures (the vehicles print their readouts)
	}
	if (APlayerController* PC = GetWorld()->GetFirstPlayerController())
	{
		PC->SetViewTarget(this);
	}
	StartShot(0);
	Timer = -WarmUpSeconds;
}

void AUnderwaterTestRig::BuildScene()
{
	UStaticMesh* Cube = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cube.Cube"));
	UMaterialInterface* TargetMaterial = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/Materials/M_TestTarget.M_TestTarget"));
	if (!Cube || !TargetMaterial)
	{
		UE_LOG(LogTemp, Error, TEXT("[UnderwaterTest] missing /Engine/BasicShapes/Cube or /Game/Materials/M_TestTarget (run setup_water_scene.py)"));
		return;
	}
	auto AddBox = [this, Cube, TargetMaterial](const FVector& At, const FRotator& Rotation, const FVector& SizeM, const FLinearColor& Colour)
	{
		UStaticMeshComponent* Box = NewObject<UStaticMeshComponent>(this);
		Box->SetupAttachment(RootComponent);
		Box->SetStaticMesh(Cube);
		Box->SetRelativeLocationAndRotation(At, Rotation);
		Box->SetRelativeScale3D(SizeM);	// the cube is 1 m
		Box->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		UMaterialInstanceDynamic* Paint = UMaterialInstanceDynamic::Create(TargetMaterial, this);
		Paint->SetVectorParameterValue(TEXT("Color"), Colour);
		Box->SetMaterial(0, Paint);
		Box->RegisterComponent();
		Props.Add(Box);
	};

	// Targets at 1, 3, 5, 10 and 20 m, fanned out so none hides another. Each is a 2 x 2 board of white, red,
	// green and blue tiles; farther boards are bigger so they stay readable in the picture.
	const float Distances[] = { 1.0f, 3.0f, 5.0f, 10.0f, 20.0f };
	const FLinearColor Colours[] = { FLinearColor(0.8f, 0.8f, 0.8f), FLinearColor(0.7f, 0.04f, 0.04f), FLinearColor(0.04f, 0.6f, 0.08f), FLinearColor(0.04f, 0.08f, 0.7f) };
	for (int32 i = 0; i < UE_ARRAY_COUNT(Distances); ++i)
	{
		const float D = Distances[i];
		const float Yaw = -24.0f + 12.0f * i;
		const float Tile = 0.12f + 0.045f * D;	// m
		const FVector Dir = FRotator(0.0f, Yaw, 0.0f).Vector();
		const FVector Right = FRotator(0.0f, Yaw + 90.0f, 0.0f).Vector();
		for (int32 j = 0; j < 4; ++j)
		{
			const float Col = (j % 2) - 0.5f;
			const float Row = (j / 2) - 0.5f;
			const FVector At = Dir * D * 100.0 + Right * Col * Tile * 105.0 - FVector::UpVector * Row * Tile * 105.0;
			AddBox(At, FRotator(0.0f, Yaw, 0.0f), FVector(Tile * 0.2f, Tile, Tile), Colours[j]);
		}
	}
	// A grey floor 2 m below the camera: shows the pool of lamp light and the fade with distance.
	AddBox(FVector(2050.0, 0.0, -205.0), FRotator::ZeroRotator, FVector(40.0f, 30.0f, 0.1f), FLinearColor(0.25f, 0.24f, 0.22f));
}

void AUnderwaterTestRig::StartShot(int32 Index)
{
	Current = Index;
	Timer = 0.0f;
	bCaptured = false;
	const FShot& Shot = Shots[Index];
	if (AOceanSurface* Sea = Ocean.Get())
	{
		Sea->SetPreset(Shot.Preset);
		if (Shot.ExposureEV100 > 0.0f)
		{
			Sea->ForcedExposureEV100 = Shot.ExposureEV100;
		}
		else
		{
			Sea->ForcedExposureEV100.Reset();	// the look's own exposure, as in play
		}
	}
	SetActorLocationAndRotation(Shot.Location, Shot.Rotation);
	for (UStaticMeshComponent* Prop : Props)
	{
		Prop->SetVisibility(Shot.bProps);
	}
	for (USpotLightComponent* Lamp : { LampPort.Get(), LampStarboard.Get() })
	{
		Lamp->SetVisibility(Shot.LampFraction > 0.0f);
		Lamp->SetIntensity(LampCandela * Shot.LampFraction);
	}
	if (GShaderCompilingManager)
	{
		GShaderCompilingManager->FinishAllCompilation();
	}
}

void AUnderwaterTestRig::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	if (!Shots.IsValidIndex(Current))
	{
		return;
	}
	Timer += DeltaSeconds;
	// Keep the view on the rig: possessing the ship (auto possess) can take the view back after BeginPlay.
	if (APlayerController* PC = GetWorld()->GetFirstPlayerController())
	{
		if (PC->GetViewTarget() != this)
		{
			PC->SetViewTarget(this);
		}
	}
	if (!bCaptured && Timer >= SettleSeconds)
	{
		const FShot& Shot = Shots[Current];
		const FString File = OutputDir / (Shot.Name + TEXT(".png"));
		FScreenshotRequest::RequestScreenshot(File, false, false);
		UE_LOG(LogTemp, Display, TEXT("[UnderwaterTest] %s: depth %.0f m, lamps %.0f %%, EV100 %.1f -> %s"),
			*Shot.Name, Shot.DepthM, Shot.LampFraction * 100.0f, Shot.ExposureEV100, *File);
		if (Current == Shots.Num() - 1)
		{
			GEngine->Exec(GetWorld(), TEXT("ProfileGPU"));	// GPU cost of the full underwater setup, in the log
		}
		bCaptured = true;
	}
	if (bCaptured && Timer >= SettleSeconds + CaptureGapSeconds)
	{
		if (Current + 1 < Shots.Num())
		{
			StartShot(Current + 1);
		}
		else if (Timer >= SettleSeconds + CaptureGapSeconds + 2.0f)
		{
			UE_LOG(LogTemp, Display, TEXT("[UnderwaterTest] done, %d pictures in %s"), Shots.Num(), *OutputDir);
			Current = -1;
			FPlatformMisc::RequestExit(false);
		}
	}
}

bool UUnderwaterTestSubsystem::ShouldCreateSubsystem(UObject* Outer) const
{
	return FParse::Param(FCommandLine::Get(), TEXT("UnderwaterTest")) && Super::ShouldCreateSubsystem(Outer);
}

void UUnderwaterTestSubsystem::OnWorldBeginPlay(UWorld& InWorld)
{
	Super::OnWorldBeginPlay(InWorld);
	if (InWorld.IsGameWorld())
	{
		InWorld.SpawnActor<AUnderwaterTestRig>();
	}
}
