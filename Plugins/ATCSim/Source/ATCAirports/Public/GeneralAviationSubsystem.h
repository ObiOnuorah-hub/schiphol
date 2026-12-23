#pragma once

#include "CoreMinimal.h"
#include "GameplayTagContainer.h"
#include "Engine/TimerHandle.h"
#include "Subsystems/WorldSubsystem.h"
#include "GeneralAviationSubsystem.generated.h"

class AATCAircraft;
class AActor;
class ATrafficDirector;
class UAircraftTypeData;

/** The kind of a general aviation aircraft (GA spec 22-12-2026): small props only on the Oostbaan, turboprops and jets prefer it. */
enum class EGAClass : uint8
{
	None,
	SmallProp,
	Turboprop,
	BusinessJet
};

/**
 * General aviation and business jets at Schiphol-Oost (user 22-12-2026: the GA spec, "Alles doen"; no ATR 72). Its own traffic
 * beside the airline traffic of the director, from and to the K stands of the GA apron (OSM K11-K16 along the grass: the small
 * props, K20-K28 and K35-K38: turboprops and business jets), always on the Oostbaan, 22 or 04 into the wind:
 *  - At the start about two of three stands have an aircraft, parked nose first, cold and dark. The map's own models on and
 *    around those stands (ATC.ParkAtHangars) are hidden; the others (the GA terminal apron) stay.
 *  - Departures (one every atc.GAMinutes or so): startup request on the radio, engines on (a minute or so), a small tug pushes
 *    it tail first onto the taxi line behind the stand, then it taxis over the network to the holding point of the Oostbaan,
 *    waits for its clearance like every other (the director: one at a time, the helicopters too), lines up and takes off with
 *    the takeoff of its type (UAircraftTypeData::Handling), and is gone beyond the map.
 *  - Arrivals (as often): a free stand is picked and kept, the aircraft comes in on the Oostbaan final at the edge of the map (a
 *    turboprop or business jet that cannot stop before an exit of the Oostbaan on the final of the airliners instead)
 *    (the spawn manager's holding stack, 5 NM apart), lands at its own approach speed and touchdown point, leaves over the first
 *    exit it can make, taxis over the network to the taxi line behind its stand and nose first onto it, and stays parked.
 *  - Never on a runway that is too short (RequiredRunwayM); never a big airline crew or vehicle (they serve stands only).
 * ATC.GA lists it all and starts a departure or an arrival now (the VR operator's scenarios: small aircraft departure,
 * business jet arrival, Oostbaan landing, GA taxi).
 */
UCLASS()
class ATCAIRPORTS_API UGeneralAviationSubsystem : public UWorldSubsystem
{
	GENERATED_BODY()

public:
	struct FPlace
	{
		/** The OSM stand, for example K21. */
		FString Name;
		/** The main gear and the way the nose points. */
		FVector Gear = FVector::ZeroVector;
		float Yaw = 0.f;
		/** The widest that fits between its neighbours, 3 m clear of each wing tip. */
		float MaxSpanM = 0.f;
		/** The small stands along the grass: small props only. */
		bool bSmallOnly = false;
		/** Parked there, or on its way to it or out of it (by callsign: an arrival is not spawned yet while it is kept). */
		FName Callsign;
		TWeakObjectPtr<AATCAircraft> Aircraft;

		FTransform Transform() const { return FTransform(FRotator(0.f, Yaw, 0.f), Gear); }
	};

	struct FFlight
	{
		FName Callsign;
		TWeakObjectPtr<AATCAircraft> Aircraft;
		FString Type;
		int32 Place = INDEX_NONE;
		/** Parked, Starting, Pushing, Taxiing, Airborne, Arriving, Landed. */
		FString State;
		FString Runway;
		bool bArrival = false;
		/** Since when in this state (game seconds). */
		double Since = 0.0;
		FString Note;
		/** Its fuel truck is called, on its way or at work: it does not leave before it is done. */
		bool bFuelling = false;
	};

	virtual bool DoesSupportWorldType(const EWorldType::Type WorldType) const override;
	virtual void OnWorldBeginPlay(UWorld& InWorld) override;
	virtual void Deinitialize() override;

	/** The kind of an ICAO type; None for the airliners (and the ATR, which is not in the fleet). */
	static EGAClass ClassOf(FName ICAO);
	static bool IsGeneralAviation(FName ICAO) { return ClassOf(ICAO) != EGAClass::None; }

	/** The runway a type needs (m): to lift off with 15 % to spare (its longest roll to Vr and 6 s at Vr), or the landing distance of its kind. */
	static float RequiredRunwayM(const UAircraftTypeData* Type, bool bLanding);

	/**
	 * The runway end for a GA takeoff or landing: the Oostbaan into the wind (22 with the wind from the south-west half, else 04)
	 * when it is long enough (OostbaanM). The small props never get another runway, the others neither here: None and OutWhy
	 * when it is too short (the departure stays parked, the arrival does not come).
	 */
	static FName PickRunway(const UAircraftTypeData* Type, bool bLanding, float WindFromDeg, float OostbaanM, FString* OutWhy = nullptr);

	/** Whether Type may park on Place: small props only on the small stands, and no wider than the stand allows. */
	static bool Fits(const FPlace& Place, const UAircraftTypeData* Type);

	/** The K stands of Schiphol-Oost in a map of Schiphol (main gear on the ground of the map's own projection, Z = MapOrigin.Z). */
	static TArray<FPlace> PlacesAt(const class UAirportData& Airport);

	/** The stands (main gear, nose) in this map, on its ground; false on another airport. */
	bool MakePlaces();

	/** Stands, flights and the next departure and arrival, for ATC.GA. */
	FString Describe() const;

	/** A departure now: a parked one by callsign, stand, type or "any". OutWhy: what happens, or why not. bSmallToo false: "any"
	 *  is no small prop (atc.GASmallMinutes). */
	bool DepartNow(const FString& Who, FString* OutWhy = nullptr, bool bSmallToo = true);

	/** An arrival now: a type or "any", to a stand or "any". OutWhy: what happens, or why not. bSmallToo false: "any" is no small
	 *  prop. bHonorGaps: not to a runway where a departure or crossing waits long for a gap (ATrafficDirector::IsArrivalGapRequested;
	 *  the automatic arrivals, not the operator's). */
	bool ArriveNow(const FString& What, const FString& Where, FString* OutWhy = nullptr, bool bSmallToo = true, bool bHonorGaps = false);

	/** The fuel truck to a parked aircraft now: callsign, stand, type or "any". OutWhy: what happens, or why not. */
	bool FuelNow(const FString& Who, FString* OutWhy = nullptr);

	/** The aircraft a fuel truck drives to or fuels now (None: both at home), for ATC.GA fuelwatch. */
	FName GetFuelServing() const;

	/** Its fuel: Avgas 100LL for the piston engines (SR22, P28A, P06T), else Jet A-1 (the DA42 is a diesel). */
	static bool UsesAvgas(FName ICAO);

	const TArray<FPlace>& GetPlaces() const { return Places; }
	const TArray<FFlight>& GetFlights() const { return Flights; }

private:
	UFUNCTION()
	void HandleAircraftEvent(AActor* Aircraft, FName Callsign, FGameplayTag EventTag, const FString& Detail);

	/** The models of ATC.ParkAtHangars on and round the stands out of sight, and aircraft on two of three stands. */
	void FillAtStart();
	/** Every 15 s: the next departure and arrival when they are due. */
	void Schedule();
	/** After its startup: pushback, taxi, takeoff (again in 30 s when the way out is taken). */
	void Push(FName Callsign);

	AATCAircraft* SpawnParked(int32 PlaceIndex, UAircraftTypeData* Type, FName Callsign);
	UAircraftTypeData* LoadType(const FString& ICAO) const;
	/** A registration of one of its liveries that is not flying now (None: all are). */
	FName FreeRegistration(const UAircraftTypeData* Type);
	/** A type for a stand, by its kind: small props on the small stands, turboprops and jets on the others. */
	UAircraftTypeData* PickType(const FPlace& Place);
	FFlight* FlightOf(FName Callsign);
	int32 PlaceOf(FName Callsign) const;
	ATrafficDirector* FindDirector() const;
	float OostbaanLengthM() const;
	FName RunwayFor(const UAircraftTypeData* Type, bool bLanding, FString* OutWhy) const;
	void Say(FName Callsign, bool bPilot, const FString& Text);

	/**
	 * The two small fuel trucks of Schiphol-Oost (Avgas 100LL and Jet A-1; no hydrant here): parked beside the road nearest to the
	 * K apron. A GA aircraft that has parked calls one (after its engines have run down); it comes over the roads to a wing
	 * tip, on a side where the next stand is free, with its hose to the wing, fuels a few minutes and drives back.
	 */
	struct FFuelTruck
	{
		TWeakObjectPtr<class AGroundVehicle> Vehicle;
		bool bAvgas = false;
		FTransform Home;
		/** 0 at home, 1 on its way, 2 fuelling, 3 on its way back. */
		uint8 State = 0;
		FName Serving;
		/** Counts the jobs: a timer of an old job does not end a new one. */
		int32 JobId = 0;
	};
	TArray<FFuelTruck> FuelTrucks;
	/** Parked aircraft that wait for their fuel truck. */
	TArray<FName> FuelWaiting;
	void SetupFuelTrucks();
	/** Calls its truck (or it waits for it): false when it has none. */
	bool RequestFuel(FFlight& Flight, FString* OutWhy = nullptr);
	void SendFuel(int32 Truck, FName Callsign);
	void FuelArrived(int32 Truck, int32 JobId);
	void FuelDone(int32 Truck, int32 JobId);
	void FuelHome(int32 Truck, int32 JobId);

	TArray<FPlace> Places;
	TArray<FFlight> Flights;
	TArray<TWeakObjectPtr<AActor>> Hidden;
	FTimerHandle ScheduleTimer;
	double NextDeparture = 0.0;
	double NextArrival = 0.0;
	/** When the last small prop started up or came in (atc.GASmallMinutes) */
	double LastSmallFlight = -1.0e9;
	FGameplayTag Rwy22Tag, Rwy04Tag, PushTag;
	bool bSchiphol = false;
	FRandomStream Random = FRandomStream(2212);
};
