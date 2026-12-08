// MaritimeSim - builds simple but realistically proportioned vessel meshes in code.

#include "Vessels/VesselMeshBuilder.h"

double FVesselMeshBuilder::SmoothStep01(double Edge0, double Edge1, double X)
{
	// Smooth 0 -> 1 transition between two positions (works in either direction).
	const double T = FMath::Clamp((X - Edge0) / (Edge1 - Edge0), 0.0, 1.0);
	return T * T * (3.0 - 2.0 * T);
}

double FHullShape::KeelZAt(double X) const
{
	const double HalfL = Length * 0.5;
	const double T = FMath::Clamp((X - (-HalfL + 0.15 * Length)) / (-0.15 * Length), 0.0, 1.0);
	return -Depth * 0.5 + SternKeelRise * T * T * (3.0 - 2.0 * T);
}

double FHullShape::DeckZAt(double X) const
{
	auto Smooth = [](double E0, double E1, double V)
	{
		const double T = FMath::Clamp((V - E0) / (E1 - E0), 0.0, 1.0);
		return T * T * (3.0 - 2.0 * T);
	};
	const double HalfL = Length * 0.5;
	return Depth * 0.5
		+ ForecastleHeight * Smooth(ForecastleStart - 150.0, ForecastleStart + 150.0, X)
		+ BowSheer * Smooth(HalfL - 0.2 * Length, HalfL, X);
}

double FHullShape::HalfWidthAt(double X, double Z) const
{
	const double HalfL = Length * 0.5;
	const double KeelZ0 = -Depth * 0.5;
	const double Sn = FMath::Clamp((Z - KeelZ0) / (DeckZAt(X) - KeelZ0), 0.0, 1.0);	// 0 = keel, 1 = deck

	// Midship the sides are parallel; in the bow the width falls to zero along a curve that is fine (sharp)
	// low down and fuller near the deck (flare, which throws spray away and keeps the foredeck drier). The
	// bow tip at the keel sits behind the tip at the deck (raked stem).
	double W = Beam * 0.5;
	const double BowStartX = HalfL - BowLength * Length;
	if (X > BowStartX)
	{
		const double TipX = HalfL - StemRake * (1.0 - Sn);
		const double T = FMath::Clamp((X - BowStartX) / FMath::Max(TipX - BowStartX, 1.0), 0.0, 1.0);
		W *= 1.0 - FMath::Pow(T, FMath::Lerp(1.6, 2.8, Sn));
	}

	// Transom stern: slightly narrower low down.
	const double S = FMath::Clamp((X - (-HalfL + 800.0)) / -800.0, 0.0, 1.0);
	W *= FMath::Lerp(1.0, FMath::Lerp(0.8, 1.0, Sn), S * S * (3.0 - 2.0 * S));
	return FMath::Max(W, 0.0);
}

int32 FVesselMeshBuilder::AddVertex(FVector Position, const FColor& Color)
{
	Vertices.Add(Position);
	Normals.Add(FVector::ZeroVector);	// accumulated by AddTriangle, normalized in Finish
	Colors.Add(Color);
	UVs.Add(FVector2D(Position.X, Position.Y) / 1000.0);
	return Vertices.Num() - 1;
}

void FVesselMeshBuilder::AddTriangle(int32 A, int32 B, int32 C, const FVector& Outward)
{
	FVector Cross = FVector::CrossProduct(Vertices[B] - Vertices[A], Vertices[C] - Vertices[A]);

	// Unreal treats a triangle as front-facing when this cross product points AWAY from the side it is seen
	// from (left-handed coordinates + clockwise winding). Flip the order if needed so the front faces Outward.
	if ((Cross | Outward) > 0.0)
	{
		Swap(B, C);
		Cross = -Cross;
	}
	Triangles.Append({ A, B, C });

	// Adding the (area-weighted) face normal to each corner and normalizing at the end gives smooth shading
	// where vertices are shared (hull sides) and flat shading where they aren't (box faces).
	const FVector FaceNormal = -Cross;
	Normals[A] += FaceNormal;
	Normals[B] += FaceNormal;
	Normals[C] += FaceNormal;
}

void FVesselMeshBuilder::AddBox(const FTransform& Transform, const FVector& Size, const FColor& Color)
{
	const FVector Half = Size * 0.5;
	const FVector Axes[3] = { FVector::XAxisVector, FVector::YAxisVector, FVector::ZAxisVector };

	// Six faces, each with its own four vertices so the edges stay sharp.
	for (int32 Axis = 0; Axis < 3; ++Axis)
	{
		for (const double Sign : { 1.0, -1.0 })
		{
			const int32 UAxis = (Axis + 1) % 3;
			const int32 VAxis = (Axis + 2) % 3;
			const FVector Center = Axes[Axis] * Sign * Half[Axis];
			const FVector DU = Axes[UAxis] * Half[UAxis];
			const FVector DV = Axes[VAxis] * Half[VAxis];
			const FVector Outward = Transform.TransformVectorNoScale(Axes[Axis] * Sign);

			const int32 I0 = AddVertex(Transform.TransformPosition(Center + DU + DV), Color);
			const int32 I1 = AddVertex(Transform.TransformPosition(Center + DU - DV), Color);
			const int32 I2 = AddVertex(Transform.TransformPosition(Center - DU - DV), Color);
			const int32 I3 = AddVertex(Transform.TransformPosition(Center - DU + DV), Color);
			AddTriangle(I0, I1, I2, Outward);
			AddTriangle(I0, I2, I3, Outward);
		}
	}
}

void FVesselMeshBuilder::AddHull(const FHullShape& S)
{
	const double HalfL = S.Length * 0.5;
	const double KeelZ0 = -S.Depth * 0.5;
	const double WaterZ = KeelZ0 + S.WaterlineZ;

	auto KeelZ = [&S](double X) { return S.KeelZAt(X); };
	auto DeckZ = [&S](double X) { return S.DeckZAt(X); };
	// Paint changes with height: antifouling under water, black boot-top band, topside color above.
	auto PaintAt = [&](double Z)
	{
		return Z < WaterZ - 1.0 ? S.BottomPaint : (Z <= WaterZ + 37.0 ? S.BootTopPaint : S.TopsidePaint);
	};

	// --- Cross-sections ("stations", as naval architects call them) -------------------------------------------
	// Each station is a curve from the keel up to the deck: bilge arc, then the side. Every station has the same
	// number of points, so neighbouring stations can be joined with quads. Extra levels right at the waterline
	// keep the paint lines sharp.
	constexpr int32 NumStations = 72;
	constexpr int32 BilgeSteps = 4;

	TArray<TArray<int32>> Starboard, Port;
	TArray<int32> Centerline;
	TArray<double> StationX, StationKeel, StationDeck;

	for (int32 i = 0; i < NumStations; ++i)
	{
		const double X = -HalfL + S.Length * double(i) / (NumStations - 1);
		const double Keel = KeelZ(X);
		const double Deck = DeckZ(X);
		const double BottomHalfWidth = S.HalfWidthAt(X, KeelZ0);
		const double R = FMath::Min(S.BilgeRadius, BottomHalfWidth * 0.9);

		// Heights (absolute Z) and widths of the points of this station.
		TArray<FVector2D> Points;	// (half-width, z)
		for (int32 k = 0; k <= BilgeSteps; ++k)
		{
			const double Angle = HALF_PI * k / BilgeSteps;
			const double Z = Keel + R * (1.0 - FMath::Cos(Angle));
			const double W = S.HalfWidthAt(X, Z) - R + R * FMath::Sin(Angle);
			Points.Add(FVector2D(FMath::Max(W, 0.0), Z));
		}
		const double SideStart = Keel + R;
		TArray<double> SideZ;
		for (int32 k = 1; k <= 3; ++k) { SideZ.Add(FMath::Lerp(SideStart, WaterZ - 25.0, k / 3.0)); }
		SideZ.Append({ WaterZ, WaterZ + 35.0, WaterZ + 40.0 });
		for (int32 k = 1; k <= 5; ++k) { SideZ.Add(FMath::Lerp(WaterZ + 40.0, Deck, k / 5.0)); }
		for (const double Z : SideZ)
		{
			Points.Add(FVector2D(S.HalfWidthAt(X, Z), Z));
		}

		TArray<int32>& Stb = Starboard.AddDefaulted_GetRef();
		TArray<int32>& Prt = Port.AddDefaulted_GetRef();
		for (const FVector2D& P : Points)
		{
			Stb.Add(AddVertex(FVector(X, P.X, P.Y), PaintAt(P.Y)));
			Prt.Add(AddVertex(FVector(X, -P.X, P.Y), PaintAt(P.Y)));
		}
		Centerline.Add(AddVertex(FVector(X, 0.0, Keel), S.BottomPaint));
		StationX.Add(X);
		StationKeel.Add(Keel);
		StationDeck.Add(Deck);
	}

	const int32 NumLevels = Starboard[0].Num();

	// --- Skin: join neighbouring stations ---------------------------------------------------------------------
	for (int32 i = 0; i < NumStations - 1; ++i)
	{
		const double MidZ = 0.5 * (StationKeel[i] + StationDeck[i]);
		for (int32 j = 0; j < NumLevels - 1; ++j)
		{
			for (int32 Side = 0; Side < 2; ++Side)
			{
				const TArray<TArray<int32>>& Grid = Side == 0 ? Starboard : Port;
				const int32 A = Grid[i][j], B = Grid[i + 1][j], C = Grid[i + 1][j + 1], D = Grid[i][j + 1];
				// Outward = away from the hull's centerline, in the cross-section plane.
				const FVector Centroid = (Vertices[A] + Vertices[B] + Vertices[C] + Vertices[D]) * 0.25;
				FVector Outward(0.0, Centroid.Y, Centroid.Z - MidZ);
				if (FMath::Abs(Centroid.Y) < 1.0)
				{
					Outward = FVector(0.0, Side == 0 ? 1.0 : -1.0, 0.0);
				}
				AddTriangle(A, B, C, Outward);
				AddTriangle(A, C, D, Outward);
			}
		}

		// Flat bottom strip between the centerline and the start of the bilge, both sides.
		for (int32 Side = 0; Side < 2; ++Side)
		{
			const TArray<TArray<int32>>& Grid = Side == 0 ? Starboard : Port;
			AddTriangle(Centerline[i], Centerline[i + 1], Grid[i + 1][0], -FVector::UpVector);
			AddTriangle(Centerline[i], Grid[i + 1][0], Grid[i][0], -FVector::UpVector);
		}
	}

	// --- Deck: separate vertices so the deck edge stays sharp and gets its own paint ---------------------------
	for (int32 i = 0; i < NumStations - 1; ++i)
	{
		const FVector S0 = Vertices[Starboard[i].Last()], S1 = Vertices[Starboard[i + 1].Last()];
		const FVector P0 = Vertices[Port[i].Last()], P1 = Vertices[Port[i + 1].Last()];
		const int32 A = AddVertex(P0, S.DeckPaint), B = AddVertex(S0, S.DeckPaint);
		const int32 C = AddVertex(S1, S.DeckPaint), D = AddVertex(P1, S.DeckPaint);
		AddTriangle(A, B, C, FVector::UpVector);
		AddTriangle(A, C, D, FVector::UpVector);
	}

	// --- Transom: the flat stern plate, closing station 0 ----------------------------------------------------
	{
		const FVector Back = -FVector::ForwardVector;
		TArray<int32> TS, TP;
		for (int32 j = 0; j < NumLevels; ++j)
		{
			const FVector PS = Vertices[Starboard[0][j]];
			const FVector PP = Vertices[Port[0][j]];
			TS.Add(AddVertex(PS, PaintAt(PS.Z)));
			TP.Add(AddVertex(PP, PaintAt(PP.Z)));
		}
		const int32 TC = AddVertex(Vertices[Centerline[0]], S.BottomPaint);
		AddTriangle(TC, TS[0], TP[0], Back);
		for (int32 j = 0; j < NumLevels - 1; ++j)
		{
			AddTriangle(TS[j], TS[j + 1], TP[j + 1], Back);
			AddTriangle(TS[j], TP[j + 1], TP[j], Back);
		}
	}
}

void FVesselMeshBuilder::Finish()
{
	for (FVector& N : Normals)
	{
		N = N.GetSafeNormal(UE_SMALL_NUMBER, FVector::UpVector);
	}
}
