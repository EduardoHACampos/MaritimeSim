// MaritimeSim - an umbilical or tether hanging in the water: a small cable simulation with water drag, drawn as a tube.

#pragma once

#include "CoreMinimal.h"
#include "ProceduralMeshComponent.h"
#include "MarineCableComponent.generated.h"

/**
 * A cable between two ends, as a chain of points (lumped masses) solved with position-based dynamics:
 *  - every point carries the cable's weight in water (above the waves: its weight in air);
 *  - Morison drag against the water around it, current included, much stronger across the cable than along it;
 *  - the length is a hard limit: the cable can go slack and hang in a bight, but it never stretches.
 * Drag is what makes a real umbilical move slowly and settle instead of bouncing. The engine's Cable Component used
 * before is a Verlet rope with no damping at all and only a few solver passes: a long cable stretched under its own
 * weight by several percent and kept springing up and down, the "rubber band" look.
 *
 * Only a picture: the pull on the ROV is computed by the ROV itself (ARovPawn tether limit and drag). The owner
 * moves the ends and sets the length every frame. Vertices are in world space (the component sits at the origin).
 */
UCLASS(ClassGroup = (Maritime), meta = (BlueprintSpawnableComponent))
class MARITIMESIM_API UMarineCableComponent : public UProceduralMeshComponent
{
	GENERATED_BODY()

public:
	UMarineCableComponent(const FObjectInitializer& ObjectInitializer);

	virtual void TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction) override;
	virtual void OnRegister() override;

	/** Where the cable starts and ends this frame (world, cm). */
	void SetEnds(const FVector& Start, const FVector& End);

	/** Cable between the ends (cm). Shorter than the distance between them: it is pulled straight. */
	void SetLength(double LengthCm) { Length = FMath::Max(LengthCm, 1.0); }

	/** Lays the cable out again between the ends, hanging in a gentle curve (after a jump, e.g. a scenario start). */
	void ResetShape();

	void GetPoints(TArray<FVector>& Out) const { Out = Points; }
	/** How fast each point moves (cm/s), same order as GetPoints. */
	void GetVelocities(TArray<FVector>& Out) const { Out = Velocities; }
	/** Simulating: it has ends and a shape (not hidden, not just reset). */
	bool HasShape() const { return bShapeValid && bEndsSet && Points.Num() >= 2; }
	double GetLength() const { return Length; }

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Cable", meta = (ClampMin = "4", ClampMax = "128"))
	int32 NumSegments = 48;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Cable", meta = (ClampMin = "1.0", Units = "mm"))
	float DiameterMm = 32.0f;

	/** Weight in water per metre: positive sinks, about 0 for a neutrally buoyant tether, negative floats. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Cable")
	float WetWeightKgPerM = 6.0f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Cable", meta = (ClampMin = "0.1"))
	float MassKgPerM = 7.0f;

	/** Drag across the cable (a cylinder: ~1.2) and along it (skin friction, much smaller). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Cable")
	float NormalDragCoefficient = 1.2f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Cable")
	float TangentDragCoefficient = 0.06f;

	/** Drawn thicker than the real cable so it reads on screen at a distance. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Cable", meta = (ClampMin = "0.5", Units = "cm"))
	float DrawRadius = 3.0f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Cable")
	FColor Color = FColor(225, 170, 30);

	/** Solver passes per substep: more = stiffer along its length (it never visibly stretches at 24). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Cable", meta = (ClampMin = "1", ClampMax = "64"))
	int32 Iterations = 24;

private:
	void Substep(double Dt, const FVector& Start, const FVector& End);
	void SampleWater();
	void BuildMesh();

	TArray<FVector> Points;		// world, cm; [0] = start, last = end
	TArray<FVector> Velocities;	// cm/s
	TArray<FVector> Predicted;
	TArray<FVector> Flow;		// current at each point, cm/s
	TArray<double> WaterZ;		// sea surface above each point
	TArray<double> FloorZ;		// seabed below each point
	FVector StartPoint = FVector::ZeroVector;
	FVector EndPoint = FVector::ZeroVector;
	FVector LastStart = FVector::ZeroVector;
	FVector LastEnd = FVector::ZeroVector;
	double Length = 1000.0;
	double Accumulator = 0.0;
	bool bShapeValid = false;
	bool bEndsSet = false;
	bool bMeshCreated = false;
	TWeakObjectPtr<class ASeabed> Seabed;

	// Mesh buffers, kept to update in place every frame.
	TArray<FVector> MeshVertices;
	TArray<int32> MeshTriangles;
	TArray<FVector> MeshNormals;
	TArray<FVector2D> MeshUVs;
	TArray<FColor> MeshColors;
	static constexpr int32 Sides = 6;
	static constexpr int32 Subdivide = 2;	// drawn points per simulated segment (smooth curve through the points)
};
