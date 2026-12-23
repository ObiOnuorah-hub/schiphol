#include "OperatorPanel.h"
#include "OperatorSubsystem.h"
#include "OperatorSettings.h"
#include "TrafficDirector.h"
#include "Blueprint/WidgetTree.h"
#include "Engine/Engine.h"
#include "Framework/Application/SlateApplication.h"
#include "HAL/IConsoleManager.h"
#include "Styling/CoreStyle.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Input/SCheckBox.h"
#include "Widgets/Input/SEditableTextBox.h"
#include "Widgets/Input/SSlider.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/Layout/SScrollBox.h"
#include "Widgets/Layout/SWidgetSwitcher.h"
#include "Widgets/Layout/SWrapBox.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/SCompoundWidget.h"
#include "Widgets/SOverlay.h"
#include "Widgets/Text/STextBlock.h"

namespace OperatorStyle
{
	const FLinearColor Background(0.02f, 0.025f, 0.035f, 0.93f);
	const FLinearColor Bar(0.06f, 0.08f, 0.11f, 1.f);
	const FLinearColor Accent(1.f, 0.72f, 0.1f);
	const FLinearColor Text(0.88f, 0.9f, 0.93f);
	const FLinearColor Dim(0.55f, 0.6f, 0.66f);
	const FLinearColor Warning(1.f, 0.42f, 0.3f);
	const FLinearColor Good(0.45f, 0.9f, 0.5f);

	FSlateFontInfo Font(int32 Size = 10, bool bBold = false)
	{
		return FCoreStyle::GetDefaultFontStyle(bBold ? "Bold" : "Regular", Size);
	}
}

/** The panel itself. Its texts are set from Refresh, its lists made again there for the section shown. */
class SOperatorPanel : public SCompoundWidget
{
public:
	SLATE_BEGIN_ARGS(SOperatorPanel) {}
		SLATE_ARGUMENT(TWeakObjectPtr<UOperatorSubsystem>, Operator)
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs);
	void ShowSection(int32 Section);
	void Refresh();
	FString GetStatusText() const { return StatusLine; }

	virtual FReply OnKeyDown(const FGeometry& MyGeometry, const FKeyEvent& InKeyEvent) override;
	virtual bool SupportsKeyboardFocus() const override { return false; }

private:
	TWeakObjectPtr<UOperatorSubsystem> Operator;
	TSharedPtr<SWidgetSwitcher> Switcher;
	TArray<TSharedPtr<STextBlock>> TabTexts;
	TSharedPtr<STextBlock> StatusText;
	TSharedPtr<STextBlock> MessagesText;
	TSharedPtr<STextBlock> DebugText;
	FString StatusLine;

	// Scenarios
	EOperatorScenario EditScenario = EOperatorScenario::PushbackDemo;
	/** The running scenario seen last: a new one (F2, a key, the console) is shown in the editor. */
	EOperatorScenario SeenActive = EOperatorScenario::None;
	TSharedPtr<SBox> ScenarioEditor;
	TArray<TSharedPtr<STextBlock>> ScenarioTabTexts;
	TSharedPtr<STextBlock> ScenarioStatus;
	TSharedPtr<SVerticalBox> FlightList;

	// Weather
	FOperatorWeatherSettings EditWeather;
	TSharedPtr<STextBlock> WeatherNow;
	TMap<FString, TSharedPtr<STextBlock>> SliderTexts;
	TMap<FString, TSharedPtr<SSlider>> Sliders;

	// Runways
	TSharedPtr<STextBlock> RunwaysNow;
	TSharedPtr<STextBlock> RunwayStatus;
	TMap<FString, TSharedPtr<STextBlock>> StripTexts;
	TMap<FString, TSharedPtr<STextBlock>> StripButtons;
	TSharedPtr<SWrapBox> PresetBox;

	// Traffic
	TSharedPtr<STextBlock> TrafficNow;
	TSharedPtr<STextBlock> SelectedText;
	TSharedPtr<STextBlock> AutoText;
	FString GenStand, GenType = TEXT("B738"), GenAirline = TEXT("KLM");
	int32 GenRunway = 0;
	TSharedPtr<STextBlock> GenRunwayText;
	int32 CommandRunway = 1;
	TSharedPtr<STextBlock> CommandRunwayText;
	float ArrivalsWanted = 40.f;

	// Info
	FString Search;
	int32 Filter = 0;
	TSharedPtr<STextBlock> FilterText;
	TSharedPtr<SVerticalBox> AircraftList;
	TSharedPtr<STextBlock> DetailsText;

	// Events
	FString EventTargets[UOperatorSubsystem::NumEvents];
	FString EventSeconds[UOperatorSubsystem::NumEvents];
	TSharedPtr<STextBlock> EventTexts[UOperatorSubsystem::NumEvents];

	// Eggs, VR, save
	TSharedPtr<STextBlock> EggText;
	TArray<TSharedPtr<SButton>> EggButtons;
	TSharedPtr<STextBlock> VRText;
	float Zoom = 8.f;
	FString SaveName = TEXT("Exercise1");
	TSharedPtr<SVerticalBox> SaveList;
	TSharedPtr<STextBlock> SettingsText;

	int32 Shown = 0;

	static const TArray<FString>& RunwayChoices()
	{
		static const TArray<FString> Choices = { TEXT("(in use)"), TEXT("24"), TEXT("06"), TEXT("27"), TEXT("09"), TEXT("18L"), TEXT("36R"), TEXT("18C"), TEXT("36C"),
			TEXT("18R"), TEXT("36L"), TEXT("04"), TEXT("22") };
		return Choices;
	}
	static FString RunwayChoice(int32 Index) { return Index <= 0 ? FString() : RunwayChoices()[Index % RunwayChoices().Num()]; }

	// Building blocks
	TSharedRef<SWidget> Button(const FString& Label, TFunction<void()> OnClick, const FString& Tip = FString(), TSharedPtr<STextBlock>* OutText = nullptr, TSharedPtr<SButton>* OutButton = nullptr);
	TSharedRef<SWidget> Label(const FString& Text, const FLinearColor& Color = OperatorStyle::Dim, int32 Size = 10, bool bBold = false);
	TSharedRef<SWidget> Field(const FString& Hint, const FString& Initial, TFunction<void(const FString&)> OnChange, float Width = 120.f);
	TSharedRef<SWidget> Selector(TSharedPtr<STextBlock>& OutText, TFunction<void(int32)> OnStep);
	TSharedRef<SWidget> Slider(const FString& Key, float Min, float Max, float Value, TFunction<FString(float)> Format, TFunction<void(float)> OnChange);
	TSharedRef<SWidget> Row(const FString& Name, TSharedRef<SWidget> Content);
	TSharedRef<SWidget> Heading(const FString& Text);
	TSharedRef<SWidget> Section(TSharedRef<SWidget> Content);

	TSharedRef<SWidget> MakeScenarios();
	void BuildScenarioEditor();
	TSharedRef<SWidget> MakeWeather();
	TSharedRef<SWidget> MakeRunways();
	TSharedRef<SWidget> MakeTraffic();
	TSharedRef<SWidget> MakeInfo();
	TSharedRef<SWidget> MakeEvents();
	TSharedRef<SWidget> MakeEggs();
	TSharedRef<SWidget> MakeVR();
	TSharedRef<SWidget> MakeSave();
	void RefreshSection();
	static void ReleaseTextFocus();
	UOperatorSubsystem* Op() const { return Operator.Get(); }
};

// --- Building blocks ---

TSharedRef<SWidget> SOperatorPanel::Button(const FString& Text, TFunction<void()> OnClick, const FString& Tip, TSharedPtr<STextBlock>* OutText, TSharedPtr<SButton>* OutButton)
{
	TSharedPtr<STextBlock> Inner;
	TSharedPtr<SButton> Made;
	TSharedRef<SWidget> Widget = SNew(SBox).Padding(FMargin(2.f))
	[
		SAssignNew(Made, SButton)
		.IsFocusable(false)
		.ToolTipText(FText::FromString(Tip))
		.ContentPadding(FMargin(8.f, 3.f))
		.OnClicked_Lambda([OnClick]() { OnClick(); return FReply::Handled(); })
		[
			SAssignNew(Inner, STextBlock).Text(FText::FromString(Text)).Font(OperatorStyle::Font(10))
		]
	];
	if (OutText)
	{
		*OutText = Inner;
	}
	if (OutButton)
	{
		*OutButton = Made;
	}
	return Widget;
}

TSharedRef<SWidget> SOperatorPanel::Label(const FString& Text, const FLinearColor& Color, int32 Size, bool bBold)
{
	return SNew(STextBlock).Text(FText::FromString(Text)).ColorAndOpacity(Color).Font(OperatorStyle::Font(Size, bBold)).AutoWrapText(true);
}

TSharedRef<SWidget> SOperatorPanel::Field(const FString& Hint, const FString& Initial, TFunction<void(const FString&)> OnChange, float Width)
{
	return SNew(SBox).WidthOverride(Width).Padding(FMargin(2.f))
	[
		SNew(SEditableTextBox)
		.Text(FText::FromString(Initial))
		.HintText(FText::FromString(Hint))
		.Font(OperatorStyle::Font(10))
		.SelectAllTextWhenFocused(true)
		.OnTextChanged_Lambda([OnChange](const FText& Text) { OnChange(Text.ToString()); })
		.OnTextCommitted_Lambda([OnChange](const FText& Text, ETextCommit::Type Commit)
		{
			OnChange(Text.ToString());
			if (Commit == ETextCommit::OnEnter)
			{
				ReleaseTextFocus();
			}
		})
	];
}

TSharedRef<SWidget> SOperatorPanel::Selector(TSharedPtr<STextBlock>& OutText, TFunction<void(int32)> OnStep)
{
	return SNew(SHorizontalBox)
		+ SHorizontalBox::Slot().AutoWidth()[Button(TEXT("<"), [OnStep]() { OnStep(-1); })]
		+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(FMargin(6.f, 0.f))
		[
			SNew(SBox).MinDesiredWidth(90.f)[SAssignNew(OutText, STextBlock).Font(OperatorStyle::Font(10, true)).ColorAndOpacity(OperatorStyle::Text)]
		]
		+ SHorizontalBox::Slot().AutoWidth()[Button(TEXT(">"), [OnStep]() { OnStep(1); })];
}

TSharedRef<SWidget> SOperatorPanel::Slider(const FString& Key, float Min, float Max, float Value, TFunction<FString(float)> Format, TFunction<void(float)> OnChange)
{
	TSharedPtr<STextBlock> ValueText;
	TSharedPtr<SSlider> Made;
	TSharedRef<SWidget> Widget = SNew(SHorizontalBox)
		+ SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Center)
		[
			SAssignNew(Made, SSlider)
			.IsFocusable(false)
			.MinValue(Min)
			.MaxValue(Max)
			.Value(FMath::Clamp(Value, Min, Max))
			.OnValueChanged_Lambda([this, Key, Format, OnChange](float NewValue)
			{
				OnChange(NewValue);
				if (const TSharedPtr<STextBlock>* Text = SliderTexts.Find(Key))
				{
					(*Text)->SetText(FText::FromString(Format(NewValue)));
				}
			})
		]
		+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(FMargin(8.f, 0.f))
		[
			SNew(SBox).MinDesiredWidth(90.f)[SAssignNew(ValueText, STextBlock).Text(FText::FromString(Format(Value))).Font(OperatorStyle::Font(10, true)).ColorAndOpacity(OperatorStyle::Text)]
		];
	SliderTexts.Add(Key, ValueText);
	Sliders.Add(Key, Made);
	return Widget;
}

TSharedRef<SWidget> SOperatorPanel::Row(const FString& Name, TSharedRef<SWidget> Content)
{
	return SNew(SHorizontalBox)
		+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)[SNew(SBox).WidthOverride(150.f)[Label(Name)]]
		+ SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Center)[Content];
}

TSharedRef<SWidget> SOperatorPanel::Heading(const FString& Text)
{
	return SNew(SBox).Padding(FMargin(0.f, 10.f, 0.f, 4.f))[Label(Text, OperatorStyle::Accent, 11, true)];
}

TSharedRef<SWidget> SOperatorPanel::Section(TSharedRef<SWidget> Content)
{
	return SNew(SScrollBox) + SScrollBox::Slot().Padding(FMargin(6.f))[Content];
}

void SOperatorPanel::ReleaseTextFocus()
{
	if (!FSlateApplication::IsInitialized())
	{
		return;
	}
	// Back to the game (the operator's keys work again); in the panel's own window: nothing has the keyboard
	FSlateApplication::Get().ClearKeyboardFocus(EFocusCause::Cleared);
	FSlateApplication::Get().SetAllUserFocusToGameViewport();
}

FReply SOperatorPanel::OnKeyDown(const FGeometry& MyGeometry, const FKeyEvent& InKeyEvent)
{
	// A key a text field did not use: not on to the game while typing (the digits would switch the camera presets)
	if (ATCOperator::IsTextInputFocused())
	{
		if (InKeyEvent.GetKey() == EKeys::Escape || InKeyEvent.GetKey() == EKeys::Enter)
		{
			ReleaseTextFocus();
		}
		return FReply::Handled();
	}
	return FReply::Unhandled();
}

// --- Construction ---

void SOperatorPanel::Construct(const FArguments& InArgs)
{
	Operator = InArgs._Operator;
	if (UOperatorSubsystem* Sub = Op())
	{
		EditWeather = Sub->GetWeatherSettings();
		ArrivalsWanted = Sub->GetArrivalsPerHour();
	}
	TSharedRef<SHorizontalBox> Tabs = SNew(SHorizontalBox);
	for (int32 Index = 0; Index < UOperatorSubsystem::NumSections; ++Index)
	{
		TSharedPtr<STextBlock> TabText;
		Tabs->AddSlot().AutoWidth()[Button(UOperatorSubsystem::SectionName(Index), [this, Index]()
		{
			if (UOperatorSubsystem* Sub = Op())
			{
				Sub->ShowPanel(true, Index);
			}
		}, FString(), &TabText)];
		TabTexts.Add(TabText);
	}
	ChildSlot
	[
		SNew(SOverlay)
		+ SOverlay::Slot().HAlign(HAlign_Left).VAlign(VAlign_Fill)
		[
			SNew(SBox).WidthOverride(1180.f)
			[
				SNew(SBorder)
				.BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush"))
				.BorderBackgroundColor(OperatorStyle::Background)
				.Padding(FMargin(10.f))
				[
					SNew(SVerticalBox)
					+ SVerticalBox::Slot().AutoHeight()
					[
						SNew(SBorder).BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush")).BorderBackgroundColor(OperatorStyle::Bar).Padding(FMargin(8.f, 6.f))
						[
							SNew(SVerticalBox)
							+ SVerticalBox::Slot().AutoHeight()[Label(TEXT("SCHIPHOL VR  -  OPERATOR"), OperatorStyle::Accent, 12, true)]
							+ SVerticalBox::Slot().AutoHeight()[SAssignNew(StatusText, STextBlock).Font(OperatorStyle::Font(10)).ColorAndOpacity(OperatorStyle::Text).AutoWrapText(true)]
						]
					]
					+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.f, 6.f))[Tabs]
					+ SVerticalBox::Slot().FillHeight(1.f)
					[
						SAssignNew(Switcher, SWidgetSwitcher)
						+ SWidgetSwitcher::Slot()[Section(MakeScenarios())]
						+ SWidgetSwitcher::Slot()[Section(MakeWeather())]
						+ SWidgetSwitcher::Slot()[Section(MakeRunways())]
						+ SWidgetSwitcher::Slot()[Section(MakeTraffic())]
						+ SWidgetSwitcher::Slot()[Section(MakeInfo())]
						+ SWidgetSwitcher::Slot()[Section(MakeEvents())]
						+ SWidgetSwitcher::Slot()[Section(MakeEggs())]
						+ SWidgetSwitcher::Slot()[Section(MakeVR())]
						+ SWidgetSwitcher::Slot()[Section(MakeSave())]
					]
					+ SVerticalBox::Slot().AutoHeight()[SAssignNew(DebugText, STextBlock).Font(OperatorStyle::Font(9)).ColorAndOpacity(OperatorStyle::Dim).Visibility(EVisibility::Collapsed)]
					+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.f, 6.f, 0.f, 0.f))
					[
						SNew(SBorder).BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush")).BorderBackgroundColor(OperatorStyle::Bar).Padding(FMargin(8.f, 4.f))
						[
							SAssignNew(MessagesText, STextBlock).Font(OperatorStyle::Font(9)).ColorAndOpacity(OperatorStyle::Text).AutoWrapText(true)
						]
					]
				]
			]
		]
	];
	ShowSection(0);
}

void SOperatorPanel::ShowSection(int32 Section)
{
	Shown = FMath::Clamp(Section, 0, UOperatorSubsystem::NumSections - 1);
	if (Switcher.IsValid())
	{
		Switcher->SetActiveWidgetIndex(Shown);
	}
	for (int32 Index = 0; Index < TabTexts.Num(); ++Index)
	{
		TabTexts[Index]->SetColorAndOpacity(Index == Shown ? OperatorStyle::Accent : OperatorStyle::Text);
	}
	Refresh();
}

// --- Sections ---

TSharedRef<SWidget> SOperatorPanel::MakeScenarios()
{
	TSharedRef<SWrapBox> Pick = SNew(SWrapBox).UseAllottedSize(true);
	for (int32 Index = 1; Index <= 8; ++Index)
	{
		TSharedPtr<STextBlock> Text;
		Pick->AddSlot()[Button(FString::Printf(TEXT("%d  %s"), Index, ATCOperator::ScenarioName(EOperatorScenario(Index))), [this, Index]()
		{
			EditScenario = EOperatorScenario(Index);
			BuildScenarioEditor();
			Refresh();
		}, TEXT("Edit this scenario (F2 then the number starts it)"), &Text)];
		ScenarioTabTexts.Add(Text);
	}
	TSharedRef<SVerticalBox> Box = SNew(SVerticalBox)
		+ SVerticalBox::Slot().AutoHeight()[Label(TEXT("F2 opens the scenario menu: 1-8 start a scenario at once. Here: pick one, set it up, start it."))]
		+ SVerticalBox::Slot().AutoHeight()[Pick]
		+ SVerticalBox::Slot().AutoHeight()[SAssignNew(ScenarioEditor, SBox)]
		+ SVerticalBox::Slot().AutoHeight()
		[
			SNew(SWrapBox).UseAllottedSize(true)
			+ SWrapBox::Slot()[Button(TEXT("START"), [this]()
			{
				FString Why;
				if (UOperatorSubsystem* Sub = Op())
				{
					Sub->StartScenario(EditScenario, &Why);
				}
			}, TEXT("Start this scenario (one running is stopped and its aircraft removed)"))]
			+ SWrapBox::Slot()[Button(TEXT("Stop"), [this]() { if (UOperatorSubsystem* Sub = Op()) { Sub->StopScenario(false); } }, TEXT("Stop following it; its aircraft go on as normal traffic"))]
			+ SWrapBox::Slot()[Button(TEXT("Stop and remove its aircraft"), [this]() { if (UOperatorSubsystem* Sub = Op()) { Sub->StopScenario(true); } })]
			+ SWrapBox::Slot()[Button(TEXT("Restart (F8)"), [this]() { FString Why; if (UOperatorSubsystem* Sub = Op(); Sub && !Sub->RestartScenario(&Why)) { Sub->Message(TEXT("Restart: ") + Why, true); } })]
			+ SWrapBox::Slot()[Button(TEXT("Defaults"), [this]()
			{
				if (UOperatorSubsystem* Sub = Op())
				{
					Sub->EditScenario(EditScenario) = ATCOperator::DefaultScenario(EditScenario);
					BuildScenarioEditor();
				}
			})]
		]
		+ SVerticalBox::Slot().AutoHeight()[Heading(TEXT("Running"))]
		+ SVerticalBox::Slot().AutoHeight()[SAssignNew(ScenarioStatus, STextBlock).Font(OperatorStyle::Font(10)).ColorAndOpacity(OperatorStyle::Text).AutoWrapText(true)]
		+ SVerticalBox::Slot().AutoHeight()[SAssignNew(FlightList, SVerticalBox)];
	BuildScenarioEditor();
	return Box;
}

void SOperatorPanel::BuildScenarioEditor()
{
	UOperatorSubsystem* Sub = Op();
	if (!Sub || !ScenarioEditor.IsValid())
	{
		return;
	}
	const EOperatorScenario Scenario = EditScenario;
	FOperatorScenarioConfig& Config = Sub->EditScenario(Scenario);
	TWeakObjectPtr<UOperatorSubsystem> Weak = Operator;
	auto Edit = [Weak, Scenario]() -> FOperatorScenarioConfig* { return Weak.IsValid() ? &Weak->EditScenario(Scenario) : nullptr; };
	TSharedPtr<STextBlock> TypeText, RunwayText, DensityText, WeatherText;
	const TArray<FString> Types = Sub->GetAircraftTypes();
	TSharedRef<SVerticalBox> Box = SNew(SVerticalBox)
		+ SVerticalBox::Slot().AutoHeight()[Heading(FString::Printf(TEXT("%d  %s"), int32(Scenario), ATCOperator::ScenarioName(Scenario)))]
		+ SVerticalBox::Slot().AutoHeight()[Row(TEXT("Aircraft type"), Selector(TypeText, [this, Edit, Types](int32 Step)
		{
			FOperatorScenarioConfig* Config = Edit();
			if (!Config || Types.Num() == 0)
			{
				return;
			}
			const int32 At = Types.IndexOfByKey(Config->AircraftType);
			Config->AircraftType = Types[(At + Step + Types.Num()) % Types.Num()];
			BuildScenarioEditor();
		}))]
		+ SVerticalBox::Slot().AutoHeight()[Row(TEXT("Airline / callsign"), SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().AutoWidth()[Field(TEXT("KLM"), Config.Airline, [Edit](const FString& Text) { if (FOperatorScenarioConfig* C = Edit()) { C->Airline = Text.ToUpper(); } }, 80.f)]
			+ SHorizontalBox::Slot().AutoWidth()[Field(TEXT("auto (KLM1234)"), Config.Callsign, [Edit](const FString& Text) { if (FOperatorScenarioConfig* C = Edit()) { C->Callsign = Text.ToUpper(); } }, 140.f)]
			+ SHorizontalBox::Slot().AutoWidth()[Field(TEXT("registration (auto)"), Config.Registration, [Edit](const FString& Text) { if (FOperatorScenarioConfig* C = Edit()) { C->Registration = Text.ToUpper(); } }, 150.f)])]
		+ SVerticalBox::Slot().AutoHeight()[Row(TEXT("Gate / stand"), SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().AutoWidth()[Field(TEXT("D57"), Config.Stand, [Edit](const FString& Text) { if (FOperatorScenarioConfig* C = Edit()) { C->Stand = Text.ToUpper(); } }, 90.f)]
			+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)[Label(TEXT("  the stand's own pushback and lead-in line are used"))])]
		+ SVerticalBox::Slot().AutoHeight()[Row(TEXT("Runway"), Selector(RunwayText, [this, Edit](int32 Step)
		{
			if (FOperatorScenarioConfig* Config = Edit())
			{
				const int32 At = FMath::Max(RunwayChoices().IndexOfByKey(Config->Runway.IsEmpty() ? FString(TEXT("(in use)")) : Config->Runway), 0);
				Config->Runway = RunwayChoice((At + Step + RunwayChoices().Num()) % RunwayChoices().Num());
				BuildScenarioEditor();
			}
		}))]
		+ SVerticalBox::Slot().AutoHeight()[Row(TEXT("Avoid taxiways"), Field(TEXT("e.g. A,B (planned routes keep off them)"), Config.AvoidTaxiways,
			[Edit](const FString& Text) { if (FOperatorScenarioConfig* C = Edit()) { C->AvoidTaxiways = Text.ToUpper(); } }, 300.f))]
		+ SVerticalBox::Slot().AutoHeight()[Row(TEXT("Start after"), Slider(TEXT("ScenarioDelay"), 0.f, 120.f, Config.StartDelaySeconds,
			[](float V) { return FString::Printf(TEXT("%.0f s"), V); }, [Edit](float V) { if (FOperatorScenarioConfig* C = Edit()) { C->StartDelaySeconds = FMath::RoundToFloat(V); } }))]
		+ SVerticalBox::Slot().AutoHeight()[Row(TEXT("Traffic density"), Selector(DensityText, [this, Edit](int32 Step)
		{
			if (FOperatorScenarioConfig* Config = Edit())
			{
				Config->Density = EOperatorDensity((int32(Config->Density) + Step + 5) % 5);
				BuildScenarioEditor();
			}
		}))]
		+ SVerticalBox::Slot().AutoHeight()[Row(TEXT("Clearances"), SNew(SCheckBox).IsFocusable(false).IsChecked(Config.bTraineeClearances ? ECheckBoxState::Checked : ECheckBoxState::Unchecked)
			.OnCheckStateChanged_Lambda([Edit](ECheckBoxState State) { if (FOperatorScenarioConfig* C = Edit()) { C->bTraineeClearances = State == ECheckBoxState::Checked; } })
			[Label(TEXT("by the trainee (AUTO off while it runs)"), OperatorStyle::Text)])]
		+ SVerticalBox::Slot().AutoHeight()[Row(TEXT("Weather at start"), SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().AutoWidth()[SNew(SCheckBox).IsFocusable(false).IsChecked(Config.bSetWeather ? ECheckBoxState::Checked : ECheckBoxState::Unchecked)
				.OnCheckStateChanged_Lambda([Edit](ECheckBoxState State) { if (FOperatorScenarioConfig* C = Edit()) { C->bSetWeather = State == ECheckBoxState::Checked; } })]
			+ SHorizontalBox::Slot().AutoWidth()[Selector(WeatherText, [this, Edit](int32 Step)
			{
				if (FOperatorScenarioConfig* Config = Edit())
				{
					Config->Weather = EOperatorWeather((int32(Config->Weather) + Step + 6) % 6);
					Config->bSetWeather = true;
					BuildScenarioEditor();
				}
			})])]
		+ SVerticalBox::Slot().AutoHeight()[Row(TEXT("Time at start"), SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)[SNew(SCheckBox).IsFocusable(false).IsChecked(Config.bSetTime ? ECheckBoxState::Checked : ECheckBoxState::Unchecked)
				.OnCheckStateChanged_Lambda([Edit](ECheckBoxState State) { if (FOperatorScenarioConfig* C = Edit()) { C->bSetTime = State == ECheckBoxState::Checked; } })]
			+ SHorizontalBox::Slot().FillWidth(1.f)[Slider(TEXT("ScenarioHour"), 0.f, 23.75f, Config.LocalHour,
				[](float V) { return FString::Printf(TEXT("%02d:%02d local"), int32(V), int32(FMath::Fmod(V, 1.f) * 60.f)); },
				[Edit](float V) { if (FOperatorScenarioConfig* C = Edit()) { C->LocalHour = FMath::RoundToFloat(V * 4.f) / 4.f; } })])];
	TypeText->SetText(FText::FromString(Config.AircraftType.IsEmpty() ? TEXT("(traffic picks)") : Config.AircraftType));
	RunwayText->SetText(FText::FromString(!Config.Runway.IsEmpty() ? Config.Runway
		: Config.Scenario == EOperatorScenario::RunwayCrossing ? TEXT("(auto: one that crosses)") : TEXT("(in use)")));
	DensityText->SetText(FText::FromString(ATCOperator::DensityName(Config.Density)));
	WeatherText->SetText(FText::FromString(ATCOperator::WeatherName(Config.Weather)));
	ScenarioEditor->SetContent(Box);
}

TSharedRef<SWidget> SOperatorPanel::MakeWeather()
{
	TSharedRef<SWrapBox> Presets = SNew(SWrapBox).UseAllottedSize(true);
	const TCHAR* Keys[6] = { TEXT("CTRL+1"), TEXT("CTRL+2"), TEXT("CTRL+3"), TEXT("CTRL+4"), TEXT("CTRL+5"), TEXT("") };
	for (int32 Index = 0; Index < 6; ++Index)
	{
		Presets->AddSlot()[Button(FString::Printf(TEXT("%s %s"), ATCOperator::WeatherName(EOperatorWeather(Index)), Keys[Index]), [this, Index]()
		{
			if (UOperatorSubsystem* Sub = Op())
			{
				Sub->ApplyWeatherPreset(EOperatorWeather(Index));
				EditWeather = Sub->GetWeatherSettings();
			}
		}, TEXT("Changes smoothly; no aircraft are reset"))];
	}
	auto Hour = [](float V) { return FString::Printf(TEXT("%02d:%02d local"), int32(V), int32(FMath::Fmod(V, 1.f) * 60.f)); };
	return SNew(SVerticalBox)
		+ SVerticalBox::Slot().AutoHeight()[SAssignNew(WeatherNow, STextBlock).Font(OperatorStyle::Font(10, true)).ColorAndOpacity(OperatorStyle::Text).AutoWrapText(true)]
		+ SVerticalBox::Slot().AutoHeight()[Heading(TEXT("Presets"))]
		+ SVerticalBox::Slot().AutoHeight()[Presets]
		+ SVerticalBox::Slot().AutoHeight()
		[
			SNew(SWrapBox).UseAllottedSize(true)
			+ SWrapBox::Slot()[Button(TEXT("Randomize weather & time  CTRL+R"), [this]() { if (UOperatorSubsystem* Sub = Op()) { Sub->RandomizeWeatherAndTime(); EditWeather = Sub->GetWeatherSettings(); } }, TEXT("Season-consistent; smooth"))]
			+ SWrapBox::Slot()[Button(TEXT("Day  CTRL+D"), [this]() { if (UOperatorSubsystem* Sub = Op()) { Sub->SetDay(); } })]
			+ SWrapBox::Slot()[Button(TEXT("Night  CTRL+N"), [this]() { if (UOperatorSubsystem* Sub = Op()) { Sub->SetNight(); } })]
		]
		+ SVerticalBox::Slot().AutoHeight()[Heading(TEXT("Set by hand (then Apply)"))]
		+ SVerticalBox::Slot().AutoHeight()[Row(TEXT("Time"), Slider(TEXT("Hour"), 0.f, 23.75f, EditWeather.LocalHour, Hour, [this](float V) { EditWeather.LocalHour = FMath::RoundToFloat(V * 4.f) / 4.f; }))]
		+ SVerticalBox::Slot().AutoHeight()[Row(TEXT("Month / season"), Slider(TEXT("Month"), 1.f, 12.f, float(EditWeather.Month),
			[](float V)
			{
				static const TCHAR* Months[12] = { TEXT("Jan"), TEXT("Feb"), TEXT("Mar"), TEXT("Apr"), TEXT("May"), TEXT("Jun"), TEXT("Jul"), TEXT("Aug"), TEXT("Sep"), TEXT("Oct"), TEXT("Nov"), TEXT("Dec") };
				const int32 M = FMath::Clamp(FMath::RoundToInt(V), 1, 12);
				return FString::Printf(TEXT("%s (%s)"), Months[M - 1], *ATCOperator::SeasonOf(M));
			},
			[this](float V) { EditWeather.Month = FMath::RoundToInt(V); }))]
		+ SVerticalBox::Slot().AutoHeight()[Row(TEXT("Wind from"), Slider(TEXT("WindDir"), 0.f, 350.f, EditWeather.WindFromDeg, [](float V) { return FString::Printf(TEXT("%03d deg"), FMath::RoundToInt(V / 10.f) * 10); },
			[this](float V) { EditWeather.WindFromDeg = FMath::RoundToFloat(V / 10.f) * 10.f; }))]
		+ SVerticalBox::Slot().AutoHeight()[Row(TEXT("Wind speed"), Slider(TEXT("WindKt"), 0.f, 45.f, EditWeather.WindKt, [](float V) { return FString::Printf(TEXT("%.0f kt"), V); },
			[this](float V) { EditWeather.WindKt = FMath::RoundToFloat(V); }))]
		+ SVerticalBox::Slot().AutoHeight()[Row(TEXT("Visibility"), Slider(TEXT("Vis"), 100.f, 15000.f, EditWeather.VisibilityM, [](float V) { return V >= 9999.f ? FString(TEXT("10 km+")) : FString::Printf(TEXT("%.0f m"), FMath::RoundToFloat(V / 50.f) * 50.f); },
			[this](float V) { EditWeather.VisibilityM = FMath::RoundToFloat(V / 50.f) * 50.f; }))]
		+ SVerticalBox::Slot().AutoHeight()[Row(TEXT("Clouds"), Slider(TEXT("Clouds"), 0.f, 1.f, EditWeather.Clouds, [](float V) { return FString::Printf(TEXT("%.0f %%"), V * 100.f); },
			[this](float V) { EditWeather.Clouds = V; }))]
		+ SVerticalBox::Slot().AutoHeight()[Row(TEXT("Rain / snow"), Slider(TEXT("Precip"), 0.f, 1.f, EditWeather.Precipitation, [](float V) { return FString::Printf(TEXT("%.0f %%"), V * 100.f); },
			[this](float V) { EditWeather.Precipitation = V; }))]
		+ SVerticalBox::Slot().AutoHeight()[Row(TEXT("Temperature"), Slider(TEXT("Temp"), -15.f, 35.f, EditWeather.TemperatureC, [](float V) { return FString::Printf(TEXT("%.0f C"), V); },
			[this](float V) { EditWeather.TemperatureC = FMath::RoundToFloat(V); }))]
		+ SVerticalBox::Slot().AutoHeight()
		[
			SNew(SWrapBox).UseAllottedSize(true)
			+ SWrapBox::Slot()[Button(TEXT("Apply weather"), [this]() { if (UOperatorSubsystem* Sub = Op()) { Sub->ApplyWeather(EditWeather, false); } }, TEXT("Wind, visibility, clouds, rain/snow (the preset decides rain or snow)"))]
			+ SWrapBox::Slot()[Button(TEXT("Apply weather + time"), [this]() { if (UOperatorSubsystem* Sub = Op()) { Sub->ApplyWeather(EditWeather, true); } })]
			+ SWrapBox::Slot()[Button(TEXT("Fields = now"), [this]()
			{
				if (UOperatorSubsystem* Sub = Op())
				{
					EditWeather = Sub->GetWeatherSettings();
					const TPair<const TCHAR*, float> Values[] = { {TEXT("Hour"), EditWeather.LocalHour}, {TEXT("Month"), float(EditWeather.Month)}, {TEXT("WindDir"), EditWeather.WindFromDeg},
						{TEXT("WindKt"), EditWeather.WindKt}, {TEXT("Vis"), EditWeather.VisibilityM}, {TEXT("Clouds"), EditWeather.Clouds}, {TEXT("Precip"), EditWeather.Precipitation}, {TEXT("Temp"), EditWeather.TemperatureC} };
					for (const TPair<const TCHAR*, float>& Value : Values)
					{
						if (const TSharedPtr<SSlider>* Found = Sliders.Find(Value.Key))
						{
							(*Found)->SetValue(Value.Value);
						}
					}
				}
			})]
		];
}

TSharedRef<SWidget> SOperatorPanel::MakeRunways()
{
	TSharedRef<SVerticalBox> Strips = SNew(SVerticalBox);
	for (const FString& Strip : UOperatorSubsystem::GetRunwayStrips())
	{
		TSharedPtr<STextBlock> Text, ButtonText;
		Strips->AddSlot().AutoHeight().Padding(FMargin(0.f, 2.f))
		[
			SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)[SNew(SBox).WidthOverride(90.f)[Label(Strip, OperatorStyle::Accent, 11, true)]]
			+ SHorizontalBox::Slot().AutoWidth()[Button(TEXT("Close"), [this, Strip]()
			{
				if (UOperatorSubsystem* Sub = Op())
				{
					Sub->SetRunwayClosed(Strip, !Sub->IsRunwayClosed(Strip));
				}
			}, TEXT("Closed: no line-up, takeoff or landing (committed landings and lined-up departures finish); crossings go on"), &ButtonText)]
			+ SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Center).Padding(FMargin(8.f, 0.f))[SAssignNew(Text, STextBlock).Font(OperatorStyle::Font(10)).ColorAndOpacity(OperatorStyle::Text).AutoWrapText(true)]
		];
		StripTexts.Add(Strip, Text);
		StripButtons.Add(Strip, ButtonText);
	}
	return SNew(SVerticalBox)
		+ SVerticalBox::Slot().AutoHeight()[SAssignNew(RunwaysNow, STextBlock).Font(OperatorStyle::Font(10, true)).ColorAndOpacity(OperatorStyle::Text).AutoWrapText(true)]
		+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.f, 4.f))[SAssignNew(RunwayStatus, STextBlock).Font(OperatorStyle::Font(9)).ColorAndOpacity(OperatorStyle::Text).AutoWrapText(true)]
		+ SVerticalBox::Slot().AutoHeight()[Heading(TEXT("Runway configuration"))]
		+ SVerticalBox::Slot().AutoHeight()[Label(TEXT("Training: Schiphol's preference table by wind, visibility and time of day, stable (Training peak: with the table's second runways). SHOWCASE (a demonstration): Rotation, the next combination every few minutes; By wind; Peak, land 18R + 18C, depart 24 + 18L. Demo 18R+36C: the dual-arrival demonstration, not a standard configuration. Aircraft already committed finish on their runway."))]
		+ SVerticalBox::Slot().AutoHeight()[SAssignNew(PresetBox, SWrapBox).UseAllottedSize(true)]
		+ SVerticalBox::Slot().AutoHeight()[Heading(TEXT("The six runways: use, occupancy, close / open"))]
		+ SVerticalBox::Slot().AutoHeight()[Strips];
}

TSharedRef<SWidget> SOperatorPanel::MakeTraffic()
{
	auto Do = [this](const TCHAR* Verb)
	{
		return [this, Verb]()
		{
			UOperatorSubsystem* Sub = Op();
			if (Sub && !Sub->GetSelected().IsNone())
			{
				Sub->Command(Sub->GetSelected(), Verb, Verb == FString(TEXT("runway")) ? RunwayChoice(CommandRunway) : FString());
			}
			else if (Sub)
			{
				Sub->Message(TEXT("Select an aircraft first (Aircraft info)"), true);
			}
		};
	};
	TSharedRef<SWrapBox> Density = SNew(SWrapBox).UseAllottedSize(true);
	for (int32 Index = 1; Index <= 4; ++Index)
	{
		Density->AddSlot()[Button(ATCOperator::DensityName(EOperatorDensity(Index)), [this, Index]()
		{
			FString Why;
			if (UOperatorSubsystem* Sub = Op())
			{
				Sub->SetDensity(EOperatorDensity(Index), &Why);
			}
		}, TEXT("Landings an hour and parked aircraft (only parked ones that stand still are removed)"))];
	}
	return SNew(SVerticalBox)
		+ SVerticalBox::Slot().AutoHeight()[SAssignNew(TrafficNow, STextBlock).Font(OperatorStyle::Font(10, true)).ColorAndOpacity(OperatorStyle::Text).AutoWrapText(true)]
		+ SVerticalBox::Slot().AutoHeight()[Heading(TEXT("Traffic"))]
		+ SVerticalBox::Slot().AutoHeight()[Row(TEXT("Landings an hour"), SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().FillWidth(1.f)[Slider(TEXT("Arrivals"), 0.f, 80.f, ArrivalsWanted, [](float V) { return FString::Printf(TEXT("%.0f / h"), V); }, [this](float V) { ArrivalsWanted = FMath::RoundToFloat(V); })]
			+ SHorizontalBox::Slot().AutoWidth()[Button(TEXT("Apply"), [this]() { if (UOperatorSubsystem* Sub = Op()) { Sub->SetArrivalsPerHour(ArrivalsWanted); } })])]
		+ SVerticalBox::Slot().AutoHeight()[Row(TEXT("Density"), Density)]
		+ SVerticalBox::Slot().AutoHeight()[Row(TEXT("Clearances"), SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().AutoWidth()[Button(TEXT("AUTO"), [this]()
			{
				ATrafficDirector* Director = Op() ? Op()->FindDirector() : nullptr;
				if (Director)
				{
					Director->SetAutoClearances(!Director->bAutoClearances);
					Op()->Message(Director->bAutoClearances ? TEXT("Clearances: AUTO (the simulated colleague)") : TEXT("Clearances: by the trainee"));
				}
			}, TEXT("AUTO: the simulated colleague gives the clearances; off: the trainee"), &AutoText)])]
		+ SVerticalBox::Slot().AutoHeight()[Heading(TEXT("Generate aircraft"))]
		+ SVerticalBox::Slot().AutoHeight()[Row(TEXT("Stand / type / airline"), SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().AutoWidth()[Field(TEXT("stand (free one)"), GenStand, [this](const FString& Text) { GenStand = Text.ToUpper(); }, 130.f)]
			+ SHorizontalBox::Slot().AutoWidth()[Field(TEXT("type"), GenType, [this](const FString& Text) { GenType = Text.ToUpper(); }, 80.f)]
			+ SHorizontalBox::Slot().AutoWidth()[Field(TEXT("airline"), GenAirline, [this](const FString& Text) { GenAirline = Text.ToUpper(); }, 80.f)])]
		+ SVerticalBox::Slot().AutoHeight()[Row(TEXT("Runway"), Selector(GenRunwayText, [this](int32 Step)
		{
			GenRunway = (GenRunway + Step + RunwayChoices().Num()) % RunwayChoices().Num();
			GenRunwayText->SetText(FText::FromString(RunwayChoices()[GenRunway]));
		}))]
		+ SVerticalBox::Slot().AutoHeight()
		[
			SNew(SWrapBox).UseAllottedSize(true)
			+ SWrapBox::Slot()[Button(TEXT("Arrival now (on final)"), [this]() { if (UOperatorSubsystem* Sub = Op()) { Sub->GenerateArrival(GenStand, RunwayChoice(GenRunway), GenType, GenAirline); } })]
			+ SWrapBox::Slot()[Button(TEXT("Departure (parked, pushes in 30 s)"), [this]() { if (UOperatorSubsystem* Sub = Op()) { Sub->GenerateDeparture(GenStand, RunwayChoice(GenRunway), GenType, GenAirline); } })]
		]
		+ SVerticalBox::Slot().AutoHeight()[Heading(TEXT("Selected aircraft"))]
		+ SVerticalBox::Slot().AutoHeight()[SAssignNew(SelectedText, STextBlock).Font(OperatorStyle::Font(10, true)).ColorAndOpacity(OperatorStyle::Accent)]
		+ SVerticalBox::Slot().AutoHeight()
		[
			SNew(SWrapBox).UseAllottedSize(true)
			+ SWrapBox::Slot()[Button(TEXT("Pushback"), Do(TEXT("pushback")), TEXT("Checks the swept area first"))]
			+ SWrapBox::Slot()[Button(TEXT("Give clearance"), Do(TEXT("clear")), TEXT("The clearance it waits for: push, taxi, cross, line up, takeoff, land"))]
			+ SWrapBox::Slot()[Button(TEXT("HOLD (pause)"), Do(TEXT("hold")), TEXT("Stops it where it is (tower STOP)"))]
			+ SWrapBox::Slot()[Button(TEXT("Continue"), Do(TEXT("continue")))]
			+ SWrapBox::Slot()[Button(TEXT("Takeoff"), Do(TEXT("takeoff")))]
			+ SWrapBox::Slot()[Button(TEXT("Land"), Do(TEXT("land")))]
			+ SWrapBox::Slot()[Button(TEXT("Go around"), Do(TEXT("goaround")))]
			+ SWrapBox::Slot()[Button(TEXT("Tow to hangar"), Do(TEXT("tow")))]
			+ SWrapBox::Slot()[Button(TEXT("Remove"), Do(TEXT("remove")))]
		]
		+ SVerticalBox::Slot().AutoHeight()[Row(TEXT("Departure runway"), SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().AutoWidth()[Selector(CommandRunwayText, [this](int32 Step)
			{
				CommandRunway = FMath::Max(1, (CommandRunway + Step + RunwayChoices().Num()) % RunwayChoices().Num());
				CommandRunwayText->SetText(FText::FromString(RunwayChoices()[CommandRunway]));
			})]
			+ SHorizontalBox::Slot().AutoWidth()[Button(TEXT("Set"), Do(TEXT("runway")), TEXT("Its departure runway (before its pushback)"))])];
}

TSharedRef<SWidget> SOperatorPanel::MakeInfo()
{
	return SNew(SVerticalBox)
		+ SVerticalBox::Slot().AutoHeight()[Row(TEXT("Search / filter"), SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().AutoWidth()[Field(TEXT("callsign, type, stand..."), Search, [this](const FString& Text) { Search = Text.ToUpper(); RefreshSection(); }, 220.f)]
			+ SHorizontalBox::Slot().AutoWidth()[Selector(FilterText, [this](int32 Step) { Filter = (Filter + Step + 7) % 7; RefreshSection(); })])]
		+ SVerticalBox::Slot().AutoHeight()
		[
			SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().FillWidth(0.55f)[SNew(SBox).MaxDesiredHeight(560.f)[SNew(SScrollBox) + SScrollBox::Slot()[SAssignNew(AircraftList, SVerticalBox)]]]
			+ SHorizontalBox::Slot().FillWidth(0.45f).Padding(FMargin(10.f, 0.f, 0.f, 0.f))
			[
				SNew(SVerticalBox)
				+ SVerticalBox::Slot().AutoHeight()[SAssignNew(DetailsText, STextBlock).Font(OperatorStyle::Font(10)).ColorAndOpacity(OperatorStyle::Text).AutoWrapText(true)]
				+ SVerticalBox::Slot().AutoHeight()
				[
					SNew(SWrapBox).UseAllottedSize(true)
					+ SWrapBox::Slot()[Button(TEXT("Mark in VR"), [this]() { if (UOperatorSubsystem* Sub = Op()) { Sub->SetHighlight(true); } }, TEXT("A yellow marker over it, for the trainee"))]
					+ SWrapBox::Slot()[Button(TEXT("Turn trainee's view to it"), [this]()
					{
						UOperatorSubsystem* Sub = Op();
						if (Sub && !Sub->GetSelected().IsNone() && GEngine)
						{
							GEngine->Exec(Sub->GetWorld(), *FString::Printf(TEXT("ATC.LookAt %s"), *Sub->GetSelected().ToString()));
						}
					})]
					+ SWrapBox::Slot()[Button(TEXT("Deselect"), [this]() { if (UOperatorSubsystem* Sub = Op()) { Sub->Select(NAME_None); } })]
				]
			]
		];
}

TSharedRef<SWidget> SOperatorPanel::MakeEvents()
{
	TSharedRef<SVerticalBox> Box = SNew(SVerticalBox)
		+ SVerticalBox::Slot().AutoHeight()[Label(TEXT("Target: a callsign (else the selected or a fitting aircraft), a runway (closure) or taxiways (alternative route). Seconds: empty = the event's own time. Everything is undone at its end; no aircraft is held on a runway."))];
	for (int32 Index = 0; Index < UOperatorSubsystem::NumEvents; ++Index)
	{
		const EOperatorEvent Event = EOperatorEvent(Index);
		Box->AddSlot().AutoHeight().Padding(FMargin(0.f, 4.f))
		[
			SNew(SVerticalBox)
			+ SVerticalBox::Slot().AutoHeight()
			[
				SNew(SHorizontalBox)
				+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)[SNew(SBox).WidthOverride(210.f)[Label(ATCOperator::EventName(Event), OperatorStyle::Accent, 10, true)]]
				+ SHorizontalBox::Slot().AutoWidth()[Field(TEXT("target"), FString(), [this, Index](const FString& Text) { EventTargets[Index] = Text; }, 120.f)]
				+ SHorizontalBox::Slot().AutoWidth()[Field(TEXT("seconds"), FString(), [this, Index](const FString& Text) { EventSeconds[Index] = Text; }, 85.f)]
				+ SHorizontalBox::Slot().AutoWidth()[Button(TEXT("Start"), [this, Index]()
				{
					if (UOperatorSubsystem* Sub = Op())
					{
						Sub->StartEvent(EOperatorEvent(Index), EventTargets[Index], EventSeconds[Index].IsEmpty() ? -1.f : FCString::Atof(*EventSeconds[Index]));
					}
				})]
				+ SHorizontalBox::Slot().AutoWidth()[Button(TEXT("Stop"), [this, Index]() { if (UOperatorSubsystem* Sub = Op()) { Sub->StopEvent(EOperatorEvent(Index)); } })]
				+ SHorizontalBox::Slot().AutoWidth()[Button(TEXT("Repeat"), [this, Index]() { if (UOperatorSubsystem* Sub = Op()) { Sub->RepeatEvent(EOperatorEvent(Index)); } })]
			]
			+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(210.f, 0.f, 0.f, 0.f))[SAssignNew(EventTexts[Index], STextBlock).Font(OperatorStyle::Font(9)).ColorAndOpacity(OperatorStyle::Dim).AutoWrapText(true)]
		];
	}
	Box->AddSlot().AutoHeight()[Button(TEXT("Reset all events"), [this]() { if (UOperatorSubsystem* Sub = Op()) { Sub->ResetEvents(); } })];
	return Box;
}

TSharedRef<SWidget> SOperatorPanel::MakeEggs()
{
	EggButtons.SetNum(3);
	return SNew(SVerticalBox)
		+ SVerticalBox::Slot().AutoHeight()[SAssignNew(EggText, STextBlock).Font(OperatorStyle::Font(10, true)).ColorAndOpacity(OperatorStyle::Text).AutoWrapText(true)]
		+ SVerticalBox::Slot().AutoHeight()
		[
			SNew(SWrapBox).UseAllottedSize(true)
			+ SWrapBox::Slot()[Button(TEXT("F-16 diamond flyby  ALT+1"), [this]() { FString Why; if (UOperatorSubsystem* Sub = Op(); Sub && !Sub->TriggerEasterEgg(0, &Why)) { Sub->Message(TEXT("Easter egg: ") + Why, true); } }, FString(), nullptr, &EggButtons[0])]
			+ SWrapBox::Slot()[Button(TEXT("Pigeon on the tower camera  ALT+2"), [this]() { FString Why; if (UOperatorSubsystem* Sub = Op(); Sub && !Sub->TriggerEasterEgg(1, &Why)) { Sub->Message(TEXT("Easter egg: ") + Why, true); } }, FString(), nullptr, &EggButtons[1])]
			+ SWrapBox::Slot()[Button(TEXT("Random  ALT+3"), [this]() { FString Why; if (UOperatorSubsystem* Sub = Op(); Sub && !Sub->TriggerEasterEgg(2, &Why)) { Sub->Message(TEXT("Easter egg: ") + Why, true); } }, FString(), nullptr, &EggButtons[2])]
		]
		+ SVerticalBox::Slot().AutoHeight()[Button(TEXT("Training / Free mode  F9"), [this]()
		{
			if (UOperatorSubsystem* Sub = Op())
			{
				Sub->SetMode(Sub->GetMode() == EOperatorMode::Training ? EOperatorMode::Free : EOperatorMode::Training);
			}
		})];
}

TSharedRef<SWidget> SOperatorPanel::MakeVR()
{
	return SNew(SVerticalBox)
		+ SVerticalBox::Slot().AutoHeight()[Label(TEXT("Tools for the trainee in the headset. They see the binoculars, the marker and the labels; this panel is never in the headset."))]
		+ SVerticalBox::Slot().AutoHeight()[SAssignNew(VRText, STextBlock).Font(OperatorStyle::Font(10, true)).ColorAndOpacity(OperatorStyle::Text).AutoWrapText(true)]
		+ SVerticalBox::Slot().AutoHeight()[Row(TEXT("Binoculars"), SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().AutoWidth()[Button(TEXT("On / off"), [this]() { if (UOperatorSubsystem* Sub = Op()) { Sub->SetBinoculars(!Sub->AreBinocularsOn(), Zoom); } })]
			+ SHorizontalBox::Slot().FillWidth(1.f)[Slider(TEXT("Zoom"), 2.f, 20.f, Zoom, [](float V) { return FString::Printf(TEXT("%.0fx"), V); }, [this](float V)
			{
				Zoom = FMath::RoundToFloat(V);
				if (UOperatorSubsystem* Sub = Op(); Sub && Sub->AreBinocularsOn())
				{
					Sub->SetBinoculars(true, Zoom);
				}
			})])]
		+ SVerticalBox::Slot().AutoHeight()[Row(TEXT("Eye height"), SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().AutoWidth()[Button(TEXT("-1 m"), [this]() { if (UOperatorSubsystem* Sub = Op()) { Sub->AdjustViewHeight(-1.f); } })]
			+ SHorizontalBox::Slot().AutoWidth()[Button(TEXT("-0.25 m"), [this]() { if (UOperatorSubsystem* Sub = Op()) { Sub->AdjustViewHeight(-0.25f); } })]
			+ SHorizontalBox::Slot().AutoWidth()[Button(TEXT("+0.25 m"), [this]() { if (UOperatorSubsystem* Sub = Op()) { Sub->AdjustViewHeight(0.25f); } })]
			+ SHorizontalBox::Slot().AutoWidth()[Button(TEXT("+1 m"), [this]() { if (UOperatorSubsystem* Sub = Op()) { Sub->AdjustViewHeight(1.f); } })])]
		+ SVerticalBox::Slot().AutoHeight()[Row(TEXT("Show"), SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().AutoWidth()[Button(TEXT("Marker on selected"), [this]() { if (UOperatorSubsystem* Sub = Op()) { Sub->SetHighlight(!Sub->IsHighlightOn()); } })]
			+ SHorizontalBox::Slot().AutoWidth()[Button(TEXT("Callsign labels"), [this]() { if (UOperatorSubsystem* Sub = Op()) { Sub->SetLabels(!Sub->AreLabelsOn()); } })])]
		+ SVerticalBox::Slot().AutoHeight()[Button(TEXT("Reset view (start position, recentre headset)"), [this]() { if (UOperatorSubsystem* Sub = Op()) { Sub->ResetView(); } })];
}

TSharedRef<SWidget> SOperatorPanel::MakeSave()
{
	TSharedRef<SVerticalBox> Keys = SNew(SVerticalBox);
	if (const UOperatorSubsystem* Sub = Op())
	{
		for (const FOperatorKeyBinding& Binding : Sub->GetBindings())
		{
			Keys->AddSlot().AutoHeight()
			[
				SNew(SHorizontalBox)
				+ SHorizontalBox::Slot().AutoWidth()[SNew(SBox).WidthOverride(110.f)[Label(Binding.ToText(), OperatorStyle::Accent)]]
				+ SHorizontalBox::Slot().AutoWidth()[Label(ATCOperator::ActionName(Binding.Action), OperatorStyle::Text)]
			];
		}
		Keys->AddSlot().AutoHeight()[Label(TEXT("In the scenario menu (F2): 1-8 start a scenario. Keys: Project Settings > Plugins > ATC Operator (DefaultGame.ini)."))];
		for (const FString& Conflict : Sub->GetKeyConflicts())
		{
			Keys->AddSlot().AutoHeight()[Label(TEXT("CONFLICT: ") + Conflict, OperatorStyle::Warning)];
		}
	}
	return SNew(SVerticalBox)
		+ SVerticalBox::Slot().AutoHeight()[Heading(TEXT("Save / load an exercise (F11: quick save)"))]
		+ SVerticalBox::Slot().AutoHeight()[Row(TEXT("Name"), SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().AutoWidth()[Field(TEXT("name"), SaveName, [this](const FString& Text) { SaveName = Text; }, 200.f)]
			+ SHorizontalBox::Slot().AutoWidth()[Button(TEXT("Save"), [this]() { FString Why; if (UOperatorSubsystem* Sub = Op(); Sub && !Sub->SaveScenario(SaveName, &Why)) { Sub->Message(TEXT("Save: ") + Why, true); } RefreshSection(); })])]
		+ SVerticalBox::Slot().AutoHeight()[SAssignNew(SaveList, SVerticalBox)]
		+ SVerticalBox::Slot().AutoHeight()[Heading(TEXT("Session"))]
		+ SVerticalBox::Slot().AutoHeight()[SAssignNew(SettingsText, STextBlock).Font(OperatorStyle::Font(10)).ColorAndOpacity(OperatorStyle::Text).AutoWrapText(true)]
		+ SVerticalBox::Slot().AutoHeight()
		[
			SNew(SWrapBox).UseAllottedSize(true)
			+ SWrapBox::Slot()[Button(TEXT("Pause / resume  F7"), [this]() { if (UOperatorSubsystem* Sub = Op()) { Sub->SetPaused(!Sub->IsPaused()); } })]
			+ SWrapBox::Slot()[Button(TEXT("Training / Free  F9"), [this]() { if (UOperatorSubsystem* Sub = Op()) { Sub->SetMode(Sub->GetMode() == EOperatorMode::Training ? EOperatorMode::Free : EOperatorMode::Training); } })]
			+ SWrapBox::Slot()[Button(TEXT("Debug info  F10"), [this]() { if (UOperatorSubsystem* Sub = Op()) { Sub->SetDebug(!Sub->IsDebugShown()); } })]
		]
		+ SVerticalBox::Slot().AutoHeight()[Heading(TEXT("Keys"))]
		+ SVerticalBox::Slot().AutoHeight()[Keys];
}

// --- Refresh ---

void SOperatorPanel::Refresh()
{
	UOperatorSubsystem* Sub = Op();
	if (!Sub || !StatusText.IsValid())
	{
		return;
	}
	const FOperatorStatus& Status = Sub->GetStatus();
	const int32 Seconds = int32(Status.DurationSeconds);
	StatusLine = FString::Printf(TEXT("%s%s  |  SCENARIO %s %s  %s  %.0f%%  %02d:%02d\n%s  |  %s\n%s  |  %d aircraft, %d vehicles%s"),
		Status.bPaused ? TEXT("PAUSED  |  ") : TEXT(""), Status.Mode == EOperatorMode::Training ? TEXT("TRAINING") : TEXT("FREE"),
		*Status.Scenario, *Status.ScenarioState, *Status.Procedure, Status.Progress * 100.f, Seconds / 60, Seconds % 60,
		*Status.Time, *Status.Weather, *Status.Runways, Status.Aircraft, Status.Vehicles,
		Status.Events.Num() > 0 ? *(TEXT("\nEvents: ") + FString::Join(Status.Events, TEXT("; "))) : TEXT(""));
	if (!Status.Performance.IsEmpty())
	{
		StatusLine += TEXT("\n") + Status.Performance;
	}
	StatusText->SetText(FText::FromString(StatusLine));
	StatusText->SetColorAndOpacity(Status.bPaused ? OperatorStyle::Warning : OperatorStyle::Text);
	const TArray<FString>& Messages = Sub->GetMessages();
	TArray<FString> Last;
	for (int32 Index = FMath::Max(0, Messages.Num() - 6); Index < Messages.Num(); ++Index)
	{
		Last.Add(Messages[Index]);
	}
	MessagesText->SetText(FText::FromString(FString::Join(Last, TEXT("\n"))));
	DebugText->SetVisibility(Sub->IsDebugShown() ? EVisibility::Visible : EVisibility::Collapsed);
	if (Sub->IsDebugShown())
	{
		DebugText->SetText(FText::FromString(FString::Join(Sub->GetDebugLines(), TEXT("\n"))));
	}
	RefreshSection();
}

void SOperatorPanel::RefreshSection()
{
	UOperatorSubsystem* Sub = Op();
	if (!Sub)
	{
		return;
	}
	const FOperatorStatus& Status = Sub->GetStatus();
	switch (Shown)
	{
	case 0:
	{
		if (Sub->GetActiveScenario() != SeenActive)
		{
			SeenActive = Sub->GetActiveScenario();
			if (SeenActive != EOperatorScenario::None && SeenActive != EditScenario)
			{
				EditScenario = SeenActive;
				BuildScenarioEditor();
			}
		}
		for (int32 Index = 0; Index < ScenarioTabTexts.Num(); ++Index)
		{
			const EOperatorScenario Scenario = EOperatorScenario(Index + 1);
			ScenarioTabTexts[Index]->SetColorAndOpacity(Sub->GetActiveScenario() == Scenario ? OperatorStyle::Good : EditScenario == Scenario ? OperatorStyle::Accent : OperatorStyle::Text);
		}
		ScenarioStatus->SetText(FText::FromString(Sub->GetActiveScenario() == EOperatorScenario::None ? FString(TEXT("No scenario running."))
			: FString::Printf(TEXT("%s: %s, %.0f%% - %s%s"), *Status.Scenario, *Status.ScenarioState, Status.Progress * 100.f, *Status.Procedure,
				Sub->IsScenarioMenuOpen() ? TEXT("   [scenario menu open: 1-8]") : TEXT(""))));
		FlightList->ClearChildren();
		for (const FName Callsign : Sub->GetScenarioAircraft())
		{
			FOperatorAircraftInfo Info;
			const bool bThere = Sub->FindAircraftInfo(Callsign, Info);
			FlightList->AddSlot().AutoHeight()[Label(FString::Printf(TEXT("%s  %s  %s  %s"), *Callsign.ToString(), bThere ? *Info.Type : TEXT("(gone)"), bThere ? *Info.Phase : TEXT(""),
				bThere ? *Info.Clearance : TEXT("")), OperatorStyle::Text)];
		}
		break;
	}
	case 1:
		WeatherNow->SetText(FText::FromString(FString::Printf(TEXT("Now: %s\nTime: %s"), *Sub->DescribeWeather(), *Sub->DescribeTime())));
		break;
	case 2:
	{
		RunwaysNow->SetText(FText::FromString(FString::Printf(TEXT("In use: %s   (preset: %s)"), *Sub->DescribeRunways(), *Sub->GetRunwayPreset())));
		bool bRunwayWarning = false;
		RunwayStatus->SetText(FText::FromString(Sub->DescribeRunwayStatus(&bRunwayWarning)));
		RunwayStatus->SetColorAndOpacity(bRunwayWarning ? OperatorStyle::Warning : OperatorStyle::Text);
		if (PresetBox.IsValid() && PresetBox->GetChildren()->Num() == 0)
		{
			for (const FString& Preset : Sub->GetRunwayPresets())
			{
				PresetBox->AddSlot()[Button(Preset, [this, Preset]() { if (UOperatorSubsystem* Later = Op()) { Later->ApplyRunwayPreset(Preset); } }, Sub->CheckRunwayPreset(Preset))];
			}
		}
		for (const FString& Strip : UOperatorSubsystem::GetRunwayStrips())
		{
			const bool bClosed = Sub->IsRunwayClosed(Strip);
			StripTexts[Strip]->SetText(FText::FromString(Sub->DescribeRunway(Strip)));
			StripTexts[Strip]->SetColorAndOpacity(bClosed ? OperatorStyle::Warning : OperatorStyle::Text);
			StripButtons[Strip]->SetText(FText::FromString(bClosed ? TEXT("Open") : TEXT("Close")));
		}
		break;
	}
	case 3:
	{
		const ATrafficDirector* Director = Sub->FindDirector();
		TrafficNow->SetText(FText::FromString(FString::Printf(TEXT("%d aircraft, %.0f landings an hour, %s"), Status.Aircraft, Sub->GetArrivalsPerHour(), *Status.Runways)));
		AutoText->SetText(FText::FromString(Director && Director->bAutoClearances ? TEXT("AUTO: on") : TEXT("AUTO: off (trainee)")));
		FOperatorAircraftInfo Info;
		SelectedText->SetText(FText::FromString(Sub->FindAircraftInfo(Sub->GetSelected(), Info)
			? FString::Printf(TEXT("%s  %s  %s  %s %s"), *Info.Callsign.ToString(), *Info.Type, *Info.Phase, *Info.Clearance, Info.bHeld ? TEXT("HELD") : TEXT(""))
			: FString(TEXT("None: pick one under Aircraft info"))));
		GenRunwayText->SetText(FText::FromString(RunwayChoices()[GenRunway]));
		CommandRunwayText->SetText(FText::FromString(RunwayChoices()[CommandRunway]));
		break;
	}
	case 4:
	{
		static const TCHAR* Filters[7] = { TEXT("All"), TEXT("On the ground"), TEXT("In the air"), TEXT("Arrivals"), TEXT("Departures"), TEXT("Held"), TEXT("Scenario") };
		FilterText->SetText(FText::FromString(Filters[Filter]));
		AircraftList->ClearChildren();
		int32 Count = 0;
		for (const FOperatorAircraftInfo& Info : Sub->GetAircraft())
		{
			const bool bAir = Info.Phase == TEXT("Takeoff") || Info.Phase == TEXT("Final");
			const bool bKeep = Filter == 0 || (Filter == 1 && !bAir) || (Filter == 2 && bAir) || (Filter == 3 && Info.bArrival) || (Filter == 4 && !Info.bArrival)
				|| (Filter == 5 && Info.bHeld) || (Filter == 6 && Info.bScenario);
			const FString Line = FString::Printf(TEXT("%-9s %-5s %-12s %-5s %-4s %3.0f kt%s"), *Info.Callsign.ToString(), *Info.Type, *Info.Phase, *Info.Stand, *Info.Runway, Info.SpeedKt,
				Info.bHeld ? TEXT("  HELD") : TEXT(""));
			if (!bKeep || (!Search.IsEmpty() && !Line.ToUpper().Contains(Search)) || Count >= 80)
			{
				continue;
			}
			++Count;
			const FName Callsign = Info.Callsign;
			TSharedPtr<STextBlock> Text;
			AircraftList->AddSlot().AutoHeight()[Button(Line, [this, Callsign]() { if (UOperatorSubsystem* Later = Op()) { Later->Select(Callsign); } }, FString(), &Text)];
			Text->SetFont(FCoreStyle::GetDefaultFontStyle("Mono", 9));
			Text->SetColorAndOpacity(Callsign == Sub->GetSelected() ? OperatorStyle::Accent : Info.bScenario ? OperatorStyle::Good : OperatorStyle::Text);
		}
		FOperatorAircraftInfo Info;
		DetailsText->SetText(FText::FromString(Sub->FindAircraftInfo(Sub->GetSelected(), Info)
			? FString::Printf(TEXT("%s  (%s)\nType: %s %s\nAirline: %s   %s\nPhase: %s\nState: %s\nStand: %s   Runway: %s\nRoute: %s%s\nWaiting for: %s\nSpeed %.0f kt, height %.0f ft, heading %03.0f\nPosition: %.0f, %.0f m%s%s"),
				*Info.Callsign.ToString(), *Info.Registration, *Info.Type, *Info.TypeName, *Info.Airline, *Info.Flight, *Info.Phase, *Info.State, *Info.Stand, *Info.Runway, *Info.Route,
				Info.Crossings.IsEmpty() ? TEXT("") : *(TEXT(" (crosses ") + Info.Crossings + TEXT(")")), Info.Clearance.IsEmpty() ? TEXT("-") : *Info.Clearance, Info.SpeedKt, Info.AltitudeFt, Info.HeadingDeg, Info.Location.X / 100.0, Info.Location.Y / 100.0,
				Info.bHeld ? TEXT("\nHELD by the tower") : TEXT(""), Info.bScenario ? TEXT("\nScenario aircraft") : TEXT(""))
			: FString::Printf(TEXT("%d aircraft. Click one for its details."), Sub->GetAircraft().Num())));
		break;
	}
	case 5:
		for (int32 Index = 0; Index < UOperatorSubsystem::NumEvents; ++Index)
		{
			const bool bOn = Sub->IsEventActive(EOperatorEvent(Index));
			EventTexts[Index]->SetText(FText::FromString(Sub->DescribeEvent(EOperatorEvent(Index))));
			EventTexts[Index]->SetColorAndOpacity(bOn ? OperatorStyle::Accent : OperatorStyle::Dim);
		}
		break;
	case 6:
	{
		const bool bTraining = Sub->GetMode() == EOperatorMode::Training;
		EggText->SetText(FText::FromString(bTraining ? TEXT("TRAINING mode: easter eggs are off (F9 switches to Free mode).")
			: Sub->IsEasterEggBusy() ? TEXT("FREE mode: one is going on now.") : TEXT("FREE mode: easter eggs on. One at a time.")));
		EggText->SetColorAndOpacity(bTraining ? OperatorStyle::Warning : OperatorStyle::Good);
		for (const TSharedPtr<SButton>& Egg : EggButtons)
		{
			if (Egg.IsValid())
			{
				Egg->SetEnabled(!bTraining);
			}
		}
		break;
	}
	case 7:
		VRText->SetText(FText::FromString(FString::Printf(TEXT("Binoculars %s (%.0fx), eye height %+.2f m, marker %s%s, labels %s"),
			Sub->AreBinocularsOn() ? TEXT("ON") : TEXT("off"), Sub->GetBinocularZoom(), Sub->GetViewHeightOffsetM(), Sub->IsHighlightOn() ? TEXT("on") : TEXT("off"),
			Sub->GetSelected().IsNone() ? TEXT(" (nothing selected)") : *(TEXT(" (") + Sub->GetSelected().ToString() + TEXT(")")), Sub->AreLabelsOn() ? TEXT("on") : TEXT("off"))));
		break;
	case 8:
	{
		SaveList->ClearChildren();
		for (const FString& Name : Sub->GetSavedScenarios())
		{
			SaveList->AddSlot().AutoHeight()
			[
				SNew(SHorizontalBox)
				+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)[SNew(SBox).WidthOverride(200.f)[Label(Name, OperatorStyle::Text)]]
				+ SHorizontalBox::Slot().AutoWidth()[Button(TEXT("Load"), [this, Name]() { if (UOperatorSubsystem* Later = Op()) { Later->LoadScenario(Name, false); } })]
				+ SHorizontalBox::Slot().AutoWidth()[Button(TEXT("Load and start"), [this, Name]() { if (UOperatorSubsystem* Later = Op()) { Later->LoadScenario(Name, true); } })]
			];
		}
		const IConsoleVariable* Window = IConsoleManager::Get().FindConsoleVariable(TEXT("atc.OperatorWindow"));
		SettingsText->SetText(FText::FromString(FString::Printf(TEXT("Mode %s, %s, panel %s (atc.OperatorWindow %d), debug %s"),
			Sub->GetMode() == EOperatorMode::Training ? TEXT("Training") : TEXT("Free"), Sub->IsPaused() ? TEXT("PAUSED") : TEXT("running"),
			Sub->IsInOwnWindow() ? TEXT("in its own window") : TEXT("over the game view"), Window ? Window->GetInt() : 1, Sub->IsDebugShown() ? TEXT("on") : TEXT("off"))));
		break;
	}
	default:
		break;
	}
}

// --- UMG ---

TSharedRef<SWidget> UOperatorPanelHost::RebuildWidget()
{
	Panel = SNew(SOperatorPanel).Operator(Operator);
	Panel->ShowSection(PendingSection);
	return Panel.ToSharedRef();
}

void UOperatorPanelHost::ReleaseSlateResources(bool bReleaseChildren)
{
	Super::ReleaseSlateResources(bReleaseChildren);
	Panel.Reset();
}

bool UOperatorPanel::Initialize()
{
	const bool bOk = Super::Initialize();
	if (WidgetTree && !WidgetTree->RootWidget)
	{
		Host = WidgetTree->ConstructWidget<UOperatorPanelHost>(UOperatorPanelHost::StaticClass(), TEXT("Host"));
		// Only the panel itself takes the mouse; the rest of the game view stays the game's
		Host->SetVisibility(ESlateVisibility::SelfHitTestInvisible);
		WidgetTree->RootWidget = Host;
	}
	return bOk;
}

void UOperatorPanel::SetOperator(UOperatorSubsystem* InOperator)
{
	Operator = InOperator;
	if (Host)
	{
		Host->Operator = InOperator;
	}
}

void UOperatorPanel::ShowSection(int32 Section)
{
	PendingSection = Section;
	if (Host)
	{
		Host->PendingSection = Section;
	}
	if (Host && Host->Panel.IsValid())
	{
		Host->Panel->ShowSection(Section);
	}
}

void UOperatorPanel::Refresh()
{
	if (Host && Host->Panel.IsValid())
	{
		Host->Panel->Refresh();
	}
}

FString UOperatorPanel::GetStatusText() const
{
	return Host && Host->Panel.IsValid() ? Host->Panel->GetStatusText() : FString();
}
