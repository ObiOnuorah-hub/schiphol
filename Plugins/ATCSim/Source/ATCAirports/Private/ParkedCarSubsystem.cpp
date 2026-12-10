#include "ParkedCarSubsystem.h"
#include "ATCUnits.h"
#include "ParkedCarData.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "HAL/IConsoleManager.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Misc/PackageName.h"

namespace
{
	TAutoConsoleVariable<int32> CVarParkedCars(TEXT("atc.ParkedCars"), 1,
		TEXT("Parked cars on the car parks around the airport (DA_Parking_<map>, at the start of play): 1 = on, 0 = none"));

	/** The bodies (FParkedCar::Kind): /Game/Airports/Vehicles/SM_Veh_<name>, made in Blender (Art/Voertuigen/vehicles_blender.py). */
	const TCHAR* const ParkedBodies[] = { TEXT("Auto"), TEXT("AutoKlein"), TEXT("AutoSUV") };

	/** The paint (FParkedCar::Colour): white, black, dark grey, silver, blue, red, light grey (as the road traffic), green, beige. */
	const FLinearColor ParkedPaint[] = { { 0.75f, 0.76f, 0.76f }, { 0.02f, 0.02f, 0.022f }, { 0.2f, 0.21f, 0.22f }, { 0.45f, 0.46f, 0.48f },
		{ 0.02f, 0.06f, 0.2f }, { 0.4f, 0.02f, 0.02f }, { 0.6f, 0.6f, 0.58f }, { 0.03f, 0.1f, 0.06f }, { 0.35f, 0.28f, 0.18f } };
}

const UParkedCarData* UParkedCarData::ForWorld(const UWorld* World)
{
	if (!World)
	{
		return nullptr;
	}
	const FString Map = UWorld::RemovePIEPrefix(World->GetMapName());
	const FString Package = FString::Printf(TEXT("/Game/Airports/%s/Data/DA_Parking_%s"), *Map, *Map);
	const FString Path = FString::Printf(TEXT("%s.DA_Parking_%s"), *Package, *Map);
	if (const UParkedCarData* Loaded = FindObject<UParkedCarData>(nullptr, *Path))
	{
		return Loaded;
	}
	return FPackageName::DoesPackageExist(Package) ? LoadObject<UParkedCarData>(nullptr, *Path) : nullptr;
}

bool UParkedCarSubsystem::DoesSupportWorldType(const EWorldType::Type WorldType) const
{
	return WorldType == EWorldType::Game || WorldType == EWorldType::PIE;
}

void UParkedCarSubsystem::OnWorldBeginPlay(UWorld& InWorld)
{
	Super::OnWorldBeginPlay(InWorld);
	const UParkedCarData* Data = UParkedCarData::ForWorld(&InWorld);
	if (!Data || Data->Cars.IsEmpty() || CVarParkedCars.GetValueOnGameThread() <= 0)
	{
		return;
	}

	// One instanced mesh per body and paint
	TMap<int32, TArray<FTransform>> Groups;
	for (const FParkedCar& Car : Data->Cars)
	{
		if (Car.Kind < UE_ARRAY_COUNT(ParkedBodies) && Car.Colour < UE_ARRAY_COUNT(ParkedPaint))
		{
			Groups.FindOrAdd(Car.Kind * 16 + Car.Colour).Add(FTransform(FRotator(0.f, Car.Yaw, 0.f), FVector(Car.Location)));
		}
	}
	FActorSpawnParameters Params;
	Params.ObjectFlags |= RF_Transient;
	Holder = InWorld.SpawnActor<AActor>(AActor::StaticClass(), FTransform::Identity, Params);
	USceneComponent* Root = NewObject<USceneComponent>(Holder, TEXT("ParkedCars"));
	Root->SetMobility(EComponentMobility::Static);
	Holder->SetRootComponent(Root);
	Root->RegisterComponent();
	for (TPair<int32, TArray<FTransform>>& Group : Groups)
	{
		const FString Name = ParkedBodies[Group.Key / 16], Package = TEXT("/Game/Airports/Vehicles/SM_Veh_") + Name;
		UStaticMesh* Mesh = FPackageName::DoesPackageExist(Package) ? LoadObject<UStaticMesh>(nullptr, *(Package + TEXT(".SM_Veh_") + Name)) : nullptr;
		if (!Mesh)
		{
			continue;
		}
		UInstancedStaticMeshComponent* Cars = NewObject<UInstancedStaticMeshComponent>(Holder);
		Cars->SetStaticMesh(Mesh);
		Cars->SetMobility(EComponentMobility::Static);
		Cars->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		Cars->SetCanEverAffectNavigation(false);
		Cars->bAffectDistanceFieldLighting = false;
		const int32 Lak = Mesh->GetMaterialIndex(TEXT("Lak"));
		if (Lak != INDEX_NONE)
		{
			UMaterialInstanceDynamic* Colour = UMaterialInstanceDynamic::Create(Mesh->GetMaterial(Lak), Cars);
			Colour->SetVectorParameterValue(TEXT("Color"), ParkedPaint[Group.Key % 16]);
			Cars->SetMaterial(Lak, Colour);
		}
		Cars->SetupAttachment(Root);
		Cars->RegisterComponent();
		Cars->AddInstances(Group.Value, false, true);
		Shown += Group.Value.Num();
	}
	UE_LOG(LogATC, Display, TEXT("Parked cars: %d on the car parks (%d instanced meshes)"), Shown, Groups.Num());
}
