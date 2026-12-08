// MaritimeSim - base class for every drivable surface vessel.

#include "Vessels/VesselPawn.h"
#include "UI/MaritimeHud.h"
#include "Control/PawnSwitch.h"
#include "Data/SimRecorderSubsystem.h"
#include "Environment/OceanSubsystem.h"
#include "Vessels/MarinePropulsionComponent.h"
#include "Vessels/VesselMeshBuilder.h"
#include "Vessels/WakeTrailComponent.h"
#include "Vessels/DynamicPositioningComponent.h"
#include "Vessels/WindLoadComponent.h"
#include "Vessels/WaveDriftComponent.h"
#include "Physics/HullBuoyancyComponent.h"
#include "Environment/Seabed.h"
#include "Components/BoxComponent.h"
#include "ProceduralMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Components/ChildActorComponent.h"
#include "Engine/StaticMesh.h"
#include "Subsea/LarsSystem.h"
#include "Network/MaritimeNetSync.h"
#include "Net/UnrealNetwork.h"
#include "GameFramework/SpringArmComponent.h"
#include "GameFramework/PlayerController.h"
#include "Camera/CameraComponent.h"
#include "Engine/Engine.h"
#include "Engine/LocalPlayer.h"
#include "Materials/MaterialInterface.h"
#include "UObject/ConstructorHelpers.h"
#include "EngineUtils.h"
#include "EnhancedInputComponent.h"
#include "EnhancedInputSubsystems.h"
#include "InputMappingContext.h"
#include "InputAction.h"
#include "InputModifiers.h"
#include "InputActionValue.h"

AVesselPawn::AVesselPawn()
{
	PrimaryActorTick.bCanEverTick = true;

	// Multiplayer: the server simulates the hull and sends snapshots; clients replay them (see UMaritimeNetSyncComponent).
	bReplicates = true;
	SetReplicateMovement(false);
	bAlwaysRelevant = true;
	SetNetUpdateFrequency(60.0f);
	NetSync = CreateDefaultSubobject<UMaritimeNetSyncComponent>(TEXT("NetSync"));

	// The physics body is a plain box, not the visible mesh: a simple shape is cheap and stable for physics,
	// and the looks can change freely without touching the simulation ("physics proxy").
	// Each vessel sets the box size (= hull length, beam and depth) in its own constructor.
	HullBody = CreateDefaultSubobject<UBoxComponent>(TEXT("HullBody"));
	HullBody->SetBoxExtent(FVector(4250.0, 950.0, 400.0));
	HullBody->SetCollisionProfileName(TEXT("PhysicsActor"));
	HullBody->SetSimulatePhysics(true);
	// Never let the physics engine put the hull to sleep. "Sleep" freezes bodies that have nearly stopped (a crate
	// resting on the floor) to save CPU; a floating hull passes through zero speed at the top of every roll, got
	// frozen there, and then only crept back upright instead of rocking (found with the roll decay test).
	HullBody->BodyInstance.SleepFamily = ESleepFamily::Custom;
	HullBody->BodyInstance.CustomSleepThresholdMultiplier = 0.0f;
	RootComponent = HullBody;

	ShipMesh = CreateDefaultSubobject<UProceduralMeshComponent>(TEXT("ShipMesh"));
	ShipMesh->SetupAttachment(HullBody);
	ShipMesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);	// looks only, physics uses HullBody

	HullModelMesh = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("HullModelMesh"));
	HullModelMesh->SetupAttachment(HullBody);
	HullModelMesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	HullModelMesh->SetVisibility(false);

	Wake = CreateDefaultSubobject<UWakeTrailComponent>(TEXT("Wake"));
	Wake->SetupAttachment(HullBody);

	static ConstructorHelpers::FObjectFinder<UMaterialInterface> Paint(TEXT("/Game/Materials/M_ShipPaint.M_ShipPaint"));
	if (Paint.Succeeded())
	{
		ShipMaterial = Paint.Object;
	}
	static ConstructorHelpers::FObjectFinder<UMaterialInterface> Foam(TEXT("/Game/Materials/M_WakeFoam.M_WakeFoam"));
	if (Foam.Succeeded())
	{
		WakeMaterial = Foam.Object;
	}

	// Orbit camera. It follows the vessel's position but not its roll and pitch (bInherit... = false), so the
	// view doesn't rock with every wave; the mouse turns it through the controller rotation.
	CameraArm = CreateDefaultSubobject<USpringArmComponent>(TEXT("CameraArm"));
	CameraArm->SetupAttachment(HullBody);
	CameraArm->TargetArmLength = 13000.0f;
	CameraArm->SocketOffset = FVector(0, 0, 2500);
	CameraArm->bUsePawnControlRotation = true;
	CameraArm->bInheritPitch = false;
	CameraArm->bInheritRoll = false;
	CameraArm->bEnableCameraLag = true;
	CameraArm->CameraLagSpeed = 3.0f;
	CameraArm->bDoCollisionTest = false;

	Camera = CreateDefaultSubobject<UCameraComponent>(TEXT("Camera"));
	Camera->SetupAttachment(CameraArm);

	Buoyancy = CreateDefaultSubobject<UHullBuoyancyComponent>(TEXT("Buoyancy"));
	Buoyancy->LinearDrag = 0.4f;			// vertical damping (heave); the probes follow the hull (SetupHullProbes)
	Buoyancy->HorizontalDragScale = 0.0f;	// horizontal resistance is the propulsion component's job
	Buoyancy->AngularDrag = 0.6f;
	Buoyancy->bDrawProbes = false;			// turn on in Details > Buoyancy|Debug to see them
	// A ship: its own damping per motion (roll is light, heave and pitch heavy), and the wave pressure taken at
	// the hull's draft (Smith effect; the depth is set from the design draft in BeginPlay).
	Buoyancy->bSeparateDamping = true;
	Buoyancy->HeaveDamping = 1.5f;
	Buoyancy->RollDamping = 0.2f;
	Buoyancy->PitchDamping = 1.0f;
	Buoyancy->YawDamping = 0.4f;

	Propulsion = CreateDefaultSubobject<UMarinePropulsionComponent>(TEXT("Propulsion"));
	DynamicPositioning = CreateDefaultSubobject<UDynamicPositioningComponent>(TEXT("DynamicPositioning"));
	WindLoad = CreateDefaultSubobject<UWindLoadComponent>(TEXT("WindLoad"));
	WaveDrift = CreateDefaultSubobject<UWaveDriftComponent>(TEXT("WaveDrift"));

	Tags.Add(MaritimeControl::DrivableTag);	// joins the Tab rotation

	// The physics body turns the vessel, not the controller: the controller rotation only aims the camera.
	bUseControllerRotationYaw = false;
	bUseControllerRotationPitch = false;
	bUseControllerRotationRoll = false;
}

void AVesselPawn::OnConstruction(const FTransform& Transform)
{
	Super::OnConstruction(Transform);
	HullBody->SetMassOverrideInKg(NAME_None, MassKg, true);

	// The physics box is L x B x Depth, but the real hull only fills part of it (block coefficient).
	// Tell the buoyancy component the true volume so it floats at the right draft.
	const FVector Size = HullBody->GetUnscaledBoxExtent() * 2.0 / 100.0;	// m
	Buoyancy->DisplacedVolume = BlockCoefficient * Size.X * Size.Y * Size.Z;

	const FHullShape Hull = MakeHullShape();
	SetupHullProbes(Hull);
	BuildShipMesh();

	// Real model, if any, replaces the generated hull (the physics stays the same box).
	const bool bModel = HullModel != nullptr;
	HullModelMesh->SetStaticMesh(HullModel);
	HullModelMesh->SetRelativeTransform(GetHullModelTransform());
	HullModelMesh->SetVisibility(bModel);
	ShipMesh->SetVisibility(!bModel);

	// The wake starts at the stern and is about as wide as the vessel.
	Wake->SternOffset = FVector(-Hull.Length * 0.5, 0.0, 0.0);
	Wake->StartWidth = Hull.Beam * 0.8;
	if (WakeMaterial)
	{
		Wake->SetMaterial(0, WakeMaterial);
	}
}

FHullShape AVesselPawn::MakeHullShape() const
{
	const FVector Half = HullBody->GetUnscaledBoxExtent();	// cm
	FHullShape Hull;
	Hull.Length = Half.X * 2.0;
	Hull.Beam = Half.Y * 2.0;
	Hull.Depth = Half.Z * 2.0;
	Hull.ForecastleStart = 0.10 * Hull.Length;
	ConfigureHull(Hull);

	// Design draft from Archimedes: mass = density x displaced volume, and with this simple model the
	// displaced volume grows linearly with draft. Used to put the waterline paint in the right place.
	Hull.WaterlineZ = MassKg / (1025.0 * Buoyancy->DisplacedVolume) * Hull.Depth;
	return Hull;
}

FTransform AVesselPawn::GetHullModelTransform() const
{
	if (!HullModel)
	{
		return HullModelOffset;
	}
	// The model's bounding box after its rotation and scale, then shifted so that it is centred on the physics box
	// and its lowest point (the keel) sits on the bottom of the box.
	const FTransform RotationScale(HullModelOffset.GetRotation(), FVector::ZeroVector, HullModelOffset.GetScale3D());
	const FBox Box = HullModel->GetBoundingBox().TransformBy(RotationScale);
	const FVector Half = HullBody->GetUnscaledBoxExtent();
	const FVector Shift(-Box.GetCenter().X, -Box.GetCenter().Y, -Half.Z - Box.Min.Z);
	return FTransform(HullModelOffset.GetRotation(), Shift + HullModelOffset.GetTranslation(), HullModelOffset.GetScale3D());
}

double AVesselPawn::GetDesignDraftM() const
{
	return MassKg / (1025.0 * FMath::Max(double(Buoyancy->DisplacedVolume), 1.0)) * HullBody->GetUnscaledBoxExtent().Z * 2.0 / 100.0;
}

void AVesselPawn::CreateLarsMount(const FVector& Location)
{
	LarsMount = CreateDefaultSubobject<UChildActorComponent>(TEXT("LARS"));
	LarsMount->SetupAttachment(HullBody);
	LarsMount->SetChildActorClass(ALarsSystem::StaticClass());
	LarsMount->SetRelativeLocation(Location);
}

void AVesselPawn::StopEngines()
{
	ThrottleSetpoint = 0.0f;
	RudderPosition = 0.0f;
	bAutopilot = false;
	Propulsion->SetThrottle(0.0f);
	Propulsion->SetRudder(0.0f);
	DynamicPositioning->Disengage();
}

ALarsSystem* AVesselPawn::GetLars() const
{
	return LarsMount ? Cast<ALarsSystem>(LarsMount->GetChildActor()) : nullptr;
}

void AVesselPawn::SetupHullProbes(const FHullShape& Hull)
{
	// Probes on a grid of stations along the hull x a few points across, in two layers (lower and upper half,
	// matching the buoyancy component's slabs). Each probe sits inside the real hull outline at its height, and
	// its weight is the local half-width: a slice of the narrow bow carries less volume than one amidships.
	// Result: less lift forward than aft (the vessel would trim by the bow, so the center of mass is moved over
	// the center of buoyancy, like ballast does on a real ship), and a narrower waterplane forward,
	// which changes how the vessel pitches and rolls compared with a box.
	constexpr int32 Stations = 12;
	const double Across[] = { -0.8, 0.0, 0.8 };							// fraction of the local half-width
	const double LayerZ[] = { -Hull.Depth * 0.25, Hull.Depth * 0.25 };	// middle of each slab

	Buoyancy->Probes.Reset();
	Buoyancy->ProbeWeights.Reset();
	double WeightedX = 0.0, TotalWeight = 0.0;

	for (int32 i = 0; i < Stations; ++i)
	{
		const double X = -Hull.Length * 0.5 + Hull.Length * (i + 0.5) / Stations;	// middle of each station
		for (const double Z : LayerZ)
		{
			const double HalfWidth = Hull.HalfWidthAt(X, Z);
			for (const double Fraction : Across)
			{
				Buoyancy->Probes.Add(FVector(X, Fraction * HalfWidth, Z));
				Buoyancy->ProbeWeights.Add(HalfWidth);
				WeightedX += X * HalfWidth;
				TotalWeight += HalfWidth;
			}
		}
	}
	CenterOfBuoyancyX = TotalWeight > 0.0 ? WeightedX / TotalWeight : 0.0;
}

void AVesselPawn::BuildShipMesh()
{
	const FHullShape Hull = MakeHullShape();

	FVesselMeshBuilder Mesh;
	Mesh.AddHull(Hull);
	AddSuperstructure(Mesh, Hull);
	Mesh.Finish();

	ShipMesh->CreateMeshSection(0, Mesh.Vertices, Mesh.Triangles, Mesh.Normals, Mesh.UVs, Mesh.Colors, TArray<FProcMeshTangent>(), false);
	if (ShipMaterial)
	{
		ShipMesh->SetMaterial(0, ShipMaterial);
	}
}

void AVesselPawn::BeginPlay()
{
	Super::BeginPlay();

	// Center of mass: over the center of buoyancy so the vessel floats level (on a real ship the ballast tanks
	// are filled to get this "trim"), and low down for stability (engines and ballast sit low in real hulls).
	// SetCenterOfMass takes an offset from the center the engine computed (the middle of the box).
	// KG as a fraction of the hull depth, converted to an offset from the middle of the box.
	HullBody->SetCenterOfMass(FVector(CenterOfBuoyancyX, 0.0, HullBody->GetUnscaledBoxExtent().Z * (2.0 * CentreOfGravityHeight - 1.0)));

	// Smith effect: the hull feels the waves' pressure at its draft, not at the surface.
	Buoyancy->PressureDepthM = GetDesignDraftM();

	// Find the sea floor once, for the depth readout (an echo sounder).
	for (TActorIterator<ASeabed> It(GetWorld()); It; ++It)
	{
		Seabed = *It;
		break;
	}

	if (AController* PC = GetController())
	{
		PC->SetControlRotation(FRotator(-12.0f, GetActorRotation().Yaw, 0.0f));	// start behind the vessel
	}
}

void AVesselPawn::BuildInput()
{
	if (InputContext)
	{
		return;
	}

	// Enhanced Input: an Action is "what" (throttle, look), a Mapping Context says "which keys" trigger it.
	// Contexts can be stacked and swapped (e.g. "on the bridge" vs "operating the crane").
	InputContext = NewObject<UInputMappingContext>(this, TEXT("IMC_Vessel"));

	auto MakeAction = [this](const TCHAR* Name, EInputActionValueType Type)
	{
		UInputAction* Action = NewObject<UInputAction>(this, Name);
		Action->ValueType = Type;
		return Action;
	};
	ThrottleAction = MakeAction(TEXT("IA_Throttle"), EInputActionValueType::Axis1D);
	RudderAction = MakeAction(TEXT("IA_Rudder"), EInputActionValueType::Axis1D);
	LookAction = MakeAction(TEXT("IA_Look"), EInputActionValueType::Axis2D);
	AutopilotAction = MakeAction(TEXT("IA_Autopilot"), EInputActionValueType::Boolean);
	StopAction = MakeAction(TEXT("IA_Stop"), EInputActionValueType::Boolean);
	DPAction = MakeAction(TEXT("IA_DP"), EInputActionValueType::Boolean);
	NextVesselAction = MakeAction(TEXT("IA_NextVessel"), EInputActionValueType::Boolean);

	// One axis from two keys: W = +1, S = the same action with a Negate modifier = -1.
	auto Map = [this](UInputAction* Action, const FKey& Key, bool bNegate)
	{
		FEnhancedActionKeyMapping& Mapping = InputContext->MapKey(Action, Key);
		if (bNegate)
		{
			Mapping.Modifiers.Add(NewObject<UInputModifierNegate>(this));
		}
	};
	Map(ThrottleAction, EKeys::W, false);
	Map(ThrottleAction, EKeys::S, true);
	Map(RudderAction, EKeys::D, false);
	Map(RudderAction, EKeys::A, true);
	Map(LookAction, EKeys::Mouse2D, false);
	Map(AutopilotAction, EKeys::H, false);
	Map(StopAction, EKeys::X, false);
	Map(DPAction, EKeys::G, false);
	Map(NextVesselAction, EKeys::Tab, false);

	// Free (non-realistic) camera on a key far from the driving keys, so it isn't pressed by accident.
	FreeCameraAction = MakeAction(TEXT("IA_FreeCamera"), EInputActionValueType::Boolean);
	Map(FreeCameraAction, EKeys::Insert, false);

	// LARS console. Winch on the arrow keys: up = haul in, down = pay out (same action, negated).
	LarsLaunchAction = MakeAction(TEXT("IA_LarsLaunch"), EInputActionValueType::Boolean);
	LarsRecoverAction = MakeAction(TEXT("IA_LarsRecover"), EInputActionValueType::Boolean);
	LarsHeaveCompAction = MakeAction(TEXT("IA_LarsAHC"), EInputActionValueType::Boolean);
	WinchAction = MakeAction(TEXT("IA_Winch"), EInputActionValueType::Axis1D);
	Map(LarsLaunchAction, EKeys::L, false);
	Map(LarsRecoverAction, EKeys::K, false);
	Map(LarsHeaveCompAction, EKeys::P, false);
	Map(WinchAction, EKeys::Up, false);
	Map(WinchAction, EKeys::Down, true);

	AddExtraInput(InputContext);
}

void AVesselPawn::SetupPlayerInputComponent(UInputComponent* PlayerInputComponent)
{
	Super::SetupPlayerInputComponent(PlayerInputComponent);
	BuildInput();

	if (const APlayerController* PC = Cast<APlayerController>(GetController()))
	{
		if (UEnhancedInputLocalPlayerSubsystem* Subsystem = ULocalPlayer::GetSubsystem<UEnhancedInputLocalPlayerSubsystem>(PC->GetLocalPlayer()))
		{
			Subsystem->AddMappingContext(InputContext, 0);
		}
	}

	if (UEnhancedInputComponent* Input = Cast<UEnhancedInputComponent>(PlayerInputComponent))
	{
		// Triggered = every frame while held. Completed = released (so the held value can go back to 0).
		Input->BindAction(ThrottleAction, ETriggerEvent::Triggered, this, &AVesselPawn::OnThrottle);
		Input->BindAction(ThrottleAction, ETriggerEvent::Completed, this, &AVesselPawn::OnThrottleReleased);
		Input->BindAction(RudderAction, ETriggerEvent::Triggered, this, &AVesselPawn::OnRudder);
		Input->BindAction(RudderAction, ETriggerEvent::Completed, this, &AVesselPawn::OnRudderReleased);
		Input->BindAction(LookAction, ETriggerEvent::Triggered, this, &AVesselPawn::OnLook);
		Input->BindAction(AutopilotAction, ETriggerEvent::Started, this, &AVesselPawn::OnToggleAutopilot);
		Input->BindAction(StopAction, ETriggerEvent::Started, this, &AVesselPawn::OnStop);
		Input->BindAction(DPAction, ETriggerEvent::Started, this, &AVesselPawn::OnToggleDP);
		Input->BindAction(NextVesselAction, ETriggerEvent::Started, this, &AVesselPawn::OnNextVessel);
		Input->BindAction(FreeCameraAction, ETriggerEvent::Started, this, &AVesselPawn::OnFreeCamera);
		Input->BindAction(LarsLaunchAction, ETriggerEvent::Started, this, &AVesselPawn::OnLarsLaunch);
		Input->BindAction(LarsRecoverAction, ETriggerEvent::Started, this, &AVesselPawn::OnLarsRecover);
		Input->BindAction(LarsHeaveCompAction, ETriggerEvent::Started, this, &AVesselPawn::OnLarsHeaveCompensation);
		Input->BindAction(WinchAction, ETriggerEvent::Triggered, this, &AVesselPawn::OnWinch);
		Input->BindAction(WinchAction, ETriggerEvent::Completed, this, &AVesselPawn::OnWinchReleased);
		BindExtraInput(Input);
	}
}

void AVesselPawn::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);
	DOREPLIFETIME(AVesselPawn, ThrottleSetpoint);
	DOREPLIFETIME(AVesselPawn, RudderPosition);
	DOREPLIFETIME(AVesselPawn, bAutopilot);
	DOREPLIFETIME(AVesselPawn, TargetHeading);
	DOREPLIFETIME(AVesselPawn, LarsNet);
}

void AVesselPawn::OnThrottle(const FInputActionValue& Value) { LocalThrottle = Value.Get<float>(); }
void AVesselPawn::OnThrottleReleased(const FInputActionValue& Value) { LocalThrottle = 0.0f; }
void AVesselPawn::OnRudder(const FInputActionValue& Value) { LocalRudder = Value.Get<float>(); }
void AVesselPawn::OnRudderReleased(const FInputActionValue& Value) { LocalRudder = 0.0f; }
void AVesselPawn::OnStop(const FInputActionValue& Value) { RequestVesselAction(EVesselAction::Stop); }

void AVesselPawn::SendHelm(float DeltaSeconds)
{
	auto Pack = [](float V) { return static_cast<int8>(FMath::RoundToInt(FMath::Clamp(V, -1.0f, 1.0f) * 127.0f)); };
	FVesselHelmInput In;
	In.Throttle = Pack(LocalThrottle);
	In.Rudder = Pack(LocalRudder);
	In.Winch = Pack(LocalWinch);
	if (HasAuthority())
	{
		ApplyHelm(In);
		return;
	}
	HelmSendTimer += DeltaSeconds;
	if ((!(In == LastSentHelm) && HelmSendTimer >= 1.0f / 30.0f) || HelmSendTimer >= 0.25f)
	{
		ServerHelm(In);
		LastSentHelm = In;
		HelmSendTimer = 0.0f;
	}
}

void AVesselPawn::ServerHelm_Implementation(const FVesselHelmInput& In)
{
	ApplyHelm(In);
}

void AVesselPawn::ApplyHelm(const FVesselHelmInput& In)
{
	ThrottleInput = In.Throttle / 127.0f;
	RudderInput = In.Rudder / 127.0f;

	// Touching the helm takes over from the autopilot, as on a real bridge ("override"), and from the DP.
	if (bAutopilot && !FMath::IsNearlyZero(RudderInput))
	{
		bAutopilot = false;
	}
	if (DynamicPositioning->IsEngaged() && (FMath::Abs(ThrottleInput) > 0.1f || FMath::Abs(RudderInput) > 0.1f))
	{
		DynamicPositioning->Disengage();
		Notify(TEXT("DP off: manual helm"));
		USimRecorderSubsystem::Event(this, GetRecordName(), TEXT("DP"), TEXT("off (manual helm)"));
	}
	if (ALarsSystem* Lars = GetLars(); Lars && GetWorld()->GetTimeSeconds() >= OperatorWinchUntil)
	{
		Lars->SetManualWinch(In.Winch / 127.0f);	// unless a LARS operator at another station holds the lever
	}
}

bool AVesselPawn::LarsCommand(EVesselAction Action, FString& OutMessage)
{
	ALarsSystem* Lars = GetLars();
	if (!Lars)
	{
		OutMessage = TEXT("This vessel has no LARS");
		return false;
	}
	switch (Action)
	{
	case EVesselAction::LarsLaunch:				return Lars->RequestLaunch(OutMessage);
	case EVesselAction::LarsRecover:			return Lars->RequestRecovery(OutMessage);
	case EVesselAction::LarsHeaveCompensation:	Lars->ToggleHeaveCompensation(); OutMessage = TEXT("LARS: heave compensation toggled"); return true;
	default:									return false;
	}
}

void AVesselPawn::SetOperatorWinch(float Command)
{
	OperatorWinch = FMath::Clamp(Command, -1.0f, 1.0f);
	OperatorWinchUntil = GetWorld()->GetTimeSeconds() + 0.6;
}

void AVesselPawn::RequestVesselAction(EVesselAction Action)
{
	if (HasAuthority())
	{
		DoVesselAction(Action);
	}
	else
	{
		ServerVesselAction(Action);
	}
}

void AVesselPawn::ServerVesselAction_Implementation(EVesselAction Action)
{
	DoVesselAction(Action);
}

void AVesselPawn::DoVesselAction(EVesselAction Action)
{
	ALarsSystem* Lars = GetLars();
	FString Message;
	switch (Action)
	{
	case EVesselAction::ToggleAutopilot:
		bAutopilot = !bAutopilot;
		if (bAutopilot)
		{
			TargetHeading = Propulsion->GetHeadingDeg();	// hold the heading we have right now
			HeadingPID.Reset();
		}
		USimRecorderSubsystem::Event(this, GetRecordName(), TEXT("Autopilot"),
			bAutopilot ? FString::Printf(TEXT("on hold %.1f deg"), TargetHeading) : FString(TEXT("off")));
		break;
	case EVesselAction::Stop:
		ThrottleSetpoint = 0.0f;
		break;
	case EVesselAction::ToggleDP:
		if (DynamicPositioning->IsEngaged())
		{
			DynamicPositioning->Disengage();
			Notify(TEXT("DP off"));
		}
		else
		{
			// The DP takes the thrusters: lever to zero, autopilot off; it holds where the ship is now.
			ThrottleSetpoint = 0.0f;
			bAutopilot = false;
			DynamicPositioning->Engage();
			Notify(TEXT("DP on: holding this position and heading (touch the helm to take over)"));
		}
		USimRecorderSubsystem::Event(this, GetRecordName(), TEXT("DP"), DynamicPositioning->IsEngaged() ? TEXT("on") : TEXT("off"));
		break;
	case EVesselAction::LarsLaunch:
		if (Lars)
		{
			Lars->RequestLaunch(Message);
			Notify(Message);
		}
		break;
	case EVesselAction::LarsRecover:
		if (Lars)
		{
			Lars->RequestRecovery(Message);
			Notify(Message);
		}
		break;
	case EVesselAction::LarsHeaveCompensation:
		if (Lars)
		{
			Lars->ToggleHeaveCompensation();
		}
		break;
	}
}

void AVesselPawn::UnPossessed()
{
	// Nobody at the helm any more (e.g. a client left while holding a key): levers and winch stop where they are.
	LocalThrottle = LocalRudder = LocalWinch = 0.0f;
	ApplyHelm(FVesselHelmInput());
	Super::UnPossessed();
}

void AVesselPawn::ClientNotify_Implementation(const FString& Message)
{
	if (GEngine)
	{
		UMaritimeHudSubsystem::Line(this, 1099, 6.0f, FColor::Yellow, Message);
	}
}

void AVesselPawn::OnLook(const FInputActionValue& Value)
{
	const FVector2D Look = Value.Get<FVector2D>();
	AddControllerYawInput(Look.X);
	AddControllerPitchInput(-Look.Y);	// mouse up = look up
}

void AVesselPawn::OnToggleAutopilot(const FInputActionValue& Value)
{
	RequestVesselAction(EVesselAction::ToggleAutopilot);
}

void AVesselPawn::OnToggleDP(const FInputActionValue& Value)
{
	RequestVesselAction(EVesselAction::ToggleDP);
}

void AVesselPawn::OnNextVessel(const FInputActionValue& Value)
{
	// Clear the held keys so this vessel doesn't keep a key "pressed" after the player leaves it (and the winch
	// doesn't keep running): the next helm message carries zeros.
	LocalThrottle = LocalRudder = LocalWinch = 0.0f;
	SendHelm(0.25f);
	MaritimeControl::PossessNextDrivable(this, InputContext);
}

void AVesselPawn::OnFreeCamera(const FInputActionValue& Value)
{
	LocalThrottle = LocalRudder = LocalWinch = 0.0f;
	SendHelm(0.25f);
	MaritimeControl::ToggleFreeCamera(this, InputContext);
}

void AVesselPawn::Notify(const FString& Message)
{
	if (IsLocallyControlled())
	{
		if (GEngine)
		{
			UMaritimeHudSubsystem::Line(this, 1099, 6.0f, FColor::Yellow, Message);
		}
	}
	else if (HasAuthority() && Cast<APlayerController>(GetController()))
	{
		ClientNotify(Message);	// the operator is on another machine
	}
}

void AVesselPawn::OnLarsLaunch(const FInputActionValue& Value) { RequestVesselAction(EVesselAction::LarsLaunch); }
void AVesselPawn::OnLarsRecover(const FInputActionValue& Value) { RequestVesselAction(EVesselAction::LarsRecover); }
void AVesselPawn::OnLarsHeaveCompensation(const FInputActionValue& Value) { RequestVesselAction(EVesselAction::LarsHeaveCompensation); }
void AVesselPawn::OnWinch(const FInputActionValue& Value) { LocalWinch = Value.Get<float>(); }
void AVesselPawn::OnWinchReleased(const FInputActionValue& Value) { LocalWinch = 0.0f; }
void AVesselPawn::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);

	if (IsLocallyControlled())
	{
		SendHelm(DeltaSeconds);	// the helmsman is at this machine: hand the levers to whoever simulates
	}
	ALarsSystem* Lars = GetLars();
	if (HasAuthority() && Lars && OperatorWinchUntil > 0.0)
	{
		// A LARS operator at another station holds the winch lever; when the commands stop, so does the winch.
		const bool bHeld = GetWorld()->GetTimeSeconds() < OperatorWinchUntil;
		Lars->SetManualWinch(bHeld ? OperatorWinch : 0.0f);
		OperatorWinchUntil = bHeld ? OperatorWinchUntil : 0.0;
	}
	if (!HasAuthority())
	{
		// A client's copy: NetSync moves the hull; show the server's lever and rudder, and its LARS.
		Propulsion->SetThrottle(ThrottleSetpoint);
		Propulsion->SetRudder(RudderPosition);
		if (Lars)
		{
			Lars->ApplyNetState(LarsNet, NetSync->GetExtras(), 0);
		}
		if (IsLocallyControlled())
		{
			ShowReadouts();
		}
		return;
	}
	if (Lars && GetNetMode() != NM_Standalone)
	{
		Lars->GetNetState(LarsNet);
		TArray<float> Extras;
		Lars->AppendNetExtras(Extras);
		NetSync->SetExtras(Extras);
	}

	// Throttle lever: moves while W/S is held and stays where it is left (parked at zero while the DP has the thrusters).
	ThrottleSetpoint = DynamicPositioning->IsEngaged() ? 0.0f : FMath::Clamp(ThrottleSetpoint + ThrottleInput * ThrottleRate * DeltaSeconds, -1.0f, 1.0f);
	float Throttle = ThrottleSetpoint;
	if (Lars && Lars->GetState() != ELarsState::Stowed)
	{
		// ROV out of its stowage: the governor fades the thrust out between 70 % and 100 % of the creeping speed, in the
		// direction the ship is already moving (thrust against the motion, to stop, is always allowed).
		const float Speed = Propulsion->GetSpeedKnots();
		if (Throttle * Speed > 0.0f)
		{
			Throttle *= FMath::Clamp((RovDeployedMaxKn - FMath::Abs(Speed)) / (0.3f * RovDeployedMaxKn), 0.0f, 1.0f);
		}
	}
	Propulsion->SetThrottle(Throttle);

	// Rudder command: from the autopilot or from the helm (A/D).
	float RudderCommand = DynamicPositioning->IsEngaged() ? 0.0f : RudderInput;
	if (bAutopilot)
	{
		// Shortest way round: from 350 to 10 degrees is +20, not -340.
		const float Error = FMath::FindDeltaAngleDegrees(Propulsion->GetHeadingDeg(), TargetHeading);
		// For a fixed target, the error changes at minus the turning rate (derivative on measurement).
		RudderCommand = HeadingPID.Update(Error, -Propulsion->GetYawRateDeg(), DeltaSeconds);
	}

	// Steering gear: the rudder can't jump to a new angle, it swings toward the command at a limited speed.
	RudderPosition = FMath::FInterpConstantTo(RudderPosition, RudderCommand, DeltaSeconds, RudderRate);
	Propulsion->SetRudder(RudderPosition);

	// Only the vessel the player is driving shows its readouts (they share the same screen lines).
	if (IsLocallyControlled())
	{
		ShowReadouts();
	}
}

void AVesselPawn::ShowReadouts() const
{
	if (!GEngine)
	{
		return;
	}

	// Quick on-screen readouts for testing (a proper UMG HUD comes later). Fixed keys make each line update
	// in place instead of scrolling; time 0 = show for this frame only.
	const float Depth = Seabed.IsValid() ? Seabed->GetDepthAt(FVector2D(GetActorLocation())) : -1.0f;
	const FColor Info(140, 220, 255);

	// The panel draws the LAST line written at the top: the LARS console goes first (bottom block, its state line on
	// top of it), the vessel's name last (the bold title line).
	if (const ALarsSystem* Lars = GetLars())
	{
		TArray<FString> Lines;
		TArray<FColor> Colors;
		Lars->GetStatusLines(Lines, Colors);
		for (int32 i = Lines.Num() - 1; i >= 0; --i)
		{
			UMaritimeHudSubsystem::Line(this, 1019 - i, 0.0f, Colors[i], Lines[i]);
		}
	}
	ShowExtraReadouts();
	UMaritimeHudSubsystem::Line(this, 1007, 0.0f, FColor::Silver, TEXT("W/S throttle   A/D rudder   X stop   H autopilot   G DP   Tab next vehicle   Insert free camera   mouse look   I hud"));
	if (DynamicPositioning->IsEngaged())
	{
		const FVector F = DynamicPositioning->GetThrustFraction() * 100.0f;
		UMaritimeHudSubsystem::Line(this, 1009, 0.0f, DynamicPositioning->GetPositionErrorM() < 3.0f ? FColor::Green : FColor::Orange, FString::Printf(
			TEXT("DP ON     off station %.1f m   heading %05.1f (err %+.1f deg%s)   thrust fwd %+4.0f %%  side %+4.0f %%  turn %+4.0f %%"),
			DynamicPositioning->GetPositionErrorM(), FMath::Fmod(DynamicPositioning->GetTargetHeading() + 360.0f, 360.0f), DynamicPositioning->GetHeadingErrorDeg(),
			DynamicPositioning->bMinimumPowerHeading ? TEXT(", bow into the weather") : TEXT(""), F.X, F.Y, F.Z));
	}
	else
	{
		UMaritimeHudSubsystem::Line(this, 1009, 0.0f, FColor::Silver, TEXT("DP off    (G: hold this position and heading)"));
	}
	UMaritimeHudSubsystem::Line(this, 1006, 0.0f, Info, FString::Printf(TEXT("DEPTH     %6.1f m"), Depth));
	UMaritimeHudSubsystem::Line(this, 1005, 0.0f, bAutopilot ? FColor::Green : FColor::Silver,
		bAutopilot ? FString::Printf(TEXT("AUTOPILOT ON  hold %05.1f deg"), TargetHeading) : FString(TEXT("AUTOPILOT off")));
	UMaritimeHudSubsystem::Line(this, 1004, 0.0f, Info, FString::Printf(TEXT("RUDDER    %+5.1f deg"), Propulsion->GetRudderAngleDeg()));
	UMaritimeHudSubsystem::Line(this, 1003, 0.0f, Info, FString::Printf(TEXT("THROTTLE  %+4.0f %%"), Propulsion->GetThrottle() * 100.0f));
	UMaritimeHudSubsystem::Line(this, 1002, 0.0f, Info, FString::Printf(TEXT("HEADING   %05.1f deg   (%+.1f deg/s)"), Propulsion->GetHeadingDeg(), Propulsion->GetYawRateDeg()));
	UMaritimeHudSubsystem::Line(this, 1001, 0.0f, Info, FString::Printf(TEXT("SPEED     %5.1f kn"), Propulsion->GetSpeedKnots()));
	if (const UOceanSubsystem* Ocean = GetWorld()->GetSubsystem<UOceanSubsystem>())
	{
		// Surface current at the ship (3 m down): it sets the ship drifting unless something holds it.
		const FVector Flow = Ocean->GetCurrentVelocity(GetActorLocation() - FVector(0, 0, 300), Ocean->GetOceanTime());
		const float Kn = Flow.Size2D() / 51.444f;
		UMaritimeHudSubsystem::Line(this, 1008, 0.0f, Info, Kn < 0.05f ? FString(TEXT("CURRENT   slack"))
			: FString::Printf(TEXT("CURRENT   %.2f kn  toward %03.0f deg   (console: Current none/calm/moderate/strong)"), Kn,
				FMath::Fmod(FMath::RadiansToDegrees(FMath::Atan2(Flow.Y, Flow.X)) + 360.0f, 360.0f)));

		// Weather: true wind (forecast mean and the gust now), the anemometer's relative wind and its push, the sea.
		const FSeaState& Sea = Ocean->GetSeaState();
		const FVector Load = WindLoad->GetLoad() / 1000.0;
		const float RelAngle = WindLoad->GetRelativeWindAngleDeg();
		UMaritimeHudSubsystem::Line(this, 1031, 0.0f, Info, FString::Printf(
			TEXT("WIND      %.0f kn from %03.0f deg (now %.0f)   relative %.0f kn %.0f deg %s   push fwd %+.0f kN  side %+.0f kN"),
			Ocean->GetMeanWindKn(), FMath::Fmod(Sea.WindFromDeg + 360.0f, 360.0f), Ocean->GetWindNowKn(), WindLoad->GetRelativeWindKn(),
			FMath::Abs(RelAngle), RelAngle >= 0.0f ? TEXT("stbd") : TEXT("port"), Load.X, Load.Y));
		UMaritimeHudSubsystem::Line(this, 1032, 0.0f, Info, Ocean->IsSpectralSea()
			? FString::Printf(TEXT("SEA       Hs %.1f m   Tp %.1f s from %03.0f   swell %.1f m %.0f s from %03.0f   wave drift fwd %+.0f kN  side %+.0f kN   (console: Sea calm/slight/moderate/rough/veryrough, Wind <kn> [from])"),
				Ocean->GetSignificantWaveHeight(), Sea.PeakPeriod, FMath::Fmod(Sea.WindFromDeg + 360.0f, 360.0f), Sea.SwellHeight, Sea.SwellPeriod, FMath::Fmod(Sea.SwellFromDeg + 360.0f, 360.0f),
				WaveDrift->GetForce().X / 1000.0, WaveDrift->GetForce().Y / 1000.0)
			: FString::Printf(TEXT("SEA       Hs %.1f m (manual waves)   wave drift fwd %+.0f kN  side %+.0f kN"), Ocean->GetSignificantWaveHeight(),
				WaveDrift->GetForce().X / 1000.0, WaveDrift->GetForce().Y / 1000.0));
	}
	UMaritimeHudSubsystem::Line(this, 1000, 0.0f, FColor::White, VesselName);
}

// --- Data logging ----------------------------------------------------------------------------------------------------

FString AVesselPawn::GetRecordName() const
{
	return TEXT("vessel_") + GetClass()->GetName();
}

void AVesselPawn::GetRecordFields(TArray<FString>& Names, TArray<double>& Values) const
{
	auto Add = [&](const TCHAR* Name, double Value) { Names.Add(Name); Values.Add(Value); };

	const FVector Location = GetActorLocation();
	const FRotator Rotation = GetActorRotation();
	// Velocity over the ground in the vessel's own axes (what GNSS + gyro give): surge forward, sway to starboard.
	const FVector Body = Rotation.UnrotateVector(GetVelocity()) / 100.0;
	const UOceanSubsystem* Ocean = GetWorld()->GetSubsystem<UOceanSubsystem>();

	Add(TEXT("x_m"), Location.X / 100.0);
	Add(TEXT("y_m"), Location.Y / 100.0);
	Add(TEXT("z_m"), Location.Z / 100.0);
	Add(TEXT("heading_deg"), Propulsion->GetHeadingDeg());
	Add(TEXT("roll_deg"), Rotation.Roll);
	Add(TEXT("pitch_deg"), Rotation.Pitch);
	Add(TEXT("speed_kn"), Body.X * 1.94384);
	Add(TEXT("surge_ms"), Body.X);
	Add(TEXT("sway_ms"), Body.Y);
	Add(TEXT("heave_ms"), GetVelocity().Z / 100.0);
	Add(TEXT("yaw_rate_dps"), Propulsion->GetYawRateDeg());
	Add(TEXT("throttle"), Propulsion->GetThrottle());
	Add(TEXT("rudder_deg"), Propulsion->GetRudderAngleDeg());
	Add(TEXT("autopilot"), bAutopilot ? 1.0 : 0.0);
	Add(TEXT("dp_on"), DynamicPositioning->IsEngaged() ? 1.0 : 0.0);
	Add(TEXT("dp_offset_m"), DynamicPositioning->GetPositionErrorM());
	Add(TEXT("dp_heading_error_deg"), DynamicPositioning->GetHeadingErrorDeg());
	Add(TEXT("dp_thrust_surge"), DynamicPositioning->GetThrustFraction().X);
	Add(TEXT("dp_thrust_sway"), DynamicPositioning->GetThrustFraction().Y);
	Add(TEXT("dp_thrust_yaw"), DynamicPositioning->GetThrustFraction().Z);
	Add(TEXT("wind_now_kn"), Ocean ? Ocean->GetWindNowKn() : 0.0);
	Add(TEXT("wind_rel_kn"), WindLoad->GetRelativeWindKn());
	Add(TEXT("wind_rel_deg"), WindLoad->GetRelativeWindAngleDeg());
	Add(TEXT("wind_surge_kN"), WindLoad->GetLoad().X / 1000.0);
	Add(TEXT("wind_sway_kN"), WindLoad->GetLoad().Y / 1000.0);
	Add(TEXT("wind_yaw_kNm"), WindLoad->GetLoad().Z / 1000.0);
	Add(TEXT("wave_drift_surge_kN"), WaveDrift->GetForce().X / 1000.0);
	Add(TEXT("wave_drift_sway_kN"), WaveDrift->GetForce().Y / 1000.0);
	Add(TEXT("target_heading_deg"), TargetHeading);
	Add(TEXT("water_z_m"), Ocean ? Ocean->GetWaterHeight(Location) / 100.0 : 0.0);
	Add(TEXT("seabed_depth_m"), Seabed.IsValid() ? Seabed->GetDepthAt(FVector2D(Location)) : -1.0);
}

void AVesselPawn::GetRecordInfo(TArray<FString>& Lines) const
{
	const FVector Size = HullBody->GetUnscaledBoxExtent() * 2.0 / 100.0;
	const double DesignDraft = MassKg / (1025.0 * Buoyancy->DisplacedVolume) * Size.Z;
	Lines.Add(TEXT("name=") + VesselName);
	Lines.Add(FString::Printf(TEXT("length_m=%.2f"), Size.X));
	Lines.Add(FString::Printf(TEXT("beam_m=%.2f"), Size.Y));
	Lines.Add(FString::Printf(TEXT("depth_m=%.2f"), Size.Z));
	Lines.Add(FString::Printf(TEXT("mass_t=%.1f"), MassKg / 1000.0));
	Lines.Add(FString::Printf(TEXT("block_coefficient=%.3f"), BlockCoefficient));
	Lines.Add(FString::Printf(TEXT("displaced_volume_m3=%.1f"), Buoyancy->DisplacedVolume));
	Lines.Add(FString::Printf(TEXT("design_draft_m=%.2f"), DesignDraft));
	Lines.Add(FString::Printf(TEXT("max_thrust_kN=%.1f"), Propulsion->MaxThrustKN));
	Lines.Add(FString::Printf(TEXT("max_rudder_deg=%.1f"), Propulsion->MaxRudderAngle));
	Lines.Add(FString::Printf(TEXT("surge_drag_kN_per_ms2=%.2f"), Propulsion->SurgeDrag));
	Lines.Add(FString::Printf(TEXT("sway_drag_kN_per_ms2=%.2f"), Propulsion->SwayDrag));
	Lines.Add(FString::Printf(TEXT("yaw_damping_MNm_per_rads=%.1f"), Propulsion->YawDamping));
	Lines.Add(FString::Printf(TEXT("added_mass_surge_sway_yaw=%.2f;%.2f;%.2f"),
		Propulsion->AddedMassSurge, Propulsion->AddedMassSway, Propulsion->AddedInertiaYaw));
}