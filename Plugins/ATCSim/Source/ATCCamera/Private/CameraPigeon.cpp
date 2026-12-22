#include "CameraPigeon.h"
#include "ATCUnits.h"
#include "Components/SceneCaptureComponent2D.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/TextureRenderTarget2D.h"
#include "Engine/World.h"
#include "GMICamera.h"
#include "GMICameraSubsystem.h"
#include "HAL/IConsoleManager.h"
#include "Kismet/KismetRenderingLibrary.h"
#include "Misc/Paths.h"
#include "RenderingThread.h"

static TAutoConsoleVariable<int32> CVarPigeon(TEXT("atc.PigeonEvent"), 1,
	TEXT("1 (default): once per session, 30 to 180 s after the start, a pigeon walks in front of the tower camera (GMI-TWR). 0: never."));

namespace
{
	/** From its feet to the top of its head. */
	constexpr float HeightCm = 30.f;
	/** Where the head sits on the body (the neck joint), in the model's cm (Art/Duif/pigeon.js). */
	const FVector HeadBase(6.f, 0.f, 24.5f);
	/** A pigeon's walk: about a third of a metre a second, a step of 6 cm, the head thrust forward every step. */
	constexpr float WalkCms = 32.f;
	constexpr float StepCm = 6.f;
	/** Turning from walking to facing the lens and back. */
	constexpr float TurnSeconds = 0.5f;
	/** Out of the picture: half its length (with the tail) past the edge. */
	constexpr float OffEdgeCm = 30.f;
}

ACameraPigeon::ACameraPigeon()
{
	PrimaryActorTick.bCanEverTick = true;
	// After the PTZ has turned the camera this frame: it stays in front of the lens
	PrimaryActorTick.TickGroup = TG_PostUpdateWork;
	RootComponent = CreateDefaultSubobject<USceneComponent>(TEXT("Feet"));
}

bool ACameraPigeon::IsEnabled()
{
	return CVarPigeon.GetValueOnGameThread() != 0 && ATCSim::AutoEasterEggsAllowed();
}

ACameraPigeon::EVariant ACameraPigeon::RollVariant()
{
	const float Roll = FMath::FRand();
	return Roll < 0.001f ? EVariant::Three : Roll < 0.011f ? EVariant::Frozen : Roll < 0.111f ? EVariant::Two : EVariant::One;
}

const TCHAR* ACameraPigeon::VariantName(EVariant Variant)
{
	switch (Variant)
	{
	case EVariant::Two: return TEXT("two pigeons");
	case EVariant::Frozen: return TEXT("one pigeon that only stares");
	case EVariant::Three: return TEXT("three pigeons");
	default: return TEXT("one pigeon");
	}
}

AGMICamera* ACameraPigeon::SessionCamera(UWorld* World)
{
	const UGMICameraSubsystem* Cameras = World ? World->GetSubsystem<UGMICameraSubsystem>() : nullptr;
	const TArray<AGMICamera*> All = Cameras ? Cameras->GetCameras() : TArray<AGMICamera*>();
	AGMICamera* const* Tower = All.FindByPredicate([](const AGMICamera* Camera) { return Camera->CameraId == TEXT("GMI-TWR"); });
	return Tower ? *Tower : All.Num() > 0 ? All[0] : nullptr;
}

void ACameraPigeon::Visit(AGMICamera* Camera, EVariant Variant, float Seconds)
{
	UWorld* World = Camera ? Camera->GetWorld() : nullptr;
	if (!World)
	{
		return;
	}
	const float Stay = Seconds > 0.f ? Seconds : FMath::FRandRange(10.f, 30.f);
	auto Spawn = [World, Camera, Stay](float Delay, float Side, float Fill, bool bFrozen)
	{
		FActorSpawnParameters Params;
		Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		if (ACameraPigeon* Pigeon = World->SpawnActor<ACameraPigeon>(Params))
		{
			Pigeon->Start(Camera, Stay, Delay, Side, Fill, bFrozen);
		}
	};
	switch (Variant)
	{
	case EVariant::Two:
		Spawn(0.f, -0.1f, 0.85f, false);
		Spawn(FMath::FRandRange(2.5f, 5.f), 0.6f, 0.78f, false);   // comes from the right and stands beside it, a little further back
		break;
	case EVariant::Frozen:
		Spawn(0.f, 0.f, 0.95f, true);
		break;
	case EVariant::Three:
		Spawn(0.f, -0.75f, 1.5f, false);
		Spawn(0.6f, 0.f, 1.3f, false);
		Spawn(0.3f, 0.75f, 1.5f, false);
		break;
	default:
		Spawn(0.f, 0.f, 0.85f, false);
		break;
	}
	UE_LOG(LogATC, Display, TEXT("Pigeon on %s: %s, %.0f s"), *Camera->CameraId.ToString(), VariantName(Variant), Stay);
}

void ACameraPigeon::Start(AGMICamera* InCamera, float Seconds, float InDelay, float InSide, float InFill, bool bInFrozen)
{
	Camera = InCamera;
	StartTime = GetWorld()->GetTimeSeconds();
	Delay = InDelay;
	Fill = InFill;
	bFrozen = bInFrozen;
	Random.Initialize(FMath::Rand());
	SetActorHiddenInGame(true);
	if (!Build())
	{
		Destroy();
		return;
	}
	// The picture's half width in cm at the pigeon does not change with the zoom: it always stands at the distance where its
	// height is Fill of the picture's
	const UTextureRenderTarget2D* Target = InCamera->GetRenderTarget();
	const float Aspect = Target && Target->SizeY > 0 ? float(Target->SizeX) / Target->SizeY : 16.f / 9.f;
	const float HalfPictureCm = Aspect * HeightCm / (2.f * Fill);
	// In from the side it stands on (from either side when it stands in the middle), out the same way or across
	const float InSign = InSide > 0.2f ? 1.f : InSide < -0.2f ? -1.f : Random.FRand() < 0.5f ? -1.f : 1.f;
	const float OutSign = FMath::Abs(InSide) > 0.2f ? InSign : -InSign;
	StandCm = InSide * HalfPictureCm;
	InCm = InSign * (HalfPictureCm + OffEdgeCm);
	OutCm = OutSign * (HalfPictureCm + OffEdgeCm);
	WalkInSeconds = FMath::Abs(StandCm - InCm) / WalkCms;
	WalkOutSeconds = FMath::Abs(OutCm - StandCm) / WalkCms;
	Duration = FMath::Max(Seconds, Delay + WalkInSeconds + WalkOutSeconds + 2.f * TurnSeconds + 3.f);
	AcrossCm = InCm;
	BodyYaw = -InSign * 90.f;
	NextBlink = Random.FRandRange(1.f, 3.f);
	// The other cameras never see it (it stands in the air in front of this one)
	if (const UGMICameraSubsystem* Cameras = GetWorld()->GetSubsystem<UGMICameraSubsystem>())
	{
		for (AGMICamera* Other : Cameras->GetCameras())
		{
			if (Other != InCamera && Other->Capture)
			{
				Other->Capture->HideActorComponents(this);
			}
		}
	}
}

USceneComponent* ACameraPigeon::AddPivot(USceneComponent* Parent, const FVector& LocationCm)
{
	USceneComponent* Pivot = NewObject<USceneComponent>(this);
	Pivot->SetupAttachment(Parent);
	Pivot->SetRelativeLocation(LocationCm);
	Pivot->RegisterComponent();
	return Pivot;
}

UStaticMeshComponent* ACameraPigeon::AddPart(USceneComponent* Parent, UStaticMesh* Mesh, const FVector& LocationCm, float MirrorY)
{
	UStaticMeshComponent* Part = NewObject<UStaticMeshComponent>(this);
	Part->SetupAttachment(Parent);
	Part->SetStaticMesh(Mesh);
	Part->SetRelativeLocation(LocationCm);
	Part->SetRelativeScale3D(FVector(1.f, MirrorY, 1.f));
	Part->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Part->SetCastShadow(false);
	Part->SetVisibleInSceneCaptureOnly(true);   // the player's own eye never sees it, only the camera picture
	Part->RegisterComponent();
	return Part;
}

bool ACameraPigeon::Build()
{
	// The model of Art/Duif (pigeon.js, import_pigeon.py): feet at the origin, X forward, Z up (cm). The eye is made for the
	// left side (-Y): the right one is the same mirrored
	auto Load = [](const TCHAR* Part) { return LoadObject<UStaticMesh>(nullptr, *FString::Printf(TEXT("/Game/Airports/Pigeon/SM_Pigeon_%s.SM_Pigeon_%s"), Part, Part)); };
	UStaticMesh* Body = Load(TEXT("Body"));
	UStaticMesh* Head = Load(TEXT("Head"));
	UStaticMesh* Eye = Load(TEXT("Eye"));
	UStaticMesh* Lid = Load(TEXT("Lid"));
	if (!Body || !Head || !Eye || !Lid)
	{
		UE_LOG(LogATC, Warning, TEXT("Pigeon: the model is not in /Game/Airports/Pigeon (Art/Duif/import_pigeon.py)"));
		return false;
	}
	BodyPivot = AddPivot(RootComponent, FVector::ZeroVector);
	AddPart(BodyPivot, Body, FVector::ZeroVector, 1.f);
	HeadPivot = AddPivot(BodyPivot, HeadBase);
	AddPart(HeadPivot, Head, FVector::ZeroVector, 1.f);
	for (const float Sign : { -1.f, 1.f })
	{
		AddPart(HeadPivot, Eye, FVector(1.9f, 2.75f * Sign, 2.6f), -Sign);
		UStaticMeshComponent* Closed = AddPart(HeadPivot, Lid, FVector(1.9f, 2.75f * Sign, 2.6f), -Sign);
		Closed->SetVisibility(false);
		Lids.Add(Closed);
	}
	return true;
}

void ACameraPigeon::PickAction(float Now)
{
	// Lost: it looks about (quick turns of the head), tilts its head at the lens, turns half round as if for the way, shuffles
	// a step aside and back; a bob or a peck at the lens now and then
	const float Roll = Random.FRand() * 10.f;
	Action = Roll < 1.5f ? EAction::Stare : Roll < 2.5f ? EAction::TiltLeft : Roll < 3.5f ? EAction::TiltRight : Roll < 5.f ? EAction::LookLeft
		: Roll < 6.5f ? EAction::LookRight : Roll < 7.7f ? EAction::TurnRound : Roll < 8.9f ? EAction::Shuffle : Roll < 9.5f ? EAction::Bob : EAction::Peck;
	ActionStart = Now;
	Pecks = Action == EAction::Peck ? Random.RandRange(1, 2) : 0;
	BodyYawGoal = Action == EAction::TurnRound ? (Random.FRand() < 0.5f ? -1.f : 1.f) * Random.FRandRange(30.f, 60.f) : 0.f;
	if (Action == EAction::Shuffle)
	{
		ShuffleGoalCm = FMath::Abs(ShuffleGoalCm) > 1.f ? 0.f : (Random.FRand() < 0.5f ? -1.f : 1.f) * Random.FRandRange(5.f, 10.f);
	}
	ActionEnd = Now + (Action == EAction::Peck ? 0.45f * Pecks + 0.3f : Action == EAction::Stare ? Random.FRandRange(1.f, 2.5f)
		: Action == EAction::TurnRound ? Random.FRandRange(1.5f, 2.5f) : Action == EAction::Shuffle ? 1.2f : Action == EAction::Bob ? 0.9f
		: Random.FRandRange(0.6f, 1.4f));
}

void ACameraPigeon::RestoreLens()
{
	if (AGMICamera* Lens = Camera.Get())
	{
		if (Lens->Capture && ShakeUntil >= 0.f)
		{
			Lens->Capture->SetRelativeRotation(FRotator::ZeroRotator);
		}
	}
	ShakeUntil = -1.f;
}

void ACameraPigeon::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	RestoreLens();
	Super::EndPlay(EndPlayReason);
}

void ACameraPigeon::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	AGMICamera* Lens = Camera.Get();
	UWorld* World = GetWorld();
	if (!Lens || !Lens->Capture || !World)
	{
		Destroy();
		return;
	}
	const float Time = World->GetTimeSeconds() - StartTime - Delay;   // since it set off
	const float Stay = Duration - Delay;
	if (Time < 0.f)
	{
		return;
	}
	if (Time >= Stay)
	{
		Destroy();
		return;
	}
	SetActorHiddenInGame(false);

	// Where it goes: walks in sideways, turns to the lens, stands there lost, turns away and walks off
	const float FacesLensAt = WalkInSeconds + TurnSeconds;
	const float TurnsAwayAt = Stay - WalkOutSeconds - TurnSeconds;
	const bool bLost = Time >= FacesLensAt && Time < TurnsAwayAt;
	float Across = StandCm + ShuffleCm;
	if (Time < WalkInSeconds)
	{
		Across = InCm + (StandCm - InCm) * FMath::InterpEaseOut(0.f, 1.f, Time / WalkInSeconds, 1.4f);
		BodyYaw = FMath::Sign(StandCm - InCm) * 90.f;
	}
	else if (Time < FacesLensAt)
	{
		BodyYaw = FMath::Sign(StandCm - InCm) * 90.f * (1.f - FMath::SmoothStep(0.f, 1.f, (Time - WalkInSeconds) / TurnSeconds));
	}
	else if (bLost)
	{
		if (!bFrozen)
		{
			if (Time >= ActionEnd)
			{
				PickAction(Time);
			}
			ShuffleCm = FMath::FInterpConstantTo(ShuffleCm, ShuffleGoalCm, DeltaSeconds, 18.f);
			Across = StandCm + ShuffleCm;
			// Stepping aside it turns that way, else as the action wants
			const float StepYaw = FMath::Abs(ShuffleGoalCm - ShuffleCm) > 0.5f ? FMath::Sign(ShuffleGoalCm - ShuffleCm) * 55.f : BodyYawGoal;
			BodyYaw = FMath::FInterpTo(BodyYaw, StepYaw, DeltaSeconds, 6.f);
		}
	}
	else if (Time < TurnsAwayAt + TurnSeconds)
	{
		BodyYaw = FMath::FInterpTo(BodyYaw, FMath::Sign(OutCm - StandCm) * 90.f, DeltaSeconds, 10.f);
	}
	else
	{
		const float From = StandCm + ShuffleCm;
		Across = From + (OutCm - From) * FMath::InterpEaseIn(0.f, 1.f, (Time - TurnsAwayAt - TurnSeconds) / WalkOutSeconds, 1.4f);
		BodyYaw = FMath::Sign(OutCm - StandCm) * 90.f;
	}
	const float Moved = FMath::Abs(Across - AcrossCm);
	const bool bWalking = Moved > 3.f * DeltaSeconds;
	AcrossCm = Across;
	WalkedCm += Moved;
	const float Step = FMath::Frac(WalkedCm / StepCm);

	// In front of the lens, at the distance where it fills Fill of the picture's height; its feet just under the picture
	const USceneCaptureComponent2D* Capture = Lens->Capture;
	const FTransform View = Capture->GetComponentTransform();
	const FVector Forward = View.GetUnitAxis(EAxis::X);
	const FVector Right = View.GetUnitAxis(EAxis::Y);
	const FVector Up = View.GetUnitAxis(EAxis::Z);
	const UTextureRenderTarget2D* Target = Capture->TextureTarget;
	const float Aspect = Target && Target->SizeY > 0 ? float(Target->SizeX) / Target->SizeY : 16.f / 9.f;
	const float HalfWidth = FMath::Tan(FMath::DegreesToRadians(FMath::Clamp(Capture->FOVAngle, 0.5f, 170.f) * 0.5f));
	const float HalfHeight = HalfWidth / Aspect;
	const float Distance = FMath::Max(HeightCm / (2.f * HalfHeight * Fill), 35.f);
	const float Yaw = FMath::DegreesToRadians(BodyYaw);
	const FVector Facing = -Forward * FMath::Cos(Yaw) + Right * FMath::Sin(Yaw);
	SetActorLocationAndRotation(View.GetLocation() + Forward * Distance + Right * Across - Up * (1.05f * HalfHeight * Distance),
		FRotationMatrix::MakeFromXZ(Facing, Up).Rotator());

	// Body: a little bounce and sway every step, breathing while it stands
	const float Breath = bFrozen || bWalking ? 0.f : FMath::Sin(Time * 2.f * PI * 0.8f);
	BodyPivot->SetRelativeLocationAndRotation(FVector(0.f, 0.f, bWalking ? 0.5f * FMath::Sin(PI * Step) : 0.f),
		FRotator(0.f, 0.f, bWalking ? 3.5f * FMath::Sin(PI * WalkedCm / StepCm) : 0.f));
	BodyPivot->SetRelativeScale3D(FVector(1.f, 1.f + 0.012f * Breath, 1.f + 0.018f * Breath));

	// Head: thrust forward every step while it walks (quick forward, held while the body catches up); lost, what it does now
	HeadBobCm = bWalking ? 2.2f * (Step < 0.3f ? -1.f + 2.f * Step / 0.3f : 1.f - 2.f * (Step - 0.3f) / 0.7f) : FMath::FInterpTo(HeadBobCm, 0.f, DeltaSeconds, 8.f);
	FRotator HeadTarget = FRotator::ZeroRotator;
	float ForwardTarget = 0.f;
	bool bPecking = false;
	if (bLost && !bFrozen)
	{
		const float Into = Time - ActionStart;
		switch (Action)
		{
		case EAction::TiltLeft: HeadTarget = FRotator(0.f, -8.f, -32.f); break;
		case EAction::TiltRight: HeadTarget = FRotator(0.f, 8.f, 32.f); break;
		case EAction::LookLeft: HeadTarget = FRotator(0.f, Into < 0.5f ? -75.f : -40.f, 0.f); break;
		case EAction::LookRight: HeadTarget = FRotator(0.f, Into < 0.5f ? 75.f : 40.f, 0.f); break;
		case EAction::TurnRound: HeadTarget = FRotator(0.f, FMath::Sign(BodyYawGoal) * 35.f, 0.f); break;   // looking along where it turned
		case EAction::Bob: HeadBobCm = 2.f * FMath::Sin(Into * 2.f * PI * 3.3f); break;
		case EAction::Peck:
		{
			// Only facing the lens: quick at it, slower back; the picture jolts when the beak hits
			const float Phase = Into / 0.45f;
			const float InPeck = FMath::Frac(Phase);
			if (Phase < Pecks && FMath::Abs(BodyYaw) < 10.f)
			{
				ForwardTarget = 0.45f * (InPeck < 0.3f ? FMath::InterpEaseIn(0.f, 1.f, InPeck / 0.3f, 2.f) : 1.f - (InPeck - 0.3f) / 0.7f);
				HeadTarget = FRotator(-15.f * ForwardTarget / 0.45f, 0.f, 0.f);
				bPecking = true;
				if (InPeck >= 0.3f && InPeck < 0.3f + DeltaSeconds / 0.45f + 0.01f && ShakeUntil < Time)
				{
					ShakeUntil = Time + 0.18f;
				}
			}
			break;
		}
		default: break;
		}
	}
	// Pigeons move their heads in quick jerks
	HeadRotation = bPecking ? HeadTarget : FMath::RInterpTo(HeadRotation, HeadTarget, DeltaSeconds, 16.f);
	HeadForward = bPecking ? ForwardTarget : FMath::FInterpTo(HeadForward, 0.f, DeltaSeconds, 9.f);
	// A peck goes straight at the lens (in its own frame the lens is Distance ahead, at the height of the picture's middle):
	// the head stays where it is in the picture and only gets bigger
	const FVector LensLocal(Distance, 0.f, 1.05f * HalfHeight * Distance);
	HeadPivot->SetRelativeLocationAndRotation(HeadBase + (LensLocal - HeadBase) * HeadForward + FVector(HeadBobCm, 0.f, 0.f), HeadRotation);

	// Blinks (not the one that only stares, once it stands)
	if (!(bFrozen && bLost) && Time >= NextBlink)
	{
		BlinkUntil = Time + 0.13f;
		NextBlink = Time + Random.FRandRange(1.5f, 4.f);
	}
	for (UStaticMeshComponent* Lid : Lids)
	{
		Lid->SetVisibility(Time < BlinkUntil);
	}

	// The jolt of a peck: the camera shakes a little (a part of its field of view)
	if (ShakeUntil >= 0.f)
	{
		if (Time < ShakeUntil)
		{
			const float Amount = 0.012f * Capture->FOVAngle;
			Lens->Capture->SetRelativeRotation(FRotator(Random.FRandRange(-Amount, Amount), Random.FRandRange(-Amount, Amount), Random.FRandRange(-Amount, Amount) * 2.f));
		}
		else
		{
			RestoreLens();
		}
	}
}

namespace
{
	/** ATC.Pigeon [one|two|frozen|three] [seconds] | shot <name>: a pigeon on the tower camera now; shot: its picture as a PNG. */
	void PigeonCommand(const TArray<FString>& Args, UWorld* World)
	{
		AGMICamera* Camera = ACameraPigeon::SessionCamera(World);
		if (!Camera)
		{
			UE_LOG(LogATC, Warning, TEXT("ATC.Pigeon: no GMI camera in this world"));
			return;
		}
		if (Args.Num() > 0 && Args[0] == TEXT("shot"))
		{
			const FString Name = Args.Num() > 1 ? Args[1] : TEXT("pigeon");
			Camera->CaptureNow();
			FlushRenderingCommands();
			UKismetRenderingLibrary::ExportRenderTarget(World, Camera->GetRenderTarget(), FPaths::ProjectSavedDir() / TEXT("Screenshots/ATC"), Name + TEXT(".png"));
			UE_LOG(LogATC, Display, TEXT("ATC.Pigeon: picture of %s saved as %s.png"), *Camera->CameraId.ToString(), *Name);
			return;
		}
		const FString Kind = Args.Num() > 0 ? Args[0] : TEXT("one");
		const ACameraPigeon::EVariant Variant = Kind == TEXT("two") ? ACameraPigeon::EVariant::Two : Kind == TEXT("frozen") ? ACameraPigeon::EVariant::Frozen
			: Kind == TEXT("three") ? ACameraPigeon::EVariant::Three : ACameraPigeon::EVariant::One;
		ACameraPigeon::Visit(Camera, Variant, Args.Num() > 1 ? FCString::Atof(*Args[1]) : 0.f);
	}

	FAutoConsoleCommandWithWorldAndArgs PigeonConsoleCommand(TEXT("ATC.Pigeon"),
		TEXT("ATC.Pigeon [one|two|frozen|three] [seconds] | shot <name>: a pigeon walks in front of the tower camera now; shot: that camera's picture in Saved/Screenshots/ATC"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&PigeonCommand));
}
