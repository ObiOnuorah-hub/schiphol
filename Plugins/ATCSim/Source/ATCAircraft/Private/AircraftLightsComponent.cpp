#include "AircraftLightsComponent.h"
#include "ATCAircraft.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Components/SpotLightComponent.h"
#include "Engine/StaticMesh.h"
#include "EngineUtils.h"
#include "Materials/MaterialInterface.h"
#include "Misc/PackageName.h"

bool UAircraftLightsComponent::bDark = false;

void UAircraftLightsComponent::SetNight(UWorld* World, bool bNight)
{
	if (bDark == bNight)
	{
		return;
	}
	bDark = bNight;
	for (TActorIterator<AATCAircraft> It(World); It; ++It)
	{
		if (It->AircraftLights)
		{
			It->AircraftLights->UpdateBeam();
		}
	}
}

void UAircraftLightsComponent::UpdateBeam()
{
	const bool bOn = bDark && Placed.IsSet() && (State.bLanding || State.bTaxi);
	if (bOn && !Beam)
	{
		Beam = NewObject<USpotLightComponent>(GetOwner(), NAME_None, RF_Transient);
		Beam->SetMobility(EComponentMobility::Movable);
		Beam->SetupAttachment(this);
		Beam->SetRelativeLocationAndRotation(Placed.NoseGear + FVector(30.f, 0.f, 0.f), FRotator(-4.f, 0.f, 0.f));
		Beam->SetCastShadows(false);
		Beam->SetIntensityUnits(ELightUnits::Candelas);
		Beam->SetLightColor(FLinearColor(1.f, 0.95f, 0.86f));
		Beam->SetVolumetricScatteringIntensity(0.f);
		Beam->bAffectsWorld = true;
		Beam->RegisterComponent();
	}
	if (Beam)
	{
		Beam->SetVisibility(bOn);
		// Landing lights reach far, the taxi light the taxiway ahead
		Beam->SetAttenuationRadius(State.bLanding ? 30000.f : 13000.f);
		Beam->SetIntensity(State.bLanding ? 9000.f : 2200.f);
		Beam->SetInnerConeAngle(State.bLanding ? 5.f : 9.f);
		Beam->SetOuterConeAngle(State.bLanding ? 14.f : 24.f);
	}
}

UAircraftLightsComponent::UAircraftLightsComponent()
{
	PrimaryComponentTick.bCanEverTick = false;
	SetMobility(EComponentMobility::Movable);
}

int32 UAircraftLightsComponent::GetNumLights() const
{
	return Lamps ? Lamps->GetInstanceCount() : 0;
}

void UAircraftLightsComponent::Setup(const FAircraftLightPoints& Points, bool bDoubleStrobe)
{
	const UWorld* World = GetWorld();
	if (!Points.IsSet() || !World || !World->IsGameWorld() || (Lamps && Placed.Wingtip == Points.Wingtip && Placed.Tail == Points.Tail && Placed.Top == Points.Top))
	{
		return;
	}
	const TCHAR* MeshPath = TEXT("/ATCSim/Lights/SM_AircraftLight");
	UStaticMesh* Mesh = FPackageName::DoesPackageExist(MeshPath) ? LoadObject<UStaticMesh>(nullptr, TEXT("/ATCSim/Lights/SM_AircraftLight.SM_AircraftLight")) : nullptr;
	if (!Mesh)
	{
		return;   // ATC.CreateAircraftLights makes it
	}
	Placed = Points;
	if (!Lamps)
	{
		Lamps = NewObject<UInstancedStaticMeshComponent>(GetOwner(), NAME_None, RF_Transient);
		Lamps->SetMobility(EComponentMobility::Movable);
		Lamps->SetStaticMesh(Mesh);
		Lamps->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		Lamps->SetCastShadow(false);
		Lamps->bReceivesDecals = false;
		Lamps->bAffectDynamicIndirectLighting = false;
		Lamps->bAffectDistanceFieldLighting = false;
		Lamps->NumCustomDataFloats = 8;
		// Never in the editor's hit proxy pass (what is under the mouse in Play in the editor): there the lamp material's
		// pipeline could not be made on D3D12 and Play crashed ("Shader compilation failures are Fatal", 30-11-2026)
		Lamps->bSelectable = false;
		Lamps->SetupAttachment(this);
		Lamps->RegisterComponent();
	}
	Lamps->ClearInstances();
	Kinds.Reset();
	// Every aircraft flashes in its own rhythm
	FlashPhase = FMath::FRand();

	const FLinearColor Red(1.f, 0.03f, 0.02f), Green(0.02f, 1.f, 0.12f), White(1.f, 0.96f, 0.9f), Cold(0.92f, 0.96f, 1.f), Beacon(1.f, 0.04f, 0.02f);
	const FVector Right = Points.Wingtip, Left(Points.Wingtip.X, -Points.Wingtip.Y, Points.Wingtip.Z);
	// Sizes (user 22-12-2026: "brighter and more real"): the size also sets the brightness (M_AircraftLight)
	AddLight(EKind::Navigation, Left + FVector(15.f, 0.f, 6.f), Red, 0.85f);
	AddLight(EKind::Navigation, Right + FVector(15.f, 0.f, 6.f), Green, 0.85f);
	AddLight(EKind::Navigation, Points.Tail, White, 0.8f);
	// The red beacons: about 50 flashes a minute, top and belly in turn
	AddLight(EKind::Beacon, Points.Top, Beacon, 1.05f, 1.2f, FlashPhase, 0.14f);
	AddLight(EKind::Beacon, Points.Belly, Beacon, 1.05f, 1.2f, FlashPhase + 0.5f, 0.14f);
	// The white strobes on the wingtips and the tail: one short flash a second, Airbus and Embraer a double flash
	for (int32 Flash = 0; Flash < (bDoubleStrobe ? 2 : 1); ++Flash)
	{
		const float Later = Flash * 0.11f;
		AddLight(EKind::Strobe, Left, Cold, 1.5f, 1.1f, FlashPhase + Later, 0.05f);
		AddLight(EKind::Strobe, Right, Cold, 1.5f, 1.1f, FlashPhase + Later, 0.05f);
	}
	AddLight(EKind::Strobe, Points.Tail + FVector(0.f, 0.f, 12.f), Cold, 1.2f, 1.1f, FlashPhase + 0.3f, 0.05f);
	if (!Points.WingRoot.IsZero())
	{
		AddLight(EKind::Landing, Points.WingRoot, White, 1.8f);
		AddLight(EKind::Landing, FVector(Points.WingRoot.X, -Points.WingRoot.Y, Points.WingRoot.Z), White, 1.8f);
	}
	AddLight(EKind::Taxi, Points.NoseGear, White, 1.25f);
	Apply();
}

void UAircraftLightsComponent::AddLight(EKind Kind, const FVector& Place, const FLinearColor& Color, float SizeCm, float Period, float Phase, float Duty)
{
	const int32 Index = Lamps->AddInstance(FTransform(Place));
	Kinds.Add(Kind);
	const float Data[8] = { 0.f, Color.R, Color.G, Color.B, Period, FMath::Frac(Phase), Duty, SizeCm };
	Lamps->SetCustomData(Index, MakeArrayView(Data, 8), false);
}

bool UAircraftLightsComponent::IsOn(EKind Kind) const
{
	switch (Kind)
	{
	case EKind::Navigation: return State.bNavigation;
	case EKind::Beacon:     return State.bBeacon;
	case EKind::Strobe:     return State.bStrobe;
	case EKind::Landing:    return State.bLanding;
	default:                return State.bTaxi;
	}
}

void UAircraftLightsComponent::Apply()
{
	if (!Lamps)
	{
		return;
	}
	for (int32 Index = 0; Index < Kinds.Num(); ++Index)
	{
		Lamps->SetCustomDataValue(Index, 0, IsOn(Kinds[Index]) ? 1.f : 0.f, false);
	}
	Lamps->MarkRenderStateDirty();
}

void UAircraftLightsComponent::Switch(const FAircraftLightSwitches& NewState)
{
	if (!(NewState == State))
	{
		State = NewState;
		Apply();
		UpdateBeam();
	}
}
