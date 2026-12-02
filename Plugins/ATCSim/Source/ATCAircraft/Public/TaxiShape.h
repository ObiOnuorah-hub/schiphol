#pragma once

#include "CoreMinimal.h"

class USplineComponent;

/** Lines of points made into smooth taxi routes (used by the route builder in the editor and by the game for planned routes). */
namespace ATCTaxiShape
{
	/** Removes points that lie within ToleranceCm of the straight line between their neighbours (Douglas-Peucker). */
	ATCAIRCRAFT_API TArray<FVector> Simplify(const TArray<FVector>& Points, float ToleranceCm);

	/** Replaces sharp corners by arcs of RadiusCm (smaller when the legs are short), sampled every StepCm. */
	ATCAIRCRAFT_API TArray<FVector> RoundCorners(const TArray<FVector>& Points, float RadiusCm, float StepCm = 300.f);

	/**
	 * Resamples the line every metre and smooths it only where it bends tighter than MinRadiusCm (zigzags over gaps in
	 * the paint, corners), until no bend is tighter; end points stay. Simplified again (15 cm) before returning.
	 * bOutReached: false when some bend stays tighter (a turn back on itself between fixed ends).
	 * KeepEndCm: the last stretch of that length is not moved at all (a lineup straight on the runway centreline).
	 */
	ATCAIRCRAFT_API TArray<FVector> SmoothBends(const TArray<FVector>& Points, float MinRadiusCm, bool* bOutReached = nullptr, float KeepEndCm = 0.f);

	/** Puts a line of points into a spline, with tangents that do not loop or bow (see the .cpp). */
	ATCAIRCRAFT_API void SetSplinePoints(USplineComponent* Spline, const TArray<FVector>& Points);
}
