// MaritimeSim - base class for every drivable surface vessel.

#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Pawn.h"
#include "Control/PIDController.h"
#include "Data/SimRecordable.h"
#include "Subsea/LarsSystem.h"
#include "VesselPawn.generated.h"

class UBoxComponent;
class UStaticMeshComponent;
class UStaticMesh;
class UChildActorComponent;
class ALarsSystem;
class UProceduralMeshComponent;
class UMaterialInterface;
class USpringArmComponent;
class UCameraComponent;
class UHullBuoyancyComponent;
class UMarinePropulsionComponent;
class UWakeTrailComponent;
class UInputAction;
class UInputMappingContext;
class UEnhancedInputComponent;
class ASeabed;
class FVesselMeshBuilder;
class UMaritimeNetSyncComponent;
class UDynamicPositioningComponent;
class UWindLoadComponent;
class UWaveDriftComponent;
struct FInputActionValue;
struct FHullShape;

/** The helm and winch levers as sent to the server in a networked game (one byte each, -127..127). */
USTRUCT()
struct FVesselHelmInput
{
	GENERATED_BODY()

	UPROPERTY() int8 Throttle = 0;
	UPROPERTY() int8 Rudder = 0;
	UPROPERTY() int8 Winch = 0;

	bool operator==(const FVesselHelmInput& Other) const { return Throttle == Other.Throttle && Rudder == Other.Rudder && Winch == Other.Winch; }
};

/** Bridge and LARS console buttons: done by the server. */
UENUM()
enum class EVesselAction : uint8 { ToggleAutopilot, Stop, LarsLaunch, LarsRecover, LarsHeaveCompensation, ToggleDP };

/**
 * Everything a drivable surface vessel needs: physics hull, floating, propulsion, wake, controls, camera,
 * heading autopilot and readouts. Concrete vessels (ASupportVessel, ACrewBoat) only set their dimensions and
 * numbers in the constructor and describe their looks (hull details + superstructure).
 *
 * Inheritance here, composition below: the base class holds the shared "what a vessel is", while each
 * capability lives in its own component (buoyancy, propulsion, wake) that could be reused on anything.
 * A common Unreal pattern: a thin class hierarchy for identity, components for behaviour.
 *
 * Controls: W/S throttle lever, A/D rudder, X stop, H heading hold, Tab next vessel, mouse look.
 */
UCLASS(Abstract)
class MARITIMESIM_API AVesselPawn : public APawn, public ISimRecordable
{
	GENERATED_BODY()
	friend class UMaritimePlaytestSubsystem;	// the playtest robot reads the levers' state, as a player reads the HUD
	friend class SConsoleOverlay;				// the conning display draws the levers and the autopilot

public:
	AVesselPawn();

	virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const override;
	virtual void OnConstruction(const FTransform& Transform) override;
	/**
	 * The body's velocity, also on a multiplayer client (APawn's version returns zero for a body whose physics is
	 * off, which is how clients show the vehicle; UMaritimeNetSyncComponent sets its velocity from the snapshots).
	 */
	virtual FVector GetVelocity() const override { return GetRootComponent() ? GetRootComponent()->GetComponentVelocity() : FVector::ZeroVector; }

	virtual void Tick(float DeltaSeconds) override;
	virtual void SetupPlayerInputComponent(UInputComponent* PlayerInputComponent) override;

	// ISimRecordable: what the data logger records for this vessel.
	virtual FString GetRecordName() const override;
	virtual void GetRecordFields(TArray<FString>& Names, TArray<double>& Values) const override;
	virtual void GetRecordInfo(TArray<FString>& Lines) const override;

	/** Name shown in the readouts. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Vessel")
	FString VesselName = TEXT("Vessel");

	/** Displacement (total mass). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Vessel", meta = (ClampMin = "100.0", Units = "kg"))
	float MassKg = 6000000.0f;

	/**
	 * Block coefficient: how much of the L x B x Depth box the real hull fills (the bow and the rounded bilges
	 * take volume away). Offshore vessels ~0.65-0.75; a tanker ~0.85; fast craft ~0.4-0.5.
	 */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Vessel", meta = (ClampMin = "0.3", ClampMax = "1.0"))
	float BlockCoefficient = 0.68f;

	/** Paint material: reads the colors stored in the mesh vertices (M_ShipPaint). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Vessel")
	TObjectPtr<UMaterialInterface> ShipMaterial;

	/** Foam material for the wake (M_WakeFoam). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Vessel")
	TObjectPtr<UMaterialInterface> WakeMaterial;

	/** How fast the throttle lever moves while W/S is held (fraction per second). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Vessel|Controls", meta = (ClampMin = "0.01"))
	float ThrottleRate = 0.35f;

	/**
	 * With the ROV out of its stowage (launching, in the water, recovering) the ship may only creep: steaming off would tow the
	 * ROV through the water on its umbilical and part it. A governor takes thrust off as the speed nears this (the lever stays
	 * where the helm left it); DP is not affected. Found by the playtest monkey: the ship towed the ROV at 4.8 m/s.
	 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Vessel|Controls", meta = (ClampMin = "0.5", DisplayName = "ROV Deployed Max Speed (kn)"))
	float RovDeployedMaxKn = 2.0f;

	/**
	 * How fast the rudder can swing (full range fraction per second). Real steering gear is slow: the rules
	 * (SOLAS) require 35 deg to 30 deg on the other side in 28 s. Here a bit faster to feel responsive.
	 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Vessel|Controls", meta = (ClampMin = "0.01"))
	float RudderRate = 0.5f;

	/** Heading-hold autopilot: error in degrees -> rudder command. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Vessel|Autopilot")
	FPIDController HeadingPID;

	/**
	 * A real 3D model of the vessel, shown instead of the generated hull (e.g. R/V Gunnerus from NTNU's open data).
	 * It is fitted onto the physics box automatically: centred, keel on the bottom of the box. HullModelOffset
	 * corrects rotation/scale (the model's bow must end up along +X) and can nudge the position.
	 */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Vessel|Model")
	TObjectPtr<UStaticMesh> HullModel;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Vessel|Model")
	FTransform HullModelOffset;

	/** Design draft (m): how deep the hull floats at rest, from Archimedes. */
	double GetDesignDraftM() const;

	/** The launch and recovery system mounted on this vessel, if it has one. */
	ALarsSystem* GetLars() const;

	/**
	 * Height of the centre of gravity above the keel, as a fraction of the hull depth (keel to deck). It sets the
	 * stability: GM = KB + BM - KG. Low = stiff ship with a short, snappy roll; high = tender ship with a long,
	 * slow roll (and, too high, one that capsizes). Real ships sit around 0.6-0.8 of the depth.
	 * With the roll radius of gyration k (the physics body's: sqrt(Ixx / mass)) it gives the natural roll period,
	 * T = 2 pi k / sqrt(g GM): the knob to tune a ship's roll to a measured period.
	 */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Vessel", meta = (ClampMin = "0.1", ClampMax = "1.2"))
	float CentreOfGravityHeight = 0.3125f;

	/** Server: throttle and rudder to zero, autopilot off (scenario setup). */
	void StopEngines();

	// --- Crew stations (multiplayer): a LARS operator who is not at the helm ----------------------------------------
	/** Server: launch / recover / heave compensation from the LARS console. False = not a LARS action or no LARS. */
	bool LarsCommand(EVesselAction Action, FString& OutMessage);

	/** Server: the operator's winch lever (+1 haul in, -1 pay out). Repeat it while held; it lets go by itself. */
	void SetOperatorWinch(float Command);

	/**
	 * Fits the LARS to this ship (A-frame model, limits, TMS or not). The LARS calls it on its host at the start of
	 * its own BeginPlay: in Play the child actor is re-created from the class defaults, so settings made only in
	 * the editor (OnConstruction) would be lost, and the order in which actors begin play is not guaranteed.
	 */
	virtual void ConfigureLars(ALarsSystem& Lars) {}

protected:
	/** Where the hull model sits relative to the physics box (centred, keel on the bottom of the box). */
	FTransform GetHullModelTransform() const;

	/** For subclasses' constructors: mount a LARS (spawned as a child actor) at a point on deck, in hull axes (cm). */
	void CreateLarsMount(const FVector& Location);

	UPROPERTY(VisibleAnywhere, Category = "Vessel")
	TObjectPtr<UStaticMeshComponent> HullModelMesh;

	/**
	 * A Child Actor Component spawns and owns another actor (here the LARS) attached at this point: it shows up in the
	 * editor, moves with the ship and is destroyed with it.
	 */
	UPROPERTY(VisibleAnywhere, Category = "Vessel")
	TObjectPtr<UChildActorComponent> LarsMount;

	virtual void BeginPlay() override;
	virtual void UnPossessed() override;

	/** Lets a vessel tweak the generic hull (forecastle, bow, colors) before it is built. */
	virtual void ConfigureHull(FHullShape& Hull) const {}

	/** Adds the vessel's deckhouse, masts, cranes... on top of the hull. */
	virtual void AddSuperstructure(FVesselMeshBuilder& Mesh, const FHullShape& Hull) const {}

	/** Lets a vessel add its own keys (e.g. LARS controls). Called once, while the input is being built. */
	virtual void AddExtraInput(UInputMappingContext* Context) {}

	/** Binds the extra keys added in AddExtraInput. */
	virtual void BindExtraInput(UEnhancedInputComponent* Input) {}

	/** Extra lines for the on-screen readouts (only called for the vessel the player is driving). */
	virtual void ShowExtraReadouts() const {}

	UPROPERTY(VisibleAnywhere, Category = "Vessel")
	TObjectPtr<UBoxComponent> HullBody;

	/** Hull and superstructure, generated in code. Looks only, no collision. */
	UPROPERTY(VisibleAnywhere, Category = "Vessel")
	TObjectPtr<UProceduralMeshComponent> ShipMesh;

	UPROPERTY(VisibleAnywhere, Category = "Vessel")
	TObjectPtr<USpringArmComponent> CameraArm;

	UPROPERTY(VisibleAnywhere, Category = "Vessel")
	TObjectPtr<UCameraComponent> Camera;

	UPROPERTY(VisibleAnywhere, Category = "Vessel")
	TObjectPtr<UHullBuoyancyComponent> Buoyancy;

	UPROPERTY(VisibleAnywhere, Category = "Vessel")
	TObjectPtr<UMarinePropulsionComponent> Propulsion;

	UPROPERTY(VisibleAnywhere, Category = "Vessel")
	TObjectPtr<UWakeTrailComponent> Wake;

	/** Dynamic positioning (G): holds position and heading with the thrusters, e.g. during ROV work. */
	UPROPERTY(VisibleAnywhere, Category = "Vessel")
	TObjectPtr<UDynamicPositioningComponent> DynamicPositioning;

	/** Wind force and moment on the hull and superstructure (areas set per ship). */
	UPROPERTY(VisibleAnywhere, Category = "Vessel")
	TObjectPtr<UWindLoadComponent> WindLoad;

	/** Mean wave drift force (the steady push of the waves the hull reflects). */
	UPROPERTY(VisibleAnywhere, Category = "Vessel")
	TObjectPtr<UWaveDriftComponent> WaveDrift;

private:
	FHullShape MakeHullShape() const;
	void SetupHullProbes(const FHullShape& Hull);
	void BuildShipMesh();

	void BuildInput();
	void OnThrottle(const FInputActionValue& Value);
	void OnThrottleReleased(const FInputActionValue& Value);
	void OnRudder(const FInputActionValue& Value);
	void OnRudderReleased(const FInputActionValue& Value);
	void OnLook(const FInputActionValue& Value);
	void OnToggleAutopilot(const FInputActionValue& Value);
	void OnToggleDP(const FInputActionValue& Value);
	void OnStop(const FInputActionValue& Value);
	void OnNextVessel(const FInputActionValue& Value);
	void OnFreeCamera(const FInputActionValue& Value);
	void OnLarsLaunch(const FInputActionValue& Value);
	void OnLarsRecover(const FInputActionValue& Value);
	void OnLarsHeaveCompensation(const FInputActionValue& Value);
	void OnWinch(const FInputActionValue& Value);
	void OnWinchReleased(const FInputActionValue& Value);
	void Notify(const FString& Message);
	void ShowReadouts() const;

	// Networking: levers go to the server (which runs the ship and the LARS); buttons are actions done there.
	void SendHelm(float DeltaSeconds);
	void ApplyHelm(const FVesselHelmInput& In);
	void RequestVesselAction(EVesselAction Action);
	void DoVesselAction(EVesselAction Action);

	UFUNCTION(Server, Unreliable)
	void ServerHelm(const FVesselHelmInput& In);

	UFUNCTION(Server, Reliable)
	void ServerVesselAction(EVesselAction Action);

	UFUNCTION(Client, Reliable)
	void ClientNotify(const FString& Message);

	/** Multiplayer: the server sends the hull's state (and the LARS's moving parts); clients replay it. */
	UPROPERTY(VisibleAnywhere, Category = "Vessel")
	TObjectPtr<UMaritimeNetSyncComponent> NetSync;

	/** The LARS's state for clients' readouts (the LARS is a local child actor on every machine). */
	UPROPERTY(Replicated)
	FLarsNetState LarsNet;

	/**
	 * Where along the hull the buoyancy is centered (cm); the center of mass is moved here (ballast).
	 * UPROPERTY so it is copied when Play duplicates the level (plain C++ members are not).
	 */
	UPROPERTY(VisibleInstanceOnly, Category = "Vessel")
	float CenterOfBuoyancyX = 0.0f;

	// Input objects are created in code to keep everything in one place. Production projects usually keep
	// them as assets (IA_*, IMC_*) so designers can remap keys without touching C++.
	UPROPERTY()
	TObjectPtr<UInputMappingContext> InputContext;

	UPROPERTY()
	TObjectPtr<UInputAction> ThrottleAction;

	UPROPERTY()
	TObjectPtr<UInputAction> RudderAction;

	UPROPERTY()
	TObjectPtr<UInputAction> LookAction;

	UPROPERTY()
	TObjectPtr<UInputAction> AutopilotAction;

	UPROPERTY()
	TObjectPtr<UInputAction> StopAction;

	UPROPERTY()
	TObjectPtr<UInputAction> DPAction;

	UPROPERTY()
	TObjectPtr<UInputAction> NextVesselAction;

	UPROPERTY()
	TObjectPtr<UInputAction> FreeCameraAction;

	// LARS operator console: L launch, K recover, P heave compensation, arrows winch.
	UPROPERTY()
	TObjectPtr<UInputAction> LarsLaunchAction;

	UPROPERTY()
	TObjectPtr<UInputAction> LarsRecoverAction;

	UPROPERTY()
	TObjectPtr<UInputAction> LarsHeaveCompAction;

	UPROPERTY()
	TObjectPtr<UInputAction> WinchAction;

	TWeakObjectPtr<ASeabed> Seabed;	// weak: we only read from it and don't keep it alive

	float ThrottleInput = 0.0f;		// -1..1 while W/S is held (on the server: from the local keys or a client)
	float RudderInput = 0.0f;		// -1..1 while A/D is held

	// The levers on THIS machine (sent to the server when this is a client).
	float LocalThrottle = 0.0f;
	float LocalRudder = 0.0f;
	float LocalWinch = 0.0f;
	FVesselHelmInput LastSentHelm;
	float OperatorWinch = 0.0f;			// LARS operator's lever (server)
	double OperatorWinchUntil = 0.0;
	float HelmSendTimer = 0.0f;

	UPROPERTY(Replicated)
	float ThrottleSetpoint = 0.0f;	// lever position

	UPROPERTY(Replicated)
	float RudderPosition = 0.0f;	// actual rudder, follows the command at RudderRate

	UPROPERTY(Replicated)
	bool bAutopilot = false;

	UPROPERTY(Replicated)
	float TargetHeading = 0.0f;
};
