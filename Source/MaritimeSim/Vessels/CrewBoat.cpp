// MaritimeSim - fast crew supply boat.

#include "Vessels/CrewBoat.h"
#include "Vessels/MarinePropulsionComponent.h"
#include "Vessels/WindLoadComponent.h"
#include "Vessels/VesselMeshBuilder.h"
#include "Components/BoxComponent.h"
#include "GameFramework/SpringArmComponent.h"

ACrewBoat::ACrewBoat()
{
	VesselName = TEXT("FCS  -  fast crew supplier (40 m, 250 t)");

	HullBody->SetBoxExtent(FVector(2000.0, 400.0, 190.0));	// half sizes: 40 m long, 8 m beam, 3.8 m keel to deck
	MassKg = 250000.0f;
	BlockCoefficient = 0.45f;	// slender, fine-lined hull -> draft ~1.7 m

	// Four high-speed diesels (~4 x 1.3 MW) on propellers or waterjets.
	// Top speed: 220 kN = 1.22 kN * v^2  ->  v = 13.4 m/s = 26 kn.
	// (A real fast hull partly lifts out of the water at speed, so its resistance grows slower than v^2 above
	// ~20 kn; a single quadratic coefficient is the simple approximation.)
	Propulsion->MaxThrustKN = 220.0f;
	Propulsion->SurgeDrag = 1.22f;
	Propulsion->SwayDrag = 80.0f;
	Propulsion->RudderForceCoefficient = 1.5f;
	Propulsion->PropWashFraction = 0.3f;
	// ~7 deg/s at full speed and full rudder: turning circle ~2.5 boat lengths.
	Propulsion->YawDamping = 50.0f;
	// Wind: low hull with a long passenger cabin.
	WindLoad->FrontalAreaM2 = 45.0f;
	WindLoad->LateralAreaM2 = 160.0f;
	WindLoad->AreaHeightM = 4.0f;

	// Small, light boat: the lever and the steering respond quickly.
	ThrottleRate = 0.6f;
	RudderRate = 1.0f;

	CameraArm->TargetArmLength = 4500.0f;
	CameraArm->SocketOffset = FVector(0, 0, 900);
}

void ACrewBoat::ConfigureHull(FHullShape& Hull) const
{
	Hull.BowLength = 0.42;						// long, fine entry for speed
	Hull.StemRake = 250.0;
	Hull.BilgeRadius = 60.0;					// hard chine look
	Hull.SternKeelRise = 60.0;
	Hull.ForecastleStart = -0.05 * Hull.Length;	// raised deck carries the long passenger cabin
	Hull.ForecastleHeight = 100.0;
	Hull.BowSheer = 60.0;
	Hull.TopsidePaint = FColor(120, 126, 134);	// aluminium grey
	Hull.DeckPaint = FColor(90, 96, 92);
}

void ACrewBoat::AddSuperstructure(FVesselMeshBuilder& Mesh, const FHullShape& Hull) const
{
	const double L = Hull.Length, B = Hull.Beam, D = Hull.Depth;
	const FColor White(236, 236, 232), Glass(18, 26, 36), Black(16, 16, 16), Orange(235, 110, 20);
	const double MainDeck = D * 0.5;
	const double RaisedDeck = MainDeck + Hull.ForecastleHeight;
	auto Box = [&Mesh](const FVector& Center, const FVector& Size, const FColor& Color)
	{
		Mesh.AddBox(FTransform(Center), Size, Color);
	};

	// Passenger cabin: long and low, with a continuous band of windows (60-100 seats on the real type).
	const double CabinX = 0.10 * L, CabinLength = 0.40 * L, CabinHeight = 250.0;
	Box(FVector(CabinX, 0, RaisedDeck + CabinHeight * 0.5), FVector(CabinLength, B - 120, CabinHeight), White);
	Box(FVector(CabinX, 0, RaisedDeck + 150), FVector(CabinLength + 10, B - 110, 70), Glass);

	// Wheelhouse on top, forward, with windows all round for 360-degree visibility when docking.
	const double WheelX = CabinX + CabinLength * 0.5 - 300.0;
	const double WheelBase = RaisedDeck + CabinHeight;
	Box(FVector(WheelX, 0, WheelBase + 110), FVector(500, B - 240, 220), White);
	Box(FVector(WheelX, 0, WheelBase + 140), FVector(510, B - 230, 80), Glass);
	Box(FVector(WheelX, 0, WheelBase + 225), FVector(540, B - 200, 15), Orange);	// roof, high-visibility orange

	// Mast with radar and lights.
	Box(FVector(WheelX - 100, 0, WheelBase + 400), FVector(30, 30, 350), White);
	Box(FVector(WheelX - 100, 0, WheelBase + 360), FVector(30, 260, 20), White);

	// Exhausts at the back of the cabin.
	for (const double Side : { -1.0, 1.0 })
	{
		Box(FVector(CabinX - CabinLength * 0.5 + 80, Side * (B * 0.5 - 120), RaisedDeck + CabinHeight + 60), FVector(80, 60, 120), Black);
	}

	// Fendering: a thick rubber band along the sheer and a bow fender, so the boat can push against a platform
	// leg or a ship while people step across (a "bow-to" or "side-to" transfer).
	const double FenderLength = 0.80 * L;
	for (const double Side : { -1.0, 1.0 })
	{
		Box(FVector(-L * 0.5 + FenderLength * 0.5, Side * (B * 0.5 + 12), MainDeck - 15), FVector(FenderLength, 30, 45), Black);
	}
	Box(FVector(L * 0.5 - 70, 0, RaisedDeck + Hull.BowSheer - 40), FVector(110, 150, 140), Black);

	// Cargo deck aft: low bulwarks.
	const double DeckLength = Hull.ForecastleStart + L * 0.5;
	for (const double Side : { -1.0, 1.0 })
	{
		Box(FVector(-L * 0.5 + DeckLength * 0.5, Side * (B * 0.5 - 10), MainDeck + 40), FVector(DeckLength, 20, 80), Hull.TopsidePaint);
	}
}
