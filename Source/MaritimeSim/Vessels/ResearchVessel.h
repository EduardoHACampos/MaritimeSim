// MaritimeSim - R/V Gunnerus, NTNU's research vessel, from its open 3D model and data.

#pragma once

#include "CoreMinimal.h"
#include "Vessels/VesselPawn.h"
#include "ResearchVessel.generated.h"

class UStaticMesh;

/**
 * R/V Gunnerus (NTNU, Trondheim): 36.25 m research vessel used for marine science and for ROV and AUV operations.
 * Real numbers from the vessel's open data and Wang et al. (2025): Loa 36.25 m, B 9.6 m, D 4.2 m, T 2.7 m,
 * displacement 543.8 t, two azimuth thrusters aft (+ bow tunnel thruster), ~10 kn transit.
 * Model: NTNU Gunnerus Open Data (CC BY-NC 4.0), see CREDITS.txt.
 *
 * Its stern A-frame is the LARS: the A-frame part of the 3D model is animated by ALarsSystem. As on most smaller
 * vessels, there is no TMS: the ROV is lowered and flown on the umbilical, and the winch operator pays it out.
 *
 * Its measured motions on DP (Tools/gunnerus_reference.py) are the reference to validate the simulation against.
 */
UCLASS()
class MARITIMESIM_API AResearchVessel : public AVesselPawn
{
	GENERATED_BODY()

public:
	AResearchVessel();

	virtual void OnConstruction(const FTransform& Transform) override;

	/** Sets up the LARS for this ship: no TMS, its own A-frame model, hinge where the model's A-frame stands. */
	virtual void ConfigureLars(ALarsSystem& Lars) override;

	/** The stern A-frame, a separate part of the ship model so the LARS can swing it. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Vessel|Model")
	TObjectPtr<UStaticMesh> AFrameModel;
};
