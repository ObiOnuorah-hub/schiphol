#include "TaxiShape.h"
#include "Components/SplineComponent.h"
#include "Algo/Reverse.h"

namespace ATCTaxiShape
{
	TArray<FVector> RoundCorners(const TArray<FVector>& Points, float RadiusCm, float StepCm)
	{
		if (Points.Num() < 3)
		{
			return Points;
		}
		TArray<FVector> Result = { Points[0] };
		for (int32 Index = 1; Index < Points.Num() - 1; ++Index)
		{
			const FVector& P = Points[Index];
			const FVector In = (P - Points[Index - 1]).GetSafeNormal2D();
			const FVector Out = (Points[Index + 1] - P).GetSafeNormal2D();
			const float Turn = FMath::Acos(FMath::Clamp(FVector::DotProduct(In, Out), -1.f, 1.f));
			if (Turn < FMath::DegreesToRadians(8.f))
			{
				Result.Add(P);
				continue;
			}
			// Tangent length for this radius, limited to half of each leg so neighbouring arcs do not overlap
			const float LegIn = FVector::Dist2D(P, Points[Index - 1]);
			const float LegOut = FVector::Dist2D(P, Points[Index + 1]);
			const float Tangent = FMath::Min3(RadiusCm * FMath::Tan(Turn * 0.5f), LegIn * 0.5f, LegOut * 0.5f);
			const FVector A = P - In * Tangent;
			const FVector B = P + Out * Tangent;
			// Quadratic Bezier A-P-B: close to a circular arc and always tangent to both legs
			const int32 Steps = FMath::Clamp(FMath::CeilToInt(Tangent * Turn / StepCm), 2, 24);
			for (int32 Step = 0; Step <= Steps; ++Step)
			{
				const float T = float(Step) / Steps;
				Result.Add(FMath::Lerp(FMath::Lerp(A, P, T), FMath::Lerp(P, B, T), T));
			}
		}
		Result.Add(Points.Last());
		return Result;
	}

	TArray<FVector> SmoothBends(const TArray<FVector>& Points, float MinRadiusCm, bool* bOutReached, float KeepEndCm)
	{
		// Every metre along the line
		const float StepCm = 100.f;
		TArray<FVector> P;
		if (bOutReached)
		{
			*bOutReached = true;
		}
		if (Points.Num() < 3)
		{
			return Points;
		}
		P.Add(Points[0]);
		float Next = StepCm;   // distance along the current leg of the next sample
		for (int32 Index = 1; Index < Points.Num(); ++Index)
		{
			const FVector A = Points[Index - 1];
			const FVector B = Points[Index];
			const float Length = FVector::Dist(A, B);
			while (Next <= Length)
			{
				P.Add(FMath::Lerp(A, B, Next / Length));
				Next += StepCm;
			}
			Next -= Length;
		}
		if (FVector::Dist(P.Last(), Points.Last()) < StepCm * 0.3f)
		{
			P.Last() = Points.Last();
		}
		else
		{
			P.Add(Points.Last());
		}

		// Where the line bends tighter than MinRadiusCm (over 3 m chords), pull the points there towards their
		// neighbours until it does not: a zigzag over a gap in the paint becomes one smooth line, a corner a curve.
		// Bends that are wide enough are left alone, so the line stays on the paint everywhere else
		const int32 K = 3;
		const int32 Num = P.Num();
		if (Num < 2 * K + 3)
		{
			return Points;
		}
		// The last point that may move (one sample per metre, the kept stretch at the end stays exactly where it is)
		const int32 LastFree = FMath::Min(Num - 3, Num - 2 - FMath::CeilToInt(KeepEndCm / StepCm));
		auto Radius = [&P, K](int32 I)
		{
			const FVector2D A(P[I - K]), B(P[I]), C(P[I + K]);
			const double Cross = FMath::Abs((B - A) ^ (C - A));
			return Cross < 1e-3 ? TNumericLimits<double>::Max() : (B - A).Size() * (C - B).Size() * (C - A).Size() / (2.0 * Cross);
		};
		// One bend at a time (a corner needs a few thousand passes to spread over 40 m; the rest of the line not).
		// Phase 3: at most 5 million point visits in all (about a tenth of a second). A bend that never gets wide enough (its
		// neighbours fixed) took 20 rounds of 20,000 passes: 16-22 s in one frame for wide-bodies from the 06 exit at 1605 m
		// to S61-S67 (CheckPlanned, 22-12-2026). A corner that does get smooth needs about 100,000 visits; one that has not by
		// the budget is left as it is (bOutReached false: CanTaxi decides)
		int64 Budget = 5000000;
		for (int32 Round = 0; Round < 20 && Budget > 0; ++Round)
		{
			TArray<TPair<int32, int32>> Regions;
			for (int32 I = K; I < Num - K; ++I)
			{
				if (Radius(I) < MinRadiusCm)
				{
					if (Regions.Num() > 0 && I - Regions.Last().Value <= 4 * K)
					{
						Regions.Last().Value = I;
					}
					else
					{
						Regions.Add({ I, I });
					}
				}
			}
			if (Regions.IsEmpty())
			{
				break;
			}
			for (const TPair<int32, int32>& Region : Regions)
			{
				int32 Low = FMath::Max(K, Region.Key - 2 * K);
				int32 High = FMath::Min(Num - K - 1, Region.Value + 2 * K);
				for (int32 Pass = 0; Pass < 20000 && Low <= High && Budget > 0; ++Pass)
				{
					Budget -= High - Low + 1;
					int32 NewLow = Num, NewHigh = -1;
					for (int32 I = Low; I <= High; ++I)
					{
						// The two end points stay where they are; a bend in the kept stretch is left as it is (no passes spent on it)
						const int32 FirstJ = FMath::Max(2, I - K);
						const int32 LastJ = FMath::Min(LastFree, I + K);
						if (FirstJ > LastJ || Radius(I) >= MinRadiusCm)
						{
							continue;
						}
						for (int32 J = FirstJ; J <= LastJ; ++J)
						{
							P[J] = FMath::Lerp(P[J], (P[J - 1] + P[J + 1]) * 0.5, 0.5);
						}
						NewLow = FMath::Min(NewLow, I);
						NewHigh = FMath::Max(NewHigh, I);
					}
					Low = FMath::Max(K, NewLow - 2 * K);
					High = FMath::Min(Num - K - 1, NewHigh + 2 * K);
				}
			}
		}
		if (bOutReached)
		{
			// 5 % slack: the last passes only creep towards the limit
			for (int32 I = K; I < Num - K; ++I)
			{
				if (Radius(I) < MinRadiusCm * 0.95f)
				{
					*bOutReached = false;
					break;
				}
			}
		}
		// 15 cm: on a 21 m bend a point every 8 m, half as many as at 5 cm (lighter splines, same line)
		return Simplify(P, 15.f);
	}

	TArray<FVector> Simplify(const TArray<FVector>& Points, float ToleranceCm)
	{
		if (Points.Num() < 3)
		{
			return Points;
		}
		TArray<bool> Keep;
		Keep.Init(false, Points.Num());
		Keep[0] = Keep.Last() = true;

		TArray<TPair<int32, int32>> Stack = { { 0, Points.Num() - 1 } };
		while (Stack.Num() > 0)
		{
			const TPair<int32, int32> Span = Stack.Pop();
			float Worst = 0.f;
			int32 WorstIndex = INDEX_NONE;
			for (int32 Index = Span.Key + 1; Index < Span.Value; ++Index)
			{
				const float Distance = FMath::PointDistToSegment(Points[Index], Points[Span.Key], Points[Span.Value]);
				if (Distance > Worst)
				{
					Worst = Distance;
					WorstIndex = Index;
				}
			}
			if (WorstIndex != INDEX_NONE && Worst > ToleranceCm)
			{
				Keep[WorstIndex] = true;
				Stack.Add({ Span.Key, WorstIndex });
				Stack.Add({ WorstIndex, Span.Value });
			}
		}

		TArray<FVector> Result;
		for (int32 Index = 0; Index < Points.Num(); ++Index)
		{
			if (Keep[Index])
			{
				Result.Add(Points[Index]);
			}
		}
		return Result;
	}

	TArray<FVector> GradeSpacing(const TArray<FVector>& Points)
	{
		if (Points.Num() < 3)
		{
			return Points;
		}
		TArray<FVector> Result = { Points[0] };
		for (int32 Index = 1; Index < Points.Num(); ++Index)
		{
			const FVector A = Points[Index - 1];
			const FVector B = Points[Index];
			const double Length = FVector::Dist(A, B);
			const double Before = Index >= 2 ? FVector::Dist(Points[Index - 2], A) : Length;
			const double After = Index + 1 < Points.Num() ? FVector::Dist(B, Points[Index + 1]) : Length;
			TArray<double> Cuts;   // distances from A
			for (double Step = 2.0 * Before; Before >= 50.0 && Step < 0.5 * Length; Step *= 2.0)
			{
				Cuts.Add(Step);
			}
			TArray<double> FromEnd;
			for (double Step = 2.0 * After; After >= 50.0 && Step < 0.5 * Length; Step *= 2.0)
			{
				FromEnd.Add(Length - Step);
			}
			Algo::Reverse(FromEnd);
			Cuts.Append(FromEnd);
			Cuts.Sort();
			double Last = 0.0;
			for (const double Cut : Cuts)
			{
				if (Cut - Last > 20.0 && Length - Cut > 20.0)
				{
					Result.Add(FMath::Lerp(A, B, Cut / Length));
					Last = Cut;
				}
			}
			Result.Add(B);
		}
		return Result;
	}

	float TightestBendCm(const USplineComponent* Spline, float FromCm, float ToCm, float ChordCm, float* OutAtCm)
	{
		if (!Spline)
		{
			return BIG_NUMBER;
		}
		auto At = [Spline](float Distance) { return FVector2D(Spline->GetLocationAtDistanceAlongSpline(Distance, ESplineCoordinateSpace::World)); };
		const float Length = Spline->GetSplineLength();
		float Tightest = BIG_NUMBER;
		for (float Distance = FMath::Max(FromCm, ChordCm); Distance <= FMath::Min(ToCm, Length - ChordCm); Distance += 0.5f * ChordCm)
		{
			const FVector2D In = At(Distance) - At(Distance - ChordCm);
			const FVector2D Out = At(Distance + ChordCm) - At(Distance);
			const double Turn = FMath::Abs(FMath::Atan2(FVector2D::CrossProduct(In, Out), FVector2D::DotProduct(In, Out)));
			const float Radius = Turn > 1e-6 ? float(0.5 * (In.Size() + Out.Size()) / Turn) : BIG_NUMBER;
			if (Radius < Tightest)
			{
				Tightest = Radius;
				if (OutAtCm)
				{
					*OutAtCm = Distance;
				}
			}
		}
		return Tightest;
	}

	float MaxShiftCm(const TArray<FVector>& From, const TArray<FVector>& To)
	{
		float Worst = 0.f;
		for (const FVector& Point : To)
		{
			float Best = BIG_NUMBER;
			for (int32 Index = 1; Index < From.Num(); ++Index)
			{
				Best = FMath::Min(Best, float(FMath::PointDistToSegment(FVector(Point.X, Point.Y, 0.0), FVector(From[Index - 1].X, From[Index - 1].Y, 0.0),
					FVector(From[Index].X, From[Index].Y, 0.0))));
			}
			Worst = FMath::Max(Worst, Best);
		}
		return Worst;
	}

	TArray<FVector> SmoothForType(const TArray<FVector>& Points, float PreferredCm, float LeastCm, bool* bOutReached, float KeepEndCm, float* OutRadiusCm)
	{
		// The bend the type taxies normally; where that needs more than 4 m off the line (no room on the taxiway), the
		// tightest it can follow (its steering limit), at least the 21 m the routes always had
		const float Least = FMath::Max(LeastCm, 2100.f);
		bool bPreferred = false;
		if (PreferredCm > Least + 50.f)
		{
			TArray<FVector> Shape = SmoothBends(Points, PreferredCm, &bPreferred, KeepEndCm);
			if (bPreferred && MaxShiftCm(Points, Shape) <= 400.f)
			{
				if (bOutReached)
				{
					*bOutReached = true;
				}
				if (OutRadiusCm)
				{
					*OutRadiusCm = PreferredCm;
				}
				return Shape;
			}
		}
		if (OutRadiusCm)
		{
			*OutRadiusCm = Least;
		}
		return SmoothBends(Points, Least, bOutReached, KeepEndCm);
	}

	void SetSplinePoints(USplineComponent* Spline, const TArray<FVector>& Points)
	{
		Spline->ClearSplinePoints(false);
		TArray<FVector> Clean;
		for (const FVector& Point : Points)
		{
			if (Clean.IsEmpty() || FVector::Dist(Clean.Last(), Point) > 20.f)
			{
				Clean.Add(Point);
			}
		}
		// Spacing that changes gradually (Phase 2 B9): where a long straight meets the short steps of a curve, extra points
		// on the straight (2, 4, 8 ... times the curve's step back from it). The line is the same, but no tangent has to
		// turn a whole curve step within one short segment next to a long one (that made bends of 7 to 19 m in the spline
		// where the line itself bent no tighter than 21 m)
		Clean = GradeSpacing(Clean);
		for (const FVector& Point : Clean)
		{
			Spline->AddSplinePoint(Point, ESplineCoordinateSpace::World, false);
		}
		// Tangents along the line from the point before to the point after (the longer segment counts the most), no
		// longer than the shorter of the two segments (and 50 m). Where a straight meets the short steps of a curve the
		// tangent stays the straight's: the straight stays straight and the curve takes the turn. Along the bisector the
		// last metre of the straight turned half a step at once (a bend of 5 to 15 m there).
		// Automatic (CurveClamped) tangents take half the distance between the neighbours: after a 300 m straight that
		// is a 150 m tangent on a 3 m arc step, and the spline loops there. A tangent as long as an 800 m straight, a
		// degree off its direction, bows that straight 10 m out to the side
		for (int32 Index = 0; Index < Clean.Num(); ++Index)
		{
			const FVector In = Index > 0 ? Clean[Index] - Clean[Index - 1] : FVector::ZeroVector;
			const FVector Out = Index < Clean.Num() - 1 ? Clean[Index + 1] - Clean[Index] : FVector::ZeroVector;
			const FVector Direction = (In + Out).GetSafeNormal();
			const double Length = FMath::Min3(Index > 0 ? In.Size() : Out.Size(), Index < Clean.Num() - 1 ? Out.Size() : In.Size(), 5000.0);
			Spline->SetTangentsAtSplinePoint(Index, Direction * Length, Direction * Length, ESplineCoordinateSpace::World, false);
		}
		Spline->UpdateSpline();
	}
}
