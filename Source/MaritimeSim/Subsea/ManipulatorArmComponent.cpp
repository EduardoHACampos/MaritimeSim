// MaritimeSim - hydraulic manipulator arm of a work-class ROV.

#include "Subsea/ManipulatorArmComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Camera/CameraComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "UObject/ConstructorHelpers.h"

namespace
{
	constexpr int32 NumJoints = static_cast<int32>(EArmJoint::Count);
	static_assert(NumJoints == 5, "the per-joint arrays in the header are sized for 5 joints");

	// Joint positions in the arm frame (cm), measured on the model by Tools/split_rov_arm.py (FBX arm frame
	// converted to Unreal axes: X = x, Y = z, Z = y). Forward, away from the pedestal, is -X.
	const FVector TurretPivot(-0.01, 0.0, 0.0);
	const FVector ShoulderPivot(-13.49, 0.0, 22.01);
	const FVector ElbowPivot(-36.74, 0.0, 103.40);
	const FVector WristPivot(-61.68, 0.0, 59.54);
	const FVector RotatePivot(-60.97, 0.01, 44.60);
	const FVector JawACentre(-63.35, -2.39, 21.59);
	const FVector JawBCentre(-63.33, 2.40, 21.58);

	// Travel limits (deg) from the stowed pose. Slew and shoulder like the Titan 4's 120-degree ranges; the elbow
	// unfolds from the stowed fold to almost straight; wrist rotate is continuous (no limit).
	const float MinAngle[NumJoints] = { -90.0f, -20.0f, -10.0f, -100.0f, -1.0e9f };
	const float MaxAngle[NumJoints] = { 90.0f, 110.0f, 170.0f, 100.0f, 1.0e9f };

	constexpr float ValveTimeConstant = 0.15f;	// s: proportional valves don't jump to full flow
}

UManipulatorArmComponent::UManipulatorArmComponent()
{
	PrimaryComponentTick.bCanEverTick = true;

	// Segments made by Tools/split_rov_arm.py and imported by Scripts/Editor/import_models.py.
	auto Find = [](const TCHAR* Path) -> UStaticMesh*
	{
		ConstructorHelpers::FObjectFinderOptional<UStaticMesh> Finder(Path);
		return Finder.Get();
	};
	BaseMesh = Find(TEXT("/Game/Models/DocRicketts/Arm/SM_Arm_Base.SM_Arm_Base"));
	TurretMesh = Find(TEXT("/Game/Models/DocRicketts/Arm/SM_Arm_Turret.SM_Arm_Turret"));
	UpperArmMesh = Find(TEXT("/Game/Models/DocRicketts/Arm/SM_Arm_Upper.SM_Arm_Upper"));
	ForearmMesh = Find(TEXT("/Game/Models/DocRicketts/Arm/SM_Arm_Forearm.SM_Arm_Forearm"));
	WristMesh = Find(TEXT("/Game/Models/DocRicketts/Arm/SM_Arm_Wrist.SM_Arm_Wrist"));
	GripperMesh = Find(TEXT("/Game/Models/DocRicketts/Arm/SM_Arm_Gripper.SM_Arm_Gripper"));
	JawAMesh = Find(TEXT("/Game/Models/DocRicketts/Arm/SM_Arm_JawA.SM_Arm_JawA"));
	JawBMesh = Find(TEXT("/Game/Models/DocRicketts/Arm/SM_Arm_JawB.SM_Arm_JawB"));
}

UStaticMeshComponent* UManipulatorArmComponent::AddSegment(const TCHAR* Name, USceneComponent* Parent, UStaticMesh* Mesh, const FVector& Location)
{
	// Created at runtime (like the editor's icon sprites): transient, owned by the actor, attached under the
	// previous joint so each rotation carries everything further out along the arm.
	UStaticMeshComponent* Segment = NewObject<UStaticMeshComponent>(GetOwner(), MakeUniqueObjectName(GetOwner(), UStaticMeshComponent::StaticClass(), Name), RF_Transient);
	Segment->SetupAttachment(Parent);
	Segment->SetMobility(EComponentMobility::Movable);
	Segment->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Segment->SetStaticMesh(Mesh);
	Segment->SetRelativeLocation(Location);
	Segment->RegisterComponentWithWorld(GetWorld());
	Parts.Add(Segment);
	return Segment;
}

void UManipulatorArmComponent::OnRegister()
{
	Super::OnRegister();
	if (Parts.Num() > 0 || !GetWorld() || !GetOwner() || !BaseMesh)
	{
		return;
	}
	AddSegment(TEXT("ArmBase"), this, BaseMesh, FVector::ZeroVector);
	Turret = AddSegment(TEXT("ArmTurret"), this, TurretMesh, TurretPivot);
	UpperArm = AddSegment(TEXT("ArmUpper"), Turret, UpperArmMesh, ShoulderPivot - TurretPivot);
	Forearm = AddSegment(TEXT("ArmForearm"), UpperArm, ForearmMesh, ElbowPivot - ShoulderPivot);
	Wrist = AddSegment(TEXT("ArmWrist"), Forearm, WristMesh, WristPivot - ElbowPivot);
	Gripper = AddSegment(TEXT("ArmGripper"), Wrist, GripperMesh, RotatePivot - WristPivot);
	JawA = AddSegment(TEXT("ArmJawA"), Gripper, JawAMesh, JawACentre - RotatePivot);
	JawB = AddSegment(TEXT("ArmJawB"), Gripper, JawBMesh, JawBCentre - RotatePivot);

	// Jaw camera, as fitted to real work-class arms: a small camera on the wrist looking down the jaws, so the
	// pilot sees exactly what is being gripped (the main camera is metres away and at an angle). It turns with
	// the wrist. Mounted just outside the jaw body, aimed at the finger tips, image "up" toward the arm.
	JawCamera = NewObject<UCameraComponent>(GetOwner(), MakeUniqueObjectName(GetOwner(), UCameraComponent::StaticClass(), TEXT("ArmJawCamera")), RF_Transient);
	JawCamera->SetupAttachment(Gripper);
	const FVector CameraAt(9.0, 0.0, -10.0);
	const FVector FingerTips = (JawACentre + JawBCentre) * 0.5 - RotatePivot - FVector(0.0, 0.0, 7.0);	// = FingerTipsInGripper()
	JawCamera->SetRelativeLocationAndRotation(CameraAt, FRotationMatrix::MakeFromXZ(FingerTips - CameraAt, FVector::XAxisVector).Rotator());
	JawCamera->SetFieldOfView(90.0f);	// wide: small cameras close to the work
	JawCamera->PostProcessSettings.bOverride_VignetteIntensity = true;
	JawCamera->PostProcessSettings.VignetteIntensity = 0.0f;
	JawCamera->PostProcessSettings.bOverride_FilmGrainIntensity = true;
	JawCamera->PostProcessSettings.FilmGrainIntensity = 0.2f;	// smaller sensor: a little noisier
	JawCamera->SetAutoActivate(false);
	JawCamera->RegisterComponentWithWorld(GetWorld());
	Parts.Add(JawCamera);
	UpdatePose();
}

void UManipulatorArmComponent::SetJointCommand(EArmJoint Joint, float InCommand)
{
	const int32 J = static_cast<int32>(Joint);
	if (J < 0 || J >= NumJoints)
	{
		return;
	}
	Command[J] = FMath::Clamp(InCommand, -1.0f, 1.0f);
	if (FMath::Abs(InCommand) > 0.1f)
	{
		bStowing = false;	// the pilot took over
	}
}

void UManipulatorArmComponent::SetJawCommand(float InCommand)
{
	JawCommand = FMath::Clamp(InCommand, -1.0f, 1.0f);
	if (FMath::Abs(InCommand) > 0.1f)
	{
		bStowing = false;
	}
}

void UManipulatorArmComponent::Stow()
{
	bStowing = true;
}

bool UManipulatorArmComponent::IsStowed() const
{
	for (int32 J = 0; J < NumJoints; ++J)
	{
		const float FromStow = (J == static_cast<int32>(EArmJoint::WristRotate)) ? FMath::UnwindDegrees(Angle[J]) : Angle[J];
		if (FMath::Abs(FromStow) > 0.5f)
		{
			return false;
		}
	}
	return JawOpening < 0.1f;
}

void UManipulatorArmComponent::ApplyNetPose(const float InAngles[5], float InJawOpeningCm)
{
	bNetDriven = true;
	for (int32 J = 0; J < NumJoints; ++J)
	{
		Angle[J] = InAngles[J];
	}
	JawOpening = InJawOpeningCm;
	UpdatePose();
}

void UManipulatorArmComponent::TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction)
{
	Super::TickComponent(DeltaTime, TickType, ThisTickFunction);
	if (bNetDriven)
	{
		return;	// the owner pushes the server's pose every frame
	}

	float Target[NumJoints];
	float TargetJaw = JawCommand;
	for (int32 J = 0; J < NumJoints; ++J)
	{
		Target[J] = Command[J];
		if (bStowing)
		{
			// Back to 0 (wrist rotate: to the nearest full turn), slowing down over the last few degrees.
			const float Error = (J == static_cast<int32>(EArmJoint::WristRotate)) ? -FMath::UnwindDegrees(Angle[J]) : -Angle[J];
			Target[J] = FMath::Clamp(Error / (JointSpeedDegS[J] * 0.3f), -1.0f, 1.0f);
		}
	}
	if (bStowing)
	{
		TargetJaw = -1.0f;
	}

	const float Blend = FMath::Min(1.0f, DeltaTime / ValveTimeConstant);
	for (int32 J = 0; J < NumJoints; ++J)
	{
		Rate[J] += (Target[J] * JointSpeedDegS[J] * SpeedScale - Rate[J]) * Blend;
		Angle[J] = FMath::Clamp(Angle[J] + Rate[J] * DeltaTime, MinAngle[J], MaxAngle[J]);
	}
	JawOpening = FMath::Clamp(JawOpening + TargetJaw * JawSpeedCmS * SpeedScale * DeltaTime, 0.0f, JawMaxOpeningCm);
	if (bStowing && IsStowed())
	{
		// Folded: the arm comes to rest on its stow stops. Without this the valves' lag carried each joint ~0.5 deg past
		// the fold after the stow ended, just outside the "stowed" tolerance, and the docking/recovery interlocks then
		// refused an arm the HUD had just shown as stowed (found by the playtest robot).
		for (int32 J = 0; J < NumJoints; ++J)
		{
			Angle[J] = (J == static_cast<int32>(EArmJoint::WristRotate)) ? Angle[J] - FMath::UnwindDegrees(Angle[J]) : 0.0f;
			Rate[J] = 0.0f;
		}
		bStowing = false;
	}
	UpdatePose();
}

void UManipulatorArmComponent::UpdatePose()
{
	if (!Turret)
	{
		return;
	}
	// Pitch turns +X toward +Z. The arm reaches out along -X, so for the shoulder + means "lean forward and
	// down" (deploy), while elbow and wrist use - so that + means "unfold / tip forward".
	Turret->SetRelativeRotation(FRotator(0.0f, Angle[static_cast<int32>(EArmJoint::Slew)], 0.0f));
	UpperArm->SetRelativeRotation(FRotator(Angle[static_cast<int32>(EArmJoint::Shoulder)], 0.0f, 0.0f));
	Forearm->SetRelativeRotation(FRotator(-Angle[static_cast<int32>(EArmJoint::Elbow)], 0.0f, 0.0f));
	Wrist->SetRelativeRotation(FRotator(-Angle[static_cast<int32>(EArmJoint::WristPitch)], 0.0f, 0.0f));
	Gripper->SetRelativeRotation(FRotator(0.0f, Angle[static_cast<int32>(EArmJoint::WristRotate)], 0.0f));
	// Parallel jaw: both fingers slide apart along the gripper's Y axis.
	JawA->SetRelativeLocation(JawACentre - RotatePivot - FVector(0.0, JawOpening * 0.5, 0.0));
	JawB->SetRelativeLocation(JawBCentre - RotatePivot + FVector(0.0, JawOpening * 0.5, 0.0));
}

namespace
{
	// Between the finger tips, in the gripper's frame: the jaw centres, 7 cm further out along the jaws (-Z).
	FVector FingerTipsInGripper() { return (JawACentre + JawBCentre) * 0.5 - RotatePivot - FVector(0.0, 0.0, 7.0); }
}

FVector UManipulatorArmComponent::GetJawTipLocation() const
{
	return Gripper ? Gripper->GetComponentTransform().TransformPosition(FingerTipsInGripper()) : GetComponentLocation();
}

FVector UManipulatorArmComponent::GetWristAxis() const
{
	// Wrist rotate is a yaw of the gripper (its Z axis); the jaws point along -Z.
	return Gripper ? -Gripper->GetUpVector() : -GetUpVector();
}

void UManipulatorArmComponent::PredictJawTip(const float InAngles[5], FVector& OutTip, FVector& OutAxis)
{
	float Saved[NumJoints];
	for (int32 J = 0; J < NumJoints; ++J)
	{
		Saved[J] = Angle[J];
		Angle[J] = InAngles[J];
	}
	UpdatePose();
	OutTip = GetJawTipLocation();
	OutAxis = GetWristAxis();
	for (int32 J = 0; J < NumJoints; ++J)
	{
		Angle[J] = Saved[J];
	}
	UpdatePose();
}

void UManipulatorArmComponent::ResetToStowed()
{
	for (int32 J = 0; J < NumJoints; ++J)
	{
		Angle[J] = Command[J] = Rate[J] = 0.0f;
	}
	JawOpening = JawCommand = 0.0f;
	bStowing = false;
	UpdatePose();
}

FBox UManipulatorArmComponent::GetStowedBounds() const
{
	FBox Box(ForceInit);
	auto Add = [&Box](const UStaticMesh* Mesh, const FVector& At)
	{
		if (Mesh)
		{
			Box += Mesh->GetBoundingBox().ShiftBy(At);
		}
	};
	Add(BaseMesh, FVector::ZeroVector);
	Add(TurretMesh, TurretPivot);
	Add(UpperArmMesh, ShoulderPivot);
	Add(ForearmMesh, ElbowPivot);
	Add(WristMesh, WristPivot);
	Add(GripperMesh, RotatePivot);
	Add(JawAMesh, JawACentre);
	Add(JawBMesh, JawBCentre);
	return Box;
}
