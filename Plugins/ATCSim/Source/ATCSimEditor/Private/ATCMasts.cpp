// ATC.BakeMasts: the light masts and lamp posts that stand in the map, found in its own meshes, into DA_Masts_<map>
// (UAirportMastData). At night the light comes from them (UAirportLightsSubsystem; user 22-12-2026: "make sure the lighting is from
// lanterns that are scattered around the map").
#include "AirportMastData.h"
#include "ATCMapSurvey.h"
#include "ATCUnits.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "Components/InstancedStaticMeshComponent.h"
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

namespace ATCMasts
{
	/** Mesh names that may hold masts or lamps (the geometry decides: a pole is tall and thin). Radio masts far away do not count. */
	bool MayHoldMasts(const FString& Name)
	{
		const FString Lower = Name.ToLower();
		if (Lower.Contains(TEXT("zendmast")) || Lower.Contains(TEXT("decal")))
		{
			return false;
		}
		for (const TCHAR* Word : { TEXT("flood"), TEXT("lamp"), TEXT("lantaarn"), TEXT("lantern"), TEXT("mast"), TEXT("pole"), TEXT("paal"), TEXT("streetlight"), TEXT("light") })
		{
			if (Lower.Contains(Word))
			{
				return true;
			}
		}
		return false;
	}

	struct FFound
	{
		FVector Top;
		float Height;
		FString Mesh;
	};

	/**
	 * The poles in a set of world points (the vertices of one mesh): points on a 2 m grid, touching cells together; a group 6 m
	 * or taller and at most 14 m across is a pole with its head. Its top: the middle of the points in its highest 2 m.
	 */
	void FindPoles(const TArray<FVector>& Points, const FString& Mesh, TArray<FFound>& Out)
	{
		constexpr double Cell = 200.0;
		TMap<FIntPoint, int32> CellIndex;
		TArray<FIntPoint> Cells;
		TArray<int32> CellOf;
		CellOf.Reserve(Points.Num());
		for (const FVector& Point : Points)
		{
			const FIntPoint Key(FMath::FloorToInt(Point.X / Cell), FMath::FloorToInt(Point.Y / Cell));
			int32* Known = CellIndex.Find(Key);
			if (!Known)
			{
				Known = &CellIndex.Add(Key, Cells.Add(Key));
			}
			CellOf.Add(*Known);
		}
		TArray<int32> Parent;
		Parent.SetNum(Cells.Num());
		for (int32 Index = 0; Index < Parent.Num(); ++Index)
		{
			Parent[Index] = Index;
		}
		auto Root = [&Parent](int32 Index)
		{
			while (Parent[Index] != Index)
			{
				Parent[Index] = Parent[Parent[Index]];
				Index = Parent[Index];
			}
			return Index;
		};
		for (int32 Index = 0; Index < Cells.Num(); ++Index)
		{
			for (int32 DY = -1; DY <= 1; ++DY)
			{
				for (int32 DX = -1; DX <= 1; ++DX)
				{
					if (const int32* Next = CellIndex.Find(Cells[Index] + FIntPoint(DX, DY)))
					{
						Parent[Root(Index)] = Root(*Next);
					}
				}
			}
		}
		struct FGroup
		{
			FBox Box = FBox(ForceInit);
			TArray<int32> Members;
		};
		TMap<int32, FGroup> Groups;
		for (int32 Point = 0; Point < Points.Num(); ++Point)
		{
			FGroup& Group = Groups.FindOrAdd(Root(CellOf[Point]));
			Group.Box += Points[Point];
			Group.Members.Add(Point);
		}
		for (const TPair<int32, FGroup>& Pair : Groups)
		{
			const FVector Size = Pair.Value.Box.GetSize();
			if (Size.Z < 600.0 || FMath::Max(Size.X, Size.Y) > 1400.0)
			{
				continue;
			}
			FVector Sum = FVector::ZeroVector;
			int32 Count = 0;
			for (const int32 Point : Pair.Value.Members)
			{
				if (Points[Point].Z > Pair.Value.Box.Max.Z - 200.0)
				{
					Sum += Points[Point];
					++Count;
				}
			}
			const FVector Middle = Sum / FMath::Max(Count, 1);
			Out.Add({ FVector(Middle.X, Middle.Y, Pair.Value.Box.Max.Z), float(Size.Z), Mesh });
		}
	}

	void BakeMasts(const TArray<FString>& Args)
	{
		UWorld* World = GEditor ? GEditor->GetEditorWorldContext().World() : nullptr;
		if (!World)
		{
			return;
		}
		ATCMapSurvey::LoadWholeWorld(World);
		const FString Map = World->GetName();
		TArray<FFound> Found;
		TMap<FString, FIntVector> PerMesh;   // components, vertices, poles
		TMap<FString, int32> OtherTall;
		for (TActorIterator<AActor> It(World); It; ++It)
		{
			TInlineComponentArray<UStaticMeshComponent*> Components(*It);
			for (const UStaticMeshComponent* Component : Components)
			{
				UStaticMesh* Mesh = Component->GetStaticMesh();
				if (!Mesh || !Component->IsVisible())
				{
					continue;
				}
				const FString Name = Mesh->GetName();
				if (!MayHoldMasts(Name))
				{
					const FVector Size = Component->Bounds.GetBox().GetSize();
					if (Size.Z > 800.0 && FMath::Max(Size.X, Size.Y) < 600.0)
					{
						OtherTall.FindOrAdd(Name)++;   // something tall and thin with another name: in the log, to check
					}
					continue;
				}
				const FMeshDescription* Description = Mesh->GetMeshDescription(0);
				if (!Description)
				{
					continue;
				}
				FStaticMeshConstAttributes Attributes(*Description);
				const TVertexAttributesConstRef<FVector3f> Positions = Attributes.GetVertexPositions();
				TArray<FTransform> Transforms;
				if (const UInstancedStaticMeshComponent* Instanced = Cast<UInstancedStaticMeshComponent>(Component))
				{
					for (int32 Instance = 0; Instance < Instanced->GetInstanceCount(); ++Instance)
					{
						FTransform Each;
						Instanced->GetInstanceTransform(Instance, Each, true);
						Transforms.Add(Each);
					}
				}
				else
				{
					Transforms.Add(Component->GetComponentTransform());
				}
				FIntVector& Stats = PerMesh.FindOrAdd(Name);
				for (const FTransform& Transform : Transforms)
				{
					TArray<FVector> Points;
					Points.Reserve(Description->Vertices().Num());
					for (const FVertexID Vertex : Description->Vertices().GetElementIDs())
					{
						Points.Add(Transform.TransformPosition(FVector(Positions[Vertex])));
					}
					const int32 Before = Found.Num();
					FindPoles(Points, Name, Found);
					Stats.X += 1;
					Stats.Y += Points.Num();
					Stats.Z += Found.Num() - Before;
				}
			}
		}
		// One pole found twice (two meshes over each other): the taller stays
		Found.Sort([](const FFound& A, const FFound& B) { return A.Height > B.Height; });
		TArray<FAirportMast> Masts;
		int32 Twice = 0;
		for (const FFound& Each : Found)
		{
			if (Masts.ContainsByPredicate([&Each](const FAirportMast& Kept) { return FVector::DistSquared2D(FVector(Kept.Top), Each.Top) < FMath::Square(300.0); }))
			{
				++Twice;
				continue;
			}
			FAirportMast Mast;
			Mast.Top = FVector3f(Each.Top);
			Mast.HeightCm = Each.Height;
			Mast.Kind = Each.Height >= 1500.f ? 0 : 1;
			Masts.Add(Mast);
		}
		for (const TPair<FString, FIntVector>& Pair : PerMesh)
		{
			UE_LOG(LogATC, Display, TEXT("ATC.BakeMasts: mesh %-40s %4d components %8d vertices -> %d poles"), *Pair.Key, Pair.Value.X, Pair.Value.Y, Pair.Value.Z);
		}
		OtherTall.ValueSort([](int32 A, int32 B) { return A > B; });
		int32 Listed = 0;
		for (const TPair<FString, int32>& Pair : OtherTall)
		{
			if (++Listed <= 25)
			{
				UE_LOG(LogATC, Display, TEXT("ATC.BakeMasts: tall and thin, not used: %-40s %d"), *Pair.Key, Pair.Value);
			}
		}
		int32 Floodlights = 0;
		FString Dump;
		for (const FAirportMast& Mast : Masts)
		{
			Floodlights += Mast.Kind == 0 ? 1 : 0;
			Dump += FString::Printf(TEXT("%.0f %.0f %.0f %.0f %d") LINE_TERMINATOR, Mast.Top.X, Mast.Top.Y, Mast.Top.Z, Mast.HeightCm, Mast.Kind);
		}
		FFileHelper::SaveStringToFile(Dump, *(FPaths::ProjectSavedDir() / TEXT("ATC/masts.txt")));
		const FString Summary = FString::Printf(TEXT("%d poles: %d floodlight masts (15 m and taller), %d lamp posts; %d found twice"), Masts.Num(), Floodlights,
			Masts.Num() - Floodlights, Twice);
		UE_LOG(LogATC, Display, TEXT("ATC.BakeMasts: %s"), *Summary);
		if (Args.Contains(TEXT("list")) || Masts.Num() == 0)
		{
			return;
		}
		const FString Name = TEXT("DA_Masts_") + Map, PackageName = FString::Printf(TEXT("/Game/Airports/%s/Data/%s"), *Map, *Name);
		UAirportMastData* Data = FPackageName::DoesPackageExist(PackageName) ? LoadObject<UAirportMastData>(nullptr, *(PackageName + TEXT(".") + Name)) : nullptr;
		if (!Data)
		{
			Data = NewObject<UAirportMastData>(CreatePackage(*PackageName), *Name, RF_Public | RF_Standalone | RF_Transactional);
			FAssetRegistryModule::AssetCreated(Data);
		}
		Data->Modify();
		Data->Masts = MoveTemp(Masts);
		Data->Summary = Summary;
		Data->MarkPackageDirty();
		UEditorLoadingAndSavingUtils::SavePackages({ Data->GetPackage() }, false);
		UE_LOG(LogATC, Display, TEXT("ATC.BakeMasts: saved %s"), *PackageName);
	}

	FAutoConsoleCommand BakeMastsCommand(TEXT("ATC.BakeMasts"),
		TEXT("ATC.BakeMasts [list]: the light masts and lamp posts of the open map (its own meshes) into DA_Masts_<map>, for the lights at night"),
		FConsoleCommandWithArgsDelegate::CreateStatic(&BakeMasts));
}
