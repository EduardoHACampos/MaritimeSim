// MaritimeSim - work-class ROV (remotely operated vehicle).

#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Pawn.h"
#include "Control/PIDController.h"
#include "Data/SimRecordable.h"
#include "RovPawn.generated.h"

class UBoxComponent;
class UProceduralMeshComponent;
class UStaticMeshComponent;
class UStaticMesh;
class UMaterialInterface;
class USpringArmComponent;
class UCameraComponent;
class USpotLightComponent;
class UHullBuoyancyComponent;
class UInputAction;
class UInputMappingContext;
class ASeabed;
class ALarsSystem;
class UManipulatorArmComponent;
class UMaritimeNetSyncComponent;
class UForwardSonarComponent;
class UUsblComponent;
class UWaterParticlesComponent;
struct FInputActionValue;

/**
 * The pilot's sticks as sent to the server in a networked game: each axis packed into one byte (-127..127), a few
 * dozen times a second. The server runs the vehicle with them; the client never moves the ROV itself.
 */
USTRUCT()
struct FRovPilotInput
{
	GENERATED_BODY()

	UPROPERTY() int8 Surge = 0;
	UPROPERTY() int8 Sway = 0;
	UPROPERTY() int8 Heave = 0;
	UPROPERTY() int8 Yaw = 0;
	UPROPERTY() int8 Arm[5] = { 0, 0, 0, 0, 0 };	// swing, shoulder, elbow, wrist, rotate
	UPROPERTY() int8 Jaw = 0;

	static int8 Pack(float Value) { return static_cast<int8>(FMath::RoundToInt(FMath::Clamp(Value, -1.0f, 1.0f) * 127.0f)); }
	static float Unpack(int8 Value) { return Value / 127.0f; }

	bool operator==(const FRovPilotInput& Other) const
	{
		return Surge == Other.Surge && Sway == Other.Sway && Heave == Other.Heave && Yaw == Other.Yaw && Jaw == Other.Jaw
			&& FMemory::Memcmp(Arm, Other.Arm, sizeof(Arm)) == 0;
	}
};

/** Button presses that change the vehicle's state: done by the server, which replicates the result. */
UENUM()
enum class ERovAction : uint8
{
	ToggleHeading, ToggleDepth, ToggleAltitude, ToggleStation, LaunchOrDock,
	ToggleLights, LightsUp, LightsDown, GainUp, GainDown, ToggleArmMode, ArmStow, ToggleArcade
};

/**
 * Work-class ROV, the type operated from offshore support vessels for construction, inspection and
 * intervention: ~2.5 x 1.7 x 1.9 m, ~4 t, open aluminium frame, yellow syntactic-foam buoyancy block on top
 * (makes it almost weightless in water and keeps it upright), 4 horizontal vectored thrusters + 3 vertical,
 * two manipulator arms, cameras and lights at the front.
 *
 * Physics: 6 degrees of freedom. Buoyancy (slightly positive, the standard "fail-safe": if power is lost it
 * slowly floats up), quadratic drag and added mass per axis (an ROV is a bluff box, so the water it drags
 * along is large in every direction), thrusters with their own response time, a righting moment because
 * the foam (center of buoyancy) sits above the heavy frame (center of gravity).
 *
 * Pilot aids, as on a real ROV control system: auto heading, auto depth, auto altitude (height above the
 * seabed from the altimeter) and station keeping (hold position over the seabed, normally from the DVL).
 * All are PID controllers that add to the pilot's commands.
 *
 * Launched and recovered by the LARS (ALarsSystem): it rides down docked under the TMS and flies out on its
 * tether. While docked, physics is off and the ROV is carried by the TMS.
 */
UCLASS()
class MARITIMESIM_API ARovPawn : public APawn, public ISimRecordable
{
	GENERATED_BODY()
	friend class UMaritimePlaytestSubsystem;	// the playtest robot reads the switches' state, as a player reads the HUD
	friend class SConsoleOverlay;				// the pilot's screen draws the switches and targets

public:
	ARovPawn();

	virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const override;
	virtual void OnConstruction(const FTransform& Transform) override;
	/**
	 * The body's velocity, also on a multiplayer client (APawn's version returns zero for a body whose physics is
	 * off, which is how clients show the vehicle; UMaritimeNetSyncComponent sets its velocity from the snapshots).
	 */
	virtual FVector GetVelocity() const override { return GetRootComponent() ? GetRootComponent()->GetComponentVelocity() : FVector::ZeroVector; }

	virtual void Tick(float DeltaSeconds) override;
	virtual void SetupPlayerInputComponent(UInputComponent* PlayerInputComponent) override;

	// --- Docking, driven by the LARS / TMS ---------------------------------------------------------------------

	/** Parks the ROV in its TMS: physics off, eases into the dock point (or snaps, if bInstant) and stays attached. */
	void DockTo(USceneComponent* DockPoint, bool bInstant = false);

	/** Leaves the TMS: physics on, free to fly within TetherMaxLength of the tether anchor. */
	void Undock(USceneComponent* TetherAnchor, float TetherMaxLengthCm);

	UFUNCTION(BlueprintPure, Category = "ROV")
	bool IsDocked() const { return bDocked; }
	/** Easing into the docking head / TMS (the last 2 s before it latches). */
	bool IsDocking() const { return bDocking; }

	// Sensor readings (as the vehicle's own instruments would give them).
	/** Depth sensor: metres below the sea surface (pressure). */
	float GetDepthM() const;
	/** Altimeter: metres from the skids to the seabed. */
	float GetAltitudeM() const;
	/** Gyro: heading 0-360, clockwise, +X = north. */
	float GetHeadingDeg() const;
	/** Actual thruster forces (N) after the spin-up lag: 4 horizontal, and each of the 3 vertical. */
	void GetThrusterOutputs(float OutHorizontal[4], float& OutVertical) const
	{
		for (int32 i = 0; i < 4; ++i) { OutHorizontal[i] = HorizontalThrust[i]; }
		OutVertical = VerticalThrust;
	}

	/** Changes how far the ROV may go from its tether anchor (cm), e.g. when the winch pays out umbilical. */
	void SetTetherMaxLength(float LengthCm) { TetherMaxLength = LengthCm; }

	/** Half of the vehicle's height (cm), from its physics body: the LARS uses it to stack ROV and TMS. */
	float GetBodyHalfHeight() const;

	/** The manipulator arm (joint angles, jaw), e.g. for telemetry. */
	const UManipulatorArmComponent* GetManipulator() const { return Manipulator; }
	UManipulatorArmComponent* GetManipulator() { return Manipulator; }

	// --- Crew stations (multiplayer) --------------------------------------------------------------------------------
	/**
	 * Server: manipulator commands from a co-pilot at the arm station (another player). While they keep coming, the
	 * pilot's own arm switches are ignored: on a work-class ROV the pilot flies and the co-pilot runs the arm.
	 */
	void ApplyCoPilotInput(const FRovPilotInput& In);
	bool HasCoPilot() const;

	/** This machine's view of this ROV: the jaw camera (true) or the pilot camera (for a co-pilot watching it). */
	void ShowJawView(bool bJaw);

	/** Navigation sensors: forward-looking sonar and the USBL transponder the ship tracks. */
	UForwardSonarComponent* GetSonar() const { return Sonar; }
	UUsblComponent* GetUsbl() const { return Usbl; }

	/** Lamps switched on by the pilot (they only light once submerged). */
	bool AreLightsOn() const { return bLightsOn; }

	/** Particles alive now (for tests): bubbles and stirred-up silt. */
	int32 GetBubbleCount() const;
	int32 GetSiltCount() const;

	/** Pull of the current on the umbilical, felt at the ROV (N). */
	float GetTetherDragN() const { return TetherDragN; }
	/** The cable pulling the ROV back when it is at the end of its length (N): what the umbilical carries at the ROV. */
	float GetTetherPullN() const { return TetherPullN; }

	// --- Scenarios (server) ---------------------------------------------------------------------------------------
	/** Clean start: arcade and autopilots off, sticks released, arm folded, lamps as asked. */
	void PrepareForScenario(bool bLights);

	/**
	 * Depth hold on at the current depth: what the pilot gets the moment the ROV is released. It is trimmed a little
	 * buoyant (as real ROVs are, so a dead one floats up), and hands-off it would drift to the surface. Moving up or down
	 * takes over, as with any auto function.
	 */
	void EngageDepthHold();

	/** Moves a free-flying ROV (not docked) to a spot, level, at rest. */
	void PlaceAt(const FVector& Location, float YawDeg);

	/** The ship whose LARS launched this ROV (none = free-flying, e.g. from a vessel that isn't simulated). */
	void SetHomeVessel(AActor* Vessel) { HomeVessel = Vessel; }
	AActor* GetHomeVessel() const { return HomeVessel; }

	/** Arcade mode (P): no physics, direct fast control, clear water, quick mechanics. For demos. */
	UFUNCTION(BlueprintPure, Category = "ROV")
	bool IsArcade() const { return bArcade; }

	/** Arcade cruising speed (m/s) at full stick. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "ROV|Arcade", meta = (ClampMin = "0.5", ClampMax = "20.0", Units = "MetersPerSecond"))
	float ArcadeSpeed = 4.0f;

	/** Arcade turn rate (deg/s) at full stick. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "ROV|Arcade", meta = (ClampMin = "5.0", ClampMax = "180.0"))
	float ArcadeTurnRate = 60.0f;

	/** A button press (auto functions, lights, arm...): done on the server, sent there from a client. */
	void RequestAction(ERovAction Action);

	/** The pilot's sticks on this machine, -1..1 (used by the input bindings and by automated tests). */
	void SetLocalPilotAxes(float Surge, float Sway, float Heave, float Yaw);
	void SetLocalArmCommand(int32 Joint, float Command);
	void SetLocalJawCommand(float Command) { LocalJaw = FMath::Clamp(Command, -1.0f, 1.0f); }

	// ISimRecordable
	virtual FString GetRecordName() const override { return TEXT("rov"); }
	virtual void GetRecordFields(TArray<FString>& Names, TArray<double>& Values) const override;
	virtual void GetRecordInfo(TArray<FString>& Lines) const override;
	/** Mass in air. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "ROV", meta = (ClampMin = "100.0", Units = "kg"))
	float MassKg = 4763.0f;	// Doc Ricketts: 10,500 lb

	/**
	 * Net buoyancy in water: positive = floats up. Work-class ROVs are trimmed slightly positive (a few tens of
	 * kg) so that with the thrusters off they rise slowly to the surface instead of sinking.
	 */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "ROV", meta = (Units = "kg"))
	float NetBuoyancyKg = 20.0f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "ROV|Thrusters", meta = (ClampMin = "0.0", DisplayName = "Horizontal Thruster Max (kN)"))
	float HorizontalThrusterKN = 2.26f;	// Doc Ricketts: > 650 kgf forward from 4 thrusters at 45 deg

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "ROV|Thrusters", meta = (ClampMin = "0.0", DisplayName = "Vertical Thruster Max (kN)"))
	float VerticalThrusterKN = 1.8f;	// Doc Ricketts: > 550 kgf vertical from 3 thrusters

	/** Time for a thruster to reach ~63% of a new command (motor + propeller spin-up). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "ROV|Thrusters", meta = (ClampMin = "0.01", Units = "s"))
	float ThrusterTimeConstant = 0.3f;

	/** Quadratic drag per axis, kN per (m/s)^2. Top speed ~3 kn forward, slower sideways and vertically. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "ROV|Hydrodynamics")
	FVector DragKN = FVector(2.7, 3.5, 4.5);

	/** Quadratic yaw drag, kN*m per (rad/s)^2. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "ROV|Hydrodynamics")
	float YawDragKNm = 16.0f;

	/** Linear roll/pitch damping, kN*m per rad/s. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "ROV|Hydrodynamics")
	float RollPitchDampingKNm = 8.0f;

	/** Added mass as a fraction of the ROV's mass, per axis (surge, sway, heave). Bluff body: large. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "ROV|Hydrodynamics")
	FVector AddedMass = FVector(0.6, 0.8, 1.0);

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "ROV|Hydrodynamics", meta = (ClampMin = "0.0"))
	float AddedInertiaYaw = 0.5f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "ROV|Autopilot")
	FPIDController HeadingPID;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "ROV|Autopilot")
	FPIDController DepthPID;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "ROV|Autopilot")
	FPIDController AltitudePID;

	/** Station keeping: one PID along the ROV's forward axis, one along its sideways axis (same gains). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "ROV|Autopilot")
	FPIDController StationSurgePID;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "ROV|Autopilot")
	FPIDController StationSwayPID;

	/**
	 * A real ROV model (static mesh) to show instead of the generated one. Its pivot should be at the center of
	 * the vehicle with X forward; use ModelOffset to correct position, rotation and scale (FBX from other tools
	 * often comes in meters or with Y forward).
	 */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "ROV|Model")
	TObjectPtr<UStaticMesh> ModelOverride;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "ROV|Model")
	FTransform ModelOffset;

	/**
	 * Resize the physics body to the real model's bounding box and center the model on it, so the vehicle
	 * collides, floats and docks with the size it is drawn with.
	 */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "ROV|Model")
	bool bFitBodyToModel = true;

	/**
	 * LED floodlights, as on work-class ROVs, daylight white (5,600-6,500 K). Set as luminous intensity on the
	 * beam axis. One ~10,000 lm LED lamp with a ~75 deg beam gives ~5,600 cd (DSPL LED SeaLite datasheet), but
	 * a work-class ROV carries 6-10 of them: each of the two lamps here stands for one side's bank (~2.5 lamps,
	 * 14,000 cd). The pilot dims them in 8 steps; less light often means less backscatter.
	 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "ROV|Lights", meta = (ClampMin = "0.0", DisplayName = "Lamp Intensity (cd, each, full dimmer)"))
	float LampCandela = 14000.0f;

	/** Where the lamp's light is cut off (m). The water absorbs it long before; this only bounds the cost. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "ROV|Lights", meta = (ClampMin = "1.0", Units = "m"))
	float LampRangeMeters = 30.0f;

	/** Beam shape, half angles (deg): full brightness inside Inner, fading to nothing at Outer (soft edge). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "ROV|Lights", meta = (ClampMin = "1.0", ClampMax = "80.0"))
	float LampInnerConeDeg = 15.0f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "ROV|Lights", meta = (ClampMin = "1.0", ClampMax = "80.0"))
	float LampOuterConeDeg = 40.0f;	// ~80 deg beam, like a wide LED flood (SeaLite Sphere ~80 deg)

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "ROV|Lights", meta = (ClampMin = "1700.0", ClampMax = "12000.0", DisplayName = "Lamp Colour Temperature (K)"))
	float LampColorTemperature = 6000.0f;

	/**
	 * Diameter of the cable to the surface (umbilical, or the TMS tether) for its drag in the current. Armoured
	 * work-class umbilicals are ~25-40 mm; the drag of a few hundred metres of it can exceed the ROV's own.
	 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "ROV|Tether", meta = (ClampMin = "5.0", ClampMax = "80.0", Units = "mm"))
	float TetherDiameterMm = 32.0f;

	/** Drag coefficient of the cable across the flow (a long smooth cylinder: ~1.2). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "ROV|Tether", meta = (ClampMin = "0.1", ClampMax = "3.0"))
	float TetherDragCoefficient = 1.2f;

	/** Gamepad right stick: push up to rise (ArduSub default). Some ROV controllers do the opposite (push = dive). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "ROV|Controls")
	bool bInvertGamepadVertical = false;

	/** Flight stick: flip if pushing the stick forward moves the ROV backwards on your stick. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "ROV|Controls")
	bool bInvertFlightStickPitch = false;

	/** Paint material for the generated model (reads vertex colors, M_ShipPaint). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "ROV|Model")
	TObjectPtr<UMaterialInterface> PaintMaterial;

protected:
	virtual void BeginPlay() override;
	virtual void UnPossessed() override;

private:
	void BuildRovMesh();
	void ComputeThrusterAllocation();
	void UpdateAutopilot(float DeltaSeconds, float& Surge, float& Sway, float& Heave, float& Yaw);
	void ApplyThrustersAndHydrodynamics(float DeltaSeconds, float Surge, float Sway, float Heave, float Yaw);
	void ApplyTetherLimit();
	void ApplyTetherDrag();
	void UpdateDocking(float DeltaSeconds);
	void ShowReadouts() const;
	void Notify(const FString& Message);

	// Networking: the local sticks go to the server, which runs the vehicle; buttons are actions done there.
	void SendPilotInput(float DeltaSeconds);
	void ApplyPilotInput(const FRovPilotInput& In);
	void DoAction(ERovAction Action);

	UFUNCTION(Server, Unreliable)
	void ServerPilotInput(const FRovPilotInput& In);

	UFUNCTION(Server, Reliable)
	void ServerAction(ERovAction Action);

	UFUNCTION(Client, Reliable)
	void ClientNotify(const FString& Message);

	UFUNCTION()
	void OnRep_ArmMode();

	ALarsSystem* FindLars() const;

	void BuildInput();
	void BuildGamepadContexts();
	void OnSurge(const FInputActionValue& Value);
	void OnSway(const FInputActionValue& Value);
	void OnHeave(const FInputActionValue& Value);
	void OnYaw(const FInputActionValue& Value);
	void OnSurgeReleased(const FInputActionValue& Value) { LocalSurge = 0.0f; }
	void OnSwayReleased(const FInputActionValue& Value) { LocalSway = 0.0f; }
	void OnHeaveReleased(const FInputActionValue& Value) { LocalHeave = 0.0f; }
	void OnYawReleased(const FInputActionValue& Value) { LocalYaw = 0.0f; }
	void OnLook(const FInputActionValue& Value);
	void OnToggleHeading(const FInputActionValue& Value);
	void OnToggleDepth(const FInputActionValue& Value);
	void OnToggleAltitude(const FInputActionValue& Value);
	void OnToggleStation(const FInputActionValue& Value);
	void OnLaunchOrDock(const FInputActionValue& Value);
	void OnToggleLights(const FInputActionValue& Value);
	void OnNextVehicle(const FInputActionValue& Value);
	void OnToggleCamera(const FInputActionValue& Value);
	void OnFreeCamera(const FInputActionValue& Value);
	void OnArmStow(const FInputActionValue& Value);
	void OnGainStep(float Step);
	void OnLightsStep(int32 Step);
	void LaunchOrDock();
	void ToggleArmMode();
	void SetArcade(bool bOn);
	void UpdateArcade(float DeltaSeconds);
	void OnToggleArcade(const FInputActionValue& Value);
	void OnCameraTilt(const FInputActionValue& Value);
	void OnCameraPan(const FInputActionValue& Value);
	void OnCameraCenter(const FInputActionValue& Value);
	void OnToggleArmMode(const FInputActionValue& Value);
	void OnThrottle(float RawValue);
	void ApplyLamps();
	void SetGamepadContexts(bool bAdd);

	UPROPERTY(VisibleAnywhere, Category = "ROV")
	TObjectPtr<UBoxComponent> RovBody;

	UPROPERTY(VisibleAnywhere, Category = "ROV")
	TObjectPtr<UProceduralMeshComponent> RovMesh;

	UPROPERTY(VisibleAnywhere, Category = "ROV")
	TObjectPtr<UStaticMeshComponent> ModelMesh;

	UPROPERTY(VisibleAnywhere, Category = "ROV")
	TObjectPtr<USpringArmComponent> CameraArm;

	/** Third-person chase camera (V). */
	UPROPERTY(VisibleAnywhere, Category = "ROV")
	TObjectPtr<UCameraComponent> Camera;

	/**
	 * The pilot's camera: fixed on the front of the vehicle like the main HD camera of a real ROV, on a pan-and-tilt
	 * unit moved with the mouse. This is all a real pilot sees (plus sonar and the telemetry overlay).
	 */
	UPROPERTY(VisibleAnywhere, Category = "ROV")
	TObjectPtr<UCameraComponent> PilotCamera;

	UPROPERTY(VisibleAnywhere, Category = "ROV")
	TObjectPtr<USpotLightComponent> LightPort;

	UPROPERTY(VisibleAnywhere, Category = "ROV")
	TObjectPtr<USpotLightComponent> LightStarboard;

	// The model's other lamp heads (the Doc Ricketts model carries six): a pair low on the sides, aimed down at the
	// seabed ahead, and a pair on the small pan-and-tilt at the top of the front, aimed straight ahead.
	UPROPERTY(VisibleAnywhere, Category = "ROV")
	TObjectPtr<USpotLightComponent> LightMidPort;

	UPROPERTY(VisibleAnywhere, Category = "ROV")
	TObjectPtr<USpotLightComponent> LightMidStarboard;

	UPROPERTY(VisibleAnywhere, Category = "ROV")
	TObjectPtr<USpotLightComponent> LightTwinPort;

	UPROPERTY(VisibleAnywhere, Category = "ROV")
	TObjectPtr<USpotLightComponent> LightTwinStarboard;

	/** The lamps fitted on this vehicle (six on the real model, two on the generated one) and each one's share of LampCandela. */
	TArray<TPair<USpotLightComponent*, float>> FittedLamps() const;

	/**
	 * The main camera's pan-and-tilt (Tools/split_rov_camera.py): the tilt axle turns with the pan, the camera (clamp,
	 * housing, port) tilts as well, and the pilot's view is from its port. Without those meshes the pilot camera floats
	 * at the front of the body as before.
	 */
	UPROPERTY(VisibleAnywhere, Category = "ROV|Camera")
	TObjectPtr<UStaticMeshComponent> CameraPanMesh;

	UPROPERTY(VisibleAnywhere, Category = "ROV|Camera")
	TObjectPtr<UStaticMeshComponent> CameraTiltMesh;

	bool HasPanTilt() const;
	/** Puts the pan-and-tilt (or the floating pilot camera) at CameraPan / CameraTilt. */
	void ApplyCameraPose();

	UPROPERTY(VisibleAnywhere, Category = "ROV")
	TObjectPtr<UForwardSonarComponent> Sonar;

	UPROPERTY(VisibleAnywhere, Category = "ROV")
	TObjectPtr<UUsblComponent> Usbl;

	UPROPERTY(VisibleAnywhere, Category = "ROV")
	TObjectPtr<UHullBuoyancyComponent> Buoyancy;

	/** Air coming out of the frame after it goes under, and bubbles a thruster sucks down near the surface. */
	UPROPERTY(VisibleAnywhere, Category = "ROV|Effects")
	TObjectPtr<UWaterParticlesComponent> Bubbles;

	/** Seabed silt the thruster jets stir up close to the bottom (it settles back over a minute or so). */
	UPROPERTY(VisibleAnywhere, Category = "ROV|Effects")
	TObjectPtr<UWaterParticlesComponent> Silt;

	/** Pictures only, on every machine that draws: bubbles in the splash zone and near the surface, silt near the bottom. */
	void UpdateWaterEffects(float DeltaSeconds);
	bool bFxWaterKnown = false;
	bool bFxWasInWater = false;
	float FxTimeInAir = 0.0f;		// how long the frame was out of the water: how much air it trapped
	float FxAirLeft = 0.0f;			// air still trickling out after going under, 1 -> 0
	float FxAirCarry = 0.0f;
	float FxCarry[7][2] = {};		// per thruster: bubbles, silt (fractions of a particle carried to the next frame)
	FRandomStream FxRandom;

	/** Hydraulic manipulator on the front, moved joint by joint (arrows, PgUp/PgDn, Home/End, R/T, Z/X, B). */
	UPROPERTY(VisibleAnywhere, Category = "ROV")
	TObjectPtr<UManipulatorArmComponent> Manipulator;

	/** Multiplayer: the server sends this vehicle's state (and arm pose); clients replay it smoothly. */
	UPROPERTY(VisibleAnywhere, Category = "ROV")
	TObjectPtr<UMaritimeNetSyncComponent> NetSync;

	/** Keyboard + buttons that mean the same in every mode. */
	UPROPERTY()
	TObjectPtr<UInputMappingContext> InputContext;

	/** Gamepad / flight-stick axes while flying the vehicle, and while working the arm (View button switches). */
	UPROPERTY()
	TObjectPtr<UInputMappingContext> GamepadFlyContext;

	UPROPERTY()
	TObjectPtr<UInputMappingContext> GamepadArmContext;

	UPROPERTY()
	TArray<TObjectPtr<UInputAction>> InputActions;	// kept alive by the GC through this array

	TWeakObjectPtr<ASeabed> Seabed;
	TWeakObjectPtr<USceneComponent> TetherAnchor;
	TWeakObjectPtr<USceneComponent> DockTarget;

	// Replicated: state the server owns, sent to every client for the readouts and the lamps.
	UPROPERTY(Replicated)
	TObjectPtr<AActor> HomeVessel;

	UPROPERTY(Replicated)
	float TetherMaxLength = 25000.0f;	// cm

	float PrevTetherMaxLength = -1.0f;	// last frame's, for how fast the winch is changing it (cm)

	UPROPERTY(Replicated)
	float TetherOutM = 0.0f;			// tether paid out (distance to its anchor), for the readouts

	UPROPERTY(Replicated)
	float TetherDragN = 0.0f;			// pull of the current on the cable, felt at the ROV (N)

	UPROPERTY(Replicated)
	float TetherPullN = 0.0f;			// the cable pulling the ROV back at the end of its length (N): umbilical tension at the ROV

	UPROPERTY(Replicated)
	bool bDocked = false;

	UPROPERTY(Replicated)
	bool bDocking = false;				// easing into the TMS before attaching

	UPROPERTY(Replicated)
	bool bArcade = false;				// no physics, direct control (see IsArcade)

	FVector ArcadeVelocity = FVector::ZeroVector;	// cm/s
	float ArcadeYawRate = 0.0f;						// deg/s
	float DockBlend = 0.0f;
	FTransform DockStart;

	// Pilot inputs the vehicle runs with, -1..1 (on the server: from the local sticks or a client's messages).
	float SurgeInput = 0.0f;
	float SwayInput = 0.0f;
	float HeaveInput = 0.0f;
	float YawInput = 0.0f;

	// The sticks on THIS machine, -1..1 (sent to the server when this is a client).
	float LocalSurge = 0.0f;
	float LocalSway = 0.0f;
	float LocalHeave = 0.0f;
	float LocalYaw = 0.0f;
	float LocalArm[5] = { 0, 0, 0, 0, 0 };
	float LocalJaw = 0.0f;
	FRovPilotInput LastSentInput;
	float InputSendTimer = 0.0f;

	// Auto functions
	UPROPERTY(Replicated)
	bool bAutoHeading = false;

	UPROPERTY(Replicated)
	bool bAutoDepth = false;

	UPROPERTY(Replicated)
	bool bAutoAltitude = false;

	UPROPERTY(Replicated)
	bool bStationKeeping = false;

	UPROPERTY(Replicated)
	float TargetHeading = 0.0f;

	UPROPERTY(Replicated)
	float TargetDepth = 0.0f;

	UPROPERTY(Replicated)
	float TargetAltitude = 0.0f;

	FVector2D StationTarget = FVector2D::ZeroVector;	// world XY, cm

	// Thrusters: 4 horizontal (vectored) + 3 vertical. Actual output, N, after the spin-up lag.
	UPROPERTY(Replicated)
	float HorizontalThrust[4] = { 0, 0, 0, 0 };

	UPROPERTY(Replicated)
	float VerticalThrust = 0.0f;	// per vertical thruster, all three together

	double Allocation[4][3];		// pseudo-inverse: desired (Fx, Fy, Mz) -> thruster forces

	UPROPERTY(Replicated)
	float TetherTurns = 0.0f;		// accumulated yaw since leaving the TMS, in full turns

	UPROPERTY(Replicated)
	bool bLightsOn = false;			// off until the pilot needs them (F)

	UPROPERTY(Replicated)
	int32 LightLevel = 6;			// dimmer step 1..8 while on

	UPROPERTY(Replicated)
	float PilotGain = 0.75f;		// stick authority: 25/50/75/100 % (ArduSub-style gain steps)

	UPROPERTY(ReplicatedUsing = OnRep_ArmMode)
	bool bArmMode = false;			// gamepad sticks drive the manipulator instead of the vehicle

	bool bThrottleBipolar = false;	// flight-stick throttle reported as -1..1 rather than 0..1
	double CoPilotUntil = 0.0;		// world time until which a co-pilot holds the arm (refreshed by its commands)

	/** When an auto function was last switched on: the stick's pilot override waits half a second after it. */
	double AutoEngagedAt = -10.0;
	void MarkAutoEngaged(bool bOn) { if (bOn && GetWorld()) { AutoEngagedAt = GetWorld()->GetTimeSeconds(); } }

	/** Video feeds the pilot can put on the main screen (V cycles): pilot camera, jaw camera, chase view. */
	enum class ERovView : uint8 { Pilot, Jaw, Chase };
	ERovView View = ERovView::Pilot;
	void SetView(ERovView NewView);
	float CameraPan = 0.0f;		// deg, + = to starboard
	float CameraTilt = -10.0f;	// deg, + = up
	// The pan-and-tilt's travel on this mount (Tools/find_rov_lamps.py geometry): past ~70 deg down the back of the 63 cm
	// housing meets the pan post above the axle; 45 deg up clears the frame; past ~120 deg either side it sees only the
	// vehicle itself. Real units are limited the same way, by end stops in the head.
	static constexpr float PanLimitDeg = 120.0f;
	static constexpr float TiltDownDeg = -70.0f;
	static constexpr float TiltUpDeg = 45.0f;
	static constexpr float PanTiltSpeedDegS = 30.0f;	// a subsea pan-and-tilt drive: ~20-60 deg/s
};
