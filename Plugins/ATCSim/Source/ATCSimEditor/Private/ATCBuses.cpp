// ATC.BakeBuses: which stands of the open map have a jet bridge (the others get platform buses), into DA_Buses_<map>.
#include "ATCMapSurfaces.h"
#include "ATCUnits.h"
#include "PlatformBusData.h"
#include "Stand.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "Components/ArrowComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Editor.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "FileHelpers.h"
#include "HAL/IConsoleManager.h"
#include "MeshDescription.h"
#include "Misc/FileHelper.h"
#include "Misc/PackageName.h"
#include "Misc/Paths.h"
#include "StaticMeshAttributes.h"
#include "UObject/Package.h"

namespace ATCBuses
{
	/** The corners of every jet bridge mesh of the map (actors named Jetway...), in cells of 10 m. */
	struct FBridges
	{
		TMap<FIntPoint, TArray<FVector>> Grid;
		int32 Count = 0;

		static FIntPoint CellOf(const FVector& At) { return FIntPoint(FMath::FloorToInt(At.X / 1000.0), FMath::FloorToInt(At.Y / 1000.0)); }

		void Read(UWorld* World)
		{
			for (TActorIterator<AActor> It(World); It; ++It)
			{
				if (!It->GetActorLabel().Contains(TEXT("Jetway")) || It->IsHidden())
				{
					continue;
				}
				TInlineComponentArray<UStaticMeshComponent*> Components(*It);
				for (const UStaticMeshComponent* Component : Components)
				{
					const UStaticMesh* Mesh = Component->GetStaticMesh();
					const FMeshDescription* Description = Mesh && Component->IsVisible() ? Mesh->GetMeshDescription(0) : nullptr;
					if (!Description)
					{
						continue;
					}
					FStaticMeshConstAttributes Attributes(*Description);
					const TVertexAttributesConstRef<FVector3f> Positions = Attributes.GetVertexPositions();
					const FTransform Transform = Component->GetComponentTransform();
					for (const FVertexID Id : Description->Vertices().GetElementIDs())
					{
						const FVector At = Transform.TransformPosition(FVector(Positions[Id]));
						Grid.FindOrAdd(CellOf(At)).Add(At);
						++Count;
					}
				}
			}
		}

		/**
		 * Corners of a jet bridge in front of a stand, where it reaches the front door: from 4 to 60 m ahead of the main gear, at
		 * most 25 m to the side, higher than 2 m above it. Nearest: the closest one in that box (cm, from the main gear).
		 */
		int32 InFront(const FTransform& Stand, double& Nearest) const
		{
			int32 Found = 0;
			Nearest = TNumericLimits<double>::Max();
			const FIntPoint Centre = CellOf(Stand.GetLocation());
			for (int32 DY = -7; DY <= 7; ++DY)
			{
				for (int32 DX = -7; DX <= 7; ++DX)
				{
					const TArray<FVector>* List = Grid.Find(Centre + FIntPoint(DX, DY));
					for (int32 Each = 0; List && Each < List->Num(); ++Each)
					{
						const FVector Local = Stand.InverseTransformPositionNoScale((*List)[Each]);
						if (Local.X > 400.0 && Local.X < 6000.0 && FMath::Abs(Local.Y) < 2500.0 && Local.Z > 200.0)
						{
							++Found;
							Nearest = FMath::Min(Nearest, Local.Size2D());
						}
					}
				}
			}
			return Found;
		}
	};

	/**
	 * How much of the place where the buses stop by a narrow body (2 to 20 m ahead of the main gear, 10 to 28 m to the left) has
	 * something over it, 2.5 to 20 m above the stand: a jet bridge that is part of a bigger mesh, a roof. In samples of 2 x 2 m
	 * (100 in all); Owner: the actor and mesh with the most of them.
	 */
	int32 Overhead(const ATCMapSurfaces::FMapSurfaces& Surfaces, const FTransform& Stand, FString& Owner)
	{
		TMap<int32, int32> Count;
		int32 Covered = 0;
		for (double Ahead = 200.0; Ahead < 2100.0; Ahead += 200.0)
		{
			for (double Left = 1000.0; Left < 2900.0; Left += 200.0)
			{
				const FVector At = Stand.TransformPositionNoScale(FVector(Ahead, -Left, 0.0));
				double Z = 0.0;
				int32 Who = INDEX_NONE;
				if (Surfaces.Pick(At.X, At.Y, Stand.GetLocation().Z + 1100.0, 900.0, 850.0, Z, &Who))
				{
					++Covered;
					++Count.FindOrAdd(Who);
				}
			}
		}
		int32 Most = 0;
		for (const TPair<int32, int32>& Each : Count)
		{
			if (Each.Value > Most)
			{
				Most = Each.Value;
				Owner = Surfaces.Labels.IsValidIndex(Each.Key) ? Surfaces.Labels[Each.Key] : TEXT("?");
			}
		}
		return Covered;
	}

	/**
	 * ATC.BakeBuses: per stand of the open map whether a jet bridge reaches it; the ones without (remote stands) get platform
	 * buses (UPlatformBusSubsystem). Writes Saved/ATC/stands_jetbridge.txt and /Game/Airports/<map>/Data/DA_Buses_<map>.
	 */
	void BakeBuses(const TArray<FString>& Args)
	{
		UWorld* World = GEditor ? GEditor->GetEditorWorldContext().World() : nullptr;
		if (!World)
		{
			return;
		}
		FBridges Bridges;
		Bridges.Read(World);
		// The surfaces around the stands, for what hangs over the bus places
		ATCMapSurfaces::FMapSurfaces Surfaces;
		for (TActorIterator<AStand> It(World); It; ++It)
		{
			const FVector At = It->GetParkingTransform().GetLocation();
			for (int32 DY = -6; DY <= 6; ++DY)
			{
				for (int32 DX = -6; DX <= 6; ++DX)
				{
					Surfaces.Wanted.Add(ATCMapSurfaces::FMapSurfaces::CellOf(At.X + DX * 1000.0, At.Y + DY * 1000.0));
				}
			}
		}
		Surfaces.Read(World);
		constexpr int32 CoveredFrom = 8;   // samples of 4 m2: a jet bridge, not a lamp post or the stairs
		FString Report = TEXT("# stand x y yaw (m, deg) corners nearest(m) covered owner: corners of a jet bridge in front of it, samples of 2 x 2 m with something over the bus place" LINE_TERMINATOR);
		TArray<FName> Remote;
		int32 Contact = 0, Walk = 0, Roofed = 0;
		const FString Map = UWorld::RemovePIEPrefix(World->GetMapName());
		for (TActorIterator<AStand> It(World); It; ++It)
		{
			if (!It->StandTag.IsValid())
			{
				continue;
			}
			const FTransform Parking(FRotator(0.f, It->NoseDirection->GetComponentRotation().Yaw, 0.f), It->GetParkingTransform().GetLocation());
			double Nearest = 0.0;
			const int32 Found = Bridges.InFront(Parking, Nearest);
			FString Owner;
			const int32 Covered = Found > 0 ? 0 : Overhead(Surfaces, Parking, Owner);
			const FString Name = It->StandTag.ToString().RightChop(It->StandTag.ToString().Find(TEXT("."), ESearchCase::CaseSensitive, ESearchDir::FromEnd) + 1);
			Report += FString::Printf(TEXT("%s %.1f %.1f %.0f %d %.1f %d %s" LINE_TERMINATOR), *Name, Parking.GetLocation().X / 100.0, Parking.GetLocation().Y / 100.0,
				Parking.Rotator().Yaw, Found, Found > 0 ? Nearest / 100.0 : -1.0, Covered, Owner.IsEmpty() ? TEXT("-") : *Owner.Replace(TEXT(" "), TEXT("_")));
			if (Found > 0)
			{
				++Contact;
			}
			else if (Map == TEXT("EHAM") && (Name.StartsWith(TEXT("H")) || Name.StartsWith(TEXT("M"))))
			{
				++Walk;   // the H and M pier at Schiphol: the passengers walk to the aircraft, no buses
			}
			else if (Covered >= CoveredFrom)
			{
				++Roofed;   // a jet bridge in a bigger mesh, or a roof: no room for a bus by the door
			}
			else
			{
				Remote.Add(It->StandTag.GetTagName());
			}
		}
		FFileHelper::SaveStringToFile(Report, *(FPaths::ProjectSavedDir() / TEXT("ATC/stands_jetbridge.txt")));
		UE_LOG(LogATC, Display, TEXT("ATC.BakeBuses: %d jet bridge corners, %d triangles around the stands; %d stands with a jet bridge, %d with something over the bus place, %d by bus, %d on foot"),
			Bridges.Count, Surfaces.Tris.Num(), Contact, Roofed, Remote.Num(), Walk);
		if (Args.Contains(TEXT("list")))
		{
			return;
		}
		const FString Name = TEXT("DA_Buses_") + Map, PackageName = FString::Printf(TEXT("/Game/Airports/%s/Data/%s"), *Map, *Name);
		UPlatformBusData* Data = FPackageName::DoesPackageExist(PackageName) ? LoadObject<UPlatformBusData>(nullptr, *(PackageName + TEXT(".") + Name)) : nullptr;
		if (!Data)
		{
			Data = NewObject<UPlatformBusData>(CreatePackage(*PackageName), *Name, RF_Public | RF_Standalone | RF_Transactional);
			FAssetRegistryModule::AssetCreated(Data);
		}
		Data->Modify();
		Data->RemoteStands = Remote;
		// The bus stops at the piers (picked on the top view with the road network: Saved/ATC/roads_baked.txt); the game puts the bays
		// on the right-hand side of the nearest road, Yaw (if not 0) says which way the buses face there
		Data->Stations.Reset();
		auto AddStation = [Data](const TCHAR* Station, double X, double Y, float Yaw)
		{
			FBusStation& Stop = Data->Stations.AddDefaulted_GetRef();
			Stop.Name = FName(Station);
			Stop.Location = FVector(X, Y, 0.0);
			Stop.Yaw = Yaw;
		};
		if (Map == TEXT("EHAM"))
		{
			AddStation(TEXT("D"), 40500.0, -60000.0, 0.f);    // D pier, for D88-95 and E72-77
			AddStation(TEXT("H"), -50500.0, -26300.0, 0.f);   // H pier, for H, M, G7x, J and Y
			AddStation(TEXT("B"), -200.0, 32200.0, 57.f);     // B pier, for B, A, P and S
		}
		Data->MarkPackageDirty();
		UEditorLoadingAndSavingUtils::SavePackages({ Data->GetPackage() }, false);
		UE_LOG(LogATC, Display, TEXT("ATC.BakeBuses: saved %s"), *PackageName);
	}

	FAutoConsoleCommand BakeBusesCommand(TEXT("ATC.BakeBuses"),
		TEXT("ATC.BakeBuses [list]: which stands of the open map have a jet bridge; the others get platform buses (DA_Buses_<map>)"),
		FConsoleCommandWithArgsDelegate::CreateStatic(&BakeBuses));
}
