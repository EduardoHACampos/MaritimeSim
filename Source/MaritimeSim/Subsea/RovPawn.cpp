// MaritimeSim - work-class ROV (remotely operated vehicle).

#include "Subsea/RovPawn.h"
#include "UI/MaritimeHud.h"
#include "Subsea/ForwardSonarComponent.h"
#include "Subsea/UsblComponent.h"
#include "Subsea/LarsSystem.h"
#include "Subsea/ManipulatorArmComponent.h"
#include "Control/PawnSwitch.h"
#include "Data/SimRecorderSubsystem.h"
#include "Physics/HullBuoyancyComponent.h"
#include "Vessels/VesselMeshBuilder.h"
#include "Environment/OceanSubsystem.h"
#include "Environment/Seabed.h"
#include "Environment/WaterParticlesComponent.h"
#include "Network/MaritimeNetSync.h"
#include "Net/UnrealNetwork.h"
#include "Components/BoxComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Components/SpotLightComponent.h"
#include "ProceduralMeshComponent.h"
#include "GameFramework/SpringArmComponent.h"
#include "GameFramework/PlayerController.h"
#include "Camera/CameraComponent.h"
#include "Engine/Engine.h"
#include "Engine/LocalPlayer.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "Materials/MaterialInterface.h"
#include "UObject/ConstructorHelpers.h"
#include "EngineUtils.h"
#include "EnhancedInputComponent.h"
#include "EnhancedInputSubsystems.h"
#include "InputMappingContext.h"
#include "InputAction.h"
#include "InputModifiers.h"
#include "InputActionValue.h"

namespace
{
	constexpr double Gravity = 9.81;

	// Horizontal thrusters, "vectored" layout: one at each corner, turned 45 degrees. Four thrusters for three
	// motions (surge, sway, yaw) gives freedom to move in any direction and spare capacity: the classic
	// work-class arrangement. Positions in cm from the center, direction of positive thrust in degrees
	// (0 = forward, 90 = starboard).
	const FVector2D ThrusterPos[4] = { { 90.0, -60.0 }, { 90.0, 60.0 }, { -90.0, -60.0 }, { -90.0, 60.0 } };
	const double ThrusterAngleDeg[4] = { 45.0, -45.0, -45.0, 45.0 };

	/**
	 * Configuration matrix B: how much each thruster (columns) contributes to the vehicle's surge force,
	 * sway force and yaw moment (rows). Force = T * direction; moment = x * Fy - y * Fx (lever arm, in m).
	 */
	void ThrusterMatrix(double B[3][4])
	{
		for (int32 i = 0; i < 4; ++i)
		{
			const double A = FMath::DegreesToRadians(ThrusterAngleDeg[i]);
			const double Cx = FMath::Cos(A), Cy = FMath::Sin(A);
			B[0][i] = Cx;
			B[1][i] = Cy;
			B[2][i] = (ThrusterPos[i].X * Cy - ThrusterPos[i].Y * Cx) / 100.0;
		}
	}
}

ARovPawn::ARovPawn()
{
	PrimaryActorTick.bCanEverTick = true;
	PrimaryActorTick.TickGroup = TG_PrePhysics;	// forces must be in before this frame's physics step
	Tags.Add(MaritimeControl::DrivableTag);

	// Multiplayer: the server simulates the ROV and sends snapshots (UMaritimeNetSyncComponent); clients replay
	// them. Always relevant: only a few big vehicles, and the engine would otherwise stop sending an ROV that is
	// 300 m below the ship a player is looking from.
	bReplicates = true;
	SetReplicateMovement(false);
	bAlwaysRelevant = true;
	SetNetUpdateFrequency(60.0f);
	NetSync = CreateDefaultSubobject<UMaritimeNetSyncComponent>(TEXT("NetSync"));

	// Physics body: a box the size of the vehicle (2.5 x 1.7 x 1.9 m). Looks are separate (generated mesh or a
	// real model), so the physics never changes when the model does.
	RovBody = CreateDefaultSubobject<UBoxComponent>(TEXT("RovBody"));
	RovBody->SetBoxExtent(FVector(125.0, 85.0, 95.0));
	RovBody->SetCollisionProfileName(TEXT("PhysicsActor"));
	RovBody->SetSimulatePhysics(true);
	// Never asleep: a hovering ROV is nearly still, and a sleeping body creeps instead of answering small
	// thruster corrections (see AVesselPawn's hull for the story).
	RovBody->BodyInstance.SleepFamily = ESleepFamily::Custom;
	RovBody->BodyInstance.CustomSleepThresholdMultiplier = 0.0f;
	RootComponent = RovBody;

	RovMesh = CreateDefaultSubobject<UProceduralMeshComponent>(TEXT("RovMesh"));
	RovMesh->SetupAttachment(RovBody);
	RovMesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);

	ModelMesh = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("ModelMesh"));
	ModelMesh->SetupAttachment(RovBody);
	ModelMesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);

	static ConstructorHelpers::FObjectFinder<UMaterialInterface> Paint(TEXT("/Game/Materials/M_ShipPaint.M_ShipPaint"));
	if (Paint.Succeeded())
	{
		PaintMaterial = Paint.Object;
	}

	// Real model when it has been imported (MBARI's Doc Ricketts, CC BY 4.0, see CREDITS.txt). Without it the
	// generated model is used. FObjectFinder only logs a warning when the asset doesn't exist yet.
	static ConstructorHelpers::FObjectFinder<UStaticMesh> RealModel(TEXT("/Game/Models/DocRicketts/SM_DocRicketts.SM_DocRicketts"));
	if (RealModel.Succeeded())
	{
		ModelOverride = RealModel.Object;
		// The FBX was modelled facing +Z in a Y-up tool; after Unreal's axis conversion it faces +Y. Turn it
		// -90 degrees so its front (manipulators, cameras) points along +X, Unreal's forward.
		ModelOffset = FTransform(FRotator(0.0, -90.0, 0.0));
	}
	// Manipulator, mounted where the arm sits on the Doc Ricketts model (the arm's node in the FBX, in the
	// imported mesh's axes): front starboard corner at skid level, turned 72 deg so it folds along the frame.
	Manipulator = CreateDefaultSubobject<UManipulatorArmComponent>(TEXT("Manipulator"));
	Manipulator->SetupAttachment(ModelMesh);
	Manipulator->SetRelativeLocationAndRotation(FVector(96.85, 125.50, 7.95), FRotator(0.0, -72.2, 0.0));

	// Two LED floodlights at the front: below ~50-100 m there is almost no daylight left, the ROV brings its own.
	// Out on the corners and high on the frame, away from the camera: the water between the lamp and the camera's
	// view is what glows back (backscatter), so lamps are kept wide of the lens on real vehicles. Tilted down and
	// toed in a little so the two wide beams meet over the work area a few metres ahead (aimed outward, the space
	// right in front of the vehicle fell between the beams and stayed black).
	auto MakeLight = [this](const TCHAR* Name, double Side)
	{
		USpotLightComponent* Light = CreateDefaultSubobject<USpotLightComponent>(Name);
		Light->SetupAttachment(RovBody);
		Light->SetRelativeLocationAndRotation(FVector(126.0, Side * 65.0, 60.0), FRotator(-20.0, -Side * 3.0, 0.0));
		Light->SetIntensityUnits(ELightUnits::Candelas);
		Light->SetIntensity(LampCandela);
		Light->SetAttenuationRadius(LampRangeMeters * 100.0f);
		Light->SetInnerConeAngle(LampInnerConeDeg);	// half angles: hot centre, soft edge out to a ~64 deg beam
		Light->SetOuterConeAngle(LampOuterConeDeg);
		Light->SetUseTemperature(true);
		Light->SetTemperature(LampColorTemperature);
		Light->SetCastShadows(true);				// objects in the beam throw shadows
		Light->SetSourceRadius(8.0f);				// LED head ~16 cm: soft shadow edges
		return Light;
	};
	LightPort = MakeLight(TEXT("LightPort"), -1.0);
	LightStarboard = MakeLight(TEXT("LightStarboard"), 1.0);
	// The real model has four more lamp heads; OnConstruction puts all six where the model has them.
	LightMidPort = MakeLight(TEXT("LightMidPort"), -1.0);
	LightMidStarboard = MakeLight(TEXT("LightMidStarboard"), 1.0);
	LightTwinPort = MakeLight(TEXT("LightTwinPort"), -1.0);
	LightTwinStarboard = MakeLight(TEXT("LightTwinStarboard"), 1.0);

	// Navigation sensors. The sonar head sits on the front, tilted 10 deg down so its 20 deg fan covers from
	// straight ahead down to the seabed in front; the USBL transponder is just a beacon the ship pings.
	Sonar = CreateDefaultSubobject<UForwardSonarComponent>(TEXT("Sonar"));
	Sonar->SetupAttachment(RovBody);
	Sonar->SetRelativeLocationAndRotation(FVector(130.0, 0.0, 40.0), FRotator(-10.0, 0.0, 0.0));
	Usbl = CreateDefaultSubobject<UUsblComponent>(TEXT("Usbl"));

	// Bubbles and stirred-up silt (pictures only; see UpdateWaterEffects).
	Bubbles = CreateDefaultSubobject<UWaterParticlesComponent>(TEXT("Bubbles"));
	Bubbles->SetupAttachment(RovBody);
	Bubbles->Kind = EWaterParticleKind::Bubbles;
	Bubbles->MaxParticles = 1000;
	Silt = CreateDefaultSubobject<UWaterParticlesComponent>(TEXT("Silt"));
	Silt->SetupAttachment(RovBody);
	Silt->Kind = EWaterParticleKind::Silt;
	Silt->MaxParticles = 3000;
	Silt->Color = FLinearColor(0.34f, 0.30f, 0.22f);		// the sand-and-mud colour of the seabed
	Silt->Transmission = FLinearColor(0.22f, 0.19f, 0.13f);

	// Close chase camera. Collision test on so it doesn't go through the seabed.
	CameraArm = CreateDefaultSubobject<USpringArmComponent>(TEXT("CameraArm"));
	CameraArm->SetupAttachment(RovBody);
	CameraArm->TargetArmLength = 700.0f;
	CameraArm->SocketOffset = FVector(0, 0, 150);
	CameraArm->bUsePawnControlRotation = true;
	CameraArm->bEnableCameraLag = true;
	CameraArm->CameraLagSpeed = 6.0f;
	CameraArm->bDoCollisionTest = true;

	Camera = CreateDefaultSubobject<UCameraComponent>(TEXT("Camera"));
	Camera->SetupAttachment(CameraArm);
	Camera->SetAutoActivate(false);	// the pilot camera is the default view

	// Pilot camera on the front. A little lens character so it reads as a subsea video feed: dark corners
	// (vignette), sensor noise (film grain) and colour fringes at the edges (chromatic aberration).
	PilotCamera = CreateDefaultSubobject<UCameraComponent>(TEXT("PilotCamera"));
	PilotCamera->SetupAttachment(RovBody);
	PilotCamera->SetAutoActivate(true);
	PilotCamera->bUsePawnControlRotation = false;
	PilotCamera->SetFieldOfView(80.0f);
	// No vignette or colour fringes (they read as a bad lens, not as water); a little sensor noise only.
	PilotCamera->PostProcessSettings.bOverride_VignetteIntensity = true;
	PilotCamera->PostProcessSettings.VignetteIntensity = 0.0f;
	PilotCamera->PostProcessSettings.bOverride_FilmGrainIntensity = true;
	PilotCamera->PostProcessSettings.FilmGrainIntensity = 0.1f;

	// The main camera on its pan-and-tilt, low at the front between the manipulators (as on the real vehicle): the tilt
	// axle turns on the pan post; the camera hangs from the axle. Both meshes have their origin on the pivot, where the two
	// axes cross: (0, 117.1, 68.6) in the model's mesh axes (Tools/split_rov_camera.py). The pilot sees from the port at
	// the front of the housing, 34 cm ahead of the axle and 20 cm below it, so turning it swings the view the way the real
	// camera does instead of spinning in place.
	CameraPanMesh = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("CameraPanMesh"));
	CameraPanMesh->SetupAttachment(ModelMesh);
	CameraPanMesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	CameraPanMesh->SetRelativeLocation(FVector(0.0, 117.1, 68.6));
	CameraTiltMesh = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("CameraTiltMesh"));
	CameraTiltMesh->SetupAttachment(CameraPanMesh);
	CameraTiltMesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	static ConstructorHelpers::FObjectFinderOptional<UStaticMesh> PanMesh(TEXT("/Game/Models/DocRicketts/Camera/SM_Cam_Pan.SM_Cam_Pan"));
	static ConstructorHelpers::FObjectFinderOptional<UStaticMesh> TiltMesh(TEXT("/Game/Models/DocRicketts/Camera/SM_Cam_Tilt.SM_Cam_Tilt"));
	CameraPanMesh->SetStaticMesh(PanMesh.Get());
	CameraTiltMesh->SetStaticMesh(TiltMesh.Get());
	if (ModelOverride && PanMesh.Get() && TiltMesh.Get())
	{
		PilotCamera->SetupAttachment(CameraTiltMesh);
		PilotCamera->SetRelativeLocationAndRotation(FVector(0.0, 35.3, -20.1), FRotator(0.0, 90.0, 0.0));	// looks along the model's +Y
	}

	// Buoyancy only (lift). Drag, added mass and damping are done per axis in this class.
	Buoyancy = CreateDefaultSubobject<UHullBuoyancyComponent>(TEXT("Buoyancy"));
	Buoyancy->LinearDrag = 0.0f;
	Buoyancy->AngularDrag = 0.0f;
	Buoyancy->bDrawProbes = false;

	bUseControllerRotationYaw = false;
	bUseControllerRotationPitch = false;
	bUseControllerRotationRoll = false;

	// Pilot-aid tuning. Units: commands are -1..1 (fraction of full thrust); errors in deg, m.
	HeadingPID.Kp = 0.05f;  HeadingPID.Ki = 0.002f; HeadingPID.Kd = 0.03f;	// per deg, per deg/s
	DepthPID.Kp = 0.6f;     DepthPID.Ki = 0.03f;    DepthPID.Kd = 1.5f;     DepthPID.IntegralLimit = 20.0f;
	AltitudePID = DepthPID;
	StationSurgePID.Kp = 0.3f; StationSurgePID.Ki = 0.01f; StationSurgePID.Kd = 1.2f; StationSurgePID.IntegralLimit = 20.0f;
	StationSwayPID = StationSurgePID;
}

void ARovPawn::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);
	DOREPLIFETIME(ARovPawn, HomeVessel);
	DOREPLIFETIME(ARovPawn, TetherMaxLength);
	DOREPLIFETIME(ARovPawn, TetherOutM);
	DOREPLIFETIME(ARovPawn, TetherDragN);
	DOREPLIFETIME(ARovPawn, TetherPullN);
	DOREPLIFETIME(ARovPawn, bDocked);
	DOREPLIFETIME(ARovPawn, bDocking);
	DOREPLIFETIME(ARovPawn, bArcade);
	DOREPLIFETIME(ARovPawn, bAutoHeading);
	DOREPLIFETIME(ARovPawn, bAutoDepth);
	DOREPLIFETIME(ARovPawn, bAutoAltitude);
	DOREPLIFETIME(ARovPawn, bStationKeeping);
	DOREPLIFETIME(ARovPawn, TargetHeading);
	DOREPLIFETIME(ARovPawn, TargetDepth);
	DOREPLIFETIME(ARovPawn, TargetAltitude);
	DOREPLIFETIME(ARovPawn, HorizontalThrust);
	DOREPLIFETIME(ARovPawn, VerticalThrust);
	DOREPLIFETIME(ARovPawn, TetherTurns);
	DOREPLIFETIME(ARovPawn, bLightsOn);
	DOREPLIFETIME(ARovPawn, LightLevel);
	DOREPLIFETIME(ARovPawn, PilotGain);
	DOREPLIFETIME(ARovPawn, bArmMode);
}

void ARovPawn::OnConstruction(const FTransform& Transform)
{
	Super::OnConstruction(Transform);
	RovBody->SetMassOverrideInKg(NAME_None, MassKg, true);

	// Displaced volume so that lift = weight + net buoyancy when fully submerged: V = (m + net) / rho.
	Buoyancy->DisplacedVolume = (MassKg + NetBuoyancyKg) / 1025.0f;

	BuildRovMesh();
	const bool bUseModel = ModelOverride != nullptr;
	ModelMesh->SetStaticMesh(ModelOverride);
	ModelMesh->SetVisibility(bUseModel);
	RovMesh->SetVisibility(!bUseModel);
	Manipulator->SetVisibility(bUseModel, true);	// the arm meshes belong to the real model

	if (bUseModel && bFitBodyToModel)
	{
		// The model's bounding box as it will be shown (after ModelOffset's rotation and scale), in ROV axes.
		// The arm is a separate set of meshes now; its stowed pose counts as part of the vehicle.
		FBox MeshBox = ModelOverride->GetBoundingBox();
		if (Manipulator->BaseMesh)
		{
			MeshBox += Manipulator->GetStowedBounds().TransformBy(Manipulator->GetRelativeTransform());
		}
		const FBox ModelBox = MeshBox.TransformBy(FTransform(ModelOffset.GetRotation(), FVector::ZeroVector, ModelOffset.GetScale3D()));
		RovBody->SetBoxExtent(ModelBox.GetExtent());
		// Center the model on the body; ModelOffset's translation is an extra nudge on top.
		ModelMesh->SetRelativeTransform(FTransform(ModelOffset.GetRotation(),
			ModelOffset.GetTranslation() - ModelBox.GetCenter(), ModelOffset.GetScale3D()));
	}
	else
	{
		ModelMesh->SetRelativeTransform(ModelOffset);
	}

	// Lights and pilot camera on the front face of whatever size the body has now (the generated model), or where the
	// real model has them.
	const FVector Extent = RovBody->GetUnscaledBoxExtent();
	CameraPanMesh->SetVisibility(HasPanTilt());
	CameraTiltMesh->SetVisibility(HasPanTilt());
	if (!HasPanTilt())
	{
		PilotCamera->SetRelativeLocationAndRotation(FVector(Extent.X + 10.0, 0.0, -Extent.Z * 0.1), FRotator(CameraTilt, CameraPan, 0.0));
	}
	ApplyCameraPose();
	if (bUseModel)
	{
		// One lamp at each of the model's six lamp heads: the lens tip and the head's axis, measured on the model by
		// Tools/find_rov_lamps.py (mesh axes, cm; the model's front is +Y, its port side +X). The model's starboard middle
		// head is aimed steeply down (as modelled), the port one 25 deg down like the top pair.
		struct FHead { USpotLightComponent* Light; FVector Tip; FVector Axis; bool bShadows; };
		const FHead Heads[] = {
			{ LightPort, FVector(62.6, 160.1, 149.6), FVector(-0.07, 0.91, -0.42), true },
			{ LightStarboard, FVector(-62.6, 160.1, 149.6), FVector(0.07, 0.91, -0.42), true },
			{ LightMidPort, FVector(75.5, 165.0, 127.9), FVector(-0.12, 0.90, -0.42), true },
			{ LightMidStarboard, FVector(-75.3, 161.8, 122.8), FVector(0.13, 0.46, -0.88), true },
			// Right beside the camera's line of sight: their shadows fall behind what they light, out of view, so none.
			{ LightTwinPort, FVector(7.6, 147.5, 107.4), FVector(0.0, 1.0, 0.0), false },
			{ LightTwinStarboard, FVector(-7.6, 147.5, 107.4), FVector(0.0, 1.0, 0.0), false },
		};
		for (const FHead& H : Heads)
		{
			const FVector Axis = H.Axis.GetSafeNormal();
			H.Light->AttachToComponent(ModelMesh, FAttachmentTransformRules::KeepRelativeTransform);
			H.Light->SetRelativeLocationAndRotation(H.Tip + Axis * 3.0, Axis.Rotation());
			H.Light->SetCastShadows(H.bShadows);
		}
	}
	else
	{
		LightPort->SetRelativeLocation(FVector(Extent.X + 5.0, -Extent.Y * 0.75, Extent.Z * 0.65));
		LightStarboard->SetRelativeLocation(FVector(Extent.X + 5.0, Extent.Y * 0.75, Extent.Z * 0.65));
	}
	Sonar->SetRelativeLocation(FVector(Extent.X + 8.0, 0.0, Extent.Z * 0.45));
}

float ARovPawn::GetBodyHalfHeight() const
{
	return RovBody->GetUnscaledBoxExtent().Z;
}

void ARovPawn::BeginPlay()
{
	Super::BeginPlay();

	// Heavy frame and equipment at the bottom, light foam at the top: the center of gravity sits below the
	// center of buoyancy, so the ROV rights itself in roll and pitch without any thruster effort.
	RovBody->SetCenterOfMass(FVector(0.0, 0.0, -35.0));

	ComputeThrusterAllocation();

	// The water-column glow of the floodlights is drawn by the underwater post-process (AOceanSurface), which
	// needs to know where they are.
	if (UOceanSubsystem* Ocean = GetWorld()->GetSubsystem<UOceanSubsystem>())
	{
		for (const TPair<USpotLightComponent*, float>& Lamp : FittedLamps())
		{
			Ocean->RegisterWaterLight(Lamp.Key);	// the four nearest the camera light the water in view
		}
	}

	for (TActorIterator<ASeabed> It(GetWorld()); It; ++It)
	{
		Seabed = *It;
		break;
	}
	FxRandom.Initialize(int32(GetUniqueID() % 100000) + 4242);
}

void ARovPawn::ComputeThrusterAllocation()
{
	// Thrust allocation: given the force/moment the pilot (or autopilot) asks for, find the 4 thruster forces.
	// 4 unknowns, 3 equations: many solutions. The pseudo-inverse B^T (B B^T)^-1 picks the one with the least
	// total thruster effort. Real control systems add limits, thruster failures and power as constraints
	// (quadratic programming), but the idea is the same; DP systems on ships do exactly this too.
	double B[3][4];
	ThrusterMatrix(B);

	double M[3][3];
	for (int32 r = 0; r < 3; ++r)
	{
		for (int32 c = 0; c < 3; ++c)
		{
			M[r][c] = 0.0;
			for (int32 i = 0; i < 4; ++i)
			{
				M[r][c] += B[r][i] * B[c][i];
			}
		}
	}

	// 3x3 inverse by cofactors.
	const double Det =
		M[0][0] * (M[1][1] * M[2][2] - M[1][2] * M[2][1]) -
		M[0][1] * (M[1][0] * M[2][2] - M[1][2] * M[2][0]) +
		M[0][2] * (M[1][0] * M[2][1] - M[1][1] * M[2][0]);
	double Inv[3][3];
	Inv[0][0] = (M[1][1] * M[2][2] - M[1][2] * M[2][1]) / Det;
	Inv[0][1] = (M[0][2] * M[2][1] - M[0][1] * M[2][2]) / Det;
	Inv[0][2] = (M[0][1] * M[1][2] - M[0][2] * M[1][1]) / Det;
	Inv[1][0] = (M[1][2] * M[2][0] - M[1][0] * M[2][2]) / Det;
	Inv[1][1] = (M[0][0] * M[2][2] - M[0][2] * M[2][0]) / Det;
	Inv[1][2] = (M[0][2] * M[1][0] - M[0][0] * M[1][2]) / Det;
	Inv[2][0] = (M[1][0] * M[2][1] - M[1][1] * M[2][0]) / Det;
	Inv[2][1] = (M[0][1] * M[2][0] - M[0][0] * M[2][1]) / Det;
	Inv[2][2] = (M[0][0] * M[1][1] - M[0][1] * M[1][0]) / Det;

	for (int32 i = 0; i < 4; ++i)
	{
		for (int32 r = 0; r < 3; ++r)
		{
			Allocation[i][r] = 0.0;
			for (int32 k = 0; k < 3; ++k)
			{
				Allocation[i][r] += B[k][i] * Inv[k][r];
			}
		}
	}
}

void ARovPawn::BuildRovMesh()
{
	const FColor Foam(238, 190, 24), Frame(70, 74, 78), Black(20, 20, 20), Silver(176, 178, 182), Orange(230, 100, 20), Lens(240, 238, 220);
	FVesselMeshBuilder Mesh;
	auto Box = [&Mesh](const FVector& Center, const FVector& Size, const FColor& Color, const FRotator& Rotation = FRotator::ZeroRotator)
	{
		Mesh.AddBox(FTransform(Rotation, Center), Size, Color);
	};

	// Syntactic foam buoyancy block on top (hollow glass microspheres in resin: light but rated for deep
	// pressure), with the lift/docking latch the TMS grabs.
	Box(FVector(0, 0, 62), FVector(250, 170, 62), Foam);
	Box(FVector(0, 0, 94), FVector(200, 120, 4), Orange);
	Box(FVector(0, 0, 105), FVector(30, 30, 22), Black);

	// Open frame: corner posts, top rails, skids.
	for (const double SX : { -1.0, 1.0 })
	{
		for (const double SY : { -1.0, 1.0 })
		{
			Box(FVector(SX * 115, SY * 78, -30), FVector(8, 8, 130), Frame);
		}
		Box(FVector(SX * 115, 0, 28), FVector(8, 164, 8), Frame);
		Box(FVector(SX * 100, 0, -91), FVector(10, 164, 8), Frame);
	}
	for (const double SY : { -1.0, 1.0 })
	{
		Box(FVector(0, SY * 78, 28), FVector(240, 8, 8), Frame);
		Box(FVector(0, SY * 78, -91), FVector(250, 10, 8), Frame);
		Box(FVector(0, SY * 30, -45), FVector(120, 26, 26), Silver);		// electronics pressure housings
		Box(FVector(125, SY * 65, 25), FVector(10, 22, 12), Lens);			// LED lights
		Box(FVector(122, SY * 25, 5), FVector(18, 16, 16), Black);			// pan-and-tilt cameras
	}
	Box(FVector(-70, 0, -35), FVector(70, 60, 45), Frame);					// hydraulic power unit
	Box(FVector(124, 0, -20), FVector(22, 20, 20), Black);					// main HD camera

	// Thrusters: 4 horizontal at the corners turned 45 degrees (duct + motor pod), 3 vertical through the foam.
	for (int32 i = 0; i < 4; ++i)
	{
		const FVector Center(ThrusterPos[i].X, ThrusterPos[i].Y, -15.0);
		const FRotator Rot(0.0, ThrusterAngleDeg[i], 0.0);
		Box(Center, FVector(55, 36, 36), Black, Rot);
		Box(Center, FVector(18, 46, 46), Frame, Rot);
	}
	for (const FVector& P : { FVector(70, -45, 60), FVector(70, 45, 60), FVector(-80, 0, 60) })
	{
		Box(P, FVector(38, 38, 70), Black);
	}

	// Manipulators at the front, folded: 7-function arm to starboard (dexterous), 5-function grabber to port
	// (holds the ROV onto structures).
	for (const double SY : { -1.0, 1.0 })
	{
		Box(FVector(118, SY * 50, -55), FVector(22, 20, 22), Frame);
		Box(FVector(153, SY * 50, -62), FVector(70, 14, 14), Silver, FRotator(-15, 0, 0));
		Box(FVector(195, SY * 50, -80), FVector(50, 12, 12), Silver, FRotator(-45, 0, 0));
		Box(FVector(212, SY * 50, -98), FVector(16, 16, 8), Black);
	}

	Mesh.Finish();
	RovMesh->CreateMeshSection(0, Mesh.Vertices, Mesh.Triangles, Mesh.Normals, Mesh.UVs, Mesh.Colors, TArray<FProcMeshTangent>(), false);
	if (PaintMaterial)
	{
		RovMesh->SetMaterial(0, PaintMaterial);
	}
}

// --- Docking ------------------------------------------------------------------------------------------------

void ARovPawn::DockTo(USceneComponent* DockPoint, bool bInstant)
{
	if (!DockPoint)
	{
		return;
	}

	// Physics off: from now on the TMS carries the ROV. Collision off so it can't push the TMS or the ship.
	RovBody->SetSimulatePhysics(false);
	RovBody->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	bAutoHeading = bAutoDepth = bAutoAltitude = bStationKeeping = false;
	SurgeInput = SwayInput = HeaveInput = YawInput = 0.0f;
	for (float& T : HorizontalThrust) { T = 0.0f; }
	VerticalThrust = 0.0f;

	DockTarget = DockPoint;
	TetherAnchor.Reset();
	TetherPullN = 0.0f;
	DockStart = GetActorTransform();
	DockBlend = bInstant ? 1.0f : 0.0f;
	bDocking = true;
	UpdateDocking(0.0f);
}

void ARovPawn::UpdateDocking(float DeltaSeconds)
{
	if (!bDocking || !DockTarget.IsValid())
	{
		return;
	}

	// The TMS tether winch pulls the ROV the last meters into the docking latch (eased over 2 s).
	DockBlend = FMath::Min(DockBlend + DeltaSeconds / 2.0f, 1.0f);
	const FTransform Target = DockTarget->GetComponentTransform();
	const float Alpha = FMath::InterpEaseInOut(0.0f, 1.0f, DockBlend, 2.0f);
	FTransform Blended;
	Blended.Blend(DockStart, Target, Alpha);
	Blended.SetScale3D(FVector::OneVector);
	SetActorTransform(Blended);

	if (DockBlend >= 1.0f)
	{
		AttachToComponent(DockTarget.Get(), FAttachmentTransformRules::SnapToTargetNotIncludingScale);
		bDocking = false;
		bDocked = true;
	}
}

void ARovPawn::Undock(USceneComponent* InTetherAnchor, float TetherMaxLengthCm)
{
	DetachFromActor(FDetachmentTransformRules::KeepWorldTransform);
	bDocked = false;
	bDocking = false;

	RovBody->SetCollisionEnabled(ECollisionEnabled::QueryAndPhysics);
	RovBody->SetSimulatePhysics(!bArcade);	// arcade: the direct mover flies it
	ArcadeVelocity = FVector::ZeroVector;
	RovBody->SetMassOverrideInKg(NAME_None, MassKg, true);
	RovBody->SetCenterOfMass(FVector(0.0, 0.0, -35.0));
	RovBody->SetPhysicsLinearVelocity(FVector::ZeroVector);
	RovBody->SetPhysicsAngularVelocityInRadians(FVector::ZeroVector);

	TetherAnchor = InTetherAnchor;
	TetherMaxLength = TetherMaxLengthCm;
	PrevTetherMaxLength = TetherMaxLengthCm;
	TetherTurns = 0.0f;
}

void ARovPawn::EngageDepthHold()
{
	bAutoDepth = true;
	bAutoAltitude = false;
	MarkAutoEngaged(true);
	TargetDepth = GetDepthM();
	DepthPID.Reset();
	USimRecorderSubsystem::Event(this, TEXT("rov"), TEXT("AutoDepth"), FString::Printf(TEXT("on %.1f m (at release)"), TargetDepth));
}

// --- Flight ---------------------------------------------------------------------------------------------------

void ARovPawn::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);

	// A co-pilot who left the arm station (or lost the connection) with a switch held: stop the arm.
	if (HasAuthority() && CoPilotUntil > 0.0 && !HasCoPilot())
	{
		CoPilotUntil = 0.0;
		for (int32 J = 0; J < 5; ++J)
		{
			Manipulator->SetJointCommand(static_cast<EArmJoint>(J), 0.0f);
		}
		Manipulator->SetJawCommand(0.0f);
	}

	if (IsLocallyControlled())
	{
		SendPilotInput(DeltaSeconds);	// the pilot is at this machine: hand the sticks to whoever simulates
	}
	ApplyLamps();

	if (!HasAuthority())
	{
		// A client's copy: NetSync moves the body; the arm takes the pose sent along with the snapshots.
		const TArray<float>& Pose = NetSync->GetExtras();
		if (Pose.Num() >= 6)
		{
			const float Angles[5] = { Pose[0], Pose[1], Pose[2], Pose[3], Pose[4] };
			Manipulator->ApplyNetPose(Angles, Pose[5]);
		}
	}
	else
	{
		if (bDocking)
		{
			UpdateDocking(DeltaSeconds);
		}
		else if (bArcade && !bDocked)
		{
			UpdateArcade(DeltaSeconds);
		}
		else if (!bDocked && RovBody->IsSimulatingPhysics())
		{
			// Gain scales the pilot's stick authority (fine work at 25-50 %, transit at 100 %); the autopilot is not scaled.
			float Surge = SurgeInput * PilotGain, Sway = SwayInput * PilotGain, Heave = HeaveInput * PilotGain, Yaw = YawInput * PilotGain;
			UpdateAutopilot(DeltaSeconds, Surge, Sway, Heave, Yaw);
			ApplyThrustersAndHydrodynamics(DeltaSeconds, Surge, Sway, Heave, Yaw);
			ApplyTetherLimit();
			ApplyTetherDrag();
			TetherTurns += FMath::RadiansToDegrees(RovBody->GetPhysicsAngularVelocityInRadians().Z) * DeltaSeconds / 360.0f;
		}
		TetherOutM = TetherAnchor.IsValid() ? (GetActorLocation() - TetherAnchor->GetComponentLocation()).Size() / 100.0f : 0.0f;
		NetSync->SetExtras({ Manipulator->GetJointAngle(EArmJoint::Slew), Manipulator->GetJointAngle(EArmJoint::Shoulder),
			Manipulator->GetJointAngle(EArmJoint::Elbow), Manipulator->GetJointAngle(EArmJoint::WristPitch),
			Manipulator->GetJointAngle(EArmJoint::WristRotate), Manipulator->GetJawOpeningCm() });
	}

	UpdateWaterEffects(DeltaSeconds);

	if (IsLocallyControlled())
	{
		ShowReadouts();
	}
}

int32 ARovPawn::GetBubbleCount() const
{
	return Bubbles ? Bubbles->GetLiveCount() : 0;
}

int32 ARovPawn::GetSiltCount() const
{
	return Silt ? Silt->GetLiveCount() : 0;
}

void ARovPawn::UpdateWaterEffects(float DeltaSeconds)
{
	// Pictures only: every machine that draws works them out from the replicated pose and thruster outputs.
	if (GetNetMode() == NM_DedicatedServer || !Bubbles || !Silt || DeltaSeconds <= 0.0f)
	{
		return;
	}
	UOceanSubsystem* Ocean = GetWorld()->GetSubsystem<UOceanSubsystem>();
	if (!Ocean)
	{
		return;
	}
	const float Dt = FMath::Min(DeltaSeconds, 0.1f);
	const FTransform Xf = GetActorTransform();
	const FVector At = GetActorLocation();
	const FVector Vel = GetVelocity();
	const FVector Ext = RovBody->GetUnscaledBoxExtent();
	const double SeaLevel = Ocean->GetSeaLevel();

	// 1) The splash zone. Air trapped in the frame, the thruster ducts and the gaps around the foam comes out in a burst
	// when the vehicle goes under, then keeps trickling from the top for half a minute or so (seen on every launch). How
	// much depends on how long it was out: hanging in the waves, each dip lets out only what got back in.
	const bool bInWater = At.Z < Ocean->GetWaterHeight(At);
	if (!bInWater)
	{
		FxTimeInAir += Dt;
		FxAirLeft = 0.0f;
	}
	else if (bFxWaterKnown && !bFxWasInWater)
	{
		const float Air = FMath::Clamp(FxTimeInAir / 20.0f, 0.1f, 1.0f);
		const int32 Burst = FMath::RoundToInt(240.0f * Air);
		for (int32 i = 0; i < Burst; ++i)
		{
			const FVector Local(FxRandom.FRandRange(-Ext.X, Ext.X), FxRandom.FRandRange(-Ext.Y, Ext.Y), FxRandom.FRandRange(-Ext.Z, Ext.Z));
			const float D = 0.3f * FMath::Square(FxRandom.FRandRange(1.0f, 3.0f));	// 0.3-2.7 cm: many small, a few big
			Bubbles->Emit(Xf.TransformPosition(Local), Vel * 0.3 + FxRandom.VRand() * 25.0, D, 60.0f);
		}
		FxAirLeft = FMath::Max(FxAirLeft, Air);
		FxTimeInAir = 0.0f;
	}
	bFxWasInWater = bInWater;
	bFxWaterKnown = true;
	if (bInWater && FxAirLeft > 0.01f)
	{
		FxAirLeft *= FMath::Exp(-Dt / 20.0f);	// a frame keeps venting for a minute or so
		FxAirCarry = FMath::Min(FxAirCarry + 80.0f * FxAirLeft * Dt, 40.0f);
		for (; FxAirCarry >= 1.0f; FxAirCarry -= 1.0f)
		{
			const FVector Local(FxRandom.FRandRange(-0.9, 0.9) * Ext.X, FxRandom.FRandRange(-0.9, 0.9) * Ext.Y, FxRandom.FRandRange(0.5, 1.0) * Ext.Z);
			const float D = 0.2f * FMath::Square(FxRandom.FRandRange(1.0f, 2.5f));	// 0.2-1.25 cm
			Bubbles->Emit(Xf.TransformPosition(Local), Vel * 0.5 + FVector(0.0, 0.0, 10.0), D, 60.0f);
		}
	}

	// 2) The thruster jets. Momentum theory: a thruster pushing T newtons throws the water out of its duct (~30 cm across,
	// 0.07 m^2) at v = sqrt(T / (rho * A)): ~5-6 m/s at full power. The jets also push the bubbles and silt around.
	float Horizontal[4];
	float VerticalEach = 0.0f;
	GetThrusterOutputs(Horizontal, VerticalEach);
	TArray<FWaterJet> Jets;
	const bool bSeabed = Seabed.IsValid();
	auto Jet = [&](int32 Index, const FVector& LocalCenter, const FVector& LocalAxis, double HalfLength, float ThrustN, float MaxN)
	{
		if (FMath::Abs(ThrustN) < 5.0f || MaxN <= 0.0f)
		{
			return;
		}
		const FVector Dir = Xf.TransformVectorNoScale(LocalAxis * (ThrustN > 0.0f ? -1.0 : 1.0));	// the water goes the other way
		const FVector Exit = Xf.TransformPosition(LocalCenter) + Dir * HalfLength;
		const double Surface = Exit.Z > SeaLevel - 800.0 ? Ocean->GetWaterHeight(Exit) : SeaLevel;
		if (Exit.Z >= Surface)
		{
			return;	// spinning in the air
		}
		const float Speed = FMath::Sqrt(FMath::Abs(ThrustN) / (1025.0f * 0.07f));
		Jets.Add({ Exit, Dir, Speed });
		const float Power = FMath::Abs(ThrustN) / MaxN;

		// a) Near the surface a hard-working thruster sucks air down (ventilation): a plume of fine bubbles in its wash.
		const double Below = (Surface - Exit.Z) / 100.0;
		if (Below < 1.5 && Power > 0.2f)
		{
			float& Carry = FxCarry[Index][0];
			Carry = FMath::Min(Carry + 180.0f * (Power - 0.2f) * float(1.0 - Below / 1.5) * Dt, 30.0f);
			for (; Carry >= 1.0f; Carry -= 1.0f)
			{
				const float D = 0.15f * FMath::Square(FxRandom.FRandRange(1.0f, 2.3f));	// 0.15-0.8 cm
				Bubbles->Emit(Exit + FxRandom.VRand() * 8.0, Dir * (Speed * 100.0f * FxRandom.FRandRange(0.4f, 0.8f)) + Vel, D, 30.0f);
			}
		}

		// b) Near the bottom the jet scours the silt. Where its edge (spreading ~11 degrees each side) meets the seabed its
		// speed has dropped as 1/distance past ~1.8 m; fine silt starts moving at ~0.25 m/s, and more of it the faster the
		// water. Lifting off the bottom on the verticals is what silts out a real ROV's camera.
		if (!bSeabed)
		{
			return;
		}
		const double FloorHere = SeaLevel - Seabed->GetDepthAt(FVector2D(Exit)) * 100.0;
		const double H = (Exit.Z - FloorHere) / 100.0;	// m above the bottom
		const double Reach = -Dir.Z + 0.2;
		if (H <= 0.0 || H > 12.0 || Reach <= 0.05)
		{
			return;
		}
		const double X = FMath::Max((H - 0.15) / Reach, 0.0);	// m along the jet to where it touches the bottom
		const double U = Speed * FMath::Min(1.0, 1.8 / FMath::Max(X, 0.01));
		if (U <= 0.25)
		{
			return;
		}
		const FVector Hit = Exit + Dir * (X * 100.0);
		const double HitFloor = SeaLevel - Seabed->GetDepthAt(FVector2D(Hit)) * 100.0;
		const double Spread = (0.15 + 0.2 * X) * 100.0;	// cm
		const FVector Flat(Dir.X, Dir.Y, 0.0);
		float& Carry = FxCarry[Index][1];
		Carry = FMath::Min(Carry + float(6.0 * FMath::Pow(U - 0.25, 1.5)) * Dt, 40.0f);
		for (; Carry >= 1.0f; Carry -= 1.0f)
		{
			const float Angle = FxRandom.FRandRange(0.0f, UE_TWO_PI);
			const FVector Out(FMath::Cos(Angle), FMath::Sin(Angle), 0.0);
			const double R = Spread * FMath::Sqrt(FxRandom.FRand());
			const FVector Where(Hit.X + Out.X * R, Hit.Y + Out.Y * R, HitFloor + FxRandom.FRandRange(2.0f, 15.0f));
			// The jet turns along the bottom and throws the silt outward and up.
			const FVector V = (Out * FxRandom.FRandRange(0.3f, 0.7f) + FVector(0.0, 0.0, FxRandom.FRandRange(0.15f, 0.45f)) + Flat * 0.3) * (U * 100.0);
			const float D = 0.5f * FMath::Square(FxRandom.FRandRange(1.0f, 2.4f));	// 0.5-2.9 cm specks
			Silt->Emit(Where, V, D, FxRandom.FRandRange(15.0f, 45.0f), HitFloor);
		}
	};
	for (int32 i = 0; i < 4; ++i)
	{
		const double A = FMath::DegreesToRadians(ThrusterAngleDeg[i]);
		Jet(i, FVector(ThrusterPos[i].X, ThrusterPos[i].Y, -15.0), FVector(FMath::Cos(A), FMath::Sin(A), 0.0), 27.0, Horizontal[i], HorizontalThrusterKN * 1000.0f);
	}
	const FVector VerticalAt[3] = { FVector(70.0, -45.0, 60.0), FVector(70.0, 45.0, 60.0), FVector(-80.0, 0.0, 60.0) };
	for (int32 i = 0; i < 3; ++i)
	{
		// The vertical ducts run through the foam: the water leaves at the top (centre + 35 cm) or, through the frame, at
		// the bottom (centre - 145 cm, at the skids).
		Jet(4 + i, VerticalAt[i], FVector::UpVector, VerticalEach > 0.0f ? 145.0 : 35.0, VerticalEach, VerticalThrusterKN * 1000.0f);
	}
	Bubbles->SetJets(Jets);
	Silt->SetJets(Jets);
}

void ARovPawn::UpdateAutopilot(float DeltaSeconds, float& Surge, float& Sway, float& Heave, float& Yaw)
{
	const FQuat Rotation = RovBody->GetComponentQuat();
	// Velocity over the seabed (what a DVL measures), m/s, in world and in the ROV's own axes.
	const FVector Velocity = RovBody->GetPhysicsLinearVelocity() / 100.0;
	const FVector BodyVelocity = Rotation.UnrotateVector(Velocity);

	if (bAutoHeading)
	{
		// Same as the ship autopilot: shortest way round, derivative from the gyro's turn rate.
		const float Error = FMath::FindDeltaAngleDegrees(GetHeadingDeg(), TargetHeading);
		const float YawRate = FMath::RadiansToDegrees(RovBody->GetPhysicsAngularVelocityInRadians().Z);
		Yaw += HeadingPID.Update(Error, -YawRate, DeltaSeconds);
	}

	if (bAutoDepth)
	{
		// Error positive when too deep -> command up. Depth grows as the ROV goes down, so d(error)/dt = -Vz.
		Heave += DepthPID.Update(GetDepthM() - TargetDepth, -Velocity.Z, DeltaSeconds);
	}
	else if (bAutoAltitude)
	{
		// Follows the seabed at a fixed height (altimeter): error positive when too low -> command up.
		Heave += AltitudePID.Update(TargetAltitude - GetAltitudeM(), -Velocity.Z, DeltaSeconds);
	}

	if (bStationKeeping)
	{
		// Position error measured in the ROV's own axes: one PID drives the surge thrusters, one the sway.
		const FVector2D ErrorWorld = (StationTarget - FVector2D(GetActorLocation())) / 100.0;
		const FVector ErrorBody = Rotation.UnrotateVector(FVector(ErrorWorld, 0.0));
		Surge += StationSurgePID.Update(ErrorBody.X, -BodyVelocity.X, DeltaSeconds);
		Sway += StationSwayPID.Update(ErrorBody.Y, -BodyVelocity.Y, DeltaSeconds);
	}

	Surge = FMath::Clamp(Surge, -1.0f, 1.0f);
	Sway = FMath::Clamp(Sway, -1.0f, 1.0f);
	Heave = FMath::Clamp(Heave, -1.0f, 1.0f);
	Yaw = FMath::Clamp(Yaw, -1.0f, 1.0f);
}

void ARovPawn::ApplyThrustersAndHydrodynamics(float DeltaSeconds, float Surge, float Sway, float Heave, float Yaw)
{
	const FQuat Rotation = RovBody->GetComponentQuat();
	const double Wet = Buoyancy->GetSubmergedFraction();	// thrusters and water drag only work in water

	// --- Thrusters ---------------------------------------------------------------------------------------------
	double B[3][4];
	ThrusterMatrix(B);
	const double Tmax = HorizontalThrusterKN * 1000.0;

	// Largest force/moment the 4 thrusters can make on each axis, to turn -1..1 commands into newtons.
	double MaxTau[3] = { 0.0, 0.0, 0.0 };
	for (int32 r = 0; r < 3; ++r)
	{
		for (int32 i = 0; i < 4; ++i)
		{
			MaxTau[r] += FMath::Abs(B[r][i]) * Tmax;
		}
	}
	const double Tau[3] = { Surge * MaxTau[0], Sway * MaxTau[1], Yaw * MaxTau[2] };

	double Command[4];
	double Peak = 0.0;
	for (int32 i = 0; i < 4; ++i)
	{
		Command[i] = Allocation[i][0] * Tau[0] + Allocation[i][1] * Tau[1] + Allocation[i][2] * Tau[2];
		Peak = FMath::Max(Peak, FMath::Abs(Command[i]));
	}
	// If any thruster would exceed its maximum, scale them all down together: the direction of the push is
	// kept, only its size shrinks (clipping each one separately would push the ROV the wrong way).
	const double Scale = Peak > Tmax ? Tmax / Peak : 1.0;

	// Thrusters don't respond instantly: first-order lag towards the command.
	const float Lag = 1.0f - FMath::Exp(-DeltaSeconds / ThrusterTimeConstant);
	double Actual[3] = { 0.0, 0.0, 0.0 };
	for (int32 i = 0; i < 4; ++i)
	{
		HorizontalThrust[i] += (float(Command[i] * Scale) - HorizontalThrust[i]) * Lag;
		for (int32 r = 0; r < 3; ++r)
		{
			Actual[r] += B[r][i] * HorizontalThrust[i];
		}
	}
	VerticalThrust += (Heave * VerticalThrusterKN * 1000.0f - VerticalThrust) * Lag;

	// --- Hydrodynamics (ROV axes, SI units) ---------------------------------------------------------------------
	// Speed through the water: subtract the wave orbital velocity (strong near the surface, gone at depth).
	FVector WaterVelocity = FVector::ZeroVector;
	if (const UOceanSubsystem* Ocean = GetWorld()->GetSubsystem<UOceanSubsystem>())
	{
		WaterVelocity = Ocean->GetWaterVelocity(GetActorLocation(), Ocean->GetOceanTime());
	}
	const FVector Rel = Rotation.UnrotateVector(RovBody->GetPhysicsLinearVelocity() - WaterVelocity) / 100.0;
	const FVector Omega = Rotation.UnrotateVector(RovBody->GetPhysicsAngularVelocityInRadians());

	FVector Force(
		Actual[0] - DragKN.X * 1000.0 * Rel.X * FMath::Abs(Rel.X),
		Actual[1] - DragKN.Y * 1000.0 * Rel.Y * FMath::Abs(Rel.Y),
		3.0 * VerticalThrust - DragKN.Z * 1000.0 * Rel.Z * FMath::Abs(Rel.Z));
	Force *= Wet;
	// Added mass: divide each axis by (1 + fraction), as on the ships.
	Force.X /= 1.0 + AddedMass.X;
	Force.Y /= 1.0 + AddedMass.Y;
	Force.Z /= 1.0 + AddedMass.Z;
	RovBody->AddForce(Rotation.RotateVector(Force) * 100.0);	// N -> kg*cm/s^2

	const double YawMoment = (Actual[2] - YawDragKNm * 1000.0 * Omega.Z * FMath::Abs(Omega.Z)) / (1.0 + AddedInertiaYaw);
	const FVector Moment(
		-RollPitchDampingKNm * 1000.0 * Omega.X,
		-RollPitchDampingKNm * 1000.0 * Omega.Y,
		YawMoment);
	RovBody->AddTorqueInRadians(Rotation.RotateVector(Moment * Wet) * 10000.0);	// N*m -> kg*cm^2/s^2
}

void ARovPawn::ApplyTetherLimit()
{
	if (!TetherAnchor.IsValid())
	{
		return;
	}

	// The tether can't be paid out beyond its length: past it, it pulls the ROV back, like a stiff spring with a damper
	// (an armoured cable stretches a little and loses energy doing it). The damper works on how fast the cable is being
	// stretched: the ROV moving out minus the winch paying out. It used to act only while the ROV moved out, so on the way
	// back the spring returned all its energy and the ROV bounced on the end of the cable like on a rubber band. A cable
	// can only pull: the total force never pushes.
	const double Dt = FMath::Max(double(GetWorld()->GetDeltaSeconds()), 1.0e-3);
	const double LimitRate = PrevTetherMaxLength > 0.0f ? (TetherMaxLength - PrevTetherMaxLength) / Dt / 100.0 : 0.0;	// m/s, + = paying out
	PrevTetherMaxLength = TetherMaxLength;
	TetherPullN = 0.0f;
	const FVector Offset = GetActorLocation() - TetherAnchor->GetComponentLocation();
	const double Distance = Offset.Size();
	if (Distance > TetherMaxLength)
	{
		const FVector Dir = Offset / Distance;
		const double OverM = (Distance - TetherMaxLength) / 100.0;
		const double StretchRate = (RovBody->GetPhysicsLinearVelocity() | Dir) / 100.0 - LimitRate;	// m/s
		// 120 kN/m: the ROV hanging in air (47 kN) stretches it 0.4 m. Damping near critical for the ROV plus the water it
		// carries along (~7 t): 2 * sqrt(120000 * 7000) = 58 kN s/m.
		const double PullN = FMath::Max(0.0, 120000.0 * OverM + 50000.0 * StretchRate);
		TetherPullN = float(PullN);
		RovBody->AddForce(-Dir * PullN * 100.0);
	}
}

void ARovPawn::ApplyTetherDrag()
{
	// The current pushes on every metre of cable between the surface (or the TMS) and the ROV: Morison drag on a
	// cylinder, 0.5 * rho * Cd * D * |Un| * Un per metre, using only the flow ACROSS the cable (Un; flow along it
	// barely pulls). The ROV end carries its share: for a line hinged at the top, each piece's force times its
	// distance along the cable from the top, divided by the length.
	// The pieces are the simulated cable's own (UMarineCableComponent, the one the LARS draws): a bight bowed out by the
	// current, or trailing behind the ROV, catches the flow where it really is. The flow is taken relative to the cable,
	// so dragging the cable through the water pulls back too (a fast-moving ROV feels its umbilical). Without that shape
	// (a ROV with no simulated cable) the cable is taken as the straight line to the anchor, as long as it was paid out.
	TetherDragN = 0.0f;
	const UOceanSubsystem* Ocean = GetWorld()->GetSubsystem<UOceanSubsystem>();
	if (!TetherAnchor.IsValid() || !Ocean)
	{
		return;
	}
	const double Time = Ocean->GetOceanTime();
	TArray<FVector> Points;
	TArray<FVector> PointVelocities;
	float LineDiameterMm = TetherDiameterMm;
	const ALarsSystem* Lars = FindLars();
	if (Lars && Lars->GetRovLineShape(Points, PointVelocities, LineDiameterMm))
	{
		double Total = 0.0;
		for (int32 i = 0; i + 1 < Points.Num(); ++i)
		{
			Total += FVector::Dist(Points[i], Points[i + 1]);
		}
		if (Total < 100.0)
		{
			return;
		}
		const double PerSpeed2PerM = 0.5 * 1025.0 * TetherDragCoefficient * (LineDiameterMm / 1000.0);	// N per (m/s)^2 per metre
		FVector Force = FVector::ZeroVector;	// N
		double S = 0.0;							// cm along the cable from the top
		for (int32 i = 0; i + 1 < Points.Num(); ++i)
		{
			const FVector Seg = Points[i + 1] - Points[i];
			const double SegCm = Seg.Size();
			const double Mid = S + 0.5 * SegCm;
			S += SegCm;
			const FVector P = 0.5 * (Points[i] + Points[i + 1]);
			if (SegCm < 1.0e-3 || P.Z > Ocean->GetSeaLevel())
			{
				continue;	// in the air above the waves: no current
			}
			const FVector Along = Seg / SegCm;
			const FVector Flow = (Ocean->GetCurrentVelocity(P, Time) - 0.5 * (PointVelocities[i] + PointVelocities[i + 1])) / 100.0;	// m/s, relative
			const FVector Across = Flow - Along * FVector::DotProduct(Flow, Along);
			Force += Across * (PerSpeed2PerM * (SegCm / 100.0) * Across.Size() * (Mid / Total));
		}
		RovBody->AddForce(Force * 100.0);	// N -> kg*cm/s^2
		TetherDragN = Force.Size();
		return;
	}
	const FVector Top = TetherAnchor->GetComponentLocation();
	const FVector Bottom = GetActorLocation();
	const double DistanceM = (Bottom - Top).Size() / 100.0;
	if (DistanceM < 1.0)
	{
		return;
	}
	const FVector Along = (Bottom - Top) / (DistanceM * 100.0);
	const double LengthM = FMath::Max(DistanceM, double(TetherMaxLength) / 100.0 - 0.5);
	constexpr int32 Pieces = 12;
	const double PieceM = LengthM / Pieces;
	const double PerSpeed2 = 0.5 * 1025.0 * TetherDragCoefficient * (TetherDiameterMm / 1000.0) * PieceM;	// N per (m/s)^2

	FVector Force = FVector::ZeroVector;	// N
	for (int32 i = 0; i < Pieces; ++i)
	{
		const double S = (i + 0.5) / Pieces;
		const FVector P = Top + (Bottom - Top) * S;
		if (P.Z > Ocean->GetSeaLevel())
		{
			continue;	// in the air above the waves: no current
		}
		const FVector Flow = Ocean->GetCurrentVelocity(P, Time) / 100.0;	// m/s
		const FVector Across = Flow - Along * FVector::DotProduct(Flow, Along);
		Force += Across * (PerSpeed2 * Across.Size() * S);
	}
	RovBody->AddForce(Force * 100.0);	// N -> kg*cm/s^2
	TetherDragN = Force.Size();
}

// --- Sensors --------------------------------------------------------------------------------------------------

float ARovPawn::GetDepthM() const
{
	// Depth sensor = water pressure: depth below the sea surface.
	const UOceanSubsystem* Ocean = GetWorld()->GetSubsystem<UOceanSubsystem>();
	const double SeaLevel = Ocean ? Ocean->GetSeaLevel() : 0.0;
	return (SeaLevel - GetActorLocation().Z) / 100.0;
}

float ARovPawn::GetAltitudeM() const
{
	// Altimeter = small sonar looking down: distance from the skids to the seabed.
	if (!Seabed.IsValid())
	{
		return -1.0f;
	}
	const UOceanSubsystem* Ocean = GetWorld()->GetSubsystem<UOceanSubsystem>();
	const double SeaLevel = Ocean ? Ocean->GetSeaLevel() : 0.0;
	const FVector Location = GetActorLocation();
	const double FloorZ = SeaLevel - Seabed->GetDepthAt(FVector2D(Location)) * 100.0;
	return (Location.Z - RovBody->GetUnscaledBoxExtent().Z - FloorZ) / 100.0;
}

float ARovPawn::GetHeadingDeg() const
{
	return FMath::Fmod(GetActorRotation().Yaw + 360.0f, 360.0f);
}

ALarsSystem* ARovPawn::FindLars() const
{
	// The LARS that carries THIS ROV (a second ROV launched from another vessel has none here).
	for (TActorIterator<ALarsSystem> It(GetWorld()); It; ++It)
	{
		if (It->GetRov() == this)
		{
			return *It;
		}
	}
	return nullptr;
}

// --- Readouts -------------------------------------------------------------------------------------------------

void ARovPawn::Notify(const FString& Message)
{
	if (IsLocallyControlled())
	{
		if (GEngine)
		{
			UMaritimeHudSubsystem::Line(this, 1099, 5.0f, FColor::Yellow, Message);
		}
	}
	else if (HasAuthority() && Cast<APlayerController>(GetController()))
	{
		ClientNotify(Message);	// the pilot is on another machine: show it there
	}
}

void ARovPawn::ClientNotify_Implementation(const FString& Message)
{
	if (GEngine)
	{
		UMaritimeHudSubsystem::Line(this, 1099, 5.0f, FColor::Yellow, Message);
	}
}

void ARovPawn::ShowReadouts() const
{
	if (!GEngine)
	{
		return;
	}
	const FColor Info(140, 220, 255);
	auto On = [](bool b) { return b ? TEXT("ON ") : TEXT("off"); };

	const FVector BodyVelocity = GetActorRotation().UnrotateVector(GetVelocity()) / 100.0;
	const FRotator R = GetActorRotation();

	UMaritimeHudSubsystem::Line(this, 1009, 0.0f, FColor::Silver,
		TEXT("W/S fwd  Q/E side  Space/C up-down  A/D turn | H heading  J depth  K altitude  G hold | L release / call recovery (in the ring)  F lights  [ ] dimmer  -/= gain  M arm work  V camera  Tab next  Insert free cam  I hud"));
	const FString LampText = bLightsOn
		? FString::Printf(TEXT("%d/8  %d lamps, %.0f cd top pair, %.0f K"), LightLevel, FittedLamps().Num(), LampCandela * LightLevel / 8.0f, LampColorTemperature)
		: FString(TEXT("off"));
	UMaritimeHudSubsystem::Line(this, 1013, 0.0f, bArmMode ? FColor::Orange : Info, FString::Printf(
		TEXT("CONTROL   %s   gain %3.0f %%   lamps %s"),
		bArmMode ? TEXT("ARM WORK (sticks run the manipulator, vehicle on station keeping)") : TEXT("FLY"),
		PilotGain * 100.0f, *LampText));
	UMaritimeHudSubsystem::Line(this, 1012, 0.0f, FColor::Silver,
		TEXT("ARM  Left/Right swing  Up/Down shoulder  PgUp/PgDn elbow  Home/End wrist  R/T rotate  Z open  X close  B stow"));
	UMaritimeHudSubsystem::Line(this, 1011, 0.0f, Info, FString::Printf(
		TEXT("ARM       swing %+4.0f  shoulder %+4.0f  elbow %+4.0f  wrist %+4.0f  rotate %+4.0f deg  jaw %4.1f cm%s"),
		Manipulator->GetJointAngle(EArmJoint::Slew), Manipulator->GetJointAngle(EArmJoint::Shoulder),
		Manipulator->GetJointAngle(EArmJoint::Elbow), Manipulator->GetJointAngle(EArmJoint::WristPitch),
		FMath::UnwindDegrees(Manipulator->GetJointAngle(EArmJoint::WristRotate)), Manipulator->GetJawOpeningCm(),
		Manipulator->IsStowing() ? TEXT("   STOWING") : (Manipulator->IsStowed() ? TEXT("   (stowed)") : TEXT(""))));
	const FString ViewText = View == ERovView::Chase ? FString(TEXT("third person (mouse orbits)"))
		: View == ERovView::Jaw ? FString(TEXT("JAW camera (on the wrist, turns with it)"))
		: FString::Printf(TEXT("pilot  pan %+4.0f  tilt %+4.0f deg (mouse)"), CameraPan, CameraTilt);
	UMaritimeHudSubsystem::Line(this, 1010, 0.0f, FColor::Silver, TEXT("CAMERA    ") + ViewText + TEXT("   V: next camera   F: lights ")
		+ (bLightsOn ? TEXT("ON") : TEXT("off")));

	const ALarsSystem* HomeLars = FindLars();
	if (HomeLars)
	{
		UMaritimeHudSubsystem::Line(this, 1008, 0.0f, Info, TEXT("LARS      ") + HomeLars->GetStateText());
	}
	// A LARS without a TMS (the Gunnerus) holds the ROV itself in its docking head and recovers it on the umbilical.
	const bool bTms = !HomeLars || HomeLars->bUseTms;
	if (bDocked || bDocking)
	{
		UMaritimeHudSubsystem::Line(this, 1007, 0.0f, FColor::Orange, bTms
			? TEXT("DOCKED IN TMS  -  press L to launch (the TMS must be at working depth)")
			: TEXT("IN THE DOCKING HEAD  -  press L to release (once the LARS has lowered it into the water)"));
	}
	else
	{
		UMaritimeHudSubsystem::Line(this, 1007, 0.0f, Info, HomeVessel
			? FString::Printf(TEXT("TETHER    %5.1f / %.0f m   turns %+.1f   drag %4.0f N   (%s)"), TetherOutM, TetherMaxLength / 100.0f, TetherTurns, TetherDragN,
				bTms ? TEXT("L near the TMS to dock") : TEXT("recovery: arm stowed (B), into the ring under the A-frame, then L"))
			: FString::Printf(TEXT("TETHER    free-flying (launched from another vessel)   turns %+.1f"), TetherTurns));
	}
	// Navigation sensors (their pictures are on the nav display, bottom right).
	UMaritimeHudSubsystem::Line(this, 1016, 0.0f, Info, FString::Printf(TEXT("SONAR     range %.0f m   %s   (N: nav display   , . : range)"), Sonar->RangeM, *Sonar->GetAheadText()));
	UMaritimeHudSubsystem::Line(this, 1015, 0.0f, Usbl->GetFixAge() < 5.0f ? Info : FColor::Orange, Usbl->HasFix() && Usbl->GetStatus().IsEmpty()
		? FString::Printf(TEXT("USBL      slant %.1f m   bearing %03.0f   depth %.1f m   fix %.1f s ago (+-%.1f m)"), Usbl->GetLastFix().SlantRangeM,
			Usbl->GetLastFix().BearingDeg, Usbl->GetLastFix().DepthM, Usbl->GetFixAge(), Usbl->GetExpectedErrorM())
		: TEXT("USBL      no fix: ") + (Usbl->GetStatus().IsEmpty() ? FString(TEXT("waiting for the first reply")) : Usbl->GetStatus()));
	if (const UOceanSubsystem* Ocean = GetWorld()->GetSubsystem<UOceanSubsystem>())
	{
		// Current where the ROV is (what its DVL would read as drift when holding still), as reported: speed and
		// the direction it flows toward.
		const FVector Flow = Ocean->GetCurrentVelocity(GetActorLocation(), Ocean->GetOceanTime());
		const float Kn = Flow.Size2D() / 51.444f;
		UMaritimeHudSubsystem::Line(this, 1014, 0.0f, Info, Kn < 0.05f ? FString(TEXT("CURRENT   slack (< 0.05 kn)"))
			: FString::Printf(TEXT("CURRENT   %.2f kn  toward %03.0f deg"), Kn, FMath::Fmod(FMath::RadiansToDegrees(FMath::Atan2(Flow.Y, Flow.X)) + 360.0f, 360.0f)));
	}
	UMaritimeHudSubsystem::Line(this, 1006, 0.0f, Info, FString::Printf(TEXT("AUTO      HDG %s  DEPTH %s  ALT %s  HOLD %s"),
		On(bAutoHeading), On(bAutoDepth), On(bAutoAltitude), On(bStationKeeping)));
	UMaritimeHudSubsystem::Line(this, 1005, 0.0f, Info, FString::Printf(TEXT("THRUST    H %+4.0f %+4.0f %+4.0f %+4.0f   V %+4.0f   (%% of max)"),
		HorizontalThrust[0] / (HorizontalThrusterKN * 10.0f), HorizontalThrust[1] / (HorizontalThrusterKN * 10.0f),
		HorizontalThrust[2] / (HorizontalThrusterKN * 10.0f), HorizontalThrust[3] / (HorizontalThrusterKN * 10.0f),
		VerticalThrust / (VerticalThrusterKN * 10.0f)));
	UMaritimeHudSubsystem::Line(this, 1004, 0.0f, Info, FString::Printf(TEXT("DVL       fwd %+.2f  side %+.2f  vert %+.2f m/s"),
		BodyVelocity.X, BodyVelocity.Y, GetVelocity().Z / 100.0f));
	UMaritimeHudSubsystem::Line(this, 1003, 0.0f, Info, FString::Printf(TEXT("ATTITUDE  pitch %+5.1f  roll %+5.1f deg"), R.Pitch, R.Roll));
	UMaritimeHudSubsystem::Line(this, 1002, 0.0f, Info, FString::Printf(TEXT("HEADING   %05.1f deg (gyro)"), GetHeadingDeg()));
	UMaritimeHudSubsystem::Line(this, 1001, 0.0f, Info, FString::Printf(TEXT("DEPTH     %6.1f m      ALTITUDE %6.1f m"), GetDepthM(), GetAltitudeM()));
	UMaritimeHudSubsystem::Line(this, 1000, 0.0f, bArcade ? FColor::Orange : FColor::White, bArcade
		? TEXT("ROV  -  ARCADE MODE (no physics, P to go back to the real simulation)")
		: TEXT("ROV  -  work-class (4 t)      P: arcade mode"));
}

// --- Input ----------------------------------------------------------------------------------------------------

void ARovPawn::BuildInput()
{
	if (InputContext)
	{
		return;
	}
	// Created in code to keep it in one place; production projects keep IA_/IMC_ assets so keys can be remapped.
	// A real ROV console uses two joysticks (surge/yaw on one, sway/heave on the other) plus buttons.
	InputContext = NewObject<UInputMappingContext>(this, TEXT("IMC_Rov"));

	// Make an action, map its key (and a second, negated key for axes) and keep it alive in InputActions.
	auto Action = [this](const TCHAR* Name, EInputActionValueType Type, const FKey& Key, const FKey& NegativeKey = EKeys::Invalid)
	{
		UInputAction* A = NewObject<UInputAction>(this, Name);
		A->ValueType = Type;
		if (Key.IsValid())
		{
			InputContext->MapKey(A, Key);
		}
		if (NegativeKey.IsValid())
		{
			FEnhancedActionKeyMapping& Mapping = InputContext->MapKey(A, NegativeKey);
			Mapping.Modifiers.Add(NewObject<UInputModifierNegate>(this));
		}
		InputActions.Add(A);
	};

	// The order matters: SetupPlayerInputComponent binds by index.
	Action(TEXT("IA_RovSurge"), EInputActionValueType::Axis1D, EKeys::W, EKeys::S);			// 0
	Action(TEXT("IA_RovSway"), EInputActionValueType::Axis1D, EKeys::E, EKeys::Q);			// 1
	Action(TEXT("IA_RovHeave"), EInputActionValueType::Axis1D, EKeys::SpaceBar, EKeys::C);	// 2
	Action(TEXT("IA_RovYaw"), EInputActionValueType::Axis1D, EKeys::D, EKeys::A);			// 3
	Action(TEXT("IA_RovLook"), EInputActionValueType::Axis2D, EKeys::Mouse2D);				// 4
	Action(TEXT("IA_RovAutoHeading"), EInputActionValueType::Boolean, EKeys::H);			// 5
	Action(TEXT("IA_RovAutoDepth"), EInputActionValueType::Boolean, EKeys::J);				// 6
	Action(TEXT("IA_RovAutoAltitude"), EInputActionValueType::Boolean, EKeys::K);			// 7
	Action(TEXT("IA_RovStationKeep"), EInputActionValueType::Boolean, EKeys::G);			// 8
	Action(TEXT("IA_RovLaunchDock"), EInputActionValueType::Boolean, EKeys::L);				// 9
	Action(TEXT("IA_RovLights"), EInputActionValueType::Boolean, EKeys::F);					// 10
	Action(TEXT("IA_RovNext"), EInputActionValueType::Boolean, EKeys::Tab);					// 11
	Action(TEXT("IA_RovCamera"), EInputActionValueType::Boolean, EKeys::V);					// 12
	Action(TEXT("IA_RovFreeCamera"), EInputActionValueType::Boolean, EKeys::Insert);			// 13
	// Manipulator, one key pair per function, as on a rate-control switch box. + is the first key.
	Action(TEXT("IA_ArmSlew"), EInputActionValueType::Axis1D, EKeys::Right, EKeys::Left);		// 14 swing to starboard / port
	Action(TEXT("IA_ArmShoulder"), EInputActionValueType::Axis1D, EKeys::Down, EKeys::Up);		// 15 lower (reach out) / raise
	Action(TEXT("IA_ArmElbow"), EInputActionValueType::Axis1D, EKeys::PageUp, EKeys::PageDown);	// 16 unfold / fold
	Action(TEXT("IA_ArmWrist"), EInputActionValueType::Axis1D, EKeys::Home, EKeys::End);		// 17 tip forward / back
	Action(TEXT("IA_ArmRotate"), EInputActionValueType::Axis1D, EKeys::T, EKeys::R);			// 18 rotate the jaw
	Action(TEXT("IA_ArmJaw"), EInputActionValueType::Axis1D, EKeys::Z, EKeys::X);				// 19 open / close
	Action(TEXT("IA_ArmStow"), EInputActionValueType::Boolean, EKeys::B);					// 20
	Action(TEXT("IA_RovGainUp"), EInputActionValueType::Boolean, EKeys::Equals);			// 21
	Action(TEXT("IA_RovGainDown"), EInputActionValueType::Boolean, EKeys::Hyphen);			// 22
	Action(TEXT("IA_RovLightsUp"), EInputActionValueType::Boolean, EKeys::RightBracket);	// 23
	Action(TEXT("IA_RovLightsDown"), EInputActionValueType::Boolean, EKeys::LeftBracket);	// 24
	Action(TEXT("IA_RovCamTilt"), EInputActionValueType::Axis1D, EKeys::Invalid);			// 25 gamepad only (mouse tilts)
	Action(TEXT("IA_RovCamPan"), EInputActionValueType::Axis1D, EKeys::Invalid);			// 26
	Action(TEXT("IA_RovCamCenter"), EInputActionValueType::Boolean, EKeys::MiddleMouseButton);	// 27
	Action(TEXT("IA_RovArmMode"), EInputActionValueType::Boolean, EKeys::M);				// 28
	Action(TEXT("IA_RovThrottle"), EInputActionValueType::Axis1D, EKeys::Invalid);			// 29 flight-stick throttle
	Action(TEXT("IA_RovArcade"), EInputActionValueType::Boolean, EKeys::P);					// 30 arcade mode

	BuildGamepadContexts();
}

void ARovPawn::BuildGamepadContexts()
{
	// Gamepad layout after the ArduSub / BlueROV default (the most widely used ROV gamepad mapping): left stick =
	// forward/back + sideways, right stick = up/down + turn; auto functions on the face buttons, camera tilt on
	// the bumpers, gain and light dimmer on the D-pad. Work-class consoles separate flying from arm work; on the
	// gamepad the View button switches the sticks between the two (like the mode layers of Greensea/VideoRay).
	// Flight stick / HOTAS (Microsoft GameInput): stick = forward/sideways, twist = turn, throttle = up/down.
	GamepadFlyContext = NewObject<UInputMappingContext>(this, TEXT("IMC_RovGamepadFly"));
	GamepadArmContext = NewObject<UInputMappingContext>(this, TEXT("IMC_RovGamepadArm"));
	auto A = [this](int32 Index) { return InputActions[Index].Get(); };

	// Sticks: a dead zone (they never rest exactly at 0) and an exponential curve (fine control near the centre,
	// full thrust at the ends), the usual "expo" of RC and ROV controllers.
	auto Stick = [this](UInputMappingContext* Context, UInputAction* Action, const FKey& InKey, bool bNegate)
	{
		FEnhancedActionKeyMapping& Mapping = Context->MapKey(Action, InKey);
		UInputModifierDeadZone* DeadZone = NewObject<UInputModifierDeadZone>(this);
		DeadZone->LowerThreshold = 0.08f;
		DeadZone->Type = EDeadZoneType::Axial;
		Mapping.Modifiers.Add(DeadZone);
		UInputModifierResponseCurveExponential* Expo = NewObject<UInputModifierResponseCurveExponential>(this);
		Expo->CurveExponent = FVector(1.8f, 1.8f, 1.0f);
		Mapping.Modifiers.Add(Expo);
		if (bNegate)
		{
			Mapping.Modifiers.Add(NewObject<UInputModifierNegate>(this));
		}
	};
	auto Key = [this](UInputMappingContext* Context, UInputAction* Action, const FKey& InKey, bool bNegate = false)
	{
		FEnhancedActionKeyMapping& Mapping = Context->MapKey(Action, InKey);
		if (bNegate)
		{
			Mapping.Modifiers.Add(NewObject<UInputModifierNegate>(this));
		}
	};
	// GameInput keys exist only when that plugin is loaded; FKey by name keeps this module free of it.
	const FKey StickPitch(TEXT("FlightStick_Pitch")), StickRoll(TEXT("FlightStick_Roll")), StickTwist(TEXT("FlightStick_Yaw"));
	const FKey StickThrottle(TEXT("FlightStick_Throttle")), StickFire1(TEXT("GameInput_FlightStick_FirePrimary"));
	const FKey StickFire2(TEXT("GameInput_FlightStick_FireSecondary")), StickMenu(TEXT("GameInput_FlightStick_Menu"));
	const FKey StickView(TEXT("GameInput_FlightStick_View"));

	// Buttons that mean the same in both modes go in the base context.
	Key(InputContext, A(8), EKeys::Gamepad_FaceButton_Bottom);	// A: station keeping (hold position)
	Key(InputContext, A(7), EKeys::Gamepad_FaceButton_Right);	// B: auto altitude
	Key(InputContext, A(6), EKeys::Gamepad_FaceButton_Left);	// X: auto depth
	Key(InputContext, A(5), EKeys::Gamepad_FaceButton_Top);		// Y: auto heading
	Key(InputContext, A(12), EKeys::Gamepad_Special_Right);		// Menu: next camera
	Key(InputContext, A(28), EKeys::Gamepad_Special_Left);		// View: fly / arm work
	Key(InputContext, A(9), EKeys::Gamepad_LeftThumbstick);		// left stick click: launch / dock
	Key(InputContext, A(27), EKeys::Gamepad_RightThumbstick);	// right stick click: centre the camera
	Key(InputContext, A(23), EKeys::Gamepad_DPad_Right);		// lights brighter
	Key(InputContext, A(24), EKeys::Gamepad_DPad_Left);			// lights dimmer
	Key(InputContext, A(12), StickMenu);
	Key(InputContext, A(28), StickView);
	Key(InputContext, A(29), StickThrottle);					// routed to heave or elbow by mode

	// Flying.
	Stick(GamepadFlyContext, A(0), EKeys::Gamepad_LeftY, false);	// surge
	Stick(GamepadFlyContext, A(1), EKeys::Gamepad_LeftX, false);	// sway
	Stick(GamepadFlyContext, A(2), EKeys::Gamepad_RightY, bInvertGamepadVertical);	// heave
	Stick(GamepadFlyContext, A(3), EKeys::Gamepad_RightX, false);	// yaw
	Key(GamepadFlyContext, A(25), EKeys::Gamepad_RightShoulder);	// camera tilt up
	Key(GamepadFlyContext, A(25), EKeys::Gamepad_LeftShoulder, true);
	Key(GamepadFlyContext, A(26), EKeys::Gamepad_RightTriggerAxis);	// camera pan right
	Key(GamepadFlyContext, A(26), EKeys::Gamepad_LeftTriggerAxis, true);
	Key(GamepadFlyContext, A(21), EKeys::Gamepad_DPad_Up);			// gain up
	Key(GamepadFlyContext, A(22), EKeys::Gamepad_DPad_Down);		// gain down
	Stick(GamepadFlyContext, A(0), StickPitch, bInvertFlightStickPitch);
	Stick(GamepadFlyContext, A(1), StickRoll, false);
	Stick(GamepadFlyContext, A(3), StickTwist, false);
	Key(GamepadFlyContext, A(8), StickFire1);						// trigger: station keeping
	Key(GamepadFlyContext, A(6), StickFire2);						// second button: auto depth

	// Arm work: rate control, one stick direction per joint, as on a rate-controller switch box.
	Stick(GamepadArmContext, A(14), EKeys::Gamepad_LeftX, false);	// swing
	Stick(GamepadArmContext, A(15), EKeys::Gamepad_LeftY, true);	// shoulder: push up = raise
	Stick(GamepadArmContext, A(16), EKeys::Gamepad_RightY, false);	// elbow: push up = unfold
	Stick(GamepadArmContext, A(18), EKeys::Gamepad_RightX, false);	// wrist rotate
	Key(GamepadArmContext, A(17), EKeys::Gamepad_RightShoulder);	// wrist tips forward
	Key(GamepadArmContext, A(17), EKeys::Gamepad_LeftShoulder, true);
	Key(GamepadArmContext, A(19), EKeys::Gamepad_LeftTriggerAxis);	// jaw open
	Key(GamepadArmContext, A(19), EKeys::Gamepad_RightTriggerAxis, true);	// squeeze to close
	Key(GamepadArmContext, A(20), EKeys::Gamepad_DPad_Down);		// stow
	Stick(GamepadArmContext, A(15), StickPitch, !bInvertFlightStickPitch);	// push forward = reach out
	Stick(GamepadArmContext, A(14), StickRoll, false);
	Stick(GamepadArmContext, A(18), StickTwist, false);
	Key(GamepadArmContext, A(19), StickFire1, true);				// trigger: close
	Key(GamepadArmContext, A(19), StickFire2);						// second button: open
}

void ARovPawn::SetupPlayerInputComponent(UInputComponent* PlayerInputComponent)
{
	Super::SetupPlayerInputComponent(PlayerInputComponent);
	BuildInput();

	UEnhancedInputComponent* Input = Cast<UEnhancedInputComponent>(PlayerInputComponent);
	if (!Input)
	{
		return;
	}

	if (const APlayerController* PC = Cast<APlayerController>(GetController()))
	{
		if (UEnhancedInputLocalPlayerSubsystem* Subsystem = ULocalPlayer::GetSubsystem<UEnhancedInputLocalPlayerSubsystem>(PC->GetLocalPlayer()))
		{
			Subsystem->AddMappingContext(InputContext, 0);
		}
	}
	SetGamepadContexts(true);

	// Indices as created in BuildInput.
	auto A = [this](int32 Index) { return InputActions[Index].Get(); };
	Input->BindAction(A(0), ETriggerEvent::Triggered, this, &ARovPawn::OnSurge);
	Input->BindAction(A(0), ETriggerEvent::Completed, this, &ARovPawn::OnSurgeReleased);
	Input->BindAction(A(1), ETriggerEvent::Triggered, this, &ARovPawn::OnSway);
	Input->BindAction(A(1), ETriggerEvent::Completed, this, &ARovPawn::OnSwayReleased);
	Input->BindAction(A(2), ETriggerEvent::Triggered, this, &ARovPawn::OnHeave);
	Input->BindAction(A(2), ETriggerEvent::Completed, this, &ARovPawn::OnHeaveReleased);
	Input->BindAction(A(3), ETriggerEvent::Triggered, this, &ARovPawn::OnYaw);
	Input->BindAction(A(3), ETriggerEvent::Completed, this, &ARovPawn::OnYawReleased);
	Input->BindAction(A(4), ETriggerEvent::Triggered, this, &ARovPawn::OnLook);
	Input->BindAction(A(5), ETriggerEvent::Started, this, &ARovPawn::OnToggleHeading);
	Input->BindAction(A(6), ETriggerEvent::Started, this, &ARovPawn::OnToggleDepth);
	Input->BindAction(A(7), ETriggerEvent::Started, this, &ARovPawn::OnToggleAltitude);
	Input->BindAction(A(8), ETriggerEvent::Started, this, &ARovPawn::OnToggleStation);
	Input->BindAction(A(9), ETriggerEvent::Started, this, &ARovPawn::OnLaunchOrDock);
	Input->BindAction(A(10), ETriggerEvent::Started, this, &ARovPawn::OnToggleLights);
	Input->BindAction(A(11), ETriggerEvent::Started, this, &ARovPawn::OnNextVehicle);
	Input->BindAction(A(12), ETriggerEvent::Started, this, &ARovPawn::OnToggleCamera);
	Input->BindAction(A(13), ETriggerEvent::Started, this, &ARovPawn::OnFreeCamera);

	// Arm: held key = joint moves, released = joint stops (Completed fires when the key is let go).
	const EArmJoint ArmJoints[] = { EArmJoint::Slew, EArmJoint::Shoulder, EArmJoint::Elbow, EArmJoint::WristPitch, EArmJoint::WristRotate };
	for (int32 i = 0; i < UE_ARRAY_COUNT(ArmJoints); ++i)
	{
		Input->BindActionValueLambda(A(14 + i), ETriggerEvent::Triggered, [this, i](const FInputActionValue& V) { LocalArm[i] = V.Get<float>(); });
		Input->BindActionValueLambda(A(14 + i), ETriggerEvent::Completed, [this, i](const FInputActionValue&) { LocalArm[i] = 0.0f; });
	}
	Input->BindActionValueLambda(A(19), ETriggerEvent::Triggered, [this](const FInputActionValue& V) { LocalJaw = V.Get<float>(); });
	Input->BindActionValueLambda(A(19), ETriggerEvent::Completed, [this](const FInputActionValue&) { LocalJaw = 0.0f; });
	Input->BindAction(A(20), ETriggerEvent::Started, this, &ARovPawn::OnArmStow);
	Input->BindActionValueLambda(A(21), ETriggerEvent::Started, [this](const FInputActionValue&) { RequestAction(ERovAction::GainUp); });
	Input->BindActionValueLambda(A(22), ETriggerEvent::Started, [this](const FInputActionValue&) { RequestAction(ERovAction::GainDown); });
	Input->BindActionValueLambda(A(23), ETriggerEvent::Started, [this](const FInputActionValue&) { RequestAction(ERovAction::LightsUp); });
	Input->BindActionValueLambda(A(24), ETriggerEvent::Started, [this](const FInputActionValue&) { RequestAction(ERovAction::LightsDown); });
	Input->BindAction(A(25), ETriggerEvent::Triggered, this, &ARovPawn::OnCameraTilt);
	Input->BindAction(A(26), ETriggerEvent::Triggered, this, &ARovPawn::OnCameraPan);
	Input->BindAction(A(27), ETriggerEvent::Started, this, &ARovPawn::OnCameraCenter);
	Input->BindAction(A(28), ETriggerEvent::Started, this, &ARovPawn::OnToggleArmMode);
	Input->BindActionValueLambda(A(29), ETriggerEvent::Triggered, [this](const FInputActionValue& V) { OnThrottle(V.Get<float>()); });
	Input->BindActionValueLambda(A(29), ETriggerEvent::Completed, [this](const FInputActionValue&) { OnThrottle(0.0f); });
	Input->BindAction(A(30), ETriggerEvent::Started, this, &ARovPawn::OnToggleArcade);
}

void ARovPawn::OnSurge(const FInputActionValue& Value) { LocalSurge = Value.Get<float>(); }
void ARovPawn::OnSway(const FInputActionValue& Value) { LocalSway = Value.Get<float>(); }
void ARovPawn::OnHeave(const FInputActionValue& Value) { LocalHeave = Value.Get<float>(); }
void ARovPawn::OnYaw(const FInputActionValue& Value) { LocalYaw = Value.Get<float>(); }

void ARovPawn::SetLocalPilotAxes(float Surge, float Sway, float Heave, float Yaw)
{
	LocalSurge = Surge;
	LocalSway = Sway;
	LocalHeave = Heave;
	LocalYaw = Yaw;
}

void ARovPawn::SetLocalArmCommand(int32 Joint, float Command)
{
	if (Joint >= 0 && Joint < 5)
	{
		LocalArm[Joint] = Command;
	}
}

void ARovPawn::SendPilotInput(float DeltaSeconds)
{
	FRovPilotInput In;
	In.Surge = FRovPilotInput::Pack(LocalSurge);
	In.Sway = FRovPilotInput::Pack(LocalSway);
	In.Heave = FRovPilotInput::Pack(LocalHeave);
	In.Yaw = FRovPilotInput::Pack(LocalYaw);
	for (int32 i = 0; i < 5; ++i)
	{
		In.Arm[i] = FRovPilotInput::Pack(LocalArm[i]);
	}
	In.Jaw = FRovPilotInput::Pack(LocalJaw);

	if (HasAuthority())
	{
		ApplyPilotInput(In);	// single player or the host: no network in between
		return;
	}
	// Client: send when the sticks change (at most 30 times a second), and every 0.25 s anyway in case a packet
	// was lost (unreliable messages are fast but not guaranteed).
	InputSendTimer += DeltaSeconds;
	const bool bChanged = !(In == LastSentInput);
	if ((bChanged && InputSendTimer >= 1.0f / 30.0f) || InputSendTimer >= 0.25f)
	{
		ServerPilotInput(In);
		LastSentInput = In;
		InputSendTimer = 0.0f;
	}
}

void ARovPawn::ServerPilotInput_Implementation(const FRovPilotInput& In)
{
	ApplyPilotInput(In);
}

void ARovPawn::ApplyPilotInput(const FRovPilotInput& In)
{
	SurgeInput = FRovPilotInput::Unpack(In.Surge);
	SwayInput = FRovPilotInput::Unpack(In.Sway);
	HeaveInput = FRovPilotInput::Unpack(In.Heave);
	YawInput = FRovPilotInput::Unpack(In.Yaw);

	// Touching a stick takes over from the matching auto function ("pilot override"), as on real ROV consoles. Not in
	// the first half second after an auto function is switched on: a pilot presses J while still letting go of C, and
	// that last instant of stick used to switch the depth hold straight off again, unnoticed, so the ROV floated away
	// (the playtest robot's one-hour run caught it twice in 30 scenarios).
	const UWorld* World = GetWorld();
	const bool bJustEngaged = World && World->GetTimeSeconds() - AutoEngagedAt < 0.5;
	if (!bJustEngaged && bStationKeeping && (FMath::Abs(SurgeInput) > 0.1f || FMath::Abs(SwayInput) > 0.1f))
	{
		bStationKeeping = false;
		Notify(TEXT("Station keeping off (pilot override)"));
		USimRecorderSubsystem::Event(this, TEXT("rov"), TEXT("StationKeeping"), TEXT("off (pilot override)"));
	}
	if (!bJustEngaged && (bAutoDepth || bAutoAltitude) && FMath::Abs(HeaveInput) > 0.1f)
	{
		bAutoDepth = bAutoAltitude = false;
		Notify(TEXT("Auto depth/altitude off (pilot override)"));
		USimRecorderSubsystem::Event(this, TEXT("rov"), TEXT("AutoDepth"), TEXT("off (pilot override)"));
	}
	if (!bJustEngaged && bAutoHeading && FMath::Abs(YawInput) > 0.1f)
	{
		bAutoHeading = false;
		Notify(TEXT("Auto heading off (pilot override)"));
		USimRecorderSubsystem::Event(this, TEXT("rov"), TEXT("AutoHeading"), TEXT("off (pilot override)"));
	}

	if (HasCoPilot())
	{
		return;	// the arm belongs to the co-pilot's station
	}
	const EArmJoint Joints[5] = { EArmJoint::Slew, EArmJoint::Shoulder, EArmJoint::Elbow, EArmJoint::WristPitch, EArmJoint::WristRotate };
	for (int32 i = 0; i < 5; ++i)
	{
		Manipulator->SetJointCommand(Joints[i], FRovPilotInput::Unpack(In.Arm[i]));
	}
	Manipulator->SetJawCommand(FRovPilotInput::Unpack(In.Jaw));
}

bool ARovPawn::HasCoPilot() const
{
	return GetWorld() && GetWorld()->GetTimeSeconds() < CoPilotUntil;
}

void ARovPawn::ApplyCoPilotInput(const FRovPilotInput& In)
{
	CoPilotUntil = GetWorld()->GetTimeSeconds() + 0.6;	// the station repeats its commands 4 times a second
	const EArmJoint Joints[5] = { EArmJoint::Slew, EArmJoint::Shoulder, EArmJoint::Elbow, EArmJoint::WristPitch, EArmJoint::WristRotate };
	for (int32 i = 0; i < 5; ++i)
	{
		Manipulator->SetJointCommand(Joints[i], FRovPilotInput::Unpack(In.Arm[i]));
	}
	Manipulator->SetJawCommand(FRovPilotInput::Unpack(In.Jaw));
}

void ARovPawn::ShowJawView(bool bJaw)
{
	SetView(bJaw && Manipulator->GetJawCamera() ? ERovView::Jaw : ERovView::Pilot);
}

void ARovPawn::RequestAction(ERovAction Action)
{
	if (Action == ERovAction::ToggleArmMode)
	{
		// The sticks change meaning: let go of everything at once on this machine.
		SetLocalPilotAxes(0.0f, 0.0f, 0.0f, 0.0f);
		for (float& C : LocalArm) { C = 0.0f; }
		LocalJaw = 0.0f;
	}
	if (HasAuthority())
	{
		DoAction(Action);
	}
	else
	{
		ServerAction(Action);
	}
}

void ARovPawn::ServerAction_Implementation(ERovAction Action)
{
	DoAction(Action);
}

void ARovPawn::DoAction(ERovAction Action)
{
	switch (Action)
	{
	case ERovAction::ToggleHeading:
		bAutoHeading = !bAutoHeading;
		MarkAutoEngaged(bAutoHeading);
		TargetHeading = GetHeadingDeg();
		HeadingPID.Reset();
		USimRecorderSubsystem::Event(this, TEXT("rov"), TEXT("AutoHeading"), bAutoHeading ? FString::Printf(TEXT("on %.1f deg"), TargetHeading) : FString(TEXT("off")));
		break;
	case ERovAction::ToggleDepth:
		bAutoDepth = !bAutoDepth;
		MarkAutoEngaged(bAutoDepth);
		bAutoAltitude = false;	// both drive the vertical thrusters: only one at a time
		TargetDepth = GetDepthM();
		DepthPID.Reset();
		USimRecorderSubsystem::Event(this, TEXT("rov"), TEXT("AutoDepth"), bAutoDepth ? FString::Printf(TEXT("on %.1f m"), TargetDepth) : FString(TEXT("off")));
		break;
	case ERovAction::ToggleAltitude:
		if (!Seabed.IsValid())
		{
			Notify(TEXT("Auto altitude needs the seabed (no altimeter reading)"));
			break;
		}
		bAutoAltitude = !bAutoAltitude;
		MarkAutoEngaged(bAutoAltitude);
		bAutoDepth = false;
		TargetAltitude = GetAltitudeM();
		AltitudePID.Reset();
		USimRecorderSubsystem::Event(this, TEXT("rov"), TEXT("AutoAltitude"), bAutoAltitude ? FString::Printf(TEXT("on %.1f m"), TargetAltitude) : FString(TEXT("off")));
		break;
	case ERovAction::ToggleStation:
		bStationKeeping = !bStationKeeping;
		MarkAutoEngaged(bStationKeeping);
		StationTarget = FVector2D(GetActorLocation());
		USimRecorderSubsystem::Event(this, TEXT("rov"), TEXT("StationKeeping"), bStationKeeping ? TEXT("on") : TEXT("off"));
		StationSurgePID.Reset();
		StationSwayPID.Reset();
		break;
	case ERovAction::LaunchOrDock:
		LaunchOrDock();
		break;
	case ERovAction::ToggleLights:
		bLightsOn = !bLightsOn;
		break;
	case ERovAction::LightsUp:
		OnLightsStep(1);
		break;
	case ERovAction::LightsDown:
		OnLightsStep(-1);
		break;
	case ERovAction::GainUp:
		OnGainStep(0.25f);
		break;
	case ERovAction::GainDown:
		OnGainStep(-0.25f);
		break;
	case ERovAction::ToggleArmMode:
		ToggleArmMode();
		break;
	case ERovAction::ToggleArcade:
		SetArcade(!bArcade);
		Notify(bArcade ? TEXT("ARCADE: no physics, fast, clear water, quick arm and LARS (P: back to the real simulation)")
			: TEXT("REALISTIC: full physics again"));
		USimRecorderSubsystem::Event(this, TEXT("rov"), TEXT("Arcade"), bArcade ? TEXT("on") : TEXT("off"));
		break;
	case ERovAction::ArmStow:
		Manipulator->Stow();
		Notify(TEXT("Manipulator: stowing"));
		USimRecorderSubsystem::Event(this, TEXT("rov"), TEXT("ArmStow"), TEXT("requested"));
		break;
	}
}

void ARovPawn::OnRep_ArmMode()
{
	if (IsLocallyControlled())
	{
		SetGamepadContexts(true);	// the sticks now drive the other set (vehicle or arm)
	}
}

void ARovPawn::OnLook(const FInputActionValue& Value)
{
	const FVector2D Look = Value.Get<FVector2D>();
	if (View == ERovView::Jaw)
	{
		return;	// fixed to the wrist
	}
	if (View == ERovView::Chase)
	{
		AddControllerYawInput(Look.X);
		AddControllerPitchInput(-Look.Y);
		return;
	}
	// Pan-and-tilt unit: limited travel, as on the real hardware. 2.5 deg per mouse unit = the same feel as the chase
	// and ship cameras (the player controller's yaw/pitch scale); it was 0.3, and the playtest robot measured 300 px of
	// mouse for 6 deg of pan against 52 deg on the other cameras.
	constexpr float DegPerUnit = 2.5f;
	CameraPan += Look.X * DegPerUnit;
	CameraTilt += Look.Y * DegPerUnit;
	ApplyCameraPose();	// clamps to the head's end stops
}

void ARovPawn::OnToggleCamera(const FInputActionValue& Value)
{
	// Pilot -> jaw -> chase -> pilot (the jaw camera only exists with the real arm model).
	ERovView Next = View == ERovView::Pilot ? ERovView::Jaw : View == ERovView::Jaw ? ERovView::Chase : ERovView::Pilot;
	if (Next == ERovView::Jaw && !Manipulator->GetJawCamera())
	{
		Next = ERovView::Chase;
	}
	SetView(Next);
}

void ARovPawn::SetView(ERovView NewView)
{
	// The view uses the first ACTIVE camera component of the possessed pawn, so exactly one is active.
	View = NewView;
	PilotCamera->SetActive(View == ERovView::Pilot);
	Camera->SetActive(View == ERovView::Chase);
	if (UCameraComponent* JawCamera = Manipulator->GetJawCamera())
	{
		JawCamera->SetActive(View == ERovView::Jaw);
	}
}

void ARovPawn::OnFreeCamera(const FInputActionValue& Value)
{
	SetLocalPilotAxes(0.0f, 0.0f, 0.0f, 0.0f);
	MaritimeControl::ToggleFreeCamera(this, InputContext);
}

void ARovPawn::OnToggleHeading(const FInputActionValue& Value) { RequestAction(ERovAction::ToggleHeading); }
void ARovPawn::OnToggleDepth(const FInputActionValue& Value) { RequestAction(ERovAction::ToggleDepth); }
void ARovPawn::OnToggleAltitude(const FInputActionValue& Value) { RequestAction(ERovAction::ToggleAltitude); }
void ARovPawn::OnToggleStation(const FInputActionValue& Value) { RequestAction(ERovAction::ToggleStation); }
void ARovPawn::OnLaunchOrDock(const FInputActionValue& Value) { RequestAction(ERovAction::LaunchOrDock); }
void ARovPawn::OnToggleLights(const FInputActionValue& Value) { RequestAction(ERovAction::ToggleLights); }
void ARovPawn::OnToggleArmMode(const FInputActionValue& Value) { RequestAction(ERovAction::ToggleArmMode); }
void ARovPawn::OnArmStow(const FInputActionValue& Value) { RequestAction(ERovAction::ArmStow); }
void ARovPawn::OnToggleArcade(const FInputActionValue& Value) { RequestAction(ERovAction::ToggleArcade); }

void ARovPawn::PrepareForScenario(bool bLights)
{
	SetArcade(false);
	bAutoHeading = bAutoDepth = bAutoAltitude = bStationKeeping = false;
	bArmMode = false;
	bLightsOn = bLights;
	LightLevel = 6;
	SetLocalPilotAxes(0.0f, 0.0f, 0.0f, 0.0f);
	for (float& C : LocalArm) { C = 0.0f; }
	LocalJaw = 0.0f;
	Manipulator->ResetToStowed();
	TetherTurns = 0.0f;
}

void ARovPawn::PlaceAt(const FVector& Location, float YawDeg)
{
	SetActorLocationAndRotation(Location, FRotator(0.0, YawDeg, 0.0), false, nullptr, ETeleportType::TeleportPhysics);
	if (RovBody->IsSimulatingPhysics())
	{
		RovBody->SetPhysicsLinearVelocity(FVector::ZeroVector);
		RovBody->SetPhysicsAngularVelocityInRadians(FVector::ZeroVector);
	}
}

void ARovPawn::SetArcade(bool bOn)
{
	if (bOn == bArcade)
	{
		return;
	}
	bArcade = bOn;
	Manipulator->SpeedScale = bOn ? 3.0f : 1.0f;
	if (bDocked || bDocking)
	{
		return;	// the TMS carries it: physics stays off until launch either way
	}
	if (bOn)
	{
		// Physics off: from now on the pilot moves the vehicle directly (it still bumps into the seabed and hulls).
		ArcadeVelocity = RovBody->GetPhysicsLinearVelocity();
		ArcadeYawRate = 0.0f;
		RovBody->SetSimulatePhysics(false);
		SetActorRotation(FRotator(0.0, GetActorRotation().Yaw, 0.0));
	}
	else
	{
		// Back to the real simulation, carrying on with the same speed.
		RovBody->SetSimulatePhysics(true);
		RovBody->SetMassOverrideInKg(NAME_None, MassKg, true);
		RovBody->SetCenterOfMass(FVector(0.0, 0.0, -35.0));
		RovBody->SetPhysicsLinearVelocity(ArcadeVelocity);
		RovBody->SetPhysicsAngularVelocityInRadians(FVector::ZeroVector);
	}
}

void ARovPawn::UpdateArcade(float DeltaSeconds)
{
	// Direct control, "noclip with brakes": the sticks set a velocity (smoothed so it doesn't jerk), level flight,
	// no buoyancy, drag, current or tether limit. Moves with a sweep: it stops at the seabed or a hull and slides
	// along it instead of going through.
	const float Gain = PilotGain;
	const FRotator Heading(0.0, GetActorRotation().Yaw, 0.0);
	const FVector Wanted = Heading.RotateVector(FVector(SurgeInput, SwayInput, 0.0) * ArcadeSpeed * 100.0 * Gain)
		+ FVector(0.0, 0.0, HeaveInput * ArcadeSpeed * 60.0 * Gain);
	ArcadeVelocity = FMath::VInterpTo(ArcadeVelocity, Wanted, DeltaSeconds, 3.0f);
	ArcadeYawRate = FMath::FInterpTo(ArcadeYawRate, YawInput * ArcadeTurnRate * Gain, DeltaSeconds, 6.0f);

	FHitResult Hit;
	AddActorWorldOffset(ArcadeVelocity * DeltaSeconds, true, &Hit);
	if (Hit.bBlockingHit)
	{
		ArcadeVelocity = FVector::VectorPlaneProject(ArcadeVelocity, Hit.Normal);
		AddActorWorldOffset(ArcadeVelocity * DeltaSeconds * (1.0f - Hit.Time), true);
	}
	// Not above the sea surface (it is still an underwater vehicle).
	if (const UOceanSubsystem* Ocean = GetWorld()->GetSubsystem<UOceanSubsystem>())
	{
		const double Top = Ocean->GetSeaLevel() - RovBody->GetUnscaledBoxExtent().Z * 0.5;
		if (GetActorLocation().Z > Top)
		{
			SetActorLocation(FVector(GetActorLocation().X, GetActorLocation().Y, Top));
			ArcadeVelocity.Z = FMath::Min(ArcadeVelocity.Z, 0.0);
		}
	}
	// No physics, but still on its cable: never farther from the anchor than the cable paid out (before stage 21 arcade
	// ignored it, and the robot found the ROV 40 m out on 1.7 m of umbilical). Held at the end, sliding along the sphere.
	if (TetherAnchor.IsValid() && TetherMaxLength > 1.0f)
	{
		const FVector Anchor = TetherAnchor->GetComponentLocation();
		const FVector Offset = GetActorLocation() - Anchor;
		if (Offset.Size() > TetherMaxLength)
		{
			const FVector Dir = Offset.GetSafeNormal();
			SetActorLocation(Anchor + Dir * TetherMaxLength, true);
			ArcadeVelocity -= Dir * FMath::Max(0.0, FVector::DotProduct(ArcadeVelocity, Dir));
		}
	}
	SetActorRotation(FRotator(0.0, GetActorRotation().Yaw + ArcadeYawRate * DeltaSeconds, 0.0));
	RovBody->ComponentVelocity = ArcadeVelocity;
	TetherTurns += ArcadeYawRate * DeltaSeconds / 360.0f;
}

void ARovPawn::LaunchOrDock()
{
	ALarsSystem* Lars = FindLars();
	if (!Lars)
	{
		Notify(TEXT("This ROV has no LARS here (it was launched from another vessel)"));
		return;
	}
	// Interlock, as in real operations: an arm that is out would hit the docking frame on the way in.
	if (!bDocked && Manipulator->BaseMesh && !Manipulator->IsStowed())
	{
		Notify(TEXT("Stow the manipulator first (B), then dock"));
		USimRecorderSubsystem::Event(this, TEXT("rov"), TEXT("DockRequest"), TEXT("refused: manipulator not stowed"));
		return;
	}
	FString Message;
	const bool bWasDocked = bDocked;
	const bool bOk = bDocked ? Lars->RequestRovLaunch(Message) : Lars->RequestRovDock(Message);
	Notify(Message);
	USimRecorderSubsystem::Event(this, TEXT("rov"), bWasDocked ? TEXT("LaunchRequest") : TEXT("DockRequest"),
		(bOk ? TEXT("accepted: ") : TEXT("refused: ")) + Message);
}

void ARovPawn::OnLightsStep(int32 Step)
{
	// Dimmer in 8 steps. Turning down past 1 switches off; turning up from off starts at 1.
	if (!bLightsOn)
	{
		if (Step > 0)
		{
			bLightsOn = true;
			LightLevel = 1;
		}
		return;
	}
	LightLevel += Step;
	if (LightLevel < 1)
	{
		bLightsOn = false;
		LightLevel = 1;
	}
	LightLevel = FMath::Min(LightLevel, 8);
}

void ARovPawn::ApplyLamps()
{
	// LED lamps only run in the water: in air nothing cools them (they overheat in minutes) and they dazzle the
	// deck crew. F is the pilot's switch; the lamps light once the vehicle is submerged.
	const bool bLampsLit = bLightsOn && Buoyancy->GetSubmergedFraction() > 0.5f;
	const TArray<TPair<USpotLightComponent*, float>> Lamps = FittedLamps();
	for (USpotLightComponent* Light : { LightPort.Get(), LightStarboard.Get(), LightMidPort.Get(), LightMidStarboard.Get(), LightTwinPort.Get(), LightTwinStarboard.Get() })
	{
		if (!Lamps.ContainsByPredicate([Light](const TPair<USpotLightComponent*, float>& L) { return L.Key == Light; }))
		{
			Light->SetVisibility(false);	// no such lamp head on this model
		}
	}
	for (const TPair<USpotLightComponent*, float>& Lamp : Lamps)
	{
		USpotLightComponent* Light = Lamp.Key;
		const float Candela = LampCandela * Lamp.Value * LightLevel / 8.0f;
		Light->SetVisibility(bLampsLit);
		if (!FMath::IsNearlyEqual(Light->Intensity, Candela))
		{
			Light->SetIntensity(Candela);
		}
		Light->SetAttenuationRadius(LampRangeMeters * 100.0f);
		Light->SetInnerConeAngle(LampInnerConeDeg);
		Light->SetOuterConeAngle(LampOuterConeDeg);
		Light->SetTemperature(LampColorTemperature);
	}
}

void ARovPawn::OnGainStep(float Step)
{
	PilotGain = FMath::Clamp(PilotGain + Step, 0.25f, 1.0f);
}

void ARovPawn::OnCameraTilt(const FInputActionValue& Value)
{
	// Pan-and-tilt units move at a fixed speed while the switch is held.
	CameraTilt += Value.Get<float>() * PanTiltSpeedDegS * GetWorld()->GetDeltaSeconds();
	ApplyCameraPose();
}

void ARovPawn::OnCameraPan(const FInputActionValue& Value)
{
	CameraPan += Value.Get<float>() * PanTiltSpeedDegS * GetWorld()->GetDeltaSeconds();
	ApplyCameraPose();
}

void ARovPawn::OnCameraCenter(const FInputActionValue& Value)
{
	CameraPan = 0.0f;
	CameraTilt = -10.0f;
	ApplyCameraPose();
}

bool ARovPawn::HasPanTilt() const
{
	return ModelOverride && CameraPanMesh && CameraTiltMesh && CameraPanMesh->GetStaticMesh() && CameraTiltMesh->GetStaticMesh();
}

void ARovPawn::ApplyCameraPose()
{
	CameraPan = FMath::Clamp(CameraPan, -PanLimitDeg, PanLimitDeg);
	CameraTilt = FMath::Clamp(CameraTilt, TiltDownDeg, TiltUpDeg);
	if (HasPanTilt())
	{
		// Pan about the post (the model's Z), tilt about the axle (its X). The model's front is +Y: a + pan (to starboard)
		// turns +Y toward -X, a + tilt lifts +Y toward +Z. The pilot camera rides on the tilting part.
		CameraPanMesh->SetRelativeRotation(FRotator(0.0, CameraPan, 0.0));
		CameraTiltMesh->SetRelativeRotation(FQuat(FVector::XAxisVector, FMath::DegreesToRadians(double(CameraTilt))));
	}
	else
	{
		PilotCamera->SetRelativeRotation(FRotator(CameraTilt, CameraPan, 0.0f));
	}
}

TArray<TPair<USpotLightComponent*, float>> ARovPawn::FittedLamps() const
{
	// Shares of LampCandela: the two big top heads full, the side pair aimed at the seabed 0.6, the small pair on the top
	// pan-and-tilt 0.4. Twice the light of the two lamps used before, spread the way the model carries it.
	if (!ModelOverride)
	{
		return { { LightPort.Get(), 1.0f }, { LightStarboard.Get(), 1.0f } };
	}
	return { { LightPort.Get(), 1.0f }, { LightStarboard.Get(), 1.0f }, { LightMidPort.Get(), 0.6f }, { LightMidStarboard.Get(), 0.6f },
		{ LightTwinPort.Get(), 0.4f }, { LightTwinStarboard.Get(), 0.4f } };
}

void ARovPawn::ToggleArmMode()
{
	// Arm work: the vehicle must sit still while the arm works, so station keeping (DVL hold) comes on, as
	// work-class systems do during tooling; the gamepad sticks then drive the arm joints.
	bArmMode = !bArmMode;
	SurgeInput = SwayInput = HeaveInput = YawInput = 0.0f;
	for (const EArmJoint Joint : { EArmJoint::Slew, EArmJoint::Shoulder, EArmJoint::Elbow, EArmJoint::WristPitch, EArmJoint::WristRotate })
	{
		Manipulator->SetJointCommand(Joint, 0.0f);
	}
	Manipulator->SetJawCommand(0.0f);
	if (bArmMode && !bDocked && !bStationKeeping)
	{
		bStationKeeping = true;
		MarkAutoEngaged(true);
		StationTarget = FVector2D(GetActorLocation());
		StationSurgePID.Reset();
		StationSwayPID.Reset();
	}
	if (IsLocallyControlled())
	{
		SetGamepadContexts(true);
	}
	Notify(bArmMode ? TEXT("ARM WORK: sticks run the manipulator, station keeping on (View / M to fly again)") : TEXT("FLY: sticks fly the vehicle"));
	USimRecorderSubsystem::Event(this, TEXT("rov"), TEXT("ControlMode"), bArmMode ? TEXT("arm work") : TEXT("fly"));
}

void ARovPawn::OnThrottle(float RawValue)
{
	// A throttle lever stays where it is left, so its centre band (+/-15 %) is "stop", the rest maps to the full
	// range. GameInput reports throttles 0..1; a value below 0 means this device reports -1..1.
	bThrottleBipolar |= RawValue < -0.01f;
	const float Centred = bThrottleBipolar ? RawValue : RawValue * 2.0f - 1.0f;
	const float Band = 0.15f;
	const float Command = FMath::Abs(Centred) < Band ? 0.0f : FMath::Sign(Centred) * (FMath::Abs(Centred) - Band) / (1.0f - Band);
	if (bArmMode)
	{
		LocalArm[static_cast<int32>(EArmJoint::Elbow)] = Command;
		return;
	}
	LocalHeave = Command;
}

void ARovPawn::SetGamepadContexts(bool bAdd)
{
	const APlayerController* PC = Cast<APlayerController>(GetController());
	UEnhancedInputLocalPlayerSubsystem* Subsystem = PC ? ULocalPlayer::GetSubsystem<UEnhancedInputLocalPlayerSubsystem>(PC->GetLocalPlayer()) : nullptr;
	if (!Subsystem || !GamepadFlyContext)
	{
		return;
	}
	Subsystem->RemoveMappingContext(GamepadFlyContext);
	Subsystem->RemoveMappingContext(GamepadArmContext);
	if (bAdd)
	{
		Subsystem->AddMappingContext(bArmMode ? GamepadArmContext : GamepadFlyContext, 1);
	}
}

void ARovPawn::UnPossessed()
{
	// The gamepad contexts belong to this vehicle: take them off before another pawn gets the controller. Nobody
	// is at the sticks any more (the auto functions keep running).
	SetGamepadContexts(false);
	SetLocalPilotAxes(0.0f, 0.0f, 0.0f, 0.0f);
	for (float& C : LocalArm) { C = 0.0f; }
	LocalJaw = 0.0f;
	ApplyPilotInput(FRovPilotInput());
	Super::UnPossessed();
}

void ARovPawn::OnNextVehicle(const FInputActionValue& Value)
{
	SetLocalPilotAxes(0.0f, 0.0f, 0.0f, 0.0f);
	MaritimeControl::PossessNextDrivable(this, InputContext);
}

// --- Data logging ----------------------------------------------------------------------------------------------------

void ARovPawn::GetRecordFields(TArray<FString>& Names, TArray<double>& Values) const
{
	auto Add = [&](const TCHAR* Name, double Value) { Names.Add(Name); Values.Add(Value); };
	const FVector Location = GetActorLocation();
	const FRotator Rotation = GetActorRotation();
	const FVector Body = Rotation.UnrotateVector(GetVelocity()) / 100.0;	// DVL: over the ground, ROV axes

	Add(TEXT("x_m"), Location.X / 100.0);
	Add(TEXT("y_m"), Location.Y / 100.0);
	Add(TEXT("z_m"), Location.Z / 100.0);
	Add(TEXT("depth_m"), GetDepthM());
	Add(TEXT("altitude_m"), GetAltitudeM());
	Add(TEXT("heading_deg"), GetHeadingDeg());
	Add(TEXT("pitch_deg"), Rotation.Pitch);
	Add(TEXT("roll_deg"), Rotation.Roll);
	Add(TEXT("surge_ms"), Body.X);
	Add(TEXT("sway_ms"), Body.Y);
	Add(TEXT("heave_ms"), GetVelocity().Z / 100.0);
	Add(TEXT("yaw_rate_dps"), RovBody->IsSimulatingPhysics() ? FMath::RadiansToDegrees(RovBody->GetPhysicsAngularVelocityInRadians().Z) : 0.0);
	Add(TEXT("thrust_h1_N"), HorizontalThrust[0]);
	Add(TEXT("thrust_h2_N"), HorizontalThrust[1]);
	Add(TEXT("thrust_h3_N"), HorizontalThrust[2]);
	Add(TEXT("thrust_h4_N"), HorizontalThrust[3]);
	Add(TEXT("thrust_v_N"), VerticalThrust);
	Add(TEXT("auto_heading"), bAutoHeading);
	Add(TEXT("auto_depth"), bAutoDepth);
	Add(TEXT("auto_altitude"), bAutoAltitude);
	Add(TEXT("station_keeping"), bStationKeeping);
	Add(TEXT("target_heading_deg"), TargetHeading);
	Add(TEXT("target_depth_m"), TargetDepth);
	Add(TEXT("target_altitude_m"), TargetAltitude);
	Add(TEXT("station_target_x_m"), StationTarget.X / 100.0);
	Add(TEXT("station_target_y_m"), StationTarget.Y / 100.0);
	Add(TEXT("docked"), bDocked || bDocking);
	Add(TEXT("tether_out_m"), TetherAnchor.IsValid() ? (Location - TetherAnchor->GetComponentLocation()).Size() / 100.0 : 0.0);
	Add(TEXT("tether_turns"), TetherTurns);
	Add(TEXT("tether_drag_N"), TetherDragN);
	if (const UOceanSubsystem* Ocean = GetWorld()->GetSubsystem<UOceanSubsystem>())
	{
		const FVector Flow = Ocean->GetCurrentVelocity(Location, Ocean->GetOceanTime()) / 100.0;
		Add(TEXT("current_e_ms"), Flow.Y);
		Add(TEXT("current_n_ms"), Flow.X);
	}
	Add(TEXT("submerged_fraction"), Buoyancy->GetSubmergedFraction());
	Add(TEXT("arm_swing_deg"), Manipulator->GetJointAngle(EArmJoint::Slew));
	Add(TEXT("arm_shoulder_deg"), Manipulator->GetJointAngle(EArmJoint::Shoulder));
	Add(TEXT("arm_elbow_deg"), Manipulator->GetJointAngle(EArmJoint::Elbow));
	Add(TEXT("arm_wrist_deg"), Manipulator->GetJointAngle(EArmJoint::WristPitch));
	Add(TEXT("arm_rotate_deg"), FMath::UnwindDegrees(Manipulator->GetJointAngle(EArmJoint::WristRotate)));
	Add(TEXT("arm_jaw_cm"), Manipulator->GetJawOpeningCm());
	Add(TEXT("lights_on"), bLightsOn);
	Add(TEXT("light_level"), bLightsOn ? LightLevel : 0);
	Add(TEXT("pilot_gain"), PilotGain);
	Add(TEXT("arm_work_mode"), bArmMode);
}

void ARovPawn::GetRecordInfo(TArray<FString>& Lines) const
{
	const FVector Size = RovBody->GetUnscaledBoxExtent() * 2.0 / 100.0;
	Lines.Add(FString::Printf(TEXT("model=%s"), ModelOverride ? *ModelOverride->GetName() : TEXT("generated")));
	Lines.Add(FString::Printf(TEXT("size_m=%.2f;%.2f;%.2f"), Size.X, Size.Y, Size.Z));
	Lines.Add(FString::Printf(TEXT("mass_kg=%.0f"), MassKg));
	Lines.Add(FString::Printf(TEXT("net_buoyancy_kg=%.0f"), NetBuoyancyKg));
	Lines.Add(FString::Printf(TEXT("horizontal_thruster_kN=%.2f"), HorizontalThrusterKN));
	Lines.Add(FString::Printf(TEXT("vertical_thruster_kN=%.2f"), VerticalThrusterKN));
	Lines.Add(FString::Printf(TEXT("drag_kN_per_ms2=%.2f;%.2f;%.2f"), DragKN.X, DragKN.Y, DragKN.Z));
	Lines.Add(FString::Printf(TEXT("added_mass=%.2f;%.2f;%.2f"), AddedMass.X, AddedMass.Y, AddedMass.Z));
}