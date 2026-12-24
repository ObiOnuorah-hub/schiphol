// ATC.CreateExampleContent: builds every example asset and the showcase map from code, so the content can always
// be regenerated. Run it in the editor (Output Log > Cmd) or headless with -ExecCmds.

#include "ATCExampleContent.h"
#include "ATCNiagaraTools.h"
#include "ATCTaxiLights.h"
#include "AircraftMovementComponent.h"
#include "AircraftTypeData.h"
#include "AirportData.h"
#include "AirportSubsystem.h"
#include "ATCAircraft.h"
#include "ATCUnits.h"
#include "EnvironmentTypes.h"
#include "GMICamera.h"
#include "GMICameraSubsystem.h"
#include "InputAction.h"
#include "InputMappingContext.h"
#include "LensSetData.h"
#include "LightingRigComponent.h"
#include "MonitorDisplay.h"
#include "PTZControllerComponent.h"
#include "ScenarioData.h"
#include "Stand.h"
#include "TaxiRoute.h"
#include "TrafficMixData.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "Components/DirectionalLightComponent.h"
#include "Components/SkyAtmosphereComponent.h"
#include "Components/SkyLightComponent.h"
#include "Components/SplineComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Components/VolumetricCloudComponent.h"
#include "Engine/Blueprint.h"
#include "Engine/BlueprintGeneratedClass.h"
#include "Engine/DirectionalLight.h"
#include "Engine/ExponentialHeightFog.h"
#include "Engine/PostProcessVolume.h"
#include "Engine/SkyLight.h"
#include "Engine/StaticMesh.h"
#include "Engine/StaticMeshActor.h"
#include "Engine/StaticMeshSocket.h"
#include "Engine/TextureRenderTarget2D.h"
#include "FileHelpers.h"
#include "GameFramework/PlayerStart.h"
#include "GameplayTagsManager.h"
#include "HAL/IConsoleManager.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "MaterialEditingLibrary.h"
#include "Materials/Material.h"
#include "Materials/MaterialExpressionCollectionParameter.h"
#include "Materials/MaterialExpressionConstant.h"
#include "Materials/MaterialExpressionConstant3Vector.h"
#include "Materials/MaterialExpressionEyeAdaptationInverse.h"
#include "Materials/MaterialExpressionFontSampleParameter.h"
#include "Materials/MaterialExpressionMin.h"
#include "Materials/MaterialExpressionSmoothStep.h"
#include "Materials/MaterialExpressionVertexColor.h"
#include "Engine/Font.h"
#include "Materials/MaterialExpressionLinearInterpolate.h"
#include "Materials/MaterialExpressionMultiply.h"
#include "Materials/MaterialExpressionScalarParameter.h"
#include "Materials/MaterialExpressionTextureSampleParameter2D.h"
#include "Materials/MaterialInstanceConstant.h"
#include "Materials/MaterialParameterCollection.h"
#include "Editor.h"
#include "MeshDescription.h"
#include "Misc/PackageName.h"
#include "StaticMeshAttributes.h"
#include "StaticMeshOperations.h"
#include "UObject/UObjectIterator.h"

namespace ATCExample
{
	TArray<UPackage*> Dirty;

	FGameplayTag Tag(const TCHAR* Name)
	{
		return UGameplayTagsManager::Get().RequestGameplayTag(FName(Name), true);
	}

	/** Loads the asset if it exists, otherwise creates it; either way it is marked for saving. */
	template<typename T>
	T* GetOrCreate(const FString& Folder, const FString& Name)
	{
		const FString PackageName = Folder / Name;
		T* Asset = nullptr;
		if (FPackageName::DoesPackageExist(PackageName))
		{
			Asset = LoadObject<T>(nullptr, *(PackageName + TEXT(".") + Name));
		}
		if (!Asset)
		{
			UPackage* Package = CreatePackage(*PackageName);
			Asset = NewObject<T>(Package, *Name, RF_Public | RF_Standalone | RF_Transactional);
			FAssetRegistryModule::AssetCreated(Asset);
		}
		Asset->Modify();
		Asset->MarkPackageDirty();
		Dirty.AddUnique(Asset->GetPackage());
		return Asset;
	}

	UClass* MakeBlueprint(UClass* Parent, const FString& Folder, const FString& Name)
	{
		const FString PackageName = Folder / Name;
		UBlueprint* Blueprint = FPackageName::DoesPackageExist(PackageName) ? LoadObject<UBlueprint>(nullptr, *(PackageName + TEXT(".") + Name)) : nullptr;
		if (!Blueprint)
		{
			UPackage* Package = CreatePackage(*PackageName);
			Blueprint = FKismetEditorUtilities::CreateBlueprint(Parent, Package, FName(*Name), BPTYPE_Normal, UBlueprint::StaticClass(),
				UBlueprintGeneratedClass::StaticClass());
			FAssetRegistryModule::AssetCreated(Blueprint);
			FKismetEditorUtilities::CompileBlueprint(Blueprint);
			Blueprint->MarkPackageDirty();
			Dirty.AddUnique(Package);
		}
		return Blueprint->GeneratedClass;
	}

	// ---------------------------------------------------------------- Materials

	UMaterialParameterCollection* MakeEnvironmentParameters()
	{
		UMaterialParameterCollection* Collection = GetOrCreate<UMaterialParameterCollection>(TEXT("/ATCSim/Environment"), TEXT("MPC_Environment"));
		for (const TCHAR* Name : { TEXT("Wetness"), TEXT("SnowCover"), TEXT("CloudCoverage"), TEXT("NightAmount"), TEXT("PrecipitationRate") })
		{
			if (!Collection->GetParameterId(Name).IsValid())
			{
				FCollectionScalarParameter Parameter;
				Parameter.ParameterName = Name;
				Parameter.DefaultValue = 0.f;
				Collection->ScalarParameters.Add(Parameter);
			}
		}
		Collection->PostEditChange();
		return Collection;
	}

	UMaterialExpression* Make(UMaterial* Material, UClass* Class, int32 X, int32 Y)
	{
		return UMaterialEditingLibrary::CreateMaterialExpression(Material, Class, X, Y);
	}

	UMaterialExpressionConstant3Vector* Color(UMaterial* Material, const FLinearColor& Value, int32 X, int32 Y)
	{
		UMaterialExpressionConstant3Vector* Expression = Cast<UMaterialExpressionConstant3Vector>(Make(Material, UMaterialExpressionConstant3Vector::StaticClass(), X, Y));
		Expression->Constant = Value;
		return Expression;
	}

	UMaterialExpressionCollectionParameter* Parameter(UMaterial* Material, UMaterialParameterCollection* Collection, const TCHAR* Name, int32 X, int32 Y)
	{
		UMaterialExpressionCollectionParameter* Expression = Cast<UMaterialExpressionCollectionParameter>(Make(Material, UMaterialExpressionCollectionParameter::StaticClass(), X, Y));
		Expression->Collection = Collection;
		Expression->ParameterName = Name;
		Expression->ParameterId = Collection->GetParameterId(Name);
		return Expression;
	}

	UMaterial* StartMaterial(const FString& Folder, const FString& Name)
	{
		UMaterial* Material = GetOrCreate<UMaterial>(Folder, Name);
		UMaterialEditingLibrary::DeleteAllMaterialExpressions(Material);
		return Material;
	}

	/**
	 * Unlit, emissive = the camera feed. The feed is already exposed by the camera itself: the inverse of the
	 * viewer's eye adaptation keeps the screen as bright as a real screen, in a dark cab as well as in daylight.
	 */
	UMaterial* MakeMonitorMaterial()
	{
		UMaterial* Material = StartMaterial(TEXT("/ATCSim/Materials"), TEXT("M_Monitor"));
		Material->SetShadingModel(MSM_Unlit);
		UMaterialExpressionTextureSampleParameter2D* Feed = Cast<UMaterialExpressionTextureSampleParameter2D>(
			Make(Material, UMaterialExpressionTextureSampleParameter2D::StaticClass(), -600, 0));
		Feed->ParameterName = TEXT("Feed");
		Feed->Texture = LoadObject<UTexture>(nullptr, TEXT("/Engine/EngineResources/DefaultTexture.DefaultTexture"));
		Feed->SamplerType = SAMPLERTYPE_Color;
		UMaterialExpressionScalarParameter* Brightness = Cast<UMaterialExpressionScalarParameter>(Make(Material, UMaterialExpressionScalarParameter::StaticClass(), -600, 250));
		Brightness->ParameterName = TEXT("Brightness");
		Brightness->DefaultValue = 0.9f;
		UMaterialExpressionMultiply* Lit = Cast<UMaterialExpressionMultiply>(Make(Material, UMaterialExpressionMultiply::StaticClass(), -350, 50));
		UMaterialEditingLibrary::ConnectMaterialExpressions(Feed, TEXT("RGB"), Lit, TEXT("A"));
		UMaterialEditingLibrary::ConnectMaterialExpressions(Brightness, TEXT(""), Lit, TEXT("B"));
		UMaterialExpressionEyeAdaptationInverse* Adapted = Cast<UMaterialExpressionEyeAdaptationInverse>(Make(Material, UMaterialExpressionEyeAdaptationInverse::StaticClass(), -150, 50));
		Adapted->LightValueInput.Connect(0, Lit);
		UMaterialEditingLibrary::ConnectMaterialProperty(Adapted, TEXT(""), MP_EmissiveColor);
		UMaterialEditingLibrary::RecompileMaterial(Material);
		return Material;
	}

	ULensSetData* MakeLensSet()
	{
		ULensSetData* Lenses = GetOrCreate<ULensSetData>(TEXT("/Game/Camera"), TEXT("DA_LensSet_GMI"));
		auto Lens = [](const TCHAR* Name, float FocalMm)
		{
			FLensPreset Preset;
			Preset.Name = FText::FromString(Name);
			Preset.FocalLengthMm = FocalMm;
			Preset.SensorWidthMm = 36.f;
			return Preset;
		};
		// 73.7, 39.6, 20.4 and 5.2 degrees; a custom lens is one more row
		Lenses->Lenses = { Lens(TEXT("Wide"), 24.f), Lens(TEXT("Normal"), 50.f), Lens(TEXT("Tele"), 100.f), Lens(TEXT("Custom"), 400.f) };
		UEditorLoadingAndSavingUtils::SavePackages({ Lenses->GetPackage() }, false);
		return Lenses;
	}

	void MakeCameraInput()
	{
		const FString Folder = TEXT("/ATCSim/Input");
		auto Action = [&Folder](const TCHAR* Name, const TCHAR* Description)
		{
			UInputAction* Result = GetOrCreate<UInputAction>(Folder, Name);
			Result->ValueType = EInputActionValueType::Axis1D;
			Result->ActionDescription = FText::FromString(Description);
			// The project's own mappings keep their keys (the VR template moves with the right hand)
			Result->bConsumeInput = false;
			return Result;
		};
		FGMIInputActions Actions;
		Actions.Pan = Action(TEXT("IA_GMI_Pan"), TEXT("GMI camera: pan (right +)"));
		Actions.Tilt = Action(TEXT("IA_GMI_Tilt"), TEXT("GMI camera: tilt (up +)"));
		Actions.Zoom = Action(TEXT("IA_GMI_Zoom"), TEXT("GMI camera: zoom (in +)"));
		Actions.NextCamera = Action(TEXT("IA_GMI_NextCamera"), TEXT("GMI camera: next (+1) or previous (-1) camera"));
		Actions.NextPreset = Action(TEXT("IA_GMI_NextPreset"), TEXT("GMI camera: next (+1) or previous (-1) preset"));
		Actions.Preset = Action(TEXT("IA_GMI_Preset"), TEXT("GMI camera: preset number (1 = first)"));
		Actions.Lens = Action(TEXT("IA_GMI_Lens"), TEXT("GMI camera: next lens"));
		UInputMappingContext* Context = GetOrCreate<UInputMappingContext>(Folder, TEXT("IMC_GMI"));
		Context->UnmapAll();
		UGMICameraSubsystem::AddDefaultMappings(Context, Actions);
		TArray<UPackage*> Packages = { Context->GetPackage(), Actions.Pan->GetPackage(), Actions.Tilt->GetPackage(), Actions.Zoom->GetPackage(),
			Actions.NextCamera->GetPackage(), Actions.NextPreset->GetPackage(), Actions.Preset->GetPackage(), Actions.Lens->GetPackage() };
		UEditorLoadingAndSavingUtils::SavePackages(Packages, false);
		UE_LOG(LogATC, Display, TEXT("ATC.CreateCameraInput: %d mappings in %s/IMC_GMI"), Context->GetMappings().Num(), *Folder);
	}

	FAutoConsoleCommand CreateCameraInputCommand(TEXT("ATC.CreateCameraInput"),
		TEXT("Input actions and mapping context for the GMI cameras (/ATCSim/Input): keys, gamepad and VR controller"),
		FConsoleCommandDelegate::CreateLambda([]() { MakeCameraInput(); }));

	/**
	 * Translucent text for the screens: changing opaque text leaves a ghost in the temporal anti-aliasing. The engine's
	 * DefaultTextMaterialTranslucent is not cooked by itself; this instance lives in /ATCSim (always cooked) and so
	 * takes its parent into the package.
	 */
	void MakeTextMaterial()
	{
		UMaterialInstanceConstant* Text = GetOrCreate<UMaterialInstanceConstant>(TEXT("/ATCSim/Materials"), TEXT("MI_TextTranslucent"));
		Text->SetParentEditorOnly(LoadObject<UMaterialInterface>(nullptr, TEXT("/Engine/EngineMaterials/DefaultTextMaterialTranslucent.DefaultTextMaterialTranslucent")));
		Text->PostEditChange();

		// Phase 5 (audit B13): text that shines like the screen it is on. Unlit and translucent; emissive = the text colour through
		// the inverse of the eye adaptation, like M_Monitor, so it is as bright at night and in fog as by day (the engine's text
		// material was dark there). The font is a distance field (RobotoDistanceField): the edge of a letter at 0.5, in the red of
		// a grey page or the alpha of a white one
		UMaterial* Screen = StartMaterial(TEXT("/ATCSim/Materials"), TEXT("M_TextScreen"));
		Screen->SetShadingModel(MSM_Unlit);
		Screen->BlendMode = BLEND_Translucent;
		UMaterialExpressionFontSampleParameter* Font = Cast<UMaterialExpressionFontSampleParameter>(Make(Screen, UMaterialExpressionFontSampleParameter::StaticClass(), -800, 200));
		Font->ParameterName = TEXT("Font");
		Font->Font = LoadObject<UFont>(nullptr, TEXT("/Engine/EngineFonts/RobotoDistanceField.RobotoDistanceField"));
		Font->FontTexturePage = 0;
		UMaterialExpressionMin* Distance = Cast<UMaterialExpressionMin>(Make(Screen, UMaterialExpressionMin::StaticClass(), -550, 200));
		UMaterialEditingLibrary::ConnectMaterialExpressions(Font, TEXT("R"), Distance, TEXT("A"));
		UMaterialEditingLibrary::ConnectMaterialExpressions(Font, TEXT("A"), Distance, TEXT("B"));
		UMaterialExpressionSmoothStep* Edge = Cast<UMaterialExpressionSmoothStep>(Make(Screen, UMaterialExpressionSmoothStep::StaticClass(), -350, 200));
		Edge->ConstMin = 0.42f;
		Edge->ConstMax = 0.58f;
		Edge->Value.Connect(0, Distance);
		UMaterialEditingLibrary::ConnectMaterialProperty(Edge, TEXT(""), MP_Opacity);
		UMaterialExpressionVertexColor* Color = Cast<UMaterialExpressionVertexColor>(Make(Screen, UMaterialExpressionVertexColor::StaticClass(), -550, 0));
		UMaterialExpressionEyeAdaptationInverse* Adapted = Cast<UMaterialExpressionEyeAdaptationInverse>(Make(Screen, UMaterialExpressionEyeAdaptationInverse::StaticClass(), -250, 0));
		Adapted->LightValueInput.Connect(0, Color);
		UMaterialEditingLibrary::ConnectMaterialProperty(Adapted, TEXT(""), MP_EmissiveColor);
		UMaterialEditingLibrary::RecompileMaterial(Screen);

		// The older instance only when it is new (saving it again would only change the file)
		TArray<UPackage*> Packages = { Screen->GetPackage() };
		if (!FPackageName::DoesPackageExist(Text->GetPackage()->GetName()))
		{
			Packages.Add(Text->GetPackage());
		}
		UEditorLoadingAndSavingUtils::SavePackages(Packages, false);
		UE_LOG(LogATC, Display, TEXT("ATC.CreateTextMaterial: %s, %s"), *Text->GetPathName(), *Screen->GetPathName());
	}

	FAutoConsoleCommand CreateTextMaterialCommand(TEXT("ATC.CreateTextMaterial"), TEXT("Translucent text materials for the screens (/ATCSim/Materials/MI_TextTranslucent and M_TextScreen, which shines like its screen)"),
		FConsoleCommandDelegate::CreateLambda([]() { MakeTextMaterial(); }));

	/** Yellow taxiway paint. The lights at night are separate meshes along the taxi routes (ATC.CreateTaxiLights). */
	UMaterial* MakeTaxiLineMaterial()
	{
		UMaterial* Material = StartMaterial(TEXT("/ATCSim/Materials"), TEXT("M_TaxiLine"));
		UMaterialEditingLibrary::ConnectMaterialProperty(Color(Material, FLinearColor(0.85f, 0.6f, 0.02f), -300, 0), TEXT(""), MP_BaseColor);
		UMaterialExpressionConstant* Roughness = Cast<UMaterialExpressionConstant>(Make(Material, UMaterialExpressionConstant::StaticClass(), -300, 150));
		Roughness->R = 0.6f;
		UMaterialEditingLibrary::ConnectMaterialProperty(Roughness, TEXT(""), MP_Roughness);
		Material->bUsedWithSplineMeshes = true;
		UMaterialEditingLibrary::RecompileMaterial(Material);
		return Material;
	}

	UMaterial* MakeGroundMaterial(const FString& Folder, const FString& Name, const FLinearColor& Base, UMaterialParameterCollection* Collection, float DryRoughness)
	{
		UMaterial* Material = StartMaterial(Folder, Name);

		UMaterialExpressionConstant3Vector* Dry = Color(Material, Base, -900, 0);
		UMaterialExpressionMultiply* WetColor = Cast<UMaterialExpressionMultiply>(Make(Material, UMaterialExpressionMultiply::StaticClass(), -700, 80));
		WetColor->ConstB = 0.55f;
		UMaterialEditingLibrary::ConnectMaterialExpressions(Dry, TEXT(""), WetColor, TEXT("A"));
		UMaterialExpressionCollectionParameter* Wetness = Parameter(Material, Collection, TEXT("Wetness"), -900, 200);

		UMaterialExpressionLinearInterpolate* WetLerp = Cast<UMaterialExpressionLinearInterpolate>(Make(Material, UMaterialExpressionLinearInterpolate::StaticClass(), -500, 0));
		UMaterialEditingLibrary::ConnectMaterialExpressions(Dry, TEXT(""), WetLerp, TEXT("A"));
		UMaterialEditingLibrary::ConnectMaterialExpressions(WetColor, TEXT(""), WetLerp, TEXT("B"));
		UMaterialEditingLibrary::ConnectMaterialExpressions(Wetness, TEXT(""), WetLerp, TEXT("Alpha"));

		UMaterialExpressionLinearInterpolate* SnowLerp = Cast<UMaterialExpressionLinearInterpolate>(Make(Material, UMaterialExpressionLinearInterpolate::StaticClass(), -300, 0));
		UMaterialEditingLibrary::ConnectMaterialExpressions(WetLerp, TEXT(""), SnowLerp, TEXT("A"));
		UMaterialEditingLibrary::ConnectMaterialExpressions(Color(Material, FLinearColor(0.85f, 0.87f, 0.9f), -500, 150), TEXT(""), SnowLerp, TEXT("B"));
		UMaterialEditingLibrary::ConnectMaterialExpressions(Parameter(Material, Collection, TEXT("SnowCover"), -500, 250), TEXT(""), SnowLerp, TEXT("Alpha"));
		UMaterialEditingLibrary::ConnectMaterialProperty(SnowLerp, TEXT(""), MP_BaseColor);

		UMaterialExpressionLinearInterpolate* Roughness = Cast<UMaterialExpressionLinearInterpolate>(Make(Material, UMaterialExpressionLinearInterpolate::StaticClass(), -300, 300));
		Roughness->ConstA = DryRoughness;
		Roughness->ConstB = FMath::Min(DryRoughness, 0.2f);
		UMaterialEditingLibrary::ConnectMaterialExpressions(Wetness, TEXT(""), Roughness, TEXT("Alpha"));
		UMaterialEditingLibrary::ConnectMaterialProperty(Roughness, TEXT(""), MP_Roughness);

		UMaterialEditingLibrary::RecompileMaterial(Material);
		return Material;
	}

	// ---------------------------------------------------------------- Data

	UAircraftTypeData* MakeAircraftType(const TCHAR* ICAO, const TCHAR* Name, EAerodromeCode Code, EWakeCategory Wake, float Span, float Length,
		float Wheelbase, float MaxTaxiKt, float PushKt)
	{
		UAircraftTypeData* Type = GetOrCreate<UAircraftTypeData>(FString(TEXT("/Game/Aircraft/")) + ICAO, FString(TEXT("DA_AircraftType_")) + ICAO);
		Type->ICAOType = ICAO;
		Type->DisplayName = FText::FromString(Name);
		Type->AerodromeCode = Code;
		Type->WakeCategory = Wake;
		Type->WingspanM = Span;
		Type->LengthM = Length;
		Type->WheelbaseM = Wheelbase;
		Type->MaxTaxiSpeedKt = MaxTaxiKt;
		Type->PushbackSpeedKt = PushKt;
		return Type;
	}

	/** Rotation that turns an airliner model nose to +X: the long side is the fuselage, the highest point is the top of the fin. */
	FRotator NoseForward(const UStaticMesh* Mesh)
	{
		const FBox Box = Mesh->GetBoundingBox();
		bool bAlongX = Box.GetSize().X >= Box.GetSize().Y;
		FVector Top(0.0, 0.0, -UE_BIG_NUMBER);
		if (const FMeshDescription* Description = Mesh->GetMeshDescription(0))
		{
			const TVertexAttributesConstRef<FVector3f> Positions = FStaticMeshConstAttributes(*Description).GetVertexPositions();
			for (const FVertexID Vertex : Description->Vertices().GetElementIDs())
			{
				Top = Positions[Vertex].Z > Top.Z ? FVector(Positions[Vertex]) : Top;
			}
		}
		// Wider than long (787, A380): the fin top lies far back along the fuselage and in the middle of the span
		const double OffX = FMath::Abs(Top.X - Box.GetCenter().X) / FMath::Max(Box.GetSize().X, 1.0);
		const double OffY = FMath::Abs(Top.Y - Box.GetCenter().Y) / FMath::Max(Box.GetSize().Y, 1.0);
		if (FMath::Max(OffX, OffY) > 0.25 && FMath::Min(OffX, OffY) < 0.1)
		{
			bAlongX = OffX > OffY;
		}
		const double TailSide = bAlongX ? Top.X - Box.GetCenter().X : Top.Y - Box.GetCenter().Y;
		const FVector Nose = bAlongX ? FVector(TailSide > 0.0 ? -1.0 : 1.0, 0.0, 0.0) : FVector(0.0, TailSide > 0.0 ? -1.0 : 1.0, 0.0);
		return FRotator(0.0, -Nose.Rotation().Yaw, 0.0);
	}

	/** The vertices of a model in the aircraft's own axes (cm, nose along +X). */
	TArray<FVector> PlacedVertices(const UStaticMesh* Mesh, const FTransform& Offset)
	{
		TArray<FVector> Result;
		if (const FMeshDescription* Description = Mesh->GetMeshDescription(0))
		{
			const TVertexAttributesConstRef<FVector3f> Positions = FStaticMeshConstAttributes(*Description).GetVertexPositions();
			Result.Reserve(Description->Vertices().Num());
			for (const FVertexID Vertex : Description->Vertices().GetElementIDs())
			{
				Result.Add(Offset.TransformPosition(FVector(Positions[Vertex])));
			}
		}
		return Result;
	}

	/** Points over the whole surface (the corners, and every half metre on the big triangles), in the aircraft's own axes. */
	TArray<FVector> PlacedSurface(const UStaticMesh* Mesh, const FTransform& Offset)
	{
		TArray<FVector> Result = PlacedVertices(Mesh, Offset);
		if (const FMeshDescription* Description = Mesh->GetMeshDescription(0))
		{
			const TVertexAttributesConstRef<FVector3f> Positions = FStaticMeshConstAttributes(*Description).GetVertexPositions();
			for (const FTriangleID Triangle : Description->Triangles().GetElementIDs())
			{
				const TArrayView<const FVertexID> Corners = Description->GetTriangleVertices(Triangle);
				const FVector A = Offset.TransformPosition(FVector(Positions[Corners[0]])), B = Offset.TransformPosition(FVector(Positions[Corners[1]])), C = Offset.TransformPosition(FVector(Positions[Corners[2]]));
				const int32 Steps = FMath::Min(FMath::CeilToInt(FMath::Max3(FVector::Dist(A, B), FVector::Dist(B, C), FVector::Dist(C, A)) / 50.0), 24);
				for (int32 I = 0; Steps > 1 && I <= Steps; ++I)
				{
					for (int32 J = 0; J <= Steps - I; ++J)
					{
						Result.Add(A + (B - A) * (double(I) / Steps) + (C - A) * (double(J) / Steps));
					}
				}
			}
		}
		return Result;
	}

	/** Where the wheels of a model touch the ground: the groups of vertices within 25 cm of its lowest point. */
	struct FModelGear
	{
		bool bFound = false;
		float MainX = 0.f;
		float MainZ = 0.f;
		float NoseX = 0.f;
		float NoseZ = 0.f;
	};

	FModelGear FindGear(const TArray<FVector>& Vertices)
	{
		FModelGear Gear;
		double Lowest = UE_BIG_NUMBER;
		for (const FVector& V : Vertices)
		{
			Lowest = FMath::Min(Lowest, V.Z);
		}
		TArray<FVector> Low = Vertices.FilterByPredicate([Lowest](const FVector& V) { return V.Z < Lowest + 25.0; });
		Low.Sort([](const FVector& A, const FVector& B) { return A.X > B.X; });
		if (Low.Num() < 2)
		{
			return Gear;
		}
		// The front group is the nose gear: close to the centre line, and the main gear well behind it
		int32 Split = INDEX_NONE;
		for (int32 Index = 1; Index < Low.Num() && Split == INDEX_NONE; ++Index)
		{
			Split = Low[Index - 1].X - Low[Index].X > 400.0 ? Index : INDEX_NONE;
		}
		if (Split == INDEX_NONE)
		{
			return Gear;
		}
		double NoseLow = UE_BIG_NUMBER, MainLow = UE_BIG_NUMBER, Beside = 0.0;
		for (int32 Index = 0; Index < Low.Num(); ++Index)
		{
			if (Index < Split)
			{
				NoseLow = FMath::Min(NoseLow, Low[Index].Z);
				Beside = FMath::Max(Beside, FMath::Abs(Low[Index].Y));
			}
			else
			{
				MainLow = FMath::Min(MainLow, Low[Index].Z);
			}
		}
		if (Beside > 150.0)
		{
			return Gear;
		}
		Gear.bFound = true;
		Gear.NoseX = 0.5f * (Low[0].X + Low[Split - 1].X);
		Gear.MainX = 0.5f * (Low[Split].X + Low.Last().X);
		Gear.NoseZ = NoseLow;
		Gear.MainZ = MainLow;
		return Gear;
	}

	/** Where a model has its lights (see FAircraftLightPoints). */
	FAircraftLightPoints FindLights(const TArray<FVector>& Vertices, float LengthCm)
	{
		FAircraftLightPoints Points;
		double Span = 0.0;
		for (const FVector& V : Vertices)
		{
			Span = FMath::Max(Span, FMath::Abs(V.Y));
		}
		if (Span < 500.0)
		{
			return Points;
		}
		FVector Tip = FVector::ZeroVector;
		int32 Tips = 0;
		double Roof = -UE_BIG_NUMBER, Keel = UE_BIG_NUMBER, Half = 0.0, GearFront = 0.0;
		double RoofX = 0.0, KeelX = 0.0;
		for (const FVector& V : Vertices)
		{
			const double Beside = FMath::Abs(V.Y);
			if (Beside > Span - 40.0)
			{
				Tip += FVector(V.X, Beside, V.Z);
				++Tips;
			}
			if (Beside < 40.0 && V.X > 0.08 * LengthCm && V.X < 0.2 * LengthCm)
			{
				if (V.Z > Roof) { Roof = V.Z; RoofX = V.X; }
				if (V.Z < Keel) { Keel = V.Z; KeelX = V.X; }
			}
			if (V.X > 0.28 * LengthCm && V.X < 0.36 * LengthCm && Beside < 400.0)
			{
				Half = FMath::Max(Half, Beside);
			}
			if (V.Z < 40.0 && Beside < 150.0)
			{
				GearFront = FMath::Max(GearFront, V.X);
			}
		}
		Points.Wingtip = Tip / FMath::Max(Tips, 1);
		Points.Wingtip.Y = Span + 4.0;
		Points.Top = FVector(RoofX, 0.0, Roof + 6.0);
		Points.Belly = FVector(KeelX, 0.0, Keel - 6.0);
		Points.NoseGear = FVector(GearFront + 10.0, 0.0, FMath::Clamp(0.6 * Keel, 90.0, 190.0));
		// Tail cone: the rearmost part of the fuselage, under the fin and between the tailplanes
		FVector Tail(UE_BIG_NUMBER, 0.0, 0.0);
		FVector Root(-UE_BIG_NUMBER, 0.0, 0.0);
		for (const FVector& V : Vertices)
		{
			const double Beside = FMath::Abs(V.Y);
			if (Beside < 60.0 && V.Z < Roof && V.X < Tail.X)
			{
				Tail = V;
			}
			if (Beside > Half + 40.0 && Beside < Half + 180.0 && V.Z < 0.5 * (Roof + Keel) && V.Z > Keel - 60.0 && V.X < 0.3 * LengthCm && V.X > Root.X)
			{
				Root = FVector(V.X, Beside, V.Z);
			}
		}
		Points.Tail = FVector(Tail.X - 5.0, 0.0, Tail.Z);
		if (Root.X > -UE_BIG_NUMBER * 0.5)
		{
			Points.WingRoot = Root + FVector(8.0, 0.0, 0.0);
		}
		return Points;
	}

	/**
	 * The loose propellers of a GA model (sockets tagged "spin", mesh <model>_<socket>, Art/GA/import_ga.py) in the model's
	 * space; empty for other models. They were part of the body before 22-12-2026: with them the fit stays the same.
	 */
	FBox SpinPartsBox(const UStaticMesh* Mesh)
	{
		FBox Box(ForceInit);
		const FString Package = Mesh->GetPackage()->GetName();
		for (const UStaticMeshSocket* Socket : Mesh->Sockets)
		{
			const FString Name = Socket ? Socket->SocketName.ToString() : FString();
			if (Socket && Socket->Tag.StartsWith(TEXT("spin ")))
			{
				if (const UStaticMesh* Part = LoadObject<UStaticMesh>(nullptr, *FString::Printf(TEXT("%s_%s.%s_%s"), *Package, *Name, *Mesh->GetName(), *Name)))
				{
					Box += Part->GetBoundingBox().ShiftBy(Socket->RelativeLocation);
				}
			}
		}
		return Box;
	}

	FBox ModelBox(const UStaticMesh* Mesh)
	{
		const FBox Parts = SpinPartsBox(Mesh);
		return Parts.IsValid ? Mesh->GetBoundingBox() + Parts : Mesh->GetBoundingBox();
	}

	/** Offset that puts a model with its nose along +X after Rotation, the main gear on the origin and the wheels on the ground. */
	bool FitModel(const UAircraftTypeData* Type, const TCHAR* MeshPath, TOptional<FRotator> InRotation, UStaticMesh*& OutMesh, FTransform& OutOffset)
	{
		UStaticMesh* Mesh = LoadObject<UStaticMesh>(nullptr, MeshPath);
		if (!Mesh)
		{
			UE_LOG(LogATC, Warning, TEXT("ATC: mesh %s not found, %s keeps its model."), MeshPath, *Type->GetName());
			return false;
		}
		const FRotator Rotation = InRotation.IsSet() ? InRotation.GetValue() : NoseForward(Mesh);
		// Scale the model to the real length and wingspan: both matter to a controller judging separation, and a model
		// with other proportions (the KLM 787 is 56.3 m wide at the right length) would be off by metres
		const FBox Raw = ModelBox(Mesh).TransformBy(FTransform(Rotation));
		const float LengthScale = Type->LengthM * ATCUnits::MetersToCm / FMath::Max(Raw.GetSize().X, 1.f);
		const float SpanScale = Type->WingspanM * ATCUnits::MetersToCm / FMath::Max(Raw.GetSize().Y, 1.f);

		// The scale works on the mesh's own axes, before the rotation: find which one becomes the span
		FVector Scale(LengthScale);
		for (int32 Axis = 0; Axis < 3; ++Axis)
		{
			FVector Local = FVector::ZeroVector;
			Local[Axis] = 1.0;
			if (FMath::Abs(Rotation.RotateVector(Local).Y) > 0.9)
			{
				Scale[Axis] = SpanScale;
			}
		}
		const FBox Box = ModelBox(Mesh).TransformBy(FTransform(Rotation, FVector::ZeroVector, Scale));
		const float NoseTip = (Type->WheelbaseM + 0.12f * Type->LengthM) * ATCUnits::MetersToCm;
		OutMesh = Mesh;
		OutOffset = FTransform(Rotation, FVector(NoseTip - Box.Max.X, -Box.GetCenter().Y, -Box.Min.Z), Scale);
		// The wheels themselves: the main gear on the origin (the aircraft turns about it) and the nose gear on the ground as
		// well (some models stand a little nose up or down)
		const FModelGear Gear = FindGear(PlacedVertices(Mesh, OutOffset));
		FString GearText = TEXT("no gear found");
		if (Gear.bFound && FMath::Abs(Gear.MainX) < 0.12f * Type->GetLengthCm())
		{
			const float Tilt = FMath::RadiansToDegrees(FMath::Atan2(Gear.NoseZ - Gear.MainZ, Gear.NoseX - Gear.MainX));
			if (FMath::Abs(Tilt) < 1.f)
			{
				OutOffset = OutOffset * FTransform(FRotator(-Tilt, 0.f, 0.f));
			}
			const FModelGear Level = FindGear(PlacedVertices(Mesh, OutOffset));
			OutOffset.AddToTranslation(FVector(Level.bFound ? -Level.MainX : -Gear.MainX, 0.0, Level.bFound ? -FMath::Min(Level.MainZ, Level.NoseZ) : 0.f));
			GearText = FString::Printf(TEXT("main gear %.2f m, wheelbase %.2f (type %.2f), tilt %.2f deg"), Gear.MainX / 100.f, (Gear.NoseX - Gear.MainX) / 100.f, Type->WheelbaseM, Tilt);
		}
		UE_LOG(LogATC, Display, TEXT("ATC: %s %s yaw %.0f, mesh %.1f x %.1f m, scaled x%.3f (length) x%.3f (span) to %.1f x %.1f m; %s"), *Type->GetName(),
			*Mesh->GetName(), Rotation.Yaw, Raw.GetSize().X / 100.f, Raw.GetSize().Y / 100.f, LengthScale, SpanScale, Box.GetSize().X / 100.f, Box.GetSize().Y / 100.f, *GearText);
		return true;
	}

	/** The type's own model. */
	void FitMesh(UAircraftTypeData* Type, const TCHAR* MeshPath, TOptional<FRotator> InRotation = {})
	{
		UStaticMesh* Mesh = nullptr;
		FTransform Offset;
		if (FitModel(Type, MeshPath, InRotation, Mesh, Offset))
		{
			Type->Mesh = Mesh;
			Type->MeshOffset = Offset;
			const TArray<FVector> Vertices = PlacedVertices(Mesh, Offset);
			Type->Lights = FindLights(PlacedSurface(Mesh, Offset), Type->GetLengthCm());
			double Nose = 0.0;
			for (const FVector& V : Vertices)
			{
				Nose = FMath::Max(Nose, V.X);
			}
			// the spinner of a loose propeller is the nose of a prop aircraft
			const FBox Parts = SpinPartsBox(Mesh);
			if (Parts.IsValid)
			{
				Nose = FMath::Max(Nose, Parts.TransformBy(Offset).Max.X);
			}
			Type->NoseOffsetM = Nose / 100.0;
		}
	}

	/** Another airline's model of the type (replaces an earlier one of that airline). OneIn > 1: only on one in that many of its flights. */
	void AddLivery(UAircraftTypeData* Type, const TCHAR* Airline, const TCHAR* MeshPath, TOptional<FRotator> InRotation = {}, UMaterialInterface* Paint = nullptr, int32 OneIn = 1)
	{
		FAircraftLivery Livery;
		UStaticMesh* Mesh = nullptr;
		if (!FitModel(Type, MeshPath, InRotation, Mesh, Livery.MeshOffset))
		{
			return;
		}
		Livery.Airline = Airline;
		Livery.Lights = FindLights(PlacedSurface(Mesh, Livery.MeshOffset), Type->GetLengthCm());
		Livery.Mesh = Mesh;
		Livery.Paint = Paint;
		Livery.OneIn = OneIn;
		Type->Liveries.RemoveAll([Airline, OneIn](const FAircraftLivery& Existing) { return Existing.Airline == Airline && Existing.OneIn == OneIn; });
		// The special ones first: FindLivery takes the first that fits
		Type->Liveries.Insert(Livery, OneIn > 1 ? 0 : Type->Liveries.Num());
	}

	/** Airlines painted on a body: /Game/Aircraft/Fleet/Bodies/<Body> with Liveries/MI_<type>_<airline> (Art/KLM_liveries/import_bodies.py). */
	void AddPaints(UAircraftTypeData* Type, const TCHAR* Body, std::initializer_list<const TCHAR*> Airlines)
	{
		const FString Mesh = FString::Printf(TEXT("/Game/Aircraft/Fleet/Bodies/%s.%s"), Body, Body);
		for (const TCHAR* Airline : Airlines)
		{
			const FString Name = FString::Printf(TEXT("MI_%s_%s"), *Type->ICAOType.ToString().ToLower(), Airline);
			const FString Path = FString::Printf(TEXT("/Game/Aircraft/Fleet/Liveries/%s"), *Name);
			UMaterialInterface* Paint = FPackageName::DoesPackageExist(Path) ? LoadObject<UMaterialInterface>(nullptr, *FString::Printf(TEXT("%s.%s"), *Path, *Name)) : nullptr;
			if (!Paint)
			{
				UE_LOG(LogATC, Warning, TEXT("ATC: livery %s not found (run Art/KLM_liveries/import_bodies.py)"), *Name);
				continue;
			}
			AddLivery(Type, Airline, *Mesh, FRotator(0.f, -90.f, 0.f), Paint);   // the bodies have their nose along +Y
		}
	}

	/**
	 * Every aircraft type with the models in the project: Content/staticmeshplane and the Datasmith aircraft. The first model
	 * of a type is its own Mesh, the others are liveries of the airline that flies them.
	 */
	void MakeFleet()
	{
		// Airport Planning values; check against the manufacturer documents
		const FString Datasmith = TEXT("/Game/Datasmith/Vliegtuigen/");
		auto Model = [&Datasmith](const TCHAR* Path) { return Datasmith + Path; };
		auto Plane = [](const TCHAR* Name) { return FString::Printf(TEXT("/Game/staticmeshplane/%s.%s"), Name, Name); };
		// A model with its own livery, or the copy repaired in Art/KLM_liveries (engines, tyres, dark windows) when that is there.
		// No airline: the type's own model
		auto Repaired = [](UAircraftTypeData* Type, const TCHAR* Airline, const TCHAR* Name, const FString& Original, TOptional<FRotator> Rotation = {})
		{
			const FString Path = FString(TEXT("/Game/Aircraft/Fleet/Bodies/")) + Name;
			const bool bRepaired = FPackageName::DoesPackageExist(Path);
			const FString Mesh = bRepaired ? Path + TEXT(".") + Name : Original;
			const TOptional<FRotator> Yaw = bRepaired ? TOptional<FRotator>(FRotator(0.f, -90.f, 0.f)) : Rotation;
			if (Airline)
			{
				AddLivery(Type, Airline, *Mesh, Yaw);
			}
			else
			{
				FitMesh(Type, *Mesh, Yaw);
			}
		};

		// Narrow-bodies (code C gates)
		UAircraftTypeData* A320 = MakeAircraftType(TEXT("A320"), TEXT("Airbus A320"), EAerodromeCode::C, EWakeCategory::Medium, 35.8f, 37.6f, 12.6f, 30.f, 3.f);
		Repaired(A320, nullptr, TEXT("SM_Fleet_A320_Iberia"), Plane(TEXT("A320IBERIA")));
		Repaired(A320, TEXT("EZY"), TEXT("SM_Fleet_A320_easyJet"), Model(TEXT("A320_Easyjet/A320_Easyjet/Geometries/Group_294.Group_294")));
		Repaired(A320, TEXT("VLG"), TEXT("SM_Fleet_A320_Vueling"), Model(TEXT("A320_Vueling/A320_Vueling/Geometries/Group_144.Group_144")));
		AddPaints(A320, TEXT("SM_Body_A320"), { TEXT("WZZ"), TEXT("DLH"), TEXT("SAS"), TEXT("FIE") });
		UAircraftTypeData* B738 = MakeAircraftType(TEXT("B738"), TEXT("Boeing 737-800"), EAerodromeCode::C, EWakeCategory::Medium, 35.8f, 39.5f, 15.6f, 30.f, 3.f);
		Repaired(B738, nullptr, TEXT("SM_Fleet_B738_Transavia"), Model(TEXT("737-8_Transavia/737-8_Transavia/Geometries/Group_219.Group_219")));
		Repaired(B738, TEXT("TFL"), TEXT("SM_Fleet_B738_TUI"), Model(TEXT("737_TUI/737_TUI/Geometries/Group_281.Group_281")));
		AddPaints(B738, TEXT("SM_Body_B738"), { TEXT("KLM"), TEXT("THY"), TEXT("PGT") });
		UAircraftTypeData* E190 = MakeAircraftType(TEXT("E190"), TEXT("Embraer 190"), EAerodromeCode::C, EWakeCategory::Medium, 28.7f, 36.2f, 14.0f, 30.f, 3.f);
		Repaired(E190, nullptr, TEXT("SM_Fleet_E190_KLM"), Model(TEXT("KLM_Cityhopper/KLM_Cityhopper/Geometries/Group_281.Group_281")));
		AddPaints(E190, TEXT("SM_Body_E190"), { TEXT("KLC"), TEXT("LOT"), TEXT("AUA"), TEXT("DLA"), TEXT("OAW") });
		// No ATR 72 (21-12-2026 the user: "just remove the atr plane i dont want it")

		// General aviation and business jets of Schiphol-Oost (user 22-12-2026, GA spec): the FlightGear models of Art/GA (GPL,
		// import_ga.py), nose along +X, origin in the middle on the ground. Not in the traffic mix: they never go to an airline gate,
		// UGeneralAviationSubsystem parks them on the K stands. Every livery has its own registration, which is its callsign
		// (FAircraftLivery::IsFor). Wake: Light up to 7 t, the three jets Medium
		struct FGAType
		{
			const TCHAR* ICAO;
			const TCHAR* Name;
			EAerodromeCode Code;
			EWakeCategory Wake;
			float Span, Length, Wheelbase, TaxiKt;
		};
		const FGAType GATypes[] = {
			{ TEXT("SR22"), TEXT("Cirrus SR22"), EAerodromeCode::A, EWakeCategory::Light, 11.58f, 7.91f, 1.9f, 15.f },
			{ TEXT("P28A"), TEXT("Piper PA-28 Cherokee"), EAerodromeCode::A, EWakeCategory::Light, 10.52f, 7.15f, 1.9f, 14.f },
			{ TEXT("DA42"), TEXT("Diamond DA42 Twin Star"), EAerodromeCode::A, EWakeCategory::Light, 13.31f, 8.55f, 1.9f, 15.f },
			{ TEXT("P06T"), TEXT("Tecnam P2006T"), EAerodromeCode::A, EWakeCategory::Light, 11.38f, 8.68f, 2.2f, 15.f },
			{ TEXT("TBM9"), TEXT("Daher TBM 930"), EAerodromeCode::A, EWakeCategory::Light, 13.32f, 10.68f, 2.9f, 18.f },
			{ TEXT("C208"), TEXT("Cessna 208B Grand Caravan"), EAerodromeCode::B, EWakeCategory::Light, 15.69f, 12.68f, 3.5f, 18.f },
			{ TEXT("PC12"), TEXT("Pilatus PC-12"), EAerodromeCode::B, EWakeCategory::Light, 16.21f, 14.39f, 5.2f, 18.f },
			{ TEXT("B350"), TEXT("Beechcraft King Air 350"), EAerodromeCode::B, EWakeCategory::Light, 18.12f, 14.14f, 4.6f, 20.f },
			{ TEXT("PC24"), TEXT("Pilatus PC-24"), EAerodromeCode::B, EWakeCategory::Medium, 16.94f, 16.8f, 6.5f, 20.f },
			{ TEXT("FA50"), TEXT("Dassault Falcon 50"), EAerodromeCode::B, EWakeCategory::Medium, 19.72f, 19.01f, 7.2f, 20.f },
			{ TEXT("C750"), TEXT("Cessna Citation X"), EAerodromeCode::B, EWakeCategory::Medium, 19.64f, 21.94f, 9.2f, 20.f } };
		// Civil liveries only (the air forces stay in the gallery): the first one is the type's own model
		const TCHAR* GALiveries[][3] = {
			{ TEXT("SR22"), TEXT("Basis"), TEXT("PHCRS") }, { TEXT("SR22"), TEXT("Rood"), TEXT("PHSRR") }, { TEXT("SR22"), TEXT("Groen"), TEXT("DESRG") }, { TEXT("SR22"), TEXT("blue"), TEXT("OOSRB") },
			{ TEXT("P28A"), TEXT("Basis"), TEXT("PHPAB") }, { TEXT("P28A"), TEXT("aeroclub"), TEXT("PHAEC") }, { TEXT("P28A"), TEXT("Highibonu"), TEXT("PHHIB") },
			{ TEXT("DA42"), TEXT("Basis"), TEXT("PHDAA") }, { TEXT("DA42"), TEXT("Groen"), TEXT("PHDAG") }, { TEXT("DA42"), TEXT("Grey"), TEXT("DGDAY") }, { TEXT("DA42"), TEXT("red"), TEXT("OODAR") },
			{ TEXT("P06T"), TEXT("Basis"), TEXT("PHTEC") }, { TEXT("P06T"), TEXT("FullWhite"), TEXT("PHTEW") }, { TEXT("P06T"), TEXT("TecnamDemo"), TEXT("ITECN") },
			{ TEXT("TBM9"), TEXT("Basis"), TEXT("PHTBM") }, { TEXT("TBM9"), TEXT("Blauw"), TEXT("FHTBB") }, { TEXT("TBM9"), TEXT("Groen"), TEXT("PHTBG") }, { TEXT("TBM9"), TEXT("FullWhite"), TEXT("DETBW") },
			{ TEXT("C208"), TEXT("Wit"), TEXT("PHCAR") }, { TEXT("C208"), TEXT("Blauw"), TEXT("PHCAB") },
			{ TEXT("PC12"), TEXT("Basis"), TEXT("HBFPA") }, { TEXT("PC12"), TEXT("civil1"), TEXT("PHPCA") }, { TEXT("PC12"), TEXT("civil2"), TEXT("DFPCB") }, { TEXT("PC12"), TEXT("civil3"), TEXT("OOPCC") },
			{ TEXT("PC12"), TEXT("civil4"), TEXT("GPCDD") }, { TEXT("PC12"), TEXT("civil5"), TEXT("PHPCE") }, { TEXT("PC12"), TEXT("civil6"), TEXT("HBFPF") }, { TEXT("PC12"), TEXT("orange"), TEXT("PHPCO") },
			{ TEXT("B350"), TEXT("Basis"), TEXT("PHKAA") }, { TEXT("B350"), TEXT("DCH"), TEXT("PHDCH") }, { TEXT("B350"), TEXT("SC"), TEXT("DCSCA") }, { TEXT("B350"), TEXT("WheelsUp"), TEXT("N350WU") },
			{ TEXT("PC24"), TEXT("Blauw"), TEXT("HBVPB") }, { TEXT("PC24"), TEXT("Wit"), TEXT("PHPCW") }, { TEXT("PC24"), TEXT("Oranje"), TEXT("PHPCX") }, { TEXT("PC24"), TEXT("Groen"), TEXT("OOPCG") },
			{ TEXT("PC24"), TEXT("Geel"), TEXT("HBVPG") },
			{ TEXT("FA50"), TEXT("Basic"), TEXT("PHFAL") }, { TEXT("FA50"), TEXT("N116GB"), TEXT("N116GB") }, { TEXT("FA50"), TEXT("MVGIN"), TEXT("MVGIN") },
			{ TEXT("C750"), TEXT("Paars"), TEXT("N750CX") }, { TEXT("C750"), TEXT("Blauw"), TEXT("PHCXB") }, { TEXT("C750"), TEXT("Groen"), TEXT("DCXGR") }, { TEXT("C750"), TEXT("Oranje"), TEXT("PHCXO") } };
		TMap<FString, UAircraftTypeData*> GA;
		for (const FGAType& Each : GATypes)
		{
			UAircraftTypeData* Type = MakeAircraftType(Each.ICAO, Each.Name, Each.Code, Each.Wake, Each.Span, Each.Length, Each.Wheelbase, Each.TaxiKt, 2.f);
			Type->Liveries.Reset();
			bool bOwn = false;
			for (const auto& Livery : GALiveries)
			{
				if (FCString::Strcmp(Livery[0], Each.ICAO) != 0)
				{
					continue;
				}
				const FString GAModel = FString::Printf(TEXT("%s_%s"), Each.ICAO, Livery[1]);
				const FString Path = FString::Printf(TEXT("/Game/Airports/GA/%s/SM_%s.SM_%s"), *GAModel, *GAModel, *GAModel);
				if (!bOwn)
				{
					FitMesh(Type, *Path, FRotator::ZeroRotator);
					bOwn = true;
				}
				AddLivery(Type, Livery[2], *Path, FRotator::ZeroRotator);
			}
			GA.Add(Each.ICAO, Type);
		}

		// Wide-bodies (code E gates) and the A380 (code F)
		UAircraftTypeData* B789 = MakeAircraftType(TEXT("B789"), TEXT("Boeing 787-9"), EAerodromeCode::E, EWakeCategory::Heavy, 60.1f, 62.8f, 25.9f, 25.f, 2.5f);
		FitMesh(B789, *Model(TEXT("787-9_KLM/787-9_KLM/Geometries/Group_2.Group_2")), FRotator(0.f, -90.f, 0.f));
		UAircraftTypeData* B78X = MakeAircraftType(TEXT("B78X"), TEXT("Boeing 787-10"), EAerodromeCode::E, EWakeCategory::Heavy, 60.1f, 68.3f, 30.0f, 25.f, 2.5f);
		FitMesh(B78X, *Model(TEXT("787-10_KLM/787-10_KLM_100_jaar/Geometries/Group_3.Group_3")));
		// The single-mesh KLM 787s above have a broken livery (loose white shapes, no windows): the HQ model merged into one
		// mesh (ATC.MergeFleetModel KLM_Boeing_787_9_Dreamliner /Game/Aircraft/Fleet/KLM_B789_HQ) replaces both
		if (FPackageName::DoesPackageExist(TEXT("/Game/Aircraft/Fleet/SM_KLM_B789_HQ")))
		{
			// 01-12-2026: with real GEnx engines (Art/KLM_liveries/engines.js) when the repaired copy is there
			Repaired(B789, nullptr, TEXT("SM_Fleet_B789_KLM"), TEXT("/Game/Aircraft/Fleet/SM_KLM_B789_HQ.SM_KLM_B789_HQ"));
			Repaired(B78X, nullptr, TEXT("SM_Fleet_B789_KLM"), TEXT("/Game/Aircraft/Fleet/SM_KLM_B789_HQ.SM_KLM_B789_HQ"));
		}
		// KLM 100 jaar (PH-BKA, user 01-12-2026: the map's own 787-10 in that livery was broken): our 787 body with the livery
		// made from photos, one in three of KLM's 787-10 flights
		if (UMaterialInterface* K100 = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/Aircraft/Fleet/Liveries/MI_b789_K100.MI_b789_K100"), nullptr, LOAD_NoWarn | LOAD_Quiet))
		{
			AddLivery(B78X, TEXT("KLM"), TEXT("/Game/Aircraft/Fleet/Bodies/SM_Body_B789.SM_Body_B789"), FRotator(0.f, -90.f, 0.f), K100, 3);
		}
		// Of the wide-bodies only the 787s leave the runway at the small ones' early exit (user 18-11-2026)
		B789->EarlyRunwayExitShare = 1.f;
		B78X->EarlyRunwayExitShare = 1.f;
		AddPaints(B789, TEXT("SM_Body_B789"), { TEXT("AAL"), TEXT("UAL"), TEXT("LOT"), TEXT("LAN") });
		UAircraftTypeData* B788 = MakeAircraftType(TEXT("B788"), TEXT("Boeing 787-8"), EAerodromeCode::E, EWakeCategory::Heavy, 60.1f, 56.7f, 22.8f, 25.f, 2.5f);
		// The 787-8 and the A380 are wider than they are long: the long-side rule would take the wings for the fuselage
		Repaired(B788, nullptr, TEXT("SM_Fleet_B788_Norwegian"), Plane(TEXT("787norwegian")), FRotator(0.f, -90.f, 0.f));
		B788->EarlyRunwayExitShare = 1.f;
		UAircraftTypeData* B77W = MakeAircraftType(TEXT("B77W"), TEXT("Boeing 777-300ER"), EAerodromeCode::E, EWakeCategory::Heavy, 64.8f, 73.9f, 31.2f, 25.f, 2.5f);
		Repaired(B77W, nullptr, TEXT("SM_Fleet_B77W_Korean"), Plane(TEXT("777koreanair")));
		AddLivery(B77W, TEXT("KLM"), *Model(TEXT("777-306_KLM_orange_pride/777-306_KLM_orange_pride/Geometries/Group_101.Group_101")));
		if (FPackageName::DoesPackageExist(TEXT("/Game/Aircraft/Fleet/SM_KLM_B77W_HQ")))
		{
			Repaired(B77W, TEXT("KLM"), TEXT("SM_Fleet_B77W_KLM"), TEXT("/Game/Aircraft/Fleet/SM_KLM_B77W_HQ.SM_KLM_B77W_HQ"));   // merged HQ model, same reason as the 787
		}
		Repaired(B77W, TEXT("ANZ"), TEXT("SM_Fleet_B77W_AirNewZealand"), Plane(TEXT("777airnewzealand")));
		Repaired(B77W, TEXT("AAL"), TEXT("SM_Fleet_B77W_American"), Plane(TEXT("777americanairline")));
		if (FPackageName::DoesPackageExist(TEXT("/Game/Aircraft/Fleet/KLM/b77w_orange/SM_KLM_B77W_OrangePride")))
		{
			// KLM has one of these (PH-BVA); a quarter of its 777 flights here
			AddLivery(B77W, TEXT("KLM"), TEXT("/Game/Aircraft/Fleet/KLM/b77w_orange/SM_KLM_B77W_OrangePride.SM_KLM_B77W_OrangePride"), FRotator(0.f, -90.f, 0.f), nullptr, 4);
		}
		AddPaints(B77W, TEXT("SM_Body_B77W"), { TEXT("UAE"), TEXT("QTR"), TEXT("BAW"), TEXT("EVA") });
		UAircraftTypeData* B77L = MakeAircraftType(TEXT("B77L"), TEXT("Boeing 777F"), EAerodromeCode::E, EWakeCategory::Heavy, 64.8f, 63.7f, 25.9f, 25.f, 2.5f);
		Repaired(B77L, nullptr, TEXT("SM_Fleet_B77L_FedEx"), Plane(TEXT("777fedex")));
		UAircraftTypeData* A359 = MakeAircraftType(TEXT("A359"), TEXT("Airbus A350-900"), EAerodromeCode::E, EWakeCategory::Heavy, 64.8f, 66.8f, 28.7f, 25.f, 2.5f);
		Repaired(A359, nullptr, TEXT("SM_Fleet_A359_Finnair"), Plane(TEXT("a350finnair")));
		A359->EarlyRunwayExitShare = 0.35f;   // user 18-11-2026: A350s sometimes take the early exit too
		Repaired(A359, TEXT("QTR"), TEXT("SM_Fleet_A359_Qatar"), Plane(TEXT("a350qatar")));
		Repaired(A359, TEXT("SIA"), TEXT("SM_Fleet_A359_Singapore"), Plane(TEXT("a350singaporeairlines")));
		AddPaints(A359, TEXT("SM_Body_A359"), { TEXT("KLM"), TEXT("CPA"), TEXT("UAE"), TEXT("THA"), TEXT("HVN"), TEXT("DLH") });
		UAircraftTypeData* A333 = MakeAircraftType(TEXT("A333"), TEXT("Airbus A330-300"), EAerodromeCode::E, EWakeCategory::Heavy, 60.3f, 63.7f, 25.6f, 25.f, 2.5f);
		Repaired(A333, nullptr, TEXT("SM_Fleet_A333_Delta"), Plane(TEXT("a330airdelta")));
		AddPaints(A333, TEXT("SM_Body_A333"), { TEXT("KLM"), TEXT("THY"), TEXT("CES"), TEXT("CAL"), TEXT("TSC") });
		UAircraftTypeData* B744 = MakeAircraftType(TEXT("B744"), TEXT("Boeing 747-400F"), EAerodromeCode::E, EWakeCategory::Heavy, 64.4f, 70.7f, 25.6f, 25.f, 2.5f);
		Repaired(B744, nullptr, TEXT("SM_Fleet_B744_ChinaAirlines"), Plane(TEXT("747chinaairlinescargo")));
		AddLivery(B744, TEXT("NCA"), *Plane(TEXT("747nca")));
		// 01-12-2026: the painted 747s are the NCA model (747-8F) with its own GEnx engines
		AddPaints(B744, TEXT("SM_Body_B748F"), { TEXT("CLX"), TEXT("GTI"), TEXT("UPS"), TEXT("CPA"), TEXT("MPH"), TEXT("AZG") });
		UAircraftTypeData* A388 = MakeAircraftType(TEXT("A388"), TEXT("Airbus A380-800"), EAerodromeCode::F, EWakeCategory::Super, 79.8f, 72.7f, 32.0f, 25.f, 2.5f);
		FitMesh(A388, *Model(TEXT("A380_Emirates/A380_Emirates/Geometries/Group_17.Group_17")), FRotator(0.f, -90.f, 0.f));
		if (FPackageName::DoesPackageExist(TEXT("/Game/Aircraft/Fleet/SM_UAE_A388_HQ")))
		{
			Repaired(A388, nullptr, TEXT("SM_Fleet_A388_Emirates"), TEXT("/Game/Aircraft/Fleet/SM_UAE_A388_HQ.SM_UAE_A388_HQ"));   // merged HQ model, as the KLM 787
		}

		// How every type flies and rolls (user 25-11-2026: the table of rotation speeds and pitch, the rest by size and weight)
		struct FHandlingRow
		{
			UAircraftTypeData* Type;
			FVector2D Vr, Pitch;
			float RotateRate;
			FVector2D Roll;
			float Climb, GroundEffect, Flare;
			FVector2D Float;
			float NoseHold, NoseDown, Steering, Jerk, RollRate, TaxiKt, Accel, Decel, Lateral;
		};
		using V2 = FVector2D;
		const FHandlingRow Rows[] = {
			//  type   Vr             pitch        deg/s  roll (m)         climb  cushion flare  float        nose  down  steer jerk  roll  taxi  acc   dec   lat
			{ E190, V2(125, 145), V2(12, 15), 3.0f, V2(950, 1250),  8.0f, 0.15f,  8.5f, V2(0, 20),   1.0f, 2.2f, 0.30f, 0.60f, 6.0f, 25.f, 0.55f, 1.00f, 0.31f },
			{ A320, V2(135, 155), V2(10, 12), 2.6f, V2(1300, 1600), 7.0f, 0.35f, 10.5f, V2(0, 40),   1.5f, 1.7f, 0.42f, 0.50f, 5.5f, 25.f, 0.50f, 0.95f, 0.29f },
			{ B738, V2(135, 155), V2(10, 12), 2.6f, V2(1350, 1700), 7.0f, 0.35f, 10.5f, V2(0, 40),   1.5f, 1.7f, 0.42f, 0.50f, 5.5f, 25.f, 0.50f, 0.95f, 0.29f },
			{ B788, V2(145, 165), V2(10, 12), 2.3f, V2(1700, 2000), 7.5f, 0.60f, 13.0f, V2(10, 70),  2.0f, 1.3f, 0.60f, 0.38f, 4.2f, 23.f, 0.42f, 0.85f, 0.26f },
			{ B789, V2(150, 170), V2(10, 12), 2.2f, V2(1800, 2150), 7.2f, 0.60f, 13.5f, V2(15, 80),  2.1f, 1.3f, 0.60f, 0.38f, 4.2f, 23.f, 0.42f, 0.85f, 0.26f },
			{ B78X, V2(155, 175), V2(10, 11), 2.0f, V2(2050, 2350), 6.5f, 0.62f, 14.0f, V2(20, 90),  2.2f, 1.2f, 0.68f, 0.35f, 4.0f, 22.f, 0.40f, 0.80f, 0.25f },
			{ A333, V2(145, 170), V2(10, 12), 2.1f, V2(1850, 2200), 6.0f, 0.62f, 13.5f, V2(20, 80),  2.2f, 1.2f, 0.65f, 0.35f, 4.0f, 22.f, 0.40f, 0.80f, 0.25f },
			{ A359, V2(150, 175), V2(10, 12), 2.1f, V2(2000, 2350), 6.8f, 0.65f, 14.5f, V2(20, 90),  2.4f, 1.2f, 0.65f, 0.35f, 4.2f, 22.f, 0.40f, 0.80f, 0.25f },
			{ B77W, V2(155, 180), V2(8, 10),  1.8f, V2(2050, 2400), 6.2f, 0.65f, 14.5f, V2(20, 90),  2.2f, 1.2f, 0.75f, 0.30f, 3.6f, 21.f, 0.36f, 0.75f, 0.24f },
			{ B77L, V2(155, 180), V2(8, 10),  1.8f, V2(2100, 2450), 6.0f, 0.65f, 13.5f, V2(10, 60),  1.8f, 1.2f, 0.75f, 0.30f, 3.6f, 21.f, 0.36f, 0.75f, 0.24f },
			{ B744, V2(160, 185), V2(8, 10),  1.6f, V2(2200, 2500), 5.2f, 0.90f, 14.0f, V2(15, 80),  2.0f, 1.1f, 0.90f, 0.27f, 3.2f, 20.f, 0.32f, 0.70f, 0.22f },
			{ A388, V2(160, 185), V2(8, 10),  1.5f, V2(2250, 2550), 5.0f, 1.00f, 17.0f, V2(40, 130), 2.4f, 1.05f, 1.10f, 0.24f, 2.8f, 18.f, 0.28f, 0.65f, 0.20f },
			// General aviation (22-12-2026, GA spec: every type its own takeoff and landing): short rolls, quick rotation, light steering
			{ GA[TEXT("SR22")], V2(65, 72),   V2(8, 10),  4.0f, V2(260, 330),   7.0f, 0.05f,  3.0f, V2(20, 80),  1.5f, 2.5f, 0.15f, 0.90f, 8.0f, 15.f, 1.60f, 1.30f, 0.45f },
			{ GA[TEXT("P28A")], V2(55, 62),   V2(7, 9),   3.8f, V2(270, 340),   5.5f, 0.05f,  2.5f, V2(20, 80),  1.5f, 2.5f, 0.15f, 0.90f, 8.0f, 14.f, 1.20f, 1.30f, 0.45f },
			{ GA[TEXT("DA42")], V2(70, 75),   V2(8, 10),  3.8f, V2(350, 420),   6.5f, 0.05f,  3.0f, V2(20, 70),  1.5f, 2.4f, 0.15f, 0.90f, 8.0f, 15.f, 1.40f, 1.30f, 0.45f },
			{ GA[TEXT("P06T")], V2(60, 66),   V2(7, 9),   3.8f, V2(260, 330),   5.5f, 0.05f,  2.8f, V2(20, 70),  1.5f, 2.4f, 0.15f, 0.90f, 8.0f, 15.f, 1.30f, 1.30f, 0.45f },
			{ GA[TEXT("TBM9")], V2(80, 88),   V2(8, 10),  3.6f, V2(500, 700),   8.0f, 0.06f,  3.5f, V2(15, 60),  1.3f, 2.3f, 0.18f, 0.80f, 7.5f, 18.f, 1.50f, 1.20f, 0.42f },
			{ GA[TEXT("C208")], V2(65, 72),   V2(7, 9),   3.5f, V2(450, 650),   5.5f, 0.06f,  3.5f, V2(15, 60),  1.3f, 2.2f, 0.20f, 0.80f, 7.0f, 18.f, 1.20f, 1.20f, 0.40f },
			{ GA[TEXT("PC12")], V2(80, 88),   V2(8, 10),  3.5f, V2(550, 750),   7.0f, 0.08f,  4.0f, V2(15, 60),  1.3f, 2.2f, 0.20f, 0.80f, 7.0f, 18.f, 1.40f, 1.20f, 0.40f },
			{ GA[TEXT("B350")], V2(95, 102),  V2(8, 10),  3.3f, V2(650, 900),   7.5f, 0.08f,  4.5f, V2(15, 60),  1.3f, 2.2f, 0.22f, 0.80f, 7.0f, 20.f, 1.30f, 1.10f, 0.38f },
			{ GA[TEXT("PC24")], V2(100, 110), V2(10, 12), 3.2f, V2(800, 950),   9.0f, 0.10f,  5.0f, V2(10, 50),  1.2f, 2.2f, 0.25f, 0.70f, 6.5f, 20.f, 1.20f, 1.10f, 0.35f },
			{ GA[TEXT("FA50")], V2(110, 120), V2(10, 12), 3.0f, V2(900, 1200),  8.0f, 0.12f,  6.0f, V2(10, 50),  1.3f, 2.0f, 0.28f, 0.65f, 6.0f, 20.f, 1.00f, 1.00f, 0.33f },
			{ GA[TEXT("C750")], V2(120, 130), V2(10, 12), 3.0f, V2(1000, 1300), 9.0f, 0.12f,  6.5f, V2(10, 50),  1.3f, 2.0f, 0.30f, 0.65f, 6.0f, 20.f, 1.00f, 1.00f, 0.33f } };
		for (const FHandlingRow& Row : Rows)
		{
			FAircraftHandling& Handling = Row.Type->Handling;
			Handling.RotateSpeedKt = Row.Vr;
			Handling.RotatePitchDeg = Row.Pitch;
			Handling.RotateRateDeg = Row.RotateRate;
			Handling.TakeoffRollM = Row.Roll;
			Handling.ClimbDeg = Row.Climb;
			Handling.GroundEffect = Row.GroundEffect;
			Handling.FlareHeightM = Row.Flare;
			Handling.FloatM = Row.Float;
			Handling.NoseHoldSeconds = Row.NoseHold;
			Handling.NoseDownRate = Row.NoseDown;
			Handling.SteeringSeconds = Row.Steering;
			Handling.JerkMs3 = Row.Jerk;
			Handling.RollRateDeg = Row.RollRate;
			Row.Type->MaxTaxiSpeedKt = Row.TaxiKt;
			Row.Type->AccelerationMs2 = Row.Accel;
			Row.Type->DecelerationMs2 = Row.Decel;
			Row.Type->MaxLateralAccelMs2 = Row.Lateral;
		}

		// Final approach speeds, about Vref + 5 kt at a typical landing weight (user 18-11-2026: different speeds like real life)
		const TPair<UAircraftTypeData*, float> Speeds[] = { { E190, 125.f }, { A320, 135.f }, { B738, 145.f }, { B788, 140.f }, { B789, 145.f }, { B78X, 150.f },
			{ A333, 140.f }, { A359, 140.f }, { B77W, 150.f }, { B77L, 150.f }, { B744, 155.f }, { A388, 140.f },
			{ GA[TEXT("SR22")], 80.f }, { GA[TEXT("P28A")], 70.f }, { GA[TEXT("DA42")], 85.f }, { GA[TEXT("P06T")], 75.f }, { GA[TEXT("TBM9")], 90.f }, { GA[TEXT("C208")], 85.f },
			{ GA[TEXT("PC12")], 95.f }, { GA[TEXT("B350")], 105.f }, { GA[TEXT("PC24")], 115.f }, { GA[TEXT("FA50")], 120.f }, { GA[TEXT("C750")], 130.f } };
		for (const TPair<UAircraftTypeData*, float>& Speed : Speeds)
		{
			Speed.Key->ApproachSpeedKt = Speed.Value;
		}
	}

	void FillEHAMTrafficMix(UTrafficMixData* Mix)
	{
		auto Entry = [](const TCHAR* ICAO, const TCHAR* Airline, float Weight)
		{
			FTrafficMixEntry MixEntry;
			MixEntry.Type = TSoftObjectPtr<UAircraftTypeData>(FSoftObjectPath(FString::Printf(TEXT("/Game/Aircraft/%s/DA_AircraftType_%s.DA_AircraftType_%s"), ICAO, ICAO, ICAO)));
			MixEntry.Airlines = { Airline };
			MixEntry.Weight = Weight;
			return MixEntry;
		};
		// Roughly a Schiphol day: KLM and its Cityhopper, Transavia and easyJet on the narrow gates; intercontinental
		// KLM with a few foreign long-haul and cargo carriers on the wide gates
		Mix->Entries = {
			Entry(TEXT("E190"), TEXT("KLC"), 4.f), Entry(TEXT("E190"), TEXT("AUA"), 0.5f), Entry(TEXT("E190"), TEXT("LOT"), 0.4f),
			Entry(TEXT("E190"), TEXT("DLA"), 0.4f), Entry(TEXT("E190"), TEXT("OAW"), 0.5f),
			Entry(TEXT("B738"), TEXT("KLM"), 3.f), Entry(TEXT("B738"), TEXT("TRA"), 2.5f), Entry(TEXT("B738"), TEXT("TFL"), 1.f),
			Entry(TEXT("B738"), TEXT("THY"), 0.5f), Entry(TEXT("B738"), TEXT("PGT"), 0.5f),
			Entry(TEXT("A320"), TEXT("EZY"), 2.5f), Entry(TEXT("A320"), TEXT("VLG"), 1.f), Entry(TEXT("A320"), TEXT("IBS"), 0.4f),
			Entry(TEXT("A320"), TEXT("DLH"), 0.8f), Entry(TEXT("A320"), TEXT("SAS"), 0.7f), Entry(TEXT("A320"), TEXT("WZZ"), 0.6f), Entry(TEXT("A320"), TEXT("FIE"), 0.2f),
			Entry(TEXT("B789"), TEXT("KLM"), 1.8f), Entry(TEXT("B78X"), TEXT("KLM"), 1.3f), Entry(TEXT("B77W"), TEXT("KLM"), 1.8f),
			Entry(TEXT("A333"), TEXT("KLM"), 1.2f), Entry(TEXT("A359"), TEXT("KLM"), 0.4f),
			Entry(TEXT("B77W"), TEXT("KAL"), 0.3f), Entry(TEXT("B77W"), TEXT("ANZ"), 0.2f), Entry(TEXT("B77W"), TEXT("AAL"), 0.3f),
			Entry(TEXT("B77W"), TEXT("UAE"), 0.4f), Entry(TEXT("B77W"), TEXT("QTR"), 0.3f), Entry(TEXT("B77W"), TEXT("BAW"), 0.3f), Entry(TEXT("B77W"), TEXT("EVA"), 0.3f),
			Entry(TEXT("B789"), TEXT("UAL"), 0.5f), Entry(TEXT("B789"), TEXT("AAL"), 0.4f),
			Entry(TEXT("B789"), TEXT("LOT"), 0.2f), Entry(TEXT("B789"), TEXT("LAN"), 0.3f), Entry(TEXT("B788"), TEXT("NAX"), 0.2f),
			Entry(TEXT("A333"), TEXT("DAL"), 0.8f), Entry(TEXT("A333"), TEXT("THY"), 0.4f), Entry(TEXT("A333"), TEXT("CES"), 0.3f),
			Entry(TEXT("A333"), TEXT("CAL"), 0.3f), Entry(TEXT("A333"), TEXT("TSC"), 0.3f),
			Entry(TEXT("A359"), TEXT("QTR"), 0.4f), Entry(TEXT("A359"), TEXT("SIA"), 0.4f), Entry(TEXT("A359"), TEXT("CPA"), 0.4f), Entry(TEXT("A359"), TEXT("FIN"), 0.3f),
			Entry(TEXT("A359"), TEXT("UAE"), 0.3f), Entry(TEXT("A359"), TEXT("THA"), 0.3f), Entry(TEXT("A359"), TEXT("HVN"), 0.3f), Entry(TEXT("A359"), TEXT("DLH"), 0.2f),
			Entry(TEXT("A388"), TEXT("UAE"), 0.5f),
			// Cargo stands only
			Entry(TEXT("B744"), TEXT("CLX"), 0.6f), Entry(TEXT("B744"), TEXT("GTI"), 0.4f), Entry(TEXT("B744"), TEXT("MPH"), 0.5f), Entry(TEXT("B744"), TEXT("AZG"), 0.4f),
			Entry(TEXT("B744"), TEXT("UPS"), 0.3f), Entry(TEXT("B744"), TEXT("CPA"), 0.4f), Entry(TEXT("B744"), TEXT("CAL"), 0.4f), Entry(TEXT("B744"), TEXT("NCA"), 0.3f),
			Entry(TEXT("B77L"), TEXT("FDX"), 0.4f) };
		Mix->Modify();
		Mix->MarkPackageDirty();
	}

	/** ATC.SetupFleet: all aircraft types and liveries, and the Schiphol traffic mix that uses them. */
	void SetupFleet(const TArray<FString>& Args)
	{
		Dirty.Reset();
		MakeFleet();
		if (UTrafficMixData* Mix = LoadObject<UTrafficMixData>(nullptr, TEXT("/Game/Airports/EHAM/Data/DA_TrafficMix_EHAM.DA_TrafficMix_EHAM")))
		{
			FillEHAMTrafficMix(Mix);
			Dirty.AddUnique(Mix->GetPackage());
		}
		UEditorLoadingAndSavingUtils::SavePackages(Dirty, false);
		UE_LOG(LogATC, Display, TEXT("ATC.SetupFleet: %d assets saved"), Dirty.Num());
	}

	FAutoConsoleCommand SetupFleetCommand(TEXT("ATC.SetupFleet"),
		TEXT("Make every aircraft type with the models and liveries in the project, and the Schiphol traffic mix"),
		FConsoleCommandWithArgsDelegate::CreateStatic(&SetupFleet));

	/**
	 * ATC.MergeFleetModel <mesh path part> <asset base> [n]: merges the parts of the n-th aircraft in the open map whose
	 * meshes have that path part (Datasmith "HQ" models: one actor per part) into one static mesh, in the model's own axes.
	 * Traffic needs one mesh per livery, and the HQ models only exist as parts. The asset is <folder>/SM_<name>.
	 * 17-11-2026: the single-mesh KLM 787s had a broken livery (loose white shapes, no windows), the HQ one is fine.
	 */
	void MergeFleetModel(const TArray<FString>& Args)
	{
		UWorld* World = GEditor ? GEditor->GetEditorWorldContext().World() : nullptr;
		if (!World || Args.Num() < 2)
		{
			UE_LOG(LogATC, Warning, TEXT("ATC.MergeFleetModel <mesh path part> </Game/.../Name> [n]"));
			return;
		}
		const int32 Wanted = Args.Num() > 2 ? FCString::Atoi(*Args[2]) : 0;

		// The parts, per aircraft: the same top parent actor and within 40 m of each other (two copies can stand on one spot)
		struct FGroup { FBox Box; const AActor* Top = nullptr; TArray<UPrimitiveComponent*> Parts; };
		TArray<FGroup> Groups;
		for (TObjectIterator<UStaticMeshComponent> It; It; ++It)
		{
			if (It->IsTemplate() || It->GetWorld() != World || !It->GetOwner() || !It->GetStaticMesh() || !It->GetStaticMesh()->GetPathName().Contains(Args[0]))
			{
				continue;
			}
			const AActor* Top = It->GetOwner();
			while (Top->GetAttachParentActor())
			{
				Top = Top->GetAttachParentActor();
			}
			const FBox Box = It->Bounds.GetBox();
			FGroup* Group = Groups.FindByPredicate([&Box, Top](const FGroup& Other) { return Other.Top == Top && FVector::Dist2D(Other.Box.GetCenter(), Box.GetCenter()) < 4000.0; });
			if (!Group)
			{
				Group = &Groups.AddDefaulted_GetRef();
				Group->Box = Box;
				Group->Top = Top;
			}
			else
			{
				Group->Box += Box;
			}
			Group->Parts.Add(*It);
		}
		for (const FGroup& Each : Groups)
		{
			UE_LOG(LogATC, Display, TEXT("ATC.MergeFleetModel: aircraft %d: %d parts under %s at %s, %.0f m"), int32(&Each - Groups.GetData()), Each.Parts.Num(),
				*Each.Top->GetActorNameOrLabel(), *Each.Box.GetCenter().ToString(), Each.Box.GetSize().Size2D() / 100.0);
		}
		if (!Groups.IsValidIndex(Wanted))
		{
			UE_LOG(LogATC, Warning, TEXT("ATC.MergeFleetModel: %d aircraft with %s in the map, no number %d"), Groups.Num(), *Args[0], Wanted);
			return;
		}
		const FGroup& Group = Groups[Wanted];

		// The actor all parts hang under: put it at the origin without rotation, so the mesh comes out in the model's axes
		auto Ancestors = [](AActor* Actor)
		{
			TArray<AActor*> Chain;
			for (; Actor; Actor = Actor->GetAttachParentActor())
			{
				Chain.Add(Actor);
			}
			return Chain;
		};
		TArray<AActor*> Common = Ancestors(Group.Parts[0]->GetOwner());
		for (const UPrimitiveComponent* Part : Group.Parts)
		{
			const TArray<AActor*> Chain = Ancestors(Part->GetOwner());
			Common.RemoveAll([&Chain](const AActor* Actor) { return !Chain.Contains(Actor); });
		}
		AActor* Root = Common.Num() > 0 ? Common[0] : nullptr;
		if (!Root)
		{
			UE_LOG(LogATC, Warning, TEXT("ATC.MergeFleetModel: the %d parts have no common parent actor"), Group.Parts.Num());
			return;
		}
		const FTransform Placed = Root->GetActorTransform();
		Root->SetActorTransform(FTransform(FQuat::Identity, FVector::ZeroVector, Placed.GetScale3D()));
		UE_LOG(LogATC, Display, TEXT("ATC.MergeFleetModel: %d parts under %s (placed at %s, yaw %.1f), %d aircraft found"),
			Group.Parts.Num(), *Root->GetActorNameOrLabel(), *Placed.GetLocation().ToString(), Placed.Rotator().Yaw, Groups.Num());

		// All parts in one mesh description, one polygon group per material the part really shows (overrides included).
		// The engine's MergeComponentsToStaticMesh lost every material here (1 empty slot, grey aircraft).
		FMeshDescription Merged;
		FStaticMeshAttributes(Merged).Register();
		TArray<UMaterialInterface*> Materials;   // index = polygon group = material slot
		TArray<FName> SlotNames;
		for (UPrimitiveComponent* Primitive : Group.Parts)
		{
			UStaticMeshComponent* Part = Cast<UStaticMeshComponent>(Primitive);
			UStaticMesh* Source = Part->GetStaticMesh();
			const FMeshDescription* Description = Source->GetMeshDescription(0);
			if (!Description)
			{
				continue;
			}
			FStaticMeshOperations::FAppendSettings Append;
			Append.MeshTransform = Part->GetComponentTransform();
			Append.PolygonGroupsDelegate = FAppendPolygonGroupsDelegate::CreateLambda(
				[&Materials, &SlotNames, Part, Source](const FMeshDescription& From, FMeshDescription& To, PolygonGroupMap& Remap)
			{
				const TPolygonGroupAttributesConstRef<FName> FromNames = FStaticMeshConstAttributes(From).GetPolygonGroupMaterialSlotNames();
				TPolygonGroupAttributesRef<FName> ToNames = FStaticMeshAttributes(To).GetPolygonGroupMaterialSlotNames();
				for (const FPolygonGroupID FromGroup : From.PolygonGroups().GetElementIDs())
				{
					int32 Slot = Source->GetStaticMaterials().IndexOfByPredicate([&FromNames, FromGroup](const FStaticMaterial& Material)
						{ return Material.ImportedMaterialSlotName == FromNames[FromGroup]; });
					Slot = Slot == INDEX_NONE ? FromGroup.GetValue() : Slot;
					UMaterialInterface* Material = Part->GetMaterial(Slot);
					int32 Index = Materials.Find(Material);
					if (Index == INDEX_NONE)
					{
						Index = Materials.Add(Material);
						SlotNames.Add(FName(*FString::Printf(TEXT("Slot%d_%s"), Index, Material ? *Material->GetName() : TEXT("None"))));
						const FPolygonGroupID ToGroup = To.CreatePolygonGroup();
						ToNames[ToGroup] = SlotNames[Index];
						check(ToGroup.GetValue() == Index);
					}
					Remap.Add(FromGroup, FPolygonGroupID(Index));
				}
			});
			FStaticMeshOperations::AppendMeshDescription(*Description, Merged, Append);
		}
		Root->SetActorTransform(Placed);

		const FString Folder = FPackageName::GetLongPackagePath(Args[1]);
		const FString Name = TEXT("SM_") + FPackageName::GetShortName(Args[1]);
		UStaticMesh* Mesh = FPackageName::DoesPackageExist(Folder / Name) ? LoadObject<UStaticMesh>(nullptr, *(Folder / Name + TEXT(".") + Name)) : nullptr;
		if (!Mesh)
		{
			Mesh = NewObject<UStaticMesh>(CreatePackage(*(Folder / Name)), *Name, RF_Public | RF_Standalone);
			FAssetRegistryModule::AssetCreated(Mesh);
		}
		Mesh->Modify();
		TArray<FStaticMaterial> Slots;
		for (int32 Index = 0; Index < Materials.Num(); ++Index)
		{
			Slots.Add(FStaticMaterial(Materials[Index], SlotNames[Index], SlotNames[Index]));
		}
		Mesh->SetStaticMaterials(Slots);
		Mesh->GetSectionInfoMap().Clear();
		Mesh->SetNumSourceModels(1);
		// The parts' own build settings (Datasmith lets the build recompute their normals: with the stored ones a mirrored
		// wing came out dark)
		FMeshBuildSettings& Build = Mesh->GetSourceModel(0).BuildSettings;
		Build = CastChecked<UStaticMeshComponent>(Group.Parts[0])->GetStaticMesh()->GetSourceModel(0).BuildSettings;
		Build.bGenerateLightmapUVs = false;
		UE_LOG(LogATC, Display, TEXT("ATC.MergeFleetModel: build settings of the parts: recompute normals %d, tangents %d, mikkt %d"),
			Build.bRecomputeNormals ? 1 : 0, Build.bRecomputeTangents ? 1 : 0, Build.bUseMikkTSpace ? 1 : 0);
		Mesh->CreateMeshDescription(0, MoveTemp(Merged));
		Mesh->CommitMeshDescription(0);
		Mesh->NaniteSettings = CastChecked<UStaticMeshComponent>(Group.Parts[0])->GetStaticMesh()->NaniteSettings;
		Mesh->NaniteSettings.FallbackTarget = ENaniteFallbackTarget::PercentTriangles;
		Mesh->NaniteSettings.FallbackPercentTriangles = 1.f;   // translucent windows draw the fallback mesh: keep it whole
		Mesh->Build(false);
		Mesh->PostEditChange();
		Mesh->MarkPackageDirty();
		UE_LOG(LogATC, Display, TEXT("ATC.MergeFleetModel: %s, %d materials, %d sections, %d triangles, %.1f x %.1f x %.1f m, nanite %d"), *Mesh->GetPathName(),
			Materials.Num(), Mesh->GetNumSections(0), Mesh->GetNumTriangles(0), Mesh->GetBoundingBox().GetSize().X / 100.f, Mesh->GetBoundingBox().GetSize().Y / 100.f,
			Mesh->GetBoundingBox().GetSize().Z / 100.f, Mesh->IsNaniteEnabled() ? 1 : 0);
		UEditorLoadingAndSavingUtils::SavePackages({ Mesh->GetPackage() }, false);
	}

	/** ATC.MeshInfo <static mesh path>: material slots and the sections of LOD 0 with their slot. */
	void MeshInfo(const TArray<FString>& Args)
	{
		const UStaticMesh* Mesh = Args.Num() > 0 ? LoadObject<UStaticMesh>(nullptr, *Args[0]) : nullptr;
		if (!Mesh)
		{
			UE_LOG(LogATC, Warning, TEXT("ATC.MeshInfo: no mesh %s"), Args.Num() > 0 ? *Args[0] : TEXT(""));
			return;
		}
		for (int32 Slot = 0; Slot < Mesh->GetStaticMaterials().Num(); ++Slot)
		{
			const FStaticMaterial& Material = Mesh->GetStaticMaterials()[Slot];
			UE_LOG(LogATC, Display, TEXT("ATC.MeshInfo: slot %d %s = %s"), Slot, *Material.MaterialSlotName.ToString(),
				Material.MaterialInterface ? *Material.MaterialInterface->GetPathName() : TEXT("none"));
		}
		for (int32 Section = 0; Section < Mesh->GetNumSections(0); ++Section)
		{
			const FMeshSectionInfo Info = Mesh->GetSectionInfoMap().Get(0, Section);
			UE_LOG(LogATC, Display, TEXT("ATC.MeshInfo: section %d -> slot %d"), Section, Info.MaterialIndex);
		}
		UE_LOG(LogATC, Display, TEXT("ATC.MeshInfo: %s, %d slots, %d sections, nanite %d"), *Mesh->GetName(), Mesh->GetStaticMaterials().Num(), Mesh->GetNumSections(0),
			Mesh->IsNaniteEnabled() ? 1 : 0);
	}

	FAutoConsoleCommand MeshInfoCommand(TEXT("ATC.MeshInfo"), TEXT("ATC.MeshInfo <static mesh path>: material slots and sections"),
		FConsoleCommandWithArgsDelegate::CreateStatic(&MeshInfo));

	FAutoConsoleCommand MergeFleetModelCommand(TEXT("ATC.MergeFleetModel"),
		TEXT("ATC.MergeFleetModel <mesh path part> </Game/.../Name> [n]: one static mesh from a multi-part aircraft in the open map"),
		FConsoleCommandWithArgsDelegate::CreateStatic(&MergeFleetModel));

	UWeatherPresetData* MakeWeather(const TCHAR* Name, const TCHAR* Display, const TCHAR* Metar, float Coverage, float BaseFt, float VisibilityM,
		EPrecipitationType Precipitation, float Rate, float Wetness, float Snow, float Sun, float SourceAngle, float WindDir, float WindKt)
	{
		UWeatherPresetData* Preset = GetOrCreate<UWeatherPresetData>(TEXT("/Game/Environment/Weather"), FString(TEXT("DA_Weather_")) + Name);
		Preset->DisplayName = FText::FromString(Display);
		Preset->MetarExample = Metar;
		FWeatherState& State = Preset->State;
		State.CloudCoverage = Coverage;
		State.CloudBaseFt = BaseFt;
		State.VisibilityM = VisibilityM;
		State.Precipitation = Precipitation;
		State.PrecipitationRate = Rate;
		State.Wetness = Wetness;
		State.SnowCover = Snow;
		State.SunIntensityScale = Sun;
		State.SunSourceAngle = SourceAngle;
		State.WindDirectionDeg = WindDir;
		State.WindSpeedKt = WindKt;
		return Preset;
	}

	FRunwayInfo Runway(const TCHAR* Designator, const TCHAR* Name, float LengthM)
	{
		FRunwayInfo Info;
		Info.Designator = Designator;
		Info.Name = FText::FromString(Name);
		Info.LengthM = LengthM;
		return Info;
	}

	FTowerPosition TowerAt(const TCHAR* TagName, const TCHAR* Name, const FTransform& Transform = FTransform::Identity)
	{
		FTowerPosition Tower;
		Tower.Tag = Tag(TagName);
		Tower.Name = FText::FromString(Name);
		Tower.Transform = Transform;
		return Tower;
	}

	/** View from a tower cab: a little in front of the middle (where the consoles are), looking at Yaw/Pitch. */
	FTransform CabView(const FVector& CabCenter, float FloorZ, float Yaw, float Pitch, float ForwardCm)
	{
		const FRotator Flat(0.f, Yaw, 0.f);
		return FTransform(FRotator(Pitch, Yaw, 0.f), FVector(CabCenter.X, CabCenter.Y, FloorZ) + Flat.Vector() * ForwardCm);
	}

	UAirportData* MakeAirport(const TCHAR* ICAO, const TCHAR* Name, double Latitude, double Longitude, float ElevationFt, const TCHAR* MapPath,
		const TArray<FRunwayInfo>& Runways, const TArray<FTowerPosition>& Towers, UWeatherPresetData* Weather)
	{
		UAirportData* Airport = GetOrCreate<UAirportData>(FString::Printf(TEXT("/Game/Airports/%s/Data"), ICAO), FString(TEXT("DA_Airport_")) + ICAO);
		Airport->ICAO = ICAO;
		Airport->DisplayName = FText::FromString(Name);
		Airport->Latitude = Latitude;
		Airport->Longitude = Longitude;
		Airport->ElevationFt = ElevationFt;
		Airport->Map = MapPath ? TSoftObjectPtr<UWorld>(FSoftObjectPath(MapPath)) : TSoftObjectPtr<UWorld>();
		Airport->Runways = Runways;
		Airport->TowerPositions = Towers;
		Airport->DefaultWeather = Weather;
		return Airport;
	}

	// ---------------------------------------------------------------- Showcase map

	const FVector TowerFloor(-20000.f, 25000.f, 3800.f);
	const FRotator TowerView(-8.f, -29.5f, 0.f);

	AStaticMeshActor* Block(UWorld* World, const TCHAR* MeshPath, const FVector& Location, const FVector& Scale, UMaterialInterface* Material, const TCHAR* Label)
	{
		AStaticMeshActor* Actor = World->SpawnActor<AStaticMeshActor>(Location, FRotator::ZeroRotator);
		Actor->GetStaticMeshComponent()->SetStaticMesh(LoadObject<UStaticMesh>(nullptr, MeshPath));
		if (Material)
		{
			Actor->GetStaticMeshComponent()->SetMaterial(0, Material);
		}
		Actor->SetActorScale3D(Scale);
		Actor->SetActorLabel(Label);
		return Actor;
	}

	ATaxiRoute* MakeRoute(UWorld* World, const TCHAR* TagName, const TArray<FVector>& Points, UMaterialInterface* LineMaterial, bool bCenterline)
	{
		ATaxiRoute* Route = World->SpawnActor<ATaxiRoute>(Points[0], FRotator::ZeroRotator);
		Route->RouteTag = Tag(TagName);
		Route->CenterlineMaterial = LineMaterial;
		Route->bShowCenterline = bCenterline;
		Route->bShowLights = bCenterline;   // the pushback route has no centerline and no lights
		Route->Spline->ClearSplinePoints(false);
		for (const FVector& Point : Points)
		{
			Route->Spline->AddSplinePoint(Point, ESplineCoordinateSpace::World, false);
		}
		Route->Spline->UpdateSpline();
		Route->SetActorLabel(FString(TagName).Replace(TEXT("."), TEXT("_")));
		return Route;
	}

	float DistanceAt(const ATaxiRoute* Route, const FVector& Point)
	{
		return UAircraftMovementComponent::GetDistanceClosestTo(Route->Spline, Point);
	}

	FCameraPreset Aim(const FVector& From, const FVector& Target, const TCHAR* TagName, float FocalMm)
	{
		const FVector Delta = Target - From;
		FCameraPreset Preset;
		Preset.Tag = Tag(TagName);
		Preset.PanDeg = FMath::RadiansToDegrees(FMath::Atan2(Delta.Y, Delta.X));
		Preset.TiltDeg = FMath::RadiansToDegrees(FMath::Atan2(Delta.Z, FVector2D(Delta.X, Delta.Y).Size()));
		Preset.FocalLengthMm = FocalMm;
		return Preset;
	}

	AEnvironmentRig* SpawnEnvironment(UWorld* World)
	{
		// Sky, sun and fog: the lighting rig drives these
		ADirectionalLight* SunActor = World->SpawnActor<ADirectionalLight>(FVector(0.f, 0.f, 2000.f), FRotator(-40.f, 160.f, 0.f));
		UDirectionalLightComponent* Sun = Cast<UDirectionalLightComponent>(SunActor->GetLightComponent());
		Sun->SetMobility(EComponentMobility::Movable);
		Sun->bAtmosphereSunLight = true;
		Sun->bCastCloudShadows = true;
		SunActor->SetActorLabel(TEXT("Sun"));

		ADirectionalLight* MoonActor = World->SpawnActor<ADirectionalLight>(FVector(0.f, 0.f, 2200.f), FRotator(-35.f, 0.f, 0.f));
		UDirectionalLightComponent* Moon = Cast<UDirectionalLightComponent>(MoonActor->GetLightComponent());
		Moon->SetMobility(EComponentMobility::Movable);
		Moon->bAtmosphereSunLight = false;
		Moon->SetIntensity(0.f);
		Moon->SetLightColor(FLinearColor(0.65f, 0.75f, 1.f));
		Moon->SetCastShadows(false);
		MoonActor->SetActorLabel(TEXT("Moon"));

		ASkyLight* Sky = World->SpawnActor<ASkyLight>(FVector(0.f, 0.f, 2000.f), FRotator::ZeroRotator);
		Sky->GetLightComponent()->SetMobility(EComponentMobility::Movable);
		Sky->GetLightComponent()->bRealTimeCapture = true;

		ASkyAtmosphere* Atmosphere = World->SpawnActor<ASkyAtmosphere>(FVector::ZeroVector, FRotator::ZeroRotator);
		AVolumetricCloud* Clouds = World->SpawnActor<AVolumetricCloud>(FVector::ZeroVector, FRotator::ZeroRotator);
		if (UVolumetricCloudComponent* CloudComponent = Clouds->FindComponentByClass<UVolumetricCloudComponent>(); CloudComponent && !CloudComponent->GetMaterial())
		{
			CloudComponent->SetMaterial(LoadObject<UMaterialInterface>(nullptr, TEXT("/Engine/EngineSky/VolumetricClouds/m_SimpleVolumetricCloud_Inst.m_SimpleVolumetricCloud_Inst")));
		}
		AExponentialHeightFog* Fog = World->SpawnActor<AExponentialHeightFog>(FVector::ZeroVector, FRotator::ZeroRotator);

		AEnvironmentRig* Rig = World->SpawnActor<AEnvironmentRig>(MakeBlueprint(AEnvironmentRig::StaticClass(), TEXT("/ATCSim/Blueprints"), TEXT("BP_EnvironmentRig")),
			FVector(0.f, 0.f, 500.f), FRotator::ZeroRotator);
		Rig->LightingRig->Sun = SunActor;
		Rig->LightingRig->Moon = MoonActor;
		Rig->LightingRig->SkyLight = Sky;
		Rig->LightingRig->Fog = Fog;
		Rig->LightingRig->Clouds = Clouds;
		Rig->LightingRig->Atmosphere = Atmosphere;
		APostProcessVolume* PostProcess = World->SpawnActor<APostProcessVolume>(FVector::ZeroVector, FRotator::ZeroRotator);
		PostProcess->bUnbound = true;
		PostProcess->SetActorLabel(TEXT("PostProcess_Global"));
		Rig->LightingRig->PostProcess = PostProcess;
		Rig->SetActorLabel(TEXT("EnvironmentRig"));
		return Rig;
	}

	void BuildShowcaseMap(UScenarioData* Scenario, ULensSetData* Lenses, UTextureRenderTarget2D* RenderTarget, UMaterialInterface* Ground,
		UMaterialInterface* Apron, UMaterialInterface* RunwayMaterial, UMaterialInterface* TaxiLine)
	{
		UWorld* World = UEditorLoadingAndSavingUtils::NewBlankMap(false);
		if (!World)
		{
			UE_LOG(LogATC, Error, TEXT("ATC.CreateExampleContent: could not create a map."));
			return;
		}
		SpawnEnvironment(World);

		// Ground: grass-free airport, apron near the stands, runway along X (north = +X)
		const TCHAR* Plane = TEXT("/Engine/BasicShapes/Plane.Plane");
		const TCHAR* Cube = TEXT("/Engine/BasicShapes/Cube.Cube");
		Block(World, Plane, FVector(30000.f, 20000.f, 0.f), FVector(1200.f, 800.f, 1.f), Ground, TEXT("Ground"));
		Block(World, Plane, FVector(-3000.f, 5000.f, 1.f), FVector(110.f, 260.f, 1.f), Apron, TEXT("Apron"));
		Block(World, Plane, FVector(50000.f, 33000.f, 1.f), FVector(1200.f, 45.f, 1.f), RunwayMaterial, TEXT("Runway 18/36"));
		Block(World, Cube, FVector(TowerFloor.X, TowerFloor.Y, TowerFloor.Z * 0.5f), FVector(8.f, 8.f, TowerFloor.Z / 100.f), nullptr, TEXT("Tower"));
		Block(World, Cube, FVector(4000.f, 4500.f, 600.f), FVector(20.f, 160.f, 12.f), nullptr, TEXT("Terminal"));

		// Routes. Pushback from S1 ends facing east; the taxi route continues from there to the runway
		ATaxiRoute* Pushback = MakeRoute(World, TEXT("Route.Showcase.S1.Pushback"), {
			FVector(0.f, 0.f, 0.f), FVector(-2000.f, 0.f, 0.f), FVector(-4475.f, -1025.f, 0.f), FVector(-5500.f, -3500.f, 0.f), FVector(-5500.f, -4500.f, 0.f) },
			TaxiLine, false);

		ATaxiRoute* Taxi = MakeRoute(World, TEXT("Route.Showcase.S1.Runway"), {
			FVector(-5500.f, -4500.f, 0.f), FVector(-5500.f, 12000.f, 0.f), FVector(-4036.f, 15536.f, 0.f), FVector(-500.f, 17000.f, 0.f),
			FVector(30000.f, 17000.f, 0.f), FVector(40000.f, 17000.f, 0.f), FVector(42828.f, 18172.f, 0.f), FVector(44000.f, 21000.f, 0.f),
			FVector(44000.f, 30000.f, 0.f) },
			TaxiLine, true);

		FSpeedZone ApronZone;
		ApronZone.StartDistance = 0.f;
		ApronZone.EndDistance = DistanceAt(Taxi, FVector(-5500.f, 12000.f, 0.f));
		ApronZone.MaxSpeedKt = 10.f;
		Taxi->SpeedZones = { ApronZone };

		auto Waypoint = [Taxi](const TCHAR* Name, const FVector& Point)
		{
			FTaxiWaypoint Result;
			Result.Name = Name;
			Result.Distance = DistanceAt(Taxi, Point);
			return Result;
		};
		Taxi->Waypoints = { Waypoint(TEXT("A1"), FVector(-5500.f, 12000.f, 0.f)), Waypoint(TEXT("B"), FVector(-500.f, 17000.f, 0.f)),
			Waypoint(TEXT("B4"), FVector(40000.f, 17000.f, 0.f)) };

		FTaxiStop Intersection;
		Intersection.Name = TEXT("Intersection B2");
		Intersection.Type = ETaxiStopType::Intersection;
		Intersection.Distance = DistanceAt(Taxi, FVector(10000.f, 17000.f, 0.f));
		Intersection.HoldTime = 4.f;
		Taxi->Stops = { Intersection };

		// The holding point is a marker, the way designers place stops
		ATaxiStopMarker* HoldingPoint = World->SpawnActor<ATaxiStopMarker>(FVector(30000.f, 17000.f, 0.f), FRotator::ZeroRotator);
		HoldingPoint->Stop.Name = TEXT("Holding point B4 runway 36");
		HoldingPoint->Stop.Type = ETaxiStopType::HoldingPoint;
		HoldingPoint->Stop.bRequiresClearance = true;
		HoldingPoint->SetActorLabel(TEXT("HoldingPoint_B4"));
		Taxi->StopMarkers = { HoldingPoint };

		Pushback->RerunConstructionScripts();
		Taxi->RerunConstructionScripts();

		// Stands
		UClass* StandClass = MakeBlueprint(AStand::StaticClass(), TEXT("/ATCSim/Blueprints"), TEXT("BP_Stand"));
		AStand* S1 = World->SpawnActor<AStand>(StandClass, FVector::ZeroVector, FRotator::ZeroRotator);
		S1->StandTag = Tag(TEXT("Stand.Showcase.S1"));
		FPushbackOption FaceEast;
		FaceEast.OptionTag = Tag(TEXT("Pushback.FaceEast"));
		FaceEast.Route = Pushback;
		FaceEast.Phraseology = FText::FromString(TEXT("push back approved, face east"));
		S1->PushbackOptions = { FaceEast };
		S1->SetActorLabel(TEXT("Stand_S1"));

		AStand* S2 = World->SpawnActor<AStand>(StandClass, FVector(0.f, 9000.f, 0.f), FRotator::ZeroRotator);
		S2->StandTag = Tag(TEXT("Stand.Showcase.S2"));
		S2->SetActorLabel(TEXT("Stand_S2"));

		// GMI camera on a 25 m mast, cycling through three presets
		const FVector CameraLocation(-12000.f, 28000.f, 2550.f);
		Block(World, Cube, FVector(CameraLocation.X, CameraLocation.Y, 1250.f), FVector(0.4f, 0.4f, 25.f), nullptr, TEXT("CameraMast"));
		AGMICamera* Camera = World->SpawnActor<AGMICamera>(MakeBlueprint(AGMICamera::StaticClass(), TEXT("/ATCSim/Blueprints"), TEXT("BP_GMICamera")),
			CameraLocation, FRotator::ZeroRotator);
		Camera->RenderTarget = RenderTarget;
		Camera->PTZ->LensSet = Lenses;
		Camera->PTZ->Presets = {
			Aim(CameraLocation, FVector(0.f, 0.f, 500.f), TEXT("Cam.Showcase.Stand"), 50.f),
			Aim(CameraLocation, FVector(30000.f, 17000.f, 400.f), TEXT("Cam.Showcase.HoldingPoint"), 100.f),
			Aim(CameraLocation, FVector(44000.f, 30000.f, 400.f), TEXT("Cam.Showcase.Runway"), 135.f) };
		Camera->PTZ->bCyclePresets = true;
		Camera->SetActorLabel(TEXT("GMI-01"));

		// Monitor on the console: below the window line and to the right, so it never blocks the apron
		const FVector Eye = TowerFloor + FVector(0.f, 0.f, 170.f);
		const FRotator Flat(0.f, TowerView.Yaw, 0.f);
		const FVector MonitorLocation = Eye + Flat.Vector() * 150.f + FRotationMatrix(Flat).GetUnitAxis(EAxis::Y) * 75.f - FVector(0.f, 0.f, 80.f);
		AMonitorDisplay* Monitor = World->SpawnActor<AMonitorDisplay>(MakeBlueprint(AMonitorDisplay::StaticClass(), TEXT("/ATCSim/Blueprints"), TEXT("BP_MonitorDisplay")),
			MonitorLocation, (Eye - MonitorLocation).Rotation());
		Monitor->SourceCamera = Camera;
		Monitor->SetActorLabel(TEXT("Monitor_GMI-01"));
		Monitor->RerunConstructionScripts();

		World->SpawnActor<APlayerStart>(TowerFloor + FVector(0.f, 0.f, 100.f), Flat);

		AScenarioStarter* Starter = World->SpawnActor<AScenarioStarter>(FVector(0.f, 0.f, 300.f), FRotator::ZeroRotator);
		Starter->Scenario = Scenario;
		Starter->SetActorLabel(TEXT("ScenarioStarter"));

		UEditorLoadingAndSavingUtils::SaveMap(World, TEXT("/Game/Airports/Showcase/Maps/Map_Showcase_ATC"));
	}

	void CreateExampleContent(const TArray<FString>& Args)
	{
		Dirty.Reset();

		UMaterialParameterCollection* Collection = MakeEnvironmentParameters();
		Dirty.Append(ATCNiagara::CreatePrecipitation());
		MakeMonitorMaterial();
		UMaterial* TaxiLine = MakeTaxiLineMaterial();
		const FString ShowcaseMaterials = TEXT("/Game/Airports/Showcase/Materials");
		UMaterial* Ground = MakeGroundMaterial(ShowcaseMaterials, TEXT("M_ShowcaseGround"), FLinearColor(0.16f, 0.17f, 0.15f), Collection);
		UMaterial* Apron = MakeGroundMaterial(ShowcaseMaterials, TEXT("M_ShowcaseApron"), FLinearColor(0.38f, 0.38f, 0.36f), Collection);
		UMaterial* RunwayMaterial = MakeGroundMaterial(ShowcaseMaterials, TEXT("M_ShowcaseRunway"), FLinearColor(0.06f, 0.06f, 0.06f), Collection);

		// Aircraft types with their models and liveries
		MakeFleet();
		UAircraftTypeData* A320 = LoadObject<UAircraftTypeData>(nullptr, TEXT("/Game/Aircraft/A320/DA_AircraftType_A320.DA_AircraftType_A320"));
		UAircraftTypeData* B789 = LoadObject<UAircraftTypeData>(nullptr, TEXT("/Game/Aircraft/B789/DA_AircraftType_B789.DA_AircraftType_B789"));

		// Weather presets with the METAR they stand for
		UWeatherPresetData* Clear = MakeWeather(TEXT("Clear"), TEXT("Helder"), TEXT("EHAM 131125Z 24008KT CAVOK 16/07 Q1021 NOSIG"),
			0.05f, 4000.f, 25000.f, EPrecipitationType::None, 0.f, 0.f, 0.f, 1.f, 0.5f, 240.f, 8.f);
		MakeWeather(TEXT("Overcast"), TEXT("Bewolkt"), TEXT("EHAM 131125Z 22012KT 9999 BKN012 OVC025 13/10 Q1012"),
			0.85f, 1200.f, 10000.f, EPrecipitationType::None, 0.f, 0.1f, 0.f, 0.35f, 5.f, 220.f, 12.f);
		MakeWeather(TEXT("Rain"), TEXT("Regen"), TEXT("EHAM 131125Z 21018G28KT 4000 RA BKN008 OVC015 11/10 Q1004"),
			0.95f, 800.f, 4000.f, EPrecipitationType::Rain, 0.7f, 1.f, 0.f, 0.2f, 8.f, 210.f, 18.f);
		MakeWeather(TEXT("Mist"), TEXT("Mist"), TEXT("EHAM 130625Z 00000KT 0300 FG VV001 06/06 Q1025"),
			1.f, 100.f, 300.f, EPrecipitationType::None, 0.f, 0.4f, 0.f, 0.1f, 10.f, 0.f, 0.f);
		MakeWeather(TEXT("Snow"), TEXT("Sneeuw"), TEXT("EHAM 130925Z 03010KT 1500 SN BKN006 OVC012 M01/M02 Q1009"),
			0.95f, 600.f, 1500.f, EPrecipitationType::Snow, 0.6f, 0.f, 0.6f, 0.25f, 8.f, 30.f, 10.f);

		// Camera
		ULensSetData* Lenses = MakeLensSet();
		MakeCameraInput();

		UTextureRenderTarget2D* RenderTarget = GetOrCreate<UTextureRenderTarget2D>(TEXT("/Game/Camera"), TEXT("RT_GMI_01"));
		RenderTarget->RenderTargetFormat = RTF_RGBA8_SRGB;
		RenderTarget->ClearColor = FLinearColor::Black;
		RenderTarget->SizeX = 1280;
		RenderTarget->SizeY = 720;
		RenderTarget->PostEditChange();

		// Airports. The EHAM map is built around Tower Centrum (OSM node 247334421) with +X east and +Y south; the
		// cab heights come from the tower models in the map (ATC.MapNear profile)
		UAirportData* Eham = MakeAirport(TEXT("EHAM"), TEXT("Amsterdam Schiphol"), 52.3075170, 4.7624393, -11.f, TEXT("/Game/EHAM/EHAM.EHAM"),
			{ Runway(TEXT("18R/36L"), TEXT("Polderbaan"), 3800.f), Runway(TEXT("06/24"), TEXT("Kaagbaan"), 3500.f),
			  Runway(TEXT("09/27"), TEXT("Buitenveldertbaan"), 3453.f), Runway(TEXT("18C/36C"), TEXT("Zwanenburgbaan"), 3300.f),
			  Runway(TEXT("18L/36R"), TEXT("Aalsmeerbaan"), 3400.f), Runway(TEXT("04/22"), TEXT("Oostbaan"), 2014.f) },
			{ TowerAt(TEXT("Tower.EHAM.Centrum"), TEXT("Schiphol Tower Centrum"), CabView(FVector::ZeroVector, 9250.f, -128.f, -8.f, 300.f)),
			  TowerAt(TEXT("Tower.EHAM.West"), TEXT("Schiphol Tower West"), CabView(FVector(-302800.f, -269320.f, 0.f), 4250.f, 152.f, -4.f, 200.f)),
			  // Assumption: the old tower at Schiphol-Oost (OSM "Eerste verkeerstoren", building BLDG112); the sources
			  // do not say clearly which building is the official emergency tower today
			  TowerAt(TEXT("Tower.EHAM.Nood"), TEXT("Schiphol Noodtoren (aanname: oude toren Schiphol-Oost)"),
				  CabView(FVector(322990.f, -23080.f, 0.f), 1800.f, 180.f, -3.f, 100.f)) }, Clear);
		Eham->NorthOffsetDeg = -90.f;

		// The other four get their map, geo reference and towers from ATC.SetupAirport / ATC.BuildSchematicMap; here only a
		// first version when they do not exist yet, so running this again does not undo that
		auto Placeholder = [&Clear](const TCHAR* ICAO, const TCHAR* Name, double Latitude, double Longitude, float ElevationFt,
			const TArray<FRunwayInfo>& Runways, const TCHAR* TowerTag, const TCHAR* TowerName)
		{
			if (!FPackageName::DoesPackageExist(FString::Printf(TEXT("/Game/Airports/%s/Data/DA_Airport_%s"), ICAO, ICAO)))
			{
				MakeAirport(ICAO, Name, Latitude, Longitude, ElevationFt, nullptr, Runways, { TowerAt(TowerTag, TowerName) }, Clear);
			}
		};
		Placeholder(TEXT("EHRD"), TEXT("Rotterdam The Hague"), 51.9569, 4.4372, -15.f, { Runway(TEXT("06/24"), TEXT(""), 2200.f) }, TEXT("Tower.EHRD"), TEXT("Rotterdam Tower"));
		Placeholder(TEXT("EHGG"), TEXT("Groningen Eelde"), 53.1197, 6.5794, 17.f, { Runway(TEXT("05/23"), TEXT(""), 2500.f) }, TEXT("Tower.EHGG"), TEXT("Eelde Tower"));
		Placeholder(TEXT("EHBK"), TEXT("Maastricht Aachen"), 50.9117, 5.7701, 375.f, { Runway(TEXT("03/21"), TEXT(""), 2750.f) }, TEXT("Tower.EHBK"), TEXT("Beek Tower"));
		Placeholder(TEXT("EHLE"), TEXT("Lelystad"), 52.4603, 5.5272, -13.f, { Runway(TEXT("05/23"), TEXT(""), 2700.f) }, TEXT("Tower.EHLE"), TEXT("Lelystad Tower"));

		FTowerPosition ShowcaseTower = TowerAt(TEXT("Tower.Showcase"), TEXT("Showcase tower"), FTransform(TowerView, TowerFloor));
		UAirportData* Showcase = GetOrCreate<UAirportData>(TEXT("/Game/Airports/Showcase/Data"), TEXT("DA_Airport_Showcase"));
		Showcase->ICAO = TEXT("SHOW");
		Showcase->DisplayName = FText::FromString(TEXT("ATC Sim showcase"));
		Showcase->Map = TSoftObjectPtr<UWorld>(FSoftObjectPath(TEXT("/Game/Airports/Showcase/Maps/Map_Showcase_ATC.Map_Showcase_ATC")));
		Showcase->TowerPositions = { ShowcaseTower };
		Showcase->Runways = { Runway(TEXT("18/36"), TEXT("Showcase runway"), 1200.f) };
		Showcase->DefaultWeather = Clear;

		// Blueprint layer
		UClass* AircraftClass = MakeBlueprint(AATCAircraft::StaticClass(), TEXT("/ATCSim/Blueprints"), TEXT("BP_Aircraft_Base"));

		// Scenario: KLM1023 pushes back, taxis to the holding point, waits for clearance and lines up
		UScenarioData* Scenario = GetOrCreate<UScenarioData>(TEXT("/Game/Scenarios"), TEXT("DA_Scenario_Showcase"));
		Scenario->Title = FText::FromString(TEXT("Showcase: pushback, taxi en klaring"));
		Scenario->Airport = Showcase;
		Scenario->TowerPosition = ShowcaseTower.Tag;
		Scenario->StartTimeUTC = FDateTime(2026, 10, 13, 9, 30, 0);
		Scenario->Weather = Clear;

		FScenarioAircraft Klm;
		Klm.Callsign = TEXT("KLM1023");
		Klm.Type = B789;
		Klm.AircraftClass = TSoftClassPtr<AATCAircraft>(FSoftObjectPath(AircraftClass));
		Klm.Stand = Tag(TEXT("Stand.Showcase.S1"));
		Klm.TaxiRoute = Tag(TEXT("Route.Showcase.S1.Runway"));
		FScenarioAircraft Ezy;
		Ezy.Callsign = TEXT("EZY45LK");
		Ezy.Type = A320;
		Ezy.AircraftClass = Klm.AircraftClass;
		Ezy.Stand = Tag(TEXT("Stand.Showcase.S2"));
		Scenario->Aircraft = { Klm, Ezy };

		FScenarioEvent Push;
		Push.TimeOffsetSeconds = 5.f;
		Push.Callsign = Klm.Callsign;
		Push.Command = Tag(TEXT("Cmd.Pushback"));
		Push.Parameter = Tag(TEXT("Pushback.FaceEast"));
		FScenarioEvent Clearance;
		Clearance.TimeOffsetSeconds = 200.f;
		Clearance.Callsign = Klm.Callsign;
		Clearance.Command = Tag(TEXT("Cmd.Continue"));
		Scenario->Events = { Push, Clearance };

		Dirty.Append(ATCTaxiLights::Create());   // before the map: the routes pick up the lights when they are built
		UEditorLoadingAndSavingUtils::SavePackages(Dirty, false);
		UE_LOG(LogATC, Display, TEXT("ATC.CreateExampleContent: %d assets saved"), Dirty.Num());

		Dirty.Reset();
		BuildShowcaseMap(Scenario, Lenses, RenderTarget, Ground, Apron, RunwayMaterial, TaxiLine);
		UEditorLoadingAndSavingUtils::SavePackages(Dirty, false);   // Blueprints made while building the map
		UE_LOG(LogATC, Display, TEXT("ATC.CreateExampleContent: done, showcase map saved"));
	}

	FAutoConsoleCommand CreateExampleContentCommand(TEXT("ATC.CreateExampleContent"),
		TEXT("Create the example assets (aircraft types, weather, lenses, airports, scenario, Blueprints, materials) and the showcase map"),
		FConsoleCommandWithArgsDelegate::CreateStatic(&CreateExampleContent));
}
