// MaritimeSim - offshore support vessel (MPSV / ROV support vessel).

#pragma once

#include "CoreMinimal.h"
#include "Vessels/VesselPawn.h"
#include "SupportVessel.generated.h"

/**
 * Offshore support vessel modelled on a typical ROV support / multipurpose supply vessel (MPSV/ROVSV):
 * 85 m long, 19 m beam, ~6000 t, accommodation and bridge forward, long open working deck aft, an A-frame LARS
 * with a TMS at the stern, and a knuckle-boom offshore crane. Generated in code (no 3D model).
 * Slow and heavy (14 kn), built to hold position and carry equipment, not to be fast.
 */
UCLASS()
class MARITIMESIM_API ASupportVessel : public AVesselPawn
{
	GENERATED_BODY()

public:
	ASupportVessel();

protected:
	virtual void AddSuperstructure(FVesselMeshBuilder& Mesh, const FHullShape& Hull) const override;
};
