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

	/**
	 * Smoothing for one aircraft type (Phase 2 B9): no bend tighter than PreferredCm (the type's normal taxi turn) where
	 * that keeps the line within 4 m of where it was; else no tighter than LeastCm (its steering limit, at least 21 m).
	 * OutRadiusCm: which of the two it used.
	 */
	ATCAIRCRAFT_API TArray<FVector> SmoothForType(const TArray<FVector>& Points, float PreferredCm, float LeastCm, bool* bOutReached = nullptr, float KeepEndCm = 0.f,
		float* OutRadiusCm = nullptr);

	/** How far (cm, sideways) the furthest point of To lies from the line From. */
	ATCAIRCRAFT_API float MaxShiftCm(const TArray<FVector>& From, const TArray<FVector>& To);

	/** Extra points on long segments next to short ones, so the spacing changes at most 2 times from one segment to the next (same line). */
	ATCAIRCRAFT_API TArray<FVector> GradeSpacing(const TArray<FVector>& Points);

	/** Tightest bend (radius, cm) of a spline between FromCm and ToCm, measured over chords of ChordCm (OutAtCm: where). */
	ATCAIRCRAFT_API float TightestBendCm(const USplineComponent* Spline, float FromCm, float ToCm, float ChordCm = 100.f, float* OutAtCm = nullptr);

	/** Puts a line of points into a spline, with tangents that do not loop or bow (see the .cpp). */
	ATCAIRCRAFT_API void SetSplinePoints(USplineComponent* Spline, const TArray<FVector>& Points);
}
