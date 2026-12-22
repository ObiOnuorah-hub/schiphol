// The trainee's observation tools in VR (section 21 of the spec), switched by the operator: binoculars in front of the eyes,
// eye height, a marker over the selected aircraft, callsign labels, and back to the start view. The marker and the labels
// follow at 5 Hz (not every frame); the binoculars are a scene capture of their own.

#include "OperatorSubsystem.h"
#include "ATCUnits.h"
#include "ATCAircraft.h"
#include "AircraftIdentityComponent.h"
#include "AircraftTypeData.h"
#include "Camera/CameraComponent.h"
#include "Components/SceneCaptureComponent2D.h"
#include "Components/StaticMeshComponent.h"
#include "Components/TextRenderComponent.h"
#include "Engine/Engine.h"
#include "Engine/StaticMesh.h"
#include "Engine/TextureRenderTarget2D.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "IXRTrackingSystem.h"
#include "Kismet/KismetRenderingLibrary.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "TimerManager.h"

UCameraComponent* UOperatorSubsystem::FindViewCamera() const
{
	const APawn* Pawn = Controller.IsValid() ? Controller->GetPawn() : nullptr;
	return Pawn ? Pawn->FindComponentByClass<UCameraComponent>() : nullptr;
}

void UOperatorSubsystem::SetBinoculars(bool bOn, float Zoom)
{
	UWorld* World = GetWorld();
	BinocularZoom = FMath::Clamp(Zoom, 2.f, 20.f);
	const float FOV = FMath::RadiansToDegrees(2.f * FMath::Atan(FMath::Tan(FMath::DegreesToRadians(45.f)) / BinocularZoom));
	if (!bOn || !World)
	{
		if (Binoculars)
		{
			Binoculars->Destroy();
			Binoculars = nullptr;
			Message(TEXT("VR: binoculars away"));
		}
		return;
	}
	if (Binoculars)
	{
		if (USceneCaptureComponent2D* Capture = Binoculars->FindComponentByClass<USceneCaptureComponent2D>())
		{
			Capture->FOVAngle = FOV;
		}
		Message(FString::Printf(TEXT("VR: binoculars %.0fx"), BinocularZoom));
		return;
	}
	UCameraComponent* Camera = FindViewCamera();
	UStaticMesh* Plane = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Plane.Plane"));
	UMaterialInterface* Screen = LoadObject<UMaterialInterface>(nullptr, TEXT("/ATCSim/Materials/M_Monitor.M_Monitor"), nullptr, LOAD_NoWarn | LOAD_Quiet);
	if (!Camera || !Plane || !Screen)
	{
		Message(TEXT("VR: no binoculars (no view camera or no monitor material)"), true);
		return;
	}
	FActorSpawnParameters Params;
	Params.ObjectFlags |= RF_Transient;
	Binoculars = World->SpawnActor<AActor>(AActor::StaticClass(), Camera->GetComponentTransform(), Params);
	USceneComponent* Root = NewObject<USceneComponent>(Binoculars, TEXT("Root"));
	Binoculars->SetRootComponent(Root);
	Root->RegisterComponent();
	Binoculars->AttachToComponent(Camera, FAttachmentTransformRules::SnapToTargetNotIncludingScale);
	// The picture: 32 x 18 cm, 25 cm in front of the eyes (about 65 degrees wide), facing them
	UStaticMeshComponent* Face = NewObject<UStaticMeshComponent>(Binoculars, TEXT("Picture"));
	Face->SetStaticMesh(Plane);
	Face->SetupAttachment(Root);
	Face->SetRelativeLocation(FVector(25.f, 0.f, 0.f));
	// As on the monitors (AMonitorDisplay::LayOut: U along the plane's X, facing +X after the two turns), turned round to face
	// the eye: the picture's left to right along the view's right, its top up (22-12-2026: it was turned a quarter and mirrored)
	Face->SetRelativeRotation(FQuat(FRotator(0.f, 180.f, 0.f)) * FQuat(FRotator(-90.f, 0.f, 0.f)) * FQuat(FRotator(0.f, -90.f, 0.f)));
	Face->SetRelativeScale3D(FVector(0.32f, 0.18f, 1.f));
	Face->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Face->SetCastShadow(false);
	Face->RegisterComponent();
	BinocularTarget = UKismetRenderingLibrary::CreateRenderTarget2D(this, 1024, 576, RTF_RGBA8_SRGB, FLinearColor::Black, false);
	USceneCaptureComponent2D* Capture = NewObject<USceneCaptureComponent2D>(Binoculars, TEXT("Lens"));
	Capture->SetupAttachment(Root);
	Capture->FOVAngle = FOV;
	Capture->TextureTarget = BinocularTarget;
	Capture->CaptureSource = ESceneCaptureSource::SCS_FinalColorLDR;
	Capture->bCaptureEveryFrame = true;
	Capture->HiddenActors.Add(Binoculars);
	Capture->RegisterComponent();
	if (UMaterialInstanceDynamic* Picture = Face->CreateDynamicMaterialInstance(0, Screen))
	{
		Picture->SetTextureParameterValue(TEXT("Feed"), BinocularTarget);
	}
	Message(FString::Printf(TEXT("VR: binoculars %.0fx in front of the trainee's eyes"), BinocularZoom));
}

void UOperatorSubsystem::AdjustViewHeight(float DeltaM)
{
	APawn* Pawn = Controller.IsValid() ? Controller->GetPawn() : nullptr;
	if (!Pawn)
	{
		return;
	}
	const float Wanted = FMath::Clamp(ViewHeightOffsetM + DeltaM, -2.f, 3.f);
	const float Move = Wanted - ViewHeightOffsetM;
	ViewHeightOffsetM = Wanted;
	Pawn->AddActorWorldOffset(FVector(0.f, 0.f, Move * ATCUnits::MetersToCm), false, nullptr, ETeleportType::TeleportPhysics);
	Message(FString::Printf(TEXT("VR: eye height %+.2f m"), ViewHeightOffsetM));
}

void UOperatorSubsystem::SetHighlight(bool bOn)
{
	bHighlight = bOn;
	UpdateVRTools();
	Message(bOn ? TEXT("VR: the selected aircraft is marked") : TEXT("VR: marker off"));
}

void UOperatorSubsystem::SetLabels(bool bOn)
{
	bLabels = bOn;
	UpdateVRTools();
	Message(bOn ? TEXT("VR: callsign labels on") : TEXT("VR: labels off"));
}

void UOperatorSubsystem::ResetView()
{
	SetBinoculars(false);
	APawn* Pawn = Controller.IsValid() ? Controller->GetPawn() : nullptr;
	if (Pawn && bHomeSet)
	{
		Pawn->SetActorTransform(HomeTransform, false, nullptr, ETeleportType::TeleportPhysics);
		Controller->SetControlRotation(HomeTransform.Rotator());
	}
	else if (Pawn && ViewHeightOffsetM != 0.f)
	{
		Pawn->AddActorWorldOffset(FVector(0.f, 0.f, -ViewHeightOffsetM * ATCUnits::MetersToCm), false, nullptr, ETeleportType::TeleportPhysics);
	}
	ViewHeightOffsetM = 0.f;
	if (GEngine && GEngine->XRSystem.IsValid())
	{
		GEngine->XRSystem->ResetOrientationAndPosition(0.f);
	}
	Message(TEXT("VR: view back to the start, headset recentred"));
}

void UOperatorSubsystem::UpdateVRTools()
{
	UWorld* World = GetWorld();
	if (!World)
	{
		return;
	}
	const bool bNeeded = (bHighlight && !Selected.IsNone()) || bLabels;
	if (bNeeded && !World->GetTimerManager().IsTimerActive(VRTimer))
	{
		World->GetTimerManager().SetTimer(VRTimer, FTimerDelegate::CreateWeakLambda(this, [this]() { UpdateVRTools(); }), 0.2f, true);
	}
	else if (!bNeeded)
	{
		World->GetTimerManager().ClearTimer(VRTimer);
	}
	const UCameraComponent* Camera = FindViewCamera();
	const FVector Eye = Camera ? Camera->GetComponentLocation() : FVector::ZeroVector;
	// The marker: an upside-down cone over the selected aircraft, big enough to be seen from the tower
	const AATCAircraft* Chosen = bHighlight ? FindAircraft(Selected) : nullptr;
	if (Chosen && !Marker)
	{
		FActorSpawnParameters Params;
		Params.ObjectFlags |= RF_Transient;
		Marker = World->SpawnActor<AActor>(AActor::StaticClass(), FTransform::Identity, Params);
		UStaticMeshComponent* Cone = NewObject<UStaticMeshComponent>(Marker, TEXT("Cone"));
		Cone->SetStaticMesh(LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cone.Cone")));
		Cone->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		Cone->SetCastShadow(false);
		Cone->SetRelativeRotation(FRotator(180.f, 0.f, 0.f));
		Marker->SetRootComponent(Cone);
		Cone->RegisterComponent();
		if (UMaterialInterface* Base = LoadObject<UMaterialInterface>(nullptr, TEXT("/Engine/BasicShapes/BasicShapeMaterial.BasicShapeMaterial")))
		{
			UMaterialInstanceDynamic* Yellow = UMaterialInstanceDynamic::Create(Base, Marker);
			Yellow->SetVectorParameterValue(TEXT("Color"), FLinearColor(1.f, 0.85f, 0.f));
			Cone->SetMaterial(0, Yellow);
		}
	}
	if (Marker && !Chosen)
	{
		Marker->Destroy();
		Marker = nullptr;
	}
	if (Marker && Chosen)
	{
		const FVector At = Chosen->GetActorLocation();
		const float Size = FMath::Max(4.f, float(FVector::Dist(Eye, At)) / 100.f * 0.012f);
		const float Height = (Chosen->AircraftType ? Chosen->AircraftType->LengthM * 0.3f : 12.f) + Size * 1.2f;
		Marker->SetActorLocation(At + FVector(0.f, 0.f, Height * ATCUnits::MetersToCm));
		Marker->SetActorScale3D(FVector(Size));
	}
	// The labels: one text per aircraft, turned to the trainee, sized by the distance
	if (!bLabels)
	{
		if (LabelHolder)
		{
			LabelHolder->Destroy();
			LabelHolder = nullptr;
		}
		Labels.Reset();
		return;
	}
	if (!LabelHolder)
	{
		FActorSpawnParameters Params;
		Params.ObjectFlags |= RF_Transient;
		LabelHolder = World->SpawnActor<AActor>(AActor::StaticClass(), FTransform::Identity, Params);
		USceneComponent* Root = NewObject<USceneComponent>(LabelHolder, TEXT("Root"));
		LabelHolder->SetRootComponent(Root);
		Root->RegisterComponent();
	}
	int32 Used = 0;
	for (const AATCAircraft* Aircraft : TActorRange<AATCAircraft>(World))
	{
		if (!Aircraft->Identity || Aircraft->Identity->Callsign.IsNone())
		{
			continue;
		}
		const FVector At = Aircraft->GetActorLocation();
		const float Distance = float(FVector::Dist(Eye, At));
		if (Distance > 1500000.f)
		{
			continue;   // over 15 km: not readable anyway
		}
		if (!Labels.IsValidIndex(Used))
		{
			UTextRenderComponent* Text = NewObject<UTextRenderComponent>(LabelHolder);
			Text->SetupAttachment(LabelHolder->GetRootComponent());
			Text->SetHorizontalAlignment(EHTA_Center);
			Text->SetVerticalAlignment(EVRTA_TextBottom);
			Text->SetTextRenderColor(FColor(255, 220, 0));
			Text->SetCastShadow(false);
			Text->RegisterComponent();
			Labels.Add(Text);
		}
		UTextRenderComponent* Text = Labels[Used++];
		Text->SetVisibility(true);
		Text->SetText(FText::FromString(FString::Printf(TEXT("%s %s"), *Aircraft->Identity->Callsign.ToString(), Aircraft->AircraftType ? *Aircraft->AircraftType->ICAOType.ToString() : TEXT(""))));
		Text->SetWorldSize(FMath::Max(60.f, Distance * 0.012f));
		const float Height = (Aircraft->AircraftType ? Aircraft->AircraftType->LengthM * 0.3f : 12.f) * ATCUnits::MetersToCm + 300.f;
		const FVector Place = At + FVector(0.f, 0.f, Height);
		Text->SetWorldLocationAndRotation(Place, (Eye - Place).GetSafeNormal2D().Rotation());
	}
	for (int32 Index = Used; Index < Labels.Num(); ++Index)
	{
		Labels[Index]->SetVisibility(false);
	}
}
