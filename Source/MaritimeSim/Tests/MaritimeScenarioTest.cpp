// MaritimeSim - automatic check that every demo scenario can be completed.

#include "Tests/MaritimeScenarioTest.h"
#include "Scenario/ValveManifold.h"
#include "Scenario/ScenarioMarker.h"
#include "Subsea/RovPawn.h"
#include "Subsea/LarsSystem.h"
#include "Subsea/ManipulatorArmComponent.h"
#include "Vessels/VesselPawn.h"
#include "Vessels/DynamicPositioningComponent.h"
#include "GameFramework/PlayerController.h"
#include "Components/PrimitiveComponent.h"
#include "Engine/World.h"
#include "HAL/FileManager.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"
#include "UnrealClient.h"

namespace
{
	float TimeLimit(EMaritimeScenario S)
	{
		switch (S)
		{
		case EMaritimeScenario::LaunchRecovery:	return 540.0f;
		case EMaritimeScenario::StrongCurrent:	return 330.0f;
		case EMaritimeScenario::JointOps:		return 330.0f;
		case EMaritimeScenario::DPHold:			return 240.0f;
		default:								return 270.0f;
		}
	}

	FString Short(EMaritimeScenario S)
	{
		switch (S)
		{
		case EMaritimeScenario::LaunchRecovery:	return TEXT("launch");
		case EMaritimeScenario::DeepDive:		return TEXT("deep");
		case EMaritimeScenario::ManifoldValve:	return TEXT("valve");
		case EMaritimeScenario::StrongCurrent:	return TEXT("current");
		case EMaritimeScenario::DPHold:			return TEXT("dp");
		case EMaritimeScenario::JointOps:		return TEXT("joint");
		default:								return TEXT("free");
		}
	}
}

bool UMaritimeScenarioTestSubsystem::ShouldCreateSubsystem(UObject* Outer) const
{
	const UWorld* World = Cast<UWorld>(Outer);
	FString Value;
	return World && World->WorldType == EWorldType::Game
		&& (FParse::Param(FCommandLine::Get(), TEXT("MaritimeScenarioTest")) || FParse::Value(FCommandLine::Get(), TEXT("MaritimeScenarioTest="), Value));
}

TStatId UMaritimeScenarioTestSubsystem::GetStatId() const
{
	RETURN_QUICK_DECLARE_CYCLE_STAT(UMaritimeScenarioTestSubsystem, STATGROUP_Tickables);
}

void UMaritimeScenarioTestSubsystem::Shot(const TCHAR* Suffix) const
{
	const FString Dir = FPaths::ProjectSavedDir() / TEXT("ScenarioTest");
	IFileManager::Get().MakeDirectory(*Dir, true);
	FScreenshotRequest::RequestScreenshot(Dir / FString::Printf(TEXT("%d_%s_%s.png"), Index + 1, *Short(Queue[Index]), Suffix), true, false);
}

void UMaritimeScenarioTestSubsystem::StartNext()
{
	++Index;
	if (Index >= Queue.Num())
	{
		for (const FString& Line : Summary)
		{
			UE_LOG(LogTemp, Display, TEXT("[ScenarioTest] %s"), *Line);
		}
		UE_LOG(LogTemp, Display, TEXT("[ScenarioTest] done"));
		if (APlayerController* PC = GetWorld()->GetFirstPlayerController())
		{
			PC->ConsoleCommand(TEXT("quit"));
		}
		return;
	}
	AScenarioDirector* Director = AScenarioDirector::FindOrSpawn(GetWorld());
	Director->StartScenario(Queue[Index], GetWorld()->GetFirstPlayerController());
	ScenarioStart = StageStart = Clock;
	Stage = 0;
	LastObjective = 0;
	DoneAt = -1.0;
	bStartShot = false;
	UE_LOG(LogTemp, Display, TEXT("[ScenarioTest] ===== %s ====="), *AScenarioDirector::GetTitle(Queue[Index]));
}

void UMaritimeScenarioTestSubsystem::Tick(float DeltaTime)
{
	Super::Tick(DeltaTime);
	Clock += DeltaTime;
	if (Clock < 4.0)
	{
		return;	// let the level settle and the player take a vehicle
	}
	if (Index < 0)
	{
		FString Only;
		EMaritimeScenario One;
		if (FParse::Value(FCommandLine::Get(), TEXT("MaritimeScenarioTest="), Only) && AScenarioDirector::ParseName(Only, One))
		{
			Queue.Add(One);
		}
		else
		{
			Queue = { EMaritimeScenario::LaunchRecovery, EMaritimeScenario::DeepDive, EMaritimeScenario::ManifoldValve,
				EMaritimeScenario::StrongCurrent, EMaritimeScenario::DPHold, EMaritimeScenario::JointOps };
		}
		StartNext();
		return;
	}
	if (Index >= Queue.Num())
	{
		return;
	}
	AScenarioDirector* Director = AScenarioDirector::Find(GetWorld());
	if (!Director)
	{
		return;
	}
	const double T = Clock - ScenarioStart;
	if (!bStartShot && T > 8.0)
	{
		Shot(TEXT("start"));
		bStartShot = true;
	}
	while (LastObjective < Director->GetCurrentObjective())
	{
		UE_LOG(LogTemp, Display, TEXT("[ScenarioTest] t=%5.1f  objective %d done: %s"), T, LastObjective + 1, *Director->GetObjectives()[LastObjective].Text);
		++LastObjective;
	}

	if (DoneAt < 0.0)
	{
		if (Director->IsComplete())
		{
			DoneAt = Clock;
			bDoneShot = false;

			Summary.Add(FString::Printf(TEXT("PASS  %-28s %5.0f s"), *AScenarioDirector::GetTitle(Queue[Index]), Director->GetElapsedSeconds()));
		}
		else if (T > TimeLimit(Queue[Index]))
		{
			const int32 C = Director->GetCurrentObjective();
			Summary.Add(FString::Printf(TEXT("FAIL  %-28s stuck at objective %d (%s)  [%s]"), *AScenarioDirector::GetTitle(Queue[Index]), C + 1,
				Director->GetObjectives().IsValidIndex(C) ? *Director->GetObjectives()[C].Text : TEXT("?"), *Director->GetProgress()));
			Shot(TEXT("fail"));
			DoneAt = Clock;
			bDoneShot = true;
		}
		else
		{
			Bot(DeltaTime);
		}
	}
	else
	{
		// The pilot keeps going for a few seconds (settles where it was heading), then the picture, then the next one.
		Bot(DeltaTime);
		if (!bDoneShot && Clock - DoneAt > 5.0)
		{
			Shot(TEXT("done"));
			bDoneShot = true;
			const ARovPawn* Rov = Director->GetWorkRov();
			if (const AScenarioMarker* Marker = Director->GetMarker(); Marker && Rov)
			{
				const FVector Rel = Rov->GetActorTransform().InverseTransformPosition(Marker->GetActorLocation() + FVector(0, 0, 180));
				UE_LOG(LogTemp, Display, TEXT("[ScenarioTest] marker top in the ROV's frame: %.1f m ahead, %.1f m right, %.1f m up"), Rel.X / 100.0, Rel.Y / 100.0, Rel.Z / 100.0);
			}
		}
		if (Clock - DoneAt > 7.0)
		{
			StartNext();
		}
	}
}

// --- Scripted pilot ----------------------------------------------------------------------------------------------

bool UMaritimeScenarioTestSubsystem::Fly(ARovPawn* Rov, const FVector& Target, float FinalYaw, float ToleranceCm)
{
	// A simple PD pilot on the same sticks a player uses: face the target while far, then the final heading.
	const FVector Delta = Target - Rov->GetActorLocation();
	const float Yaw = Rov->GetActorRotation().Yaw;
	const float Face = Delta.Size2D() > 400.0 ? Delta.Rotation().Yaw : FinalYaw;
	const float YawError = FMath::FindDeltaAngleDegrees(Yaw, Face);
	const FVector Local = FRotator(0.0, Yaw, 0.0).UnrotateVector(Delta);
	const FVector V = FRotator(0.0, Yaw, 0.0).UnrotateVector(Rov->GetVelocity());
	float Surge = FMath::Clamp(Local.X / 200.0 - V.X / 40.0, -1.0, 1.0);
	const float Sway = FMath::Clamp(Local.Y / 200.0 - V.Y / 40.0, -1.0, 1.0);
	const float Heave = FMath::Clamp(Local.Z / 120.0 - V.Z / 40.0, -1.0, 1.0);
	if (FMath::Abs(YawError) > 30.0f && Delta.Size2D() > 400.0)
	{
		Surge *= 0.2f;
	}
	const UPrimitiveComponent* Body = Cast<UPrimitiveComponent>(Rov->GetRootComponent());
	const float YawRate = Body && Body->IsSimulatingPhysics() ? Body->GetPhysicsAngularVelocityInDegrees().Z : 0.0f;	// deg/s
	Rov->SetLocalPilotAxes(Surge, Sway, Heave, FMath::Clamp(YawError / 20.0f - YawRate / 15.0f, -1.0f, 1.0f));
	return Delta.Size() < ToleranceCm && Rov->GetVelocity().Size() < 3.0f && FMath::Abs(YawError) < 0.7f;
}

void UMaritimeScenarioTestSubsystem::Hold(ARovPawn* Rov)
{
	// Sticks released, then heading, depth and station keeping on: the ROV holds itself there.
	Rov->SetLocalPilotAxes(0.0f, 0.0f, 0.0f, 0.0f);
	Rov->RequestAction(ERovAction::ToggleHeading);
	Rov->RequestAction(ERovAction::ToggleDepth);
	Rov->RequestAction(ERovAction::ToggleStation);
}

bool UMaritimeScenarioTestSubsystem::ValveBot(ARovPawn* Rov, int32 First)
{
	// Returns true once the arm is stowed again after opening the valve.
	AScenarioDirector* Director = AScenarioDirector::Find(GetWorld());
	AValveManifold* Valve = Director->GetManifold();
	UManipulatorArmComponent* Arm = Rov->GetManipulator();
	if (!Valve || !Arm)
	{
		return false;
	}
	const double S = Clock - StageStart;
	const FTransform& Work = Director->GetWorkPosition();
	switch (Stage - First)
	{
	case 0:	// fly to the work spot
		if (Fly(Rov, Work.GetLocation(), Work.Rotator().Yaw, 6.0f) || S > 150.0)
		{
			Hold(Rov);
			UE_LOG(LogTemp, Display, TEXT("[ScenarioTest] at the work spot (%.0f cm off), holding station"), FVector::Dist(Rov->GetActorLocation(), Work.GetLocation()));
			NextStage();
		}
		break;
	case 1:	// let the autopilots settle, then open the jaw
		if (S > 4.0)
		{
			NextStage();
		}
		break;
	case 2:
		Rov->SetLocalJawCommand(1.0f);
		if (S > 3.0)
		{
			Rov->SetLocalJawCommand(0.0f);
			NextStage();
		}
		break;
	case 3:	// reach out to the working pose, joint by joint (rate control, like a pilot on the switches)
	{
		bool bThere = true;
		for (int32 J = 0; J < 4; ++J)
		{
			const float Error = AScenarioDirector::WorkArmPose[J] - Arm->GetJointAngle(static_cast<EArmJoint>(J));
			bThere &= FMath::Abs(Error) < 0.3f;
			Rov->SetLocalArmCommand(J, FMath::Abs(Error) < 0.3f ? 0.0f : FMath::Clamp(Error / 6.0f, -1.0f, 1.0f));
		}
		if (bThere || S > 30.0)
		{
			for (int32 J = 0; J < 4; ++J) { Rov->SetLocalArmCommand(J, 0.0f); }
			UE_LOG(LogTemp, Display, TEXT("[ScenarioTest] arm in the working pose: finger tips %.1f cm from the T-handle (grab radius %.0f)"),
				FVector::Dist(Arm->GetJawTipLocation(), Valve->GetHandleLocation()), Valve->GrabRadiusCm);
			NextStage();
		}
		break;
	}
	case 4:	// fine reach: resolved-rate inverse kinematics, the way an arm in "position control" follows its master
	{
		// Jacobian by finite differences (where the finger tips go for 1 deg on each joint), then damped least
		// squares: dq = J^T (J J^T + lambda^2 I)^-1 * error. Joint rates follow dq.
		float A[5];
		for (int32 J = 0; J < 5; ++J) { A[J] = Arm->GetJointAngle(static_cast<EArmJoint>(J)); }
		FVector Tip0, Axis;
		Arm->PredictJawTip(A, Tip0, Axis);
		const FVector Error = Valve->GetHandleLocation() - Tip0;
		if (Error.Size() < 4.0 || S > 25.0)
		{
			for (int32 J = 0; J < 4; ++J) { Rov->SetLocalArmCommand(J, 0.0f); }
			UE_LOG(LogTemp, Display, TEXT("[ScenarioTest] fine reach done: finger tips %.1f cm from the T-handle"), Error.Size());
			NextStage();
			break;
		}
		FVector Col[4];
		for (int32 J = 0; J < 4; ++J)
		{
			float B[5] = { A[0], A[1], A[2], A[3], A[4] };
			B[J] += 1.0f;
			FVector Tip, Unused;
			Arm->PredictJawTip(B, Tip, Unused);
			Col[J] = Tip - Tip0;	// cm per degree
		}
		// M = J J^T + lambda^2 I (3x3, symmetric), solved by Cramer's rule.
		double M[3][3] = {};
		for (int32 J = 0; J < 4; ++J)
		{
			for (int32 r = 0; r < 3; ++r)
			{
				for (int32 c = 0; c < 3; ++c)
				{
					M[r][c] += Col[J][r] * Col[J][c];
				}
			}
		}
		for (int32 r = 0; r < 3; ++r) { M[r][r] += 2.0; }
		auto Det = [](const double X[3][3])
		{
			return X[0][0] * (X[1][1] * X[2][2] - X[1][2] * X[2][1]) - X[0][1] * (X[1][0] * X[2][2] - X[1][2] * X[2][0]) + X[0][2] * (X[1][0] * X[2][1] - X[1][1] * X[2][0]);
		};
		const double D = Det(M);
		FVector Y = FVector::ZeroVector;
		for (int32 k = 0; k < 3 && FMath::Abs(D) > 1e-9; ++k)
		{
			double Mk[3][3];
			FMemory::Memcpy(Mk, M, sizeof(M));
			for (int32 r = 0; r < 3; ++r) { Mk[r][k] = Error[r]; }
			Y[k] = Det(Mk) / D;
		}
		for (int32 J = 0; J < 4; ++J)
		{
			const double Dq = FVector::DotProduct(Col[J], Y);	// deg
			Rov->SetLocalArmCommand(J, FMath::Clamp(float(Dq) / 8.0f, -0.4f, 0.4f));
		}
		break;
	}
	case 5:	// close the jaw around the handle
		Rov->SetLocalJawCommand(-1.0f);
		if (Arm->GetJawOpeningCm() <= 0.05f || S > 5.0)
		{
			Rov->SetLocalJawCommand(0.0f);
			UE_LOG(LogTemp, Display, TEXT("[ScenarioTest] jaw closed: handle %s"), Valve->IsGrabbed() ? TEXT("IN THE JAW") : TEXT("missed"));
			NextStage();
		}
		break;
	case 6:	// turn the wrist until the valve is open
		Rov->SetLocalArmCommand(4, 0.5f);
		if (Valve->IsOpen() || S > 20.0)
		{
			Rov->SetLocalArmCommand(4, 0.0f);
			UE_LOG(LogTemp, Display, TEXT("[ScenarioTest] valve at %.0f deg"), Valve->GetValveAngle());
			NextStage();
		}
		break;
	case 7:	// let go and stow
		Rov->SetLocalJawCommand(1.0f);
		if (S > 2.0)
		{
			Rov->SetLocalJawCommand(0.0f);
			Rov->RequestAction(ERovAction::ArmStow);
			NextStage();
		}
		break;
	default:
		return Arm->IsStowed();
	}
	return false;
}

void UMaritimeScenarioTestSubsystem::Bot(float DeltaTime)
{
	AScenarioDirector* Director = AScenarioDirector::Find(GetWorld());
	APlayerController* PC = GetWorld()->GetFirstPlayerController();
	ARovPawn* Rov = Director->GetWorkRov();
	AVesselPawn* Ship = Director->GetShip();
	ALarsSystem* Lars = Ship ? Ship->GetLars() : nullptr;
	if (!Rov || !Ship || !Lars || !PC)
	{
		return;
	}
	const double S = Clock - StageStart;
	FString Message;

	switch (Queue[Index])
	{
	case EMaritimeScenario::LaunchRecovery:
		switch (Stage)
		{
		case 0: if (S > 2.0) { Lars->RequestLaunch(Message); UE_LOG(LogTemp, Display, TEXT("[ScenarioTest] %s"), *Message); NextStage(); } break;
		case 1: if (Lars->GetState() == ELarsState::AtDepth) { Rov->RequestAction(ERovAction::LaunchOrDock); NextStage(); } break;
		case 2: if (!Rov->IsDocked()) { PC->Possess(Rov); NextStage(); } break;
		case 3:
			Rov->SetLocalPilotAxes(0.0f, 0.0f, -1.0f, 0.0f);
			if (Rov->GetDepthM() >= 21.0f) { Rov->SetLocalPilotAxes(0.0f, 0.0f, 0.0f, 0.0f); NextStage(); }
			break;
		case 4:
		{
			// Back up into the recovery ring under the A-frame: the LARS only lifts an ROV that waits there.
			FVector Centre;
			double Radius = 0.0, HalfHeight = 0.0;
			if (Lars->GetRecoveryZone(Centre, Radius, HalfHeight))
			{
				Fly(Rov, Centre, Ship->GetActorRotation().Yaw, 150.0f);
				if (Lars->IsRovInRecoveryZone() && (Rov->GetVelocity() - Ship->GetVelocity()).Size() < 25.0)
				{
					Rov->SetLocalPilotAxes(0.0f, 0.0f, 0.0f, 0.0f);
					NextStage();
				}
			}
			break;
		}
		case 5: if (S > 2.0) { Lars->RequestRecovery(Message); UE_LOG(LogTemp, Display, TEXT("[ScenarioTest] %s"), *Message); NextStage(); } break;
		default:
		{
			// The slack comes in: the pilot keeps the ROV in the ring until the winch has its weight (the LARS waits for it
			// there), then hands off.
			FVector Centre;
			double Radius = 0.0, HalfHeight = 0.0;
			if (Lars->GetState() == ELarsState::Recovering && !Lars->IsRecoveryLifting() && !Rov->IsDocked() && !Rov->IsDocking()
				&& Lars->GetRecoveryZone(Centre, Radius, HalfHeight))
			{
				Fly(Rov, Centre, Ship->GetActorRotation().Yaw, 100.0f);
			}
			else
			{
				Rov->SetLocalPilotAxes(0.0f, 0.0f, 0.0f, 0.0f);
			}
			if (FMath::Fmod(S, 15.0) < DeltaTime)
			{
				UE_LOG(LogTemp, Display, TEXT("[ScenarioTest] LARS %s, ROV depth %.1f m, docked %d"), *Lars->GetStateText(), Rov->GetDepthM(), Rov->IsDocked());
			}
			break;
		}
		}
		break;

	case EMaritimeScenario::DeepDive:
		if (Stage == 0)
		{
			Rov->RequestAction(ERovAction::ToggleLights);
			NextStage();
		}
		else if (const AScenarioMarker* Marker = Director->GetMarker())
		{
			// 3.5 m short of the marker at the height of its top: in front of the camera and inside the lamps.
			const FVector Goal = Marker->GetActorLocation() + FVector(0, 0, 220) + (Rov->GetActorLocation() - Marker->GetActorLocation()).GetSafeNormal2D() * 350.0;
			Fly(Rov, Goal, (Marker->GetActorLocation() - Rov->GetActorLocation()).Rotation().Yaw, 50.0f);
		}
		break;

	case EMaritimeScenario::ManifoldValve:
		ValveBot(Rov, 0);
		break;

	case EMaritimeScenario::StrongCurrent:
		if (const AScenarioMarker* Marker = Director->GetMarker())
		{
			// Just above the marker's top (1.5 m clear of the ball) and half a metre down-current: close, but not pushed
			// onto it by the flow.
			const FVector Up = (Marker->GetActorLocation() - Rov->GetActorLocation()).GetSafeNormal2D();
			const FVector Goal = Marker->GetActorLocation() + FVector(0, 0, 350) - Up * 50.0;
			if (Stage == 0 && (Fly(Rov, Goal, Up.Rotation().Yaw, 60.0f) || (FVector::Dist(Rov->GetActorLocation(), Goal) < 80.0 && S > 1.0)))
			{
				Hold(Rov);
				UE_LOG(LogTemp, Display, TEXT("[ScenarioTest] at the marker, station keeping on (umbilical drag %.0f N)"), Rov->GetTetherDragN());
				NextStage();
			}
			else if (Stage == 1 && FMath::Fmod(S, 10.0) < DeltaTime && S > 1.0)
			{
				UE_LOG(LogTemp, Display, TEXT("[ScenarioTest] holding: %.1f m from the marker, umbilical drag %.0f N"),
					FVector::Dist(Rov->GetActorLocation(), Goal) / 100.0, Rov->GetTetherDragN());
			}
		}
		break;

	case EMaritimeScenario::DPHold:
		if (Stage == 0 && S > 3.0)
		{
			if (UDynamicPositioningComponent* DP = Ship->FindComponentByClass<UDynamicPositioningComponent>())
			{
				DP->Engage();
			}
			NextStage();
		}
		break;

	case EMaritimeScenario::JointOps:
	{
		ARovPawn* Cam = Director->GetCameraRov();
		if (!Cam)
		{
			break;
		}
		const FTransform& Work = Director->GetWorkPosition();
		const FVector Left = FRotator(0.0, Work.Rotator().Yaw - 90.0, 0.0).Vector();
		const FVector Spot = Work.GetLocation() + Left * 700.0 + FVector(0, 0, 100);
		const FVector LookAt = Work.GetLocation() - Work.Rotator().Vector() * 250.0;
		if (Stage == 0)
		{
			PC->Possess(Cam);
			NextStage();
		}
		else if (Stage == 1)
		{
			if (FMath::Fmod(S, 10.0) < DeltaTime)
			{
				// Where the camera ROV is on its way (stage 21: it never got there once rocks lay on the seabed).
				UE_LOG(LogTemp, Display, TEXT("[ScenarioTest] joint: camera ROV %.1f m from its spot, altitude %.1f m, speed %.2f m/s, depth %.1f m"),
					FVector::Dist(Cam->GetActorLocation(), Spot) / 100.0, Cam->GetAltitudeM(), Cam->GetVelocity().Size() / 100.0, Cam->GetDepthM());
			}
			if (Fly(Cam, Spot, (LookAt - Spot).Rotation().Yaw, 40.0f) || S > 120.0)
			{
				const FVector ToWork = Rov->GetActorLocation() - Cam->GetActorLocation();
				UE_LOG(LogTemp, Display, TEXT("[ScenarioTest] joint: camera ROV stage done after %.0f s, %.1f m from its spot, %.1f m from the work ROV, %.0f deg off its nose"),
					S, FVector::Dist(Cam->GetActorLocation(), Spot) / 100.0, ToWork.Size() / 100.0,
					FMath::RadiansToDegrees(FMath::Acos(FMath::Clamp(FVector::DotProduct(Cam->GetActorForwardVector(), ToWork.GetSafeNormal()), -1.0, 1.0))));
				Hold(Cam);
				NextStage();
			}
		}
		else if (Stage == 2)
		{
			PC->Possess(Rov);
			NextStage();
		}
		else
		{
			ValveBot(Rov, 3);
		}
		break;
	}
	default:
		break;
	}
}
