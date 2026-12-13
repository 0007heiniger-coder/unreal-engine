// Copyright Epic Games, Inc. All Rights Reserved.
// Use of this file is governed by the Unreal Engine End User License Agreement in LICENSE.txt (https://www.unrealengine.com/eula), unless a custom license from Epic governs your use.

#include "LowSpecBenchActor.h"
#include "Camera/CameraComponent.h"
#include "Components/DirectionalLightComponent.h"
#include "Components/SkyLightComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/SkeletalMesh.h"
#include "Animation/AnimSequence.h"
#include "Materials/MaterialInterface.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "UObject/ConstructorHelpers.h"
#include "Engine/GameInstance.h"
#include "UnrealEmbedModule.h"
#include "UnrealEmbedSubsystem.h"

ALowSpecBenchActor::ALowSpecBenchActor()
{
	PrimaryActorTick.bCanEverTick = true;

	RootScene = CreateDefaultSubobject<USceneComponent>(TEXT("RootScene"));
	SetRootComponent(RootScene);

	BenchCamera = CreateDefaultSubobject<UCameraComponent>(TEXT("BenchCamera"));
	BenchCamera->SetupAttachment(RootScene);
	BenchCamera->SetRelativeLocation(FVector(-620.0f, 0.0f, 260.0f));
	BenchCamera->SetRelativeRotation(FRotator(-16.0f, 0.0f, 0.0f));

	SunLight = CreateDefaultSubobject<UDirectionalLightComponent>(TEXT("SunLight"));
	SunLight->SetupAttachment(RootScene);
	SunLight->SetMobility(EComponentMobility::Movable);
	SunLight->SetRelativeRotation(FRotator(-45.0f, -35.0f, 0.0f));
	SunLight->SetIntensity(3.5f);
	SunLight->SetLightColor(FLinearColor(1.0f, 0.96f, 0.88f));
	SunLight->CastShadows = true;
	SunLight->DynamicShadowDistanceMovableLight = 3500.0f;
	SunLight->DynamicShadowCascades = 1;

	SkyLight = CreateDefaultSubobject<USkyLightComponent>(TEXT("SkyLight"));
	SkyLight->SetupAttachment(RootScene);
	SkyLight->SetMobility(EComponentMobility::Movable);
	SkyLight->SetRealTimeCapture(false);
	SkyLight->SetIntensity(1.2f);
	SkyLight->SetLightColor(FLinearColor(0.55f, 0.75f, 1.0f));
	SkyLight->CastShadows = false;

	static ConstructorHelpers::FObjectFinder<UStaticMesh> CubeFinder(TEXT("/Engine/BasicShapes/Cube.Cube"));
	if (CubeFinder.Succeeded()) { CubeMesh = CubeFinder.Object; }

	static ConstructorHelpers::FObjectFinder<UStaticMesh> CylFinder(TEXT("/Engine/BasicShapes/Cylinder.Cylinder"));
	if (CylFinder.Succeeded()) { CylinderMesh = CylFinder.Object; }

	static ConstructorHelpers::FObjectFinder<UStaticMesh> SphereFinder(TEXT("/Engine/BasicShapes/Sphere.Sphere"));
	if (SphereFinder.Succeeded()) { SphereMesh = SphereFinder.Object; }

	static ConstructorHelpers::FObjectFinder<UStaticMesh> PlaneFinder(TEXT("/Engine/BasicShapes/Plane.Plane"));
	if (PlaneFinder.Succeeded()) { PlaneMesh = PlaneFinder.Object; }

	static ConstructorHelpers::FObjectFinder<UMaterialInterface> MatFinder(TEXT("/Engine/BasicShapes/BasicShapeMaterial.BasicShapeMaterial"));
	if (MatFinder.Succeeded()) { BaseShapeMat = MatFinder.Object; }

	static ConstructorHelpers::FObjectFinder<USkeletalMesh> QuinnFinder(TEXT("/Game/Characters/Mannequins/Meshes/SKM_Quinn_Simple.SKM_Quinn_Simple"));
	if (QuinnFinder.Succeeded()) { QuinnMesh = QuinnFinder.Object; }

	static ConstructorHelpers::FObjectFinder<USkeletalMesh> MannyFinder(TEXT("/Game/Characters/Mannequins/Meshes/SKM_Manny_Simple.SKM_Manny_Simple"));
	if (MannyFinder.Succeeded()) { MannyMesh = MannyFinder.Object; }

	static ConstructorHelpers::FObjectFinder<UAnimSequence> JogFinder(TEXT("/Game/Characters/Mannequins/Anims/Unarmed/Jog/MF_Unarmed_Jog_Fwd.MF_Unarmed_Jog_Fwd"));
	if (JogFinder.Succeeded()) { JogAnim = JogFinder.Object; }

	static ConstructorHelpers::FObjectFinder<UAnimSequence> AttackFinder(TEXT("/Game/Characters/Mannequins/Anims/Unarmed/Attack/MM_Attack_01.MM_Attack_01"));
	if (AttackFinder.Succeeded()) { AttackAnim = AttackFinder.Object; }

	static ConstructorHelpers::FObjectFinder<UAnimSequence> IdleFinder(TEXT("/Game/Characters/Mannequins/Anims/Unarmed/MM_Idle.MM_Idle"));
	if (IdleFinder.Succeeded()) { IdleAnim = IdleFinder.Object; }
}

void ALowSpecBenchActor::BeginPlay()
{
	Super::BeginPlay();

	auto AddProp = [this](UStaticMesh* Mesh, const FVector& Loc, const FVector& Scale, const FLinearColor& Color, bool bCastShadow)
	{
		if (!Mesh)
		{
			return;
		}
		UStaticMeshComponent* Comp = NewObject<UStaticMeshComponent>(this);
		Comp->SetStaticMesh(Mesh);
		Comp->SetMobility(EComponentMobility::Static);
		Comp->SetCastShadow(bCastShadow);
		Comp->SetRelativeLocation(Loc);
		Comp->SetRelativeScale3D(Scale);
		if (BaseShapeMat)
		{
			if (UMaterialInstanceDynamic* MID = UMaterialInstanceDynamic::Create(BaseShapeMat, this))
			{
				MID->SetVectorParameterValue(TEXT("Color"), Color);
				Comp->SetMaterial(0, MID);
			}
		}
		Comp->SetupAttachment(RootScene);
		Comp->RegisterComponent();
	};

	// Stylized anime plaza floor & stepped dais
	AddProp(PlaneMesh, FVector(0.0f, 0.0f, 0.0f), FVector(60.0f, 60.0f, 1.0f), FLinearColor(0.32f, 0.52f, 0.34f), false);
	AddProp(CylinderMesh, FVector(0.0f, 0.0f, 5.0f), FVector(12.0f, 12.0f, 0.12f), FLinearColor(0.84f, 0.80f, 0.72f), false);
	AddProp(CylinderMesh, FVector(0.0f, 0.0f, 14.0f), FVector(3.2f, 3.2f, 0.16f), FLinearColor(0.92f, 0.86f, 0.74f), true);

	// 12 perimeter stylized colonnade pillars + glowing orbs + accent walls
	const int32 NumPillars = 12;
	for (int32 i = 0; i < NumPillars; ++i)
	{
		const float Angle = (2.0f * PI * i) / NumPillars;
		const FVector PillarPos(FMath::Cos(Angle) * 780.0f, FMath::Sin(Angle) * 780.0f, 180.0f);
		const FLinearColor PillarColor = (i % 2 == 0) ? FLinearColor(0.90f, 0.88f, 0.84f) : FLinearColor(0.45f, 0.62f, 0.88f);
		AddProp(CylinderMesh, PillarPos, FVector(0.75f, 0.75f, 3.6f), PillarColor, true);
		AddProp(SphereMesh, PillarPos + FVector(0.0f, 0.0f, 215.0f), FVector(0.65f, 0.65f, 0.65f), FLinearColor(0.98f, 0.78f, 0.35f), false);
	}

	// Stylized distant skyline blocks around the plaza
	for (int32 i = 0; i < 16; ++i)
	{
		const float Angle = (2.0f * PI * i) / 16.0f + 0.15f;
		const float Dist = 1450.0f + (i % 3) * 260.0f;
		const float HeightScale = 4.0f + (i % 4) * 2.2f;
		AddProp(
			CubeMesh,
			FVector(FMath::Cos(Angle) * Dist, FMath::Sin(Angle) * Dist, HeightScale * 50.0f),
			FVector(2.2f, 2.2f, HeightScale),
			FLinearColor(0.58f + (i % 3) * 0.08f, 0.66f, 0.82f),
			false);
	}

	// Center Hero skeletal character (high-priority, full update rate, pinned to LOD0 via SetForcedLOD(1))
	if (QuinnMesh)
	{
		HeroCharacter = NewObject<USkeletalMeshComponent>(this);
		HeroCharacter->SetSkeletalMeshAsset(QuinnMesh);
		HeroCharacter->SetRelativeLocation(FVector(0.0f, 0.0f, 22.0f));
		HeroCharacter->SetCastShadow(true);
		HeroCharacter->SetForcedLOD(1);
		HeroCharacter->bEnableUpdateRateOptimizations = false;
		HeroCharacter->SetupAttachment(RootScene);
		HeroCharacter->RegisterComponent();
		if (AttackAnim)
		{
			HeroCharacter->PlayAnimation(AttackAnim, true);
		}
		else if (IdleAnim)
		{
			HeroCharacter->PlayAnimation(IdleAnim, true);
		}
	}

	// 5 orbiting animated NPCs with URO enabled (simulating party / town NPCs)
	const int32 NumNPCs = 5;
	for (int32 i = 0; i < NumNPCs; ++i)
	{
		USkeletalMesh* NPCMesh = (i % 2 == 0) ? MannyMesh : QuinnMesh;
		if (!NPCMesh)
		{
			continue;
		}
		const float Angle = (2.0f * PI * i) / NumNPCs;
		USkeletalMeshComponent* NPC = NewObject<USkeletalMeshComponent>(this);
		NPC->SetSkeletalMeshAsset(NPCMesh);
		NPC->SetRelativeLocation(FVector(FMath::Cos(Angle) * 320.0f, FMath::Sin(Angle) * 320.0f, 12.0f));
		NPC->SetRelativeRotation(FRotator(0.0f, FMath::RadiansToDegrees(Angle) + 90.0f, 0.0f));
		NPC->SetCastShadow(true);
		NPC->bEnableUpdateRateOptimizations = true;
		NPC->SetupAttachment(RootScene);
		NPC->RegisterComponent();
		if (JogAnim)
		{
			NPC->PlayAnimation(JogAnim, true);
		}
		OrbitingCharacters.Add(NPC);
	}

	if (SkyLight)
	{
		SkyLight->RecaptureSky();
	}

	if (UGameInstance* GI = GetGameInstance())
	{
		if (UUnrealEmbedSubsystem* EmbedSub = GI->GetSubsystem<UUnrealEmbedSubsystem>())
		{
			EmbedSub->OnHostMessage.AddDynamic(this, &ALowSpecBenchActor::HandleEmbedHostMessage);
			EmbedSub->FlushPendingHostMessages();
		}
	}
}

void ALowSpecBenchActor::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	if (UGameInstance* GI = GetGameInstance())
	{
		if (UUnrealEmbedSubsystem* EmbedSub = GI->GetSubsystem<UUnrealEmbedSubsystem>())
		{
			EmbedSub->OnHostMessage.RemoveDynamic(this, &ALowSpecBenchActor::HandleEmbedHostMessage);
		}
	}
	Super::EndPlay(EndPlayReason);
}

void ALowSpecBenchActor::HandleEmbedHostMessage(const FString& Target, const FString& Method, const FString& Payload)
{
	if (!Target.Equals(TEXT("LowSpecBench"), ESearchCase::IgnoreCase))
	{
		return;
	}

	auto SendStateChanged = [this]()
	{
		FUnrealEmbedBridge::SendMessageToHost(
			TEXT("LowSpecBench"),
			TEXT("stateChanged"),
			FString::Printf(
				TEXT("{\"animation\":\"%s\",\"orbitSpeed\":%s,\"cameraRadius\":%s,\"shadows\":%s}"),
				*FUnrealEmbedBridge::EscapeJsonString(CurrentHeroAnim),
				*FUnrealEmbedBridge::FormatJsonNumber(OrbitSpeedMultiplier, 2),
				*FUnrealEmbedBridge::FormatJsonNumber(CameraRadius, 0),
				(SunLight && SunLight->CastShadows) ? TEXT("true") : TEXT("false")));
	};

	if (Method.Equals(TEXT("setAnimation"), ESearchCase::IgnoreCase))
	{
		UAnimSequence* Chosen = nullptr;
		FString RequestedAnimName;
		bool bKnownAnimation = false;
		if (Payload.Equals(TEXT("attack"), ESearchCase::IgnoreCase))
		{
			Chosen = AttackAnim;
			RequestedAnimName = TEXT("attack");
			bKnownAnimation = true;
		}
		else if (Payload.Equals(TEXT("jog"), ESearchCase::IgnoreCase))
		{
			Chosen = JogAnim;
			RequestedAnimName = TEXT("jog");
			bKnownAnimation = true;
		}
		else if (Payload.Equals(TEXT("idle"), ESearchCase::IgnoreCase))
		{
			Chosen = IdleAnim;
			RequestedAnimName = TEXT("idle");
			bKnownAnimation = true;
		}

		if (!Chosen)
		{
			UE_LOG(LogTemp, Warning, TEXT("LowSpecBench: setAnimation failed (%s) for payload '%s'"),
				bKnownAnimation ? TEXT("animation asset not loaded") : TEXT("unknown animation"),
				*Payload);
			FUnrealEmbedBridge::SendMessageToHost(
				TEXT("LowSpecBench"),
				TEXT("error"),
				FString::Printf(
					TEXT("{\"method\":\"setAnimation\",\"error\":\"%s\",\"requested\":\"%s\"}"),
					bKnownAnimation ? TEXT("animation_asset_missing") : TEXT("unknown_animation"),
					*FUnrealEmbedBridge::EscapeJsonString(Payload)));
			return;
		}

		CurrentHeroAnim = RequestedAnimName;
		if (HeroCharacter)
		{
			HeroCharacter->PlayAnimation(Chosen, true);
		}
		for (USkeletalMeshComponent* NPC : OrbitingCharacters)
		{
			if (NPC)
			{
				NPC->PlayAnimation(Chosen, true);
			}
		}

		SendStateChanged();
	}
	else if (Method.Equals(TEXT("setCameraZoom"), ESearchCase::IgnoreCase))
	{
		if (Payload.Equals(TEXT("close"), ESearchCase::IgnoreCase))
		{
			CameraRadius = 320.0f;
			CameraHeight = 165.0f;
		}
		else if (Payload.Equals(TEXT("far"), ESearchCase::IgnoreCase))
		{
			CameraRadius = 920.0f;
			CameraHeight = 360.0f;
		}
		else
		{
			CameraRadius = 640.0f;
			CameraHeight = 250.0f;
		}

		SendStateChanged();
	}
	else if (Method.Equals(TEXT("setOrbitSpeed"), ESearchCase::IgnoreCase))
	{
		const float ParsedSpeed = FCString::Atof(*Payload);
		OrbitSpeedMultiplier = FMath::IsFinite(ParsedSpeed) ? FMath::Clamp(ParsedSpeed, 0.0f, 3.0f) : 1.0f;
		SendStateChanged();
	}
	else if (Method.Equals(TEXT("setShadows"), ESearchCase::IgnoreCase))
	{
		const bool bEnableShadows = Payload.Equals(TEXT("true"), ESearchCase::IgnoreCase) || Payload.Equals(TEXT("1"));
		if (SunLight)
		{
			SunLight->SetCastShadows(bEnableShadows);
		}
		SendStateChanged();
	}
}

void ALowSpecBenchActor::Tick(float DeltaTime)
{
	Super::Tick(DeltaTime);

	ElapsedTime += DeltaTime * OrbitSpeedMultiplier;

	// Orbit camera smoothly around the plaza and animated characters
	const float CamAngle = ElapsedTime * 0.35f;
	const float CamHeight = CameraHeight + FMath::Sin(ElapsedTime * 0.5f) * 35.0f;
	const FVector CamLoc(FMath::Cos(CamAngle) * CameraRadius, FMath::Sin(CamAngle) * CameraRadius, CamHeight);
	const FRotator CamRot = (FVector(0.0f, 0.0f, 110.0f) - CamLoc).Rotation();
	if (BenchCamera)
	{
		BenchCamera->SetRelativeLocation(CamLoc);
		BenchCamera->SetRelativeRotation(CamRot);
	}

	// Move orbiting NPCs around the central dais
	const int32 NumNPCs = OrbitingCharacters.Num();
	for (int32 i = 0; i < NumNPCs; ++i)
	{
		if (USkeletalMeshComponent* NPC = OrbitingCharacters[i])
		{
			const float BaseAngle = (2.0f * PI * i) / FMath::Max(1, NumNPCs);
			const float Angle = BaseAngle + ElapsedTime * 0.65f;
			const float Radius = 290.0f + (i % 2) * 90.0f;
			NPC->SetRelativeLocation(FVector(FMath::Cos(Angle) * Radius, FMath::Sin(Angle) * Radius, 12.0f));
			NPC->SetRelativeRotation(FRotator(0.0f, FMath::RadiansToDegrees(Angle) + 90.0f, 0.0f));
		}
	}
}
