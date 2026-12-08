// MaritimeSim - stones and boulders lying on the sea floor, made around the vehicles as they go.

#include "Environment/SeabedRocksComponent.h"
#include "Environment/Seabed.h"
#include "Subsea/RovPawn.h"
#include "ProceduralMeshComponent.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialInterface.h"
#include "Camera/PlayerCameraManager.h"
#include "GameFramework/PlayerController.h"
#include "Engine/World.h"
#include "EngineUtils.h"

const FName USeabedRocksComponent::KeepClearTag(TEXT("KeepSeabedClear"));

namespace
{
	// A unit icosphere, one subdivision (42 points, 80 triangles), each rock a lumpy, squashed copy of it.
	struct FUnitSphere
	{
		TArray<FVector> Points;
		TArray<int32> Triangles;
	};

	const FUnitSphere& UnitSphere()
	{
		static const FUnitSphere Sphere = []()
		{
			FUnitSphere Out;
			const double T = (1.0 + FMath::Sqrt(5.0)) / 2.0;
			TArray<FVector> V = { { -1, T, 0 }, { 1, T, 0 }, { -1, -T, 0 }, { 1, -T, 0 }, { 0, -1, T }, { 0, 1, T },
				{ 0, -1, -T }, { 0, 1, -T }, { T, 0, -1 }, { T, 0, 1 }, { -T, 0, -1 }, { -T, 0, 1 } };
			for (FVector& P : V)
			{
				P.Normalize();
			}
			const int32 Faces[] = { 0, 11, 5, 0, 5, 1, 0, 1, 7, 0, 7, 10, 0, 10, 11, 1, 5, 9, 5, 11, 4, 11, 10, 2, 10, 7, 6, 7, 1, 8,
				3, 9, 4, 3, 4, 2, 3, 2, 6, 3, 6, 8, 3, 8, 9, 4, 9, 5, 2, 4, 11, 6, 2, 10, 8, 6, 7, 9, 8, 1 };
			TMap<uint64, int32> Middles;
			auto Middle = [&](int32 A, int32 B)
			{
				const uint64 Key = (uint64(FMath::Min(A, B)) << 32) | uint64(FMath::Max(A, B));
				if (const int32* Found = Middles.Find(Key))
				{
					return *Found;
				}
				const int32 I = V.Add(((V[A] + V[B]) * 0.5).GetSafeNormal());
				Middles.Add(Key, I);
				return I;
			};
			for (int32 i = 0; i < UE_ARRAY_COUNT(Faces); i += 3)
			{
				const int32 A = Faces[i], B = Faces[i + 1], C = Faces[i + 2];
				const int32 AB = Middle(A, B), BC = Middle(B, C), CA = Middle(C, A);
				const int32 Tri[4][3] = { { A, AB, CA }, { B, BC, AB }, { C, CA, BC }, { AB, BC, CA } };
				for (const auto& Face : Tri)
				{
					// The engine draws a triangle's front when Cross(C - A, B - A) points at the viewer (same winding as the
					// seabed grid): face every one outward.
					const FVector& P0 = V[Face[0]];
					const FVector& P1 = V[Face[1]];
					const FVector& P2 = V[Face[2]];
					const bool bOut = (FVector::CrossProduct(P2 - P0, P1 - P0) | (P0 + P1 + P2)) > 0.0;
					Out.Triangles.Append({ Face[0], bOut ? Face[1] : Face[2], bOut ? Face[2] : Face[1] });
				}
			}
			Out.Points = V;
			return Out;
		}();
		return Sphere;
	}
}

USeabedRocksComponent::USeabedRocksComponent()
{
	PrimaryComponentTick.bCanEverTick = true;
	PrimaryComponentTick.TickInterval = 0.0f;
}

UProceduralMeshComponent* USeabedRocksComponent::TakeMesh()
{
	if (FreeMeshes.Num() > 0)
	{
		UProceduralMeshComponent* Mesh = Pool[FreeMeshes.Pop()];
		Mesh->SetVisibility(true);
		return Mesh;
	}
	UProceduralMeshComponent* Mesh = NewObject<UProceduralMeshComponent>(GetOwner());
	Mesh->bUseAsyncCooking = true;	// collision cooked on a background thread: no hitch when a tile appears
	Mesh->SetCollisionProfileName(TEXT("BlockAll"));
	Mesh->SetupAttachment(this);
	Mesh->SetUsingAbsoluteLocation(true);
	Mesh->SetUsingAbsoluteRotation(true);
	Mesh->SetUsingAbsoluteScale(true);
	Mesh->RegisterComponent();
	Mesh->SetWorldLocationAndRotation(FVector::ZeroVector, FRotator::ZeroRotator);	// vertices are in world space
	Pool.Add(Mesh);
	return Mesh;
}

void USeabedRocksComponent::BuildTile(const FIntPoint& Tile)
{
	const ASeabed* Seabed = Cast<ASeabed>(GetOwner());
	if (!Seabed)
	{
		return;
	}
	int32 Index = INDEX_NONE;
	if (const int32* Have = TileMesh.Find(Tile))
	{
		Index = *Have;
	}
	else
	{
		UProceduralMeshComponent* Mesh = TakeMesh();
		Index = Pool.IndexOfByKey(Mesh);
		TileMesh.Add(Tile, Index);
	}
	UProceduralMeshComponent* Mesh = Pool[Index];
	if (!RockMID && Seabed->SeabedMaterial)
	{
		RockMID = UMaterialInstanceDynamic::Create(Seabed->SeabedMaterial, this);
		RockMID->SetVectorParameterValue(TEXT("SandTint"), RockTint);
	}

	// The tile's own seed: the same rocks every time it is made, on every machine.
	FRandomStream Random(int32(uint32(Tile.X) * 73856093u ^ uint32(Tile.Y) * 19349663u ^ 0x5EAB0Du));
	const double SeabedZ = Seabed->GetActorLocation().Z;
	const FVector2D Corner(Tile.X * TileCm, Tile.Y * TileCm);
	const int32 Count = FMath::RoundToInt(RocksPer100m2 * float(TileCm * TileCm / 1.0e6) * Random.FRandRange(0.5f, 1.5f));
	// Rocks lie in clumps (a ridge, a scatter around an outcrop) as well as on their own.
	const FVector2D Clumps[2] = { Corner + FVector2D(Random.FRandRange(0.0, TileCm), Random.FRandRange(0.0, TileCm)),
		Corner + FVector2D(Random.FRandRange(0.0, TileCm), Random.FRandRange(0.0, TileCm)) };

	const FUnitSphere& Unit = UnitSphere();
	TArray<FVector> Vertices;
	TArray<int32> Triangles;
	TArray<FVector> Normals;
	TArray<FVector2D> UVs;
	TArray<FColor> Colors;
	TArray<FVector2D>& Centres = TileRocks.FindOrAdd(Tile);
	Centres.Reset();
	Vertices.Reserve(Count * Unit.Points.Num());
	Triangles.Reserve(Count * Unit.Triangles.Num());
	for (int32 i = 0; i < Count; ++i)
	{
		// Draw everything first, so a rock left out (near a work site) doesn't change the ones after it.
		const bool bClumped = Random.FRand() < 0.4f;
		const FVector2D& Clump = Clumps[Random.RandRange(0, 1)];
		const FVector2D Offset(Random.FRandRange(-1.0f, 1.0f) + Random.FRandRange(-1.0f, 1.0f), Random.FRandRange(-1.0f, 1.0f) + Random.FRandRange(-1.0f, 1.0f));
		FVector2D XY = bClumped ? Clump + Offset * 250.0 : Corner + FVector2D(Random.FRandRange(0.0, TileCm), Random.FRandRange(0.0, TileCm));
		XY.X = FMath::Clamp(XY.X, Corner.X, Corner.X + TileCm);
		XY.Y = FMath::Clamp(XY.Y, Corner.Y, Corner.Y + TileCm);
		// Size: mostly 15-40 cm stones, now and then a boulder (u^2.2 leans toward the small end). Smaller ones (the first
		// version: most 12-20 cm, lighter) vanished into the sand colour and the haze in the playtest pictures.
		const double SizeM = 0.15 * FMath::Pow(double(MaxSizeM) / 0.15, FMath::Pow(double(Random.FRand()), 2.2));
		const FVector HalfSize(SizeM * 50.0, SizeM * 50.0 * Random.FRandRange(0.6f, 1.0f), SizeM * 50.0 * Random.FRandRange(0.4f, 0.75f));
		const FRotator Turn(Random.FRandRange(-12.0f, 12.0f), Random.FRandRange(0.0f, 360.0f), Random.FRandRange(-12.0f, 12.0f));
		const FVector Seed(Random.FRandRange(-100.0f, 100.0f), Random.FRandRange(-100.0f, 100.0f), Random.FRandRange(-100.0f, 100.0f));
		const float Buried = Random.FRandRange(0.1f, 0.45f);

		bool bNearSite = false;
		for (const FVector2D& Site : KeepClear)
		{
			bNearSite |= FVector2D::Distance(Site, XY) < ClearRadiusM * 100.0 + HalfSize.X;
		}
		if (bNearSite)
		{
			continue;
		}
		Centres.Add(XY);

		const double FloorZ = SeabedZ - Seabed->GetDepthAt(XY) * 100.0;
		const FVector Centre(XY, FloorZ + HalfSize.Z * Buried);	// partly sunk into the sediment
		const int32 Base = Vertices.Num();
		for (const FVector& D : Unit.Points)
		{
			// Lumps at two scales; the underside flattened, as a stone settles on its flat face.
			const double Lump = 1.0 + 0.22 * FMath::PerlinNoise3D(D * 1.6 + Seed) + 0.08 * FMath::PerlinNoise3D(D * 4.0 + Seed * 1.7);
			FVector P = D * Lump;
			if (P.Z < -0.3)
			{
				P.Z = -0.3 + (P.Z + 0.3) * 0.3;
			}
			Vertices.Add(Centre + Turn.RotateVector(P * HalfSize));
		}
		for (const int32 T : Unit.Triangles)
		{
			Triangles.Add(Base + T);
		}
	}

	// Smooth normals (area-weighted face normals per point), UVs projected like the seabed's (5 m repeat) along each
	// point's main axis, and the seabed's daylight-at-depth in the red channel (the material's caustics fade with it).
	Normals.Init(FVector::ZeroVector, Vertices.Num());
	for (int32 i = 0; i < Triangles.Num(); i += 3)
	{
		const FVector& A = Vertices[Triangles[i]];
		const FVector& B = Vertices[Triangles[i + 1]];
		const FVector& C = Vertices[Triangles[i + 2]];
		const FVector Face = FVector::CrossProduct(C - A, B - A);
		Normals[Triangles[i]] += Face;
		Normals[Triangles[i + 1]] += Face;
		Normals[Triangles[i + 2]] += Face;
	}
	UVs.SetNum(Vertices.Num());
	Colors.SetNum(Vertices.Num());
	for (int32 i = 0; i < Vertices.Num(); ++i)
	{
		Normals[i] = Normals[i].GetSafeNormal();
		const FVector& P = Vertices[i];
		const FVector N = Normals[i].GetAbs();
		UVs[i] = (N.Z >= N.X && N.Z >= N.Y ? FVector2D(P.X, P.Y) : N.X >= N.Y ? FVector2D(P.Y, P.Z) : FVector2D(P.X, P.Z)) / 500.0;
		const double DepthM = FMath::Max((SeabedZ - P.Z) / 100.0, 0.0);
		Colors[i] = FColor(uint8(255.0 * FMath::Exp(-DepthM / 25.0)), 0, 0, 255);
	}

	Mesh->ClearAllMeshSections();
	if (Vertices.Num() > 0)
	{
		Mesh->CreateMeshSection(0, Vertices, Triangles, Normals, UVs, Colors, TArray<FProcMeshTangent>(), true);
		if (RockMID)
		{
			Mesh->SetMaterial(0, RockMID);
		}
	}
}

void USeabedRocksComponent::TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction)
{
	Super::TickComponent(DeltaTime, TickType, ThisTickFunction);
	const ASeabed* Seabed = Cast<ASeabed>(GetOwner());
	UWorld* World = GetWorld();
	if (!Seabed || !World || RocksPer100m2 <= 0.0f)
	{
		return;
	}
	const double Now = World->GetTimeSeconds();
	if (Now < NextUpdate)
	{
		return;
	}
	NextUpdate = Now + 0.2;

	// Work sites: when one appears, moves or goes away, the tiles around it are made again without rocks there.
	TArray<FVector2D> Sites;
	for (TActorIterator<AActor> It(World); It; ++It)
	{
		if (It->ActorHasTag(KeepClearTag))
		{
			Sites.Add(FVector2D(It->GetActorLocation()));
		}
	}
	bool bSame = Sites.Num() == KeepClear.Num();
	for (int32 i = 0; bSame && i < Sites.Num(); ++i)
	{
		bSame = FVector2D::Distance(Sites[i], KeepClear[i]) < 100.0;
	}
	if (!bSame)
	{
		TSet<FIntPoint> Dirty;
		const double Reach = ClearRadiusM * 100.0 + MaxSizeM * 50.0;
		for (const TArray<FVector2D>* List : { &Sites, &KeepClear })
		{
			for (const FVector2D& S : *List)
			{
				for (int32 X = FMath::FloorToInt((S.X - Reach) / TileCm); X <= FMath::FloorToInt((S.X + Reach) / TileCm); ++X)
				{
					for (int32 Y = FMath::FloorToInt((S.Y - Reach) / TileCm); Y <= FMath::FloorToInt((S.Y + Reach) / TileCm); ++Y)
					{
						Dirty.Add(FIntPoint(X, Y));
					}
				}
			}
		}
		KeepClear = Sites;
		for (const FIntPoint& Tile : Dirty)
		{
			if (TileMesh.Contains(Tile))
			{
				BuildTile(Tile);
			}
		}
	}

	// Where rocks are needed: around every ROV and around the camera, when close enough to the bottom to see it.
	TArray<FVector> Focus;
	for (TActorIterator<ARovPawn> It(World); It; ++It)
	{
		Focus.Add(It->GetActorLocation());
	}
	if (const APlayerController* PC = World->GetFirstPlayerController(); PC && PC->PlayerCameraManager)
	{
		Focus.Add(PC->PlayerCameraManager->GetCameraLocation());
	}
	const double Radius = RadiusM * 100.0;
	int32 Built = 0;
	for (const FVector& F : Focus)
	{
		const double FloorZ = Seabed->GetActorLocation().Z - Seabed->GetDepthAt(FVector2D(F)) * 100.0;
		if (F.Z - FloorZ > 4000.0)
		{
			continue;	// over 40 m above the bottom: out of sight in any water
		}
		for (int32 X = FMath::FloorToInt((F.X - Radius) / TileCm); X <= FMath::FloorToInt((F.X + Radius) / TileCm); ++X)
		{
			for (int32 Y = FMath::FloorToInt((F.Y - Radius) / TileCm); Y <= FMath::FloorToInt((F.Y + Radius) / TileCm); ++Y)
			{
				// The tile's nearest point to the focus, seen from above.
				const double NX = FMath::Clamp(F.X, X * TileCm, (X + 1) * TileCm);
				const double NY = FMath::Clamp(F.Y, Y * TileCm, (Y + 1) * TileCm);
				if (FMath::Square(NX - F.X) + FMath::Square(NY - F.Y) > Radius * Radius)
				{
					continue;
				}
				const FIntPoint Tile(X, Y);
				TileLastNeeded.Add(Tile, Now);
				if (!TileMesh.Contains(Tile) && Built < 8)
				{
					BuildTile(Tile);
					++Built;
				}
			}
		}
	}

	// Tiles nobody has needed for 10 s go back to the pool.
	for (auto It = TileLastNeeded.CreateIterator(); It; ++It)
	{
		if (Now - It.Value() > 10.0)
		{
			if (const int32* Index = TileMesh.Find(It.Key()))
			{
				Pool[*Index]->ClearAllMeshSections();
				Pool[*Index]->SetVisibility(false);
				FreeMeshes.Add(*Index);
				TileMesh.Remove(It.Key());
			}
			TileRocks.Remove(It.Key());
			It.RemoveCurrent();
		}
	}
}

int32 USeabedRocksComponent::CountRocksNear(const FVector2D& At, double RadiusCm) const
{
	int32 Count = 0;
	for (const TPair<FIntPoint, TArray<FVector2D>>& Tile : TileRocks)
	{
		if (!TileMesh.Contains(Tile.Key))
		{
			continue;
		}
		for (const FVector2D& C : Tile.Value)
		{
			Count += FVector2D::DistSquared(C, At) < RadiusCm * RadiusCm ? 1 : 0;
		}
	}
	return Count;
}

int32 USeabedRocksComponent::GetRockCount() const
{
	int32 Count = 0;
	for (const TPair<FIntPoint, TArray<FVector2D>>& Tile : TileRocks)
	{
		Count += TileMesh.Contains(Tile.Key) ? Tile.Value.Num() : 0;
	}
	return Count;
}
