// MaritimeSim - demo scenarios: each starts at the right spot with a list of objectives and a timer.

#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Info.h"
#include "ScenarioDirector.generated.h"

class AVesselPawn;
class ALarsSystem;
class ARovPawn;
class AOceanSurface;
class AValveManifold;
class AScenarioMarker;
class APlayerController;

/** The demo scenarios, one per main feature of the simulator. */
UENUM(BlueprintType)
enum class EMaritimeScenario : uint8
{
	Free			UMETA(DisplayName = "Free run"),
	LaunchRecovery	UMETA(DisplayName = "Launch and recovery"),
	DeepDive		UMETA(DisplayName = "Deep dive"),
	ManifoldValve	UMETA(DisplayName = "Manifold valve"),
	StrongCurrent	UMETA(DisplayName = "Strong current"),
	DPHold			UMETA(DisplayName = "DP station keeping"),
	JointOps		UMETA(DisplayName = "Joint operation (2 ROVs)"),
	Count			UMETA(Hidden)
};

USTRUCT()
struct FScenarioObjective
{
	GENERATED_BODY()

	UPROPERTY() FString Text;
	UPROPERTY() bool bDone = false;
};

/**
 * Runs the demo scenarios (server). Starting one puts every piece where the feature can be shown at once: the
 * weather, the ship (moved and on DP if needed), the LARS (on deck, or already out with the ROV in the water),
 * props on the seabed (a manifold with a valve, a survey marker), a second ROV; then gives the player the right
 * vehicle and a list of objectives checked in order, with a timer.
 *
 * One per world, spawned on the server when first needed and replicated (always relevant): clients read the
 * objectives, the progress line and the timer from it for their HUD. The checks themselves only run on the server.
 */
UCLASS()
class MARITIMESIM_API AScenarioDirector : public AInfo
{
	GENERATED_BODY()

public:
	AScenarioDirector();

	virtual void Tick(float DeltaSeconds) override;
	virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const override;

	/** The director of this world, if any (server or client). */
	static AScenarioDirector* Find(const UWorld* World);

	/** Server: the director, spawned if there is none yet. */
	static AScenarioDirector* FindOrSpawn(UWorld* World);

	static FString GetTitle(EMaritimeScenario Scenario);
	static FString GetDescription(EMaritimeScenario Scenario);

	/** "launch", "deep", "valve", "current", "dp", "joint", "free" (start of the word is enough). */
	static bool ParseName(const FString& Name, EMaritimeScenario& Out);

	/** Server: sets the scenario up; Starter (if any) gets the scenario's main vehicle. */
	void StartScenario(EMaritimeScenario NewScenario, APlayerController* Starter);

	// --- Readouts (everywhere) -------------------------------------------------------------------------------------
	EMaritimeScenario GetScenario() const { return Scenario; }
	const TArray<FScenarioObjective>& GetObjectives() const { return Objectives; }
	int32 GetCurrentObjective() const { return Current; }
	bool IsComplete() const { return Scenario != EMaritimeScenario::Free && Objectives.Num() > 0 && Current >= Objectives.Num(); }
	/** Seconds since the start, or the final time once complete. */
	float GetElapsedSeconds() const;
	/** Extra line under the current objective ("holding 34 / 60 s"). */
	const FString& GetProgress() const { return Progress; }

	// --- For the automatic test ------------------------------------------------------------------------------------
	AVesselPawn* GetShip() const { return Ship.Get(); }
	ARovPawn* GetWorkRov() const { return WorkRov.Get(); }
	ARovPawn* GetCameraRov() const { return CameraRov.Get(); }
	AValveManifold* GetManifold() const { return Manifold.Get(); }
	AScenarioMarker* GetMarker() const { return Marker.Get(); }
	/** Where the work ROV must be (and which way it must face) for its arm to reach the valve in WorkArmPose. */
	const FTransform& GetWorkPosition() const { return WorkPosition; }
	/** Arm pose the valve is placed for: slew, shoulder, elbow, wrist pitch, wrist rotate (deg). */
	static const float WorkArmPose[5];

private:
	void AddObjective(const FString& Text, TFunction<bool(float)> Check);
	void ClearProps();
	void SetWeather(int32 SeaPreset, int32 CurrentPreset, float WindKn = -1.0f);
	void PlaceShip(const FVector2D& XY, float YawDeg, bool bEngageDP);
	FVector2D FindSpotWithDepth(double DepthM) const;
	double SeabedZ(const FVector2D& XY) const;
	double SeaLevel() const;
	FVector SternPoint(double DepthM) const;
	void PlaceManifoldForWorkRov(const FVector2D& WorkXY, float WorkYaw);
	bool CameraRovSeesWorkRov() const;
	void Hand(APlayerController* Player, APawn* Pawn);

	void SetupLaunchRecovery();
	void SetupDeepDive();
	void SetupManifold(bool bJoint);
	void SetupStrongCurrent();
	void SetupDPHold();

	UPROPERTY(Replicated)
	EMaritimeScenario Scenario = EMaritimeScenario::Free;

	UPROPERTY(Replicated)
	TArray<FScenarioObjective> Objectives;

	UPROPERTY(Replicated)
	int32 Current = 0;

	UPROPERTY(Replicated)
	float StartTime = 0.0f;			// server world time

	UPROPERTY(Replicated)
	float FinishedElapsed = -1.0f;	// s, once complete

	UPROPERTY(Replicated)
	FString Progress;

	TArray<TFunction<bool(float)>> Checks;	// server: one per objective, run in order
	float HoldTimer = 0.0f;

	TWeakObjectPtr<AVesselPawn> Ship;
	TWeakObjectPtr<ALarsSystem> Lars;
	TWeakObjectPtr<ARovPawn> WorkRov;
	TWeakObjectPtr<ARovPawn> CameraRov;
	TWeakObjectPtr<AOceanSurface> Surface;
	TWeakObjectPtr<AValveManifold> Manifold;
	TWeakObjectPtr<AScenarioMarker> Marker;
	TWeakObjectPtr<APlayerController> StartedBy;
	FTransform ShipHome;
	bool bShipHomeKnown = false;
	FTransform WorkPosition;
};
