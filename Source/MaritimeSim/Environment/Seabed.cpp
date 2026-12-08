// MaritimeSim - procedural sea floor.

#include "Environment/Seabed.h"
#include "Environment/SeabedRocksComponent.h"
#include "ProceduralMeshComponent.h"
#include "Materials/MaterialInterface.h"

ASeabed::ASeabed()
{
	// The floor never moves, so it doesn't need to tick.
	PrimaryActorTick.bCanEverTick = false;

	Mesh = CreateDefaultSubobject<UProceduralMeshComponent>(TEXT("Mesh"));
	RootComponent = Mesh;

	// Unlike the ocean surface, the floor is solid: things that sink should land on it.
	// The mesh is built once, so the cost of generating collision is paid once, not every frame.
	Mesh->SetCollisionProfileName(TEXT("BlockAll"));
	Mesh->bUseAsyncCooking = true;	// build the collision data on a background thread

	Rocks = CreateDefaultSubobject<USeabedRocksComponent>(TEXT("Rocks"));
	Rocks->SetupAttachment(Mesh);
}

void ASeabed::OnConstruction(const FTransform& Transform)
{
	Super::OnConstruction(Transform);
	BuildMesh();	// also runs when a property is edited, so changes show up right away
}

double ASeabed::FloorHeightLocal(double X, double Y) const
{
	// 1) The slope: SmoothStep goes 0 -> 1 between the two distances with a soft start and end, so the
	//    shelf edge and the deep plain blend in without a hard crease.
	const double T = FMath::SmoothStep(SlopeStart * 100.0, SlopeEnd * 100.0, X);
	const double DepthCm = FMath::Lerp(ShallowDepth, DeepDepth, T) * 100.0;

	// 2) The bumps: Perlin noise is smooth randomness (no sudden jumps), the usual base for terrain.
	//    Two layers ("octaves"): broad hills plus smaller ripples at half the size and half the height.
	const FVector2D P(X, Y);
	const double Noise = FMath::PerlinNoise2D(P / 8000.0) + 0.5 * FMath::PerlinNoise2D(P / 2500.0);

	return -DepthCm + Noise * BumpHeight * 100.0;
}

float ASeabed::GetDepthAt(const FVector2D& WorldXY) const
{
	const FVector Local = GetActorTransform().InverseTransformPosition(FVector(WorldXY, GetActorLocation().Z));
	return -FloorHeightLocal(Local.X, Local.Y) / 100.0;
}

void ASeabed::BuildMesh()
{
	const int32 PointsPerSide = Resolution + 1;
	const double SizeCm = SizeMeters * 100.0;
	const double Spacing = SizeCm / Resolution;
	const double Half = SizeCm * 0.5;

	TArray<FVector> Vertices;
	TArray<FVector> Normals;
	TArray<FVector2D> UVs;
	TArray<FColor> Colors;
	TArray<int32> Triangles;
	Vertices.SetNumUninitialized(PointsPerSide * PointsPerSide);
	Normals.SetNumUninitialized(PointsPerSide * PointsPerSide);
	UVs.SetNumUninitialized(PointsPerSide * PointsPerSide);
	Colors.SetNumUninitialized(PointsPerSide * PointsPerSide);

	// Same row-major grid and winding as AOceanSurface, so the front face points up.
	for (int32 Y = 0; Y < PointsPerSide; ++Y)
	{
		for (int32 X = 0; X < PointsPerSide; ++X)
		{
			const int32 I = X + Y * PointsPerSide;
			const double PX = X * Spacing - Half;
			const double PY = Y * Spacing - Half;
			Vertices[I] = FVector(PX, PY, FloorHeightLocal(PX, PY));
			UVs[I] = FVector2D(PX, PY) / 500.0;	// texture repeats every 5 m

			// Red channel = how much daylight reaches the floor here: sunlight fades roughly exponentially with
			// depth (Beer-Lambert), ~1/e every 25 m in clear ocean water. The material uses it to fade the
			// caustics (the moving light patterns focused by the waves), which are only visible in shallow water.
			const double DepthM = -Vertices[I].Z / 100.0;
			const double Daylight = FMath::Exp(-FMath::Max(DepthM, 0.0) / 25.0);
			Colors[I] = FColor(uint8(255.0 * Daylight), 0, 0, 255);

			// Normal straight from the height formula (central difference), so it is smooth even between
			// grid points: slope along X and along Y, crossed.
			const double E = Spacing * 0.5;
			const FVector AlongX(2.0 * E, 0.0, FloorHeightLocal(PX + E, PY) - FloorHeightLocal(PX - E, PY));
			const FVector AlongY(0.0, 2.0 * E, FloorHeightLocal(PX, PY + E) - FloorHeightLocal(PX, PY - E));
			Normals[I] = FVector::CrossProduct(AlongX, AlongY).GetSafeNormal();
		}
	}

	Triangles.Reserve(Resolution * Resolution * 6);
	for (int32 Y = 0; Y < Resolution; ++Y)
	{
		for (int32 X = 0; X < Resolution; ++X)
		{
			const int32 I = X + Y * PointsPerSide;
			Triangles.Append({ I, I + PointsPerSide, I + 1 });
			Triangles.Append({ I + 1, I + PointsPerSide, I + PointsPerSide + 1 });
		}
	}

	// Last argument true = create collision from these triangles.
	Mesh->CreateMeshSection(0, Vertices, Triangles, Normals, UVs, Colors, TArray<FProcMeshTangent>(), true);
	if (SeabedMaterial)
	{
		Mesh->SetMaterial(0, SeabedMaterial);
	}
}
