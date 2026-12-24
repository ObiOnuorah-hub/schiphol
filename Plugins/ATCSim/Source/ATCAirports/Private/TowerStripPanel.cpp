#include "TowerStripPanel.h"
#include "ATCScreenText.h"
#include "ATCAircraft.h"
#include "ATCUnits.h"
#include "AircraftIdentityComponent.h"
#include "AircraftMovementComponent.h"
#include "AircraftTypeData.h"
#include "EngineUtils.h"
#include "MotionControllerComponent.h"
#include "PushbackControllerComponent.h"
#include "RadioSubsystem.h"
#include "TaxiControllerComponent.h"
#include "TaxiRoute.h"
#include "TimeOfDaySubsystem.h"
#include "TrafficDirector.h"
#include "TrafficSubsystem.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Components/TextRenderComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/Texture2D.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "HAL/IConsoleManager.h"
#include "TimerManager.h"
#include "UObject/ConstructorHelpers.h"

namespace
{
	TAutoConsoleVariable<float> CVarStripPanelDay(TEXT("atc.StripPanelDay"), 0.4f,
		TEXT("Brightness of the tower strip panel in full daylight (1 = as at night). By day the local exposure lifts the dim cab, which made the panel white (audit B13)"));

	const FColor PanelColor(8, 10, 12);
	const FColor EmptyColor(20, 20, 22);
	const FColor DepartureColor(18, 42, 92);
	const FColor ArrivalColor(92, 66, 12);
	const FColor StopColor(190, 25, 25);
	const FColor GoColor(20, 150, 50);
	const FColor ClearColor(0, 130, 150);
	const FColor AutoOffColor(90, 90, 100);
	const FColor TextColor(235, 235, 235);
	const FColor HeldTextColor(255, 95, 95);
	const FColor TitleColor(120, 255, 140);

	bool InPushback(const AATCAircraft* Aircraft)
	{
		const EPushbackState State = Aircraft->PushbackController->GetState();
		return State != EPushbackState::Parked && State != EPushbackState::Completed;
	}

	/** Who gets a strip: on final, waiting for a clearance, moving on the ground, or stopped from the tower. */
	bool OnStrips(const AATCAircraft* Aircraft)
	{
		return Aircraft && !Aircraft->IsGoingAround() && !Aircraft->IsTakingOff() && (Aircraft->IsTowerHeld() || Aircraft->CanBeHeldFromTower()
			|| Aircraft->IsLanding() || ATrafficDirector::PendingClearance(Aircraft) != EATCClearance::None);
	}

	/** Who goes first when there are more than strips: a clearance to give, then held, then the others. */
	int32 Rank(const AATCAircraft* Aircraft)
	{
		return ATrafficDirector::PendingClearance(Aircraft) != EATCClearance::None ? 0 : Aircraft->IsTowerHeld() ? 1 : 2;
	}

	TArray<AATCAircraft*> StripAircraft(UWorld* World)
	{
		TArray<AATCAircraft*> Found;
		if (const UTrafficSubsystem* Traffic = World ? World->GetSubsystem<UTrafficSubsystem>() : nullptr)
		{
			for (AActor* Actor : Traffic->GetAllAircraft())
			{
				AATCAircraft* Aircraft = Cast<AATCAircraft>(Actor);
				if (OnStrips(Aircraft))
				{
					Found.Add(Aircraft);
				}
			}
		}
		return Found;
	}

	/** The route it is on or will take: its departure at the gate and in the pushback, else the one it drives or lands on. */
	FGameplayTag RouteOf(const AATCAircraft* Aircraft)
	{
		if (Aircraft->IsLanding() && Aircraft->GetLandingRoute())
		{
			return Aircraft->GetLandingRoute()->RouteTag;
		}
		const ATaxiRoute* Route = Aircraft->TaxiController->PlannedRoute ? Aircraft->TaxiController->PlannedRoute.Get() : Aircraft->TaxiController->Route.Get();
		const bool bDeparting = InPushback(Aircraft) || ATrafficDirector::PendingClearance(Aircraft) == EATCClearance::Taxi;
		return bDeparting || !Route ? Aircraft->Identity->AssignedTaxiRoute : Route->RouteTag;
	}

	/** "D7 > 36L" for a departure, "06 > D7" for an arrival, from the route's tag (Route.EHAM.D7.Rwy36L, Route.EHAM.D7.Early.Arr06). */
	FString FromTo(const FGameplayTag& Route)
	{
		TArray<FString> Parts;
		Route.ToString().ParseIntoArray(Parts, TEXT("."));
		if (Parts.Num() < 4)
		{
			return FString();
		}
		const FString& Stand = Parts[2];
		const FString& Last = Parts.Last();
		return Last.StartsWith(TEXT("Rwy")) ? Stand + TEXT(" > ") + Last.Mid(3) : Last.StartsWith(TEXT("Arr")) ? Last.Mid(3) + TEXT(" > ") + Stand : FString();
	}

	FString StateOf(const AATCAircraft* Aircraft)
	{
		if (Aircraft->IsTowerHeld())
		{
			return TEXT("HOLD");
		}
		if (Aircraft->IsLanding())
		{
			return Aircraft->IsOnRunway() ? FString(TEXT("ROLLOUT")) : FString::Printf(TEXT("%.1f km%s"), Aircraft->GetLandingToGoM() / 1000.f,
				Aircraft->IsClearedToLand() ? TEXT("  LAND") : TEXT(""));
		}
		if (Aircraft->IsLinedUpWaiting())
		{
			return TEXT("LINED UP");
		}
		if (Aircraft->PushbackController->GetState() == EPushbackState::Requested)
		{
			return TEXT("AT GATE");
		}
		if (InPushback(Aircraft))
		{
			return TEXT("PUSH");
		}
		return FString::Printf(TEXT("%d kt"), FMath::RoundToInt(Aircraft->Movement->Speed / ATCUnits::KnotsToCms));
	}

	UStaticMeshComponent* MakeBox(AActor* Owner, UStaticMesh* Cube, const FName Name, USceneComponent* Parent)
	{
		UStaticMeshComponent* Box = Owner->CreateDefaultSubobject<UStaticMeshComponent>(Name);
		Box->SetupAttachment(Parent);
		Box->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		Box->SetCastShadow(false);
		if (Cube)
		{
			Box->SetStaticMesh(Cube);
		}
		return Box;
	}

	UTextRenderComponent* MakeText(AActor* Owner, const FName Name, USceneComponent* Parent, EHorizTextAligment Align)
	{
		UTextRenderComponent* Text = Owner->CreateDefaultSubobject<UTextRenderComponent>(Name);
		Text->SetupAttachment(Parent);
		Text->SetHorizontalAlignment(Align);
		Text->SetVerticalAlignment(EVRTA_TextCenter);
		Text->SetTextRenderColor(TextColor);
		Text->SetText(FText::GetEmpty());
		return Text;
	}
}

ATowerStripPanel::ATowerStripPanel()
{
	PrimaryActorTick.bCanEverTick = true;
	RootComponent = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));

	static ConstructorHelpers::FObjectFinder<UStaticMesh> Cube(TEXT("/Engine/BasicShapes/Cube.Cube"));
	UStaticMesh* CubeMesh = Cube.Succeeded() ? Cube.Object : nullptr;
	Panel = MakeBox(this, CubeMesh, TEXT("Panel"), RootComponent);
	Title = MakeText(this, TEXT("Title"), RootComponent, EHTA_Left);
	Title->SetText(FText::FromString(TEXT("STRIPS")));
	Title->SetTextRenderColor(TitleColor);
	for (int32 Index = 0; Index < NumStrips; ++Index)
	{
		StripFaces.Add(MakeBox(this, CubeMesh, *FString::Printf(TEXT("Strip%d"), Index), RootComponent));
		StripTexts.Add(MakeText(this, *FString::Printf(TEXT("StripText%d"), Index), RootComponent, EHTA_Left));
	}
	for (int32 Index = 0; Index < NumButtons; ++Index)
	{
		ButtonFaces.Add(MakeBox(this, CubeMesh, *FString::Printf(TEXT("Button%d"), Index), RootComponent));
		ButtonTexts.Add(MakeText(this, *FString::Printf(TEXT("ButtonText%d"), Index), RootComponent, EHTA_Center));
	}
	ButtonTexts[AllButton]->SetText(FText::FromString(TEXT("ALLES STOP")));
	ButtonTexts[AutoButton]->SetText(FText::FromString(TEXT("AUTO")));
}

void ATowerStripPanel::OnConstruction(const FTransform& Transform)
{
	Super::OnConstruction(Transform);
	Layout();
}

void ATowerStripPanel::Layout()
{
	// The actor faces +X; a viewer in front looks along -X, so left in the picture is +Y. The panel lies just behind
	// the origin, the strips on it, the buttons stand out 1.2 cm. A strip: text, its clearance button, STOP on the right
	if (StripFaces.Num() != NumStrips || StripTexts.Num() != NumStrips || ButtonFaces.Num() != NumButtons || ButtonTexts.Num() != NumButtons)
	{
		return;
	}
	const float W = WidthCm, H = HeightCm, Margin = 1.f, Gap = 0.5f;
	const float TitleH = H * 0.13f;
	const float RowH = (H - TitleH - 2.f * Margin) / NumStrips;
	const float StopW = FMath::Min(8.5f, W * 0.15f);
	const float ClearW = FMath::Min(11.f, W * 0.19f);
	const float AllW = W * 0.27f, AutoW = W * 0.22f;
	const float ButtonDepth = 1.2f;
	ButtonFrontX = ButtonDepth;
	Panel->SetRelativeTransform(FTransform(FRotator::ZeroRotator, FVector(-0.5f, 0.f, 0.f), FVector(0.01f, W / 100.f, H / 100.f)));

	const float Right = -W / 2.f + Margin;
	const float TitleZ = H / 2.f - Margin / 2.f - TitleH / 2.f;
	Title->SetRelativeLocation(FVector(0.3f, W / 2.f - Margin, TitleZ));
	Title->SetWorldSize(TitleH * 0.45f);

	ButtonCenters.SetNum(NumButtons);
	ButtonSizes.SetNum(NumButtons);
	ButtonCenters[AllButton] = FVector2D(Right + AllW / 2.f, TitleZ);
	ButtonSizes[AllButton] = FVector2D(AllW, TitleH - Gap);
	ButtonCenters[AutoButton] = FVector2D(Right + AllW + Gap + AutoW / 2.f, TitleZ);
	ButtonSizes[AutoButton] = FVector2D(AutoW, TitleH - Gap);
	const float StopY = Right + StopW / 2.f;
	const float ClearY = Right + StopW + Gap + ClearW / 2.f;
	const float StripLeft = W / 2.f - Margin;
	const float StripW = StripLeft - (ClearY + ClearW / 2.f + Gap);
	for (int32 Index = 0; Index < NumStrips; ++Index)
	{
		const float Z = H / 2.f - Margin - TitleH - RowH * (Index + 0.5f);
		StripFaces[Index]->SetRelativeTransform(FTransform(FRotator::ZeroRotator, FVector(0.1f, StripLeft - StripW / 2.f, Z),
			FVector(0.002f, StripW / 100.f, (RowH - Gap) / 100.f)));
		StripTexts[Index]->SetRelativeLocation(FVector(0.35f, StripLeft - 0.8f, Z));
		StripTexts[Index]->SetWorldSize(RowH * 0.42f);
		ButtonCenters[Index] = FVector2D(StopY, Z);
		ButtonSizes[Index] = FVector2D(StopW, RowH - Gap);
		ButtonCenters[FirstClearButton + Index] = FVector2D(ClearY, Z);
		ButtonSizes[FirstClearButton + Index] = FVector2D(ClearW, RowH - Gap);
	}
	for (int32 Index = 0; Index < NumButtons; ++Index)
	{
		const float FrontX = Index == Flash ? ButtonDepth * 0.35f : ButtonDepth;
		ButtonFaces[Index]->SetRelativeTransform(FTransform(FRotator::ZeroRotator, FVector(FrontX / 2.f, ButtonCenters[Index].X, ButtonCenters[Index].Y),
			FVector(FrontX / 100.f, ButtonSizes[Index].X / 100.f, ButtonSizes[Index].Y / 100.f)));
		ButtonTexts[Index]->SetRelativeLocation(FVector(FrontX + 0.05f, ButtonCenters[Index].X, ButtonCenters[Index].Y));
		ButtonTexts[Index]->SetWorldSize(FMath::Min(ButtonSizes[Index].Y * 0.5f, ButtonSizes[Index].X / 7.f));
	}
}

void ATowerStripPanel::GetStandSpot(FVector& OutFloor, FRotator& OutView) const
{
	// Toward the player, along the floor: the face's normal (as ATC.LookAt Strips; the screen's "up" is no help, on the
	// tilted desk screen it does not point away from the player)
	const FVector Toward = GetActorForwardVector().GetSafeNormal2D();
	const FVector Middle = GetActorLocation();
	OutFloor = FVector(Middle.X + Toward.X * StandBackCm, Middle.Y + Toward.Y * StandBackCm, Middle.Z - FloorBelowCm);
	OutView = FRotator(-20.0, (-Toward).Rotation().Yaw, 0.0);
}

void ATowerStripPanel::BeginPlay()
{
	Super::BeginPlay();
	Layout();
	// Translucent text that shines like the strips (ATCScreenText.h): text that changes leaves a ghost in the temporal
	// anti-aliasing when it is opaque
	if (UMaterialInterface* TextMaterial = ATCScreenTextMaterial())
	{
		Title->SetTextMaterial(TextMaterial);
		for (UTextRenderComponent* Text : StripTexts)
		{
			Text->SetTextMaterial(TextMaterial);
		}
		for (UTextRenderComponent* Text : ButtonTexts)
		{
			Text->SetTextMaterial(TextMaterial);
		}
	}
	// Lit like a screen: the monitor material with a picture of one colour
	if (UMaterialInterface* Screen = LoadObject<UMaterialInterface>(nullptr, TEXT("/ATCSim/Materials/M_Monitor.M_Monitor"), nullptr, LOAD_NoWarn | LOAD_Quiet))
	{
		PanelMaterial = Panel->CreateDynamicMaterialInstance(0, Screen);
		SetColor(PanelMaterial, PanelColor, 1.f);
		for (UStaticMeshComponent* Face : StripFaces)
		{
			StripMaterials.Add(Face->CreateDynamicMaterialInstance(0, Screen));
		}
		for (UStaticMeshComponent* Face : ButtonFaces)
		{
			ButtonMaterials.Add(Face->CreateDynamicMaterialInstance(0, Screen));
		}
	}
	RefreshStrips();
}

void ATowerStripPanel::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	RefreshSeconds -= DeltaSeconds;
	if (RefreshSeconds <= 0.f)
	{
		RefreshSeconds = 0.25f;
		// Dimmer by day: from 4 degrees below the horizon to 12 above
		const UTimeOfDaySubsystem* Time = GetWorld()->GetSubsystem<UTimeOfDaySubsystem>();
		const float Want = Time ? FMath::Lerp(1.f, CVarStripPanelDay.GetValueOnGameThread(), FMath::SmoothStep(-4.f, 12.f, Time->GetSunElevation()))
			: CVarStripPanelDay.GetValueOnGameThread();
		if (FMath::Abs(Want - DayDim) > 0.02f)
		{
			DayDim = Want;
			SetColor(PanelMaterial, PanelColor, 1.f);
			// The text with it, so it stands out as much from its strip by day as at night
			Title->SetTextRenderColor(Dimmed(TitleColor));
			for (UTextRenderComponent* Text : ButtonTexts)
			{
				Text->SetTextRenderColor(Dimmed(TextColor));
			}
			UpdateLook();
		}
		RefreshStrips();
	}
	if (FlashSeconds > 0.f)
	{
		FlashSeconds -= DeltaSeconds;
		if (FlashSeconds <= 0.f)
		{
			Flash = INDEX_NONE;
			Layout();
			UpdateLook();
		}
	}
	TickTouch(DeltaSeconds);
}

void ATowerStripPanel::RefreshStrips()
{
	TArray<AATCAircraft*> Candidates = StripAircraft(GetWorld());
	Shown.SetNum(NumStrips);
	// Who has a strip keeps it, as long as it is still one the tower works
	for (TWeakObjectPtr<AATCAircraft>& Slot : Shown)
	{
		if (!Slot.IsValid() || !Candidates.Contains(Slot.Get()))
		{
			Slot.Reset();
		}
	}
	// The others in the free strips: a clearance to give first, then held; one with a clearance to give may take the strip
	// of one that only moves
	Candidates.StableSort([](const AATCAircraft& A, const AATCAircraft& B) { return Rank(&A) < Rank(&B); });
	for (AATCAircraft* Aircraft : Candidates)
	{
		if (Shown.Contains(Aircraft))
		{
			continue;
		}
		int32 Slot = Shown.IndexOfByPredicate([](const TWeakObjectPtr<AATCAircraft>& Strip) { return !Strip.IsValid(); });
		if (Slot == INDEX_NONE && Rank(Aircraft) == 0)
		{
			Slot = Shown.IndexOfByPredicate([](const TWeakObjectPtr<AATCAircraft>& Strip) { return Strip.IsValid() && Rank(Strip.Get()) == 2; });
		}
		if (Slot != INDEX_NONE)
		{
			Shown[Slot] = Aircraft;
		}
	}
	UpdateLook();
}

AATCAircraft* ATowerStripPanel::GetStripAircraft(int32 Index) const
{
	return Shown.IsValidIndex(Index) ? Shown[Index].Get() : nullptr;
}

FString ATowerStripPanel::GetClearLabel(int32 Index) const
{
	return ATrafficDirector::ClearanceLabel(ATrafficDirector::PendingClearance(GetStripAircraft(Index)));
}

ATrafficDirector* ATowerStripPanel::FindDirector(UWorld* World)
{
	if (World)
	{
		for (TActorIterator<ATrafficDirector> It(World); It; ++It)
		{
			return *It;
		}
	}
	return nullptr;
}

void ATowerStripPanel::UpdateLook()
{
	if (StripTexts.Num() != NumStrips || ButtonTexts.Num() != NumButtons)
	{
		return;
	}
	auto Brightness = [this](int32 Button) { return Button == Flash ? 2.5f : Button == Hovered ? 1.6f : 1.f; };
	auto Paint = [this, &Brightness](int32 Button, const FString& Label, const FColor& Color)
	{
		ButtonTexts[Button]->SetText(FText::FromString(Label));
		SetColor(ButtonMaterials.IsValidIndex(Button) ? ButtonMaterials[Button].Get() : nullptr, Label.IsEmpty() ? EmptyColor : Color,
			Label.IsEmpty() ? 1.f : Brightness(Button));
	};
	for (int32 Index = 0; Index < NumStrips; ++Index)
	{
		const AATCAircraft* Aircraft = GetStripAircraft(Index);
		if (!Aircraft)
		{
			StripTexts[Index]->SetText(FText::GetEmpty());
			SetColor(StripMaterials.IsValidIndex(Index) ? StripMaterials[Index].Get() : nullptr, EmptyColor, 1.f);
			Paint(Index, FString(), EmptyColor);
			Paint(FirstClearButton + Index, FString(), EmptyColor);
			continue;
		}
		const bool bHeld = Aircraft->IsTowerHeld();
		const FGameplayTag Route = RouteOf(Aircraft);
		const FString Type = Aircraft->AircraftType ? Aircraft->AircraftType->ICAOType.ToString() : FString();
		StripTexts[Index]->SetText(FText::FromString(FString::Printf(TEXT("%s  %s   %s   %s"), *Aircraft->Identity->Callsign.ToString(), *Type,
			*FromTo(Route), *StateOf(Aircraft))));
		StripTexts[Index]->SetTextRenderColor(Dimmed(bHeld ? HeldTextColor : TextColor));
		const bool bArrival = Aircraft->IsLanding() || Route.ToString().Contains(TEXT(".Arr"));
		SetColor(StripMaterials.IsValidIndex(Index) ? StripMaterials[Index].Get() : nullptr, bArrival ? ArrivalColor : DepartureColor, 1.f);
		const bool bCanStop = bHeld || Aircraft->CanBeHeldFromTower();
		Paint(Index, bCanStop ? (bHeld ? TEXT("GO") : TEXT("STOP")) : FString(), bHeld ? GoColor : StopColor);
		Paint(FirstClearButton + Index, GetClearLabel(Index), ClearColor);
	}
	// ALL STOP: stops when one moves, else lets the held ones go
	bool bAnyHeld = false;
	for (const AATCAircraft* Aircraft : StripAircraft(GetWorld()))
	{
		bAnyHeld |= Aircraft->IsTowerHeld();
	}
	const bool bStopAll = AnyMovingNotHeld(GetWorld()) || !bAnyHeld;
	Paint(AllButton, bStopAll ? TEXT("ALLES STOP") : TEXT("ALLES GO"), bStopAll ? StopColor : GoColor);
	const ATrafficDirector* Director = FindDirector(GetWorld());
	Paint(AutoButton, !Director ? FString() : Director->bAutoClearances ? TEXT("AUTO AAN") : TEXT("AUTO UIT"),
		Director && Director->bAutoClearances ? GoColor : AutoOffColor);
}

FColor ATowerStripPanel::Dimmed(const FColor& Color) const
{
	return (FLinearColor(Color) * DayDim).ToFColor(true);
}

void ATowerStripPanel::SetColor(UMaterialInstanceDynamic* Material, const FColor& Color, float Brightness)
{
	if (Material)
	{
		Material->SetTextureParameterValue(TEXT("Feed"), ColorTexture(Color));
		Material->SetScalarParameterValue(TEXT("Brightness"), Brightness * DayDim);
	}
}

UTexture2D* ATowerStripPanel::ColorTexture(const FColor& Color)
{
	if (const TObjectPtr<UTexture2D>* Found = ColorTextures.Find(Color.ToPackedARGB()))
	{
		return *Found;
	}
	UTexture2D* Texture = UTexture2D::CreateTransient(1, 1, PF_B8G8R8A8);
	if (!Texture)
	{
		return nullptr;
	}
	FTexture2DMipMap& Mip = Texture->GetPlatformData()->Mips[0];
	*static_cast<FColor*>(Mip.BulkData.Lock(LOCK_READ_WRITE)) = Color;
	Mip.BulkData.Unlock();
	Texture->SRGB = true;
	Texture->UpdateResource();
	ColorTextures.Add(Color.ToPackedARGB(), Texture);
	return Texture;
}

int32 ATowerStripPanel::ButtonAtPoint(const FVector& Point) const
{
	// A little over the edges, so that between two buttons there is no gap a sliding finger falls into
	const FVector Local = GetActorTransform().InverseTransformPosition(Point);
	for (int32 Index = 0; Index < ButtonCenters.Num(); ++Index)
	{
		if (Local.X <= ButtonFrontX + PressDistanceCm && Local.X >= -8.f && FMath::Abs(Local.Y - ButtonCenters[Index].X) <= ButtonSizes[Index].X / 2.f + 0.25f
			&& FMath::Abs(Local.Z - ButtonCenters[Index].Y) <= ButtonSizes[Index].Y / 2.f + 0.25f)
		{
			return Index;
		}
	}
	return INDEX_NONE;
}

FVector ATowerStripPanel::GetButtonLocation(int32 Index) const
{
	return ButtonCenters.IsValidIndex(Index) ? GetActorTransform().TransformPosition(FVector(ButtonFrontX, ButtonCenters[Index].X, ButtonCenters[Index].Y))
		: GetActorLocation();
}

bool ATowerStripPanel::PressButton(int32 Index)
{
	UWorld* World = GetWorld();
	bool bDone = false;
	if (Index == AutoButton)
	{
		if (ATrafficDirector* Director = FindDirector(World))
		{
			Director->SetAutoClearances(!Director->bAutoClearances);
			bDone = true;
		}
	}
	else if (Index == AllButton)
	{
		bDone = HoldAll(World, AnyMovingNotHeld(World)) > 0;
	}
	else if (Index >= FirstClearButton && Index < AllButton)
	{
		AATCAircraft* Aircraft = GetStripAircraft(Index - FirstClearButton);
		ATrafficDirector* Director = FindDirector(World);
		bDone = Aircraft && Director && Director->GiveClearance(Aircraft);
	}
	else if (AATCAircraft* Aircraft = GetStripAircraft(Index); Aircraft && (Aircraft->IsTowerHeld() || Aircraft->CanBeHeldFromTower()))
	{
		ToggleHold(Aircraft);
		bDone = true;
	}
	if (bDone)
	{
		Flash = Index;
		FlashSeconds = 0.2f;
		Layout();
		UpdateLook();
	}
	return bDone;
}

bool ATowerStripPanel::FindFingertip(const UMotionControllerComponent* Controller, int32 Hand, FVector& OutBase, FVector& OutTip) const
{
	// The VR hand on the controller (VRPawn: HandLeft / HandRight, MannyXR): the index finger's last two bones
	const FName Last = Hand == 0 ? TEXT("index_03_l") : TEXT("index_03_r");
	const FName Middle = Hand == 0 ? TEXT("index_02_l") : TEXT("index_02_r");
	for (const USceneComponent* Child : Controller->GetAttachChildren())
	{
		const USkeletalMeshComponent* Mesh = Cast<USkeletalMeshComponent>(Child);
		if (Mesh && Mesh->IsVisible() && Mesh->GetBoneIndex(Last) != INDEX_NONE && Mesh->GetBoneIndex(Middle) != INDEX_NONE)
		{
			OutBase = Mesh->GetBoneLocation(Middle);
			const FVector Joint = Mesh->GetBoneLocation(Last);
			OutTip = Joint + (Joint - OutBase).GetSafeNormal() * FingertipCm;
			return true;
		}
	}
	OutBase = Controller->GetComponentLocation();
	OutTip = OutBase + Controller->GetForwardVector() * FingerReachCm;
	return false;
}

void ATowerStripPanel::TickTouch(float DeltaSeconds)
{
	const APlayerController* Controller = GetWorld()->GetFirstPlayerController();
	const APawn* Pawn = Controller ? Controller->GetPawn() : nullptr;
	int32 NewHovered = INDEX_NONE;
	for (int32 Hand = 0; Hand < 2; ++Hand)
	{
		// The grip of that hand (the hand mesh hangs on it) when the pawn has one, else its aim
		const UMotionControllerComponent* Best = nullptr;
		if (Pawn)
		{
			TInlineComponentArray<UMotionControllerComponent*> Controllers(Pawn);
			for (const UMotionControllerComponent* Component : Controllers)
			{
				const FString Source = Component->MotionSource.ToString();
				if (Component->IsTracked() && Source.StartsWith(Hand == 0 ? TEXT("Left") : TEXT("Right")) && (!Best || Source.EndsWith(TEXT("Grip"))))
				{
					Best = Component;
				}
			}
		}
		int32 Button = INDEX_NONE;
		if (Best)
		{
			FVector Base, Tip;
			FindFingertip(Best, Hand, Base, Tip);
			// The fingertip first, then along the finger: a finger pushed through a button still counts
			for (const float Along : { 1.f, 0.5f, 0.f })
			{
				Button = ButtonAtPoint(FMath::Lerp(Base, Tip, Along));
				if (Button != INDEX_NONE)
				{
					break;
				}
			}
			// Lights up when the fingertip is near (within 6 cm in front of it)
			const FVector Local = GetActorTransform().InverseTransformPosition(Tip);
			for (int32 Index = 0; Index < ButtonCenters.Num() && NewHovered == INDEX_NONE; ++Index)
			{
				if (Local.X <= ButtonFrontX + 6.f && Local.X >= -8.f && FMath::Abs(Local.Y - ButtonCenters[Index].X) <= ButtonSizes[Index].X / 2.f
					&& FMath::Abs(Local.Z - ButtonCenters[Index].Y) <= ButtonSizes[Index].Y / 2.f)
				{
					NewHovered = Index;
				}
			}
		}
		// A press needs the finger to come from outside every button: resting on one or sliding to the next does nothing
		if (Button != INDEX_NONE && Touching[Hand] == INDEX_NONE && PressButton(Button))
		{
			Buzz(Hand);
		}
		Touching[Hand] = Button;
	}
	if (NewHovered != Hovered)
	{
		Hovered = NewHovered;
		UpdateLook();
	}
}

void ATowerStripPanel::Buzz(int32 Hand)
{
	APlayerController* Controller = GetWorld()->GetFirstPlayerController();
	if (!Controller)
	{
		return;
	}
	const EControllerHand Which = Hand == 0 ? EControllerHand::Left : EControllerHand::Right;
	Controller->SetHapticsByValue(0.6f, 0.8f, Which);
	FTimerHandle Handle;
	GetWorldTimerManager().SetTimer(Handle, FTimerDelegate::CreateWeakLambda(Controller, [Controller, Which]()
	{
		Controller->SetHapticsByValue(0.f, 0.f, Which);
	}), 0.1f, false);
}

bool ATowerStripPanel::ToggleHold(AATCAircraft* Aircraft)
{
	if (!Aircraft)
	{
		return false;
	}
	const bool bHold = !Aircraft->IsTowerHeld();
	Aircraft->SetTowerHold(bHold);
	const FName Callsign = Aircraft->Identity->Callsign;
	UE_LOG(LogATC, Display, TEXT("Strips: %s %s"), *Callsign.ToString(), bHold ? TEXT("hold position (stopped from the tower)") : TEXT("continue taxi"));
	if (URadioSubsystem* Radio = Aircraft->GetWorld()->GetSubsystem<URadioSubsystem>())
	{
		Radio->SayTowerHold(Callsign, bHold);
	}
	return bHold;
}

int32 ATowerStripPanel::HoldAll(UWorld* World, bool bHold)
{
	int32 Count = 0;
	for (AATCAircraft* Aircraft : StripAircraft(World))
	{
		if (bHold != Aircraft->IsTowerHeld() && (!bHold || Aircraft->CanBeHeldFromTower()))
		{
			Aircraft->SetTowerHold(bHold);
			++Count;
		}
	}
	UE_LOG(LogATC, Display, TEXT("Strips: all stations %s (%d aircraft)"), bHold ? TEXT("hold position") : TEXT("continue taxi"), Count);
	URadioSubsystem* Radio = World ? World->GetSubsystem<URadioSubsystem>() : nullptr;
	if (Radio && Count > 0)
	{
		Radio->SayAllHold(bHold);
	}
	return Count;
}

bool ATowerStripPanel::AnyMovingNotHeld(UWorld* World)
{
	for (const AATCAircraft* Aircraft : StripAircraft(World))
	{
		if (!Aircraft->IsTowerHeld() && Aircraft->CanBeHeldFromTower())
		{
			return true;
		}
	}
	return false;
}
