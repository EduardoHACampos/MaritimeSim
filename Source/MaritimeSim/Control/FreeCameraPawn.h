// MaritimeSim - free-flying observer camera (not part of the simulation).

#pragma once

#include "CoreMinimal.h"
#include "GameFramework/DefaultPawn.h"
#include "FreeCameraPawn.generated.h"

class UInputAction;
class UInputMappingContext;
struct FInputActionValue;

/**
 * Non-realistic camera to look at anything from anywhere: flies through hulls and the seabed, no physics.
 * Entered with Insert from any vehicle (a key far from the driving keys, so it isn't pressed by accident);
 * Insert again returns to that vehicle, which kept running in the meantime.
 *
 * Built on the engine's ADefaultPawn (WASD to move, Q/E down/up, mouse to look), the same pawn Unreal gives you
 * when a level has no player character.
 */
UCLASS()
class MARITIMESIM_API AFreeCameraPawn : public ADefaultPawn
{
	GENERATED_BODY()

public:
	AFreeCameraPawn();

	virtual void SetupPlayerInputComponent(UInputComponent* PlayerInputComponent) override;
	virtual void Tick(float DeltaSeconds) override;

	/** The vehicle to go back to. */
	TWeakObjectPtr<APawn> ReturnPawn;

private:
	void OnReturn(const FInputActionValue& Value);

	UPROPERTY()
	TObjectPtr<UInputMappingContext> InputContext;

	UPROPERTY()
	TObjectPtr<UInputAction> ReturnAction;
};
