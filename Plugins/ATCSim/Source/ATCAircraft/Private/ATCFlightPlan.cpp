#include "ATCFlightPlan.h"
#include "AircraftTypeData.h"

namespace ATCPlan
{
	const double SchipholLat = 52.3086;
	const double SchipholLon = 4.7639;

	struct FPlace
	{
		const TCHAR* Code;
		const TCHAR* City;
		double Lat;
		double Lon;
		EATCRegion Region;
		/** The direction it is left in when the great circle is not how it is flown from Schiphol (0 = the great circle). */
		float Direction;
	};

	const FPlace Places[] = {
		{ TEXT("LHR"), TEXT("London"), 51.47, -0.45, EATCRegion::Europe, 0.f }, { TEXT("LGW"), TEXT("London Gatwick"), 51.15, -0.18, EATCRegion::Europe, 0.f },
		{ TEXT("LTN"), TEXT("London Luton"), 51.87, -0.37, EATCRegion::Europe, 0.f }, { TEXT("MAN"), TEXT("Manchester"), 53.35, -2.27, EATCRegion::Europe, 0.f },
		{ TEXT("EDI"), TEXT("Edinburgh"), 55.95, -3.37, EATCRegion::Europe, 0.f }, { TEXT("BRS"), TEXT("Bristol"), 51.38, -2.72, EATCRegion::Europe, 0.f },
		{ TEXT("BHX"), TEXT("Birmingham"), 52.45, -1.75, EATCRegion::Europe, 0.f }, { TEXT("DUB"), TEXT("Dublin"), 53.42, -6.27, EATCRegion::Europe, 0.f },
		{ TEXT("CPH"), TEXT("Copenhagen"), 55.62, 12.65, EATCRegion::Europe, 0.f }, { TEXT("BLL"), TEXT("Billund"), 55.74, 9.15, EATCRegion::Europe, 0.f },
		{ TEXT("OSL"), TEXT("Oslo"), 60.19, 11.10, EATCRegion::Europe, 0.f }, { TEXT("ARN"), TEXT("Stockholm"), 59.65, 17.92, EATCRegion::Europe, 0.f },
		{ TEXT("GOT"), TEXT("Gothenburg"), 57.66, 12.28, EATCRegion::Europe, 0.f }, { TEXT("HEL"), TEXT("Helsinki"), 60.32, 24.96, EATCRegion::Europe, 0.f },
		{ TEXT("HAM"), TEXT("Hamburg"), 53.63, 9.99, EATCRegion::Europe, 0.f }, { TEXT("BER"), TEXT("Berlin"), 52.36, 13.50, EATCRegion::Europe, 0.f },
		{ TEXT("FRA"), TEXT("Frankfurt"), 50.03, 8.57, EATCRegion::Europe, 0.f }, { TEXT("MUC"), TEXT("Munich"), 48.35, 11.79, EATCRegion::Europe, 0.f },
		{ TEXT("CGN"), TEXT("Cologne"), 50.87, 7.14, EATCRegion::Europe, 0.f }, { TEXT("LUX"), TEXT("Luxembourg"), 49.63, 6.21, EATCRegion::Europe, 0.f },
		{ TEXT("VIE"), TEXT("Vienna"), 48.11, 16.57, EATCRegion::Europe, 0.f }, { TEXT("ZRH"), TEXT("Zurich"), 47.46, 8.55, EATCRegion::Europe, 0.f },
		{ TEXT("GVA"), TEXT("Geneva"), 46.24, 6.11, EATCRegion::Europe, 0.f }, { TEXT("PRG"), TEXT("Prague"), 50.10, 14.26, EATCRegion::Europe, 0.f },
		{ TEXT("WAW"), TEXT("Warsaw"), 52.17, 20.97, EATCRegion::Europe, 0.f }, { TEXT("GDN"), TEXT("Gdansk"), 54.38, 18.47, EATCRegion::Europe, 0.f },
		{ TEXT("KTW"), TEXT("Katowice"), 50.47, 19.08, EATCRegion::Europe, 0.f }, { TEXT("BUD"), TEXT("Budapest"), 47.44, 19.26, EATCRegion::Europe, 0.f },
		{ TEXT("OTP"), TEXT("Bucharest"), 44.57, 26.10, EATCRegion::Europe, 0.f }, { TEXT("SOF"), TEXT("Sofia"), 42.70, 23.41, EATCRegion::Europe, 0.f },
		{ TEXT("CDG"), TEXT("Paris"), 49.01, 2.55, EATCRegion::Europe, 0.f }, { TEXT("LYS"), TEXT("Lyon"), 45.73, 5.08, EATCRegion::Europe, 0.f },
		{ TEXT("NCE"), TEXT("Nice"), 43.66, 7.22, EATCRegion::Europe, 0.f }, { TEXT("MRS"), TEXT("Marseille"), 43.44, 5.22, EATCRegion::Europe, 0.f },
		{ TEXT("BCN"), TEXT("Barcelona"), 41.30, 2.08, EATCRegion::Europe, 0.f }, { TEXT("MAD"), TEXT("Madrid"), 40.47, -3.56, EATCRegion::Europe, 0.f },
		{ TEXT("ALC"), TEXT("Alicante"), 38.28, -0.56, EATCRegion::Europe, 0.f }, { TEXT("AGP"), TEXT("Malaga"), 36.67, -4.50, EATCRegion::Europe, 0.f },
		{ TEXT("PMI"), TEXT("Palma"), 39.55, 2.74, EATCRegion::Europe, 0.f }, { TEXT("IBZ"), TEXT("Ibiza"), 38.87, 1.37, EATCRegion::Europe, 0.f },
		{ TEXT("VLC"), TEXT("Valencia"), 39.49, -0.48, EATCRegion::Europe, 0.f }, { TEXT("BIO"), TEXT("Bilbao"), 43.30, -2.91, EATCRegion::Europe, 0.f },
		{ TEXT("LIS"), TEXT("Lisbon"), 38.77, -9.13, EATCRegion::Europe, 0.f }, { TEXT("OPO"), TEXT("Porto"), 41.24, -8.68, EATCRegion::Europe, 0.f },
		{ TEXT("FAO"), TEXT("Faro"), 37.01, -7.97, EATCRegion::Europe, 0.f }, { TEXT("FCO"), TEXT("Rome"), 41.80, 12.25, EATCRegion::Europe, 0.f },
		{ TEXT("MXP"), TEXT("Milan"), 45.63, 8.72, EATCRegion::Europe, 0.f }, { TEXT("VCE"), TEXT("Venice"), 45.51, 12.35, EATCRegion::Europe, 0.f },
		{ TEXT("VRN"), TEXT("Verona"), 45.40, 10.89, EATCRegion::Europe, 0.f }, { TEXT("ATH"), TEXT("Athens"), 37.94, 23.94, EATCRegion::Europe, 0.f },
		{ TEXT("HER"), TEXT("Heraklion"), 35.34, 25.18, EATCRegion::Europe, 0.f }, { TEXT("RHO"), TEXT("Rhodes"), 36.41, 28.09, EATCRegion::Europe, 0.f },
		{ TEXT("AYT"), TEXT("Antalya"), 36.90, 30.80, EATCRegion::Europe, 0.f }, { TEXT("LPA"), TEXT("Gran Canaria"), 27.93, -15.39, EATCRegion::Europe, 0.f },
		{ TEXT("TFS"), TEXT("Tenerife"), 28.04, -16.57, EATCRegion::Europe, 0.f },

		{ TEXT("IST"), TEXT("Istanbul"), 41.26, 28.74, EATCRegion::MiddleEast, 0.f }, { TEXT("SAW"), TEXT("Istanbul Sabiha"), 40.90, 29.31, EATCRegion::MiddleEast, 0.f },
		{ TEXT("EVN"), TEXT("Yerevan"), 40.15, 44.40, EATCRegion::MiddleEast, 0.f }, { TEXT("GYD"), TEXT("Baku"), 40.47, 50.05, EATCRegion::MiddleEast, 0.f },
		{ TEXT("TLV"), TEXT("Tel Aviv"), 32.01, 34.87, EATCRegion::MiddleEast, 0.f }, { TEXT("DXB"), TEXT("Dubai"), 25.25, 55.36, EATCRegion::MiddleEast, 0.f },
		{ TEXT("DOH"), TEXT("Doha"), 25.27, 51.61, EATCRegion::MiddleEast, 0.f }, { TEXT("AUH"), TEXT("Abu Dhabi"), 24.44, 54.65, EATCRegion::MiddleEast, 0.f },

		{ TEXT("DEL"), TEXT("Delhi"), 28.57, 77.10, EATCRegion::India, 0.f }, { TEXT("BOM"), TEXT("Mumbai"), 19.09, 72.87, EATCRegion::India, 0.f },
		{ TEXT("BLR"), TEXT("Bengaluru"), 13.20, 77.71, EATCRegion::India, 0.f },

		{ TEXT("TPE"), TEXT("Taipei"), 25.08, 121.23, EATCRegion::EastAsia, 78.f }, { TEXT("HKG"), TEXT("Hong Kong"), 22.31, 113.92, EATCRegion::EastAsia, 85.f },
		{ TEXT("PVG"), TEXT("Shanghai"), 31.14, 121.81, EATCRegion::EastAsia, 0.f }, { TEXT("PEK"), TEXT("Beijing"), 40.08, 116.58, EATCRegion::EastAsia, 0.f },
		{ TEXT("ICN"), TEXT("Seoul"), 37.46, 126.44, EATCRegion::EastAsia, 0.f }, { TEXT("NRT"), TEXT("Tokyo"), 35.77, 140.39, EATCRegion::EastAsia, 0.f },

		{ TEXT("SIN"), TEXT("Singapore"), 1.36, 103.99, EATCRegion::SouthEastAsia, 120.f }, { TEXT("BKK"), TEXT("Bangkok"), 13.69, 100.75, EATCRegion::SouthEastAsia, 106.f },
		{ TEXT("KUL"), TEXT("Kuala Lumpur"), 2.75, 101.71, EATCRegion::SouthEastAsia, 116.f }, { TEXT("CGK"), TEXT("Jakarta"), -6.13, 106.66, EATCRegion::SouthEastAsia, 116.f },
		{ TEXT("SGN"), TEXT("Ho Chi Minh City"), 10.82, 106.65, EATCRegion::SouthEastAsia, 104.f }, { TEXT("HAN"), TEXT("Hanoi"), 21.22, 105.81, EATCRegion::SouthEastAsia, 98.f },

		{ TEXT("JFK"), TEXT("New York"), 40.64, -73.78, EATCRegion::NorthAmerica, 0.f }, { TEXT("EWR"), TEXT("Newark"), 40.69, -74.17, EATCRegion::NorthAmerica, 0.f },
		{ TEXT("BOS"), TEXT("Boston"), 42.36, -71.01, EATCRegion::NorthAmerica, 0.f }, { TEXT("IAD"), TEXT("Washington"), 38.95, -77.46, EATCRegion::NorthAmerica, 0.f },
		{ TEXT("PHL"), TEXT("Philadelphia"), 39.87, -75.24, EATCRegion::NorthAmerica, 0.f }, { TEXT("CLT"), TEXT("Charlotte"), 35.21, -80.94, EATCRegion::NorthAmerica, 0.f },
		{ TEXT("ATL"), TEXT("Atlanta"), 33.64, -84.43, EATCRegion::NorthAmerica, 0.f }, { TEXT("MIA"), TEXT("Miami"), 25.79, -80.29, EATCRegion::NorthAmerica, 0.f },
		{ TEXT("DTW"), TEXT("Detroit"), 42.21, -83.35, EATCRegion::NorthAmerica, 0.f }, { TEXT("MSP"), TEXT("Minneapolis"), 44.88, -93.22, EATCRegion::NorthAmerica, 0.f },
		{ TEXT("ORD"), TEXT("Chicago"), 41.98, -87.90, EATCRegion::NorthAmerica, 0.f }, { TEXT("DFW"), TEXT("Dallas"), 32.90, -97.04, EATCRegion::NorthAmerica, 0.f },
		{ TEXT("IAH"), TEXT("Houston"), 29.98, -95.34, EATCRegion::NorthAmerica, 0.f }, { TEXT("SLC"), TEXT("Salt Lake City"), 40.79, -111.98, EATCRegion::NorthAmerica, 0.f },
		{ TEXT("LAX"), TEXT("Los Angeles"), 33.94, -118.41, EATCRegion::NorthAmerica, 0.f }, { TEXT("SFO"), TEXT("San Francisco"), 37.62, -122.38, EATCRegion::NorthAmerica, 0.f },
		{ TEXT("SEA"), TEXT("Seattle"), 47.45, -122.31, EATCRegion::NorthAmerica, 0.f }, { TEXT("MEX"), TEXT("Mexico City"), 19.44, -99.07, EATCRegion::NorthAmerica, 0.f },
		{ TEXT("YYZ"), TEXT("Toronto"), 43.68, -79.63, EATCRegion::NorthAmerica, 310.f }, { TEXT("YUL"), TEXT("Montreal"), 45.47, -73.74, EATCRegion::NorthAmerica, 308.f },
		{ TEXT("SDF"), TEXT("Louisville"), 38.17, -85.74, EATCRegion::NorthAmerica, 0.f }, { TEXT("MEM"), TEXT("Memphis"), 35.04, -89.98, EATCRegion::NorthAmerica, 0.f },
		{ TEXT("ANC"), TEXT("Anchorage"), 61.17, -149.99, EATCRegion::NorthAmerica, 0.f },

		{ TEXT("GRU"), TEXT("Sao Paulo"), -23.43, -46.47, EATCRegion::SouthAmerica, 0.f }, { TEXT("VCP"), TEXT("Campinas"), -23.01, -47.13, EATCRegion::SouthAmerica, 0.f },
		{ TEXT("EZE"), TEXT("Buenos Aires"), -34.82, -58.54, EATCRegion::SouthAmerica, 0.f }, { TEXT("SCL"), TEXT("Santiago"), -33.39, -70.79, EATCRegion::SouthAmerica, 0.f },
		{ TEXT("LIM"), TEXT("Lima"), -12.02, -77.11, EATCRegion::SouthAmerica, 0.f }, { TEXT("BOG"), TEXT("Bogota"), 4.70, -74.15, EATCRegion::SouthAmerica, 0.f },
		{ TEXT("UIO"), TEXT("Quito"), -0.13, -78.36, EATCRegion::SouthAmerica, 0.f }, { TEXT("PBM"), TEXT("Paramaribo"), 5.45, -55.19, EATCRegion::SouthAmerica, 0.f },
		{ TEXT("CUR"), TEXT("Curacao"), 12.19, -68.96, EATCRegion::SouthAmerica, 0.f },

		{ TEXT("NBO"), TEXT("Nairobi"), -1.32, 36.93, EATCRegion::Africa, 0.f }, { TEXT("EBB"), TEXT("Entebbe"), 0.04, 32.44, EATCRegion::Africa, 0.f },
		{ TEXT("JNB"), TEXT("Johannesburg"), -26.13, 28.24, EATCRegion::Africa, 0.f }, { TEXT("CPT"), TEXT("Cape Town"), -33.97, 18.60, EATCRegion::Africa, 0.f },
		{ TEXT("LOS"), TEXT("Lagos"), 6.58, 3.32, EATCRegion::Africa, 0.f }, { TEXT("ACC"), TEXT("Accra"), 5.61, -0.17, EATCRegion::Africa, 0.f },
	};

	/** Destinations of an airline at Schiphol. Wide: only its wide-bodies, Narrow: only its small ones, Both: all. */
	enum class EFleet : uint8 { Both, Wide, Narrow };
	struct FAirlineNetwork
	{
		const TCHAR* Airline;
		EFleet Fleet;
		const TCHAR* Codes;
	};

	const FAirlineNetwork Networks[] = {
		{ TEXT("KLM"), EFleet::Wide, TEXT("JFK ATL IAD ORD IAH LAX SFO MSP YYZ YUL MEX GRU EZE SCL LIM BOG UIO PBM CUR NBO EBB JNB CPT LOS ACC DXB DEL BOM BLR BKK SIN KUL CGK PVG PEK HKG TPE ICN NRT") },
		{ TEXT("KLM"), EFleet::Narrow, TEXT("LHR MAN EDI DUB CPH OSL ARN HEL HAM BER MUC FRA VIE PRG WAW BUD OTP ZRH GVA CDG NCE BCN MAD LIS OPO FCO MXP VCE ATH IST") },
		{ TEXT("KLC"), EFleet::Both, TEXT("LHR BHX MAN EDI DUB CPH BLL GOT OSL HAM BER FRA LUX ZRH GVA LYS MRS BIO VCE PRG GDN BUD") },
		{ TEXT("TRA"), EFleet::Both, TEXT("AGP ALC FAO LIS OPO BCN PMI IBZ VLC NCE ATH HER RHO AYT LPA TFS") },
		{ TEXT("TFL"), EFleet::Both, TEXT("AYT HER RHO PMI LPA TFS CUR") },
		{ TEXT("EZY"), EFleet::Both, TEXT("LGW LTN BRS MAN EDI GVA MXP NCE LIS BER") }, { TEXT("VLG"), EFleet::Both, TEXT("BCN ALC BIO VLC AGP") }, { TEXT("IBS"), EFleet::Both, TEXT("MAD") },
		{ TEXT("WZZ"), EFleet::Both, TEXT("BUD OTP GDN KTW SOF") }, { TEXT("DLH"), EFleet::Both, TEXT("FRA MUC") }, { TEXT("SAS"), EFleet::Both, TEXT("CPH OSL ARN") },
		{ TEXT("FIE"), EFleet::Both, TEXT("EVN") }, { TEXT("THY"), EFleet::Both, TEXT("IST") }, { TEXT("PGT"), EFleet::Both, TEXT("SAW") },
		{ TEXT("LOT"), EFleet::Both, TEXT("WAW") }, { TEXT("AUA"), EFleet::Both, TEXT("VIE") }, { TEXT("DLA"), EFleet::Both, TEXT("FRA MUC VRN") }, { TEXT("OAW"), EFleet::Both, TEXT("ZRH") },
		{ TEXT("NAX"), EFleet::Both, TEXT("OSL") }, { TEXT("FIN"), EFleet::Both, TEXT("HEL") }, { TEXT("BAW"), EFleet::Both, TEXT("LHR") },
		{ TEXT("AAL"), EFleet::Both, TEXT("PHL CLT DFW MIA") }, { TEXT("DAL"), EFleet::Both, TEXT("ATL JFK BOS DTW MSP SLC SEA") }, { TEXT("UAL"), EFleet::Both, TEXT("EWR IAD ORD IAH SFO") },
		{ TEXT("TSC"), EFleet::Both, TEXT("YYZ YUL") }, { TEXT("LAN"), EFleet::Both, TEXT("GRU SCL LIM") },
		{ TEXT("UAE"), EFleet::Both, TEXT("DXB") }, { TEXT("QTR"), EFleet::Both, TEXT("DOH") }, { TEXT("ETD"), EFleet::Both, TEXT("AUH") },
		{ TEXT("CES"), EFleet::Both, TEXT("PVG") }, { TEXT("CAL"), EFleet::Both, TEXT("TPE") }, { TEXT("EVA"), EFleet::Both, TEXT("TPE") }, { TEXT("CPA"), EFleet::Both, TEXT("HKG") },
		{ TEXT("KAL"), EFleet::Both, TEXT("ICN") }, { TEXT("NCA"), EFleet::Both, TEXT("NRT") }, { TEXT("SIA"), EFleet::Both, TEXT("SIN") }, { TEXT("ANZ"), EFleet::Both, TEXT("SIN") },
		{ TEXT("THA"), EFleet::Both, TEXT("BKK") }, { TEXT("HVN"), EFleet::Both, TEXT("HAN SGN") },
		{ TEXT("CLX"), EFleet::Both, TEXT("LUX HKG ORD GYD NBO") }, { TEXT("GTI"), EFleet::Both, TEXT("ANC JFK ORD MIA HKG") }, { TEXT("MPH"), EFleet::Both, TEXT("NBO JNB VCP SCL BOG UIO MIA") },
		{ TEXT("AZG"), EFleet::Both, TEXT("GYD") }, { TEXT("UPS"), EFleet::Both, TEXT("SDF PHL") }, { TEXT("FDX"), EFleet::Both, TEXT("MEM") },
	};

	/** Where the Schiphol departures leave the area, by direction (LVNL's charts have them; the directions here are rounded). */
	struct FExit
	{
		const TCHAR* Name;
		float Direction;
	};
	const FExit Exits[] = { { TEXT("ANDIK"), 40.f }, { TEXT("ARNEM"), 100.f }, { TEXT("LOPIK"), 145.f }, { TEXT("LEKKO"), 180.f },
		{ TEXT("VALKO"), 235.f }, { TEXT("GORLO"), 270.f }, { TEXT("BERGI"), 320.f } };

	uint32 Seed(const FString& Callsign, uint32 Salt)
	{
		// Mixed, so callsigns that differ in one digit go their own way
		uint32 Hash = GetTypeHash(Callsign) ^ Salt;
		Hash = (Hash ^ (Hash >> 16)) * 0x45D9F3Bu;
		Hash = (Hash ^ (Hash >> 16)) * 0x45D9F3Bu;
		return (Hash ^ (Hash >> 16)) >> 1;
	}

	float Wrap360(float Degrees) { return FMath::Fmod(FMath::Fmod(Degrees, 360.f) + 360.f, 360.f); }

	TArray<FString> CodesOf(const FString& Airline, bool bWideBody)
	{
		TArray<FString> Codes;
		for (const FAirlineNetwork& Network : Networks)
		{
			if (Airline == Network.Airline && (Network.Fleet == EFleet::Both || (Network.Fleet == EFleet::Wide) == bWideBody))
			{
				TArray<FString> Own;
				FString(Network.Codes).ParseIntoArray(Own, TEXT(" "));
				Codes.Append(Own);
			}
		}
		return Codes;
	}

	const FPlace* FindPlace(const FString& Code)
	{
		for (const FPlace& Place : Places)
		{
			if (Code == Place.Code)
			{
				return &Place;
			}
		}
		return nullptr;
	}

	FString ExitAt(float Direction)
	{
		const FExit* Nearest = &Exits[0];
		for (const FExit& Exit : Exits)
		{
			Nearest = FMath::Abs(FRotator::NormalizeAxis(Exit.Direction - Direction)) < FMath::Abs(FRotator::NormalizeAxis(Nearest->Direction - Direction)) ? &Exit : Nearest;
		}
		return Nearest->Name;
	}
}

float FATCFlightPlan::GreatCircleCourse(double FromLat, double FromLon, double ToLat, double ToLon)
{
	using namespace ATCPlan;
	const double A = FMath::DegreesToRadians(FromLat), B = FMath::DegreesToRadians(ToLat), D = FMath::DegreesToRadians(ToLon - FromLon);
	return Wrap360(FMath::RadiansToDegrees(FMath::Atan2(FMath::Sin(D) * FMath::Cos(B), FMath::Cos(A) * FMath::Sin(B) - FMath::Sin(A) * FMath::Cos(B) * FMath::Cos(D))));
}

bool FATCFlightPlan::RegionDirections(EATCRegion Region, FVector2D& OutFromTo)
{
	switch (Region)
	{
	case EATCRegion::NorthAmerica:  OutFromTo = FVector2D(268.f, 318.f); return true;   // west, north-west
	case EATCRegion::SouthAmerica:  OutFromTo = FVector2D(212.f, 248.f); return true;   // south-west
	case EATCRegion::MiddleEast:    OutFromTo = FVector2D(112.f, 145.f); return true;   // south-east
	case EATCRegion::India:         OutFromTo = FVector2D(112.f, 140.f); return true;   // south-east
	case EATCRegion::EastAsia:      OutFromTo = FVector2D(55.f, 100.f); return true;    // east, north-east
	case EATCRegion::SouthEastAsia: OutFromTo = FVector2D(90.f, 135.f); return true;    // east, south-east
	case EATCRegion::Africa:        OutFromTo = FVector2D(152.f, 198.f); return true;   // south
	default:                        return false;
	}
}

FString FATCFlightPlan::RegionName(EATCRegion Region)
{
	static const TCHAR* Names[] = { TEXT("Europe"), TEXT("North America"), TEXT("South America"), TEXT("Middle East"), TEXT("India"), TEXT("East Asia"), TEXT("South-East Asia"), TEXT("Africa") };
	return Names[int32(Region)];
}

TArray<FString> FATCFlightPlan::DestinationsOf(const FString& Airline, bool bWideBody)
{
	using namespace ATCPlan;
	return CodesOf(Airline, bWideBody);
}

FATCDestination FATCFlightPlan::Destination(const FString& Callsign, const UAircraftTypeData* Type)
{
	using namespace ATCPlan;
	const FString Airline = Callsign.Left(3);
	const bool bWideBody = Type && Type->AerodromeCode >= EAerodromeCode::E;
	TArray<FString> Codes = CodesOf(Airline, bWideBody);
	if (Codes.Num() == 0)
	{
		// An airline that is not in the list: somewhere in Europe, or a KLM long-haul destination for a wide-body
		Codes = CodesOf(TEXT("KLM"), bWideBody);
	}
	FATCDestination Result;
	const FPlace* Place = FindPlace(Codes[Seed(Callsign, 0x1D57u) % Codes.Num()]);
	if (!Place)
	{
		return Result;
	}
	Result.Code = Place->Code;
	Result.City = Place->City;
	Result.Region = Place->Region;
	Result.CourseDeg = GreatCircleCourse(SchipholLat, SchipholLon, Place->Lat, Place->Lon);
	Result.OutboundDeg = Place->Direction > 0.f ? Place->Direction : Result.CourseDeg;
	FVector2D Directions;
	if (RegionDirections(Result.Region, Directions))
	{
		// Outside the region's directions: the nearest of them (Delhi lies 84 degrees over the globe, it is flown south-east)
		Result.OutboundDeg = FMath::Clamp(Result.OutboundDeg < 20.f && Directions.X > 180.f ? Result.OutboundDeg + 360.f : Result.OutboundDeg, float(Directions.X), float(Directions.Y));
	}
	return Result;
}

FATCDeparture FATCFlightPlan::Departure(const FString& Callsign, const UAircraftTypeData* Type, const FString& Runway, float RunwayDeg)
{
	using namespace ATCPlan;
	const FATCDestination To = Destination(Callsign, Type);
	const FATCPilot Pilot = FATCPilot::For(Callsign);
	FRandomStream Flight(int32(Seed(Callsign, 0x7A4Eu)));
	FATCDeparture Plan;

	// KLM: no fixed direction, any departure (straight on, left or right). The others: 70 % straight to where they go, 30 %
	// another departure, to spread the traffic
	float Outbound = To.OutboundDeg + Flight.FRandRange(-4.f, 4.f);
	const bool bKLM = Callsign.StartsWith(TEXT("KLM"));
	if (bKLM)
	{
		Outbound = Exits[Flight.RandHelper(UE_ARRAY_COUNT(Exits))].Direction + Flight.FRandRange(-8.f, 8.f);
	}
	else if (Flight.FRand() < 0.3f)
	{
		Plan.bAlternative = true;
	}
	Plan.OutboundDeg = Wrap360(Outbound);

	// The first turn: from 24 soon after the lift-off, from the Polderbaan (36L) a few kilometres on, over open land
	const bool bPolderbaan = Runway.StartsWith(TEXT("36L")) || Runway.StartsWith(TEXT("18R"));
	float FirstM = bPolderbaan ? Flight.FRandRange(1800.f, 3600.f) : Flight.FRandRange(600.f, 1900.f);
	const float FirstHeightM = Flight.FRandRange(150.f, 260.f);
	const float Bank = FMath::Clamp(Flight.FRandRange(18.f, 23.f) * Pilot.Bank * (Type && Type->WakeCategory >= EWakeCategory::Heavy ? 0.92f : 1.f), 14.f, 25.f);
	float First = Plan.OutboundDeg;
	if (Plan.bAlternative)
	{
		// Straight on for longer, or first 25 to 45 degrees beside the direct way; later it turns to its course all the same
		const bool bLater = Flight.FRand() < 0.5f;
		FirstM += bLater ? Flight.FRandRange(2500.f, 5500.f) : 0.f;
		First = bLater ? First : Wrap360(First + Flight.FRandRange(25.f, 45.f) * (Flight.FRand() < 0.5f ? -1.f : 1.f));
	}

	const float Turn = FRotator::NormalizeAxis(First - RunwayDeg);
	const int32 Side = FMath::Abs(Turn) > 170.f ? (bPolderbaan ? 1 : -1) : Turn > 0.f ? 1 : -1;
	// Towards Africa the turn to the south is a gradual one
	const float FirstBank = To.Region == EATCRegion::Africa && !bKLM ? FMath::Min(Bank, 15.f) : Bank;
	auto AddLeg = [&Plan](float HeightM, float FromM, float TrackDeg, int32 InTurn, float BankDeg)
	{
		FATCDepartureLeg Leg;
		Leg.HeightM = HeightM;
		Leg.FromM = FromM;
		Leg.TrackDeg = Wrap360(TrackDeg);
		Leg.Turn = InTurn;
		Leg.BankDeg = BankDeg;
		Plan.Legs.Add(Leg);
	};
	if (FMath::Abs(Turn) < 12.f)
	{
		AddLeg(450.f, 5000.f, First, 0, FMath::Min(Bank, 16.f));   // straight on, a small correction further out
	}
	else if (FMath::Abs(Turn) <= 100.f)
	{
		AddLeg(FirstHeightM, FirstM, First, Side, FirstBank);
	}
	else
	{
		// Back the other way: not one long turn, but with a straight piece in between
		const float Half = FMath::Clamp(FMath::Abs(Turn) * Flight.FRandRange(0.5f, 0.62f), 70.f, 105.f);
		AddLeg(FirstHeightM, FirstM, RunwayDeg + Side * Half, Side, FirstBank);
		AddLeg(FirstHeightM + 100.f, FirstM + Flight.FRandRange(3500.f, 6500.f), First, Side, FirstBank);
	}
	if (FMath::Abs(FRotator::NormalizeAxis(First - Plan.OutboundDeg)) > 5.f)
	{
		AddLeg(400.f, FirstM + Flight.FRandRange(5000.f, 7500.f), Plan.OutboundDeg, 0, FMath::Min(Bank, 18.f));
	}
	Plan.Exit = ExitAt(First);
	return Plan;
}

FATCPilot FATCPilot::For(const FString& Callsign)
{
	using namespace ATCPlan;
	FRandomStream Crew(int32(Seed(Callsign, 0x91B3u)));
	const float Draw = Crew.FRand();
	FATCPilot Pilot;
	if (Draw < 0.3f)
	{
		Pilot.Style = TEXT("calm");
		Pilot.Taxi = Crew.FRandRange(0.82f, 0.92f);
		Pilot.Turn = Crew.FRandRange(0.8f, 0.92f);
		Pilot.Rotate = Crew.FRandRange(0.82f, 0.93f);
		Pilot.RotateDelay = Crew.FRandRange(0.f, 0.6f);
		Pilot.LineUp = Crew.FRandRange(1.1f, 1.7f);
		Pilot.Bank = Crew.FRandRange(0.85f, 0.95f);
		Pilot.Climb = Crew.FRandRange(0.92f, 1.f);
		Pilot.Soft = 1.5f;
		Pilot.Firm = 0.5f;
		Pilot.Exit = Crew.FRandRange(0.85f, 0.95f);
	}
	else if (Draw > 0.78f)
	{
		Pilot.Style = TEXT("brisk");
		Pilot.Taxi = Crew.FRandRange(1.04f, 1.12f);
		Pilot.Turn = Crew.FRandRange(1.05f, 1.18f);
		Pilot.Rotate = Crew.FRandRange(1.05f, 1.15f);
		Pilot.RotateDelay = Crew.FRandRange(-0.2f, 0.1f);
		Pilot.LineUp = Crew.FRandRange(0.4f, 0.8f);
		Pilot.Bank = Crew.FRandRange(1.03f, 1.1f);
		Pilot.Climb = Crew.FRandRange(1.f, 1.08f);
		Pilot.Soft = 0.7f;
		Pilot.Firm = 1.4f;
		Pilot.Exit = Crew.FRandRange(1.05f, 1.15f);
	}
	else
	{
		Pilot.Taxi = Crew.FRandRange(0.93f, 1.03f);
		Pilot.Turn = Crew.FRandRange(0.93f, 1.05f);
		Pilot.Rotate = Crew.FRandRange(0.94f, 1.05f);
		Pilot.RotateDelay = Crew.FRandRange(-0.1f, 0.3f);
		Pilot.LineUp = Crew.FRandRange(0.8f, 1.2f);
		Pilot.Bank = Crew.FRandRange(0.95f, 1.03f);
		Pilot.Climb = Crew.FRandRange(0.96f, 1.04f);
		Pilot.Exit = Crew.FRandRange(0.95f, 1.05f);
	}
	return Pilot;
}
