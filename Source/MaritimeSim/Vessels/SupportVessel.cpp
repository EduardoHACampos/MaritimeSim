// MaritimeSim - offshore support vessel (MPSV / ROV support vessel).

#include "Vessels/SupportVessel.h"
#include "Vessels/MarinePropulsionComponent.h"
#include "Vessels/WindLoadComponent.h"
#include "Vessels/VesselMeshBuilder.h"
#include "Components/BoxComponent.h"

ASupportVessel::ASupportVessel()
{
	VesselName = TEXT("MPSV  -  offshore support vessel (85 m, 6000 t)");

	HullBody->SetBoxExtent(FVector(4250.0, 950.0, 400.0));	// half sizes: 85 m long, 19 m beam, 8 m keel to deck
	MassKg = 6000000.0f;
	BlockCoefficient = 0.68f;

	// Numbers for an 85 m, 6000 t vessel with two propellers and two rudders (~2 x 2.5 MW):
	// top speed where thrust = drag: 900 kN = 17 kN * v^2  ->  v = 7.3 m/s = 14 kn, typical service speed.
	Propulsion->MaxThrustKN = 900.0f;
	Propulsion->SurgeDrag = 17.0f;
	Propulsion->SwayDrag = 350.0f;
	Propulsion->RudderForceCoefficient = 25.0f;
	// Steady turn ~2 deg/s at 10 kn with full rudder: turning circle of ~3.5 ship lengths, typical for the type
	// (rate = rudder moment / damping: 37 MN*m / 1100 MN*m*s = 0.034 rad/s).
	Propulsion->YawDamping = 1100.0f;
	// Wind: 85 m of hull above water plus a tall accommodation block forward (MPSV type).
	WindLoad->FrontalAreaM2 = 280.0f;
	WindLoad->LateralAreaM2 = 900.0f;
	WindLoad->AreaHeightM = 9.0f;

	// LARS (with TMS) at the stern: the A-frame hinge sits on the main deck, 3 m in from the transom.
	CreateLarsMount(FVector(-4250.0 + 300.0, 0.0, 400.0));
}

void ASupportVessel::AddSuperstructure(FVesselMeshBuilder& Mesh, const FHullShape& Hull) const
{
	const double L = Hull.Length, B = Hull.Beam, D = Hull.Depth;
	const FColor White(232, 232, 228), Glass(22, 32, 44), Yellow(232, 172, 24), Grey(70, 72, 74), Black(18, 18, 18);
	const double MainDeck = D * 0.5;					// top of the main (working) deck
	const double Forecastle = MainDeck + Hull.ForecastleHeight;
	auto Box = [&Mesh](const FVector& Center, const FVector& Size, const FColor& Color, const FRotator& Rotation = FRotator::ZeroRotator)
	{
		Mesh.AddBox(FTransform(Rotation, Center), Size, Color);
	};

	// --- Accommodation and bridge (forward, on the forecastle) -----------------------------------------------
	// Offshore vessels keep the superstructure forward so the whole aft deck is free for cargo and equipment,
	// and the bridge has aft-facing windows to watch deck operations.
	const double HouseX = 0.22 * L;
	Box(FVector(HouseX, 0, Forecastle + 140), FVector(0.20 * L, B - 200, 280), White);				// deck 1
	Box(FVector(HouseX + 50, 0, Forecastle + 420), FVector(0.18 * L, B - 300, 280), White);			// deck 2
	Box(FVector(HouseX + 150, 0, Forecastle + 710), FVector(0.13 * L, B - 400, 300), White);		// bridge
	Box(FVector(HouseX + 150, 0, Forecastle + 760), FVector(0.13 * L + 20, B - 380, 100), Glass);	// window band, all round
	Box(FVector(HouseX + 150, 0, Forecastle + 565), FVector(0.07 * L, B, 30), White);				// bridge wings
	Box(FVector(HouseX + 150, 0, Forecastle + 875), FVector(0.13 * L + 60, B - 340, 30), White);	// bridge roof overhang

	// Mast with radar arm, and twin exhaust casings behind the bridge.
	Box(FVector(HouseX + 200, 0, Forecastle + 1300), FVector(50, 50, 850), White);
	Box(FVector(HouseX + 200, 0, Forecastle + 1150), FVector(40, 600, 30), White);
	for (const double Side : { -1.0, 1.0 })
	{
		Box(FVector(HouseX - 600, Side * 650, Forecastle + 760), FVector(260, 160, 400), Grey);
		Box(FVector(HouseX - 600, Side * 650, Forecastle + 975), FVector(262, 162, 30), Black);
	}

	// --- Working deck (aft) ------------------------------------------------------------------------------------
	// Bulwarks: low walls along the deck edge that keep people, cargo and seawater on board.
	const double DeckLength = Hull.ForecastleStart + L * 0.5;
	for (const double Side : { -1.0, 1.0 })
	{
		Box(FVector(-L * 0.5 + DeckLength * 0.5, Side * (B * 0.5 - 15), MainDeck + 55), FVector(DeckLength, 30, 110), Hull.TopsidePaint);
	}

	// The A-frame is part of the LARS (ALarsSystem), a separate moving actor mounted at the stern.

	// Knuckle-boom offshore crane on the starboard side of the working deck.
	const FVector CraneBase(-0.15 * L, B * 0.5 - 250, MainDeck);
	Box(CraneBase + FVector(0, 0, 175), FVector(160, 160, 350), Yellow);			// pedestal
	Box(CraneBase + FVector(0, 0, 420), FVector(300, 220, 160), Yellow);			// slewing house + cab
	const FRotator BoomRot(30, 180, 0);												// main boom: pointing aft, 30 deg up
	const FVector BoomDir = BoomRot.Vector();
	const FVector BoomStart = CraneBase + FVector(0, 0, 480);
	Box(BoomStart + BoomDir * 700, FVector(1400, 80, 80), Yellow, BoomRot);
	const FRotator JibRot(-50, 180, 0);												// knuckle jib folding down
	const FVector JibStart = BoomStart + BoomDir * 1400;
	Box(JibStart + JibRot.Vector() * 400, FVector(800, 60, 60), Yellow, JibRot);

	// Rudders under the stern (visible through the clear water).
	for (const double Side : { -1.0, 1.0 })
	{
		Box(FVector(-L * 0.5 + 250, Side * 450, -D * 0.5 + 150), FVector(260, 30, 320), Hull.BottomPaint);
	}
}
