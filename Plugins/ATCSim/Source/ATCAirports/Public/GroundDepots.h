#pragma once

#include "CoreMinimal.h"

/**
 * Where the airport vehicles live (EHAM, from OpenStreetMap, 15-12-2026): the road node of the place, in map metres (x east,
 * y south), all on the roads round the terminal (URoadTrafficSubsystem::CostTaxiways). A vehicle that is free parks there; a job
 * starts from the nearest one that has a free vehicle of the right kind. Only for a map with a road network (DA_Roads_<map>).
 */
struct FGroundDepot
{
	const TCHAR* Name;
	float X;
	float Y;
	/** The models that live here (SM_Veh_<model>), comma separated. */
	const TCHAR* Models;
	/** Fuel and catering: how many are kept here for the jobs at the stands (UGroundServiceSubsystem). */
	int32 Pool;
};

inline const FGroundDepot GroundDepots[] = {
	{ TEXT("AFS Tankdienst"), 740.f, 1162.f, TEXT("Tankwagen"), 8 },
	{ TEXT("GSE-terrein noord"), -732.f, -335.f, TEXT("Tankwagen"), 6 },
	{ TEXT("KLM Catering"), -215.f, 377.f, TEXT("Catering"), 10 },
	{ TEXT("Brandweer / Havendienst"), 834.f, 819.f, TEXT("Havendienst,FollowMe"), 0 },
	{ TEXT("Marechaussee"), -610.f, 389.f, TEXT("Marechaussee"), 0 },
	{ TEXT("Richting Hangar 11"), 1006.f, 807.f, TEXT("Onderhoud"), 0 },
	{ TEXT("Swissport vracht"), 597.f, 1251.f, TEXT("Vrachtwagen,Bestelbus"), 0 },
	{ TEXT("LVNL (Stationsplein-ZW)"), 3171.f, 39.f, TEXT("LVNL"), 0 },
};

/**
 * The round of the LVNL car (the technical service of air traffic control, 15-12-2026 the user: "an LVNL car that goes to the
 * radars and to the tower at the Polderbaan"): two of the radars, then the tower at the Polderbaan, then home. OpenStreetMap, map metres.
 */
struct FServicePlace
{
	const TCHAR* Name;
	float X;
	float Y;
};

inline const FServicePlace LvnlRadars[] = {
	{ TEXT("Radartoren (Radarterrein Oost)"), 3671.f, 296.f },
	{ TEXT("Radar noord"), 43.f, -1560.f },
	{ TEXT("TAR West (Vijfhuizerweg)"), -2803.f, -2142.f },
	{ TEXT("LVNL zendmasten noordoost"), 3090.f, -2916.f },
};

inline const FServicePlace LvnlTower = { TEXT("Toren West (Polderbaan)"), -3031.f, -2690.f };
