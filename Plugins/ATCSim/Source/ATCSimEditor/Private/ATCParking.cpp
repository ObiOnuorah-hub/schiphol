// ATC.BakeParking: the parked cars of Data/OSM/<map>_parkeren.txt (Tools/Parking/parking.js) on the surface of the open map,
// into DA_Parking_<map>.
#include "ATCMapSurfaces.h"
#include "ATCUnits.h"
#include "ParkedCarData.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "Editor.h"
#include "FileHelpers.h"
#include "HAL/IConsoleManager.h"
#include "Interfaces/IPluginManager.h"
#include "Misc/FileHelper.h"
#include "Misc/PackageName.h"
#include "UObject/Package.h"

namespace ATCParking
{
	/**
	 * ATC.BakeParking [list]: every car on the surface of the map under it (the map has no collision: the triangles of its meshes).
	 * A car stays out within 12 m of a car of the map itself (P3 and two more car parks are already full), where there is no
	 * surface, where its corners are more than 35 cm higher or lower than its middle (a kerb, a wall, a slope), or where something
	 * is over it lower than 3 m (a roof, a shelter).
	 */
	void BakeParking(const TArray<FString>& Args)
	{
		UWorld* World = GEditor ? GEditor->GetEditorWorldContext().World() : nullptr;
		if (!World)
		{
			return;
		}
		const FString Map = UWorld::RemovePIEPrefix(World->GetMapName());
		const TSharedPtr<IPlugin> Plugin = IPluginManager::Get().FindPlugin(TEXT("ATCSim"));
		const FString File = (Plugin ? Plugin->GetBaseDir() : FString()) / FString::Printf(TEXT("Data/OSM/%s_parkeren.txt"), *Map);
		TArray<FString> Lines;
		if (!FFileHelper::LoadFileToStringArray(Lines, *File))
		{
			UE_LOG(LogATC, Error, TEXT("ATC.BakeParking: %s not found (node Tools/Parking/parking.js)"), *File);
			return;
		}
		// car x y z yaw kind colour (dm, degrees)
		TArray<FParkedCar> Wanted;
		ATCMapSurfaces::FMapSurfaces Surfaces;
		for (const FString& Line : Lines)
		{
			TArray<FString> P;
			Line.ParseIntoArray(P, TEXT(" "));
			if (P.Num() < 7 || P[0] != TEXT("car"))
			{
				continue;
			}
			FParkedCar& Car = Wanted.AddDefaulted_GetRef();
			Car.Location = FVector3f(FCString::Atof(*P[1]), FCString::Atof(*P[2]), FCString::Atof(*P[3])) * 10.f;
			Car.Yaw = FCString::Atof(*P[4]);
			Car.Kind = uint8(FCString::Atoi(*P[5]));
			Car.Colour = uint8(FCString::Atoi(*P[6]));
			for (const double DX : { -300.0, 300.0 })
			{
				for (const double DY : { -300.0, 300.0 })
				{
					Surfaces.Wanted.Add(ATCMapSurfaces::FMapSurfaces::CellOf(Car.Location.X + DX, Car.Location.Y + DY));
				}
			}
		}
		const int32 Meshes = Surfaces.Read(World);

		// The map's own parked cars (merged meshes over a whole car park, such as car2_4_Car2_95 on P3): cells of 4 m with one in them
		TSet<FIntPoint> MapCars;
		const FRegexPattern CarMesh(TEXT("(^|_)car\\d|_cars_"), ERegexPatternFlags::CaseInsensitive);
		for (TActorIterator<AActor> It(World); It; ++It)
		{
			FRegexMatcher Matcher(CarMesh, It->GetActorLabel());
			if (!Matcher.FindNext() || It->IsHidden())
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
					MapCars.Add(FIntPoint(FMath::FloorToInt(At.X / 400.0), FMath::FloorToInt(At.Y / 400.0)));
				}
			}
		}
		auto NearMapCar = [&MapCars](const FVector& At)
		{
			const FIntPoint Cell(FMath::FloorToInt(At.X / 400.0), FMath::FloorToInt(At.Y / 400.0));
			for (int32 DY = -3; DY <= 3; ++DY)
			{
				for (int32 DX = -3; DX <= 3; ++DX)
				{
					if (MapCars.Contains(Cell + FIntPoint(DX, DY)))
					{
						return true;
					}
				}
			}
			return false;
		};

		TArray<FParkedCar> Cars;
		int32 NoSurface = 0, NotFlat = 0, Covered = 0, MapCar = 0;
		for (FParkedCar Car : Wanted)
		{
			const FVector At(Car.Location);
			if (NearMapCar(At))
			{
				++MapCar;   // within 12 m of a car of the map: that car park is already full
				continue;
			}
			const FVector Forward = FRotator(0.f, Car.Yaw, 0.f).Vector(), Right(-Forward.Y, Forward.X, 0.0);
			double Middle = 0.0;
			if (!Surfaces.Pick(At.X, At.Y, At.Z, 300.0, 400.0, Middle))
			{
				++NoSurface;
				continue;
			}
			double Sum = Middle;
			bool bFlat = true;
			for (const FVector& Corner : { Forward * 220.0 + Right * 85.0, Forward * 220.0 - Right * 85.0, Forward * -220.0 + Right * 85.0, Forward * -220.0 - Right * 85.0 })
			{
				double Z = 0.0;
				bFlat = bFlat && Surfaces.Pick(At.X + Corner.X, At.Y + Corner.Y, Middle, 100.0, 100.0, Z) && FMath::Abs(Z - Middle) <= 35.0;
				Sum += Z;
			}
			if (!bFlat)
			{
				++NotFlat;
				continue;
			}
			double Over = 0.0;
			if (Surfaces.Pick(At.X, At.Y, Middle + 175.0, 125.0, 125.0, Over))
			{
				++Covered;   // something 50 cm to 3 m over the middle of the car
				continue;
			}
			Car.Location.Z = float(Sum / 5.0);
			Cars.Add(Car);
		}
		UE_LOG(LogATC, Display, TEXT("ATC.BakeParking: %d cars in %s, %d meshes (%d triangles) under them; %d parked, %d by a car of the map, %d without a surface, %d not flat, %d with something over them"),
			Wanted.Num(), *File, Meshes, Surfaces.Tris.Num(), Cars.Num(), MapCar, NoSurface, NotFlat, Covered);
		if (Args.Contains(TEXT("list")))
		{
			return;
		}
		const FString Name = TEXT("DA_Parking_") + Map, PackageName = FString::Printf(TEXT("/Game/Airports/%s/Data/%s"), *Map, *Name);
		UParkedCarData* Data = FPackageName::DoesPackageExist(PackageName) ? LoadObject<UParkedCarData>(nullptr, *(PackageName + TEXT(".") + Name)) : nullptr;
		if (!Data)
		{
			Data = NewObject<UParkedCarData>(CreatePackage(*PackageName), *Name, RF_Public | RF_Standalone | RF_Transactional);
			FAssetRegistryModule::AssetCreated(Data);
		}
		Data->Modify();
		Data->Cars = MoveTemp(Cars);
		Data->MarkPackageDirty();
		UEditorLoadingAndSavingUtils::SavePackages({ Data->GetPackage() }, false);
		UE_LOG(LogATC, Display, TEXT("ATC.BakeParking: saved %s"), *PackageName);
	}

	FAutoConsoleCommand BakeParkingCommand(TEXT("ATC.BakeParking"),
		TEXT("ATC.BakeParking [list]: the parked cars of Data/OSM/<map>_parkeren.txt (Tools/Parking/parking.js) on the map surface, into DA_Parking_<map>"),
		FConsoleCommandWithArgsDelegate::CreateStatic(&BakeParking));
}
