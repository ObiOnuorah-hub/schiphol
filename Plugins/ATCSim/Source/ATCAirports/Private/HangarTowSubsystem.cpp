#include "HangarTowSubsystem.h"
#include "AircraftIdentityComponent.h"
#include "AircraftMovementComponent.h"
#include "AircraftTypeData.h"
#include "AirportData.h"
#include "ATCAircraft.h"
#include "ATCGameplayTags.h"
#include "ATCUnits.h"
#include "GroundServiceSubsystem.h"
#include "GroundVehicle.h"
#include "PushbackControllerComponent.h"
#include "Stand.h"
#include "TaxiControllerComponent.h"
#include "TaxiGraphData.h"
#include "TaxiRoute.h"
#include "TrafficDirector.h"
#include "TrafficSubsystem.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/Engine.h"
#include "Engine/StaticMeshActor.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "HAL/IConsoleManager.h"
#include "TimerManager.h"

namespace HangarTow
{
	TAutoConsoleVariable<float> CVarTowChance(TEXT("atc.TowChance"), 0.06f,
		TEXT("Of the airliners that park on a stand: the part that is towed to a maintenance hangar after its turnaround (0: none)."));
	TAutoConsoleVariable<float> CVarTowSpeedKt(TEXT("atc.TowSpeedKt"), 10.f,
		TEXT("Towing speed (kt) of a tow to a hangar; the last 60 m at 4 kt."));
	TAutoConsoleVariable<float> CVarTowBackMinutes(TEXT("atc.TowBackMinutes"), 30.f,
		TEXT("Minutes (game time, 0.6 to 1.4 times) an aircraft towed to a hangar place stays there; then a tug tows it back to a free gate, from where it departs later (0: it stays)."));

	/** Slowly behind the tug, the last 60 m slower still. */
	void SetTowSpeeds(ATaxiRoute* Route)
	{
		const float Length = Route->GetLength();
		FSpeedZone Cruise;
		Cruise.StartDistance = 0.f;
		Cruise.EndDistance = FMath::Max(0.f, Length - 6000.f);
		Cruise.MaxSpeedKt = CVarTowSpeedKt.GetValueOnGameThread();
		FSpeedZone Last;
		Last.StartDistance = Cruise.EndDistance;
		Last.EndDistance = Length;
		Last.MaxSpeedKt = FMath::Min(4.f, Cruise.MaxSpeedKt);
		Route->SpeedZones = { Cruise, Last };
	}

	/** Wings, tail and fuselage this far from anything parked (cm). */
	constexpr float WayMargin = 750.f;
	/** A parked one this far from the centreline of a taxiway (cm): half the span of a 777 and 7.5 m. */
	constexpr float TaxiwayClear = 4000.f;
	/** The places (main gear, nose to the bearing), by the satellite picture of 21-12-2026: the platform of Hangar 10 and
	 *  the one of building 410 by Hangar 14, south-east of taxiway G, the tail 40 m or more from its centreline. */
	struct FSpotDef
	{
		const TCHAR* Name;
		const TCHAR* Hangar;
		double Lat;
		double Lon;
		float BearingDeg;
	};
	const FSpotDef SpotDefs[] = {
		{ TEXT("C1"), TEXT("Hangar 10"), 52.3009568, 4.7895857, 131.f },
		{ TEXT("C2"), TEXT("Hangar 10"), 52.3004136, 4.7886244, 131.f },
		{ TEXT("A1"), TEXT("building 410 / Hangar 14"), 52.3051326, 4.7951754, 131.f },
		// SW of A1, between A1 and the Embraer in the corner (live run 21-12-2026: at first NE of A1, but a 737 of the map stands
		// there, 21 m off; ATC.Tow list said "only 0.0 m from a parked aircraft: ... SM_Body_B738"). 64 m from A1: two narrow-bodies
		// side by side, or a wide-body on one of them alone (Fits)
		{ TEXT("A2"), TEXT("building 410 / Hangar 14"), 52.3046252, 4.7947180, 131.f },
	};

	float SegmentDistance(const FVector2D& A0, const FVector2D& A1, const FVector2D& B0, const FVector2D& B1)
	{
		auto Cross = [](const FVector2D& U, const FVector2D& V) { return U.X * V.Y - U.Y * V.X; };
		const FVector2D DA = A1 - A0, DB = B1 - B0;
		const double Denominator = Cross(DA, DB);
		if (FMath::Abs(Denominator) > UE_SMALL_NUMBER)
		{
			const double T = Cross(B0 - A0, DB) / Denominator, U = Cross(B0 - A0, DA) / Denominator;
			if (T >= 0.0 && T <= 1.0 && U >= 0.0 && U <= 1.0)
			{
				return 0.f;   // they cross
			}
		}
		auto PointToSegment = [](const FVector2D& P, const FVector2D& S0, const FVector2D& S1)
		{
			const FVector2D D = S1 - S0;
			const double Length2 = D.SizeSquared();
			const double T = Length2 > 0.0 ? FMath::Clamp(FVector2D::DotProduct(P - S0, D) / Length2, 0.0, 1.0) : 0.0;
			return FVector2D::Distance(P, S0 + D * T);
		};
		return float(FMath::Min(FMath::Min(PointToSegment(A0, B0, B1), PointToSegment(A1, B0, B1)), FMath::Min(PointToSegment(B0, A0, A1), PointToSegment(B1, A0, A1))));
	}

	bool IsTurboprop(FName ICAO)
	{
		const FString Code = ICAO.ToString();
		return Code.StartsWith(TEXT("AT4")) || Code.StartsWith(TEXT("AT7")) || Code.StartsWith(TEXT("DH8")) || Code == TEXT("F50")
			|| Code.StartsWith(TEXT("SF34")) || Code.StartsWith(TEXT("JS")) || Code.StartsWith(TEXT("D328")) || Code.StartsWith(TEXT("SB20"));
	}

	void TowCommand(const TArray<FString>& Args, UWorld* World)
	{
		UHangarTowSubsystem* Tows = World ? World->GetSubsystem<UHangarTowSubsystem>() : nullptr;
		UTrafficSubsystem* Traffic = World ? World->GetSubsystem<UTrafficSubsystem>() : nullptr;
		if (!Tows || !Traffic)
		{
			UE_LOG(LogATC, Warning, TEXT("ATC.Tow: not in a game world"));
			return;
		}
		if (Args.Num() == 0 || Args[0].Equals(TEXT("list"), ESearchCase::IgnoreCase))
		{
			UE_LOG(LogATC, Display, TEXT("%s"), *Tows->Describe());
			return;
		}
		// The view from close by the aircraft that is towed now (the first one), for pictures of the tug
		if (Args[0].Equals(TEXT("watch"), ESearchCase::IgnoreCase))
		{
			for (const UHangarTowSubsystem::FTow& Tow : Tows->GetTows())
			{
				if (Tow.Aircraft.IsValid() && Tow.State != TEXT("Parked") && Tow.State != TEXT("Failed") && Tow.State != TEXT("Done"))
				{
					GEngine->Exec(World, *FString::Printf(TEXT("ATC.Watch %s %s"), *Tow.Callsign.ToString(), Args.Num() > 1 ? *Args[1] : TEXT("90")));
					return;
				}
			}
			UE_LOG(LogATC, Warning, TEXT("ATC.Tow watch: nobody is towed now"));
			return;
		}
		// Back from a hangar place to a gate now
		if (Args[0].Equals(TEXT("back"), ESearchCase::IgnoreCase))
		{
			const FString Which = Args.Num() > 1 ? Args[1].ToUpper() : FString(TEXT("ANY"));
			int32 Found = INDEX_NONE;
			for (int32 Index = 0; Index < Tows->GetSpots().Num() && Found == INDEX_NONE; ++Index)
			{
				const UHangarTowSubsystem::FSpot& Each = Tows->GetSpots()[Index];
				if (Each.Parked.IsValid() && Each.ParkedType.IsValid() && (Which == TEXT("ANY") || Each.Name == Which || Each.ParkedCallsign.ToString() == Which))
				{
					Found = Index;
				}
			}
			if (Found == INDEX_NONE)
			{
				UE_LOG(LogATC, Warning, TEXT("ATC.Tow back %s: no aircraft towed to a hangar place there"), *Which);
				return;
			}
			FString Why;
			const bool bStarted = Tows->StartTowBack(Found, &Why);
			UE_LOG(LogATC, Display, TEXT("ATC.Tow back: %s"), bStarted ? *FString::Printf(TEXT("started: %s"), *Why) : *FString::Printf(TEXT("not: %s"), *Why));
			return;
		}
		const FString Spot = Args.Num() > 1 ? Args[1].ToUpper() : FString();
		TArray<AATCAircraft*> Candidates;
		if (Args[0].Equals(TEXT("any"), ESearchCase::IgnoreCase))
		{
			// A random airliner that stands on its stand, its turnaround going on
			for (AActor* Actor : Traffic->GetAllAircraft())
			{
				AATCAircraft* Each = Cast<AATCAircraft>(Actor);
				if (UHangarTowSubsystem::IsParkedOnStand(Each) && !Each->Identity->bTowToHangar && UHangarTowSubsystem::CanTow(Each->AircraftType))
				{
					Candidates.Add(Each);
				}
			}
			for (int32 Index = Candidates.Num() - 1; Index > 0; --Index)
			{
				Candidates.Swap(Index, FMath::RandRange(0, Index));
			}
		}
		else if (AATCAircraft* Named = Cast<AATCAircraft>(Traffic->FindAircraft(FName(*Args[0].ToUpper()))))
		{
			Candidates.Add(Named);
		}
		if (Candidates.Num() == 0)
		{
			UE_LOG(LogATC, Warning, TEXT("ATC.Tow %s: no such aircraft on a stand"), *Args[0]);
			return;
		}
		for (AATCAircraft* Aircraft : Candidates)
		{
			FString Why;
			if (!Aircraft->Identity->bTowToHangar && !Tows->Pick(Aircraft, Spot, Why))
			{
				UE_LOG(LogATC, Display, TEXT("ATC.Tow: %s (%s) not: %s"), *Aircraft->Identity->Callsign.ToString(), *GetNameSafe(Aircraft->AircraftType), *Why);
				continue;
			}
			if (Tows->StartTow(Aircraft, &Why))
			{
				UE_LOG(LogATC, Display, TEXT("ATC.Tow: %s started: %s"), *Aircraft->Identity->Callsign.ToString(), *Why);
				return;
			}
			UE_LOG(LogATC, Display, TEXT("ATC.Tow: %s could not start: %s"), *Aircraft->Identity->Callsign.ToString(), *Why);
		}
	}

	FAutoConsoleCommandWithWorldAndArgs TowCommandObject(TEXT("ATC.Tow"),
		TEXT("ATC.Tow [list] | <callsign> [C1|C2|A1|A2] | any [place] | back [place|callsign|any] | watch [m]: the hangar places and the tows, tow one to a hangar or back to a gate now, or watch the tow"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&TowCommand));
	FAutoConsoleCommandWithWorldAndArgs StartTowCommandObject(TEXT("StartAircraftTow"),
		TEXT("StartAircraftTow <callsign>|any [C1|C2|A1|A2]: the same as ATC.Tow"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&TowCommand));
}

FHangarTowShape FHangarTowShape::OfAircraft(const FVector2D& Gear, const FVector2D& Ahead, const UAircraftTypeData* Type)
{
	FHangarTowShape Shape;
	const float Length = Type ? Type->GetLengthCm() : 3950.f;
	const float Nose = Type ? Type->GetNoseOffsetCm() : 2000.f;
	const float Half = Type ? Type->GetHalfSpanCm() : 1800.f;
	const FVector2D Right(-Ahead.Y, Ahead.X);
	const FVector2D Front = Gear + Ahead * Nose, Back = Gear - Ahead * (Length - Nose);
	// The wing from just ahead of the main gear, swept back to its tips; the tailplane a third of the span
	const FVector2D Root = Gear + Ahead * (0.04f * Length), Tip = Gear - Ahead * (0.10f * Length);
	const FVector2D TailRoot = Back + Ahead * (0.08f * Length), TailTip = Back + Ahead * (0.02f * Length);
	const float TailHalf = 0.33f * Half;
	Shape.From = { Back, Root, Root, TailRoot, TailRoot };
	Shape.To = { Front, Tip + Right * Half, Tip - Right * Half, TailTip + Right * TailHalf, TailTip - Right * TailHalf };
	Shape.Middle = (Front + Back) * 0.5;
	Shape.Radius = FMath::Max(Length * 0.5f, Half) * 1.15f;
	return Shape;
}

FHangarTowShape FHangarTowShape::OfModel(const AActor* Model)
{
	FHangarTowShape Shape;
	const AStaticMeshActor* Static = Cast<AStaticMeshActor>(Model);
	const UStaticMeshComponent* Mesh = Static ? Static->GetStaticMeshComponent() : nullptr;
	if (!Mesh || !Mesh->GetStaticMesh())
	{
		return Shape;
	}
	const FBox Box = Mesh->GetStaticMesh()->GetBoundingBox();
	const FTransform Transform = Mesh->GetComponentTransform();
	const FVector2D Middle(Transform.TransformPosition(Box.GetCenter()));
	FVector2D Long(Transform.TransformVector(FVector(Box.GetExtent().X, 0.0, 0.0)));
	FVector2D Wide(Transform.TransformVector(FVector(0.0, Box.GetExtent().Y, 0.0)));
	if (Wide.SizeSquared() > Long.SizeSquared())
	{
		Swap(Long, Wide);   // the fuselage is the longer side
	}
	// Which end is the nose is not known here: the wing on both sides of the middle (swept), the tailplane at both ends
	Shape.From = { Middle - Long, Middle - Wide, Middle - Long * 0.2 - Wide, Middle + Long * 0.2 - Wide, Middle - Long * 0.92 - Wide * 0.33, Middle + Long * 0.92 - Wide * 0.33 };
	Shape.To = { Middle + Long, Middle + Wide, Middle - Long * 0.2 + Wide, Middle + Long * 0.2 + Wide, Middle - Long * 0.92 + Wide * 0.33, Middle + Long * 0.92 + Wide * 0.33 };
	Shape.Middle = Middle;
	Shape.Radius = float(FMath::Sqrt(Long.SizeSquared() + Wide.SizeSquared()));
	Shape.Name = FString::Printf(TEXT("%s (%s, %.0f x %.0f m, at %.1f, %.1f m)"), *Model->GetName(), *Mesh->GetStaticMesh()->GetName(), 2.0 * Long.Size() / 100.0,
		2.0 * Wide.Size() / 100.0, Middle.X / 100.0, Middle.Y / 100.0);
	return Shape;
}

float FHangarTowShape::Clearance(const FHangarTowShape& Other) const
{
	float Best = TNumericLimits<float>::Max();
	for (int32 Index = 0; Index < From.Num(); ++Index)
	{
		for (int32 OtherIndex = 0; OtherIndex < Other.From.Num(); ++OtherIndex)
		{
			Best = FMath::Min(Best, HangarTow::SegmentDistance(From[Index], To[Index], Other.From[OtherIndex], Other.To[OtherIndex]));
		}
	}
	return Best;
}

bool UHangarTowSubsystem::DoesSupportWorldType(const EWorldType::Type WorldType) const
{
	return WorldType == EWorldType::Game || WorldType == EWorldType::PIE;
}

void UHangarTowSubsystem::OnWorldBeginPlay(UWorld& InWorld)
{
	Super::OnWorldBeginPlay(InWorld);
	UTrafficSubsystem* Traffic = InWorld.GetSubsystem<UTrafficSubsystem>();
	if (!Traffic || !MakeSpots())
	{
		return;
	}
	TowTag = FGameplayTag::RequestGameplayTag(FName(TEXT("Route.EHAM.Tow")), false);
	Traffic->OnAircraftEvent.AddDynamic(this, &UHangarTowSubsystem::HandleAircraftEvent);
	TWeakObjectPtr<UHangarTowSubsystem> Self(this);
	Traffic->TowHandler = [Self](AATCAircraft* Aircraft)
	{
		return Self.IsValid() && Self->StartTow(Aircraft);
	};
	// The ones on their stands from the start: now and then one of them too
	FTimerHandle Handle;
	InWorld.GetTimerManager().SetTimer(Handle, FTimerDelegate::CreateWeakLambda(this, [this]()
	{
		UTrafficSubsystem* Traffic = GetWorld()->GetSubsystem<UTrafficSubsystem>();
		const float Chance = HangarTow::CVarTowChance.GetValueOnGameThread() * 0.5f;
		for (AActor* Actor : Traffic ? Traffic->GetAllAircraft() : TArray<AActor*>())
		{
			AATCAircraft* Aircraft = Cast<AATCAircraft>(Actor);
			FString Why;
			if (IsParkedOnStand(Aircraft) && FMath::FRand() < Chance && CanTow(Aircraft->AircraftType) && Pick(Aircraft, FString(), Why))
			{
				UE_LOG(LogATC, Display, TEXT("Hangar tow: %s (parked from the start) picked: %s"), *Aircraft->Identity->Callsign.ToString(), *Why);
			}
		}
	}), 20.f, false);
	InWorld.GetTimerManager().SetTimer(BackTimer, FTimerDelegate::CreateWeakLambda(this, [this]() { CheckTowBacks(); }), 20.f, true);
	UE_LOG(LogATC, Display, TEXT("%s"), *Describe());
}

bool UHangarTowSubsystem::IsParkedOnStand(const AATCAircraft* Aircraft)
{
	// Really on its stand: an arrival has its stand from the start, and its pushback and taxi states are those of a parked one
	// while it lands (live run 21-12-2026: "ATC.Tow any" took a 747 cleared to land on 27 and an E190 on final for 18R). So:
	// not in the air or on a runway, standing still within 15 m of the parking point. Parked from the start or after landing
	if (!Aircraft || !Aircraft->Identity || !Aircraft->Identity->Stand || !Aircraft->PushbackController || !Aircraft->TaxiController || !Aircraft->Movement
		|| Aircraft->IsLanding() || Aircraft->IsTakingOff() || Aircraft->IsGoingAround())
	{
		return false;
	}
	const ETaxiState Taxi = Aircraft->TaxiController->GetState();
	return Aircraft->PushbackController->GetState() == EPushbackState::Parked && (Taxi == ETaxiState::Idle || Taxi == ETaxiState::Arrived)
		&& FMath::Abs(Aircraft->Movement->Speed) < 10.f
		&& FVector::Dist2D(Aircraft->GetActorLocation(), Aircraft->Identity->Stand->GetParkingTransform().GetLocation()) < 1500.f;
}

void UHangarTowSubsystem::Deinitialize()
{
	if (UWorld* World = GetWorld())
	{
		if (UTrafficSubsystem* Traffic = World->GetSubsystem<UTrafficSubsystem>())
		{
			Traffic->OnAircraftEvent.RemoveDynamic(this, &UHangarTowSubsystem::HandleAircraftEvent);
			Traffic->TowHandler = nullptr;
		}
	}
	Super::Deinitialize();
}

bool UHangarTowSubsystem::MakeSpots()
{
	UWorld* World = GetWorld();
	const UAirportData* Airport = World ? UAirportData::FindForWorld(World) : nullptr;
	bSchiphol = Airport && Airport->ICAO == FName(TEXT("EHAM"));
	if (!bSchiphol)
	{
		return false;
	}
	// The ground under each place: the highest static thing that is not a parked model
	FCollisionQueryParams Query(TEXT("HangarTow"), true);
	for (TActorIterator<AStaticMeshActor> It(World); It; ++It)
	{
		if (It->ActorHasTag(FName(TEXT("Hangars.Parked"))))
		{
			Query.AddIgnoredActor(*It);
		}
	}
	for (const HangarTow::FSpotDef& Def : HangarTow::SpotDefs)
	{
		FSpot& Spot = Spots.AddDefaulted_GetRef();
		Spot.Name = Def.Name;
		Spot.Hangar = Def.Hangar;
		Spot.Place = Airport->GeoToMap(Def.Lat, Def.Lon);
		Spot.Yaw = FRotator::NormalizeAxis(Airport->NorthOffsetDeg + Def.BearingDeg);
		FHitResult Hit;
		if (World->LineTraceSingleByObjectType(Hit, Spot.Place + FVector(0.0, 0.0, 10000.0), Spot.Place - FVector(0.0, 0.0, 10000.0), FCollisionObjectQueryParams(ECC_WorldStatic), Query))
		{
			Spot.Place.Z = Hit.ImpactPoint.Z;
		}
	}
	return true;
}

bool UHangarTowSubsystem::CanTow(const UAircraftTypeData* Type, FString* OutWhy)
{
	FString Why;
	if (!Type)
	{
		Why = TEXT("no type");
	}
	else if (HangarTow::IsTurboprop(Type->ICAOType))
	{
		Why = FString::Printf(TEXT("%s has propellers"), *Type->ICAOType.ToString());
	}
	else if (Type->WakeCategory == EWakeCategory::Light)
	{
		Why = FString::Printf(TEXT("%s is no airliner"), *Type->ICAOType.ToString());
	}
	else if (Type->WakeCategory == EWakeCategory::Super)
	{
		Why = FString::Printf(TEXT("%s: no hangar place for an A380 here"), *Type->ICAOType.ToString());
	}
	if (OutWhy)
	{
		*OutWhy = Why;
	}
	return Why.IsEmpty();
}

TArray<FHangarTowShape> UHangarTowSubsystem::Obstacles(int32 ExceptSpot) const
{
	TArray<FHangarTowShape> Shapes;
	for (TActorIterator<AStaticMeshActor> It(GetWorld()); It; ++It)
	{
		if (It->ActorHasTag(FName(TEXT("Hangars.Parked"))) && !It->IsHidden())
		{
			const FHangarTowShape Shape = FHangarTowShape::OfModel(*It);
			if (Shape.From.Num() > 0)
			{
				Shapes.Add(Shape);
			}
		}
	}
	for (int32 Index = 0; Index < Spots.Num(); ++Index)
	{
		const FSpot& Spot = Spots[Index];
		if (Index != ExceptSpot && Spot.For.IsValid() && !Spot.Parked.IsValid())
		{
			FHangarTowShape Kept = FHangarTowShape::OfAircraft(FVector2D(Spot.Place), FVector2D(FRotator(0.f, Spot.Yaw, 0.f).Vector()), Spot.ForType);
			Kept.Name = FString::Printf(TEXT("place %s, kept for %s"), *Spot.Name, Spot.For.IsValid() ? *Spot.For->Identity->Callsign.ToString() : TEXT("?"));
			Shapes.Add(Kept);
		}
	}
	return Shapes;
}

bool UHangarTowSubsystem::Fits(int32 SpotIndex, const UAircraftTypeData* Type, FString* OutWhy) const
{
	const FSpot& Spot = Spots[SpotIndex];
	const FHangarTowShape Shape = FHangarTowShape::OfAircraft(FVector2D(Spot.Place), FVector2D(FRotator(0.f, Spot.Yaw, 0.f).Vector()), Type);
	for (const FHangarTowShape& Other : Obstacles(SpotIndex))
	{
		if (FVector2D::Distance(Other.Middle, Shape.Middle) < Other.Radius + Shape.Radius + HangarTow::WayMargin)
		{
			const float Clear = Shape.Clearance(Other);
			if (Clear < HangarTow::WayMargin)
			{
				if (OutWhy)
				{
					*OutWhy = FString::Printf(TEXT("%s: only %.1f m from a parked aircraft: %s"), *Spot.Name, Clear / 100.f, *Other.Name);
				}
				return false;
			}
		}
	}
	// Clear of the taxiways: no wing or tail over the traffic that passes
	const UTaxiGraphData* Graph = UTaxiGraphData::ForWorld(GetWorld());
	if (Graph)
	{
		for (const FTaxiGraphEdge& Edge : Graph->Edges)
		{
			if (Edge.Kind == ETaxiEdgeKind::LeadIn || Edge.Points.Num() < 2)
			{
				continue;
			}
			for (int32 Point = 1; Point < Edge.Points.Num(); ++Point)
			{
				const FVector2D P0(Edge.Points[Point - 1]), P1(Edge.Points[Point]);
				if (FMath::PointDistToSegment(FVector(Shape.Middle, 0.0), FVector(P0, 0.0), FVector(P1, 0.0)) > Shape.Radius + HangarTow::TaxiwayClear)
				{
					continue;
				}
				for (int32 Line = 0; Line < Shape.From.Num(); ++Line)
				{
					const float Clear = HangarTow::SegmentDistance(Shape.From[Line], Shape.To[Line], P0, P1);
					if (Clear < HangarTow::TaxiwayClear)
					{
						if (OutWhy)
						{
							*OutWhy = FString::Printf(TEXT("%s: its %s only %.1f m from the centreline of %s"), *Spot.Name,
								Line == 0 ? TEXT("fuselage") : Line < 3 ? TEXT("wing") : TEXT("tail"), Clear / 100.f, *Edge.Taxiway.ToString());
						}
						return false;
					}
				}
			}
		}
	}
	return true;
}

bool UHangarTowSubsystem::IsWayClear(const TArray<FVector>& Way, int32 PushPoints, const UAircraftTypeData* Type, const TArray<FHangarTowShape>& Avoid, FString* OutWhy) const
{
	if (Way.Num() < 2)
	{
		return false;
	}
	const float Reach = Type ? FMath::Max(Type->GetLengthCm(), Type->GetHalfSpanCm() * 2.f) : 5000.f;
	for (int32 Index = 1; Index < Way.Num(); ++Index)
	{
		const FVector2D From(Way[Index - 1]), To(Way[Index]);
		const double Length = FVector2D::Distance(From, To);
		if (Length < 1.0)
		{
			continue;
		}
		// Pushed: the nose against the way it goes
		const FVector2D Ahead = (To - From) / Length * (Index < PushPoints ? -1.0 : 1.0);
		const int32 Steps = FMath::Max(1, FMath::CeilToInt(Length / 400.0));
		for (int32 Step = 1; Step <= Steps; ++Step)
		{
			const FVector2D Gear = From + (To - From) * (double(Step) / Steps);
			bool bNear = false;
			for (const FHangarTowShape& Other : Avoid)
			{
				bNear |= FVector2D::Distance(Other.Middle, Gear) < Other.Radius + Reach + HangarTow::WayMargin;
			}
			if (!bNear)
			{
				continue;
			}
			const FHangarTowShape Shape = FHangarTowShape::OfAircraft(Gear, Ahead, Type);
			for (const FHangarTowShape& Other : Avoid)
			{
				if (FVector2D::Distance(Other.Middle, Shape.Middle) >= Other.Radius + Shape.Radius + HangarTow::WayMargin)
				{
					continue;
				}
				const float Clear = Shape.Clearance(Other);
				if (Clear < HangarTow::WayMargin)
				{
					if (OutWhy)
					{
						*OutWhy = FString::Printf(TEXT("%.1f m from a parked aircraft at %.0f, %.0f m"), Clear / 100.f, Gear.X / 100.0, Gear.Y / 100.0);
					}
					return false;
				}
			}
		}
	}
	return true;
}

bool UHangarTowSubsystem::Pick(AATCAircraft* Aircraft, const FString& SpotName, FString& OutWhy)
{
	if (!bSchiphol || !Aircraft || !Aircraft->Identity)
	{
		OutWhy = TEXT("not at Schiphol");
		return false;
	}
	if (!CanTow(Aircraft->AircraftType, &OutWhy))
	{
		return false;
	}
	if (TowOf(Aircraft))
	{
		OutWhy = TEXT("already picked");
		return false;
	}
	TArray<int32> Fitting;
	TArray<FString> Whys;
	for (int32 Index = 0; Index < Spots.Num(); ++Index)
	{
		if (!SpotName.IsEmpty() && Spots[Index].Name != SpotName)
		{
			continue;
		}
		FString Why;
		if (!Spots[Index].IsFree())
		{
			Whys.Add(Spots[Index].Name + TEXT(" taken"));
		}
		else if (!Fits(Index, Aircraft->AircraftType, &Why))
		{
			Whys.Add(Why);
		}
		else
		{
			Fitting.Add(Index);
		}
	}
	if (Fitting.Num() == 0)
	{
		OutWhy = Whys.Num() > 0 ? FString::Join(Whys, TEXT("; ")) : FString::Printf(TEXT("no place %s"), *SpotName);
		return false;
	}
	const int32 Chosen = Fitting[FMath::RandRange(0, Fitting.Num() - 1)];
	FSpot& Spot = Spots[Chosen];
	Spot.For = Aircraft;
	Spot.ForType = Aircraft->AircraftType;
	Aircraft->Identity->bTowToHangar = true;
	FTow& Tow = Tows.AddDefaulted_GetRef();
	Tow.Aircraft = Aircraft;
	Tow.Callsign = Aircraft->Identity->Callsign;
	Tow.Type = Aircraft->AircraftType ? Aircraft->AircraftType->ICAOType.ToString() : FString();
	Tow.Spot = Chosen;
	Tow.State = TEXT("Picked");
	Tow.Since = GetWorld()->GetTimeSeconds();
	OutWhy = FString::Printf(TEXT("%s (%s) to %s at %s"), *Tow.Callsign.ToString(), *Tow.Type, *Spot.Name, *Spot.Hangar);
	UE_LOG(LogATC, Display, TEXT("Hangar tow: picked %s, towed after its turnaround"), *OutWhy);
	return true;
}

bool UHangarTowSubsystem::StartTow(AATCAircraft* Aircraft, FString* OutWhy)
{
	FTow* Tow = TowOf(Aircraft);
	if (!Tow || !Spots.IsValidIndex(Tow->Spot))
	{
		if (OutWhy)
		{
			*OutWhy = TEXT("not picked for a tow");
		}
		return false;
	}
	if (Tow->State != TEXT("Picked") && Tow->State != TEXT("Waiting"))
	{
		if (OutWhy)
		{
			*OutWhy = TEXT("on its way already");
		}
		return true;   // on its way already
	}
	UTrafficSubsystem* Traffic = GetWorld()->GetSubsystem<UTrafficSubsystem>();
	AStand* Stand = Aircraft->Identity->Stand;
	const FSpot& Spot = Spots[Tow->Spot];
	auto Fail = [this, Aircraft, Tow, OutWhy](const FString& Why)
	{
		UE_LOG(LogATC, Warning, TEXT("Hangar tow: %s cannot be towed to %s: %s; it departs as usual"), *Tow->Callsign.ToString(), *Spots[Tow->Spot].Name, *Why);
		if (OutWhy)
		{
			*OutWhy = Why;
		}
		Aircraft->Identity->bTowToHangar = false;
		Free(Aircraft, TEXT("failed"));
		return false;
	};
	if (!Traffic || !Stand)
	{
		return Fail(TEXT("no stand"));
	}
	if (!IsParkedOnStand(Aircraft))
	{
		return Fail(TEXT("not standing on its stand (landing, taxiing or pushing back)"));
	}

	// The way: from one of its pushbacks over the network to the taxiway beside the place and onto it; clear of the parked ones
	TArray<ATaxiRoute*> Fixed;
	for (const FPushbackOption& Option : Stand->PushbackOptions)
	{
		Fixed.Add(Option.Route);
	}
	const TArray<FHangarTowShape> Avoid = Obstacles(Tow->Spot);
	FString FirstRefusal;
	const UAircraftTypeData* Type = Aircraft->AircraftType;
	FString Why;
	const FPlannedDeparture Plan = Traffic->PlanTowFromStand(Stand, Fixed, TowTag, Type, Spot.Place,
		[this, Type, &Avoid, &FirstRefusal](const TArray<FVector>& Way, int32 PushPoints)
		{
			FString Refused;
			const bool bClear = IsWayClear(Way, PushPoints, Type, Avoid, &Refused);
			if (!bClear && FirstRefusal.IsEmpty())
			{
				FirstRefusal = Refused;
			}
			return bClear;
		}, &Why);
	if (!Plan.Taxi)
	{
		return Fail(FirstRefusal.IsEmpty() ? Why : Why + TEXT(", first: ") + FirstRefusal);
	}

	// Nothing that stands or moves close to its pushback now: again in half a minute
	bool bPathClear = true;
	FName Blocker;
	if (const ATaxiRoute* Push = Plan.Push)
	{
		for (AActor* OtherActor : Traffic->GetAllAircraft())
		{
			const AATCAircraft* Other = Cast<AATCAircraft>(OtherActor);
			if (!Other || Other == Aircraft || !Other->Movement->HasPath())
			{
				continue;
			}
			FVector Tail, Nose;
			float HalfSpan = 0.f;
			Other->GetFootprint(Tail, Nose, HalfSpan);
			for (float Distance = 0.f; Distance <= Push->GetLength() && bPathClear; Distance += 1000.f)
			{
				bPathClear = FMath::PointDistToSegment(Push->GetLocationAt(Distance), Tail, Nose) > HalfSpan + 4000.f;
			}
			Blocker = bPathClear ? Blocker : Other->Identity->Callsign;
		}
	}
	if (!bPathClear)
	{
		Plan.Taxi->Destroy();
		if (Plan.bOwnPush && Plan.Push)
		{
			Plan.Push->Destroy();
		}
		Tow->State = TEXT("Waiting");
		Tow->Note = FString::Printf(TEXT("pushback waits for %s"), *Blocker.ToString());
		FTimerHandle Handle;
		TWeakObjectPtr<AATCAircraft> Weak(Aircraft);
		GetWorld()->GetTimerManager().SetTimer(Handle, FTimerDelegate::CreateWeakLambda(this, [this, Weak]()
		{
			if (Weak.IsValid())
			{
				StartTow(Weak.Get());
			}
		}), 30.f, false);
		if (OutWhy)
		{
			*OutWhy = Tow->Note;
		}
		return true;
	}

	// Slowly behind the tug, the last metres slower still
	ATaxiRoute* Route = Plan.Taxi;
	HangarTow::SetTowSpeeds(Route);

	Aircraft->TaxiController->SetTemporaryRoute(Route);
	Aircraft->PushbackController->SetPlannedPushback(Plan.Push, Plan.Face);
	Aircraft->Identity->bRemoveAtRouteEnd = false;
	Aircraft->Identity->AssignedTaxiRoute = Route->RouteTag;
	Aircraft->Identity->bPushbackNeedsApproval = false;
	Aircraft->Identity->bAutoTaxiAfterPushback = true;
	Aircraft->Identity->bWaitForTakeoffClearance = false;
	FPushbackRequest Request;
	for (const FPushbackOption& Option : Stand->PushbackOptions)
	{
		Request.OptionTag = Option.Route == Plan.Push ? Option.OptionTag : Request.OptionTag;
	}
	Request.TaxiRouteAfter = Route;
	Request.bAutoTaxi = true;
	Request.bRequiresApproval = false;
	Request.bTow = true;
	if (!Aircraft->PushbackController->RequestPushback(Request, Stand))
	{
		Aircraft->TaxiController->SetTemporaryRoute(nullptr);
		Aircraft->PushbackController->SetPlannedPushback(nullptr, FString());
		return Fail(TEXT("the pushback was refused"));
	}
	Tow->State = TEXT("Planned");
	Tow->RouteM = Plan.TaxiM;
	Tow->Note = Why;
	Tow->Since = GetWorld()->GetTimeSeconds();
	UE_LOG(LogATC, Display, TEXT("Hangar tow: %s (%s) from %s to %s at %s: %s, %s pushback"), *Tow->Callsign.ToString(), *Tow->Type,
		*Stand->StandTag.ToString(), *Spot.Name, *Spot.Hangar, *Why, Plan.bOwnPush ? TEXT("a planned") : TEXT("the stand's own"));
	if (OutWhy)
	{
		*OutWhy = Why;
	}
	return true;
}

void UHangarTowSubsystem::HandleAircraftEvent(AActor* Actor, FName Callsign, FGameplayTag EventTag, const FString& Detail)
{
	AATCAircraft* Aircraft = Cast<AATCAircraft>(Actor);
	if (!Aircraft || !Aircraft->Identity)
	{
		return;
	}
	FTow* Tow = TowOf(Aircraft);
	if (EventTag == TAG_ATC_Event_Taxi_Arrived)
	{
		if (Tow && Aircraft->PushbackController->GetState() == EPushbackState::Completed)
		{
			if (Tow->bBack)
			{
				ArrivedAtGate(Aircraft);
			}
			else
			{
				Arrived(Aircraft);
			}
		}
		// On its stand after landing: now and then it is towed to a hangar after the turnaround
		else if (!Tow && IsParkedOnStand(Aircraft) && FMath::FRand() < HangarTow::CVarTowChance.GetValueOnGameThread() && CanTow(Aircraft->AircraftType))
		{
			FString Why;
			if (!Pick(Aircraft, FString(), Why))
			{
				UE_LOG(LogATC, Display, TEXT("Hangar tow: %s not: %s"), *Callsign.ToString(), *Why);
			}
		}
	}
	else if (!Tow)
	{
		return;
	}
	else if (EventTag == TAG_ATC_Event_Pushback_State)
	{
		Tow->State = Detail == TEXT("Pushing") ? TEXT("Pushing") : Detail == TEXT("TugConnecting") ? TEXT("Tug connecting") : Tow->State;
	}
	else if (EventTag == TAG_ATC_Event_Pushback_Completed && Tow->bBack)
	{
		// Out of its hangar place: free for the next one
		if (Spots.IsValidIndex(Tow->Spot) && Spots[Tow->Spot].For.Get() == Aircraft)
		{
			Spots[Tow->Spot].For = nullptr;
			Spots[Tow->Spot].ForType = nullptr;
		}
		UE_LOG(LogATC, Display, TEXT("Hangar tow: %s pushed out of %s, %s is free again"), *Callsign.ToString(), *Spots[Tow->Spot].Hangar, *Spots[Tow->Spot].Name);
	}
	else if (EventTag == TAG_ATC_Event_Taxi_State && Detail == TEXT("Taxiing") && Aircraft->PushbackController->GetState() == EPushbackState::Completed)
	{
		if (Tow->State != TEXT("Towing"))
		{
			UE_LOG(LogATC, Display, TEXT("Hangar tow: %s under way to %s, tug %s on the nose gear"), *Callsign.ToString(), Tow->bBack ? *Tow->ToStand.ToString() : *Spots[Tow->Spot].Name,
				*GetNameSafe(GetWorld()->GetSubsystem<UGroundServiceSubsystem>() ? GetWorld()->GetSubsystem<UGroundServiceSubsystem>()->GetTowTug(Aircraft) : nullptr));
		}
		Tow->State = TEXT("Towing");
		Tow->Note.Reset();
	}
	else if (EventTag == TAG_ATC_Event_Taxi_Traffic)
	{
		Tow->Note = Detail;
	}
	else if (EventTag == TAG_ATC_Event_Traffic_Removed && Tow->State != TEXT("Parked"))
	{
		Free(Aircraft, TEXT("removed"));
	}
}

void UHangarTowSubsystem::Arrived(AATCAircraft* Aircraft)
{
	FTow* Tow = TowOf(Aircraft);
	if (!Tow || Tow->State == TEXT("Parking"))
	{
		return;
	}
	const FSpot& Spot = Spots[Tow->Spot];
	const float Off = FVector::Dist2D(Aircraft->GetActorLocation(), Spot.Place) / 100.f;
	const float Turn = FMath::Abs(FRotator::NormalizeAxis(Aircraft->GetActorRotation().Yaw - Spot.Yaw));
	Tow->State = TEXT("Parking");
	Tow->Note = FString::Printf(TEXT("%.1f m from the place, %.0f deg off"), Off, Turn);
	UE_LOG(LogATC, Display, TEXT("Hangar tow: %s on %s at %s (%.1f m from the place, nose %.0f deg off) after %.0f s; the tug lets go"),
		*Tow->Callsign.ToString(), *Spot.Name, *Spot.Hangar, Off, Turn, GetWorld()->GetTimeSeconds() - Tow->Since);
	// The tug lets go (half a minute: the tow bar off, the pin in), drives off round the wing and back over the service roads;
	// then the aircraft stays there as a parked model
	TWeakObjectPtr<AATCAircraft> Weak(Aircraft);
	FTimerHandle Handle;
	GetWorld()->GetTimerManager().SetTimer(Handle, FTimerDelegate::CreateWeakLambda(this, [this, Weak]()
	{
		if (!Weak.IsValid())
		{
			return;
		}
		if (UGroundServiceSubsystem* Ground = GetWorld()->GetSubsystem<UGroundServiceSubsystem>())
		{
			Ground->ReleaseTowTug(Weak.Get());
		}
		FTimerHandle Later;
		GetWorld()->GetTimerManager().SetTimer(Later, FTimerDelegate::CreateWeakLambda(this, [this, Weak]()
		{
			if (Weak.IsValid())
			{
				ParkAsModel(Weak.Get());
			}
		}), 5.f, false);
	}), FMath::FRandRange(12.f, 20.f), false);
}

void UHangarTowSubsystem::ParkAsModel(AATCAircraft* Aircraft)
{
	FTow* Tow = TowOf(Aircraft);
	if (!Tow || !Aircraft->Body || !Aircraft->Body->GetStaticMesh())
	{
		return;
	}
	// The same model in the same place, standing still: the traffic is done with it
	FActorSpawnParameters Params;
	Params.ObjectFlags |= RF_Transient;
	AStaticMeshActor* Model = GetWorld()->SpawnActor<AStaticMeshActor>(AStaticMeshActor::StaticClass(), Aircraft->Body->GetComponentTransform(), Params);
	if (!Model)
	{
		return;
	}
	UStaticMeshComponent* Mesh = Model->GetStaticMeshComponent();
	Mesh->SetMobility(EComponentMobility::Movable);
	Mesh->SetStaticMesh(Aircraft->Body->GetStaticMesh());
	for (int32 Slot = 0; Slot < Aircraft->Body->GetNumMaterials(); ++Slot)
	{
		Mesh->SetMaterial(Slot, Aircraft->Body->GetMaterial(Slot));
	}
	Mesh->SetWorldTransform(Aircraft->Body->GetComponentTransform());
	Mesh->SetCollisionProfileName(Aircraft->Body->GetCollisionProfileName());
	Model->Tags.Add(FName(TEXT("Hangars.Parked")));
	Model->Tags.Add(FName(TEXT("Hangars.Towed")));
	FSpot& Spot = Spots[Tow->Spot];
	Spot.Parked = Model;
	Spot.ParkedCallsign = Tow->Callsign;
	Spot.ParkedType = Aircraft->AircraftType.Get();
	Spot.ParkedTransform = FTransform(FRotator(0.f, Aircraft->GetActorRotation().Yaw, 0.f), Aircraft->GetActorLocation());
	const float BackMinutes = HangarTow::CVarTowBackMinutes.GetValueOnGameThread();
	Spot.BackAt = BackMinutes > 0.f ? GetWorld()->GetTimeSeconds() + BackMinutes * 60.f * FMath::FRandRange(0.6f, 1.4f) : -1.0;
	Spot.For = nullptr;
	Tow->State = TEXT("Parked");
	Tow->Aircraft = nullptr;
	UE_LOG(LogATC, Display, TEXT("Hangar tow: %s parked on %s at %s (%d of %d places taken), %s"), *Tow->Callsign.ToString(), *Spot.Name, *Spot.Hangar,
		GetParkedCount(), Spots.Num(), Spot.BackAt >= 0.0 ? *FString::Printf(TEXT("back to a gate in %.0f min"), (Spot.BackAt - GetWorld()->GetTimeSeconds()) / 60.0) : TEXT("it stays"));
	Aircraft->Remove();
}

UHangarTowSubsystem::FTow* UHangarTowSubsystem::TowOf(const AATCAircraft* Aircraft)
{
	return Aircraft ? Tows.FindByPredicate([Aircraft](const FTow& Tow) { return Tow.Aircraft.Get() == Aircraft && Tow.State != TEXT("Parked") && Tow.State != TEXT("Failed") && Tow.State != TEXT("Done"); }) : nullptr;
}

void UHangarTowSubsystem::Free(const AATCAircraft* Aircraft, const TCHAR* Why)
{
	FTow* Tow = TowOf(Aircraft);
	if (!Tow)
	{
		return;
	}
	if (Spots.IsValidIndex(Tow->Spot) && Spots[Tow->Spot].For.Get() == Aircraft)
	{
		Spots[Tow->Spot].For = nullptr;
		Spots[Tow->Spot].ForType = nullptr;
	}
	if (Tow->bBack)
	{
		if (ATrafficDirector* Director = FindDirector())
		{
			Director->DropTowGate(Tow->Callsign);
		}
	}
	Tow->State = TEXT("Failed");
	Tow->Note = Why;
}

int32 UHangarTowSubsystem::GetParkedCount() const
{
	int32 Count = 0;
	for (const FSpot& Spot : Spots)
	{
		Count += Spot.Parked.IsValid() ? 1 : 0;
	}
	return Count;
}

FString UHangarTowSubsystem::Describe() const
{
	if (!bSchiphol)
	{
		return TEXT("Hangar tow: only at Schiphol");
	}
	FString Text = FString::Printf(TEXT("Hangar tow: %d places, chance %.2f, %.0f kt"), Spots.Num(), HangarTow::CVarTowChance.GetValueOnGameThread(),
		HangarTow::CVarTowSpeedKt.GetValueOnGameThread());
	for (const FSpot& Spot : Spots)
	{
		Text += FString::Printf(TEXT("\n  %s (%s) at %.1f, %.1f m, nose %.0f: %s"), *Spot.Name, *Spot.Hangar, Spot.Place.X / 100.0, Spot.Place.Y / 100.0,
			Spot.Yaw, Spot.Parked.IsValid() ? *FString::Printf(TEXT("%s parked%s"), *Spot.ParkedCallsign.ToString(),
				Spot.BackAt >= 0.0 ? *FString::Printf(TEXT(", back to a gate in %.0f min"), FMath::Max(Spot.BackAt - GetWorld()->GetTimeSeconds(), 0.0) / 60.0) : TEXT(""))
			: Spot.For.IsValid() ? *FString::Printf(TEXT("kept for %s"), *Spot.For->Identity->Callsign.ToString()) : TEXT("free"));
		// Whether an A320 would fit there now (debug: what is in the way)
		FString Why;
		if (!Spot.Parked.IsValid() && !Spot.For.IsValid() && !Fits(int32(&Spot - Spots.GetData()), nullptr, &Why))
		{
			Text += FString::Printf(TEXT(", but %s"), *Why);
		}
	}
	const UGroundServiceSubsystem* Ground = GetWorld() ? GetWorld()->GetSubsystem<UGroundServiceSubsystem>() : nullptr;
	for (const FTow& Tow : Tows)
	{
		const AATCAircraft* Aircraft = Tow.Aircraft.Get();
		const AGroundVehicle* Tug = Ground && Aircraft ? Ground->GetTowTug(Aircraft) : nullptr;
		Text += FString::Printf(TEXT("\n  %s %s %s %s: %s%s, route %.0f m, tug %s, %.0f kt, %.0f s%s%s"), *Tow.Callsign.ToString(), *Tow.Type,
			Tow.bBack ? TEXT("back from") : TEXT("->"), Spots.IsValidIndex(Tow.Spot) ? *Spots[Tow.Spot].Name : TEXT("?"),
			Tow.bBack ? *FString::Printf(TEXT("to %s, %s"), *Tow.ToStand.ToString(), *Tow.State) : *Tow.State,
			Aircraft && Aircraft->Identity->Stand ? *FString::Printf(TEXT(" from %s"), *Aircraft->Identity->Stand->StandTag.ToString()) : TEXT(""),
			Tow.RouteM, Tug ? *Tug->GetName() : TEXT("-"), Aircraft ? Aircraft->Movement->Speed / ATCUnits::KnotsToCms : 0.0,
			GetWorld()->GetTimeSeconds() - Tow.Since, Tow.Note.IsEmpty() ? TEXT("") : TEXT(", "), *Tow.Note);
	}
	if (Ground)
	{
		Text += FString::Printf(TEXT("\n  tugs on their way back over the roads: %d"), Ground->GetReturningTugs());
	}
	return Text;
}

ATrafficDirector* UHangarTowSubsystem::FindDirector() const
{
	for (TActorIterator<ATrafficDirector> It(GetWorld()); It; ++It)
	{
		return *It;
	}
	return nullptr;
}

void UHangarTowSubsystem::CheckTowBacks()
{
	const double Now = GetWorld()->GetTimeSeconds();
	for (int32 Index = 0; Index < Spots.Num(); ++Index)
	{
		FSpot& Spot = Spots[Index];
		if (Spot.Parked.IsValid() && Spot.BackAt >= 0.0 && Now >= Spot.BackAt)
		{
			FString Why;
			if (!StartTowBack(Index, &Why))
			{
				Spot.BackAt = Now + 300.0;   // again in 5 minutes (no free gate, someone in the way)
				UE_LOG(LogATC, Display, TEXT("Hangar tow: %s on %s not back yet: %s; again in 5 min"), *Spot.ParkedCallsign.ToString(), *Spot.Name, *Why);
			}
		}
	}
}

bool UHangarTowSubsystem::StartTowBack(int32 SpotIndex, FString* OutWhy)
{
	auto Fail = [OutWhy](const FString& Why)
	{
		if (OutWhy)
		{
			*OutWhy = Why;
		}
		return false;
	};
	if (!Spots.IsValidIndex(SpotIndex))
	{
		return Fail(TEXT("no such place"));
	}
	FSpot& Spot = Spots[SpotIndex];
	UAircraftTypeData* Type = Spot.ParkedType.Get();
	if (!Spot.Parked.IsValid() || !Type || Spot.ParkedCallsign.IsNone())
	{
		return Fail(FString::Printf(TEXT("%s: no aircraft towed there"), *Spot.Name));
	}
	UWorld* World = GetWorld();
	UTrafficSubsystem* Traffic = World->GetSubsystem<UTrafficSubsystem>();
	ATrafficDirector* Director = FindDirector();
	if (!Traffic || !Director)
	{
		return Fail(TEXT("no traffic"));
	}
	// A new flight of its airline (live run 22-12-2026: with its old callsign a departure timer of its last flight still went off
	// and the director sent it to the runway while the tug pulled it to its gate)
	const FString Airline = Spot.ParkedCallsign.ToString().Left(3);
	FName Callsign;
	for (int32 Try = 0; Try < 50 && (Callsign.IsNone() || Callsign == Spot.ParkedCallsign || Traffic->FindAircraft(Callsign)); ++Try)
	{
		Callsign = FName(*FString::Printf(TEXT("%s%d"), *Airline, FMath::RandRange(100, 1999)));
	}
	FString GateWhy, Why;
	const FGameplayTag StandTag = Director->KeepGateForTow(Callsign, Type, &GateWhy);
	if (!StandTag.IsValid())
	{
		return Fail(GateWhy);
	}
	const FTransform Place = Spot.ParkedTransform;
	const FPlannedDeparture Plan = Traffic->PlanTowToStand(Place, StandTag, TowTag, Type, &Why);
	// Out of its place clear of the parked ones around it (not its own model): the push and the first 600 m
	FString Blocked;
	bool bClear = Plan.Taxi && Plan.Push;
	if (bClear)
	{
		TArray<FHangarTowShape> Avoid = Obstacles(SpotIndex);
		const FString Own = Spot.Parked->GetName() + TEXT(" ");
		Avoid.RemoveAll([&Own](const FHangarTowShape& Shape) { return Shape.Name.StartsWith(Own); });
		TArray<FVector> Way;
		for (float Distance = 0.f; Distance < Plan.Push->GetLength(); Distance += 200.f)
		{
			Way.Add(Plan.Push->GetLocationAt(Distance));
		}
		Way.Add(Plan.Push->GetLocationAt(Plan.Push->GetLength()));
		const int32 PushPoints = Way.Num();
		for (float Distance = 400.f; Distance < FMath::Min(Plan.Taxi->GetLength(), 60000.f); Distance += 400.f)
		{
			Way.Add(Plan.Taxi->GetLocationAt(Distance));
		}
		bClear = IsWayClear(Way, PushPoints, Type, Avoid, &Blocked);
	}
	if (!bClear)
	{
		if (Plan.Taxi)
		{
			Plan.Taxi->Destroy();
		}
		if (Plan.bOwnPush && Plan.Push)
		{
			Plan.Push->Destroy();
		}
		Director->DropTowGate(Callsign);
		return Fail(Plan.Taxi ? FString::Printf(TEXT("its way out of %s: %s"), *Spot.Name, *Blocked) : Why);
	}

	// The aircraft again in place of the model, cold and dark
	FActorSpawnParameters Params;
	Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	Params.bDeferConstruction = true;
	const TSubclassOf<AATCAircraft> Class = Director->GetAircraftClass();
	AATCAircraft* Aircraft = World->SpawnActor<AATCAircraft>(Class ? Class.Get() : AATCAircraft::StaticClass(), Place, Params);
	if (!Aircraft)
	{
		Plan.Taxi->Destroy();
		Plan.Push->Destroy();
		Director->DropTowGate(Callsign);
		return Fail(TEXT("the aircraft could not be made"));
	}
	Aircraft->AircraftType = Type;
	Aircraft->Identity->Callsign = Callsign;
	Aircraft->Identity->AssignedTaxiRoute = Plan.Taxi->RouteTag;
	Aircraft->Identity->bRemoveAtRouteEnd = false;
	Aircraft->Identity->bAutoTaxiAfterPushback = true;
	Aircraft->Identity->bPushbackNeedsApproval = false;
	Aircraft->Identity->bWaitForTakeoffClearance = false;
	Aircraft->FinishSpawning(Place);
	Spot.Parked->Destroy();
	Spot.Parked = nullptr;
	Spot.For = Aircraft;
	Spot.ForType = Type;
	Spot.BackAt = -1.0;
	Director->StartTowIn(Aircraft);

	HangarTow::SetTowSpeeds(Plan.Taxi);
	Aircraft->TaxiController->SetTemporaryRoute(Plan.Taxi);
	Aircraft->PushbackController->SetPlannedPushback(Plan.Push, Plan.Face);
	UGroundServiceSubsystem* Ground = World->GetSubsystem<UGroundServiceSubsystem>();
	const bool bTug = Ground && Ground->BringHangarTug(Aircraft);
	FTow& Tow = Tows.AddDefaulted_GetRef();
	Tow.Aircraft = Aircraft;
	Tow.Callsign = Callsign;
	Tow.Type = Type->ICAOType.ToString();
	Tow.Spot = SpotIndex;
	Tow.bBack = true;
	Tow.ToStand = StandTag;
	Tow.State = TEXT("Planned");
	Tow.RouteM = Plan.TaxiM;
	Tow.Note = Why;
	Tow.Since = World->GetTimeSeconds();
	FPushbackRequest Request;
	Request.TaxiRouteAfter = Plan.Taxi;
	Request.bAutoTaxi = true;
	Request.bRequiresApproval = false;
	Request.bTow = true;
	if (!Aircraft->PushbackController->RequestPushback(Request, nullptr))
	{
		Free(Aircraft, TEXT("the pushback was refused"));
		Spot.For = nullptr;
		Aircraft->Remove();
		return Fail(TEXT("the pushback was refused"));
	}
	const FString Text = FString::Printf(TEXT("%s (%s) from %s at %s back to %s: %s, %s, tug %s"), *Callsign.ToString(), *Tow.Type, *Spot.Name, *Spot.Hangar,
		*GateWhy, *Why, Plan.Face.IsEmpty() ? TEXT("pushed out") : *FString::Printf(TEXT("pushed out facing %s"), *Plan.Face), bTug ? TEXT("on its way") : TEXT("none (no ground vehicles)"));
	UE_LOG(LogATC, Display, TEXT("Hangar tow: %s"), *Text);
	if (OutWhy)
	{
		*OutWhy = Text;
	}
	return true;
}

void UHangarTowSubsystem::ArrivedAtGate(AATCAircraft* Aircraft)
{
	FTow* Tow = TowOf(Aircraft);
	if (!Tow)
	{
		return;
	}
	const AStand* Stand = Aircraft->Identity->Stand;
	const FTransform Park = Stand ? Stand->GetParkingTransform() : Aircraft->GetActorTransform();
	const float Off = FVector::Dist2D(Aircraft->GetActorLocation(), Park.GetLocation()) / 100.f;
	const float Turn = FMath::Abs(FRotator::NormalizeAxis(Aircraft->GetActorRotation().Yaw - Park.Rotator().Yaw));
	Tow->State = TEXT("Done");
	Tow->Note = FString::Printf(TEXT("on %s, %.1f m from the parking point, nose %.0f deg off"), *Tow->ToStand.ToString(), Off, Turn);
	UE_LOG(LogATC, Display, TEXT("Hangar tow: %s back from the hangar on %s (%.1f m from the parking point, nose %.0f deg off) after %.0f s; the tug lets go"),
		*Tow->Callsign.ToString(), *Tow->ToStand.ToString(), Off, Turn, GetWorld()->GetTimeSeconds() - Tow->Since);
	Tow->Aircraft = nullptr;
	// Parked on its stand like any other: the traffic takes it over (turnaround, departure)
	Aircraft->PushbackController->ResetAfterTow();
	if (ATrafficDirector* Director = FindDirector())
	{
		Director->TowedOntoGate(Aircraft);
	}
	// The tug lets go (the tow bar off, the pin in) and drives off to the side, round the wing and back to its hangar
	TWeakObjectPtr<AATCAircraft> Weak(Aircraft);
	FTimerHandle Handle;
	GetWorld()->GetTimerManager().SetTimer(Handle, FTimerDelegate::CreateWeakLambda(this, [this, Weak]()
	{
		UGroundServiceSubsystem* Ground = GetWorld()->GetSubsystem<UGroundServiceSubsystem>();
		if (Weak.IsValid() && Ground)
		{
			Ground->ReleaseTowTug(Weak.Get(), true);
		}
	}), FMath::FRandRange(12.f, 20.f), false);
}
