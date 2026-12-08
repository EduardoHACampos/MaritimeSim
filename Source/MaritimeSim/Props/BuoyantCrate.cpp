// MaritimeSim - simple floating crate, the test case for buoyancy.

#include "Props/BuoyantCrate.h"
#include "Physics/HullBuoyancyComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Materials/MaterialInterface.h"
#include "UObject/ConstructorHelpers.h"

ABuoyantCrate::ABuoyantCrate()
{
	Mesh = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("Mesh"));
	RootComponent = Mesh;

	// The engine ships basic shapes; its cube is exactly 100 x 100 x 100 cm. ConstructorHelpers loads an asset
	// by path while the class is being set up (only allowed inside constructors).
	static ConstructorHelpers::FObjectFinder<UStaticMesh> CubeMesh(TEXT("/Engine/BasicShapes/Cube.Cube"));
	if (CubeMesh.Succeeded())
	{
		Mesh->SetStaticMesh(CubeMesh.Object);
	}
	static ConstructorHelpers::FObjectFinder<UMaterialInterface> CubeMaterial(TEXT("/Engine/BasicShapes/BasicShapeMaterial.BasicShapeMaterial"));
	if (CubeMaterial.Succeeded())
	{
		Mesh->SetMaterial(0, CubeMaterial.Object);
	}

	// Let the physics engine move it: gravity pulls down, the buoyancy component pushes up.
	Mesh->SetSimulatePhysics(true);
	Mesh->SetCollisionProfileName(TEXT("PhysicsActor"));
	Mesh->SetMobility(EComponentMobility::Movable);

	Buoyancy = CreateDefaultSubobject<UHullBuoyancyComponent>(TEXT("Buoyancy"));
}

void ABuoyantCrate::OnConstruction(const FTransform& Transform)
{
	Super::OnConstruction(Transform);

	// Override the mass the engine would compute from the mesh size, so the test uses known numbers.
	Mesh->SetMassOverrideInKg(NAME_None, MassKg, true);
}
