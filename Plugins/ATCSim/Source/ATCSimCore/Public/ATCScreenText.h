#pragma once

#include "HAL/IConsoleManager.h"
#include "Materials/MaterialInterface.h"
#include "UObject/UObjectGlobals.h"

/**
 * The material for the text on the tower screens (strips, radio log, camera screens). M_TextScreen shines like the screen it
 * is on, the same at night, in fog and by day (audit B13; Phase 5, 23-12-2026). With atc.ScreenText 0 (start option
 * -dpcvars=atc.ScreenText=0) the older MI_TextTranslucent, which was hard to read at night and in fog. Both are translucent:
 * text that changes leaves a ghost in the temporal anti-aliasing when it is opaque. Made with ATC.CreateTextMaterial.
 */
inline UMaterialInterface* ATCScreenTextMaterial()
{
	const IConsoleVariable* Setting = IConsoleManager::Get().FindConsoleVariable(TEXT("atc.ScreenText"));
	if (!Setting || Setting->GetInt() > 0)
	{
		if (UMaterialInterface* Shining = LoadObject<UMaterialInterface>(nullptr, TEXT("/ATCSim/Materials/M_TextScreen.M_TextScreen"), nullptr, LOAD_NoWarn | LOAD_Quiet))
		{
			return Shining;
		}
	}
	return LoadObject<UMaterialInterface>(nullptr, TEXT("/ATCSim/Materials/MI_TextTranslucent.MI_TextTranslucent"), nullptr, LOAD_NoWarn | LOAD_Quiet);
}
