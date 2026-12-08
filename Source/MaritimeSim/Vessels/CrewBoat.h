// MaritimeSim - fast crew supply boat.

#pragma once

#include "CoreMinimal.h"
#include "Vessels/VesselPawn.h"
#include "CrewBoat.generated.h"

/**
 * Fast crew supplier (FCS), the boat that shuttles offshore workers and urgent cargo between port and
 * platforms. Modelled on the common ~40 m aluminium monohull type: 40 x 8 m, ~250 t, passenger cabin and
 * wheelhouse forward, small cargo deck aft, heavy black fendering so it can nose against a platform or a
 * ship for personnel transfer. Around 26 kn: almost twice as fast as the support vessel.
 *
 * Light and fine-lined (low block coefficient): little mass to push and a slender hull, which is what
 * makes it fast. It also reacts much faster to the rudder and moves more in the waves.
 */
UCLASS()
class MARITIMESIM_API ACrewBoat : public AVesselPawn
{
	GENERATED_BODY()

public:
	ACrewBoat();

protected:
	virtual void ConfigureHull(FHullShape& Hull) const override;
	virtual void AddSuperstructure(FVesselMeshBuilder& Mesh, const FHullShape& Hull) const override;
};
