// Phase 5 (23-12-2026): the airliner models, as preparation for gear and fan animation. ATC.FleetInfo writes per model what
// it is made of: the material slots, and the low parts (the gear) as groups of connected triangles.
#include "AircraftTypeData.h"
#include "ATCUnits.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "Engine/StaticMesh.h"
#include "HAL/IConsoleManager.h"
#include "MeshDescription.h"
#include "StaticMeshAttributes.h"

namespace ATCFleetAnimation
{
	/** Every airliner model: the types' and the liveries' meshes, once each. */
	TArray<UStaticMesh*> FleetMeshes()
	{
		TArray<UStaticMesh*> Meshes;
		TArray<FAssetData> Assets;
		FModuleManager::LoadModuleChecked<FAssetRegistryModule>("AssetRegistry").Get().GetAssetsByClass(UAircraftTypeData::StaticClass()->GetClassPathName(), Assets, true);
		for (const FAssetData& Asset : Assets)
		{
			const UAircraftTypeData* Type = Cast<UAircraftTypeData>(Asset.GetAsset());
			if (!Type)
			{
				continue;
			}
			auto Add = [&Meshes](const TSoftObjectPtr<UStaticMesh>& Soft)
			{
				if (UStaticMesh* Mesh = Soft.LoadSynchronous())
				{
					Meshes.AddUnique(Mesh);
				}
			};
			Add(Type->Mesh);
			for (const FAircraftLivery& Livery : Type->Liveries)
			{
				Add(Livery.Mesh);
			}
		}
		return Meshes;
	}

	/** Union-find over the mesh's vertices. */
	struct FGroups
	{
		TArray<int32> Parent;
		explicit FGroups(int32 Num)
		{
			Parent.SetNumUninitialized(Num);
			for (int32 Index = 0; Index < Num; ++Index)
			{
				Parent[Index] = Index;
			}
		}
		int32 Find(int32 Index)
		{
			while (Parent[Index] != Index)
			{
				Parent[Index] = Parent[Parent[Index]];
				Index = Parent[Index];
			}
			return Index;
		}
		void Join(int32 A, int32 B)
		{
			A = Find(A);
			B = Find(B);
			if (A != B)
			{
				Parent[B] = A;
			}
		}
	};

	void Info(const TArray<FString>& Args)
	{
		const float LowM = Args.Num() > 0 ? FCString::Atof(*Args[0]) : 1.5f;
		for (UStaticMesh* Mesh : FleetMeshes())
		{
			const FMeshDescription* Description = Mesh->GetMeshDescription(0);
			if (!Description)
			{
				continue;
			}
			FStaticMeshConstAttributes Attributes(*Description);
			const TVertexAttributesConstRef<FVector3f> Positions = Attributes.GetVertexPositions();
			const TPolygonGroupAttributesConstRef<FName> SlotNames = Attributes.GetPolygonGroupMaterialSlotNames();
			const FBox Bounds = Mesh->GetBoundingBox();
			FString Slots;
			for (const FPolygonGroupID Group : Description->PolygonGroups().GetElementIDs())
			{
				Slots += FString::Printf(TEXT("%s%s(%d)"), Slots.IsEmpty() ? TEXT("") : TEXT(" "), *SlotNames[Group].ToString(),
					Description->GetNumPolygonGroupPolygons(Group));
			}
			UE_LOG(LogATC, Display, TEXT("ATC.FleetInfo %s: %d vertices, %d triangles, Nanite %d, bounds x %.1f..%.1f y %.1f..%.1f z %.2f..%.2f m; slots %s"),
				*Mesh->GetName(), Description->Vertices().Num(), Description->Triangles().Num(), Mesh->IsNaniteEnabled() ? 1 : 0,
				Bounds.Min.X / 100.0, Bounds.Max.X / 100.0, Bounds.Min.Y / 100.0, Bounds.Max.Y / 100.0, Bounds.Min.Z / 100.0, Bounds.Max.Z / 100.0, *Slots);

			// The low part: triangles with a corner within LowM of the lowest point, grouped by shared vertices
			const float Ground = Bounds.Min.Z;
			FGroups Groups(Description->Vertices().GetArraySize());
			TArray<FTriangleID> Low;
			for (const FTriangleID Triangle : Description->Triangles().GetElementIDs())
			{
				const TArrayView<const FVertexID> Corners = Description->GetTriangleVertices(Triangle);
				float MinZ = TNumericLimits<float>::Max();
				for (const FVertexID Corner : Corners)
				{
					MinZ = FMath::Min(MinZ, Positions[Corner].Z);
				}
				if (MinZ < Ground + LowM * 100.f)
				{
					Low.Add(Triangle);
					Groups.Join(Corners[0].GetValue(), Corners[1].GetValue());
					Groups.Join(Corners[0].GetValue(), Corners[2].GetValue());
				}
			}
			struct FPart { FBox Box = FBox(ForceInit); int32 Triangles = 0; TMap<FName, int32> Slots; };
			TMap<int32, FPart> Parts;
			for (const FTriangleID Triangle : Low)
			{
				const TArrayView<const FVertexID> Corners = Description->GetTriangleVertices(Triangle);
				FPart& Part = Parts.FindOrAdd(Groups.Find(Corners[0].GetValue()));
				for (const FVertexID Corner : Corners)
				{
					Part.Box += FVector(Positions[Corner]);
				}
				++Part.Triangles;
				Part.Slots.FindOrAdd(SlotNames[Description->GetTrianglePolygonGroup(Triangle)])++;
			}
			TArray<FPart> Sorted;
			Parts.GenerateValueArray(Sorted);
			Sorted.Sort([](const FPart& A, const FPart& B) { return A.Box.GetCenter().X < B.Box.GetCenter().X; });
			for (const FPart& Part : Sorted)
			{
				if (Part.Triangles < 8)
				{
					continue;
				}
				FString PartSlots;
				for (const TPair<FName, int32>& Slot : Part.Slots)
				{
					PartSlots += FString::Printf(TEXT(" %s %d"), *Slot.Key.ToString(), Slot.Value);
				}
				UE_LOG(LogATC, Display, TEXT("ATC.FleetInfo   low part: x %.2f..%.2f y %.2f..%.2f z %.2f..%.2f m, %d triangles:%s"),
					Part.Box.Min.X / 100.0, Part.Box.Max.X / 100.0, Part.Box.Min.Y / 100.0, Part.Box.Max.Y / 100.0,
					(Part.Box.Min.Z - Ground) / 100.0, (Part.Box.Max.Z - Ground) / 100.0, Part.Triangles, *PartSlots);
			}
		}
	}

	FAutoConsoleCommand InfoCommand(TEXT("ATC.FleetInfo"),
		TEXT("ATC.FleetInfo [low m]: per airliner model the vertices, Nanite, bounds, material slots and the low parts (gear) within [low m] (1.5) of the lowest point"),
		FConsoleCommandWithArgsDelegate::CreateStatic(&Info));
}

// ---------------------------------------------------------------- ATC.AnimateFleet

#include "FileHelpers.h"
#include "HAL/FileManager.h"
#include "MaterialEditingLibrary.h"
#include "Materials/Material.h"
#include "Materials/MaterialExpressionConstant.h"
#include "Materials/MaterialExpressionConstant3Vector.h"
#include "Materials/MaterialExpressionCustom.h"
#include "Materials/MaterialExpressionLinearInterpolate.h"
#include "Materials/MaterialExpressionPreSkinnedPosition.h"
#include "Materials/MaterialExpressionScalarParameter.h"
#include "Materials/MaterialExpressionTextureCoordinate.h"
#include "Materials/MaterialExpressionTime.h"
#include "Materials/MaterialExpressionTransform.h"
#include "Materials/MaterialExpressionVectorParameter.h"
#include "Materials/MaterialExpressionVertexColor.h"
#include "Materials/MaterialInstanceConstant.h"
#include "Misc/PackageName.h"
#include "Misc/Paths.h"
#include "UObject/Package.h"

namespace ATCFleetAnimation
{
	/**
	 * The UV channel with the animation data (ATCAircraft.cpp reads nothing of it, the materials do): gear = where it folds to
	 * (x, z), fans = the engine's axis (x, z). Every model gets this many channels.
	 */
	constexpr int32 DataChannel = 1;
	const FString Folder = TEXT("/Game/Aircraft/Fleet/Bodies");

	template<typename T>
	T* GetOrCreate(const FString& Name, TArray<UPackage*>& Dirty)
	{
		const FString PackageName = Folder / Name;
		T* Asset = FPackageName::DoesPackageExist(PackageName) ? LoadObject<T>(nullptr, *(PackageName + TEXT(".") + Name)) : nullptr;
		if (!Asset)
		{
			Asset = NewObject<T>(CreatePackage(*PackageName), *Name, RF_Public | RF_Standalone | RF_Transactional);
			FAssetRegistryModule::AssetCreated(Asset);
		}
		Asset->Modify();
		Asset->MarkPackageDirty();
		Dirty.AddUnique(Asset->GetPackage());
		return Asset;
	}

	UMaterialExpression* Make(UMaterial* Material, UClass* Class, int32 X, int32 Y)
	{
		return UMaterialEditingLibrary::CreateMaterialExpression(Material, Class, X, Y);
	}

	UMaterialExpressionScalarParameter* Primitive(UMaterial* Material, const TCHAR* Name, uint8 Index, int32 Y)
	{
		UMaterialExpressionScalarParameter* Value = Cast<UMaterialExpressionScalarParameter>(Make(Material, UMaterialExpressionScalarParameter::StaticClass(), -900, Y));
		Value->ParameterName = Name;
		Value->bUseCustomPrimitiveData = true;
		Value->PrimitiveDataIndex = Index;
		Value->DefaultValue = 0.f;
		return Value;
	}

	/** A custom HLSL node on WPO: the offset is worked out in the model's own axes, then turned into the world's. */
	UMaterialExpressionCustom* Offset(UMaterial* Material, const FString& Code, const TArray<TPair<FName, UMaterialExpression*>>& Inputs)
	{
		UMaterialExpressionCustom* Custom = Cast<UMaterialExpressionCustom>(Make(Material, UMaterialExpressionCustom::StaticClass(), -500, 300));
		Custom->Code = Code;
		Custom->OutputType = CMOT_Float3;
		Custom->Inputs.Reset();
		for (const TPair<FName, UMaterialExpression*>& Input : Inputs)
		{
			FCustomInput& Added = Custom->Inputs.AddDefaulted_GetRef();
			Added.InputName = Input.Key;
			Added.Input.Connect(0, Input.Value);
		}
		UMaterialExpressionTransform* ToWorld = Cast<UMaterialExpressionTransform>(Make(Material, UMaterialExpressionTransform::StaticClass(), -250, 300));
		ToWorld->TransformSourceType = TRANSFORMSOURCE_Local;
		ToWorld->TransformType = TRANSFORM_World;
		ToWorld->Input.Connect(0, Custom);
		UMaterialEditingLibrary::ConnectMaterialProperty(ToWorld, TEXT(""), MP_WorldPositionOffset);
		return Custom;
	}

	UMaterial* StartMaterial(const FString& Name, TArray<UPackage*>& Dirty)
	{
		UMaterial* Material = GetOrCreate<UMaterial>(Name, Dirty);
		UMaterialEditingLibrary::DeleteAllMaterialExpressions(Material);
		Material->SetShadingModel(MSM_DefaultLit);
		bool bRecompile = false;
		Material->SetMaterialUsage(bRecompile, MATUSAGE_Nanite);
		Material->SetMaterialUsage(bRecompile, MATUSAGE_InstancedStaticMeshes);
		return Material;
	}

	/**
	 * M_FleetSpin: the fan, spinner and swirl of a jet engine, turning about the engine's axis (the model's Y) at the
	 * aircraft's Custom Primitive Data 1 (turns a second) from phase 2. Vertices without an axis (0, 0) stay put.
	 */
	UMaterial* MakeSpinMaterial(TArray<UPackage*>& Dirty)
	{
		UMaterial* Material = StartMaterial(TEXT("M_FleetSpin"), Dirty);
		UMaterialExpressionVectorParameter* Color = Cast<UMaterialExpressionVectorParameter>(Make(Material, UMaterialExpressionVectorParameter::StaticClass(), -400, -200));
		Color->ParameterName = TEXT("Color");
		Color->DefaultValue = FLinearColor(0.16f, 0.17f, 0.19f);
		UMaterialEditingLibrary::ConnectMaterialProperty(Color, TEXT(""), MP_BaseColor);
		UMaterialExpressionScalarParameter* Rough = Cast<UMaterialExpressionScalarParameter>(Make(Material, UMaterialExpressionScalarParameter::StaticClass(), -400, -50));
		Rough->ParameterName = TEXT("Roughness");
		Rough->DefaultValue = 0.35f;
		UMaterialEditingLibrary::ConnectMaterialProperty(Rough, TEXT(""), MP_Roughness);
		UMaterialExpressionScalarParameter* Metal = Cast<UMaterialExpressionScalarParameter>(Make(Material, UMaterialExpressionScalarParameter::StaticClass(), -400, 50));
		Metal->ParameterName = TEXT("Metallic");
		Metal->DefaultValue = 0.6f;
		UMaterialEditingLibrary::ConnectMaterialProperty(Metal, TEXT(""), MP_Metallic);
		UMaterialExpressionTextureCoordinate* Axis = Cast<UMaterialExpressionTextureCoordinate>(Make(Material, UMaterialExpressionTextureCoordinate::StaticClass(), -900, 200));
		Axis->CoordinateIndex = DataChannel;
		Offset(Material, TEXT("if (abs(C.x) + abs(C.y) < 0.5) return 0;\n")
			TEXT("float a = 6.2831853 * frac(T * R + F);\n")
			TEXT("float s = sin(a), c = cos(a);\n")
			TEXT("float2 d = float2(P.x - C.x, P.z - C.y);\n")
			TEXT("return float3(d.x * c - d.y * s - d.x, 0, d.x * s + d.y * c - d.y);"),
			{ { TEXT("P"), Make(Material, UMaterialExpressionPreSkinnedPosition::StaticClass(), -900, 100) }, { TEXT("C"), Axis },
			  { TEXT("T"), Make(Material, UMaterialExpressionTime::StaticClass(), -900, 300) }, { TEXT("R"), Primitive(Material, TEXT("FanRate"), 1, 400) },
			  { TEXT("F"), Primitive(Material, TEXT("FanPhase"), 2, 500) } });
		UMaterialEditingLibrary::RecompileMaterial(Material);
		return Material;
	}

	/**
	 * M_FleetGear: the landing gear, folding up into the wing or the belly at Custom Primitive Data 0 (0 down, 1 up): every
	 * vertex goes to its leg's fold line (x, z in the data channel); up, the gear is a line inside the aircraft. Grey, the
	 * tyres (vertex colour red 0) dark.
	 */
	UMaterial* MakeGearMaterial(TArray<UPackage*>& Dirty)
	{
		UMaterial* Material = StartMaterial(TEXT("M_FleetGear"), Dirty);
		UMaterialExpressionVertexColor* Shade = Cast<UMaterialExpressionVertexColor>(Make(Material, UMaterialExpressionVertexColor::StaticClass(), -700, -250));
		UMaterialExpressionConstant3Vector* Tyre = Cast<UMaterialExpressionConstant3Vector>(Make(Material, UMaterialExpressionConstant3Vector::StaticClass(), -700, -400));
		Tyre->Constant = FLinearColor(0.025f, 0.025f, 0.027f);
		UMaterialExpressionVectorParameter* Leg = Cast<UMaterialExpressionVectorParameter>(Make(Material, UMaterialExpressionVectorParameter::StaticClass(), -700, -100));
		Leg->ParameterName = TEXT("Color");
		Leg->DefaultValue = FLinearColor(0.55f, 0.56f, 0.58f);
		UMaterialExpressionLinearInterpolate* Mix = Cast<UMaterialExpressionLinearInterpolate>(Make(Material, UMaterialExpressionLinearInterpolate::StaticClass(), -400, -250));
		Mix->A.Connect(0, Tyre);
		Mix->B.Connect(0, Leg);
		UMaterialEditingLibrary::ConnectMaterialExpressions(Shade, TEXT("R"), Mix, TEXT("Alpha"));
		UMaterialEditingLibrary::ConnectMaterialProperty(Mix, TEXT(""), MP_BaseColor);
		UMaterialExpressionConstant* Rough = Cast<UMaterialExpressionConstant>(Make(Material, UMaterialExpressionConstant::StaticClass(), -400, -100));
		Rough->R = 0.55f;
		UMaterialEditingLibrary::ConnectMaterialProperty(Rough, TEXT(""), MP_Roughness);
		UMaterialExpressionConstant* Metal = Cast<UMaterialExpressionConstant>(Make(Material, UMaterialExpressionConstant::StaticClass(), -400, 0));
		Metal->R = 0.4f;
		UMaterialEditingLibrary::ConnectMaterialProperty(Metal, TEXT(""), MP_Metallic);
		UMaterialExpressionTextureCoordinate* Fold = Cast<UMaterialExpressionTextureCoordinate>(Make(Material, UMaterialExpressionTextureCoordinate::StaticClass(), -900, 200));
		Fold->CoordinateIndex = DataChannel;
		Offset(Material, TEXT("if (abs(C.x) + abs(C.y) < 0.5 || U <= 0) return 0;\n")
			TEXT("return float3((C.x - P.x) * U, 0, (C.y - P.z) * U);"),
			{ { TEXT("P"), Make(Material, UMaterialExpressionPreSkinnedPosition::StaticClass(), -900, 100) }, { TEXT("C"), Fold },
			  { TEXT("U"), Primitive(Material, TEXT("GearUp"), 0, 300) } });
		UMaterialEditingLibrary::RecompileMaterial(Material);
		return Material;
	}

	UMaterialInstanceConstant* MakeInstance(const FString& Name, UMaterial* Parent, const FLinearColor& Color, float Roughness, float Metallic, TArray<UPackage*>& Dirty)
	{
		UMaterialInstanceConstant* Instance = GetOrCreate<UMaterialInstanceConstant>(Name, Dirty);
		Instance->SetParentEditorOnly(Parent);
		Instance->SetVectorParameterValueEditorOnly(FMaterialParameterInfo(TEXT("Color")), Color);
		if (Parent->GetName() == TEXT("M_FleetSpin"))
		{
			Instance->SetScalarParameterValueEditorOnly(FMaterialParameterInfo(TEXT("Roughness")), Roughness);
			Instance->SetScalarParameterValueEditorOnly(FMaterialParameterInfo(TEXT("Metallic")), Metallic);
		}
		Instance->PostEditChange();
		return Instance;
	}

	/** What ATC.AnimateFleet found in one model. */
	struct FResult
	{
		int32 Legs = 0, GearTriangles = 0, Engines = 0, SpinTriangles = 0;
		FString Notes;
	};

	FResult Prepare(UStaticMesh* Mesh, FMeshDescription& Description, bool bApply)
	{
		FResult Result;
		FStaticMeshAttributes Attributes(Description);
		const TVertexAttributesRef<FVector3f> Positions = Attributes.GetVertexPositions();
		TPolygonGroupAttributesRef<FName> SlotNames = Attributes.GetPolygonGroupMaterialSlotNames();
		static const TSet<FName> EngineSlots = { TEXT("FAN"), TEXT("SPIN"), TEXT("SWIRL"), TEXT("LIP"), TEXT("DUCT"), TEXT("CORE"), TEXT("PLUG"), TEXT("NACELLE"), TEXT("GLASS") };
		static const TSet<FName> SpinSlots = { TEXT("FAN"), TEXT("SPIN"), TEXT("SWIRL") };
		const FBox Bounds = Mesh->GetBoundingBox();
		const float Ground = Bounds.Min.Z;

		// Connected parts (vertices at the same place count as one: some models are loose triangles)
		FGroups Groups(Description.Vertices().GetArraySize());
		{
			TMap<FIntVector, int32> Places;
			for (const FVertexID Vertex : Description.Vertices().GetElementIDs())
			{
				const FVector3f P = Positions[Vertex] * 20.f;   // 0.5 mm
				const FIntVector Key(FMath::RoundToInt(P.X), FMath::RoundToInt(P.Y), FMath::RoundToInt(P.Z));
				if (const int32* First = Places.Find(Key))
				{
					Groups.Join(*First, Vertex.GetValue());
				}
				else
				{
					Places.Add(Key, Vertex.GetValue());
				}
			}
		}
		for (const FTriangleID Triangle : Description.Triangles().GetElementIDs())
		{
			const TArrayView<const FVertexID> Corners = Description.GetTriangleVertices(Triangle);
			Groups.Join(Corners[0].GetValue(), Corners[1].GetValue());
			Groups.Join(Corners[0].GetValue(), Corners[2].GetValue());
		}
		// (an engine part: mostly engine or window triangles; a fuselage welded to its windows is no engine)
		struct FPart { FBox Box = FBox(ForceInit); int32 Triangles = 0; int32 EngineTriangles = 0; bool bEngine = false; };
		TMap<int32, FPart> Parts;
		for (const FTriangleID Triangle : Description.Triangles().GetElementIDs())
		{
			const TArrayView<const FVertexID> Corners = Description.GetTriangleVertices(Triangle);
			FPart& Part = Parts.FindOrAdd(Groups.Find(Corners[0].GetValue()));
			for (const FVertexID Corner : Corners)
			{
				Part.Box += FVector(Positions[Corner]);
			}
			++Part.Triangles;
			Part.EngineTriangles += EngineSlots.Contains(SlotNames[Description.GetTrianglePolygonGroup(Triangle)]) ? 1 : 0;
		}
		for (TPair<int32, FPart>& Part : Parts)
		{
			Part.Value.bEngine = Part.Value.EngineTriangles * 2 > Part.Value.Triangles;
		}

		// The wheels: small parts on the ground, joined into legs (wheels within 1 m of each other). On the centre line a
		// wheel may hang up to 60 cm high: some models stand nose up on their main wheels (the 737's nose wheel floats 41 cm)
		TArray<FBox> Legs;
		TSet<int32> Tyres;
		for (const TPair<int32, FPart>& Part : Parts)
		{
			const FBox& Box = Part.Value.Box;
			const bool bLow = Box.Min.Z < Ground + 15.f || (Box.Min.Z < Ground + 60.f && FMath::Abs(Box.GetCenter().X - Bounds.GetCenter().X) < 100.0);
			if (!Part.Value.bEngine && bLow && Box.GetSize().GetMax() < 300.f)
			{
				Tyres.Add(Part.Key);
				Legs.Add(Part.Value.Box);
			}
		}
		for (bool bMerged = true; bMerged;)
		{
			bMerged = false;
			for (int32 A = 0; A < Legs.Num() && !bMerged; ++A)
			{
				for (int32 B = A + 1; B < Legs.Num() && !bMerged; ++B)
				{
					if (Legs[A].ExpandBy(FVector(100.f, 100.f, 0.f)).Intersect(Legs[B]))
					{
						Legs[A] += Legs[B];
						Legs.RemoveAtSwap(B);
						bMerged = true;
					}
				}
			}
		}
		Result.Legs = Legs.Num();

		// Per leg: the leg's column (1 m to the side, 1.5 m fore and aft). Its ceiling is the first surface straight above the
		// middle of the wheels of a part that reaches out of the column (the belly, the wing, the roof of the wheel well); every
		// small part in the column below it is gear
		TArray<FBox> Columns;
		for (const FBox& Leg : Legs)
		{
			Columns.Add(Leg.ExpandBy(FVector(100.f, 150.f, 0.f)));
		}
		auto Inside = [](const FBox& Box, const FBox& Column)
		{
			return Box.Min.X >= Column.Min.X && Box.Max.X <= Column.Max.X && Box.Min.Y >= Column.Min.Y && Box.Max.Y <= Column.Max.Y;
		};
		TArray<float> Ceilings;
		Ceilings.Init(TNumericLimits<float>::Max(), Legs.Num());
		TArray<FIntVector4> Seen;   // per leg: hits, on an engine part, on a part inside the column, too low
		Seen.Init(FIntVector4(0, 0, 0, 0), Legs.Num());
		for (const FTriangleID Triangle : Description.Triangles().GetElementIDs())
		{
			const TArrayView<const FVertexID> Corners = Description.GetTriangleVertices(Triangle);
			const FPart& Part = Parts[Groups.Find(Corners[0].GetValue())];
			const FVector3f A = Positions[Corners[0]], B = Positions[Corners[1]], C = Positions[Corners[2]];
			const float Area = (B.X - A.X) * (C.Y - A.Y) - (C.X - A.X) * (B.Y - A.Y);
			if (FMath::Abs(Area) < 1.f)
			{
				continue;   // standing on its edge, seen from below
			}
			for (int32 Leg = 0; Leg < Legs.Num(); ++Leg)
			{
				const FVector Middle = Legs[Leg].GetCenter();
				const float U = ((B.X - Middle.X) * (C.Y - Middle.Y) - (C.X - Middle.X) * (B.Y - Middle.Y)) / Area;
				const float V = ((C.X - Middle.X) * (A.Y - Middle.Y) - (A.X - Middle.X) * (C.Y - Middle.Y)) / Area;
				const float W = 1.f - U - V;
				if (U < 0.f || V < 0.f || W < 0.f)
				{
					continue;
				}
				const float Z = U * A.Z + V * B.Z + W * C.Z;
				++Seen[Leg].X;
				if (Part.bEngine || Inside(Part.Box, Columns[Leg]) || Z <= Ground + 40.f)
				{
					Seen[Leg].Y += Part.bEngine ? 1 : 0;
					Seen[Leg].Z += !Part.bEngine && Inside(Part.Box, Columns[Leg]) ? 1 : 0;
					Seen[Leg].W += Z <= Ground + 40.f ? 1 : 0;
					continue;
				}
				Ceilings[Leg] = FMath::Min(Ceilings[Leg], Z);
			}
		}
		TMap<int32, int32> GearParts;   // part -> leg
		TMap<FPolygonID, int32> GearPolygons;   // a strut welded to the fuselage or a wing -> leg
		TArray<float> Folds;
		Folds.Init(0.f, Legs.Num());
		for (int32 Leg = 0; Leg < Legs.Num(); ++Leg)
		{
			if (Ceilings[Leg] == TNumericLimits<float>::Max())
			{
				Result.Notes += FString::Printf(TEXT(" [leg %d at x %.1f y %.1f: nothing above, left down (%d surfaces above the wheels: %d engine, %d inside the column, %d low)]"), Leg,
					Legs[Leg].GetCenter().X / 100.0, Legs[Leg].GetCenter().Y / 100.0, Seen[Leg].X, Seen[Leg].Y, Seen[Leg].Z, Seen[Leg].W);
				continue;
			}
			// (gear hangs down: it starts within 2.5 m of the ground; an antenna on the roof above the nose wheel does not)
			float Top = Ground;
			for (const TPair<int32, FPart>& Part : Parts)
			{
				const FBox& Box = Part.Value.Box;
				// (or a brace or a strut that hangs down in the column and runs up into the wing or the body: 1 m tall or more)
				const FVector Middle = Box.GetCenter();
				const bool bBrace = Box.GetSize().GetMax() < 600.f && Box.GetSize().Z >= 100.f && Middle.X >= Columns[Leg].Min.X && Middle.X <= Columns[Leg].Max.X
					&& Middle.Y >= Columns[Leg].Min.Y && Middle.Y <= Columns[Leg].Max.Y && Box.Max.Z < Ceilings[Leg] + 300.f;
				if (!Part.Value.bEngine && ((Inside(Box, Columns[Leg]) && Box.Max.Z < Ceilings[Leg] + 150.f) || bBrace) && Box.Min.Z < FMath::Min(Ceilings[Leg], Ground + 250.f))
				{
					GearParts.Add(Part.Key, Leg);
					Top = FMath::Max(Top, float(Box.Max.Z));
				}
				else if (!Part.Value.bEngine && Box.Min.Z < Ground + 250.f && Box.Max.X > Columns[Leg].Min.X && Box.Min.X < Columns[Leg].Max.X
					&& Box.Max.Y > Columns[Leg].Min.Y && Box.Min.Y < Columns[Leg].Max.Y)
				{
					Result.Notes += FString::Printf(TEXT(" (left: %d tris x %.1f..%.1f y %.1f..%.1f z %.1f..%.1f)"), Part.Value.Triangles, Box.Min.X / 100.0, Box.Max.X / 100.0,
						Box.Min.Y / 100.0, Box.Max.Y / 100.0, (Box.Min.Z - Ground) / 100.0, (Box.Max.Z - Ground) / 100.0);
				}
			}
			// A strut welded to a big part: its polygons close around the wheels (50 cm) and under the surface above
			const FBox Tight = Legs[Leg].ExpandBy(FVector(50.f, 50.f, 0.f));
			int32 Welded = 0;
			for (const FPolygonID Polygon : Description.Polygons().GetElementIDs())
			{
				const TArray<FVertexInstanceID> Instances = Description.GetPolygonVertexInstances(Polygon);
				const FPart& Part = Parts[Groups.Find(Description.GetVertexInstanceVertex(Instances[0]).GetValue())];
				if (Part.bEngine || Part.Box.GetSize().GetMax() < 600.f)
				{
					continue;
				}
				bool bUnder = true;
				for (const FVertexInstanceID Instance : Instances)
				{
					const FVector3f P = Positions[Description.GetVertexInstanceVertex(Instance)];
					bUnder &= P.X >= Tight.Min.X && P.X <= Tight.Max.X && P.Y >= Tight.Min.Y && P.Y <= Tight.Max.Y && P.Z < Ceilings[Leg] - 15.f;
				}
				if (bUnder)
				{
					GearPolygons.Add(Polygon, Leg);
					++Welded;
				}
			}
			if (Welded > 0)
			{
				Result.Notes += FString::Printf(TEXT(" (%d welded strut polygons)"), Welded);
			}
			// It folds into the surface above, or to the top of its strut when that surface is far up (an open wheel well looks up to
			// the roof)
			Folds[Leg] = (Ceilings[Leg] - Top > 150.f ? Top : Ceilings[Leg]) + 30.f;
			Result.Notes += FString::Printf(TEXT(" [leg %d: x %.1f..%.1f y %.1f..%.1f, above %.2f m, folds to %.2f m]"), Leg, Legs[Leg].Min.X / 100.0, Legs[Leg].Max.X / 100.0,
				Legs[Leg].Min.Y / 100.0, Legs[Leg].Max.Y / 100.0, (Ceilings[Leg] - Ground) / 100.0, (Folds[Leg] - Ground) / 100.0);
		}

		// The engines: the fan discs, apart where there is more than 1.5 m between them sideways
		TArray<float> FanX;
		for (const FTriangleID Triangle : Description.Triangles().GetElementIDs())
		{
			if (SlotNames[Description.GetTrianglePolygonGroup(Triangle)] == TEXT("FAN"))
			{
				for (const FVertexID Corner : Description.GetTriangleVertices(Triangle))
				{
					FanX.Add(Positions[Corner].X);
				}
			}
		}
		FanX.Sort();
		TArray<float> Splits;   // between two engines
		for (int32 Index = 1; Index < FanX.Num(); ++Index)
		{
			if (FanX[Index] - FanX[Index - 1] > 150.f)
			{
				Splits.Add(0.5f * (FanX[Index] + FanX[Index - 1]));
			}
		}
		TArray<FBox> Engines;
		Engines.Init(FBox(ForceInit), FanX.Num() > 0 ? Splits.Num() + 1 : 0);
		for (const FTriangleID Triangle : Description.Triangles().GetElementIDs())
		{
			if (SlotNames[Description.GetTrianglePolygonGroup(Triangle)] == TEXT("FAN"))
			{
				for (const FVertexID Corner : Description.GetTriangleVertices(Triangle))
				{
					int32 Engine = 0;
					while (Engine < Splits.Num() && Positions[Corner].X > Splits[Engine])
					{
						++Engine;
					}
					Engines[Engine] += FVector(Positions[Corner]);
				}
			}
		}
		Result.Engines = Engines.Num();
		for (const FBox& Engine : Engines)
		{
			Result.Notes += FString::Printf(TEXT(" [engine x %.2f z %.2f, disc %.1f x %.1f x %.1f m]"), Engine.GetCenter().X / 100.0, (Engine.GetCenter().Z - Ground) / 100.0,
				Engine.GetSize().X / 100.0, Engine.GetSize().Y / 100.0, Engine.GetSize().Z / 100.0);
		}

		// Write: gear into its own slot GEAR, the fold line and the shade per vertex; the engine axis on the fan, spinner and swirl
		FPolygonGroupID GearGroup = INDEX_NONE;
		if (bApply)
		{
			if (Description.GetNumUVElementChannels() < DataChannel + 1)
			{
				Description.SetNumUVChannels(DataChannel + 1);
			}
			TVertexInstanceAttributesRef<FVector2f> UVs = Attributes.GetVertexInstanceUVs();
			if (UVs.GetNumChannels() < DataChannel + 1)
			{
				UVs.SetNumChannels(DataChannel + 1);
			}
			if (GearParts.Num() > 0 || GearPolygons.Num() > 0)
			{
				GearGroup = Description.CreatePolygonGroup();
				SlotNames[GearGroup] = TEXT("GEAR");
			}
		}
		TVertexInstanceAttributesRef<FVector2f> UVs = Attributes.GetVertexInstanceUVs();
		TVertexInstanceAttributesRef<FVector4f> Colors = Attributes.GetVertexInstanceColors();
		TSet<FPolygonID> ToGear;
		for (const FTriangleID Triangle : Description.Triangles().GetElementIDs())
		{
			const TArrayView<const FVertexID> Corners = Description.GetTriangleVertices(Triangle);
			const int32 PartId = Groups.Find(Corners[0].GetValue());
			const FName Slot = SlotNames[Description.GetTrianglePolygonGroup(Triangle)];
			const int32* Leg = GearParts.Find(PartId);
			Leg = Leg ? Leg : GearPolygons.Find(Description.GetTrianglePolygon(Triangle));
			if (Leg)
			{
				++Result.GearTriangles;
				if (bApply)
				{
					ToGear.Add(Description.GetTrianglePolygon(Triangle));
					const FVector2f Fold(Legs[*Leg].GetCenter().X, Folds[*Leg]);
					for (const FVertexInstanceID Instance : Description.GetTriangleVertexInstances(Triangle))
					{
						UVs.Set(Instance, DataChannel, Fold);
						Colors.Set(Instance, Tyres.Contains(PartId) ? FVector4f(0.f, 0.f, 0.f, 1.f) : FVector4f(1.f, 1.f, 1.f, 1.f));
					}
				}
			}
			else if (SpinSlots.Contains(Slot) && Engines.Num() > 0)
			{
				++Result.SpinTriangles;
				if (bApply)
				{
					const FVector Centre = FVector(Positions[Corners[0]] + Positions[Corners[1]] + Positions[Corners[2]]) / 3.0;
					const FBox* Nearest = &Engines[0];
					for (const FBox& Engine : Engines)
					{
						Nearest = FMath::Abs(Engine.GetCenter().X - Centre.X) < FMath::Abs(Nearest->GetCenter().X - Centre.X) ? &Engine : Nearest;
					}
					const FVector2f Axis(Nearest->GetCenter().X, Nearest->GetCenter().Z);
					for (const FVertexInstanceID Instance : Description.GetTriangleVertexInstances(Triangle))
					{
						UVs.Set(Instance, DataChannel, Axis);
					}
				}
			}
		}
		for (const FPolygonID Polygon : ToGear)
		{
			Description.SetPolygonPolygonGroup(Polygon, GearGroup);
		}
		return Result;
	}

	/** The model's .uasset to Saved/Backup_Phase5_Fleet, once (the first, untouched one stays). */
	void Backup(UStaticMesh* Mesh)
	{
		const FString File = FPackageName::LongPackageNameToFilename(Mesh->GetPackage()->GetName(), FPackageName::GetAssetPackageExtension());
		const FString Copy = FPaths::ProjectSavedDir() / TEXT("Backup_Phase5_Fleet") / FPaths::GetCleanFilename(File);
		if (!IFileManager::Get().FileExists(*Copy))
		{
			IFileManager::Get().Copy(*Copy, *File);
		}
	}

	/**
	 * ATC.AnimateFleet [apply]: the airliner models get their gear in a slot GEAR (M_FleetGear, folds up at Custom Primitive
	 * Data 0) and their fans, spinners and swirls on M_FleetSpin (turn at data 1 and 2). Without "apply" it only writes what
	 * it would do. Each model is copied to Saved/Backup_Phase5_Fleet first. Phase 5, 23-12-2026.
	 */
	void AnimateFleet(const TArray<FString>& Args)
	{
		const bool bApply = Args.Contains(TEXT("apply"));
		TArray<UPackage*> Dirty;
		UMaterialInstanceConstant* Gear = nullptr;
		TMap<FName, UMaterialInstanceConstant*> Spin;
		if (bApply)
		{
			UMaterial* SpinMaterial = MakeSpinMaterial(Dirty);
			UMaterial* GearMaterial = MakeGearMaterial(Dirty);
			// The colours of MI_Body_Fan, _Spinner and _Krul (Art/KLM_liveries/import_bodies.py)
			Spin.Add(TEXT("FAN"), MakeInstance(TEXT("MI_FleetSpin_Fan"), SpinMaterial, FLinearColor(0.16f, 0.17f, 0.19f), 0.35f, 0.6f, Dirty));
			Spin.Add(TEXT("SPIN"), MakeInstance(TEXT("MI_FleetSpin_Spinner"), SpinMaterial, FLinearColor(0.012f, 0.012f, 0.014f), 0.45f, 0.2f, Dirty));
			Spin.Add(TEXT("SWIRL"), MakeInstance(TEXT("MI_FleetSpin_Swirl"), SpinMaterial, FLinearColor(0.8f, 0.8f, 0.8f), 0.5f, 0.f, Dirty));
			Gear = MakeInstance(TEXT("MI_FleetGear"), GearMaterial, FLinearColor(0.55f, 0.56f, 0.58f), 0.55f, 0.4f, Dirty);
		}
		int32 Done = 0;
		for (UStaticMesh* Mesh : FleetMeshes())
		{
			FMeshDescription* Description = Mesh->GetMeshDescription(0);
			const FVector Size = Mesh->GetBoundingBox().GetSize();
			if (!Description || FMath::Max(Size.X, Size.Y) < 2800.f)
			{
				continue;   // the small aircraft: their propellers are loose parts already (AddSpinParts)
			}
			if (Mesh->GetMaterialIndex(TEXT("GEAR")) != INDEX_NONE)
			{
				UE_LOG(LogATC, Display, TEXT("ATC.AnimateFleet %s: done before"), *Mesh->GetName());
				continue;
			}
			const int32 Channels = FStaticMeshConstAttributes(*Description).GetVertexInstanceUVs().GetNumChannels();
			if (bApply)
			{
				Backup(Mesh);
				Mesh->Modify();
			}
			const FResult Result = Prepare(Mesh, *Description, bApply);
			UE_LOG(LogATC, Display, TEXT("ATC.AnimateFleet %s: %d UV channels, %d legs, %d gear triangles, %d engines, %d spinning triangles;%s"), *Mesh->GetName(),
				Channels, Result.Legs, Result.GearTriangles, Result.Engines, Result.SpinTriangles, *Result.Notes);
			if (!bApply)
			{
				continue;
			}
			TArray<FStaticMaterial> Slots = Mesh->GetStaticMaterials();
			for (FStaticMaterial& Slot : Slots)
			{
				if (UMaterialInstanceConstant** Turning = Spin.Find(Slot.MaterialSlotName))
				{
					Slot.MaterialInterface = *Turning;
				}
			}
			if (Result.GearTriangles > 0)
			{
				Slots.Add(FStaticMaterial(Gear, TEXT("GEAR"), TEXT("GEAR")));
			}
			Mesh->SetStaticMaterials(Slots);
			Mesh->CommitMeshDescription(0);
			Mesh->Build(false);
			Mesh->PostEditChange();
			Mesh->MarkPackageDirty();
			Dirty.AddUnique(Mesh->GetPackage());
			++Done;
		}
		if (bApply)
		{
			UEditorLoadingAndSavingUtils::SavePackages(Dirty, false);
		}
		UE_LOG(LogATC, Display, TEXT("ATC.AnimateFleet: %d models %s"), Done, bApply ? TEXT("changed and saved (backups in Saved/Backup_Phase5_Fleet)") : TEXT("(dry run: ATC.AnimateFleet apply)"));
	}

	FAutoConsoleCommand AnimateCommand(TEXT("ATC.AnimateFleet"),
		TEXT("ATC.AnimateFleet [apply]: airliner gear in its own slot (folds up) and turning fans; without apply only a report"),
		FConsoleCommandWithArgsDelegate::CreateStatic(&AnimateFleet));
}
