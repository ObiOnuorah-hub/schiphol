// The triangles of the open map (static meshes), for the bakes: the map has no collision, so heights come from the mesh triangles.
#pragma once

#include "Components/InstancedStaticMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "Internationalization/Regex.h"
#include "MeshDescription.h"
#include "StaticMeshAttributes.h"

namespace ATCMapSurfaces
{
	/** The triangles of the map in the Wanted cells of 10 m, to find the surface under a point (the map has no collision to trace against). */
	struct FMapSurfaces
	{
		static constexpr double Cell = 1000.0;
		struct FTri
		{
			FVector A, B, C;
			int32 Owner = INDEX_NONE;   // in Labels
		};
		TArray<FString> Labels;   // actor/mesh
		TSet<FIntPoint> Wanted;
		TArray<FTri> Tris;
		TMap<FIntPoint, TArray<int32>> Grid;

		static FIntPoint CellOf(double X, double Y) { return FIntPoint(FMath::FloorToInt(X / Cell), FMath::FloorToInt(Y / Cell)); }

		void Add(const FTri& Tri)
		{
			const FIntPoint Min = CellOf(FMath::Min3(Tri.A.X, Tri.B.X, Tri.C.X), FMath::Min3(Tri.A.Y, Tri.B.Y, Tri.C.Y));
			const FIntPoint Max = CellOf(FMath::Max3(Tri.A.X, Tri.B.X, Tri.C.X), FMath::Max3(Tri.A.Y, Tri.B.Y, Tri.C.Y));
			if ((int64(Max.X - Min.X) + 1) * (int64(Max.Y - Min.Y) + 1) > 40000)
			{
				return;   // a huge triangle far below or a sky dome
			}
			int32 Index = INDEX_NONE;
			for (int32 Y = Min.Y; Y <= Max.Y; ++Y)
			{
				for (int32 X = Min.X; X <= Max.X; ++X)
				{
					if (Wanted.Contains(FIntPoint(X, Y)))
					{
						Index = Index == INDEX_NONE ? Tris.Add(Tri) : Index;
						Grid.FindOrAdd(FIntPoint(X, Y)).Add(Index);
					}
				}
			}
		}

		/** The height of the highest surface right under a point, no more than Up above Z and no more than Down below it; false if none. */
		bool Pick(double X, double Y, double Z, double Up, double Down, double& OutZ, int32* OutOwner = nullptr) const
		{
			bool bAny = false;
			const TArray<int32>* List = Grid.Find(CellOf(X, Y));
			for (int32 Each = 0; List && Each < List->Num(); ++Each)
			{
				const FTri& T = Tris[(*List)[Each]];
				const double D = (T.B.X - T.A.X) * (T.C.Y - T.A.Y) - (T.C.X - T.A.X) * (T.B.Y - T.A.Y);
				if (FMath::Abs(D) < 1.0)
				{
					continue;
				}
				const double U = ((X - T.A.X) * (T.C.Y - T.A.Y) - (T.C.X - T.A.X) * (Y - T.A.Y)) / D;
				const double V = ((T.B.X - T.A.X) * (Y - T.A.Y) - (X - T.A.X) * (T.B.Y - T.A.Y)) / D;
				if (U < -1e-6 || V < -1e-6 || U + V > 1.0 + 1e-6)
				{
					continue;
				}
				const double Height = T.A.Z + (T.B.Z - T.A.Z) * U + (T.C.Z - T.A.Z) * V;
				if (Height <= Z + Up && Height >= Z - Down && (!bAny || Height > OutZ))
				{
					OutZ = Height;
					bAny = true;
					if (OutOwner)
					{
						*OutOwner = T.Owner;
					}
				}
			}
			return bAny;
		}

		/** Read the triangles of every visible mesh in the Wanted cells (not the aircraft and the aircraft models, placed vehicles, trees and our scenery tiles). */
		int32 Read(UWorld* World)
		{
			const FRegexPattern Skip(TEXT("KLM_|Emirates|Boeing|Airbus|Tree|Aircraft|Fleet|TowerScreen|TowerStrip|^VHC_"), ERegexPatternFlags::CaseInsensitive);
			FIntPoint Low(MAX_int32, MAX_int32), High(MIN_int32, MIN_int32);
			for (const FIntPoint& Spot : Wanted)
			{
				Low = FIntPoint(FMath::Min(Low.X, Spot.X), FMath::Min(Low.Y, Spot.Y));
				High = FIntPoint(FMath::Max(High.X, Spot.X), FMath::Max(High.Y, Spot.Y));
			}
			int32 Meshes = 0;
			for (TActorIterator<AActor> It(World); It; ++It)
			{
				FRegexMatcher Matcher(Skip, It->GetActorLabel());
				if (Matcher.FindNext() || It->Tags.Contains(TEXT("ATCScenery")) || It->IsHidden())
				{
					continue;
				}
				TInlineComponentArray<UStaticMeshComponent*> Components(*It);
				for (const UStaticMeshComponent* Component : Components)
				{
					const UStaticMesh* Mesh = Component->GetStaticMesh();
					// (an aircraft model parked in the map: imported as .../Geometries/Group_<n>)
					const bool bAircraftModel = Mesh && Mesh->GetPathName().Contains(TEXT("/Geometries/Group_"));
					const FMeshDescription* Description = Mesh && !bAircraftModel && Component->IsVisible() && !Component->IsA<UInstancedStaticMeshComponent>() ? Mesh->GetMeshDescription(0) : nullptr;
					const FBox Box = Component->Bounds.GetBox();
					const FIntPoint Min = CellOf(Box.Min.X, Box.Min.Y), Max = CellOf(Box.Max.X, Box.Max.Y);
					if (!Description || Max.X < Low.X || Max.Y < Low.Y || Min.X > High.X || Min.Y > High.Y)
					{
						continue;
					}
					FStaticMeshConstAttributes Attributes(*Description);
					const int32 Before = Tris.Num();
					const TVertexAttributesConstRef<FVector3f> Positions = Attributes.GetVertexPositions();
					const FTransform Transform = Component->GetComponentTransform();
					for (const FTriangleID Id : Description->Triangles().GetElementIDs())
					{
						const TArrayView<const FVertexID> V = Description->GetTriangleVertices(Id);
						Add({ Transform.TransformPosition(FVector(Positions[V[0]])), Transform.TransformPosition(FVector(Positions[V[1]])), Transform.TransformPosition(FVector(Positions[V[2]])), Labels.Num() });
					}
					if (Tris.Num() > Before)
					{
						Labels.Add(It->GetActorLabel() + TEXT("/") + Mesh->GetName());
					}
					++Meshes;
				}
			}
			return Meshes;
		}
	};
}
