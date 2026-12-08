// MaritimeSim - builds simple but realistically proportioned vessel meshes in code.

#pragma once

#include "CoreMinimal.h"

/** Shape of a ship hull. All lengths in cm, in the hull's local frame: X forward, Z up, origin at mid-depth. */
struct FHullShape
{
	double Length = 8500.0;			// overall length
	double Beam = 1900.0;			// maximum width
	double Depth = 800.0;			// keel to main deck
	double BowLength = 0.32;		// fraction of the length over which the bow narrows to a point
	double StemRake = 500.0;		// how far the bow tip at the keel sits behind the tip at deck level
	double BilgeRadius = 200.0;		// rounded corner between bottom and side
	double SternKeelRise = 250.0;	// the bottom sweeps up towards the stern (lets water reach the propellers)
	double ForecastleStart = 850.0;	// X where the raised forward deck begins
	double ForecastleHeight = 260.0;
	double BowSheer = 120.0;		// extra rise of the deck right at the bow
	double WaterlineZ = 530.0;		// design waterline, measured from the keel: decides where the paint changes

	FColor BottomPaint = FColor(140, 32, 26);	// red antifouling below the waterline
	FColor BootTopPaint = FColor(22, 22, 22);	// black band at the waterline
	FColor TopsidePaint = FColor(24, 42, 76);	// hull sides above water
	FColor DeckPaint = FColor(70, 82, 74);

	// The hull as formulas. Used both to build the mesh and to place the buoyancy probes, so the visible
	// shape and the floating shape can't drift apart.

	/** Keel height at X: flat, sweeping up over the last 15% towards the stern. */
	double KeelZAt(double X) const;

	/** Main deck height at X: raised forecastle forward, sheer at the bow. */
	double DeckZAt(double X) const;

	/** Half-width of the hull (ignoring the bilge rounding) at X and absolute height Z. */
	double HalfWidthAt(double X, double Z) const;
};

/**
 * Accumulates triangles, normals and per-vertex colors, ready for UProceduralMeshComponent::CreateMeshSection.
 *
 * Colors are stored per vertex and a single material reads them (VertexColor node), so a whole ship is one
 * mesh section and one draw call, with no textures to author. Common for prototypes, debug geometry and
 * stylized assets.
 *
 * Triangles are given with the direction they should face (outward); the builder fixes the vertex order so
 * the front face points that way. Getting the winding wrong is the classic procedural-mesh bug: the faces
 * turn invisible from the outside (back-face culling).
 */
class MARITIMESIM_API FVesselMeshBuilder
{
public:
	TArray<FVector> Vertices;
	TArray<int32> Triangles;
	TArray<FVector> Normals;
	TArray<FColor> Colors;
	TArray<FVector2D> UVs;

	/**
	 * Position is taken BY VALUE on purpose: callers often pass an existing vertex (Vertices[i]) to duplicate it,
	 * and a reference into the array would dangle as soon as Add() grows and reallocates the array.
	 */
	int32 AddVertex(FVector Position, const FColor& Color);

	/** Adds a triangle whose front face points towards Outward. Its normal is added to the three vertices. */
	void AddTriangle(int32 A, int32 B, int32 C, const FVector& Outward);

	/** Adds a box of the given size (cm), centered on the transform's location. */
	void AddBox(const FTransform& Transform, const FVector& Size, const FColor& Color);

	/** Adds a ship hull: smooth sides, flat deck with a raised forecastle, transom stern. */
	void AddHull(const FHullShape& Shape);

	/** Normalizes the accumulated normals (call once, after adding everything). */
	void Finish();

private:
	static double SmoothStep01(double Edge0, double Edge1, double X);
};
