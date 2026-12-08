// MaritimeSim - a subsea manifold with a quarter-turn valve the ROV's manipulator can operate.

#include "Scenario/ValveManifold.h"
#include "Subsea/RovPawn.h"
#include "Subsea/ManipulatorArmComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "UObject/ConstructorHelpers.h"
#include "Net/UnrealNetwork.h"
#include "EngineUtils.h"

namespace
{
	// Engine basic shapes: 100 cm cube / sphere, cylinder 100 cm across and 100 cm tall along Z, all centred.
	const FLinearColor PanelYellow(0.75f, 0.55f, 0.05f);
	const FLinearColor FrameGrey(0.18f, 0.19f, 0.20f);
	const FLinearColor PipeBlack(0.04f, 0.04f, 0.045f);
	const FLinearColor HandleOrange(0.85f, 0.25f, 0.03f);
	const FLinearColor Steel(0.45f, 0.46f, 0.48f);
	const FLinearColor Closed(0.9f, 0.05f, 0.02f);
	const FLinearColor Open(0.05f, 0.85f, 0.1f);
	constexpr double StemLength = 28.0;	// cm from the T-handle to the panel face
	constexpr double BodyHalfHeight = 60.0;
}

AValveManifold::AValveManifold()
{
	PrimaryActorTick.bCanEverTick = true;
	bReplicates = true;
	bAlwaysRelevant = true;
	Tags.Add(TEXT("KeepSeabedClear"));	// a work site: no rocks around it (USeabedRocksComponent)

	static ConstructorHelpers::FObjectFinder<UStaticMesh> Cube(TEXT("/Engine/BasicShapes/Cube.Cube"));
	static ConstructorHelpers::FObjectFinder<UStaticMesh> Cylinder(TEXT("/Engine/BasicShapes/Cylinder.Cylinder"));
	static ConstructorHelpers::FObjectFinder<UStaticMesh> Sphere(TEXT("/Engine/BasicShapes/Sphere.Sphere"));
	static ConstructorHelpers::FObjectFinder<UMaterialInterface> Material(TEXT("/Engine/BasicShapes/BasicShapeMaterial.BasicShapeMaterial"));
	ShapeMaterial = Material.Object;

	// Root on the T-handle; its X axis points from the handle into the panel (away from the ROV).
	Root = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
	RootComponent = Root;
	Handle = CreateDefaultSubobject<USceneComponent>(TEXT("Handle"));
	Handle->SetupAttachment(Root);

	// Stem and T-handle (no collision: the jaw closes around them).
	AddPart(TEXT("Stem"), Root, Cylinder.Object, FVector(StemLength * 0.5, 0.0, 0.0), FRotator(90.0, 0.0, 0.0), FVector(6.0, 6.0, StemLength), Steel, false);
	AddPart(TEXT("HandleBar"), Handle, Cylinder.Object, FVector::ZeroVector, FRotator(0.0, 0.0, 90.0), FVector(5.0, 5.0, 36.0), HandleOrange, false);
	AddPart(TEXT("HandleHub"), Handle, Sphere.Object, FVector::ZeroVector, FRotator::ZeroRotator, FVector(10.0, 10.0, 10.0), HandleOrange, false);
	AddPart(TEXT("HandlePointer"), Handle, Cube.Object, FVector(0.0, 15.0, 0.0), FRotator::ZeroRotator, FVector(4.0, 6.0, 6.0), FLinearColor::White, false);

	// The structure: kept level (only yawed), its front face (the panel) at the end of the stem.
	Structure = CreateDefaultSubobject<USceneComponent>(TEXT("Structure"));
	Structure->SetupAttachment(Root);
	AddPart(TEXT("Panel"), Structure, Cube.Object, FVector(2.0, 0.0, 0.0), FRotator::ZeroRotator, FVector(4.0, 140.0, 110.0), PanelYellow, true);
	AddPart(TEXT("Body"), Structure, Cube.Object, FVector(79.0, 0.0, 0.0), FRotator::ZeroRotator, FVector(150.0, 160.0, 2.0 * BodyHalfHeight), FrameGrey, true);
	AddPart(TEXT("PipePort"), Structure, Cylinder.Object, FVector(79.0, -150.0, -25.0), FRotator(0.0, 0.0, 90.0), FVector(22.0, 22.0, 140.0), PipeBlack, false);
	AddPart(TEXT("PipeStarboard"), Structure, Cylinder.Object, FVector(79.0, 150.0, -25.0), FRotator(0.0, 0.0, 90.0), FVector(22.0, 22.0, 140.0), PipeBlack, false);
	AddPart(TEXT("ValveBody"), Structure, Cylinder.Object, FVector(10.0, 0.0, 0.0), FRotator(90.0, 0.0, 0.0), FVector(24.0, 24.0, 16.0), Steel, false);
	Indicator = AddPart(TEXT("Indicator"), Structure, Sphere.Object, FVector(-4.0, 52.0, 40.0), FRotator::ZeroRotator, FVector(12.0, 12.0, 12.0), Closed, false);

	// What a real ROV panel also has: a grab bar under the valve (the ROV holds on with its other arm), a pressure
	// gauge, a tubular protection frame around the structure (trawl boards and dropped objects), and zinc anodes.
	AddPart(TEXT("GrabBar"), Structure, Cylinder.Object, FVector(-14.0, 0.0, -38.0), FRotator(0.0, 0.0, 90.0), FVector(4.0, 4.0, 90.0), Steel, false);
	AddPart(TEXT("GrabBarStandoffPort"), Structure, Cylinder.Object, FVector(-7.0, -42.0, -38.0), FRotator(90.0, 0.0, 0.0), FVector(3.0, 3.0, 14.0), Steel, false);
	AddPart(TEXT("GrabBarStandoffStarboard"), Structure, Cylinder.Object, FVector(-7.0, 42.0, -38.0), FRotator(90.0, 0.0, 0.0), FVector(3.0, 3.0, 14.0), Steel, false);
	AddPart(TEXT("Gauge"), Structure, Cylinder.Object, FVector(-2.0, -48.0, 36.0), FRotator(90.0, 0.0, 0.0), FVector(16.0, 16.0, 4.0), FLinearColor(0.9f, 0.9f, 0.88f), false);
	AddPart(TEXT("GaugeNeedle"), Structure, Cube.Object, FVector(-4.5, -48.0, 38.0), FRotator(0.0, 0.0, 35.0), FVector(0.6, 1.0, 7.0), Closed, false);
	const FLinearColor FrameYellow(0.8f, 0.6f, 0.05f);
	for (int32 Corner = 0; Corner < 4; ++Corner)
	{
		const double X = (Corner & 1) ? 162.0 : -4.0;
		const double Y = (Corner & 2) ? 92.0 : -92.0;
		AddPart(*FString::Printf(TEXT("FramePost%d"), Corner), Structure, Cylinder.Object, FVector(X, Y, 10.0), FRotator::ZeroRotator, FVector(7.0, 7.0, 170.0), FrameYellow, false);
	}
	AddPart(TEXT("FrameTopPort"), Structure, Cylinder.Object, FVector(79.0, -92.0, 95.0), FRotator(90.0, 0.0, 0.0), FVector(7.0, 7.0, 173.0), FrameYellow, false);
	AddPart(TEXT("FrameTopStarboard"), Structure, Cylinder.Object, FVector(79.0, 92.0, 95.0), FRotator(90.0, 0.0, 0.0), FVector(7.0, 7.0, 173.0), FrameYellow, false);
	AddPart(TEXT("FrameTopFront"), Structure, Cylinder.Object, FVector(-4.0, 0.0, 95.0), FRotator(0.0, 0.0, 90.0), FVector(7.0, 7.0, 191.0), FrameYellow, false);
	AddPart(TEXT("FrameTopBack"), Structure, Cylinder.Object, FVector(162.0, 0.0, 95.0), FRotator(0.0, 0.0, 90.0), FVector(7.0, 7.0, 191.0), FrameYellow, false);
	AddPart(TEXT("AnodePort"), Structure, Cube.Object, FVector(40.0, -82.0, -45.0), FRotator::ZeroRotator, FVector(40.0, 6.0, 10.0), FLinearColor(0.62f, 0.63f, 0.6f), false);
	AddPart(TEXT("AnodeStarboard"), Structure, Cube.Object, FVector(40.0, 82.0, -45.0), FRotator::ZeroRotator, FVector(40.0, 6.0, 10.0), FLinearColor(0.62f, 0.63f, 0.6f), false);
	Legs = AddPart(TEXT("Legs"), Structure, Cube.Object, FVector(79.0, 0.0, -BodyHalfHeight - 50.0), FRotator::ZeroRotator, FVector(120.0, 130.0, 100.0), FrameGrey, true);
	Mudmat = AddPart(TEXT("Mudmat"), Structure, Cube.Object, FVector(79.0, 0.0, -BodyHalfHeight - 100.0), FRotator::ZeroRotator, FVector(260.0, 280.0, 10.0), PanelYellow * 0.6f, true);
}

UStaticMeshComponent* AValveManifold::AddPart(const TCHAR* Name, USceneComponent* Parent, UStaticMesh* Mesh, const FVector& Location, const FRotator& Rotation, const FVector& SizeCm, const FLinearColor& Color, bool bCollide)
{
	UStaticMeshComponent* Part = CreateDefaultSubobject<UStaticMeshComponent>(Name);
	Part->SetupAttachment(Parent);
	Part->SetStaticMesh(Mesh);
	Part->SetRelativeLocationAndRotation(Location, Rotation);
	Part->SetRelativeScale3D(SizeCm / 100.0);
	Part->SetCollisionProfileName(bCollide ? TEXT("BlockAll") : TEXT("NoCollision"));
	Part->SetCanEverAffectNavigation(false);
	Parts.Add(Part);
	PartColors.Add(Color);
	return Part;
}

void AValveManifold::BeginPlay()
{
	Super::BeginPlay();
	// Each part painted with its own copy of the engine's basic shape material ("Color" parameter).
	for (int32 i = 0; i < Parts.Num(); ++i)
	{
		if (Parts[i] && ShapeMaterial)
		{
			UMaterialInstanceDynamic* MID = UMaterialInstanceDynamic::Create(ShapeMaterial, this);
			MID->SetVectorParameterValue(TEXT("Color"), PartColors[i]);
			Parts[i]->SetMaterial(0, MID);
			if (Parts[i] == Indicator)
			{
				IndicatorMID = MID;
			}
		}
	}
	ApplyLayout();
	UpdateVisuals();
}

void AValveManifold::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);
	DOREPLIFETIME(AValveManifold, ValveAngle);
	DOREPLIFETIME(AValveManifold, bGrabbed);
	DOREPLIFETIME(AValveManifold, HandleAt);
	DOREPLIFETIME(AValveManifold, StemDirection);
	DOREPLIFETIME(AValveManifold, FloorZ);
}

void AValveManifold::Configure(const FVector& HandleLocation, const FVector& StemAxis, double SeabedZ)
{
	HandleAt = HandleLocation;
	StemDirection = StemAxis.GetSafeNormal();
	FloorZ = SeabedZ;
	ValveAngle = 0.0f;
	bGrabbed = false;
	Holder.Reset();
	ApplyLayout();
	UpdateVisuals();
}

void AValveManifold::ApplyLayout()
{
	// The stem follows the arm's wrist axis exactly (so turning the wrist turns the valve); the structure stands
	// level on the seabed, facing the same way.
	const FVector Into = -StemDirection;
	SetActorLocationAndRotation(HandleAt, Into.Rotation());
	const FVector Flat = FVector(Into.X, Into.Y, 0.0).GetSafeNormal(UE_SMALL_NUMBER, FVector::ForwardVector);
	Structure->SetWorldLocationAndRotation(HandleAt + Into * StemLength, Flat.Rotation());

	// Legs from the bottom of the body down to the seabed, with the mudmat (the flat foundation) on the sand.
	const double BodyBottom = Structure->GetComponentLocation().Z - BodyHalfHeight;
	const double Height = FMath::Max(BodyBottom - FloorZ, 20.0);
	Legs->SetRelativeLocation(FVector(79.0, 0.0, -BodyHalfHeight - Height * 0.5));
	Legs->SetRelativeScale3D(FVector(1.2, 1.3, Height / 100.0));
	Mudmat->SetRelativeLocation(FVector(79.0, 0.0, -BodyHalfHeight - Height + 5.0));
}

FVector AValveManifold::GetHandleLocation() const
{
	return Handle->GetComponentLocation();
}

void AValveManifold::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	if (!HasAuthority())
	{
		return;
	}
	const FVector HandleLocation = GetHandleLocation();

	// Holding: the valve turns with the wrist (wrist rotate is continuous, so take the change since last frame).
	// Positive wrist rotation (T) opens; a quarter-turn valve stops at 0 and 90.
	if (ARovPawn* Rov = Holder.Get())
	{
		const UManipulatorArmComponent* Arm = Rov->GetManipulator();
		const bool bLetGo = Rov->IsDocked() || Arm->GetJawOpeningCm() > 3.0f
			|| FVector::Dist(Arm->GetJawTipLocation(), HandleLocation) > GrabRadiusCm * 2.5f;
		if (bLetGo)
		{
			Holder.Reset();
			bGrabbed = false;
		}
		else
		{
			const float Wrist = Arm->GetJointAngle(EArmJoint::WristRotate);
			ValveAngle = FMath::Clamp(ValveAngle + FMath::FindDeltaAngleDegrees(LastWristAngle, Wrist), 0.0f, 90.0f);
			LastWristAngle = Wrist;
		}
	}

	// Taking it: the jaw closes (it was open last frame) with the finger tips around the T-handle.
	for (TActorIterator<ARovPawn> It(GetWorld()); It; ++It)
	{
		ARovPawn* Rov = *It;
		const UManipulatorArmComponent* Arm = Rov->GetManipulator();
		if (!Arm || Rov->IsDocked())
		{
			continue;
		}
		const float Opening = Arm->GetJawOpeningCm();
		const float* Previous = LastJawOpening.Find(Rov);
		const bool bJustClosed = Previous && *Previous > 1.5f && Opening <= 1.5f;
		LastJawOpening.Add(Rov, Opening);
		if (!Holder.IsValid() && bJustClosed && FVector::Dist(Arm->GetJawTipLocation(), HandleLocation) < GrabRadiusCm)
		{
			Holder = Rov;
			bGrabbed = true;
			LastWristAngle = Arm->GetJointAngle(EArmJoint::WristRotate);
		}
	}
	UpdateVisuals();
}

void AValveManifold::OnRep_Valve()
{
	UpdateVisuals();
}

void AValveManifold::UpdateVisuals()
{
	// The T-handle turns about the stem (the root's X axis); the indicator goes green when fully open.
	Handle->SetRelativeRotation(FRotator(0.0, 0.0, ValveAngle));
	if (IndicatorMID)
	{
		IndicatorMID->SetVectorParameterValue(TEXT("Color"), IsOpen() ? Open : FMath::Lerp(Closed, FLinearColor(0.9f, 0.6f, 0.0f), ValveAngle / 90.0f));
	}
}
