// MaritimeSim - ROV launch and recovery system (A-frame LARS with TMS).

#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "Data/SimRecordable.h"
#include "LarsSystem.generated.h"

class UProceduralMeshComponent;
class UStaticMeshComponent;
class UStaticMesh;
class UMarineCableComponent;
class UMaterialInstanceDynamic;
class UMaterialInterface;
class ARovPawn;

/** Phases of a launch and recovery, in the order they happen. */
UENUM(BlueprintType)
enum class ELarsState : uint8
{
	Stowed,				// TMS and ROV on deck under the A-frame
	LiftingToLatch,		// winch pulls the TMS up into the docking head (snubber), where it is held rigidly
	Overboarding,		// A-frame swings out over the stern, carrying the latched TMS
	Lowering,			// TMS released and lowered: slowly through the splash zone, then at full speed
	AtDepth,			// TMS parked at working depth, heave compensation holding it still; ROV can fly out
	Recovering,			// ROV docked again, winch hauls the TMS up into the docking head
	Inboarding,			// A-frame swings back over the deck
	LoweringToDeck		// TMS set down on deck: back to Stowed
};

/**
 * What a client needs to show the LARS and its readouts. The server's LARS runs the real logic; the ship that
 * carries it replicates this (the LARS is a child actor, created locally on every machine) and sends the moving
 * parts (A-frame angle, umbilical, TMS pose) with the ship's snapshots so they stay in step with the hull.
 */
USTRUCT()
struct FLarsNetState
{
	GENERATED_BODY()

	UPROPERTY() ELarsState State = ELarsState::Stowed;
	UPROPERTY() bool bGo = true;
	UPROPERTY() bool bHeaveCompensation = true;
	UPROPERTY() float CompensationSpeed = 0.0f;
	UPROPERTY() float TensionKN = 0.0f;
	UPROPERTY() float SignificantWaveHeight = 0.0f;
	UPROPERTY() float WindKn = 0.0f;
	UPROPERTY() float RollPerHs = 0.0f;
	UPROPERTY() float PitchPerHs = 0.0f;
	UPROPERTY() float MaxRollSeen = 0.0f;
	UPROPERTY() float MaxPitchSeen = 0.0f;
	UPROPERTY() FString NoGoReason;
	UPROPERTY() bool bRecoveryHeld = false;
	UPROPERTY() bool bRecoveryLifting = false;
	UPROPERTY() float RovHangOffset = 0.0f;	// cm, measured at the release (no TMS): clients draw the same umbilical length
};

/**
 * A-frame Launch And Recovery System for a work-class ROV with a top-hat TMS, the standard setup on ROV
 * support vessels. Mounted at the stern of a vessel (as a child actor), it is its own actor because real LARS
 * are self-contained deck modules that can be moved between ships.
 *
 *  - A-frame: hydraulic gantry that swings between inboard (over the deck) and outboard (over the water).
 *  - Docking head / snubber: holds the TMS rigidly at the top of the A-frame while it is swung, so it can't
 *    swing like a pendulum and hit the ship.
 *  - Umbilical winch: armoured cable carrying power and fibre optics; it also carries the weight.
 *    Active Heave Compensation (AHC): the ship's heave at the A-frame tip (what the MRU measures) is paid out /
 *    hauled in by the winch, so the TMS stays still relative to the seabed instead of bouncing with the waves.
 *  - TMS (Tether Management System): the "garage" hanging on the umbilical. The ROV flies out of it on a light,
 *    neutrally buoyant tether, so the ship's motion never reaches the ROV.
 *
 * Safety logic as in real operations: the splash zone (crossing the surface, where wave slamming and snatch
 * loads are worst) is passed slowly, and the launch is only allowed within weather limits (GO / NO-GO):
 * significant wave height and the ship's roll and pitch over the last 30 s.
 */
UCLASS()
class MARITIMESIM_API ALarsSystem : public AActor, public ISimRecordable
{
	GENERATED_BODY()
	friend class UMaritimePlaytestSubsystem;	// the playtest robot reads the console's state, as a player reads the HUD
	friend class SConsoleOverlay;				// the LARS panel on screen

public:
	ALarsSystem();

	virtual void OnConstruction(const FTransform& Transform) override;
	virtual void Tick(float DeltaSeconds) override;

	// --- Operator commands (from the vessel's LARS console) ------------------------------------------------------
	bool RequestLaunch(FString& OutMessage);
	bool RequestRecovery(FString& OutMessage);
	void ToggleHeaveCompensation();

	// --- ROV pilot commands ----------------------------------------------------------------------------------------
	bool RequestRovLaunch(FString& OutMessage);
	bool RequestRovDock(FString& OutMessage);

	/**
	 * Manual winch from the operator console (arrow keys): +1 = haul in (up), -1 = pay out (down), 0 = stop.
	 * Using it while the package is in the water takes over from the automatic lowering/recovery: the
	 * operator now controls the depth, as on a real LARS joystick.
	 */
	void SetManualWinch(float Command) { ManualWinch = FMath::Clamp(Command, -1.0f, 1.0f); }

	// --- Scenarios (server): jump straight to a starting point -------------------------------------------------------
	/** A-frame in, ROV docked and sitting on deck: ready for a launch. */
	void ResetStowed();

	/**
	 * Skips the launch: A-frame out, ROV released and placed at a spot in the water (yaw in deg), with the
	 * umbilical paid out to reach it plus the usual slack (no TMS) and the winch on auto slack.
	 */
	void QuickDeploy(const FVector& RovLocation, float RovYawDeg);

	/** Rebuilds the A-frame (generated or from AFrameModel) and the geometry that depends on it. */
	void ApplyConfiguration();

	ELarsState GetState() const { return State; }

	/** The ROV this LARS carries (on a client: found among the replicated ROVs by its home vessel). */
	ARovPawn* GetRov() const { return Rov.Get(); }

	// Multiplayer: the server fills these in; a client's copy shows them instead of running the logic.
	void GetNetState(FLarsNetState& Out) const;
	void AppendNetExtras(TArray<float>& Out) const;
	void ApplyNetState(const FLarsNetState& In, const TArray<float>& Extras, int32 FirstExtra);
	static constexpr int32 NumNetExtras = 9;	// A-frame angle, umbilical length, TMS position (3) and rotation (4)
	FString GetStateText() const;

	/** The umbilical as drawn, from the A-frame to its end, and how long the cable is (cm). For tests and the HUD. */
	void GetUmbilicalShape(TArray<FVector>& OutPoints, double& OutLengthCm) const;
	FVector GetSheaveLocation() const;

	/**
	 * The simulated cable that ends on the flying ROV (the umbilical without a TMS, the tether with one): its points from
	 * the top down to the ROV, their velocities (cm, cm/s) and its diameter. False while the ROV is docked or the cable has
	 * no shape yet. The ROV uses it for the current's drag on the cable.
	 */
	bool GetRovLineShape(TArray<FVector>& OutPoints, TArray<FVector>& OutVelocities, float& OutDiameterMm) const;

	// --- Recovery position -----------------------------------------------------------------------------------------
	/**
	 * Where the ROV must wait to be taken back, shown as a glowing ring: without a TMS, under the A-frame at the depth it
	 * was released (the "recovery position" the LARS operator calls the pilot to); with a TMS, just under the TMS.
	 * False when no recovery applies now (ROV docked, or the LARS not at working depth).
	 */
	bool GetRecoveryZone(FVector& OutCentre, double& OutRadiusCm, double& OutHalfHeightCm) const;
	bool IsRovInRecoveryZone() const;
	/** How far the ROV is from the zone (m; 0 inside). */
	double GetRovDistanceToRecoveryZone() const;
	/** The recovery is waiting because the ROV drifted out from under the A-frame. */
	bool IsRecoveryHeld() const { return bRecoveryHeld; }
	/** No TMS: the slack is in and the winch has the ROV's weight (before that, the pilot keeps it in the ring). */
	bool IsRecoveryLifting() const { return bRecoveryLifting; }

	// Readings for telemetry and other systems.
	float GetAFrameAngle() const { return AFrameAngle; }
	double GetUmbilicalLengthM() const { return UmbilicalLength / 100.0; }
	double GetTensionKN() const { return TensionKN; }
	double GetLiftPointDepthM() const { return GetTmsDepthM(); }
	bool IsGo() const { return bGo; }
	const FString& GetNoGoReason() const { return NoGoReason; }

	/**
	 * Weather window from the dynamic weather's forecast: minutes until the limits are broken (while GO) or met again
	 * (while NO-GO). Hs and wind from the forecast; roll and pitch scaled from what the ship does now per metre of Hs (so
	 * it fits whatever ship carries the LARS). -1 = not within the 30 minutes forecast, -2 = steady weather, no forecast.
	 */
	int32 GetWeatherWindowMinutes(FString* OutWhy = nullptr) const;

	// ISimRecordable
	virtual FString GetRecordName() const override { return TEXT("lars"); }
	virtual void GetRecordFields(TArray<FString>& Names, TArray<double>& Values) const override;
	virtual void GetRecordInfo(TArray<FString>& Lines) const override;

	/** Readout lines for the HUD (state, A-frame, winch, tension, weather limits). */
	void GetStatusLines(TArray<FString>& OutLines, TArray<FColor>& OutColors) const;

	/** ROV class to spawn docked in the TMS (a Blueprint subclass can carry a real ROV model). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "LARS")
	TSubclassOf<ARovPawn> RovClass;

	/**
	 * With a TMS (true): work-class setup, the ROV rides down in a TMS and flies out on a short tether.
	 * Without (false): smaller vessels launch the ROV directly on the umbilical; the winch operator pays out
	 * and hauls in umbilical while the ROV flies, and the umbilical length is how far the ROV can go.
	 */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "LARS")
	bool bUseTms = true;

	/** Depth of the ROV when it is released, without a TMS (just below the splash zone). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "LARS", meta = (ClampMin = "3.0", Units = "m"))
	float DirectLaunchDepth = 8.0f;

	/**
	 * A real A-frame model (static mesh) to animate instead of the generated one, e.g. R/V Gunnerus' own A-frame.
	 * Set by the vessel: AFrameModelInBase places it as it is in the ship model (relative to this actor, which sits
	 * on the hinge), AFrameTopInBase is the point at the top where the umbilical sheave is.
	 */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "LARS|A-Frame")
	TObjectPtr<UStaticMesh> AFrameModel;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "LARS|A-Frame")
	FTransform AFrameModelInBase;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "LARS|A-Frame")
	FVector AFrameTopInBase = FVector(0.0, 0.0, 400.0);

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "LARS|A-Frame", meta = (Units = "deg"))
	float InboardAngle = -25.0f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "LARS|A-Frame", meta = (Units = "deg"))
	float OutboardAngle = 40.0f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "LARS|A-Frame", meta = (ClampMin = "0.1", DisplayName = "Swing Speed (deg/s)"))
	float AFrameSpeed = 5.0f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "LARS|A-Frame", meta = (ClampMin = "300.0", Units = "cm"))
	float LegHeight = 1000.0f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "LARS|A-Frame", meta = (ClampMin = "200.0", Units = "cm"))
	float LegSpacing = 1400.0f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "LARS|Winch", meta = (ClampMin = "0.05", Units = "m/s"))
	float WinchSpeed = 1.5f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "LARS|Winch", meta = (ClampMin = "0.05", Units = "m/s"))
	float SplashZoneSpeed = 0.3f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "LARS|Winch", meta = (ClampMin = "0.05", Units = "m/s"))
	float LatchSpeed = 0.3f;

	/**
	 * No TMS only: while the ROV flies, the winch keeps a bight of slack umbilical by itself, paying out as the ROV
	 * moves away and hauling in as it comes back (the auto-slack / constant-tension mode of ROV winches). Without
	 * it the winch operator must pay out by hand (arrows on the vessel) or the ROV is held on a short leash.
	 */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "LARS|Winch")
	bool bAutoSlack = true;

	/** Slack kept beyond the straight-line distance from the A-frame to the ROV. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "LARS|Winch", meta = (ClampMin = "1.0", Units = "m"))
	float UmbilicalSlack = 10.0f;

	/** Umbilical on the winch drum: the furthest the ROV can go from the A-frame. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "LARS|Winch", meta = (ClampMin = "10.0", Units = "m"))
	float UmbilicalOnDrum = 600.0f;

	/** Active Heave Compensation on/off. Try a launch with it off: the TMS bounces with the ship. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "LARS|Winch")
	bool bHeaveCompensation = true;

	/** The fastest the winch can follow the ship's heave. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "LARS|Winch", meta = (ClampMin = "0.1", Units = "m/s"))
	float MaxCompensationSpeed = 2.0f;

	/** The TMS is parked this far above the seabed. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "LARS|Winch", meta = (ClampMin = "2.0", Units = "m"))
	float WorkingClearance = 20.0f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "LARS|Winch", meta = (ClampMin = "10.0", Units = "m"))
	float MaxWorkingDepth = 500.0f;

	/** Tether between TMS and ROV. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "LARS|TMS", meta = (ClampMin = "10.0", Units = "m"))
	float TetherLength = 250.0f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "LARS|TMS", meta = (Units = "kg"))
	float TmsMassKg = 3000.0f;

	/** Weight in water: the TMS is made heavy on purpose so it hangs steady and pulls the umbilical straight. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "LARS|TMS", meta = (Units = "kg"))
	float TmsWetWeightKg = 2000.0f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "LARS|Winch", meta = (DisplayName = "Umbilical Wet Weight (kg/m)"))
	float UmbilicalWetKgPerM = 6.0f;

	/** Safe working load of the A-frame and winch. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "LARS|Limits", meta = (DisplayName = "Safe Working Load (kN)"))
	float SafeWorkingLoadKN = 150.0f;

	/** Weather limits for launch and recovery (GO / NO-GO). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "LARS|Limits", meta = (Units = "m"))
	float MaxSignificantWaveHeight = 3.0f;

	/** Mean wind limit (kn, 10-minute mean at 10 m): above it the A-frame and the swinging TMS are unsafe to handle. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "LARS|Limits", meta = (ClampMin = "0.0"))
	float MaxWindKn = 35.0f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "LARS|Limits", meta = (Units = "deg"))
	float MaxRoll = 6.0f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "LARS|Limits", meta = (Units = "deg"))
	float MaxPitch = 4.0f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "LARS")
	TObjectPtr<UMaterialInterface> PaintMaterial;

	/** Recovery zone (no TMS): a cylinder under the A-frame, this wide and this tall, centred where the ROV was released. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "LARS|Recovery", meta = (ClampMin = "1.0", Units = "m"))
	float RecoveryZoneRadius = 4.0f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "LARS|Recovery", meta = (ClampMin = "1.0", Units = "m"))
	float RecoveryZoneHeight = 6.0f;

	/** The winch takes the ROV's weight only within this distance of straight under the A-frame (inside the ring). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "LARS|Recovery", meta = (ClampMin = "0.5", Units = "m"))
	float RecoveryLiftRadius = 2.0f;

	/** Off-centre but in the ring with the slack in, the operator waits this long for the pilot, then takes the weight anyway
	 *  and the ROV swings in under the A-frame as it is lifted (a hands-off ROV: a solo player recovering from the ship). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "LARS|Recovery", meta = (ClampMin = "0.0", Units = "s"))
	float RecoveryWaitSeconds = 15.0f;

	/** See-through glowing material of the zone marker (M_ZoneMarker, made by Scripts/Editor/make_zone_marker_material.py). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "LARS|Recovery")
	TObjectPtr<UMaterialInterface> ZoneMaterial;

protected:
	virtual void BeginPlay() override;

private:
	void BuildMeshes();
	void BuildZoneMarker();
	void UpdateZoneMarker();
	void UpdateWeatherLimits(float DeltaSeconds);
	void UpdateStateMachine(float DeltaSeconds, double& WinchCommand);
	void UpdateTms(float DeltaSeconds, bool bTeleport);
	void UpdateTension(float DeltaSeconds);
	void UpdateCables();
	bool IsTmsRigid() const;
	double GetWorkingDepthM() const;
	double GetTmsDepthM() const;
	bool IsRovDocked() const;

	UPROPERTY(VisibleAnywhere, Category = "LARS")
	TObjectPtr<USceneComponent> Base;

	UPROPERTY(VisibleAnywhere, Category = "LARS")
	TObjectPtr<USceneComponent> AFramePivot;

	UPROPERTY(VisibleAnywhere, Category = "LARS")
	TObjectPtr<UProceduralMeshComponent> AFrameMesh;

	UPROPERTY(VisibleAnywhere, Category = "LARS")
	TObjectPtr<UStaticMeshComponent> AFrameModelMesh;

	/** Bottom of the docking head: where the umbilical leaves the A-frame and the TMS latches. */
	UPROPERTY(VisibleAnywhere, Category = "LARS")
	TObjectPtr<USceneComponent> Sheave;

	UPROPERTY(VisibleAnywhere, Category = "LARS")
	TObjectPtr<UMarineCableComponent> UmbilicalLine;

	UPROPERTY(VisibleAnywhere, Category = "LARS")
	TObjectPtr<UProceduralMeshComponent> TmsMesh;

	UPROPERTY(VisibleAnywhere, Category = "LARS")
	TObjectPtr<USceneComponent> RovDock;

	UPROPERTY(VisibleAnywhere, Category = "LARS")
	TObjectPtr<USceneComponent> TetherAnchor;

	UPROPERTY(VisibleAnywhere, Category = "LARS")
	TObjectPtr<UMarineCableComponent> TetherLine;

	/** The recovery zone, drawn as a glowing see-through cylinder (unit size, scaled to the zone). */
	UPROPERTY(VisibleAnywhere, Category = "LARS")
	TObjectPtr<UProceduralMeshComponent> RecoveryMarker;

	UPROPERTY(Transient)
	TObjectPtr<UMaterialInstanceDynamic> ZoneMaterialInstance;

	TWeakObjectPtr<ARovPawn> Rov;
	double RovHeight = 190.0;		// cm, taken from the ROV's physics body at BeginPlay
	float ManualWinch = 0.0f;		// operator joystick, -1..1
	bool bRecoveryHeld = false;		// recovering, but the winch waits: the ROV is not under the A-frame
	bool bRecoveryLifting = false;	// recovering without a TMS: the cable came taut with the ROV in the ring, it is lifting
	double RecoveryWaitStart = -1.0;	// world time the winch started waiting for the ROV to be centred (-1: not waiting)
	bool bWinchStalled = false;		// the operator hauls in but the umbilical is already taut to the flying ROV
	bool bZoneInsideShown = false;	// marker colour now: green (ROV inside) or yellow
	double CableEndLift = 45.0;		// cm above the ROV's top where the umbilical ends: 45 latched (the lift point), 0 flying
	double LiftHalfHeight() const;	// half height of what hangs on the umbilical's end: the TMS, or just the termination
	double SheaveHeight() const;	// height of the sheave above the hinge with the A-frame upright

	// Last values written to the event log, to log only changes.
	ELarsState LoggedState = ELarsState::Stowed;
	bool bLoggedGo = true;
	bool bLoggedOverload = false;
	void LogChanges();

	ELarsState State = ELarsState::Stowed;
	float AFrameAngle = -25.0f;
	double UmbilicalLength = 0.0;	// cm, from the docking head to the top of the TMS
	/**
	 * No TMS: how much farther the ROV's centre hangs from the sheave than the umbilical length (the lift frame and
	 * half the ROV below the end of the cable), measured when it is released. The tether limit adds it, so a released
	 * ROV is not yanked up toward the A-frame by a cable that is not actually taut.
	 */
	double RovHangOffset = 0.0;		// cm
	double StowedLength = 0.0;		// cm, when the TMS sits on deck
	FVector2D TmsXY = FVector2D::ZeroVector;
	double PrevSheaveZ = 0.0;
	double PrevTmsZ = 0.0;
	double TmsVz = 0.0;				// cm/s
	double PrevTmsVz = 0.0;
	double TmsAccel = 0.0;			// m/s^2, smoothed
	double TensionKN = 0.0;
	double CompensationSpeed = 0.0;	// m/s currently paid out/in by AHC

	// Weather limits (motion history from the ship, as the MRU would report it).
	TArray<double> MotionTime;
	TArray<FVector2D> MotionRollPitch;
	double SampleTimer = 0.0;
	float CurrentHs = 0.0f;
	float CurrentWindKn = 0.0f;
	float MaxRollSeen = 0.0f;
	float MaxPitchSeen = 0.0f;
	float RollPerHs = 0.0f;			// the ship's response per metre of wave height (deg/m), smoothed: the forecast's
	float PitchPerHs = 0.0f;
	bool bResponseKnown = false;
	bool bGo = true;
	FString NoGoReason;
	static constexpr float GoAgainFraction = 0.9f;	// after a NO-GO, GO again only under 90 % of every limit
};
