// MaritimeSim - switching the player between the vehicles in the level.

#pragma once

#include "CoreMinimal.h"

class APawn;
class UInputMappingContext;

namespace MaritimeControl
{
	/**
	 * Tag carried by every pawn the player can drive (vessels, ROV). Tab cycles through them.
	 * A tag keeps this code independent of the vehicle classes: anything tagged joins the rotation.
	 */
	inline const FName DrivableTag(TEXT("MaritimeDrivable"));

	/**
	 * Hands the player's control from Current to the next drivable pawn in the level. Current's input mapping
	 * context is removed first: two contexts with the same keys would fight over them (the first one active
	 * consumes the key and the other never sees it).
	 */
	MARITIMESIM_API void PossessNextDrivable(APawn* Current, UInputMappingContext* CurrentContext);

	/**
	 * From a vehicle: spawns the free camera where the view is and gives it control.
	 * From the free camera: returns control to the vehicle it came from and removes the free camera.
	 */
	MARITIMESIM_API void ToggleFreeCamera(APawn* Current, UInputMappingContext* CurrentContext);
}
