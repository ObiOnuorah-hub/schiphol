// Phase 5 step 8 (23-12-2026, audit B12): the weather on the ground of EHAM. The map's ground (M_TerrainVT, the photo
// terrain) and the asphalt patches over it (M_GroundOverlay) did not read MPC_Environment: rain and snow left the ground dry.
// ATC.WeatherGround [apply] puts a wet layer (darker, smoother) and a snow layer (only where the photo is green: the grass;
// runways, taxiways and aprons are cleared at Schiphol) between their nodes and their result. Dry and without snow both
// layers are exactly 1 and 0: the ground looks as before.
#include "ATCUnits.h"
#include "FileHelpers.h"
#include "HAL/FileManager.h"
#include "HAL/IConsoleManager.h"
#include "MaterialEditingLibrary.h"
#include "Materials/Material.h"
#include "Materials/MaterialExpressionCollectionParameter.h"
#include "Materials/MaterialExpressionConstant.h"
#include "Materials/MaterialExpressionConstant3Vector.h"
#include "Materials/MaterialExpressionCustom.h"
#include "Materials/MaterialExpressionLinearInterpolate.h"
#include "Materials/MaterialExpressionMultiply.h"
#include "Materials/MaterialParameterCollection.h"
#include "Misc/PackageName.h"
#include "Misc/Paths.h"

namespace ATCWeatherGround
{
	const TCHAR* const Materials[] = { TEXT("/Game/EHAM/Materials/M_TerrainVT.M_TerrainVT"), TEXT("/Game/EHAM/Materials/M_GroundOverlay.M_GroundOverlay") };

	FString Describe(const FExpressionInput& Input, const TCHAR* Name, UMaterialEditorOnlyData* Data)
	{
		FString Text = FString::Printf(TEXT(" %s="), Name);
		if (Input.Expression)
		{
			Text += FString::Printf(TEXT("%s[%d]"), *Input.Expression->GetClass()->GetName().Replace(TEXT("MaterialExpression"), TEXT("")), Input.OutputIndex);
		}
		else
		{
			Text += TEXT("none");
		}
		for (TFieldIterator<FStructProperty> It(Data->GetClass()); It; ++It)
		{
			if (It->ContainerPtrToValuePtr<void>(Data) == &Input)
			{
				if (const FBoolProperty* Use = CastField<FBoolProperty>(It->Struct->FindPropertyByName(TEXT("UseConstant"))); Use && Use->GetPropertyValue_InContainer(&Input))
				{
					FString Value;
					It->ExportTextItem_Direct(Value, &Input, nullptr, nullptr, PPF_None);
					Text += TEXT(" (constant: ") + Value + TEXT(")");
				}
			}
		}
		return Text;
	}

	UMaterialExpression* Make(UMaterial* Material, UClass* Class, int32 X, int32 Y)
	{
		return UMaterialEditingLibrary::CreateMaterialExpression(Material, Class, X, Y);
	}

	void WeatherGround(const TArray<FString>& Args)
	{
		const bool bApply = Args.Contains(TEXT("apply"));
		UMaterialParameterCollection* Collection = LoadObject<UMaterialParameterCollection>(nullptr, TEXT("/ATCSim/Environment/MPC_Environment.MPC_Environment"));
		TArray<UPackage*> Dirty;
		for (const TCHAR* Path : Materials)
		{
			UMaterial* Material = LoadObject<UMaterial>(nullptr, Path);
			UMaterialEditorOnlyData* Data = Material ? Material->GetEditorOnlyData() : nullptr;
			if (!Data || !Collection)
			{
				UE_LOG(LogATC, Warning, TEXT("ATC.WeatherGround: %s or MPC_Environment not found"), Path);
				continue;
			}
			const bool bDone = Material->GetExpressions().ContainsByPredicate([](const UMaterialExpression* Expression)
			{
				return Expression && Expression->Desc == TEXT("ATC weather");
			});
			UE_LOG(LogATC, Display, TEXT("ATC.WeatherGround %s: blend %d, shading %d,%s%s%s%s%s"), *Material->GetName(), int32(Material->BlendMode), int32(Material->GetShadingModels().GetFirstShadingModel()),
				*Describe(Data->BaseColor, TEXT("BaseColor"), Data), *Describe(Data->Roughness, TEXT("Roughness"), Data), *Describe(Data->Specular, TEXT("Specular"), Data),
				*Describe(Data->Metallic, TEXT("Metallic"), Data), bDone ? TEXT("; weather layers in already") : TEXT(""));
			if (!bApply || bDone)
			{
				continue;
			}
			// Backup of the untouched material
			const FString File = FPackageName::LongPackageNameToFilename(Material->GetPackage()->GetName(), FPackageName::GetAssetPackageExtension());
			const FString Copy = FPaths::ProjectSavedDir() / TEXT("Backup_Phase5_Ground") / FPaths::GetCleanFilename(File);
			if (!IFileManager::Get().FileExists(*Copy))
			{
				IFileManager::Get().Copy(*Copy, *File);
			}
			Material->Modify();
			auto Parameter = [Material, Collection](const TCHAR* Name, int32 Y)
			{
				UMaterialExpressionCollectionParameter* Value = Cast<UMaterialExpressionCollectionParameter>(Make(Material, UMaterialExpressionCollectionParameter::StaticClass(), -1400, Y));
				Value->Collection = Collection;
				Value->ParameterName = Name;
				Value->ParameterId = Collection->GetParameterId(Name);
				return Value;
			};
			const bool bTerrain = Material->GetName() == TEXT("M_TerrainVT");
			// The old base colour and roughness (a fixed pin becomes a constant node)
			const FExpressionInput OldColor = Data->BaseColor;
			UMaterialExpression* OldRough = Data->Roughness.Expression;
			const int32 OldRoughOutput = Data->Roughness.OutputIndex;
			if (Data->Roughness.UseConstant || !OldRough)
			{
				UMaterialExpressionConstant* Fixed = Cast<UMaterialExpressionConstant>(Make(Material, UMaterialExpressionConstant::StaticClass(), -1400, 700));
				Fixed->R = Data->Roughness.UseConstant ? Data->Roughness.Constant : 0.5f;
				OldRough = Fixed;
				Data->Roughness.UseConstant = false;
			}
			UMaterialExpressionCollectionParameter* Wet = Parameter(TEXT("Wetness"), 400);
			UMaterialExpressionCollectionParameter* Snow = Parameter(TEXT("SnowCover"), 500);

			// Base colour: wet = darker (asphalt and grass both soak), snow over the grass
			UMaterialExpressionCustom* Weather = Cast<UMaterialExpressionCustom>(Make(Material, UMaterialExpressionCustom::StaticClass(), -700, 300));
			Weather->Desc = TEXT("ATC weather");
			Weather->OutputType = CMOT_Float3;
			Weather->Code = bTerrain
				? TEXT("float3 c = C * lerp(1.0, 0.62, saturate(W));\n")
				  TEXT("float green = saturate((C.g - 0.5 * (C.r + C.b)) * 30.0);\n")
				  TEXT("return lerp(c, float3(0.78, 0.8, 0.84), saturate(S) * green);")
				: TEXT("return C * lerp(1.0, 0.62, saturate(W));");
			Weather->Inputs.Reset();
			for (const TPair<FName, UMaterialExpression*>& Input : TArray<TPair<FName, UMaterialExpression*>>{ { TEXT("C"), nullptr }, { TEXT("W"), Wet }, { TEXT("S"), Snow } })
			{
				FCustomInput& Added = Weather->Inputs.AddDefaulted_GetRef();
				Added.InputName = Input.Key;
				if (Input.Value)
				{
					Added.Input.Connect(0, Input.Value);
				}
			}
			Weather->Inputs[0].Input.Expression = OldColor.Expression;
			Weather->Inputs[0].Input.OutputIndex = OldColor.OutputIndex;
			Weather->Inputs[0].Input.Mask = OldColor.Mask;
			Weather->Inputs[0].Input.MaskR = OldColor.MaskR;
			Weather->Inputs[0].Input.MaskG = OldColor.MaskG;
			Weather->Inputs[0].Input.MaskB = OldColor.MaskB;
			Weather->Inputs[0].Input.MaskA = OldColor.MaskA;
			Data->BaseColor.Expression = Weather;
			Data->BaseColor.OutputIndex = 0;
			Data->BaseColor.Mask = 0;
			Data->BaseColor.UseConstant = false;

			// Roughness: a wet surface is smooth (puddles mirror the lights at night)
			UMaterialExpressionLinearInterpolate* Smooth = Cast<UMaterialExpressionLinearInterpolate>(Make(Material, UMaterialExpressionLinearInterpolate::StaticClass(), -700, 600));
			Smooth->Desc = TEXT("ATC weather");
			Smooth->A.Connect(OldRoughOutput, OldRough);
			Smooth->ConstB = 0.18f;
			Smooth->Alpha.Connect(0, Wet);
			Data->Roughness.Connect(0, Smooth);

			UMaterialEditingLibrary::RecompileMaterial(Material);
			Material->MarkPackageDirty();
			Dirty.Add(Material->GetPackage());
			UE_LOG(LogATC, Display, TEXT("ATC.WeatherGround %s: wet layer%s added"), *Material->GetName(), bTerrain ? TEXT(" and snow on the grass") : TEXT(""));
		}
		if (Dirty.Num() > 0)
		{
			UEditorLoadingAndSavingUtils::SavePackages(Dirty, false);
		}
	}

	FAutoConsoleCommand Command(TEXT("ATC.WeatherGround"),
		TEXT("ATC.WeatherGround [apply]: wet and snow layers in the map's ground materials (M_TerrainVT, M_GroundOverlay), read from MPC_Environment; without apply only a report"),
		FConsoleCommandWithArgsDelegate::CreateStatic(&WeatherGround));
}
