// Simulate in the editor gets the operator panel too (user 22-12-2026: "wnr ik simulate dat ik ook die paneel krijg"). Needs the
// editor with its level viewport: under -nullrhi (Tools/Scripts/tests.sh) it says so and is skipped. Run it in the editor:
// UnrealEditor.exe <project> -ExecCmds="Automation RunTests ATCSim.Operator.SimulatePanel;Quit" -TestExit="Automation Test Queue Empty"

#include "Editor.h"
#include "Framework/Application/SlateApplication.h"
#include "HAL/FileManager.h"
#include "ImageUtils.h"
#include "LevelEditor.h"
#include "Misc/AutomationTest.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "OperatorSubsystem.h"
#include "Tests/AutomationCommon.h"
#include "Tests/AutomationEditorCommon.h"
#include "Widgets/SWindow.h"

namespace ATCSimulateTest
{
	UWorld* FindPlayWorld()
	{
		for (const FWorldContext& Context : GEngine->GetWorldContexts())
		{
			if (Context.WorldType == EWorldType::PIE && Context.World())
			{
				return Context.World();
			}
		}
		return nullptr;
	}

	/** The panel's own window as a picture, Saved/Screenshots/ATC/<Name>.png (empty: not made). */
	FString SaveWindowShot(const TSharedPtr<SWindow>& Window, const TCHAR* Name)
	{
		TArray<FColor> Pixels;
		FIntVector Size(0, 0, 0);
		if (!Window.IsValid() || !FSlateApplication::Get().TakeScreenshot(Window.ToSharedRef(), Pixels, Size) || Size.X <= 0 || Size.Y <= 0)
		{
			return FString();
		}
		for (FColor& Pixel : Pixels)
		{
			Pixel.A = 255;
		}
		TArray64<uint8> Png;
		FImageUtils::PNGCompressImageArray(Size.X, Size.Y, TArrayView64<const FColor>(Pixels.GetData(), Pixels.Num()), Png);
		const FString File = FPaths::ProjectSavedDir() / TEXT("Screenshots/ATC") / FString(Name) + TEXT(".png");
		return FFileHelper::SaveArrayToFile(Png, *File) ? File : FString();
	}
}

DEFINE_LATENT_AUTOMATION_COMMAND_ONE_PARAMETER(FATCCheckSimulatePanel, FAutomationTestBase*, Test);
bool FATCCheckSimulatePanel::Update()
{
	UWorld* World = ATCSimulateTest::FindPlayWorld();
	UOperatorSubsystem* Operator = World ? World->GetSubsystem<UOperatorSubsystem>() : nullptr;
	Test->TestNotNull(TEXT("a Simulate world"), World);
	Test->TestNotNull(TEXT("the operator station"), Operator);
	if (!Operator)
	{
		return true;
	}
	Test->TestTrue(TEXT("it knows the player gets no keys here"), Operator->IsWithoutPlayer());
	Test->TestNotNull(TEXT("the panel is made"), Operator->GetPanel());
	Test->TestTrue(TEXT("the panel is shown"), Operator->IsPanelShown());
	Test->TestTrue(TEXT("in a window of its own"), Operator->IsInOwnWindow());
	const FString Shot = ATCSimulateTest::SaveWindowShot(Operator->GetOwnWindow(), TEXT("simulate_panel"));
	Test->AddInfo(Shot.IsEmpty() ? FString(TEXT("no picture of the panel's window")) : FString::Printf(TEXT("picture: %s"), *Shot));
	// Its keys in its own window: F1 hides the panel and shows it again, F7 pauses and goes on
	Test->TestTrue(TEXT("F1 is an operator key"), Operator->HandleKeyWithoutPlayer(EKeys::F1, FModifierKeysState()));
	Test->TestFalse(TEXT("F1 hides the panel"), Operator->IsPanelShown());
	Operator->HandleKeyWithoutPlayer(EKeys::F1, FModifierKeysState());
	Test->TestTrue(TEXT("F1 shows it again"), Operator->IsPanelShown());
	Test->TestTrue(TEXT("again in a window of its own"), Operator->IsInOwnWindow());
	Operator->HandleKeyWithoutPlayer(EKeys::F7, FModifierKeysState());
	Test->TestTrue(TEXT("F7 pauses"), Operator->IsPaused());
	Operator->HandleKeyWithoutPlayer(EKeys::F7, FModifierKeysState());
	Test->TestFalse(TEXT("F7 goes on"), Operator->IsPaused());
	Test->TestFalse(TEXT("a key without an action is left alone"), Operator->HandleKeyWithoutPlayer(EKeys::J, FModifierKeysState()));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FATCSimulatePanelTest, "ATCSim.Operator.SimulatePanel", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FATCSimulatePanelTest::RunTest(const FString& Parameters)
{
	FLevelEditorModule* LevelEditor = FModuleManager::GetModulePtr<FLevelEditorModule>(TEXT("LevelEditor"));
	if (!GEditor || !FSlateApplication::IsInitialized() || !LevelEditor || !LevelEditor->GetFirstActiveViewport().IsValid())
	{
		AddInfo(TEXT("skipped: Simulate needs the editor with its level viewport (not under -nullrhi)"));
		return true;
	}
	const UWorld* EditorWorld = GEditor->GetEditorWorldContext().World();
	if (!EditorWorld || EditorWorld->GetMapName() != TEXT("EHAM"))
	{
		ADD_LATENT_AUTOMATION_COMMAND(FEditorLoadMap(TEXT("/Game/EHAM/EHAM")));
	}
	ADD_LATENT_AUTOMATION_COMMAND(FStartPIECommand(true));
	// The operator looks for a player every 0.5 s and takes the window of its own after 2 s without one
	ADD_LATENT_AUTOMATION_COMMAND(FWaitLatentCommand(15.f));
	ADD_LATENT_AUTOMATION_COMMAND(FATCCheckSimulatePanel(this));
	ADD_LATENT_AUTOMATION_COMMAND(FEndPlayMapCommand());
	ADD_LATENT_AUTOMATION_COMMAND(FWaitLatentCommand(3.f));
	return true;
}
