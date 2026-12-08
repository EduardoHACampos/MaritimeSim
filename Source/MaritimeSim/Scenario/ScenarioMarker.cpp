// MaritimeSim - a target on the seabed or in mid-water for the demo scenarios.

#include "Scenario/ScenarioMarker.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "UObject/ConstructorHelpers.h"

AScenarioMarker::AScenarioMarker()
{
	bReplicates = true;
	bAlwaysRelevant = true;
	Tags.Add(TEXT("KeepSeabedClear"));	// a work site: no rocks around it (USeabedRocksComponent)
	SetReplicateMovement(true);

	static ConstructorHelpers::FObjectFinder<UStaticMesh> Cube(TEXT("/Engine/BasicShapes/Cube.Cube"));
	static ConstructorHelpers::FObjectFinder<UStaticMesh> Cylinder(TEXT("/Engine/BasicShapes/Cylinder.Cylinder"));
	static ConstructorHelpers::FObjectFinder<UStaticMesh> Sphere(TEXT("/Engine/BasicShapes/Sphere.Sphere"));
	static ConstructorHelpers::FObjectFinder<UMaterialInterface> Material(TEXT("/Engine/BasicShapes/BasicShapeMaterial.BasicShapeMaterial"));
	ShapeMaterial = Material.Object;

	// The actor's origin is the foot of the post (put it on the sand): a square clump weight, a 1.5 m post and a
	// 40 cm ball on top.
	USceneComponent* Root = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
	RootComponent = Root;
	auto Part = [this, Root](const TCHAR* Name, UStaticMesh* Mesh, const FVector& Location, const FVector& SizeCm)
	{
		UStaticMeshComponent* C = CreateDefaultSubobject<UStaticMeshComponent>(Name);
		C->SetupAttachment(Root);
		C->SetStaticMesh(Mesh);
		C->SetRelativeLocation(Location);
		C->SetRelativeScale3D(SizeCm / 100.0);
		C->SetCollisionProfileName(TEXT("BlockAll"));
		return C;
	};
	Base = Part(TEXT("Base"), Cube.Object, FVector(0.0, 0.0, 10.0), FVector(80.0, 80.0, 20.0));
	Post = Part(TEXT("Post"), Cylinder.Object, FVector(0.0, 0.0, 95.0), FVector(15.0, 15.0, 150.0));
	Top = Part(TEXT("Top"), Sphere.Object, FVector(0.0, 0.0, 180.0), FVector(40.0, 40.0, 40.0));
}

void AScenarioMarker::BeginPlay()
{
	Super::BeginPlay();
	const TPair<UStaticMeshComponent*, FLinearColor> Paint[] = {
		{ Base, FLinearColor(0.12f, 0.12f, 0.13f) }, { Post, FLinearColor(0.95f, 0.7f, 0.02f) }, { Top, FLinearColor(1.0f, 0.35f, 0.02f) } };
	for (const auto& P : Paint)
	{
		if (P.Key && ShapeMaterial)
		{
			UMaterialInstanceDynamic* MID = UMaterialInstanceDynamic::Create(ShapeMaterial, this);
			MID->SetVectorParameterValue(TEXT("Color"), P.Value);
			P.Key->SetMaterial(0, MID);
		}
	}
}
