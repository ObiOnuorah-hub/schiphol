// The lamp of the aircraft lights (UAircraftLightsComponent): one small ball, one unlit material that flashes and keeps
// it visible from far away. Per-instance custom data: 0 = on, 1-3 = colour, 4 = period (0 = steady), 5 = phase, 6 = duty, 7 = size.

#include "ATCSchematic.h"
#include "ATCUnits.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "Engine/StaticMesh.h"
#include "FileHelpers.h"
#include "HAL/IConsoleManager.h"
#include "MaterialEditingLibrary.h"
#include "Materials/Material.h"
#include "Materials/MaterialExpressionCameraPositionWS.h"
#include "Materials/MaterialExpressionComponentMask.h"
#include "Materials/MaterialExpressionCustom.h"
#include "Materials/MaterialExpressionDistance.h"
#include "Materials/MaterialExpressionEyeAdaptationInverse.h"
#include "Materials/MaterialExpressionLocalPosition.h"
#include "Materials/MaterialExpressionMultiply.h"
#include "Materials/MaterialExpressionPerInstanceCustomData.h"
#include "Materials/MaterialExpressionTime.h"
#include "Materials/MaterialExpressionTransform.h"
#include "Materials/MaterialExpressionViewProperty.h"
#include "Materials/MaterialExpressionWorldPosition.h"
#include "Misc/PackageName.h"

namespace ATCAircraftLights
{
	UMaterial* MakeMaterial()
	{
		const FString PackageName = TEXT("/ATCSim/Lights/M_AircraftLight");
		UMaterial* Material = FPackageName::DoesPackageExist(PackageName) ? LoadObject<UMaterial>(nullptr, *(PackageName + TEXT(".M_AircraftLight"))) : nullptr;
		if (!Material)
		{
			Material = NewObject<UMaterial>(CreatePackage(*PackageName), TEXT("M_AircraftLight"), RF_Public | RF_Standalone | RF_Transactional);
			FAssetRegistryModule::AssetCreated(Material);
		}
		UMaterialEditingLibrary::DeleteAllMaterialExpressions(Material);
		Material->BlendMode = BLEND_Opaque;
		Material->SetShadingModel(MSM_Unlit);
		Material->bUsedWithInstancedStaticMeshes = true;
		auto Make = [Material](UClass* Class, int32 X, int32 Y) { return UMaterialEditingLibrary::CreateMaterialExpression(Material, Class, X, Y); };
		auto Data = [&Make](int32 Index, float Default, int32 Y)
		{
			UMaterialExpressionPerInstanceCustomData* Node = Cast<UMaterialExpressionPerInstanceCustomData>(Make(UMaterialExpressionPerInstanceCustomData::StaticClass(), -1300, Y));
			Node->DataIndex = Index;
			Node->ConstDefaultValue = Default;
			return Node;
		};
		auto Input = [](UMaterialExpressionCustom* Custom, const TCHAR* Name, UMaterialExpression* From)
		{
			FCustomInput In;
			In.InputName = Name;
			In.Input.Connect(0, From);
			Custom->Inputs.Add(In);
		};

		UMaterialExpression* On = Data(0, 1.f, 0);
		UMaterialExpression* Period = Data(4, 0.f, 100);
		UMaterialExpression* Phase = Data(5, 0.f, 200);
		UMaterialExpression* Duty = Data(6, 1.f, 300);
		UMaterialExpression* Size = Data(7, 1.f, 400);
		UMaterialExpressionPerInstanceCustomData3Vector* Color = Cast<UMaterialExpressionPerInstanceCustomData3Vector>(Make(UMaterialExpressionPerInstanceCustomData3Vector::StaticClass(), -1300, -150));
		Color->DataIndex = 1;
		Color->ConstDefaultValue = FLinearColor(1.f, 1.f, 1.f);
		UMaterialExpression* Time = Make(UMaterialExpressionTime::StaticClass(), -1300, 500);

		// Lit now: steady, or the part of the period it flashes
		UMaterialExpressionCustom* Lit = Cast<UMaterialExpressionCustom>(Make(UMaterialExpressionCustom::StaticClass(), -950, 100));
		Lit->Inputs.Reset();
		Lit->OutputType = CMOT_Float1;
		Lit->Description = TEXT("Lit");
		Lit->Code = TEXT("return Period < 0.01 ? On : On * (frac(Clock / max(Period, 0.01) + Phase) < Duty ? 1.0 : 0.0);");
		Input(Lit, TEXT("On"), On);
		Input(Lit, TEXT("Period"), Period);
		Input(Lit, TEXT("Phase"), Phase);
		Input(Lit, TEXT("Duty"), Duty);
		Input(Lit, TEXT("Clock"), Time);

		// Brightness: the same on screen by day and by night; the big lights (landing, strobes) brighter than the navigation lights
		UMaterialExpressionCustom* Bright = Cast<UMaterialExpressionCustom>(Make(UMaterialExpressionCustom::StaticClass(), -650, -100));
		Bright->Inputs.Reset();
		Bright->OutputType = CMOT_Float3;
		Bright->Description = TEXT("Bright");
		Bright->Code = TEXT("return Color * (4.0 + 16.0 * Size * Size);");
		Input(Bright, TEXT("Color"), Color);
		Input(Bright, TEXT("Size"), Size);
		UMaterialExpressionEyeAdaptationInverse* Adapted = Cast<UMaterialExpressionEyeAdaptationInverse>(Make(UMaterialExpressionEyeAdaptationInverse::StaticClass(), -420, -100));
		Adapted->LightValueInput.Connect(0, Bright);
		UMaterialExpressionCustom* Emissive = Cast<UMaterialExpressionCustom>(Make(UMaterialExpressionCustom::StaticClass(), -200, 0));
		Emissive->Inputs.Reset();
		Emissive->OutputType = CMOT_Float3;
		Emissive->Description = TEXT("Emissive");
		Emissive->Code = TEXT("return lerp(float3(0.02, 0.02, 0.022), Glow, Lit);");
		Input(Emissive, TEXT("Glow"), Adapted);
		Input(Emissive, TEXT("Lit"), Lit);
		UMaterialEditingLibrary::ConnectMaterialProperty(Emissive, TEXT(""), MP_EmissiveColor);

		// Size: a lamp of 20 cm is far below a pixel from the tower; a lit one grows with its distance (and with the zoom), so
		// it stays a few pixels wide. An unlit one is a small knob
		UMaterialExpression* Camera = Make(UMaterialExpressionCameraPositionWS::StaticClass(), -1300, 700);
		UMaterialExpressionWorldPosition* World = Cast<UMaterialExpressionWorldPosition>(Make(UMaterialExpressionWorldPosition::StaticClass(), -1300, 800));
		World->WorldPositionShaderOffset = WPT_ExcludeAllShaderOffsets;
		UMaterialExpressionDistance* Distance = Cast<UMaterialExpressionDistance>(Make(UMaterialExpressionDistance::StaticClass(), -1100, 750));
		Distance->A.Connect(0, Camera);
		Distance->B.Connect(0, World);
		UMaterialExpressionViewProperty* Fov = Cast<UMaterialExpressionViewProperty>(Make(UMaterialExpressionViewProperty::StaticClass(), -1300, 900));
		Fov->Property = MEVP_TanHalfFieldOfView;
		UMaterialExpressionComponentMask* FovX = Cast<UMaterialExpressionComponentMask>(Make(UMaterialExpressionComponentMask::StaticClass(), -1100, 900));
		FovX->R = true;
		FovX->G = false;
		FovX->B = false;
		FovX->A = false;
		FovX->Input.Connect(0, Fov);
		UMaterialExpressionCustom* Grow = Cast<UMaterialExpressionCustom>(Make(UMaterialExpressionCustom::StaticClass(), -800, 700));
		Grow->Inputs.Reset();
		Grow->OutputType = CMOT_Float1;
		Grow->Description = TEXT("Grow");
		Grow->Code = TEXT("return lerp(0.3, Size * clamp(Away * Fov / 5600.0, 1.0, 90.0), Lit) - 1.0;");
		Input(Grow, TEXT("Away"), Distance);
		Input(Grow, TEXT("Fov"), FovX);
		Input(Grow, TEXT("Size"), Size);
		Input(Grow, TEXT("Lit"), Lit);
		UMaterialExpressionLocalPosition* Local = Cast<UMaterialExpressionLocalPosition>(Make(UMaterialExpressionLocalPosition::StaticClass(), -800, 900));
		Local->IncludedOffsets = EPositionIncludedOffsets::ExcludeOffsets;
		Local->LocalOrigin = ELocalPositionOrigin::Instance;
		UMaterialExpressionMultiply* Offset = Cast<UMaterialExpressionMultiply>(Make(UMaterialExpressionMultiply::StaticClass(), -550, 800));
		Offset->A.Connect(0, Local);
		Offset->B.Connect(0, Grow);
		// The aircraft turns, pitches and banks: from the lamp's own axes to the world's
		UMaterialExpressionTransform* ToWorld = Cast<UMaterialExpressionTransform>(Make(UMaterialExpressionTransform::StaticClass(), -350, 800));
		ToWorld->TransformSourceType = TRANSFORMSOURCE_Instance;
		ToWorld->TransformType = TRANSFORM_World;
		ToWorld->Input.Connect(0, Offset);
		UMaterialEditingLibrary::ConnectMaterialProperty(ToWorld, TEXT(""), MP_WorldPositionOffset);

		UMaterialEditingLibrary::RecompileMaterial(Material);
		Material->MarkPackageDirty();
		return Material;
	}

	UStaticMesh* MakeMesh(UMaterialInterface* Material)
	{
		// A ball of 20 cm
		const int32 Rings = 5, Sides = 8;
		const double Radius = 10.0;
		auto Point = [Radius](int32 Ring, int32 Side)
		{
			const double Up = UE_DOUBLE_PI * Ring / Rings - UE_DOUBLE_HALF_PI, Around = UE_DOUBLE_TWO_PI * Side / Sides;
			return FVector(FMath::Cos(Up) * FMath::Cos(Around), FMath::Cos(Up) * FMath::Sin(Around), FMath::Sin(Up)) * Radius;
		};
		ATCSchematic::FMeshBuilder Builder;
		for (int32 Ring = 0; Ring < Rings; ++Ring)
		{
			for (int32 Side = 0; Side < Sides; ++Side)
			{
				const FVector A = Point(Ring, Side), B = Point(Ring, Side + 1), C = Point(Ring + 1, Side + 1), D = Point(Ring + 1, Side);
				if (Ring > 0)
				{
					Builder.Triangle(Material, A, B, C, A + B + C);
				}
				if (Ring < Rings - 1)
				{
					Builder.Triangle(Material, A, C, D, A + C + D);
				}
			}
		}
		UStaticMesh* Mesh = Builder.Save(TEXT("/ATCSim/Lights/SM_AircraftLight"));
		// Lit lights grow in the material: bigger bounds keep them from being culled at the screen edge
		Mesh->SetPositiveBoundsExtension(FVector(1200.0));
		Mesh->SetNegativeBoundsExtension(FVector(1200.0));
		Mesh->CalculateExtendedBounds();
		Mesh->MarkPackageDirty();
		return Mesh;
	}

	void CreateCommand(const TArray<FString>& Args)
	{
		UMaterial* Material = MakeMaterial();
		UStaticMesh* Mesh = MakeMesh(Material);
		UEditorLoadingAndSavingUtils::SavePackages({ Material->GetPackage(), Mesh->GetPackage() }, false);
		UE_LOG(LogATC, Display, TEXT("ATC.CreateAircraftLights: %s and %s saved"), *Mesh->GetPathName(), *Material->GetPathName());
	}

	FAutoConsoleCommand CreateAircraftLightsCommand(TEXT("ATC.CreateAircraftLights"), TEXT("Build the lamp mesh and material of the aircraft lights (/ATCSim/Lights)"),
		FConsoleCommandWithArgsDelegate::CreateStatic(&CreateCommand));
}
