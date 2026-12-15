#pragma once

#include "CoreMinimal.h"

class UTaxiGraphData;
struct FTaxiPlan;

/**
 * The standard taxi routing of Schiphol (AIP Netherlands, EHAM AD 2.20 and the Aerodrome Ground Movement Chart, AIRAC
 * AMDT 03/2026) held against a planned route: where it goes another way than the chart. atc.CheckTaxiRules 1: every planned
 * route in the log; ATC.TaxiRules: the count so far.
 */
namespace ATCTaxiRules
{
	/** The named taxiways of a plan in order, each once per stretch, for example "A4W A S7E". */
	ATCAIRCRAFT_API FString Taxiways(const UTaxiGraphData& Graph, const FTaxiPlan& Plan);

	/**
	 * What in Plan goes against the chart (empty: nothing). Stand: its ref (for example B15), for the stands with their
	 * own way in. bArrival: a landing taxiing in (the way in to a stand counts), else a departure.
	 */
	ATCAIRCRAFT_API TArray<FString> Check(const UTaxiGraphData& Graph, const FTaxiPlan& Plan, const FString& Stand, float WingspanM, bool bArrival);

	/**
	 * The taxiway an arrival must take into the apron of Stand (its ref, for example G4) by the chart (note 7: B15-B35 A4W,
	 * C6-C14 A4E, E24 over 65 m A12, G3-G9 and H1-H7 A19E or A19C, G71-G79 A19W or A19C); None: any.
	 */
	ATCAIRCRAFT_API FName WayInTo(const FString& Stand, float WingspanM);

	/** Another way into the same apron as WayIn (for G and H also A17): the planner keeps off it. */
	ATCAIRCRAFT_API bool IsOtherWayIn(FName Taxiway, FName WayIn);

	/** With atc.CheckTaxiRules on: checks the plan of a new route (its tag gives the stand) and counts and logs it. */
	ATCAIRCRAFT_API void Note(const UTaxiGraphData& Graph, const FTaxiPlan& Plan, const FString& RouteTag, float WingspanM, bool bArrival);
}
