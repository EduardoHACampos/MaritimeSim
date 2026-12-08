// MaritimeSim - hydraulic manipulator arm of a work-class ROV.

#pragma once

#include "CoreMinimal.h"
#include "Components/SceneComponent.h"
#include "ManipulatorArmComponent.generated.h"

class UStaticMesh;
class UStaticMeshComponent;
class UCameraComponent;

/** The arm's rate-controlled functions (the jaw is separate: it opens and closes rather than rotates). */
enum class EArmJoint : uint8
{
	Slew,			// shoulder azimuth: the whole arm swings left/right on its pedestal
	Shoulder,		// shoulder pitch
	Elbow,
	WristPitch,
	WristRotate,	// continuous rotation of the jaw about its own axis
	Count
};

/**
 * Manipulator arm modelled on the Schilling Titan 4, the standard heavy work-class arm (7 functions: 6 joints +
 * jaw, ~1.9 m reach, hydraulic). Real ROV arms are flown joint by joint in "rate control": the pilot holds a
 * switch and the joint moves at a set speed until released (or with a master arm, a small replica the pilot
 * moves by hand). That is what SetJointCommand does. Stow brings every joint back to the folded transport pose,
 * the pose the arm must be in before the ROV docks.
 *
 * The visible arm is built from separate meshes, one per moving segment, each with its origin on its joint
 * (made from the vehicle model by Tools/split_rov_arm.py). This component's own frame is the arm's frame in
 * that model, so joints are plain pitch / yaw rotations: pitch for shoulder, elbow and wrist, yaw for slew
 * and wrist rotate. Angles are 0 in the stowed pose.
 */
UCLASS(ClassGroup = (MaritimeSim), meta = (BlueprintSpawnableComponent))
class MARITIMESIM_API UManipulatorArmComponent : public USceneComponent
{
	GENERATED_BODY()

public:
	UManipulatorArmComponent();

	virtual void OnRegister() override;
	virtual void TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction) override;

	/** Rate command for one joint, -1..1 of its full speed. 0 stops it (hydraulic valves hold position). */
	void SetJointCommand(EArmJoint Joint, float Command);

	/** Jaw: + opens, - closes, 0 holds. */
	void SetJawCommand(float Command);

	/** Drives every joint back to the stowed pose and closes the jaw; any joint command cancels it. */
	void Stow();

	/**
	 * Multiplayer client: show the pose the server's arm has (sent with the vehicle's snapshots) instead of moving
	 * the joints here. From the first call on, this arm no longer integrates its own commands.
	 */
	void ApplyNetPose(const float InAngles[5], float InJawOpeningCm);

	/** Multiplies every joint's and the jaw's speed (arcade mode: 3). */
	float SpeedScale = 1.0f;

	bool IsStowing() const { return bStowing; }
	bool IsStowed() const;

	/** Joint angle in degrees (0 = stowed). */
	float GetJointAngle(EArmJoint Joint) const { return Angle[static_cast<int32>(Joint)]; }

	/** Gap between the jaw fingers beyond the stowed gap, cm. */
	float GetJawOpeningCm() const { return JawOpening; }

	/** Bounding box of the arm in its stowed pose, in this component's frame (cm). */
	FBox GetStowedBounds() const;

	/** World position between the finger tips: where a gripped handle sits. */
	FVector GetJawTipLocation() const;

	/** Axis the jaw turns about with WristRotate (world, pointing out of the jaws). A valve stem must line up with it. */
	FVector GetWristAxis() const;

	/**
	 * Where the finger tips and the wrist axis would be with these joint angles (deg, EArmJoint order), with the
	 * vehicle where it is now. The arm is posed, read and put back in the same frame: nothing visibly moves.
	 */
	void PredictJawTip(const float InAngles[5], FVector& OutTip, FVector& OutAxis);

	/** Folds the arm instantly (scenario setup): every joint to 0, jaw closed. */
	void ResetToStowed();

	/** Small camera on the wrist looking down the jaws (inactive until the pilot selects it). */
	UCameraComponent* GetJawCamera() const { return JawCamera; }

	/** Segment meshes; their origins sit on the joints (see Tools/split_rov_arm.py). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Manipulator")
	TObjectPtr<UStaticMesh> BaseMesh;
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Manipulator")
	TObjectPtr<UStaticMesh> TurretMesh;
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Manipulator")
	TObjectPtr<UStaticMesh> UpperArmMesh;
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Manipulator")
	TObjectPtr<UStaticMesh> ForearmMesh;
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Manipulator")
	TObjectPtr<UStaticMesh> WristMesh;
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Manipulator")
	TObjectPtr<UStaticMesh> GripperMesh;
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Manipulator")
	TObjectPtr<UStaticMesh> JawAMesh;
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Manipulator")
	TObjectPtr<UStaticMesh> JawBMesh;

	/** Full speed of each joint, deg/s, in EArmJoint order (editor only: Blueprints cannot use fixed-size arrays). */
	UPROPERTY(EditAnywhere, Category = "Manipulator")
	float JointSpeedDegS[5] = { 20.0f, 15.0f, 20.0f, 30.0f, 60.0f };

	/** Jaw speed, cm/s, and how far it opens (Titan 4 parallel jaw: ~10 cm). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Manipulator", meta = (Units = "cm"))
	float JawMaxOpeningCm = 10.0f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Manipulator")
	float JawSpeedCmS = 4.0f;

private:
	void UpdatePose();
	UStaticMeshComponent* AddSegment(const TCHAR* Name, USceneComponent* Parent, UStaticMesh* Mesh, const FVector& Location);

	// Joint frames (the meshes hang under them). Created at registration, not saved with the level.
	UPROPERTY(Transient)
	TArray<TObjectPtr<USceneComponent>> Parts;

	TObjectPtr<UStaticMeshComponent> Turret;
	TObjectPtr<UStaticMeshComponent> UpperArm;
	TObjectPtr<UStaticMeshComponent> Forearm;
	TObjectPtr<UStaticMeshComponent> Wrist;
	TObjectPtr<UStaticMeshComponent> Gripper;
	TObjectPtr<UStaticMeshComponent> JawA;
	TObjectPtr<UStaticMeshComponent> JawB;
	TObjectPtr<UCameraComponent> JawCamera;

	float Angle[5] = { 0, 0, 0, 0, 0 };
	float Command[5] = { 0, 0, 0, 0, 0 };
	float Rate[5] = { 0, 0, 0, 0, 0 };	// smoothed, deg/s
	float JawOpening = 0.0f;
	float JawCommand = 0.0f;
	bool bStowing = false;
	bool bNetDriven = false;	// a client's copy: the pose comes from the server
};
