#include "PlatformBusData.h"
#include "Engine/World.h"
#include "Misc/PackageName.h"

const UPlatformBusData* UPlatformBusData::ForWorld(const UWorld* World)
{
	if (!World)
	{
		return nullptr;
	}
	const FString Map = UWorld::RemovePIEPrefix(World->GetMapName());
	const FString Package = FString::Printf(TEXT("/Game/Airports/%s/Data/DA_Buses_%s"), *Map, *Map);
	const FString Path = FString::Printf(TEXT("%s.DA_Buses_%s"), *Package, *Map);
	if (const UPlatformBusData* Loaded = FindObject<UPlatformBusData>(nullptr, *Path))
	{
		return Loaded;
	}
	return FPackageName::DoesPackageExist(Package) ? LoadObject<UPlatformBusData>(nullptr, *Path) : nullptr;
}
