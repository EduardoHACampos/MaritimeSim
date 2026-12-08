// MaritimeSim - an umbilical or tether hanging in the water: a small cable simulation with water drag, drawn as a tube.

#include "Subsea/MarineCableComponent.h"
#include "Environment/OceanSubsystem.h"
#include "Environment/Seabed.h"
#include "Engine/World.h"
#include "EngineUtils.h"

namespace
{
	constexpr double WaterDensity = 1025.0;		// kg/m^3
	constexpr double GravityCm = 981.0;			// cm/s^2
	constexpr double MaxSubstep = 1.0 / 120.0;	// s
	constexpr int32 MaxSubsteps = 10;
	constexpr double WaterLinearDamping = 0.3;	// 1/s: the slow part of the water's resistance (vortices, the cable's own stiffness)
	constexpr double AirDamping = 0.1;			// 1/s
}

UMarineCableComponent::UMarineCableComponent(const FObjectInitializer& ObjectInitializer)
	: Super(ObjectInitializer)
{
	PrimaryComponentTick.bCanEverTick = true;
	PrimaryComponentTick.TickGroup = TG_PostUpdateWork;	// after the owner moved the ends this frame
	SetUsingAbsoluteLocation(true);
	SetUsingAbsoluteRotation(true);
	SetUsingAbsoluteScale(true);
	SetCollisionEnabled(ECollisionEnabled::NoCollision);
	SetCastShadow(false);
	bUseAsyncCooking = true;
}

void UMarineCableComponent::OnRegister()
{
	Super::OnRegister();
	SetRelativeTransform(FTransform::Identity);	// absolute: vertices are written in world space
}

void UMarineCableComponent::SetEnds(const FVector& Start, const FVector& End)
{
	// A jump of more than 20 m in one frame is a teleport (scenario start, a reset), not motion: lay the cable out again.
	if (bEndsSet && (FVector::DistSquared(Start, StartPoint) > FMath::Square(2000.0) || FVector::DistSquared(End, EndPoint) > FMath::Square(2000.0)))
	{
		bShapeValid = false;
	}
	StartPoint = Start;
	EndPoint = End;
	bEndsSet = true;
}

void UMarineCableComponent::ResetShape()
{
	const int32 N = FMath::Max(NumSegments, 4);
	Points.SetNum(N + 1);
	Predicted.SetNum(N + 1);
	Velocities.Init(FVector::ZeroVector, N + 1);
	Flow.Init(FVector::ZeroVector, N + 1);
	WaterZ.Init(0.0, N + 1);
	FloorZ.Init(-1.0e12, N + 1);

	// A parabola as long as the cable (arc length of a shallow parabola: chord + 8 h^2 / (3 chord)); with the ends close
	// together, a U hanging down.
	const double Chord = FVector::Dist(StartPoint, EndPoint);
	double Sag = 0.0;
	if (Length > Chord)
	{
		Sag = Chord > 0.2 * Length ? FMath::Sqrt(3.0 * Chord * (Length - Chord) / 8.0) : 0.45 * Length;
	}
	for (int32 i = 0; i <= N; ++i)
	{
		const double S = double(i) / N;
		Points[i] = FMath::Lerp(StartPoint, EndPoint, S) - FVector(0.0, 0.0, Sag * 4.0 * S * (1.0 - S));
	}
	LastStart = StartPoint;
	LastEnd = EndPoint;
	bShapeValid = true;
}

void UMarineCableComponent::TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction)
{
	Super::TickComponent(DeltaTime, TickType, ThisTickFunction);
	if (!bEndsSet || DeltaTime <= 0.0f)
	{
		return;
	}
	if (!IsVisible())
	{
		bShapeValid = false;	// lay it out fresh when it shows again
		return;
	}
	if (!bShapeValid || Points.Num() != FMath::Max(NumSegments, 4) + 1)
	{
		ResetShape();
		// The fresh layout is only a guess (a parabola). Let it fall into its hanging shape now, ends held, and start it
		// at rest: otherwise the ROV feels it settling. Its settling speed, read as water flowing past the cable, came
		// to 9-15 kN of drag on the ROV for 0.3 s at a scenario start and threw it 0.9 m/s down onto the seabed
		// (fx playtest, round 6: a silt cloud at the start of the valve scenario). 8 s of water time, a few ms once.
		constexpr int32 SettleSteps = int32(8.0 / MaxSubstep);
		for (int32 k = 0; k < SettleSteps; ++k)
		{
			if (k % 60 == 0)
			{
				SampleWater();	// the points move a long way while settling: the floor and the surface under them
			}
			Substep(MaxSubstep, StartPoint, EndPoint);
		}
		for (FVector& V : Velocities)
		{
			V = FVector::ZeroVector;
		}
	}

	SampleWater();
	// Small fixed substeps keep the solver stable whatever the frame rate; the ends move smoothly across them.
	const double Frame = FMath::Min(double(DeltaTime), 0.1);
	const int32 Steps = FMath::Clamp(FMath::CeilToInt(Frame / MaxSubstep), 1, MaxSubsteps);
	const double Dt = Frame / Steps;
	for (int32 k = 0; k < Steps; ++k)
	{
		const double Alpha = double(k + 1) / Steps;
		Substep(Dt, FMath::Lerp(LastStart, StartPoint, Alpha), FMath::Lerp(LastEnd, EndPoint, Alpha));
	}
	LastStart = StartPoint;
	LastEnd = EndPoint;
	BuildMesh();
}

void UMarineCableComponent::SampleWater()
{
	// Once per frame: the sea surface (only near it, where waves matter), the current and the seabed under each point.
	const UOceanSubsystem* Ocean = GetWorld()->GetSubsystem<UOceanSubsystem>();
	if (!Seabed.IsValid())
	{
		for (TActorIterator<ASeabed> It(GetWorld()); It; ++It)
		{
			Seabed = *It;
			break;
		}
	}
	const double SeaLevel = Ocean ? Ocean->GetSeaLevel() : 0.0;
	const double Time = Ocean ? Ocean->GetOceanTime() : 0.0;
	for (int32 i = 0; i < Points.Num(); ++i)
	{
		const FVector& P = Points[i];
		WaterZ[i] = (Ocean && FMath::Abs(P.Z - SeaLevel) < 600.0) ? double(Ocean->GetWaterHeight(P)) : SeaLevel;
		Flow[i] = (Ocean && P.Z < WaterZ[i]) ? Ocean->GetCurrentVelocity(P, Time) : FVector::ZeroVector;
		FloorZ[i] = Seabed.IsValid() ? SeaLevel - Seabed->GetDepthAt(FVector2D(P)) * 100.0 : -1.0e12;
	}
}

void UMarineCableComponent::Substep(double Dt, const FVector& Start, const FVector& End)
{
	const int32 N = Points.Num() - 1;
	const double Segment = Length / N;

	// Per metre of cable: its mass plus the water it drags along (added mass ~ the displaced water), and the drag
	// constants: acceleration = K * v^2 with v in m/s gives m/s^2 (Morison, 0.5 rho Cd D v^2 divided by the mass).
	const double D = DiameterMm / 1000.0;
	const double Displaced = WaterDensity * PI * D * D / 4.0;
	const double Mass = MassKgPerM + Displaced;
	const double SinkAccel = GravityCm * WetWeightKgPerM / Mass;	// cm/s^2 in water
	const double KNormal = 0.5 * WaterDensity * NormalDragCoefficient * D / Mass;
	const double KTangent = 0.5 * WaterDensity * TangentDragCoefficient * PI * D / Mass;

	// 1) Forces -> velocities -> where each point would go. Drag is applied implicitly (dividing the speed through the
	//    water by 1 + dt * drag rate), so it can be as strong as water makes it without the step blowing up.
	for (int32 i = 1; i < N; ++i)
	{
		FVector V = Velocities[i];
		if (Points[i].Z < WaterZ[i])
		{
			V.Z -= SinkAccel * Dt;
			const FVector Tangent = (Points[i + 1] - Points[i - 1]).GetSafeNormal();
			const FVector Relative = V - Flow[i];
			const FVector Along = Tangent * FVector::DotProduct(Relative, Tangent);
			const FVector Across = Relative - Along;
			V = Flow[i]
				+ Across / (1.0 + Dt * (KNormal * Across.Size() / 100.0 + WaterLinearDamping))
				+ Along / (1.0 + Dt * (KTangent * Along.Size() / 100.0 + WaterLinearDamping));
		}
		else
		{
			V.Z -= GravityCm * Dt;
			V /= 1.0 + Dt * AirDamping;
		}
		Velocities[i] = V;
		Predicted[i] = Points[i] + V * Dt;
	}
	Predicted[0] = Start;
	Predicted[N] = End;

	// 2) The length: every stretched link back to its length (Gauss-Seidel, sweeping both ways in turn); the ends are pinned.
	for (int32 It = 0; It < Iterations; ++It)
	{
		const bool bForward = (It & 1) == 0;
		for (int32 k = 0; k < N; ++k)
		{
			const int32 j = bForward ? k : N - 1 - k;
			const FVector Delta = Predicted[j + 1] - Predicted[j];
			const double Dist = Delta.Size();
			// A cable resists stretching, not being pushed together: a link shorter than its length is just slack, and
			// the weight and the water let it hang. Pushing it back to full length (a two-sided constraint) kicked the whole
			// cable sideways in one frame whenever the winch paid out a step (measured at the release: 5-8 m/s "whips").
			if (Dist <= Segment || Dist < 1.0e-4)
			{
				continue;
			}
			const double WA = j == 0 ? 0.0 : 1.0;
			const double WB = j + 1 == N ? 0.0 : 1.0;
			if (WA + WB <= 0.0)
			{
				continue;
			}
			const FVector Correction = Delta * ((Dist - Segment) / (Dist * (WA + WB)));
			Predicted[j] += Correction * WA;
			Predicted[j + 1] -= Correction * WB;
		}
	}
	// Long chains converge slowly and keep a little stretch: no point may be farther from an end than the cable between
	// them (cheap "long range attachments"). Only while there is slack: pulled straight, the chain is simply straight.
	if (FVector::Dist(Start, End) < Length)
	{
		for (int32 i = 1; i < N; ++i)
		{
			for (const TPair<FVector, double>& Anchor : { TPair<FVector, double>(Start, i * Segment), TPair<FVector, double>(End, (N - i) * Segment) })
			{
				const FVector Offset = Predicted[i] - Anchor.Key;
				const double Dist = Offset.Size();
				if (Dist > Anchor.Value && Dist > 1.0e-4)
				{
					Predicted[i] = Anchor.Key + Offset * (Anchor.Value / Dist);
				}
			}
		}
	}

	// 3) It lies on the seabed rather than through it; then the new velocities are what the positions did.
	for (int32 i = 1; i < N; ++i)
	{
		Predicted[i].Z = FMath::Max(Predicted[i].Z, FloorZ[i] + DrawRadius);
		Velocities[i] = (Predicted[i] - Points[i]) / Dt;
		Points[i] = Predicted[i];
	}
	Points[0] = Start;
	Points[N] = End;
}

void UMarineCableComponent::BuildMesh()
{
	const int32 N = Points.Num() - 1;
	if (N < 1)
	{
		return;
	}
	// A smooth line through the simulated points (Catmull-Rom), Subdivide drawn rings per link.
	const int32 Rings = N * Subdivide + 1;
	TArray<FVector> Centre;
	Centre.SetNumUninitialized(Rings);
	for (int32 r = 0; r < Rings; ++r)
	{
		const int32 i = FMath::Min(r / Subdivide, N - 1);
		const double T = double(r - i * Subdivide) / Subdivide;
		const FVector& P0 = Points[FMath::Max(i - 1, 0)];
		const FVector& P1 = Points[i];
		const FVector& P2 = Points[i + 1];
		const FVector& P3 = Points[FMath::Min(i + 2, N)];
		const double T2 = T * T, T3 = T2 * T;
		Centre[r] = 0.5 * ((2.0 * P1) + (P2 - P0) * T + (2.0 * P0 - 5.0 * P1 + 4.0 * P2 - P3) * T2 + (3.0 * P1 - P0 - 3.0 * P2 + P3) * T3);
	}

	const int32 RingVerts = Sides + 1;	// the seam vertex twice, for the texture coordinates
	const bool bNewTopology = !bMeshCreated || MeshVertices.Num() != Rings * RingVerts;
	MeshVertices.SetNumUninitialized(Rings * RingVerts);
	MeshNormals.SetNumUninitialized(Rings * RingVerts);
	MeshUVs.SetNumUninitialized(Rings * RingVerts);
	MeshColors.Init(Color, Rings * RingVerts);

	// Ring frames carried along the line (parallel transport), so the tube doesn't twist where the line turns.
	FVector Normal = FVector::ZeroVector;
	double Along = 0.0;
	for (int32 r = 0; r < Rings; ++r)
	{
		const FVector Tangent = (Centre[FMath::Min(r + 1, Rings - 1)] - Centre[FMath::Max(r - 1, 0)]).GetSafeNormal(UE_SMALL_NUMBER, FVector::UpVector);
		if (r == 0)
		{
			Normal = FVector::CrossProduct(Tangent, FMath::Abs(Tangent.Z) < 0.9 ? FVector::UpVector : FVector::ForwardVector).GetSafeNormal();
		}
		else
		{
			Normal = (Normal - Tangent * FVector::DotProduct(Normal, Tangent)).GetSafeNormal(UE_SMALL_NUMBER, FVector::CrossProduct(Tangent, FVector::ForwardVector).GetSafeNormal());
			Along += FVector::Dist(Centre[r], Centre[r - 1]);
		}
		const FVector Binormal = FVector::CrossProduct(Tangent, Normal);
		for (int32 s = 0; s <= Sides; ++s)
		{
			const double A = 2.0 * PI * s / Sides;
			const FVector Out = Normal * FMath::Cos(A) + Binormal * FMath::Sin(A);
			const int32 Index = r * RingVerts + s;
			MeshVertices[Index] = Centre[r] + Out * DrawRadius;
			MeshNormals[Index] = Out;
			MeshUVs[Index] = FVector2D(double(s) / Sides, Along / 100.0);
		}
	}

	if (bNewTopology)
	{
		MeshTriangles.Reset(N * Subdivide * Sides * 6);
		for (int32 r = 0; r + 1 < Rings; ++r)
		{
			for (int32 s = 0; s < Sides; ++s)
			{
				const int32 A = r * RingVerts + s, B = A + 1, C = A + RingVerts, E = C + 1;
				MeshTriangles.Append({ A, C, B, B, C, E });
			}
		}
		CreateMeshSection(0, MeshVertices, MeshTriangles, MeshNormals, MeshUVs, MeshColors, TArray<FProcMeshTangent>(), false);
		bMeshCreated = true;
	}
	else
	{
		UpdateMeshSection(0, MeshVertices, MeshNormals, MeshUVs, MeshColors, TArray<FProcMeshTangent>());
	}
}
