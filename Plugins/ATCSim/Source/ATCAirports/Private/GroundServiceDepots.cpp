#include "GroundServiceSubsystem.h"
#include "AircraftIdentityComponent.h"
#include "ATCAircraft.h"
#include "ATCUnits.h"
#include "GroundDepots.h"
#include "GroundVehicle.h"
#include "RoadNetworkData.h"
#include "RoadTrafficSubsystem.h"
#include "Stand.h"
#include "Engine/Engine.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "HAL/IConsoleManager.h"
#include "TimerManager.h"
#include "Algo/Reverse.h"

// 15-12-2026 the user: "every vehicle must have a task and a destination: fuel to aircraft that need fuel, catering before departure;
// they return to their depots". The fuel trucks and the catering park at their depots (GroundDepots.h). When an aircraft has parked,
// the nearest free one comes over the roads round the buildings, works at the aircraft and drives back, or straight on to the next
// aircraft that waits for one.

namespace
{
	constexpr float DepotRoadSpeed = 0.8f;   // of the road's speed: a heavy truck
	constexpr float SlotFirstCm = 1500.f;   // the first parking place this far from the depot's road node
	constexpr float SlotGapCm = 300.f;    // between two parked ones
	constexpr float SlotRightCm = 550.f;    // beside the road, clear of its lane

	FString JobName(EGroundJob Job)
	{
		return Job == EGroundJob::Fuel ? TEXT("Tankwagen") : TEXT("Catering");
	}
}

static FAutoConsoleCommandWithWorldAndArgs CmdGroundTasks(TEXT("ATC.GroundTasks"),
	TEXT("The depots of the fuel trucks and the catering, and what each one does (where it drives to, which aircraft). look [fuel|catering] [n] [height m | tower [fov]]: the top view over the n-th aircraft one works at, or from the tower"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World)
	{
		const UGroundServiceSubsystem* Service = World ? World->GetSubsystem<UGroundServiceSubsystem>() : nullptr;
		if (!Service)
		{
			return;
		}
		if (Args.Num() > 0 && Args[0] == TEXT("look"))
		{
			const TArray<FName> Served = Service->GetServedCallsigns(Args.Num() > 1 && Args[1] == TEXT("catering") ? EGroundJob::Catering : EGroundJob::Fuel);
			const int32 N = Args.Num() > 2 ? FCString::Atoi(*Args[2]) : 0;
			if (Served.IsValidIndex(N) && GEngine)
			{
				if (Args.Num() > 3 && Args[3] == TEXT("tower"))
				{
					GEngine->Exec(World, *FString::Printf(TEXT("ATC.LookAt %s %s"), *Served[N].ToString(), Args.Num() > 4 ? *Args[4] : TEXT("5")));
				}
				else
				{
					GEngine->Exec(World, *FString::Printf(TEXT("ATC.TopView follow %s %s"), *Served[N].ToString(), Args.Num() > 3 ? *Args[3] : TEXT("70")));
				}
			}
			else
			{
				UE_LOG(LogATC, Warning, TEXT("GroundTasks: no aircraft %d with one at work (%d)"), N, Served.Num());
			}
			return;
		}
		TArray<FString> Lines;
		Service->DescribeDepots().ParseIntoArrayLines(Lines);
		for (const FString& Line : Lines)
		{
			UE_LOG(LogATC, Display, TEXT("GroundTasks: %s"), *Line);
		}
	}));

void UGroundServiceSubsystem::SetupDepots()
{
	Depots.Reset();
	const URoadNetworkData* Roads = URoadNetworkData::ForWorld(GetWorld());
	if (!Roads || Roads->Nodes.Num() == 0)
	{
		return;
	}
	for (const FGroundDepot& Source : GroundDepots)
	{
		if (Source.Pool <= 0)
		{
			continue;
		}
		const FString Lives(Source.Models);
		FDepot& Depot = Depots.AddDefaulted_GetRef();
		Depot.Name = Source.Name;
		Depot.Job = Lives.Contains(TEXT("Tankwagen")) ? EGroundJob::Fuel : EGroundJob::Catering;
		// The road node of the depot; its parking places beside its roads, from the node outwards
		const FVector Where(Source.X * 100.f, Source.Y * 100.f, 0.f);
		int32 Node = INDEX_NONE;
		double Best = TNumericLimits<double>::Max();
		for (int32 Index = 0; Index < Roads->Nodes.Num(); ++Index)
		{
			const double Dist = FVector::DistSquared2D(Roads->Nodes[Index].Location, Where);
			if (Dist < Best && Roads->Nodes[Index].Edges.Num() > 0)
			{
				Best = Dist;
				Node = Index;
			}
		}
		if (Node == INDEX_NONE)
		{
			continue;
		}
		const int32 Wanted = Source.Pool + 4;
		const UStaticMesh* Mesh = Model(Depot.Job == EGroundJob::Fuel ? TEXT("Tankwagen") : TEXT("Catering"));
		const float SlotStepCm = (Mesh ? float(Mesh->GetBoundingBox().GetSize().X) : 1000.f) + SlotGapCm;
		// Beside the roads from the node outwards, the nearest roads first (within 300 m): places on the right, facing away
		// from the depot, one length and 3 m apart, not within 10 m of a junction
		TArray<int32> Open = { Node };
		TSet<int32> SeenNodes = { Node }, SeenEdges;
		for (int32 Head = 0; Head < Open.Num() && Depot.Slots.Num() < Wanted; ++Head)
		{
			const int32 From = Open[Head];
			for (const int32 EdgeIndex : Roads->Nodes[From].Edges)
			{
				bool bSeen = false;
				SeenEdges.Add(EdgeIndex, &bSeen);
				const FRoadEdge& Edge = Roads->Edges[EdgeIndex];
				const int32 To = Edge.A == From ? Edge.B : Edge.A;
				if (bSeen || Edge.bTunnel || Edge.Kind == TEXT("lvnl"))
				{
					continue;
				}
				if (!SeenNodes.Contains(To))
				{
					SeenNodes.Add(To);
					Open.Add(To);
				}
				TArray<FVector> Line = Edge.Points;
				if (Edge.A != From)
				{
					Algo::Reverse(Line);
				}
				float Walked = 0.f;
				float Next = From == Node ? SlotFirstCm : 1000.f;
				for (int32 Index = 1; Index < Line.Num() && Depot.Slots.Num() < Wanted; ++Index)
				{
					const float Length = float(FVector::Dist2D(Line[Index - 1], Line[Index]));
					const FVector Direction = (Line[Index] - Line[Index - 1]).GetSafeNormal2D();
					while (Next <= Walked + Length && Depot.Slots.Num() < Wanted && Next < Edge.LengthCm - 1000.f)
					{
						const FVector Point = FMath::Lerp(Line[Index - 1], Line[Index], (Next - Walked) / FMath::Max(Length, 1.f));
						if (FVector::DistSquared2D(Point, Roads->Nodes[Node].Location) < FMath::Square(30000.f))
						{
							Depot.Slots.Add(FTransform(Direction.Rotation(), URoadNetworkData::RightOf(Point, Direction, SlotRightCm)));
						}
						Next += SlotStepCm;
					}
					Walked += Length;
				}
			}
		}
		Depot.Taken.Init(false, Depot.Slots.Num());
		// The vehicles of the depot, parked
		const int32 DepotIndex = Depots.Num() - 1;
		for (int32 Slot = 0; Slot < FMath::Min(Source.Pool, Depot.Slots.Num()); ++Slot)
		{
			AGroundVehicle* Vehicle = Spawn(Depot.Job, false, Slot, Depot.Slots[Slot].GetLocation(), Depot.Slots[Slot].Rotator().Yaw);
			if (!Vehicle)
			{
				break;
			}
			Vehicle->Tags.Add(TEXT("ATC.DepotVehicle"));
			FDepotVehicle& Entry = DepotVehicles.AddDefaulted_GetRef();
			Entry.Vehicle = Vehicle;
			Entry.Job = Depot.Job;
			Entry.Depot = DepotIndex;
			Entry.Slot = Slot;
			Depot.Taken[Slot] = true;
		}
		UE_LOG(LogATC, Display, TEXT("Ground service: depot %s, %d %s, %d places beside the road at (%.0f, %.0f) m"), *Depot.Name,
			Depot.Taken.FilterByPredicate([](bool b) { return b; }).Num(), *JobName(Depot.Job), Depot.Slots.Num(),
			Roads->Nodes[Node].Location.X / 100.f, Roads->Nodes[Node].Location.Y / 100.f);
	}
}

UGroundServiceSubsystem::FDepotVehicle* UGroundServiceSubsystem::FindDepotVehicle(const AGroundVehicle* Vehicle)
{
	return Vehicle ? DepotVehicles.FindByPredicate([Vehicle](const FDepotVehicle& Each) { return Each.Vehicle.Get() == Vehicle; }) : nullptr;
}

void UGroundServiceSubsystem::CallFromDepot(FGroundCrew& Crew, int32 Index)
{
	if (!Crew.Units.IsValidIndex(Index) || Crew.Units[Index].Vehicle.IsValid() || !Crew.Aircraft.IsValid())
	{
		return;
	}
	const EGroundJob Job = DepotJobOf(Crew.Units[Index].Job);
	const FVector Target = Crew.Origin.GetLocation();
	// The one that was called when the aircraft landed, and waits near the stand
	if (FDepotVehicle* Staged = DepotVehicles.FindByPredicate([&Crew, Job](const FDepotVehicle& Each) { return Each.bStaging && Each.Job == Job && Each.Stand == Crew.Stand && Each.Vehicle.IsValid(); }))
	{
		Dispatch(*Staged, Crew, Index, {});
		return;
	}
	FDepotVehicle* Best = nullptr;
	double BestDist = TNumericLimits<double>::Max();
	for (FDepotVehicle& Entry : DepotVehicles)
	{
		const AGroundVehicle* Vehicle = Entry.Vehicle.Get();
		if (Vehicle && Entry.Job == Job && (Entry.State == 0 || Entry.State == 3))
		{
			const double Dist = FVector::DistSquared2D(Vehicle->GetActorLocation(), Target);
			if (Dist < BestDist)
			{
				BestDist = Dist;
				Best = &Entry;
			}
		}
	}
	if (!Best)
	{
		Waiting.AddUnique({ Crew.Stand, Index });
		return;
	}
	Dispatch(*Best, Crew, Index, {});
}

void UGroundServiceSubsystem::Dispatch(FDepotVehicle& Entry, FGroundCrew& Crew, int32 Index, const TArray<FVector>& Depart)
{
	AGroundVehicle* Vehicle = Entry.Vehicle.Get();
	FGroundUnit& Unit = Crew.Units[Index];
	if (!Vehicle)
	{
		return;
	}
	if (Entry.Slot != INDEX_NONE)
	{
		Depots[Entry.Depot].Taken[Entry.Slot] = false;
		Entry.Slot = INDEX_NONE;
	}
	Entry.State = 1;
	Entry.bStaging = false;
	Entry.Stand = Crew.Stand;
	Entry.Unit = Index;
	Entry.Callsign = Crew.Aircraft.IsValid() ? Crew.Aircraft->Identity->Callsign : NAME_None;
	const int32 JobId = ++Entry.JobId;
	Unit.Vehicle = Vehicle;
	Unit.bAtWork = false;
	Vehicle->SetWorking(false);
	// Off the road at the equipment area beside the nose, then the way the crew's vehicles go to their work
	TArray<FVector> Approach = { Crew.Origin.TransformPosition(Unit.Wait) };
	for (const FVector& Local : Unit.Way)
	{
		Approach.Add(Crew.Origin.TransformPosition(Local));
	}
	Approach.Add(Crew.Origin.TransformPosition(Unit.Work));
	TWeakObjectPtr<UGroundServiceSubsystem> Self(this);
	TWeakObjectPtr<AGroundVehicle> Weak(Vehicle);
	auto Arrived = [Self, Weak, JobId]()
	{
		if (UGroundServiceSubsystem* Service = Self.Get())
		{
			Service->ArrivedAtJob(Weak, JobId);
		}
	};
	URoadTrafficSubsystem* Road = GetWorld()->GetSubsystem<URoadTrafficSubsystem>();
	if (!Road || !Road->SendErrand(Vehicle, Depart, Approach, DepotRoadSpeed, Arrived))
	{
		// No way over the roads: it does not go straight over the apron, but stays parked where it is and is free again
		// (21-12-2026 user spec "ground vehicle road network": "if no route exists, keep the vehicle parked")
		UE_LOG(LogATC, Warning, TEXT("Ground service: no road for the %s to %s: it stays parked at (%.0f, %.0f) m"), *JobName(Entry.Job), *Entry.Callsign.ToString(),
			Vehicle->GetActorLocation().X / 100.f, Vehicle->GetActorLocation().Y / 100.f);
		Unit.Vehicle = nullptr;
		Entry.State = 3;
		Entry.Stand = nullptr;
		Entry.Unit = INDEX_NONE;
		Entry.Callsign = NAME_None;
		++Entry.JobId;
	}
}

void UGroundServiceSubsystem::ArrivedAtJob(TWeakObjectPtr<AGroundVehicle> Weak, int32 JobId)
{
	AGroundVehicle* Vehicle = Weak.Get();
	FDepotVehicle* Entry = FindDepotVehicle(Vehicle);
	if (!Entry || Entry->State != 1 || Entry->JobId != JobId)
	{
		return;
	}
	FGroundCrew* Crew = Crews.FindByPredicate([Entry](const FGroundCrew& Each) { return Each.Stand == Entry->Stand; });
	if (!Crew || !Crew->Units.IsValidIndex(Entry->Unit) || Crew->Units[Entry->Unit].Vehicle.Get() != Vehicle)
	{
		JobDone(Weak, JobId);   // the aircraft has gone
		return;
	}
	Entry->State = 2;
	Crew->Units[Entry->Unit].bAtWork = true;
	Vehicle->SetWorking(true);
	// Fuel 3 to 5 minutes, catering 4 to 6: a turnaround here is 4 to 12 minutes (when the doors close it goes anyway)
	const float Seconds = Entry->Job == EGroundJob::Fuel ? FMath::FRandRange(180.f, 300.f) : FMath::FRandRange(240.f, 360.f);
	FTimerHandle Handle;
	GetWorld()->GetTimerManager().SetTimer(Handle, FTimerDelegate::CreateWeakLambda(this, [this, Weak, JobId]() { JobDone(Weak, JobId); }), Seconds, false);
}

void UGroundServiceSubsystem::JobDone(TWeakObjectPtr<AGroundVehicle> Weak, int32 JobId)
{
	AGroundVehicle* Vehicle = Weak.Get();
	FDepotVehicle* Entry = FindDepotVehicle(Vehicle);
	if (!Entry || (Entry->State != 1 && Entry->State != 2) || Entry->JobId != JobId)
	{
		return;
	}
	// Back the way it came: off the fuselage, the way backwards, the equipment area
	TArray<FVector> Depart;
	bool bBackOff = false;
	FGroundCrew* Crew = Crews.FindByPredicate([Entry](const FGroundCrew& Each) { return Each.Stand == Entry->Stand; });
	if (Crew && Crew->Units.IsValidIndex(Entry->Unit) && Crew->Units[Entry->Unit].Vehicle.Get() == Vehicle)
	{
		FGroundUnit& Unit = Crew->Units[Entry->Unit];
		if (Entry->State == 2)
		{
			for (int32 Step = Unit.Way.Num() - 1; Step >= 0; --Step)
			{
				Depart.Add(Crew->Origin.TransformPosition(Unit.Way[Step]));
			}
			Depart.Add(Crew->Origin.TransformPosition(Unit.Wait));
			bBackOff = FMath::IsNearlyEqual(Unit.WorkYaw, -90.f, 1.f) && Depart.Num() > 1;
		}
		Unit.Vehicle = nullptr;
		Unit.bAtWork = false;
	}
	Vehicle->SetWorking(false);
	Entry->State = 3;
	Entry->bStaging = false;
	Entry->Stand = nullptr;
	Entry->Unit = INDEX_NONE;
	Entry->Callsign = NAME_None;
	++Entry->JobId;
	if (bBackOff)
	{
		const FVector Off = Depart[0];
		Depart.RemoveAt(0);
		TWeakObjectPtr<UGroundServiceSubsystem> Self(this);
		Vehicle->Drive({ Off }, 5.f, true, [Self, Weak, Depart]()
		{
			if (UGroundServiceSubsystem* Service = Self.Get())
			{
				Service->NextJobOrHome(Weak, Depart);
			}
		});
	}
	else
	{
		NextJobOrHome(Weak, Depart);
	}
}

void UGroundServiceSubsystem::NextJobOrHome(TWeakObjectPtr<AGroundVehicle> Weak, const TArray<FVector>& Depart)
{
	AGroundVehicle* Vehicle = Weak.Get();
	FDepotVehicle* Entry = FindDepotVehicle(Vehicle);
	if (!Entry || Entry->State != 3)
	{
		return;
	}
	// The nearest aircraft that waits for this kind
	Waiting.RemoveAll([this](const TPair<TWeakObjectPtr<AStand>, int32>& Job)
	{
		const FGroundCrew* Crew = Crews.FindByPredicate([&Job](const FGroundCrew& Each) { return Each.Stand == Job.Key; });
		return !Crew || !Crew->Aircraft.IsValid() || !Crew->Units.IsValidIndex(Job.Value) || Crew->Units[Job.Value].Vehicle.IsValid()
			|| !IsDepotJob(Crew->Units[Job.Value].Job);
	});
	int32 Best = INDEX_NONE;
	double BestDist = TNumericLimits<double>::Max();
	for (int32 Index = 0; Index < Waiting.Num(); ++Index)
	{
		const FGroundCrew* Crew = Crews.FindByPredicate([this, Index](const FGroundCrew& Each) { return Each.Stand == Waiting[Index].Key; });
		if (Crew && DepotJobOf(Crew->Units[Waiting[Index].Value].Job) == Entry->Job)
		{
			const double Dist = FVector::DistSquared2D(Crew->Origin.GetLocation(), Vehicle->GetActorLocation());
			if (Dist < BestDist)
			{
				BestDist = Dist;
				Best = Index;
			}
		}
	}
	if (Best != INDEX_NONE)
	{
		const TPair<TWeakObjectPtr<AStand>, int32> Job = Waiting[Best];
		Waiting.RemoveAt(Best);
		FGroundCrew* Crew = Crews.FindByPredicate([&Job](const FGroundCrew& Each) { return Each.Stand == Job.Key; });
		Dispatch(*Entry, *Crew, Job.Value, Depart);
		return;
	}
	// Home: a free place at its depot; none free (one that was at work at the start), then it goes in and is gone
	FDepot* Depot = Depots.IsValidIndex(Entry->Depot) ? &Depots[Entry->Depot] : nullptr;
	const int32 Slot = Depot ? Depot->Taken.Find(false) : INDEX_NONE;
	if (!Depot || Depot->Slots.Num() == 0)
	{
		return;
	}
	const FTransform Place = Depot->Slots[Slot != INDEX_NONE ? Slot : 0];
	if (Slot != INDEX_NONE)
	{
		Depot->Taken[Slot] = true;
		Entry->Slot = Slot;
	}
	const FVector Ahead = Place.GetRotation().GetForwardVector().GetSafeNormal2D();
	const TArray<FVector> Approach = { Place.GetLocation() - Ahead * 900.f, Place.GetLocation() };
	const int32 JobId = Entry->JobId;
	TWeakObjectPtr<UGroundServiceSubsystem> Self(this);
	auto Parked = [Self, Weak, JobId]()
	{
		UGroundServiceSubsystem* Service = Self.Get();
		FDepotVehicle* Now = Service ? Service->FindDepotVehicle(Weak.Get()) : nullptr;
		if (!Now || Now->State != 3 || Now->JobId != JobId)
		{
			return;
		}
		if (Now->Slot == INDEX_NONE)
		{
			if (URoadTrafficSubsystem* Road = Service->GetWorld()->GetSubsystem<URoadTrafficSubsystem>())
			{
				Road->RemoveErrand(Weak.Get());
			}
			Weak->Destroy();
			Service->DepotVehicles.RemoveAll([Weak](const FDepotVehicle& Each) { return Each.Vehicle == Weak; });
			return;
		}
		Now->State = 0;
	};
	URoadTrafficSubsystem* Road = GetWorld()->GetSubsystem<URoadTrafficSubsystem>();
	if (!Road || !Road->SendErrand(Vehicle, Depart, Approach, DepotRoadSpeed, Parked))
	{
		// No way over the roads from here: it is put back at its depot
		Vehicle->StopDriving();
		Vehicle->SetActorLocationAndRotation(Place.GetLocation(), Place.Rotator());
		Parked();
	}
}

void UGroundServiceSubsystem::CallAhead(AATCAircraft* Aircraft)
{
	AStand* Stand = Aircraft ? Aircraft->Identity->Stand.Get() : nullptr;
	URoadTrafficSubsystem* Road = GetWorld()->GetSubsystem<URoadTrafficSubsystem>();
	if (!Stand || !Road)
	{
		return;
	}
	const FVector Target = Stand->GetActorLocation();
	for (const EGroundJob Job : { EGroundJob::Fuel, EGroundJob::Catering })
	{
		if (DepotVehicles.ContainsByPredicate([Stand, Job](const FDepotVehicle& Each) { return Each.Job == Job && Each.Stand.Get() == Stand && (Each.bStaging || Each.State == 1 || Each.State == 2); }))
		{
			continue;   // one is there already (the aircraft before, or called twice)
		}
		FDepotVehicle* Best = nullptr;
		double BestDist = TNumericLimits<double>::Max();
		for (FDepotVehicle& Entry : DepotVehicles)
		{
			const AGroundVehicle* Vehicle = Entry.Vehicle.Get();
			if (Vehicle && Entry.Job == Job && (Entry.State == 0 || Entry.State == 3))
			{
				const double Dist = FVector::DistSquared2D(Vehicle->GetActorLocation(), Target);
				if (Dist < BestDist)
				{
					BestDist = Dist;
					Best = &Entry;
				}
			}
		}
		AGroundVehicle* Vehicle = Best ? Best->Vehicle.Get() : nullptr;
		if (!Vehicle)
		{
			continue;   // none free: it is called when the aircraft is there (and waits then)
		}
		if (Best->Slot != INDEX_NONE)
		{
			Depots[Best->Depot].Taken[Best->Slot] = false;
			Best->Slot = INDEX_NONE;
		}
		Best->State = 1;
		Best->bStaging = true;
		Best->CalledAt = GetWorld()->GetTimeSeconds();
		Best->Stand = Stand;
		Best->Unit = INDEX_NONE;
		Best->Callsign = Aircraft->Identity->Callsign;
		++Best->JobId;
		// To the road nearest the stand, and it stops there
		if (!Road->SendErrand(Vehicle, {}, { Target }, DepotRoadSpeed, nullptr, true))
		{
			Best->bStaging = false;
			Best->State = 3;
			Best->Stand = nullptr;
			NextJobOrHome(Vehicle, {});
		}
	}
}

void UGroundServiceSubsystem::CheckStaging()
{
	// Inbound: 1.5 km (straight) from its stand, or there already, it calls ahead (landed on the Polderbaan it may taxi 15 minutes)
	for (int32 Index = Inbound.Num() - 1; Index >= 0; --Index)
	{
		AATCAircraft* Aircraft = Inbound[Index].Get();
		const AStand* Stand = Aircraft ? Aircraft->Identity->Stand.Get() : nullptr;
		if (!Stand)
		{
			Inbound.RemoveAt(Index);
		}
		else if (FVector::DistSquared2D(Aircraft->GetActorLocation(), Stand->GetActorLocation()) < FMath::Square(150000.0))
		{
			Inbound.RemoveAt(Index);
			CallAhead(Aircraft);
		}
	}
	const double Now = GetWorld()->GetTimeSeconds();
	for (int32 Index = DepotVehicles.Num() - 1; Index >= 0; --Index)
	{
		FDepotVehicle& Entry = DepotVehicles[Index];
		if (Entry.bStaging && Now - Entry.CalledAt > 1200.0)
		{
			Entry.bStaging = false;
			Entry.State = 3;
			Entry.Stand = nullptr;
			Entry.Callsign = NAME_None;
			++Entry.JobId;
			NextJobOrHome(Entry.Vehicle, {});
		}
	}
}

AGroundVehicle* UGroundServiceSubsystem::SpawnAtWork(FGroundCrew& Crew, int32 Index, bool bWide, int32 Seed)
{
	FGroundUnit& Unit = Crew.Units[Index];
	const EGroundJob Job = DepotJobOf(Unit.Job);
	// Its depot: the nearest of its kind
	int32 Depot = INDEX_NONE;
	double Best = TNumericLimits<double>::Max();
	for (int32 Each = 0; Each < Depots.Num(); ++Each)
	{
		if (Depots[Each].Job == Job && Depots[Each].Slots.Num() > 0)
		{
			const double Dist = FVector::DistSquared2D(Depots[Each].Slots[0].GetLocation(), Crew.Origin.GetLocation());
			if (Dist < Best)
			{
				Best = Dist;
				Depot = Each;
			}
		}
	}
	if (Depot == INDEX_NONE)
	{
		return nullptr;
	}
	AGroundVehicle* Vehicle = Spawn(Unit.Job, bWide, Seed, Crew.Origin.TransformPosition(Unit.Work), Crew.Origin.Rotator().Yaw + Unit.WorkYaw);
	if (!Vehicle)
	{
		return nullptr;
	}
	Vehicle->Tags.Add(TEXT("ATC.DepotVehicle"));
	FDepotVehicle& Entry = DepotVehicles.AddDefaulted_GetRef();
	Entry.Vehicle = Vehicle;
	Entry.Job = Job;
	Entry.Depot = Depot;
	Entry.State = 2;
	Entry.Stand = Crew.Stand;
	Entry.Unit = Index;
	Entry.Callsign = Crew.Aircraft.IsValid() ? Crew.Aircraft->Identity->Callsign : NAME_None;
	const int32 JobId = ++Entry.JobId;
	Unit.Vehicle = Vehicle;
	FTimerHandle Handle;
	GetWorld()->GetTimerManager().SetTimer(Handle, FTimerDelegate::CreateWeakLambda(this, [this, Weak = TWeakObjectPtr<AGroundVehicle>(Vehicle), JobId]()
	{
		JobDone(Weak, JobId);
	}), FMath::FRandRange(60.f, 420.f), false);
	return Vehicle;
}

TArray<FName> UGroundServiceSubsystem::GetServedCallsigns(EGroundJob Job) const
{
	TArray<FName> Served;
	for (const FDepotVehicle& Entry : DepotVehicles)
	{
		if (Entry.State == 2 && Entry.Job == Job && !Entry.Callsign.IsNone())
		{
			Served.AddUnique(Entry.Callsign);
		}
	}
	return Served;
}

FString UGroundServiceSubsystem::DescribeDepots() const
{
	FString Text;
	const URoadTrafficSubsystem* Road = GetWorld()->GetSubsystem<URoadTrafficSubsystem>();
	for (int32 Index = 0; Index < Depots.Num(); ++Index)
	{
		int32 Total = 0, Free = 0;
		for (const FDepotVehicle& Entry : DepotVehicles)
		{
			Total += Entry.Depot == Index ? 1 : 0;
			Free += Entry.Depot == Index && Entry.State == 0 ? 1 : 0;
		}
		Text += FString::Printf(TEXT("%s: %d %s, %d parked\n"), *Depots[Index].Name, Total, *JobName(Depots[Index].Job), Free);
	}
	Text += FString::Printf(TEXT("%d jobs wait for a vehicle\n"), Waiting.Num());
	static const TCHAR* States[] = { TEXT("parked"), TEXT("to"), TEXT("at work at"), TEXT("back to the depot"), TEXT("waits near the stand for") };
	for (const FDepotVehicle& Entry : DepotVehicles)
	{
		const AGroundVehicle* Vehicle = Entry.Vehicle.Get();
		if (!Vehicle || Entry.State == 0)
		{
			continue;
		}
		const AStand* Stand = Entry.Stand.Get();
		Text += FString::Printf(TEXT("  %s of %s: %s %s%s%s\n"), *JobName(Entry.Job), Depots.IsValidIndex(Entry.Depot) ? *Depots[Entry.Depot].Name : TEXT("?"),
			States[Entry.bStaging ? 4 : FMath::Min<int32>(Entry.State, 3)], Entry.Callsign.IsNone() ? TEXT("") : *Entry.Callsign.ToString(),
			Stand ? *FString::Printf(TEXT(" at %s"), *Stand->StandTag.ToString()) : TEXT(""),
			Road && Vehicle->IsDriving() ? *FString::Printf(TEXT(" (%s)"), *Road->DescribeVehicle(Vehicle)) : TEXT(""));
	}
	return Text;
}
