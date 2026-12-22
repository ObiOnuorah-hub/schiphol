#include "OperatorSaveGame.h"

bool UOperatorSaveGame::Upgrade(FString& OutWhy)
{
	if (Version > CurrentVersion)
	{
		OutWhy = FString::Printf(TEXT("saved by a newer build (version %d, this build reads up to %d)"), Version, CurrentVersion);
		return false;
	}
	if (Version < 1)
	{
		OutWhy = FString::Printf(TEXT("unknown version %d"), Version);
		return false;
	}
	// Version 1 is the first: nothing to bring up to date yet
	Version = CurrentVersion;
	return true;
}
