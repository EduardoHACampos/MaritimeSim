// MaritimeSim - foam wake left behind a moving vessel.

#include "Vessels/WakeTrailComponent.h"
#include "Environment/OceanSubsystem.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"

namespace
{
	const double KelvinHalfAngleTan = FMath::Tan(FMath::DegreesToRadians(19.47));	// tan(asin(1/3))
	constexpr int32 MaxPoints = 200;
	constexpr double LiftAboveWater = 6.0;	// cm, so the foam doesn't flicker inside the water surface
}

UWakeTrailComponent::UWakeTrailComponent(const FObjectInitializer& ObjectInitializer)
	: Super(ObjectInitializer)
{
	PrimaryComponentTick.bCanEverTick = true;
	PrimaryComponentTick.TickGroup = TG_PostPhysics;	// after the ship moved this frame

	// World-space mesh: the vertices are written in world coordinates and the trail must not follow the ship.
	SetUsingAbsoluteLocation(true);
	SetUsingAbsoluteRotation(true);
	SetUsingAbsoluteScale(true);
	SetCollisionEnabled(ECollisionEnabled::NoCollision);
	CastShadow = false;

	// Both the water and the foam are translucent; translucent objects are sorted by distance, which can put
	// the foam behind the water. A higher priority always draws it on top.
	TranslucencySortPriority = 10;
}

void UWakeTrailComponent::TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction)
{
	Super::TickComponent(DeltaTime, TickType, ThisTickFunction);

	const AActor* Owner = GetOwner();
	if (!Owner || !GetWorld() || !GetWorld()->IsGameWorld())
	{
		return;	// only while playing
	}

	const double Now = GetWorld()->GetTimeSeconds();
	const FVector Stern = Owner->GetActorTransform().TransformPosition(SternOffset);
	const FVector2D Head(Stern.X, Stern.Y);
	// Foam comes from the hull and propeller driving AHEAD (or astern) through the water: speed along the ship's
	// axis, smoothed so the back-and-forth of the waves doesn't count. A ship drifting sideways in the wind, or
	// barely moving, leaves no foam trail (below MinFoamSpeed).
	const float Surge = FMath::Abs(FVector::DotProduct(Owner->GetVelocity(), Owner->GetActorForwardVector())) / 100.0f;	// m/s
	SmoothedSpeed += (Surge - SmoothedSpeed) * FMath::Min(1.0f, DeltaTime / 3.0f);
	const float Strength = FMath::Clamp((SmoothedSpeed - MinFoamSpeed) / FMath::Max(FullFoamSpeed - MinFoamSpeed, 0.1f), 0.0f, 1.0f);

	// Lay down a new point every PointSpacing of travel; forget points that have faded out.
	if (Points.Num() == 0 || FVector2D::Distance(Points.Last().Position, Head) >= PointSpacing)
	{
		Points.Add({ Head, Now, Strength });
	}
	while (Points.Num() > 0 && (Now - Points[0].BornTime > Lifetime || Points.Num() > MaxPoints))
	{
		Points.RemoveAt(0, EAllowShrinking::No);
	}

	RebuildMesh(Head, Strength, Now);
}

void UWakeTrailComponent::RebuildMesh(const FVector2D& Head, float HeadStrength, double Now)
{
	// Path from the stern (Head, always current) back through the recorded points, newest first.
	TArray<FTrailPoint> Path;
	Path.Add({ Head, Now, HeadStrength });
	for (int32 i = Points.Num() - 1; i >= 0; --i)
	{
		if (FVector2D::Distance(Points[i].Position, Path.Last().Position) > 1.0)
		{
			Path.Add(Points[i]);
		}
	}
	if (Path.Num() < 2)
	{
		ClearAllMeshSections();
		return;
	}

	const UOceanSubsystem* Ocean = GetWorld()->GetSubsystem<UOceanSubsystem>();
	const double WaterTime = Ocean ? Ocean->GetOceanTime() : 0.0;

	// Five vertices across the strip: edge (clear) - Kelvin arm (bright) - inner (faint) - center (prop wash,
	// bright) - and mirrored. Offsets as a fraction of the half width, with how strong the foam is there.
	const double Across[5] = { -1.0, -0.8, 0.0, 0.8, 1.0 };
	const float Foam[5] = { 0.0f, 0.75f, 0.9f, 0.75f, 0.0f };

	TArray<FVector> Vertices;
	TArray<FVector> Normals;
	TArray<FColor> Colors;
	TArray<FVector2D> UVs;
	TArray<int32> Triangles;

	double DistanceBehind = 0.0;
	for (int32 i = 0; i < Path.Num(); ++i)
	{
		if (i > 0)
		{
			DistanceBehind += FVector2D::Distance(Path[i].Position, Path[i - 1].Position);
		}

		// Direction of the path here (from the neighbours), and the sideways direction perpendicular to it.
		const FVector2D Prev = Path[FMath::Max(i - 1, 0)].Position;
		const FVector2D Next = Path[FMath::Min(i + 1, Path.Num() - 1)].Position;
		const FVector2D Along = (Prev - Next).GetSafeNormal();
		const FVector2D Side(-Along.Y, Along.X);

		// Kelvin wedge: half width grows by tan(19.47 deg) per unit of distance behind the stern.
		const double HalfWidth = StartWidth * 0.5 + DistanceBehind * KelvinHalfAngleTan;

		// Fade: with age, and also thinner as the strip spreads (the same foam over a wider area).
		const float Age = float(Now - Path[i].BornTime);
		const float Fade = Path[i].Strength * FMath::Clamp(1.0f - Age / Lifetime, 0.0f, 1.0f)
			* FMath::Clamp(float(StartWidth * 0.5 / HalfWidth), 0.25f, 1.0f);

		for (int32 k = 0; k < 5; ++k)
		{
			const FVector2D P = Path[i].Position + Side * (HalfWidth * Across[k]);
			const double Z = (Ocean ? Ocean->GetWaterHeightAt(P, WaterTime) : 0.0) + LiftAboveWater;
			Vertices.Add(FVector(P, Z));
			Normals.Add(FVector::UpVector);
			Colors.Add(FColor(255, 255, 255, uint8(255.0f * Foam[k] * Fade)));
			UVs.Add(FVector2D(Across[k], DistanceBehind / 1000.0));
		}
	}

	// Quads between consecutive rows. Order chosen so the faces point up (same convention as the ocean mesh).
	for (int32 i = 0; i < Path.Num() - 1; ++i)
	{
		for (int32 k = 0; k < 4; ++k)
		{
			const int32 A = i * 5 + k, B = A + 1, C = A + 5, D = A + 6;
			const FVector Cross = FVector::CrossProduct(Vertices[B] - Vertices[A], Vertices[C] - Vertices[A]);
			if (Cross.Z < 0.0)
			{
				Triangles.Append({ A, B, C, B, D, C });
			}
			else
			{
				Triangles.Append({ A, C, B, B, C, D });
			}
		}
	}

	CreateMeshSection(0, Vertices, Triangles, Normals, UVs, Colors, TArray<FProcMeshTangent>(), false);
}
