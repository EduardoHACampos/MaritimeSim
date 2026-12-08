// MaritimeSim - R/V Gunnerus, NTNU's research vessel, from its open 3D model and data.

#include "Vessels/ResearchVessel.h"
#include "Vessels/MarinePropulsionComponent.h"
#include "Physics/HullBuoyancyComponent.h"
#include "Vessels/WindLoadComponent.h"
#include "Vessels/DynamicPositioningComponent.h"
#include "Subsea/LarsSystem.h"
#include "Components/BoxComponent.h"
#include "Components/ChildActorComponent.h"
#include "GameFramework/SpringArmComponent.h"
#include "Engine/StaticMesh.h"
#include "UObject/ConstructorHelpers.h"

AResearchVessel::AResearchVessel()
{
	VesselName = TEXT("R/V Gunnerus (NTNU)  -  36 m research vessel, 544 t");

	HullBody->SetBoxExtent(FVector(1812.5, 480.0, 210.0));	// half sizes: 36.25 x 9.6 x 4.2 m (Loa, B, D)
	MassKg = 543790.0f;										// displacement, paper Table 2

	// The physics box is filled to the right draft: 543.8 t / 1.025 t/m3 = 530.5 m3 under water at T = 2.7 m.
	// With the volume growing linearly to the deck (D = 4.2 m): 530.5 / (2.7 / 4.2) = 825 m3 = 0.565 of the box.
	BlockCoefficient = 0.565f;

	// Roll: tuned with the still-water decay test (Tools/run_motion_test.ps1 -DecayOnly) to the natural roll
	// period measured on the real ship, 6.1 s. T = 2 pi k / sqrt(g GM), with k = 4.17 m (the physics body's roll
	// radius of gyration, 0.43 B). Two decay tests gave the model's GM: 3.7 m with KG 1.31 m (T 4.35 s) and 3.2 m
	// with KG 1.81 m (T 4.66 s). 6.1 s needs GM 1.88 m, i.e. KG 3.13 m = 0.745 of the hull depth.
	// Damping ratio ~0.21, which decides the roll near resonance (the day's waves were 6-6.5 s). Higher than a bare
	// hull's 0.05-0.1: the test sea is three regular waves sitting right on the natural period, where a real sea
	// spreads its energy over many periods, so it over-excites; the extra damping stands in for that.
	// Split in a linear part and a quadratic one (bilge keels, stage 21): at the trial's 3-4 deg roll (rate amplitude
	// 0.05-0.07 rad/s) they add up to the 0.40-0.42 that matched the measured roll, 0.34 + 8/(3 pi) * 1.4 * 0.06 = 0.41;
	// at 20 deg adrift in a rough sea (~0.4 rad/s) to ~0.8, so the resonant roll no longer runs away to 22-26 deg.
	// (0.30 + 1.8 cut the rough-sea roll to 17 deg but let the smaller off-beam rolls of the trial grow ~8 %.)
	CentreOfGravityHeight = 0.745f;
	Buoyancy->RollDamping = 0.34f;
	Buoyancy->RollQuadraticDamping = 1.4f;
	Buoyancy->PitchDamping = 0.8f;

	// Two azimuth thrusters (~2 x 500 kW): the whole propeller pod turns, so the ship steers with the thrust
	// itself and turns even when almost stopped (modelled as a strong "prop wash" share on the rudder force).
	// ~110 kN total thrust, top speed sqrt(110 / 2.7) = 6.4 m/s = 12.4 kn (transit ~10 kn).
	Propulsion->MaxThrustKN = 110.0f;
	Propulsion->SurgeDrag = 2.7f;
	Propulsion->SwayDrag = 60.0f;
	Propulsion->RudderForceCoefficient = 4.0f;
	Propulsion->PropWashFraction = 0.6f;
	Propulsion->YawDamping = 60.0f;
	// DP thrusters: two azimuths aft (both pushing ahead/astern = the full 110 kN) and a bow tunnel thruster; sideways
	// and turning use the bow thruster against the azimuths turned athwartships. Approximate figures for the size.
	DynamicPositioning->MaxSurgeKN = 110.0f;
	DynamicPositioning->MaxSwayKN = 45.0f;
	DynamicPositioning->MaxYawKNm = 1800.0f;	// azimuths ~15 m aft turned sideways against the bow thruster	// ~3 deg/s at 10 kn: a small ship turns quicker than the 85 m MPSV
	// Wind: hull above the waterline (~36 m x 2.5 m) plus the forward superstructure and bridge (~18 m x 6 m).
	WindLoad->FrontalAreaM2 = 80.0f;
	WindLoad->LateralAreaM2 = 200.0f;
	WindLoad->AreaHeightM = 5.0f;
	ThrottleRate = 0.5f;
	RudderRate = 1.0f;				// azimuth pods turn faster than a rudder

	CameraArm->TargetArmLength = 6000.0f;
	CameraArm->SocketOffset = FVector(0, 0, 1200);

	static ConstructorHelpers::FObjectFinder<UStaticMesh> Hull(TEXT("/Game/Models/Gunnerus/SM_Gunnerus_Hull.SM_Gunnerus_Hull"));
	if (Hull.Succeeded())
	{
		HullModel = Hull.Object;
	}
	static ConstructorHelpers::FObjectFinder<UStaticMesh> AFrame(TEXT("/Game/Models/Gunnerus/SM_Gunnerus_AFrame.SM_Gunnerus_AFrame"));
	if (AFrame.Succeeded())
	{
		AFrameModel = AFrame.Object;
	}

	// LARS at the stern; its exact place is taken from the A-frame in the model (OnConstruction).
	CreateLarsMount(FVector(-1700.0, 0.0, 210.0));

	// Play starts on this ship (Tab switches to the others).
	AutoPossessPlayer = EAutoReceiveInput::Player0;
}

void AResearchVessel::OnConstruction(const FTransform& Transform)
{
	Super::OnConstruction(Transform);
	// In the editor, so the A-frame shows in the viewport; in Play the LARS asks again from its BeginPlay.
	if (ALarsSystem* Lars = GetLars())
	{
		ConfigureLars(*Lars);
		Lars->ApplyConfiguration();
	}
}

void AResearchVessel::ConfigureLars(ALarsSystem& Lars)
{
	Lars.bUseTms = false;				// ROV launched directly on the umbilical
	Lars.DirectLaunchDepth = 6.0f;
	Lars.SafeWorkingLoadKN = 100.0f;
	Lars.MaxRoll = 8.0f;				// a small ship rolls more; limits set for the vessel, not copied from the MPSV
	Lars.MaxPitch = 5.0f;
	// Swing range from the geometry (legs 4.1 m tall, hinge 0.35 m inside the transom, ROV 3.7 m long):
	//  inboard -28 deg: the sheave is 1.75 m forward of the hinge, so the ROV landed under it fits on deck;
	//  outboard 50 deg: the sheave is 2.85 m aft of the hinge, the ROV hangs 0.6 m clear of the transom
	//  and only passes the stern once its skids are above deck level.
	Lars.InboardAngle = -28.0f;
	Lars.OutboardAngle = 50.0f;

	if (AFrameModel && HullModel)
	{
		// The A-frame part comes from the same 3D scene as the hull, so the same placement fits it on the ship.
		const FTransform ModelInVessel = GetHullModelTransform();
		const FBox Box = AFrameModel->GetBoundingBox().TransformBy(ModelInVessel);

		// The swinging part is the two upright legs and the top beam (Tools/split_gunnerus.js leaves the deck
		// foundations and rams on the hull). The hinge pins are at the feet of the legs, just above the deck.
		const FVector Hinge(Box.GetCenter().X, 0.0, Box.Min.Z + 10.0);
		const FVector Top(Box.GetCenter().X, 0.0, Box.Max.Z - 20.0);

		LarsMount->SetRelativeLocation(Hinge);
		Lars.AFrameModel = AFrameModel;
		Lars.AFrameModelInBase = ModelInVessel.GetRelativeTransform(FTransform(Hinge));
		Lars.AFrameTopInBase = Top - Hinge;
	}
}
