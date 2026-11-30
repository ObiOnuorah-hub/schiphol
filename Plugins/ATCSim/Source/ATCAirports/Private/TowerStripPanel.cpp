#include "TowerStripPanel.h"
#include "ATCAircraft.h"
#include "ATCUnits.h"
#include "AircraftIdentityComponent.h"
#include "AircraftMovementComponent.h"
#include "AircraftTypeData.h"
#include "MotionControllerComponent.h"
#include "PushbackControllerComponent.h"
#include "RadioSubsystem.h"
#include "TaxiControllerComponent.h"
#include "TaxiRoute.h"
#include "TrafficSubsystem.h"
#include "Components/StaticMeshComponent.h"
#include "Components/TextRenderComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/Texture2D.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "TimerManager.h"
#include "UObject/ConstructorHelpers.h"

namespace
{
	const FColor PanelColor(8, 10, 12);
	const FColor EmptyColor(20, 20, 22);
	const FColor DepartureColor(18, 42, 92);
	const FColor ArrivalColor(92, 66, 12);
	const FColor StopColor(190, 25, 25);
	const FColor GoColor(20, 150, 50);
	const FColor TextColor(235, 235, 235);
	const FColor HeldTextColor(255, 95, 95);

	/** Moving on the ground or stopped from the tower: who gets a strip. */
	bool OnStrips(const AATCAircraft* Aircraft)
	{
		return Aircraft && (Aircraft->IsTowerHeld() || Aircraft->CanBeHeldFromTower());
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

	bool InPushback(const AATCAircraft* Aircraft)
	{
		const EPushbackState State = Aircraft->PushbackController->GetState();
		return State != EPushbackState::Parked && State != EPushbackState::Completed;
	}

	/** "D7 > 36L" for a departure, "06 > D7" for an arrival, from the route's tag (Route.EHAM.D7.Rwy36L, Route.EHAM.D7.Early.Arr06). */
	FString FromTo(const AATCAircraft* Aircraft)
	{
		const ATaxiRoute* Planned = Aircraft->TaxiController->PlannedRoute;
		const FGameplayTag Tag = InPushback(Aircraft) || !Planned ? Aircraft->Identity->AssignedTaxiRoute : Planned->RouteTag;
		TArray<FString> Parts;
		Tag.ToString().ParseIntoArray(Parts, TEXT("."));
		if (Parts.Num() < 4)
		{
			return FString();
		}
		const FString& Stand = Parts[2];
		const FString& Last = Parts.Last();
		if (Last.StartsWith(TEXT("Rwy")))
		{
			return Stand + TEXT(" > ") + Last.Mid(3);
		}
		if (Last.StartsWith(TEXT("Arr")))
		{
			return Last.Mid(3) + TEXT(" > ") + Stand;
		}
		return FString();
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
	Title->SetText(FText::FromString(TEXT("GROUND  STRIPS")));
	Title->SetTextRenderColor(FColor(120, 255, 140));
	for (int32 Index = 0; Index < NumStrips; ++Index)
	{
		StripFaces.Add(MakeBox(this, CubeMesh, *FString::Printf(TEXT("Strip%d"), Index), RootComponent));
		StripTexts.Add(MakeText(this, *FString::Printf(TEXT("StripText%d"), Index), RootComponent, EHTA_Left));
	}
	for (int32 Index = 0; Index <= NumStrips; ++Index)
	{
		ButtonFaces.Add(MakeBox(this, CubeMesh, *FString::Printf(TEXT("Button%d"), Index), RootComponent));
		ButtonTexts.Add(MakeText(this, *FString::Printf(TEXT("ButtonText%d"), Index), RootComponent, EHTA_Center));
	}
	ButtonTexts[AllButton]->SetText(FText::FromString(TEXT("ALLES STOP")));
}

void ATowerStripPanel::OnConstruction(const FTransform& Transform)
{
	Super::OnConstruction(Transform);
	Layout();
}

void ATowerStripPanel::Layout()
{
	// The actor faces +X; a viewer in front looks along -X, so left in the picture is +Y. The panel lies just behind
	// the origin, the strips on it, the buttons stand out 1.2 cm
	const float W = WidthCm, H = HeightCm, Margin = 1.f, Gap = 0.6f;
	const float TitleH = H * 0.15f;
	const float RowH = (H - TitleH - 2.f * Margin) / NumStrips;
	const float ButtonW = FMath::Min(12.f, W * 0.2f);
	const float AllW = W * 0.3f;
	const float ButtonDepth = 1.2f;
	ButtonFrontX = ButtonDepth;
	Panel->SetRelativeTransform(FTransform(FRotator::ZeroRotator, FVector(-0.5f, 0.f, 0.f), FVector(0.01f, W / 100.f, H / 100.f)));

	const float TitleZ = H / 2.f - Margin / 2.f - TitleH / 2.f;
	Title->SetRelativeLocation(FVector(0.3f, W / 2.f - Margin, TitleZ));
	Title->SetWorldSize(TitleH * 0.45f);

	ButtonCenters.SetNum(NumStrips + 1);
	ButtonSizes.SetNum(NumStrips + 1);
	ButtonCenters[AllButton] = FVector2D(-W / 2.f + Margin + AllW / 2.f, TitleZ);
	ButtonSizes[AllButton] = FVector2D(AllW, TitleH - Gap);
	const float StripW = W - 2.f * Margin - ButtonW - Gap;
	for (int32 Index = 0; Index < NumStrips; ++Index)
	{
		const float Z = H / 2.f - Margin - TitleH - RowH * (Index + 0.5f);
		StripFaces[Index]->SetRelativeTransform(FTransform(FRotator::ZeroRotator, FVector(0.1f, W / 2.f - Margin - StripW / 2.f, Z),
			FVector(0.002f, StripW / 100.f, (RowH - Gap) / 100.f)));
		StripTexts[Index]->SetRelativeLocation(FVector(0.35f, W / 2.f - Margin - 0.8f, Z));
		StripTexts[Index]->SetWorldSize(RowH * 0.42f);
		ButtonCenters[Index] = FVector2D(-W / 2.f + Margin + ButtonW / 2.f, Z);
		ButtonSizes[Index] = FVector2D(ButtonW, RowH - Gap);
	}
	for (int32 Index = 0; Index <= NumStrips; ++Index)
	{
		const bool bPushed = Index == Flash;
		const float FrontX = bPushed ? ButtonDepth * 0.35f : ButtonDepth;
		ButtonFaces[Index]->SetRelativeTransform(FTransform(FRotator::ZeroRotator, FVector(FrontX / 2.f, ButtonCenters[Index].X, ButtonCenters[Index].Y),
			FVector(FrontX / 100.f, ButtonSizes[Index].X / 100.f, ButtonSizes[Index].Y / 100.f)));
		ButtonTexts[Index]->SetRelativeLocation(FVector(FrontX + 0.05f, ButtonCenters[Index].X, ButtonCenters[Index].Y));
		ButtonTexts[Index]->SetWorldSize(FMath::Min(ButtonSizes[Index].Y * 0.5f, ButtonSizes[Index].X / 6.f));
	}
}

void ATowerStripPanel::BeginPlay()
{
	Super::BeginPlay();
	Layout();
	// Text that changes leaves a ghost in the temporal anti-aliasing when it is opaque (ATC.CreateTextMaterial)
	if (UMaterialInterface* TextMaterial = LoadObject<UMaterialInterface>(nullptr, TEXT("/ATCSim/Materials/MI_TextTranslucent.MI_TextTranslucent"), nullptr, LOAD_NoWarn | LOAD_Quiet))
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
		UMaterialInstanceDynamic* Back = Panel->CreateDynamicMaterialInstance(0, Screen);
		Back->SetTextureParameterValue(TEXT("Feed"), ColorTexture(PanelColor));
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
	TArray<AATCAircraft*> Moving = StripAircraft(GetWorld());
	Shown.SetNum(NumStrips);
	// Who has a strip keeps it, as long as it moves or is held
	for (TWeakObjectPtr<AATCAircraft>& Slot : Shown)
	{
		if (!Slot.IsValid() || !Moving.Contains(Slot.Get()))
		{
			Slot.Reset();
		}
	}
	// The others in the free strips, the held ones first
	Moving.StableSort([](const AATCAircraft& A, const AATCAircraft& B) { return A.IsTowerHeld() && !B.IsTowerHeld(); });
	for (AATCAircraft* Aircraft : Moving)
	{
		if (Shown.Contains(Aircraft))
		{
			continue;
		}
		const int32 Free = Shown.IndexOfByPredicate([](const TWeakObjectPtr<AATCAircraft>& Slot) { return !Slot.IsValid(); });
		if (Free == INDEX_NONE)
		{
			break;
		}
		Shown[Free] = Aircraft;
	}
	UpdateLook();
}

AATCAircraft* ATowerStripPanel::GetStripAircraft(int32 Index) const
{
	return Shown.IsValidIndex(Index) ? Shown[Index].Get() : nullptr;
}

void ATowerStripPanel::UpdateLook()
{
	auto Brightness = [this](int32 Button) { return Button == Flash ? 2.5f : Button == Hovered ? 1.6f : 1.f; };
	for (int32 Index = 0; Index < NumStrips; ++Index)
	{
		const AATCAircraft* Aircraft = GetStripAircraft(Index);
		if (!Aircraft)
		{
			StripTexts[Index]->SetText(FText::GetEmpty());
			ButtonTexts[Index]->SetText(FText::GetEmpty());
			SetColor(Index, false, EmptyColor, 1.f);
			SetColor(Index, true, EmptyColor, 1.f);
			continue;
		}
		const bool bHeld = Aircraft->IsTowerHeld();
		const FString FromToText = FromTo(Aircraft);
		const FString Type = Aircraft->AircraftType ? Aircraft->AircraftType->ICAOType.ToString() : FString();
		const FString State = bHeld ? TEXT("HOLD") : InPushback(Aircraft) ? TEXT("PUSH")
			: FString::Printf(TEXT("%d kt"), FMath::RoundToInt(Aircraft->Movement->Speed / ATCUnits::KnotsToCms));
		StripTexts[Index]->SetText(FText::FromString(FString::Printf(TEXT("%s  %s   %s   %s"), *Aircraft->Identity->Callsign.ToString(), *Type, *FromToText, *State)));
		StripTexts[Index]->SetTextRenderColor(bHeld ? HeldTextColor : TextColor);
		const ATaxiRoute* Planned = Aircraft->TaxiController->PlannedRoute;
		const bool bArrival = !InPushback(Aircraft) && Planned && Planned->RouteTag.ToString().Contains(TEXT(".Arr"));
		SetColor(Index, false, bArrival ? ArrivalColor : DepartureColor, 1.f);
		ButtonTexts[Index]->SetText(FText::FromString(bHeld ? TEXT("GO") : TEXT("STOP")));
		SetColor(Index, true, bHeld ? GoColor : StopColor, Brightness(Index));
	}
	// ALL STOP: stops when one moves, else lets the held ones go
	bool bAnyHeld = false;
	for (const AATCAircraft* Aircraft : StripAircraft(GetWorld()))
	{
		bAnyHeld |= Aircraft->IsTowerHeld();
	}
	const bool bStopAll = AnyMovingNotHeld(GetWorld()) || !bAnyHeld;
	ButtonTexts[AllButton]->SetText(FText::FromString(bStopAll ? TEXT("ALLES STOP") : TEXT("ALLES GO")));
	SetColor(AllButton, true, bStopAll ? StopColor : GoColor, Brightness(AllButton));
}

void ATowerStripPanel::SetColor(int32 Slot, bool bButton, const FColor& Color, float Brightness)
{
	const TArray<TObjectPtr<UMaterialInstanceDynamic>>& Materials = bButton ? ButtonMaterials : StripMaterials;
	if (UMaterialInstanceDynamic* Material = Materials.IsValidIndex(Slot) ? Materials[Slot].Get() : nullptr)
	{
		Material->SetTextureParameterValue(TEXT("Feed"), ColorTexture(Color));
		Material->SetScalarParameterValue(TEXT("Brightness"), Brightness);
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
		if (Local.X <= ButtonFrontX + PressDistanceCm && Local.X >= -8.f && FMath::Abs(Local.Y - ButtonCenters[Index].X) <= ButtonSizes[Index].X / 2.f + 0.3f
			&& FMath::Abs(Local.Z - ButtonCenters[Index].Y) <= ButtonSizes[Index].Y / 2.f + 0.3f)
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
	bool bDone = false;
	if (Index == AllButton)
	{
		bDone = HoldAll(GetWorld(), AnyMovingNotHeld(GetWorld())) > 0;
	}
	else if (AATCAircraft* Aircraft = GetStripAircraft(Index))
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

void ATowerStripPanel::TickTouch(float DeltaSeconds)
{
	const APlayerController* Controller = GetWorld()->GetFirstPlayerController();
	const APawn* Pawn = Controller ? Controller->GetPawn() : nullptr;
	int32 NewHovered = INDEX_NONE;
	for (int32 Hand = 0; Hand < 2; ++Hand)
	{
		// The grip of that hand (where the hand is) when the pawn has one, else its aim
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
			const FVector Start = Best->GetComponentLocation();
			const FVector Tip = Start + Best->GetForwardVector() * FingerReachCm;
			for (const float Along : { 1.f, 0.66f, 0.33f, 0.f })
			{
				Button = ButtonAtPoint(FMath::Lerp(Start, Tip, Along));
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
