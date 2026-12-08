// MaritimeSim - ROV launch and recovery system (A-frame LARS with TMS).

#include "Subsea/LarsSystem.h"
#include "Subsea/RovPawn.h"
#include "Subsea/ManipulatorArmComponent.h"
#include "Vessels/VesselPawn.h"
#include "Data/SimRecorderSubsystem.h"
#include "Vessels/VesselMeshBuilder.h"
#include "Environment/OceanSubsystem.h"
#include "Environment/Seabed.h"
#include "ProceduralMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Subsea/MarineCableComponent.h"
#include "CableComponent.h"	// only to remove leftovers of the old cables (BeginPlay)
#include "Materials/MaterialInterface.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "UObject/ConstructorHelpers.h"
#include "Engine/World.h"
#include "EngineUtils.h"

namespace
{
	constexpr double Gravity = 9.81;
	constexpr double TmsHalfHeight = 75.0;		// cm: the TMS is 1.5 m tall
	constexpr double TmsHalfWidth = 110.0;		// cm: 2.2 m square
	constexpr double LatchLength = 20.0;		// cm of umbilical between the docking head and the TMS when latched
	constexpr double SheaveDrop = 260.0;		// cm from the top of the A-frame to the bottom of the docking head
	constexpr double DockCaptureRange = 500.0;	// cm: the ROV must fly this close to the TMS to be pulled in
	constexpr double SlamCoefficient = 5.0;		// slamming coefficient for a flat-bottomed object (DNV-RP-H103: ~5)
}

ALarsSystem::ALarsSystem()
{
	PrimaryActorTick.bCanEverTick = true;
	PrimaryActorTick.TickGroup = TG_PostPhysics;	// read the ship's motion after physics moved it this frame

	RovClass = ARovPawn::StaticClass();

	Base = CreateDefaultSubobject<USceneComponent>(TEXT("Base"));
	RootComponent = Base;

	AFramePivot = CreateDefaultSubobject<USceneComponent>(TEXT("AFramePivot"));
	AFramePivot->SetupAttachment(Base);

	AFrameMesh = CreateDefaultSubobject<UProceduralMeshComponent>(TEXT("AFrameMesh"));
	AFrameMesh->SetupAttachment(AFramePivot);
	AFrameMesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);

	AFrameModelMesh = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("AFrameModelMesh"));
	AFrameModelMesh->SetupAttachment(AFramePivot);
	AFrameModelMesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	AFrameModelMesh->SetVisibility(false);

	Sheave = CreateDefaultSubobject<USceneComponent>(TEXT("Sheave"));
	Sheave->SetupAttachment(AFramePivot);

	// The TMS hangs in world space (absolute transform): it is moved by this class, not dragged by the ship.
	TmsMesh = CreateDefaultSubobject<UProceduralMeshComponent>(TEXT("TmsMesh"));
	TmsMesh->SetupAttachment(Base);
	TmsMesh->SetUsingAbsoluteLocation(true);
	TmsMesh->SetUsingAbsoluteRotation(true);
	TmsMesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);

	RovDock = CreateDefaultSubobject<USceneComponent>(TEXT("RovDock"));
	RovDock->SetupAttachment(TmsMesh);
	RovDock->SetRelativeLocation(FVector(0.0, 0.0, -TmsHalfHeight - 95.0 - 5.0));	// corrected for the real ROV in BeginPlay

	TetherAnchor = CreateDefaultSubobject<USceneComponent>(TEXT("TetherAnchor"));
	TetherAnchor->SetupAttachment(TmsMesh);
	TetherAnchor->SetRelativeLocation(FVector(0.0, 0.0, -TmsHalfHeight));

	// Cables: small simulations with water drag (UMarineCableComponent). They are pictures only: the loads come from
	// the physics of the hanging TMS, and the pull on a flying ROV from the ROV's own tether limit.
	// Named *Line (members and subobjects): the old engine Cable Components were "Umbilical"/"Tether", and the level saved
	// with the ship still holds those; a member of the old name was loaded as null (type mismatch) and crashed BeginPlay.
	UmbilicalLine = CreateDefaultSubobject<UMarineCableComponent>(TEXT("UmbilicalLine"));
	UmbilicalLine->SetupAttachment(Base);
	UmbilicalLine->DiameterMm = 32.0f;
	UmbilicalLine->DrawRadius = 3.0f;
	UmbilicalLine->Color = FColor(230, 175, 25);	// armoured umbilicals are often yellow, to be seen on deck and on camera

	TetherLine = CreateDefaultSubobject<UMarineCableComponent>(TEXT("TetherLine"));
	TetherLine->SetupAttachment(Base);
	TetherLine->DiameterMm = 25.0f;
	TetherLine->DrawRadius = 1.8f;
	TetherLine->WetWeightKgPerM = 0.05f;			// a tether is made near neutral in water: it floats in loose curves
	TetherLine->MassKgPerM = 0.6f;
	TetherLine->Color = FColor(235, 110, 25);
	TetherLine->SetVisibility(false);

	RecoveryMarker = CreateDefaultSubobject<UProceduralMeshComponent>(TEXT("RecoveryMarker"));
	RecoveryMarker->SetupAttachment(Base);
	RecoveryMarker->SetUsingAbsoluteLocation(true);
	RecoveryMarker->SetUsingAbsoluteRotation(true);
	RecoveryMarker->SetUsingAbsoluteScale(true);
	RecoveryMarker->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	RecoveryMarker->SetCastShadow(false);
	RecoveryMarker->SetVisibility(false);

	static ConstructorHelpers::FObjectFinder<UMaterialInterface> Paint(TEXT("/Game/Materials/M_ShipPaint.M_ShipPaint"));
	if (Paint.Succeeded())
	{
		PaintMaterial = Paint.Object;
	}
	static ConstructorHelpers::FObjectFinder<UMaterialInterface> Zone(TEXT("/Game/Materials/M_ZoneMarker.M_ZoneMarker"));
	if (Zone.Succeeded())
	{
		ZoneMaterial = Zone.Object;
	}
}

void ALarsSystem::OnConstruction(const FTransform& Transform)
{
	Super::OnConstruction(Transform);

	ApplyConfiguration();

	// Editor preview: A-frame inboard, package sitting on deck.
	AFrameAngle = InboardAngle;
	AFramePivot->SetRelativeRotation(FRotator(AFrameAngle, 0.0, 0.0));
	UmbilicalLength = StowedLength;
	State = ELarsState::Stowed;
	UpdateTms(0.0f, true);
}

double ALarsSystem::LiftHalfHeight() const
{
	// With a TMS, the umbilical ends on top of the TMS; without, on a small termination on the ROV itself.
	return bUseTms ? TmsHalfHeight : 15.0;
}

double ALarsSystem::SheaveHeight() const
{
	return Sheave->GetRelativeLocation().Z;
}

void ALarsSystem::ApplyConfiguration()
{
	const bool bModel = AFrameModel != nullptr;
	if (bModel)
	{
		// The model's legs are not upright as built: they lean by this angle (positive = top aft). The pivot angle is
		// measured from upright, so at this angle the A-frame appears exactly where it is in the ship model.
		const double Lean = FMath::RadiansToDegrees(FMath::Atan2(-AFrameTopInBase.X, AFrameTopInBase.Z));
		const FTransform PivotAtRest(FRotator(Lean, 0.0, 0.0));
		AFrameModelMesh->SetStaticMesh(AFrameModel);
		AFrameModelMesh->SetRelativeTransform(AFrameModelInBase.GetRelativeTransform(PivotAtRest));
		Sheave->SetRelativeLocation(FVector(0.0, 0.0, AFrameTopInBase.Size() - 40.0));
	}
	else
	{
		Sheave->SetRelativeLocation(FVector(0.0, 0.0, LegHeight - SheaveDrop));
	}
	AFrameMesh->SetVisibility(!bModel);
	AFrameModelMesh->SetVisibility(bModel);
	TmsMesh->SetVisibility(bUseTms);
	BuildMeshes();

	// Stack under the docking head: [TMS or termination] then the ROV latched below it.
	RovDock->SetRelativeLocation(FVector(0.0, 0.0, -LiftHalfHeight() - RovHeight * 0.5 - 5.0));
	TetherAnchor->SetRelativeLocation(FVector(0.0, 0.0, -LiftHalfHeight()));
	StowedLength = FMath::Max(FMath::Cos(FMath::DegreesToRadians(InboardAngle)) * SheaveHeight()
		- (RovHeight + 5.0 + 2.0 * LiftHalfHeight()) - 5.0, LatchLength + 10.0);
}

void ALarsSystem::BuildMeshes()
{
	const FColor Yellow(232, 172, 24), Grey(70, 72, 74), Black(18, 18, 18), Orange(215, 95, 30), Dark(45, 48, 52);
	auto Build = [this](UProceduralMeshComponent* Target, TFunctionRef<void(FVesselMeshBuilder&)> AddParts)
	{
		FVesselMeshBuilder Mesh;
		AddParts(Mesh);
		Mesh.Finish();
		Target->CreateMeshSection(0, Mesh.Vertices, Mesh.Triangles, Mesh.Normals, Mesh.UVs, Mesh.Colors, TArray<FProcMeshTangent>(), false);
		if (PaintMaterial)
		{
			Target->SetMaterial(0, PaintMaterial);
		}
	};

	// A-frame, built upright in pivot space; the pivot's pitch swings it.
	Build(AFrameMesh, [&](FVesselMeshBuilder& Mesh)
	{
		const double HalfSpacing = LegSpacing * 0.5;
		for (const double Side : { -1.0, 1.0 })
		{
			Mesh.AddBox(FTransform(FVector(0, Side * HalfSpacing, LegHeight * 0.5)), FVector(70, 70, LegHeight), Yellow);
			Mesh.AddBox(FTransform(FVector(0, Side * HalfSpacing, 20)), FVector(120, 110, 40), Grey);	// hinge foot
		}
		Mesh.AddBox(FTransform(FVector(0, 0, LegHeight)), FVector(80, LegSpacing + 80, 80), Yellow);	// top beam
		Mesh.AddBox(FTransform(FVector(0, 0, LegHeight - 110)), FVector(70, 70, 140), Grey);			// sheave block
		Mesh.AddBox(FTransform(FVector(0, 0, LegHeight - 220)), FVector(140, 140, 80), Dark);			// docking head
		Mesh.AddBox(FTransform(FVector(0, 0, LegHeight - 175)), FVector(150, 150, 10), Orange);		// latch ring
	});

	// Top-hat TMS: the body houses the tether winch; the ROV latches underneath.
	Build(TmsMesh, [&](FVesselMeshBuilder& Mesh)
	{
		Mesh.AddBox(FTransform(FVector::ZeroVector), FVector(TmsHalfWidth * 2, TmsHalfWidth * 2, TmsHalfHeight * 2), Orange);
		Mesh.AddBox(FTransform(FVector(0, 0, TmsHalfHeight + 12)), FVector(40, 40, 25), Black);			// umbilical termination
		Mesh.AddBox(FTransform(FVector(0, 0, -TmsHalfHeight + 7)), FVector(TmsHalfWidth * 2 + 16, TmsHalfWidth * 2 + 16, 14), Black);	// bumper
		Mesh.AddBox(FTransform(FVector(TmsHalfWidth + 2, 0, 0)), FVector(4, 120, 80), Dark);				// tether drum access
	});
}

void ALarsSystem::BeginPlay()
{
	Super::BeginPlay();

	// The ship carrying this LARS sets it up first (A-frame model, limits, TMS or not): see AVesselPawn::ConfigureLars.
	if (AVesselPawn* Host = Cast<AVesselPawn>(GetParentActor()))
	{
		Host->ConfigureLars(*this);
	}
	ApplyConfiguration();
	AFrameAngle = InboardAngle;
	AFramePivot->SetRelativeRotation(FRotator(AFrameAngle, 0.0, 0.0));
	UmbilicalLength = StowedLength;
	State = ELarsState::Stowed;
	PrevSheaveZ = Sheave->GetComponentLocation().Z;
	UpdateTms(0.0f, true);
	PrevTmsZ = TmsMesh->GetComponentLocation().Z;

	// The umbilical's weight in water is the LARS' own figure; its mass in air adds the water a cable that size displaces.
	UmbilicalLine->WetWeightKgPerM = UmbilicalWetKgPerM;
	UmbilicalLine->MassKgPerM = UmbilicalWetKgPerM + 1025.0f * PI * FMath::Square(UmbilicalLine->DiameterMm / 2000.0f);
	if (PaintMaterial)
	{
		UmbilicalLine->SetMaterial(0, PaintMaterial);
		TetherLine->SetMaterial(0, PaintMaterial);
	}
	BuildZoneMarker();

	// The level was saved when the cables were the engine's Cable Components ("Umbilical", "Tether"). The saved copy of
	// this LARS can still bring them back as stray components: a second, frozen cable hanging from the A-frame (seen in
	// the stage 21 pictures). Remove any that turn up.
	TInlineComponentArray<UCableComponent*> Stray(this);
	for (UCableComponent* Old : Stray)
	{
		UE_LOG(LogTemp, Display, TEXT("[LARS] removed a leftover engine cable component '%s' (from the saved level)"), *Old->GetName());
		Old->DestroyComponent();
	}

	// The ROV starts parked in the TMS on deck. Only the server creates it; clients receive it (replicated).
	if (RovClass && GetNetMode() != NM_Client)
	{
		FActorSpawnParameters Params;
		Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		if (ARovPawn* NewRov = GetWorld()->SpawnActor<ARovPawn>(RovClass, RovDock->GetComponentTransform(), Params))
		{
			Rov = NewRov;
			NewRov->SetHomeVessel(GetParentActor());
			// Stack geometry from the real vehicle: the ROV hangs latched right under the TMS / termination.
			RovHeight = NewRov->GetBodyHalfHeight() * 2.0;
			ApplyConfiguration();
			UmbilicalLength = StowedLength;
			UpdateTms(0.0f, true);
			NewRov->DockTo(RovDock, true);
		}
	}
}

bool ALarsSystem::IsRovDocked() const
{
	return Rov.IsValid() && Rov->IsDocked();
}

bool ALarsSystem::IsTmsRigid() const
{
	// On deck, being lifted off it, or held in the docking head: the TMS moves with the ship.
	return State == ELarsState::Stowed || State == ELarsState::LiftingToLatch || State == ELarsState::Overboarding
		|| State == ELarsState::Inboarding || State == ELarsState::LoweringToDeck || UmbilicalLength <= LatchLength + 1.0;
}

double ALarsSystem::GetTmsDepthM() const
{
	const UOceanSubsystem* Ocean = GetWorld()->GetSubsystem<UOceanSubsystem>();
	const double SeaLevel = Ocean ? Ocean->GetSeaLevel() : 0.0;
	return (SeaLevel - TmsMesh->GetComponentLocation().Z) / 100.0;
}

double ALarsSystem::GetWorkingDepthM() const
{
	// Park the TMS a set distance above the seabed under the ship (from the echo sounder), within limits.
	double WaterDepth = MaxWorkingDepth + WorkingClearance;
	for (TActorIterator<ASeabed> It(GetWorld()); It; ++It)
	{
		WaterDepth = It->GetDepthAt(FVector2D(TmsMesh->GetComponentLocation()));
		break;
	}
	return FMath::Clamp(WaterDepth - WorkingClearance, 10.0, double(MaxWorkingDepth));
}

// --- Main loop --------------------------------------------------------------------------------------------------

void ALarsSystem::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	if (DeltaSeconds <= 0.0f)
	{
		return;
	}
	if (GetNetMode() == NM_Client)
	{
		// A client's copy: the host vessel pushes the server's state (ApplyNetState); here only find our ROV
		// among the replicated ones and keep the cables drawn between the parts.
		if (!Rov.IsValid())
		{
			for (TActorIterator<ARovPawn> It(GetWorld()); It; ++It)
			{
				if (It->GetHomeVessel() && It->GetHomeVessel() == GetParentActor())
				{
					Rov = *It;
					RovHeight = It->GetBodyHalfHeight() * 2.0;
					break;
				}
			}
		}
		UpdateCables();
		UpdateZoneMarker();
		return;
	}

	UpdateWeatherLimits(DeltaSeconds);

	// Arcade mode on its ROV: the whole launch and recovery runs 4x faster (A-frame, winch, waits).
	const float Speed = (Rov.IsValid() && Rov->IsArcade()) ? 4.0f : 1.0f;
	double WinchCommand = 0.0;	// m/s, positive = paying out (lowering)
	UpdateStateMachine(DeltaSeconds * Speed, WinchCommand);
	WinchCommand *= Speed;
	AFramePivot->SetRelativeRotation(FRotator(AFrameAngle, 0.0, 0.0));

	// Active Heave Compensation: the A-frame tip goes up and down with the ship. To keep the TMS still, the
	// winch pays out when the tip rises and hauls in when it falls: length rate += tip vertical speed.
	// Only while the TMS hangs free under water (in air near the ship it is held in the docking head).
	const double SheaveZ = Sheave->GetComponentLocation().Z;
	const double SheaveVz = (SheaveZ - PrevSheaveZ) / DeltaSeconds;	// cm/s
	PrevSheaveZ = SheaveZ;

	CompensationSpeed = 0.0;
	if (bHeaveCompensation && !IsTmsRigid() && GetTmsDepthM() > LiftHalfHeight() / 100.0 + 1.0)
	{
		CompensationSpeed = FMath::Clamp(SheaveVz / 100.0, -double(MaxCompensationSpeed), double(MaxCompensationSpeed));
	}
	UmbilicalLength = FMath::Max(UmbilicalLength + (WinchCommand + CompensationSpeed) * 100.0 * DeltaSeconds, LatchLength);

	UpdateTms(DeltaSeconds, false);
	UpdateTension(DeltaSeconds);
	UpdateCables();
	UpdateZoneMarker();
	LogChanges();
}

void ALarsSystem::UpdateStateMachine(float DeltaSeconds, double& WinchCommand)
{
	const UOceanSubsystem* Ocean = GetWorld()->GetSubsystem<UOceanSubsystem>();
	const FVector Tms = TmsMesh->GetComponentLocation();
	const double WaterZ = Ocean ? Ocean->GetWaterHeight(Tms) : 0.0;
	double StackBottom = Tms.Z - LiftHalfHeight() - (IsRovDocked() ? RovHeight : 0.0);
	double StackTop = Tms.Z + LiftHalfHeight();
	if (!bUseTms && Rov.IsValid() && !Rov->IsDocked())
	{
		// No TMS, the ROV hanging on the umbilical below the termination: what crosses the surface is the ROV itself.
		StackBottom = FMath::Min(StackBottom, Rov->GetActorLocation().Z - RovHeight * 0.5);
	}
	// Splash zone: any part of the TMS/ROV within 1 m of the (wavy) surface.
	const bool bInSplashZone = StackBottom < WaterZ + 100.0 && StackTop > WaterZ - 100.0;
	const bool bAboveWater = StackBottom >= WaterZ + 100.0;

	// Manual winch (operator joystick / arrow keys): takes over from the automatic lowering and recovery while
	// the package is in the water, as on a real LARS console. Slow in the splash zone, stops short of the
	// docking head (the final latching is part of the automatic recovery, K).
	const bool bManualAllowed = State == ELarsState::Lowering || State == ELarsState::AtDepth || State == ELarsState::Recovering;
	if (bManualAllowed && FMath::Abs(ManualWinch) > 0.05f)
	{
		State = ELarsState::AtDepth;
		double HaulIn = (bInSplashZone ? SplashZoneSpeed : WinchSpeed) * ManualWinch;	// m/s, + = up
		if (HaulIn > 0.0 && UmbilicalLength <= LatchLength + 100.0)
		{
			HaulIn = 0.0;
		}
		if (HaulIn < 0.0 && (GetTmsDepthM() >= MaxWorkingDepth || UmbilicalLength >= UmbilicalOnDrum * 100.0))
		{
			HaulIn = 0.0;
		}
		// No TMS, ROV flying: hauling in only takes up the slack. Once the umbilical is taut the winch stops (it would
		// drag the ROV through the water - what the recovery ring exists to avoid). Found by the playtest monkey: the
		// lever held up reeled the umbilical in to 1.7 m with the ROV 40 m away.
		if (HaulIn > 0.0 && !bUseTms && Rov.IsValid() && !Rov->IsDocked() && !Rov->IsDocking()
			&& UmbilicalLength + RovHangOffset <= FVector::Dist(Rov->GetActorLocation(), Sheave->GetComponentLocation()) - 50.0)
		{
			HaulIn = 0.0;
			if (!bWinchStalled)
			{
				bWinchStalled = true;
				USimRecorderSubsystem::Event(this, TEXT("lars"), TEXT("WinchStalled"), TEXT("umbilical taut, ROV out"));
			}
		}
		else
		{
			bWinchStalled = false;
		}
		WinchCommand = -HaulIn;
		return;
	}
	bWinchStalled = false;

	switch (State)
	{
	case ELarsState::Stowed:
		break;

	case ELarsState::AtDepth:
		// No TMS, ROV flying: auto slack. Umbilical wanted = straight distance to the ROV + the slack bight; the
		// winch runs proportionally to the difference, with a 1 m dead band so it doesn't hunt back and forth.
		if (!bUseTms && bAutoSlack && Rov.IsValid() && !Rov->IsDocked())
		{
			const double Distance = (Rov->GetActorLocation() - Sheave->GetComponentLocation()).Size();	// cm
			const double Error = (Distance + UmbilicalSlack * 100.0 - UmbilicalLength - RovHangOffset) / 100.0;	// m, + = pay out
			if (FMath::Abs(Error) > 1.0)
			{
				WinchCommand = FMath::Clamp(Error * 0.5, -double(WinchSpeed), double(WinchSpeed));
			}
			if (WinchCommand > 0.0 && UmbilicalLength >= UmbilicalOnDrum * 100.0)
			{
				WinchCommand = 0.0;	// all the umbilical is out: the ROV is at its excursion limit
			}
		}
		break;

	case ELarsState::LiftingToLatch:
		WinchCommand = -LatchSpeed;
		if (UmbilicalLength <= LatchLength + 0.5)
		{
			UmbilicalLength = LatchLength;
			State = ELarsState::Overboarding;
		}
		break;

	case ELarsState::Overboarding:
		AFrameAngle = FMath::FInterpConstantTo(AFrameAngle, OutboardAngle, DeltaSeconds, AFrameSpeed);
		if (FMath::IsNearlyEqual(AFrameAngle, OutboardAngle, 0.01f) && bGo)
		{
			State = ELarsState::Lowering;	// release from the docking head only within limits
		}
		break;

	case ELarsState::Lowering:
		if (bAboveWater && !bGo)
		{
			WinchCommand = 0.0;	// hold above the water and wait for the weather window
		}
		else if (GetTmsDepthM() >= (bUseTms ? GetWorkingDepthM() : double(DirectLaunchDepth)))
		{
			State = ELarsState::AtDepth;
		}
		else
		{
			WinchCommand = bInSplashZone ? SplashZoneSpeed : WinchSpeed;
		}
		break;

	case ELarsState::Recovering:
		// Slow through the splash zone and for the last meters into the docking head.
		WinchCommand = -(bInSplashZone ? SplashZoneSpeed : (UmbilicalLength < LatchLength + 300.0 ? LatchSpeed : WinchSpeed));
		if (bInSplashZone && !bGo)
		{
			WinchCommand = 0.0;	// hold below the splash zone until the motion calms down
		}
		// Without a TMS the ROV is still on the umbilical. While there is slack, hauling in only takes it up, wherever the
		// ROV is (within 1.5 x the ring). When the cable comes taut the winch takes the ROV's weight: from then on the ROV
		// hangs from the lift point (DockTo eases it in and attaches it) and is lifted. The weight is taken only with the ROV
		// right under the A-frame (RecoveryLiftRadius, 2 m; the 4 m ring is where the recovery is accepted): hauling a
		// near-neutral ROV in on a slanted cable drags it sideways at ~winch speed x sin(angle) - from 5 m out on 12 m of
		// cable, 0.6 m/s (playtest, stage 21: the ship drifted without DP while the slack came in). Until then the operator
		// waits and the pilot centres it. Once lifting, it carries on while the ROV stays within 1.5 x the ring.
		// DockTo only once: it restarts the ROV's 2 s ease, and calling it every frame (before stage 21) restarted it every
		// frame - the ROV crept toward the latch and hung 2-3 m off it for the whole lift.
		bRecoveryHeld = false;
		if (!bUseTms && Rov.IsValid() && !Rov->IsDocked() && !Rov->IsDocking())
		{
			const FVector RovAt = Rov->GetActorLocation();
			const FVector SheaveAt = Sheave->GetComponentLocation();
			const double Across = FVector::Dist2D(RovAt, SheaveAt);
			const double SlackCm = UmbilicalLength + RovHangOffset + 50.0 - FVector::Dist(RovAt, SheaveAt);
			const bool bAtLiftPoint = (RovAt - RovDock->GetComponentLocation()).Size() < 250.0;
			const bool bTaut = SlackCm < 150.0 || bAtLiftPoint;
			if (!bRecoveryLifting && bTaut && Across <= RecoveryLiftRadius * 100.0)
			{
				bRecoveryLifting = true;
				USimRecorderSubsystem::Event(this, TEXT("lars"), TEXT("RecoveryLifting"), FString::Printf(TEXT("%.1f m across"), Across / 100.0));
			}
			// Nobody centring it (a hands-off ROV, a solo player recovering from the ship): after RecoveryWaitSeconds the
			// operator takes the weight anyway, and the ROV swings in under the A-frame as it is lifted. In water the hanging
			// ROV settles in ~8 s, so from the ring's edge (4 m) that is ~0.5 m/s across. Waiting for ever stalled the controls
			// playtest for 300 s: the robot parks the ROV in the ring and goes back to the ship; without DP the ship drifted,
			// the hands-off ROV floated up and was towed along 4-6 m off the A-frame (outside the ring, on a taut cable).
			const bool bWaitingForCentre = !bRecoveryLifting && bTaut && Across > RecoveryLiftRadius * 100.0;
			const double Now = GetWorld()->GetTimeSeconds();
			if (!bWaitingForCentre)
			{
				RecoveryWaitStart = -1.0;
			}
			else if (RecoveryWaitStart < 0.0)
			{
				RecoveryWaitStart = Now;
			}
			else if (Now - RecoveryWaitStart >= RecoveryWaitSeconds)
			{
				bRecoveryLifting = true;
				RecoveryWaitStart = -1.0;
				USimRecorderSubsystem::Event(this, TEXT("lars"), TEXT("RecoveryLifting"), FString::Printf(TEXT("%.1f m across, after waiting %.0f s"), Across / 100.0, RecoveryWaitSeconds));
			}
			bRecoveryHeld = Across > RecoveryZoneRadius * 150.0 || (!bRecoveryLifting && bTaut && Across > RecoveryLiftRadius * 100.0);
			if (bRecoveryLifting && bAtLiftPoint)
			{
				Rov->DockTo(RovDock);
			}
		}
		if (bRecoveryHeld)
		{
			WinchCommand = 0.0;
		}
		if (UmbilicalLength <= LatchLength + 0.5)
		{
			UmbilicalLength = LatchLength;
			State = ELarsState::Inboarding;
		}
		break;

	case ELarsState::Inboarding:
		AFrameAngle = FMath::FInterpConstantTo(AFrameAngle, InboardAngle, DeltaSeconds, AFrameSpeed);
		if (FMath::IsNearlyEqual(AFrameAngle, InboardAngle, 0.01f))
		{
			State = ELarsState::LoweringToDeck;
		}
		break;

	case ELarsState::LoweringToDeck:
		WinchCommand = LatchSpeed;
		if (UmbilicalLength >= StowedLength)
		{
			UmbilicalLength = StowedLength;
			State = ELarsState::Stowed;
		}
		break;
	}
}

void ALarsSystem::UpdateTms(float DeltaSeconds, bool bTeleport)
{
	const FTransform BaseTransform = Base->GetComponentTransform();
	const FVector SheaveLocation = Sheave->GetComponentLocation();

	FVector Location;
	FQuat Rotation;
	if (IsTmsRigid())
	{
		// Held by the deck or the docking head: hangs along the ship's own vertical and moves with it.
		Location = SheaveLocation - BaseTransform.GetUnitAxis(EAxis::Z) * (UmbilicalLength + LiftHalfHeight());
		Rotation = BaseTransform.GetRotation();
		TmsXY = FVector2D(Location);
	}
	else
	{
		// Hanging free: the umbilical is stiff along its length (vertical position exact), but sideways the TMS
		// lags behind the A-frame tip like a pendulum damped by the water (slow in water, quicker in air).
		const FVector Target = SheaveLocation - FVector(0.0, 0.0, UmbilicalLength + LiftHalfHeight());
		// In water a hanging ROV (near neutral: little weight to swing it back, a lot of water to push) settles far slower
		// than the heavy TMS (2 t in water); in air both swing in quickly.
		const double TimeConstant = GetTmsDepthM() > 1.0 ? (bUseTms ? 3.0 : 8.0) : 0.6;
		const double Alpha = bTeleport ? 1.0 : 1.0 - FMath::Exp(-DeltaSeconds / TimeConstant);
		if (!bUseTms && Rov.IsValid() && !Rov->IsDocked() && !Rov->IsDocking())
		{
			// No TMS, ROV flying: the lift point is on the ROV itself. Keep it there sideways, so when the recovery takes
			// the ROV's weight it hangs from where it is and then swings in under the A-frame like the pendulum it is,
			// instead of being slid sideways into a lift point waiting under the sheave (seen: 2-3 m in 2 s).
			TmsXY = FVector2D(Rov->GetActorLocation());
		}
		TmsXY += (FVector2D(Target) - TmsXY) * Alpha;
		Location = FVector(TmsXY, Target.Z);
		Rotation = FRotator(0.0, BaseTransform.Rotator().Yaw, 0.0).Quaternion();
	}
	TmsMesh->SetWorldLocationAndRotation(Location, Rotation);
}

void ALarsSystem::UpdateTension(float DeltaSeconds)
{
	// Vertical speed and acceleration of the TMS from its position history (finite differences). The
	// acceleration is smoothed: differentiating twice amplifies frame-to-frame noise.
	const FVector Tms = TmsMesh->GetComponentLocation();
	TmsVz = (Tms.Z - PrevTmsZ) / DeltaSeconds;										// cm/s
	const double RawAccel = (TmsVz - PrevTmsVz) / 100.0 / DeltaSeconds;				// m/s^2
	TmsAccel += (RawAccel - TmsAccel) * (1.0 - FMath::Exp(-DeltaSeconds / 0.3));
	PrevTmsZ = Tms.Z;
	PrevTmsVz = TmsVz;

	if (State == ELarsState::Stowed)
	{
		TensionKN = 0.0;	// sitting on deck: the deck carries the load
		return;
	}
	if (!bUseTms && Rov.IsValid() && !Rov->IsDocked() && !Rov->IsDocking())
	{
		// No TMS, ROV flying on the umbilical: the cable's own weight in the water plus whatever the ROV pulls on it at the end
		// of its length (zero with slack). Before stage 21 a flying ROV read only the weight: the ship could tow it at 9 kn and
		// the tension stayed at a few kN.
		TensionKN = (UmbilicalWetKgPerM * UmbilicalLength / 100.0 * Gravity + Rov->GetTetherPullN()) / 1000.0;
		return;
	}

	const UOceanSubsystem* Ocean = GetWorld()->GetSubsystem<UOceanSubsystem>();
	const double WaterZ = Ocean ? Ocean->GetWaterHeight(Tms) : 0.0;
	const bool bRovIn = IsRovDocked();
	const double Top = Tms.Z + LiftHalfHeight();
	const double Bottom = Tms.Z - LiftHalfHeight() - (bRovIn ? RovHeight : 0.0);
	const double Submerged = FMath::Clamp((WaterZ - Bottom) / (Top - Bottom), 0.0, 1.0);

	// Static load: weight in air, falling to the weight in water as the package submerges (buoyancy), plus the
	// umbilical hanging below the A-frame.
	const double MassInAir = (bUseTms ? TmsMassKg : 0.0) + (bRovIn ? Rov->MassKg : 0.0);
	const double WeightInWater = (bUseTms ? TmsWetWeightKg : 0.0) + (bRovIn ? -Rov->NetBuoyancyKg : 0.0);
	const double StaticKg = FMath::Lerp(MassInAir, WeightInWater, Submerged) + UmbilicalWetKgPerM * UmbilicalLength / 100.0;

	// Dynamic load: mass (plus the water dragged along, once submerged) times the vertical acceleration.
	// Without heave compensation, the TMS is jerked up and down with the ship and this term grows a lot.
	const double DynamicN = MassInAir * (1.0 + 0.8 * Submerged) * TmsAccel;

	// Slamming: when the flat bottom hits the water surface, the water must be pushed aside suddenly.
	// DNV-RP-H103 (the industry recommended practice for lifting through the splash zone):
	// F = 0.5 * rho * Cs * A * v^2, with v the relative vertical speed between the object and the water.
	double SlamN = 0.0;
	if (FMath::Abs(Bottom - WaterZ) < 50.0 && Ocean)
	{
		const double WaterVz = Ocean->GetWaterVelocity(FVector(Tms.X, Tms.Y, WaterZ), Ocean->GetOceanTime()).Z;
		const double Relative = FMath::Max((WaterVz - TmsVz) / 100.0, 0.0);	// water rising against the bottom
		const double Area = FMath::Square(2.0 * TmsHalfWidth / 100.0);
		SlamN = 0.5 * 1025.0 * SlamCoefficient * Area * Relative * Relative;
	}

	TensionKN = FMath::Max(0.0, StaticKg * Gravity + DynamicN + SlamN) / 1000.0;
}

void ALarsSystem::UpdateCables()
{
	// The cables simulate themselves (weight, water drag, current: UMarineCableComponent); here they get their ends and
	// their length every frame, from the winch and the vehicles.
	const FVector SheaveLocation = Sheave->GetComponentLocation();
	const FVector TmsTop = TmsMesh->GetComponentTransform().TransformPosition(FVector(0.0, 0.0, LiftHalfHeight() + 10.0));
	const bool bRovOut = Rov.IsValid() && !Rov->IsDocked();
	const FVector RovTop = Rov.IsValid() ? Rov->GetActorTransform().TransformPosition(FVector(0.0, 0.0, RovHeight * 0.5)) : TmsTop;

	UmbilicalLine->SetVisibility(State != ELarsState::Stowed || UmbilicalLength > 1.0);
	const bool bOnRov = !bUseTms && bRovOut;
	if (!bUseTms && Rov.IsValid())
	{
		// No TMS: the cable ends on the ROV. Latched in the docking head it ends on the lift point 45 cm above the ROV's top;
		// flying, on the top itself. Between the two the end moves at 0.5 m/s instead of jumping (a 45 cm jump in one frame,
		// both at the release and at the latch, read as a 60 m/s whip). Same on every machine: clients see the same states.
		const double LatchedLift = 2.0 * LiftHalfHeight() + 15.0;
		CableEndLift = FMath::FInterpConstantTo(CableEndLift, bOnRov ? 0.0 : LatchedLift, double(GetWorld()->GetDeltaSeconds()), 50.0);
		const FVector End = Rov->GetActorTransform().TransformPosition(FVector(0.0, 0.0, RovHeight * 0.5 + CableEndLift));
		if (bOnRov)
		{
			// Flying: what the winch paid out is how far the ROV can go (its tether limit, measured to its centre, half the
			// ROV below the cable's end). The drawn cable is that same length, so it hangs in a bight with the auto-slack and
			// is straight exactly when the ROV feels it pull.
			const double LimitCm = UmbilicalLength + RovHangOffset + 50.0;
			Rov->SetTetherMaxLength(LimitCm);
			UmbilicalLine->SetEnds(SheaveLocation, End);
			UmbilicalLine->SetLength(LimitCm - RovHeight * 0.5 - CableEndLift);
		}
		else
		{
			// Latched (or easing into the latch): the ROV's weight keeps it taut.
			UmbilicalLine->SetEnds(SheaveLocation, End);
			UmbilicalLine->SetLength(FMath::Max(UmbilicalLength - 10.0, FVector::Dist(SheaveLocation, End)));
		}
	}
	else
	{
		// Carrying the TMS (or the latched ROV): the weight keeps it taut, straight down to the lift point.
		UmbilicalLine->SetEnds(SheaveLocation, TmsTop);
		UmbilicalLine->SetLength(FMath::Max(UmbilicalLength - 10.0, FVector::Dist(SheaveLocation, TmsTop)));
	}

	TetherLine->SetVisibility(bUseTms && bRovOut);
	if (bUseTms && bRovOut)
	{
		// The TMS winch keeps a little slack in the tether automatically (pays out / hauls in as the ROV moves).
		const FVector Anchor = TetherAnchor->GetComponentLocation();
		TetherLine->SetEnds(Anchor, RovTop);
		TetherLine->SetLength(FMath::Min(FVector::Dist(Anchor, RovTop) * 1.08 + 200.0, double(TetherLength) * 100.0));
	}
}

// --- Recovery position --------------------------------------------------------------------------------------------

bool ALarsSystem::GetRecoveryZone(FVector& OutCentre, double& OutRadiusCm, double& OutHalfHeightCm) const
{
	// Shown while the ROV works and while it is being recovered: during the recovery the pilot keeps it in the ring (and
	// centres it under the A-frame) until the winch has its weight. (Only AtDepth before: the ring and its compass mark
	// vanished the moment the recovery started, and the robots, which steer by it, stopped centring the ROV.)
	if (!Rov.IsValid() || Rov->IsDocked() || Rov->IsDocking() || (State != ELarsState::AtDepth && State != ELarsState::Recovering))
	{
		return false;
	}
	if (bUseTms)
	{
		// Docking: just under the TMS, within the distance its tether winch can pull the ROV in from.
		OutCentre = RovDock->GetComponentLocation();
		OutRadiusCm = DockCaptureRange;
		OutHalfHeightCm = 300.0;
		return true;
	}
	// Under the A-frame, at the depth the ROV hung when it was lowered and released: clear of the hull and the
	// propellers, and straight below the sheave, so the winch lifts it vertically through the splash zone.
	const UOceanSubsystem* Ocean = GetWorld()->GetSubsystem<UOceanSubsystem>();
	const double SeaLevel = Ocean ? Ocean->GetSeaLevel() : 0.0;
	const FVector S = Sheave->GetComponentLocation();
	const double CentreDepth = DirectLaunchDepth * 100.0 + LiftHalfHeight() + 5.0 + RovHeight * 0.5;
	OutCentre = FVector(S.X, S.Y, SeaLevel - CentreDepth);
	OutRadiusCm = RecoveryZoneRadius * 100.0;
	OutHalfHeightCm = RecoveryZoneHeight * 50.0;
	return true;
}

double ALarsSystem::GetRovDistanceToRecoveryZone() const
{
	FVector Centre;
	double Radius = 0.0, HalfHeight = 0.0;
	if (!GetRecoveryZone(Centre, Radius, HalfHeight))
	{
		return -1.0;
	}
	const FVector P = Rov->GetActorLocation();
	if (bUseTms)
	{
		return FMath::Max(0.0, FVector::Dist(P, Centre) - Radius) / 100.0;
	}
	const double Across = FMath::Max(0.0, FVector::Dist2D(P, Centre) - Radius);
	const double Vertical = FMath::Max(0.0, FMath::Abs(P.Z - Centre.Z) - HalfHeight);
	return FMath::Sqrt(Across * Across + Vertical * Vertical) / 100.0;
}

bool ALarsSystem::IsRovInRecoveryZone() const
{
	return GetRovDistanceToRecoveryZone() == 0.0;
}

void ALarsSystem::BuildZoneMarker()
{
	// A see-through cylinder of radius 1 and height 1 (scaled to the zone), bright at the bottom and fading out toward
	// the top, with a solid band at the foot and a thin one at the rim: the "stand here" marker of a game. The fade is
	// in the vertex alpha, the colour in the material (yellow: go there; green: inside).
	constexpr int32 Sides = 48;
	// Alpha 255 is drawn solid; lower values become a sparser and sparser dither (the material is masked + dithered): a solid
	// band at the foot and a solid rim at the top read as two clean rings, the wall between them as a faint shimmer.
	const TPair<double, uint8> Rows[] = { { 0.0, 255 }, { 0.04, 255 }, { 0.045, 110 }, { 0.5, 30 }, { 0.96, 0 }, { 0.965, 255 }, { 1.0, 255 } };
	TArray<FVector> Vertices;
	TArray<int32> Triangles;
	TArray<FVector> Normals;
	TArray<FVector2D> UVs;
	TArray<FColor> Colors;
	for (int32 r = 0; r < UE_ARRAY_COUNT(Rows); ++r)
	{
		for (int32 s = 0; s <= Sides; ++s)
		{
			const double A = 2.0 * PI * s / Sides;
			const FVector Out(FMath::Cos(A), FMath::Sin(A), 0.0);
			Vertices.Add(Out + FVector(0.0, 0.0, Rows[r].Key));
			Normals.Add(Out);
			UVs.Add(FVector2D(double(s) / Sides, Rows[r].Key));
			Colors.Add(FColor(255, 255, 255, Rows[r].Value));
		}
	}
	for (int32 r = 0; r + 1 < UE_ARRAY_COUNT(Rows); ++r)
	{
		for (int32 s = 0; s < Sides; ++s)
		{
			const int32 A = r * (Sides + 1) + s, B = A + 1, C = A + Sides + 1, D = C + 1;
			Triangles.Append({ A, C, B, B, C, D });
		}
	}
	RecoveryMarker->CreateMeshSection(0, Vertices, Triangles, Normals, UVs, Colors, TArray<FProcMeshTangent>(), false);
	if (ZoneMaterial)
	{
		ZoneMaterialInstance = UMaterialInstanceDynamic::Create(ZoneMaterial, this);
		RecoveryMarker->SetMaterial(0, ZoneMaterialInstance);
	}
}

void ALarsSystem::UpdateZoneMarker()
{
	FVector Centre;
	double Radius = 0.0, HalfHeight = 0.0;
	const bool bShow = ZoneMaterialInstance && GetRecoveryZone(Centre, Radius, HalfHeight);
	RecoveryMarker->SetVisibility(bShow);
	if (!bShow)
	{
		return;
	}
	RecoveryMarker->SetWorldLocationAndRotation(Centre - FVector(0.0, 0.0, HalfHeight), FQuat::Identity);
	RecoveryMarker->SetWorldScale3D(FVector(Radius, Radius, 2.0 * HalfHeight));
	const bool bInside = IsRovInRecoveryZone();
	if (bInside != bZoneInsideShown)
	{
		bZoneInsideShown = bInside;
		// Inside: green and fainter, as the pilot's camera is now within the cylinder.
		ZoneMaterialInstance->SetVectorParameterValue(TEXT("Color"), bInside ? FLinearColor(0.15f, 1.0f, 0.3f) : FLinearColor(1.0f, 0.7f, 0.08f));
		ZoneMaterialInstance->SetScalarParameterValue(TEXT("Opacity"), bInside ? 0.8f : 1.0f);
	}
}

int32 ALarsSystem::GetWeatherWindowMinutes(FString* OutWhy) const
{
	const UOceanSubsystem* Ocean = GetWorld()->GetSubsystem<UOceanSubsystem>();
	if (!Ocean || Ocean->WeatherOutlook.Num() == 0)
	{
		return -2;
	}
	// The ship's own response per metre of wave height (RollPerHs, PitchPerHs: smoothed over minutes on the server and
	// replicated, so a client's LARS panel gives the same forecast). Before stage 21 round 3 it was the last 30 s alone:
	// one wave group in or out of the window swung the forecast from 1 to 26 minutes and back.
	// Going NO-GO is at the limits; GO again only below 90 % of them (as UpdateWeatherLimits decides).
	auto Breaks = [&](const FWeatherSample& S, FString& Why, float Scale)
	{
		Why.Reset();
		if (S.HsTotal > MaxSignificantWaveHeight * Scale) { Why = FString::Printf(TEXT("Hs %.1f m"), S.HsTotal); }
		else if (S.WindKn > MaxWindKn * Scale) { Why = FString::Printf(TEXT("wind %.0f kn"), S.WindKn); }
		else if (RollPerHs * S.HsTotal > MaxRoll * Scale) { Why = FString::Printf(TEXT("roll ~%.0f deg"), RollPerHs * S.HsTotal); }
		else if (PitchPerHs * S.HsTotal > MaxPitch * Scale) { Why = FString::Printf(TEXT("pitch ~%.0f deg"), PitchPerHs * S.HsTotal); }
		return !Why.IsEmpty();
	};
	FString Why;
	for (int32 i = 0; i < Ocean->WeatherOutlook.Num(); ++i)
	{
		// While GO: the first minute that breaks a limit. While NO-GO: the first minute that meets them all again.
		if (Breaks(Ocean->WeatherOutlook[i], Why, bGo ? 1.0f : GoAgainFraction) == bGo)
		{
			if (OutWhy)
			{
				*OutWhy = bGo ? Why : FString::Printf(TEXT("wind %.0f kn, Hs %.1f m"), Ocean->WeatherOutlook[i].WindKn, Ocean->WeatherOutlook[i].HsTotal);
			}
			return (i + 1) * FMath::Max(Ocean->OutlookStepMinutes, 1);
		}
	}
	return -1;
}

// --- Weather limits (GO / NO-GO) ----------------------------------------------------------------------------------

void ALarsSystem::UpdateWeatherLimits(float DeltaSeconds)
{
	const double Now = GetWorld()->GetTimeSeconds();
	const UOceanSubsystem* Ocean = GetWorld()->GetSubsystem<UOceanSubsystem>();
	const float PrevHs = CurrentHs;
	CurrentHs = Ocean ? Ocean->GetSignificantWaveHeight() : 0.0f;
	CurrentWindKn = Ocean ? Ocean->GetMeanWindKn() : 0.0f;
	if (FMath::Abs(CurrentHs - PrevHs) > 0.3f)
	{
		// A different sea at once (a preset or a scenario start; the dynamic weather changes it smoothly): the motion
		// recorded in the old one says nothing about this one. Start over, and judge it afresh.
		MotionTime.Reset();
		MotionRollPitch.Reset();
		bResponseKnown = false;
		bGo = true;
	}

	SampleTimer += DeltaSeconds;
	if (SampleTimer >= 0.2)
	{
		// Ship roll and pitch, as the MRU reports them: keep the last minute. (30 s before stage 21: the largest roll of
		// 30 s swings with every wave group, and the GO/NO-GO lamp blinked when the sea was near a limit.)
		SampleTimer = 0.0;
		const FRotator Attitude = Base->GetComponentRotation();
		MotionTime.Add(Now);
		MotionRollPitch.Add(FVector2D(FMath::Abs(Attitude.Roll), FMath::Abs(Attitude.Pitch)));
		while (MotionTime.Num() > 0 && Now - MotionTime[0] > 60.0)
		{
			MotionTime.RemoveAt(0, EAllowShrinking::No);
			MotionRollPitch.RemoveAt(0, EAllowShrinking::No);
		}
		MaxRollSeen = 0.0f;
		MaxPitchSeen = 0.0f;
		for (const FVector2D& RP : MotionRollPitch)
		{
			MaxRollSeen = FMath::Max(MaxRollSeen, float(RP.X));
			MaxPitchSeen = FMath::Max(MaxPitchSeen, float(RP.Y));
		}

		// The ship's response per metre of wave height, for the forecast: smoothed over ~90 s once there is a minute of
		// motion to go by (a first estimate from the first 20 s).
		const double Span = MotionTime.Num() > 1 ? MotionTime.Last() - MotionTime[0] : 0.0;
		if (Span > 20.0)
		{
			const float PerHs = 1.0f / FMath::Max(CurrentHs, 0.3f);
			if (!bResponseKnown)
			{
				RollPerHs = MaxRollSeen * PerHs;
				PitchPerHs = MaxPitchSeen * PerHs;
				bResponseKnown = true;
			}
			else if (Span > 55.0)
			{
				const float A = 1.0f - FMath::Exp(-0.2f / 90.0f);
				RollPerHs += (MaxRollSeen * PerHs - RollPerHs) * A;
				PitchPerHs += (MaxPitchSeen * PerHs - PitchPerHs) * A;
			}
		}
	}

	// Over a limit: NO-GO at once. Back to GO only once everything is under 90 % of the limits: a sea hovering at a limit
	// otherwise flips the lamp back and forth every few seconds (seen in the weather playtest, stage 21: NO-GO at 390 s,
	// GO at 450 s with the waves still growing). Real crews wait for the weather to settle, not for one quiet minute.
	auto Check = [&](float Scale, FString& Out)
	{
		Out.Reset();
		if (CurrentHs > MaxSignificantWaveHeight * Scale)
		{
			Out += FString::Printf(TEXT("Hs %.1f > %.1f m  "), CurrentHs, MaxSignificantWaveHeight * Scale);
		}
		if (CurrentWindKn > MaxWindKn * Scale)
		{
			Out += FString::Printf(TEXT("wind %.0f > %.0f kn  "), CurrentWindKn, MaxWindKn * Scale);
		}
		if (MaxRollSeen > MaxRoll * Scale)
		{
			Out += FString::Printf(TEXT("roll %.1f > %.1f deg  "), MaxRollSeen, MaxRoll * Scale);
		}
		if (MaxPitchSeen > MaxPitch * Scale)
		{
			Out += FString::Printf(TEXT("pitch %.1f > %.1f deg"), MaxPitchSeen, MaxPitch * Scale);
		}
		return Out.IsEmpty();
	};
	FString Over;
	if (!Check(1.0f, Over))
	{
		bGo = false;
		NoGoReason = Over;
	}
	else if (!bGo)
	{
		FString Easing;
		bGo = Check(GoAgainFraction, Easing);
		NoGoReason = bGo ? FString() : TEXT("easing, GO under 90 % of the limits: ") + Easing;
	}
	else
	{
		NoGoReason.Reset();
	}
}

// --- Commands ------------------------------------------------------------------------------------------------------

bool ALarsSystem::RequestLaunch(FString& OutMessage)
{
	if (State != ELarsState::Stowed)
	{
		OutMessage = TEXT("LARS: launch only from stowed (TMS on deck). Current: ") + GetStateText();
		return false;
	}
	if (!bGo)
	{
		OutMessage = TEXT("LARS: NO-GO, outside weather limits: ") + NoGoReason;
		return false;
	}
	if (!IsRovDocked())
	{
		OutMessage = TEXT("LARS: the ROV is not in the TMS");
		return false;
	}
	State = ELarsState::LiftingToLatch;
	OutMessage = bUseTms ? TEXT("LARS: launch started. Lifting the TMS into the docking head.") : TEXT("LARS: launch started. Lifting the ROV into the docking head.");
	return true;
}

bool ALarsSystem::RequestRecovery(FString& OutMessage)
{
	if (State != ELarsState::AtDepth)
	{
		OutMessage = TEXT("LARS: recovery only with the TMS at working depth. Current: ") + GetStateText();
		return false;
	}
	if (bUseTms && !IsRovDocked())
	{
		OutMessage = TEXT("LARS: the ROV is still out. Dock it in the TMS first (ROV pilot: L near the TMS).");
		return false;
	}
	// Without a TMS the winch hauls the ROV itself up into the docking head: an arm that is out would hit the frame
	// (same interlock as docking in a TMS). The pilot stows it first.
	if (!bUseTms && Rov.IsValid() && !Rov->IsDocked())
	{
		const UManipulatorArmComponent* Arm = Rov->GetManipulator();
		if (Arm && Arm->BaseMesh && !Arm->IsStowed())
		{
			OutMessage = TEXT("LARS: the ROV's manipulator is out. ROV pilot: stow it first (B), then recover.");
			return false;
		}
		// The recovery position: the winch lifts the ROV straight up from under the A-frame. Hauling it in from where
		// it happens to be would drag it sideways through the water and swing it into the stern.
		if (!IsRovInRecoveryZone())
		{
			OutMessage = FString::Printf(TEXT("LARS: the ROV is %.0f m from the recovery position. ROV pilot: fly into the yellow ring under the A-frame (about %.0f m deep), then call for recovery (L)."),
				GetRovDistanceToRecoveryZone(), DirectLaunchDepth + (LiftHalfHeight() + RovHeight * 0.5) / 100.0);
			return false;
		}
	}
	State = ELarsState::Recovering;
	bRecoveryHeld = false;
	bRecoveryLifting = false;
	RecoveryWaitStart = -1.0;
	OutMessage = bUseTms || IsRovDocked()
		? FString(TEXT("LARS: recovery started. Hauling in the umbilical."))
		: FString(TEXT("LARS: ROV in the recovery position. Recovery started: hauling in the slack, then lifting it straight up."));
	return true;
}

void ALarsSystem::ToggleHeaveCompensation()
{
	bHeaveCompensation = !bHeaveCompensation;
}

bool ALarsSystem::RequestRovLaunch(FString& OutMessage)
{
	if (!Rov.IsValid() || !Rov->IsDocked())
	{
		OutMessage = TEXT("ROV is not docked in the TMS");
		return false;
	}
	if (State != ELarsState::AtDepth)
	{
		OutMessage = TEXT("TMS not at working depth yet. LARS: ") + GetStateText() + TEXT("  (on the support vessel: L to launch)");
		return false;
	}
	if (bUseTms)
	{
		Rov->Undock(TetherAnchor, TetherLength * 100.0f);
		OutMessage = TEXT("ROV launched from the TMS. Tether paying out.");
	}
	else
	{
		// The ROV's centre hangs below the end of the umbilical: keep that distance in the limit, or the "taut" cable
		// would snap the ROV upward the moment it is released (measured: +1.25 m/s, 2.5 m up before the pilot can act).
		RovHangOffset = FMath::Max(0.0, (Rov->GetActorLocation() - Sheave->GetComponentLocation()).Size() - UmbilicalLength);
		Rov->Undock(Sheave, UmbilicalLength + RovHangOffset + 50.0);
		OutMessage = bAutoSlack
			? FString::Printf(TEXT("ROV released. Winch on auto slack: pays out as the ROV flies (%.0f m of slack, %.0f m on the drum)."), UmbilicalSlack, UmbilicalOnDrum)
			: FString(TEXT("ROV released from the docking head. Winch operator: pay out umbilical (down arrow) as it flies."));
	}
	// Hands-off, the slightly buoyant ROV would rise 0.3 m/s straight back to the surface (measured): hold the depth.
	Rov->EngageDepthHold();
	OutMessage += FString::Printf(TEXT(" Depth hold on at %.1f m (move up/down to take over)."), Rov->GetDepthM());
	return true;
}

bool ALarsSystem::RequestRovDock(FString& OutMessage)
{
	if (!Rov.IsValid() || Rov->IsDocked())
	{
		OutMessage = TEXT("ROV is already docked");
		return false;
	}
	if (Rov->IsDocking())
	{
		OutMessage = TEXT("Already docking: the ROV is being pulled into the latch");	// a second L must not restart it
		return false;
	}
	if (!bUseTms)
	{
		// No TMS: the pilot calls "ready for recovery" from the recovery position; the LARS checks it and hauls in (the
		// same request as K on the LARS console, so a pilot alone can do it, and a LARS operator still can).
		if (State == ELarsState::Recovering)
		{
			OutMessage = TEXT("LARS: already recovering");
			return false;
		}
		return RequestRecovery(OutMessage);
	}
	const double Distance = (Rov->GetActorLocation() - RovDock->GetComponentLocation()).Size();
	if (Distance > DockCaptureRange)
	{
		OutMessage = FString::Printf(TEXT("Too far from the TMS to dock: %.1f m (needs < %.0f m). Fly under the TMS."),
			Distance / 100.0, DockCaptureRange / 100.0);
		return false;
	}
	Rov->DockTo(RovDock);
	OutMessage = TEXT("Docking: the TMS is hauling in the tether.");
	return true;
}

// --- Scenarios ----------------------------------------------------------------------------------------------------

void ALarsSystem::ResetStowed()
{
	State = ELarsState::Stowed;
	ManualWinch = 0.0f;
	AFrameAngle = InboardAngle;
	AFramePivot->SetRelativeRotation(FRotator(AFrameAngle, 0.0, 0.0));
	UmbilicalLength = StowedLength;
	PrevSheaveZ = Sheave->GetComponentLocation().Z;
	UpdateTms(0.0f, true);
	if (Rov.IsValid())
	{
		Rov->DockTo(RovDock, true);
	}
	UpdateCables();
}

void ALarsSystem::QuickDeploy(const FVector& RovLocation, float RovYawDeg)
{
	if (!Rov.IsValid())
	{
		return;
	}
	AFrameAngle = OutboardAngle;
	AFramePivot->SetRelativeRotation(FRotator(AFrameAngle, 0.0, 0.0));
	ManualWinch = 0.0f;
	State = ELarsState::AtDepth;
	const double Reach = (RovLocation - Sheave->GetComponentLocation()).Size();
	UmbilicalLength = FMath::Min(Reach + UmbilicalSlack * 100.0, UmbilicalOnDrum * 100.0);
	RovHangOffset = 0.0;	// placed out in the water with slack, not hanging from the docking head
	PrevSheaveZ = Sheave->GetComponentLocation().Z;
	Rov->Undock(bUseTms ? TetherAnchor.Get() : Sheave.Get(), bUseTms ? TetherLength * 100.0f : float(UmbilicalLength + 50.0));
	Rov->PlaceAt(RovLocation, RovYawDeg);
	// Out at the work site the pilot has depth hold on, as after a normal release: trimmed ~20 kg buoyant, a hands-off ROV
	// otherwise floats up at ~0.4 m/s (the fx playtest saw it drift from 0.4 m over the seabed to 26 m in a minute).
	Rov->EngageDepthHold();
	UpdateTms(0.0f, true);
	UpdateCables();
}

// --- Readouts ------------------------------------------------------------------------------------------------------

void ALarsSystem::GetNetState(FLarsNetState& Out) const
{
	Out.State = State;
	Out.bGo = bGo;
	Out.bHeaveCompensation = bHeaveCompensation;
	Out.CompensationSpeed = CompensationSpeed;
	Out.TensionKN = TensionKN;
	Out.SignificantWaveHeight = CurrentHs;
	Out.WindKn = CurrentWindKn;
	Out.MaxRollSeen = MaxRollSeen;
	Out.MaxPitchSeen = MaxPitchSeen;
	Out.RollPerHs = RollPerHs;
	Out.PitchPerHs = PitchPerHs;
	Out.NoGoReason = NoGoReason;
	Out.bRecoveryHeld = bRecoveryHeld;
	Out.bRecoveryLifting = bRecoveryLifting;
	Out.RovHangOffset = float(RovHangOffset);
}

void ALarsSystem::AppendNetExtras(TArray<float>& Out) const
{
	const FVector P = TmsMesh->GetComponentLocation();
	const FQuat Q = TmsMesh->GetComponentQuat();
	Out.Append({ AFrameAngle, float(UmbilicalLength), float(P.X), float(P.Y), float(P.Z), float(Q.X), float(Q.Y), float(Q.Z), float(Q.W) });
}

void ALarsSystem::ApplyNetState(const FLarsNetState& In, const TArray<float>& Extras, int32 FirstExtra)
{
	State = In.State;
	bGo = In.bGo;
	bHeaveCompensation = In.bHeaveCompensation;
	CompensationSpeed = In.CompensationSpeed;
	TensionKN = In.TensionKN;
	CurrentHs = In.SignificantWaveHeight;
	CurrentWindKn = In.WindKn;
	MaxRollSeen = In.MaxRollSeen;
	MaxPitchSeen = In.MaxPitchSeen;
	RollPerHs = In.RollPerHs;
	PitchPerHs = In.PitchPerHs;
	NoGoReason = In.NoGoReason;
	bRecoveryHeld = In.bRecoveryHeld;
	bRecoveryLifting = In.bRecoveryLifting;
	RovHangOffset = In.RovHangOffset;
	if (Extras.Num() >= FirstExtra + NumNetExtras)
	{
		const float* X = Extras.GetData() + FirstExtra;
		AFrameAngle = X[0];
		AFramePivot->SetRelativeRotation(FRotator(AFrameAngle, 0.0, 0.0));
		UmbilicalLength = X[1];
		TmsMesh->SetWorldLocationAndRotation(FVector(X[2], X[3], X[4]), FQuat(X[5], X[6], X[7], X[8]).GetNormalized());
	}
}

void ALarsSystem::GetUmbilicalShape(TArray<FVector>& OutPoints, double& OutLengthCm) const
{
	UmbilicalLine->GetPoints(OutPoints);
	OutLengthCm = UmbilicalLine->GetLength();
}

bool ALarsSystem::GetRovLineShape(TArray<FVector>& OutPoints, TArray<FVector>& OutVelocities, float& OutDiameterMm) const
{
	if (!Rov.IsValid() || Rov->IsDocked() || Rov->IsDocking())
	{
		return false;
	}
	const UMarineCableComponent* Line = bUseTms ? TetherLine.Get() : UmbilicalLine.Get();
	if (!Line || !Line->HasShape() || !Line->IsVisible())
	{
		return false;
	}
	Line->GetPoints(OutPoints);
	Line->GetVelocities(OutVelocities);
	OutDiameterMm = Line->DiameterMm;
	return OutPoints.Num() >= 2 && OutPoints.Num() == OutVelocities.Num();
}

FVector ALarsSystem::GetSheaveLocation() const
{
	return Sheave->GetComponentLocation();
}

FString ALarsSystem::GetStateText() const
{
	switch (State)
	{
	case ELarsState::Stowed:			return TEXT("STOWED (on deck)");
	case ELarsState::LiftingToLatch:	return TEXT("LIFTING TO DOCKING HEAD");
	case ELarsState::Overboarding:		return bGo || !FMath::IsNearlyEqual(AFrameAngle, OutboardAngle, 0.01f)
											? TEXT("A-FRAME SWINGING OUT") : TEXT("WAITING FOR WEATHER (NO-GO)");
	case ELarsState::Lowering:			return FString::Printf(TEXT("LOWERING  %.1f / %.1f m"), GetTmsDepthM(), GetWorkingDepthM());
	case ELarsState::AtDepth:
		if (!bUseTms)
		{
			return IsRovDocked() ? FString::Printf(TEXT("ROV IN THE WATER at %.1f m - pilot: L to release"), GetTmsDepthM())
				: bWinchStalled ? FString(TEXT("WINCH STOPPED - umbilical taut: pilot, fly closer or recover from the ring"))
				: FString::Printf(TEXT("ROV FLYING - umbilical out %.0f m (arrows: winch)"), UmbilicalLength / 100.0);
		}
		return FString::Printf(TEXT("TMS AT DEPTH %.1f m - ROV can launch"), GetTmsDepthM());
	case ELarsState::Recovering:
		if (bRecoveryHeld)
		{
			return bRecoveryLifting ? FString(TEXT("RECOVERY ON HOLD - ROV not under the A-frame (pilot: back into the ring)"))
				: FString::Printf(TEXT("RECOVERY ON HOLD - slack in: centre the ROV under the A-frame (%.0f m), or the winch lifts it in %.0f s"),
					RecoveryLiftRadius, RecoveryWaitSeconds);
		}
		if (!bUseTms && !bRecoveryLifting && Rov.IsValid() && !Rov->IsDocked() && !Rov->IsDocking())
		{
			return FString::Printf(TEXT("RECOVERING - hauling in the slack (%.0f m out): pilot, centre the ROV under the A-frame"), UmbilicalLength / 100.0);
		}
		return bUseTms ? FString::Printf(TEXT("RECOVERING  TMS %.1f m"), GetTmsDepthM())
			: FString::Printf(TEXT("RECOVERING  ROV %.1f m"), Rov.IsValid() ? Rov->GetDepthM() : float(GetTmsDepthM()));
	case ELarsState::Inboarding:		return TEXT("A-FRAME SWINGING IN");
	case ELarsState::LoweringToDeck:	return TEXT("SETTING DOWN ON DECK");
	}
	return TEXT("?");
}

void ALarsSystem::GetStatusLines(TArray<FString>& OutLines, TArray<FColor>& OutColors) const
{
	const FColor Info(140, 220, 255);
	auto Add = [&](const FString& Line, const FColor& Color) { OutLines.Add(Line); OutColors.Add(Color); };

	Add(TEXT("LARS      ") + GetStateText(), FColor::White);
	const bool bSlackMode = !bUseTms && bAutoSlack && State == ELarsState::AtDepth && Rov.IsValid() && !Rov->IsDocked();
	Add(FString::Printf(TEXT("A-FRAME   %+5.1f deg   UMBILICAL %6.1f / %.0f m%s   %s %6.1f m"),
		AFrameAngle, UmbilicalLength / 100.0, UmbilicalOnDrum, bSlackMode ? TEXT(" (auto slack)") : TEXT(""),
		bUseTms ? TEXT("TMS depth") : TEXT("end depth"), GetTmsDepthM()), Info);
	Add(FString::Printf(TEXT("AHC       %s   compensating %+5.2f m/s"), bHeaveCompensation ? TEXT("ON ") : TEXT("OFF"), CompensationSpeed),
		bHeaveCompensation ? Info : FColor::Orange);
	Add(FString::Printf(TEXT("TENSION   %6.1f kN   (SWL %.0f kN)%s"), TensionKN, SafeWorkingLoadKN,
		TensionKN > SafeWorkingLoadKN ? TEXT("   OVERLOAD!") : TEXT("")),
		TensionKN > SafeWorkingLoadKN ? FColor::Red : Info);
	Add(bGo
		? FString::Printf(TEXT("WEATHER   GO   Hs %.1f m   wind %.0f kn   roll %.1f   pitch %.1f deg (max 30 s)"), CurrentHs, CurrentWindKn, MaxRollSeen, MaxPitchSeen)
		: TEXT("WEATHER   NO-GO   ") + NoGoReason,
		bGo ? FColor::Green : FColor::Red);
	FString Why;
	const int32 Window = GetWeatherWindowMinutes(&Why);
	if (Window != -2)
	{
		Add(Window < 0 ? FString::Printf(TEXT("FORECAST  %s for the next 30 min (changing weather)"), bGo ? TEXT("GO") : TEXT("NO-GO"))
			: bGo ? FString::Printf(TEXT("FORECAST  GO for ~%d min, then NO-GO (%s)"), Window, *Why)
			: FString::Printf(TEXT("FORECAST  NO-GO for ~%d min more, then %s"), Window, *Why), bGo && (Window < 0 || Window > 6) ? Info : FColor::Orange);
	}
	Add(TEXT("LARS keys: L launch   K recover   P heave compensation   Up/Down arrows: winch haul in / pay out"), FColor::Silver);
}

// --- Data logging ----------------------------------------------------------------------------------------------------

void ALarsSystem::LogChanges()
{
	if (State != LoggedState)
	{
		USimRecorderSubsystem::Event(this, TEXT("lars"), TEXT("State"), GetStateText());
		LoggedState = State;
	}
	if (bGo != bLoggedGo)
	{
		USimRecorderSubsystem::Event(this, TEXT("lars"), bGo ? TEXT("GO") : TEXT("NO-GO"), NoGoReason);
		bLoggedGo = bGo;
	}
	const bool bOverload = TensionKN > SafeWorkingLoadKN;
	if (bOverload != bLoggedOverload)
	{
		USimRecorderSubsystem::Event(this, TEXT("lars"), bOverload ? TEXT("OverloadStart") : TEXT("OverloadEnd"),
			FString::Printf(TEXT("%.1f kN"), TensionKN));
		bLoggedOverload = bOverload;
	}
}

void ALarsSystem::GetRecordFields(TArray<FString>& Names, TArray<double>& Values) const
{
	auto Add = [&](const TCHAR* Name, double Value) { Names.Add(Name); Values.Add(Value); };
	const FVector Tms = TmsMesh->GetComponentLocation();
	Add(TEXT("state"), double(uint8(State)));
	Add(TEXT("aframe_deg"), AFrameAngle);
	Add(TEXT("umbilical_m"), UmbilicalLength / 100.0);
	Add(TEXT("sheave_z_m"), Sheave->GetComponentLocation().Z / 100.0);
	Add(TEXT("tms_x_m"), Tms.X / 100.0);
	Add(TEXT("tms_y_m"), Tms.Y / 100.0);
	Add(TEXT("tms_z_m"), Tms.Z / 100.0);
	Add(TEXT("tms_depth_m"), GetTmsDepthM());
	Add(TEXT("tms_vz_ms"), TmsVz / 100.0);
	Add(TEXT("tms_accel_ms2"), TmsAccel);
	Add(TEXT("tension_kN"), TensionKN);
	Add(TEXT("ahc"), bHeaveCompensation);
	Add(TEXT("compensation_ms"), CompensationSpeed);
	Add(TEXT("go"), bGo);
	Add(TEXT("hs_m"), CurrentHs);
	Add(TEXT("wind_mean_kn"), CurrentWindKn);
	Add(TEXT("roll_max_30s_deg"), MaxRollSeen);
	Add(TEXT("pitch_max_30s_deg"), MaxPitchSeen);
	Add(TEXT("rov_docked"), IsRovDocked());
}

void ALarsSystem::GetRecordInfo(TArray<FString>& Lines) const
{
	Lines.Add(TEXT("states=0 Stowed;1 LiftingToLatch;2 Overboarding;3 Lowering;4 AtDepth;5 Recovering;6 Inboarding;7 LoweringToDeck"));
	Lines.Add(FString::Printf(TEXT("winch_speed_ms=%.2f"), WinchSpeed));
	Lines.Add(FString::Printf(TEXT("splash_zone_speed_ms=%.2f"), SplashZoneSpeed));
	Lines.Add(FString::Printf(TEXT("max_compensation_ms=%.2f"), MaxCompensationSpeed));
	Lines.Add(FString::Printf(TEXT("swl_kN=%.0f"), SafeWorkingLoadKN));
	Lines.Add(FString::Printf(TEXT("tms_mass_kg=%.0f"), TmsMassKg));
	Lines.Add(FString::Printf(TEXT("tms_wet_weight_kg=%.0f"), TmsWetWeightKg));
	Lines.Add(FString::Printf(TEXT("umbilical_wet_kg_per_m=%.1f"), UmbilicalWetKgPerM));
	Lines.Add(FString::Printf(TEXT("limits=Hs %.1f m;wind %.0f kn;roll %.1f deg;pitch %.1f deg"), MaxSignificantWaveHeight, MaxWindKn, MaxRoll, MaxPitch));
	Lines.Add(FString::Printf(TEXT("tether_length_m=%.0f"), TetherLength));
}
