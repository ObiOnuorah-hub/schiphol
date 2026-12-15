#include "TaxiRules.h"
#include "ATCUnits.h"
#include "TaxiGraphData.h"
#include "TaxiPlanner.h"
#include "Algo/Find.h"
#include "HAL/IConsoleManager.h"

namespace
{
	TAutoConsoleVariable<int32> CVarTaxiRules(TEXT("atc.CheckTaxiRules"), 0,
		TEXT("1: every planned taxi route checked against the standard taxi routing of the Schiphol ground movement chart, in the log (ATC.TaxiRules: the count)"));

	/** The count since the start (ATC.TaxiRules). */
	struct FTaxiRuleCount
	{
		int32 Departures = 0, Arrivals = 0, DeparturesOk = 0, ArrivalsOk = 0;
		TMap<FString, int32> Breaks;
	};
	FTaxiRuleCount RuleCount;

	/** No runway entry here (GMC: E1 from A, A8 and B; G3 from G; N9 from A and B; W6 from A, B and D). */
	const TCHAR* const NoEntry[] = { TEXT("E1"), TEXT("G3"), TEXT("N9"), TEXT("W6") };
}

namespace ATCTaxiRules
{
	FName WayInTo(const FString& Stand, float WingspanM)
	{
		const TCHAR Pier = Stand.IsEmpty() ? TEXT(' ') : Stand[0];
		const int32 Number = Stand.Len() > 1 ? FCString::Atoi(*Stand.Mid(1)) : 0;
		const bool bSmall = WingspanM > 0.f && WingspanM <= 36.f;
		if (Pier == TEXT('B') && Number >= 15 && Number <= 35)
		{
			return FName(TEXT("A4W"));
		}
		if (Pier == TEXT('C') && Number >= 6 && Number <= 14)
		{
			return FName(TEXT("A4E"));
		}
		if (Pier == TEXT('E') && Number == 24 && WingspanM > 65.f)
		{
			return FName(TEXT("A12"));
		}
		if ((Pier == TEXT('G') && Number >= 3 && Number <= 9) || (Pier == TEXT('H') && Number >= 1 && Number <= 7))
		{
			return FName(bSmall || Pier == TEXT('H') ? TEXT("A19E") : TEXT("A19C"));
		}
		if (Pier == TEXT('G') && Number >= 71 && Number <= 79)
		{
			return bSmall ? FName(TEXT("A19W")) : Number >= 73 ? FName(TEXT("A19C")) : FName();
		}
		return FName();
	}

	bool IsOtherWayIn(FName Taxiway, FName WayIn)
	{
		static const FName Ways[][4] = { { TEXT("A4W"), TEXT("A4E") }, { TEXT("A19E"), TEXT("A19C"), TEXT("A19W"), TEXT("A17") } };
		if (Taxiway.IsNone() || WayIn.IsNone() || Taxiway == WayIn)
		{
			return false;
		}
		for (const FName (&Group)[4] : Ways)
		{
			if (Algo::Find(Group, WayIn) && Algo::Find(Group, Taxiway))
			{
				return true;
			}
		}
		return false;
	}

	FString Taxiways(const UTaxiGraphData& Graph, const FTaxiPlan& Plan)
	{
		FString Out;
		FName Last;
		for (const int32 Edge : Plan.Edges)
		{
			const FName Name = Graph.Edges[Edge].Taxiway;
			if (!Name.IsNone() && Name != Last)
			{
				Out += (Out.IsEmpty() ? TEXT("") : TEXT(" ")) + Name.ToString();
				Last = Name;
			}
		}
		return Out;
	}

	TArray<FString> Check(const UTaxiGraphData& Graph, const FTaxiPlan& Plan, const FString& Stand, float WingspanM, bool bArrival)
	{
		TArray<FString> Breaks;
		const int32 Count = Plan.Edges.Num();
		auto NameOf = [&](int32 Index) { return Graph.Edges[Plan.Edges[Index]].Taxiway; };

		// 1. One way on A and B (the GMC's standard routing: A round the terminal clockwise, B the other way round). Not our own
		// keep right on the other dual taxiways: that is no rule of the chart
		TMap<FName, float> Against;
		float TooWideM = 0.f;
		for (int32 Index = 0; Index < Count; ++Index)
		{
			const FTaxiGraphEdge& Edge = Graph.Edges[Plan.Edges[Index]];
			if (Edge.IsOneWay() && Edge.IsAgainst(Plan.Reverse[Index]))
			{
				Against.FindOrAdd(Edge.Taxiway.IsNone() ? FName(TEXT("?")) : Edge.Taxiway) += Edge.LengthCm / ATCUnits::MetersToCm;
			}
			const float MaxSpan = UTaxiGraphData::MaxWingspanM(Edge.WidthM);
			if (WingspanM > 0.f && MaxSpan > 0.f && WingspanM > MaxSpan)
			{
				TooWideM += Edge.LengthCm / ATCUnits::MetersToCm;
			}
		}
		for (const TPair<FName, float>& Each : Against)
		{
			if (Each.Value >= 50.f)
			{
				Breaks.Add(FString::Printf(TEXT("against the one-way direction of %s (%.0f m)"), *Each.Key.ToString(), Each.Value));
			}
		}
		if (TooWideM >= 50.f)
		{
			Breaks.Add(FString::Printf(TEXT("wider than the taxiway (%.0f m)"), TooWideM));
		}

		// 2. No runway entry at E1, G3, N9 and W6
		for (int32 Index = 0; Index < Count; ++Index)
		{
			const FName Name = NameOf(Index);
			if (Name.IsNone() || !Algo::FindByPredicate(NoEntry, [&Name](const TCHAR* Each) { return Name == FName(Each); }))
			{
				continue;
			}
			for (int32 Next = Index; Next < Count && (NameOf(Next) == Name || NameOf(Next).IsNone()); ++Next)
			{
				const FTaxiGraphNode& Node = Graph.Nodes[Graph.ToNode(Plan.Edges[Next], Plan.Reverse[Next])];
				if (Node.bOnRunway)
				{
					Breaks.Add(FString::Printf(TEXT("onto runway %s at %s (no entry)"), *Node.Runway.ToString(), *Name.ToString()));
					break;
				}
			}
		}

		// 3. S7W only for crossing 06/24 (on to S8); 4. no turning at A28 from A to B or back
		const FString Ways = TEXT(" ") + Taxiways(Graph, Plan) + TEXT(" ");
		if (Ways.Contains(TEXT(" S7W ")) && !Ways.Contains(TEXT(" S7W S8 ")) && !Ways.Contains(TEXT(" S8 S7W ")))
		{
			Breaks.Add(TEXT("S7W without crossing 06/24 to S8 (S7W: crossing only)"));
		}
		if (Ways.Contains(TEXT(" A A28 B ")) || Ways.Contains(TEXT(" B A28 A ")))
		{
			Breaks.Add(TEXT("turning at A28 between A and B"));
		}

		// 5. The way in to the stands with their own (GMC note 7)
		const FName WayIn = bArrival ? WayInTo(Stand, WingspanM) : FName();
		if (!WayIn.IsNone() && !Ways.Contains(TEXT(" ") + WayIn.ToString() + TEXT(" ")))
		{
			Breaks.Add(FString::Printf(TEXT("to %s not via %s"), *Stand, *WayIn.ToString()));
		}
		return Breaks;
	}

	void Note(const UTaxiGraphData& Graph, const FTaxiPlan& Plan, const FString& RouteTag, float WingspanM, bool bArrival)
	{
		if (CVarTaxiRules.GetValueOnGameThread() <= 0 || !Plan.IsValid())
		{
			return;
		}
		TArray<FString> Parts;
		RouteTag.ParseIntoArray(Parts, TEXT("."));
		const FString Stand = Parts.Num() > 2 ? Parts[2] : FString();
		const TArray<FString> Breaks = Check(Graph, Plan, Stand, WingspanM, bArrival);
		(bArrival ? RuleCount.Arrivals : RuleCount.Departures)++;
		(bArrival ? RuleCount.ArrivalsOk : RuleCount.DeparturesOk) += Breaks.IsEmpty() ? 1 : 0;
		for (const FString& Break : Breaks)
		{
			// Counted by kind: the text up to its brackets
			int32 Cut = INDEX_NONE;
			const FString Kind = Break.FindChar(TEXT('('), Cut) ? Break.Left(Cut).TrimEnd() : Break;
			RuleCount.Breaks.FindOrAdd((bArrival ? TEXT("ARR ") : TEXT("DEP ")) + Kind)++;
		}
		UE_LOG(LogATC, Display, TEXT("TaxiRules %s %s (%.0f m span) %.0f m: %s | %s"), bArrival ? TEXT("ARR") : TEXT("DEP"), *RouteTag, WingspanM,
			Plan.LengthCm / ATCUnits::MetersToCm, *Taxiways(Graph, Plan), Breaks.IsEmpty() ? TEXT("ok") : *FString::Join(Breaks, TEXT("; ")));
	}

	FAutoConsoleCommand TaxiRulesCommand(TEXT("ATC.TaxiRules"),
		TEXT("ATC.TaxiRules [reset]: how many planned taxi routes kept to the standard taxi routing of the Schiphol GMC (atc.CheckTaxiRules 1 counts them)"),
		FConsoleCommandWithArgsDelegate::CreateLambda([](const TArray<FString>& Args)
		{
			if (Args.Contains(TEXT("reset")))
			{
				RuleCount = FTaxiRuleCount();
			}
			UE_LOG(LogATC, Display, TEXT("ATC.TaxiRules: departures %d of %d by the rules, arrivals %d of %d%s"), RuleCount.DeparturesOk, RuleCount.Departures,
				RuleCount.ArrivalsOk, RuleCount.Arrivals, CVarTaxiRules.GetValueOnGameThread() > 0 ? TEXT("") : TEXT(" (atc.CheckTaxiRules 0: not counting)"));
			RuleCount.Breaks.ValueSort([](int32 A, int32 B) { return A > B; });
			for (const TPair<FString, int32>& Each : RuleCount.Breaks)
			{
				UE_LOG(LogATC, Display, TEXT("ATC.TaxiRules:   %4d x %s"), Each.Value, *Each.Key);
			}
		}));
}
