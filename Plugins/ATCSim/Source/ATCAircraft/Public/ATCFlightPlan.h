#pragma once

#include "CoreMinimal.h"

class UAircraftTypeData;

/** Part of the world a flight goes to: the direction it leaves Schiphol in follows from it. */
enum class EATCRegion : uint8 { Europe, NorthAmerica, SouthAmerica, MiddleEast, India, EastAsia, SouthEastAsia, Africa };

/** Where a flight goes. */
struct ATCAIRCRAFT_API FATCDestination
{
	FString Code;
	FString City;
	EATCRegion Region = EATCRegion::Europe;
	/** Great-circle course from Schiphol (degrees true): the shortest way. */
	float CourseDeg = 0.f;
	/** The course it leaves on: the great circle, kept inside the directions its region is flown in. */
	float OutboundDeg = 0.f;

	bool IsIntercontinental() const { return Region != EATCRegion::Europe; }
};

/** A piece of a departure: once HeightM high and FromM flown since the lift-off, turn to TrackDeg (true). */
struct FATCDepartureLeg
{
	float HeightM = 150.f;
	float FromM = 0.f;
	float TrackDeg = 0.f;
	/** -1 left, 1 right, 0 the shortest way. */
	int32 Turn = 0;
	float BankDeg = 20.f;
};

/** The departure one flight flies. */
struct ATCAIRCRAFT_API FATCDeparture
{
	/** Exit point of the Schiphol area in that direction (BERGI, ANDIK ...). The position is by direction, not from the chart. */
	FString Exit;
	float OutboundDeg = 0.f;
	/** The spreading of traffic: another departure than the one straight to the destination (30 %). */
	bool bAlternative = false;
	TArray<FATCDepartureLeg> Legs;
};

/** How one crew flies: calm, usual or brisk. Small differences, always the same for one callsign. */
struct ATCAIRCRAFT_API FATCPilot
{
	const TCHAR* Style = TEXT("average");
	/** Straight taxi speed and speed in turns. */
	float Taxi = 1.f;
	float Turn = 1.f;
	/** Rotation rate, and seconds earlier (-) or later (+) at Vr. */
	float Rotate = 1.f;
	float RotateDelay = 0.f;
	/** Time lined up before the roll. */
	float LineUp = 1.f;
	float Bank = 1.f;
	float Climb = 1.f;
	/** Chance of a soft landing, of a firm one, and the speed it takes the exit at. */
	float Soft = 1.f;
	float Firm = 1.f;
	float Exit = 1.f;

	static FATCPilot For(const FString& Callsign);
};

/** Destinations, directions and departures: where every flight goes and how it leaves the airport. */
struct ATCAIRCRAFT_API FATCFlightPlan
{
	/** The first course of the shortest way over the globe (degrees true). */
	static float GreatCircleCourse(double FromLat, double FromLon, double ToLat, double ToLon);

	/** One of the airline's destinations for this type; the same callsign always goes to the same place. */
	static FATCDestination Destination(const FString& Callsign, const UAircraftTypeData* Type);

	/** Directions (from, to; clockwise) a region is left in, from the user's table of 25-11-2026. Europe: every direction. */
	static bool RegionDirections(EATCRegion Region, FVector2D& OutFromTo);

	static FString RegionName(EATCRegion Region);

	/** The departure of a flight from a runway: RunwayDeg = its direction (true). Runway "24" or "36L". */
	static FATCDeparture Departure(const FString& Callsign, const UAircraftTypeData* Type, const FString& Runway, float RunwayDeg);

	/** Every destination code of an airline, for the tests. */
	static TArray<FString> DestinationsOf(const FString& Airline, bool bWideBody);
};
