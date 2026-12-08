// MaritimeSim - rules of a session: which vehicle each player gets.

#pragma once

#include "CoreMinimal.h"
#include "GameFramework/GameModeBase.h"
#include "MaritimeGameMode.generated.h"

class ARovPawn;

/**
 * Exists only on the server. The first player keeps the vehicle placed for them in the level (the support ship,
 * AutoPossessPlayer); each player who joins gets a free ROV, and if every ROV is taken a new one is put in the
 * water beside the ship, as if launched from a second vessel: a joint operation with two or more ROVs, as on
 * construction jobs where one ROV works and another watches from outside.
 */
UCLASS()
class MARITIMESIM_API AMaritimeGameMode : public AGameModeBase
{
	GENERATED_BODY()

public:
	AMaritimeGameMode();

	virtual void HandleStartingNewPlayer_Implementation(APlayerController* NewPlayer) override;

private:
	APawn* FindFreeDrivable() const;
	ARovPawn* SpawnExtraRov();

	int32 ExtraRovs = 0;
};
