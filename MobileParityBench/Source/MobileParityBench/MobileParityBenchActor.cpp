// Copyright Epic Games, Inc. All Rights Reserved.
// Use of this file is governed by the Unreal Engine End User License Agreement in LICENSE.txt (https://www.unrealengine.com/eula), unless a custom license from Epic governs your use.

#include "MobileParityBenchActor.h"
#include "Camera/CameraComponent.h"
#include "Components/DirectionalLightComponent.h"
#include "Components/SkyLightComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/StaticMeshActor.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/PlayerController.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformMisc.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialInterface.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"
#include "UObject/ConstructorHelpers.h"
#include "UnrealClient.h"

AMobileParityBenchActor::AMobileParityBenchActor()
{
	PrimaryActorTick.bCanEverTick = true;

	RootScene = CreateDefaultSubobject<USceneComponent>(TEXT("RootScene"));
	RootScene->SetMobility(EComponentMobility::Static);
	SetRootComponent(RootScene);

	BenchCamera = CreateDefaultSubobject<UCameraComponent>(TEXT("BenchCamera"));
	BenchCamera->SetupAttachment(RootScene);
	BenchCamera->SetFieldOfView(60.0f);
	BenchCamera->SetRelativeLocation(FVector(-540.0f, 0.0f, 215.0f));
	BenchCamera->SetRelativeRotation((LookAtTarget - FVector(-540.0f, 0.0f, 215.0f)).Rotation());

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
}

void AMobileParityBenchActor::BeginPlay()
{
	Super::BeginPlay();

	const TCHAR* CmdLine = FCommandLine::Get();
	bFreezeCamera = FParse::Param(CmdLine, TEXT("FreezeCamera"));
	if (FParse::Value(CmdLine, TEXT("FixedCameraAngle="), FixedCameraAngleDeg))
	{
		bFreezeCamera = true;
	}
	bHideHUD = FParse::Param(CmdLine, TEXT("HideHUD"));

	bAutoScreenshot = FParse::Value(CmdLine, TEXT("AutoScreenshot="), AutoScreenshotPath);
	int32 RequestedFrame = AutoScreenshotFrame;
	if (FParse::Value(CmdLine, TEXT("AutoScreenshotFrame="), RequestedFrame))
	{
		AutoScreenshotFrame = FMath::Max(1, RequestedFrame);
	}
	bAutoExitAfterScreenshot = FParse::Param(CmdLine, TEXT("AutoExitAfterScreenshot"));

	// Apply deterministic initial pose before first frame renders
	UpdateCameraPose(bFreezeCamera ? FixedCameraAngleDeg : 0.0f, 0.0f);

	UWorld* World = GetWorld();
	if (World)
	{
		if (APlayerController* PC = World->GetFirstPlayerController())
		{
			if (PC->GetViewTarget() != this)
			{
				PC->SetViewTarget(this);
			}
		}

		// Detect whether the saved map already contains placed Nanite / static meshes
		int32 PlacedMeshCount = 0;
		int32 NaniteMeshCount = 0;
		for (TActorIterator<AStaticMeshActor> It(World); It; ++It)
		{
			if (const UStaticMeshComponent* SMC = It->GetStaticMeshComponent())
			{
				if (const UStaticMesh* SM = SMC->GetStaticMesh())
				{
					++PlacedMeshCount;
					if (SM->HasValidNaniteData())
					{
						++NaniteMeshCount;
					}
				}
			}
		}

		UE_LOG(LogTemp, Warning, TEXT("MobileParityBenchActor: PlacedStaticMeshes=%d NaniteMeshes=%d FreezeCamera=%d FixedAngle=%.1f AutoScreenshot=%d Frame=%d"),
			PlacedMeshCount, NaniteMeshCount, bFreezeCamera ? 1 : 0, FixedCameraAngleDeg, bAutoScreenshot ? 1 : 0, AutoScreenshotFrame);

		if (PlacedMeshCount < 3)
		{
			UE_LOG(LogTemp, Warning, TEXT("MobileParityBenchActor: Map has < 3 placed meshes; spawning fallback Cornell-atrium props."));
			SpawnFallbackScene();
		}
	}
}

void AMobileParityBenchActor::UpdateCameraPose(float AzimuthOffsetDeg, float HeightOffset)
{
	if (!BenchCamera)
	{
		return;
	}

	// Azimuth 0 deg sits on the open front (-X) looking straight into the Cornell atrium (+X)
	const float AzimuthRad = PI + FMath::DegreesToRadians(AzimuthOffsetDeg);
	const FVector CamLoc(
		FMath::Cos(AzimuthRad) * CameraRadius,
		FMath::Sin(AzimuthRad) * CameraRadius,
		CameraBaseHeight + HeightOffset);
	const FRotator CamRot = (LookAtTarget - CamLoc).Rotation();

	BenchCamera->SetRelativeLocation(CamLoc);
	BenchCamera->SetRelativeRotation(CamRot);
}

void AMobileParityBenchActor::SpawnFallbackScene()
{
	UDirectionalLightComponent* Sun = NewObject<UDirectionalLightComponent>(this, TEXT("FallbackSun"));
	Sun->SetMobility(EComponentMobility::Movable);
	Sun->SetRelativeRotation(FRotator(-48.0f, -55.0f, 0.0f));
	Sun->SetIntensity(6.0f);
	Sun->SetLightColor(FLinearColor(1.0f, 0.95f, 0.86f));
	Sun->CastShadows = true;
	Sun->SetupAttachment(RootScene);
	Sun->RegisterComponent();

	USkyLightComponent* Sky = NewObject<USkyLightComponent>(this, TEXT("FallbackSky"));
	Sky->SetMobility(EComponentMobility::Movable);
	Sky->SetRealTimeCapture(true);
	Sky->SetIntensity(1.0f);
	Sky->CastShadows = true;
	Sky->SetupAttachment(RootScene);
	Sky->RegisterComponent();

	auto AddFallbackProp = [this](UStaticMesh* Mesh, const FVector& Loc, const FVector& Scale, const FLinearColor& Color)
	{
		if (!Mesh)
		{
			return;
		}
		UStaticMeshComponent* Comp = NewObject<UStaticMeshComponent>(this);
		Comp->SetStaticMesh(Mesh);
		Comp->SetMobility(EComponentMobility::Static);
		Comp->SetCastShadow(true);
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

	// Fallback Cornell-box enclosure + central sculpture + colonnade
	AddFallbackProp(PlaneMesh, FVector(0.0f, 0.0f, 0.0f), FVector(12.0f, 12.0f, 1.0f), FLinearColor(0.72f, 0.69f, 0.63f));
	AddFallbackProp(CubeMesh, FVector(0.0f, -600.0f, 280.0f), FVector(12.0f, 0.35f, 5.6f), FLinearColor(0.85f, 0.06f, 0.05f));
	AddFallbackProp(CubeMesh, FVector(0.0f, 600.0f, 280.0f), FVector(12.0f, 0.35f, 5.6f), FLinearColor(0.06f, 0.16f, 0.88f));
	AddFallbackProp(CubeMesh, FVector(600.0f, 0.0f, 280.0f), FVector(0.35f, 12.0f, 5.6f), FLinearColor(0.72f, 0.69f, 0.63f));
	AddFallbackProp(CubeMesh, FVector(400.0f, 0.0f, 560.0f), FVector(4.0f, 12.0f, 0.35f), FLinearColor(0.72f, 0.69f, 0.63f));
	AddFallbackProp(SphereMesh, FVector(0.0f, 0.0f, 130.0f), FVector(2.0f, 2.0f, 2.0f), FLinearColor(0.90f, 0.89f, 0.87f));

	const float ColX[4] = { -320.0f, -80.0f, 160.0f, 400.0f };
	for (int32 i = 0; i < 4; ++i)
	{
		AddFallbackProp(CylinderMesh, FVector(ColX[i], -430.0f, 270.0f), FVector(0.7f, 0.7f, 5.4f), FLinearColor(0.90f, 0.89f, 0.87f));
		AddFallbackProp(CylinderMesh, FVector(ColX[i], 430.0f, 270.0f), FVector(0.7f, 0.7f, 5.4f), FLinearColor(0.90f, 0.89f, 0.87f));
	}
}

void AMobileParityBenchActor::Tick(float DeltaTime)
{
	Super::Tick(DeltaTime);

	++TickFrameCount;

	if (bFreezeCamera)
	{
		UpdateCameraPose(FixedCameraAngleDeg, 0.0f);
	}
	else
	{
		ElapsedTime += DeltaTime;
		const float SweepDeg = FMath::Sin(ElapsedTime * 0.35f) * 38.0f;
		const float HeightWave = FMath::Sin(ElapsedTime * 0.55f) * 32.0f;
		UpdateCameraPose(SweepDeg, HeightWave);
	}

	if (bAutoScreenshot)
	{
		if (!bScreenshotRequested && TickFrameCount >= AutoScreenshotFrame)
		{
			const FString ParentDir = FPaths::GetPath(AutoScreenshotPath);
			if (!ParentDir.IsEmpty())
			{
				IFileManager::Get().MakeDirectory(*ParentDir, true);
			}

			UE_LOG(LogTemp, Warning, TEXT("UE_MOBILE_PARITY_SCREENSHOT: Requesting screenshot at Frame=%d Path=%s ShowUI=%d"),
				TickFrameCount, *AutoScreenshotPath, (!bHideHUD) ? 1 : 0);

			FScreenshotRequest::RequestScreenshot(AutoScreenshotPath, !bHideHUD, /*bAddFilenameSuffix=*/false);
			bScreenshotRequested = true;
			FramesAfterScreenshot = 0;
		}
		else if (bScreenshotRequested && bAutoExitAfterScreenshot)
		{
			++FramesAfterScreenshot;
			// Wait at least 2 frames after requesting screenshot and until the screenshot request finishes processing
			if ((FramesAfterScreenshot >= 2 && !FScreenshotRequest::IsScreenshotRequested()) || FramesAfterScreenshot >= 12)
			{
				UE_LOG(LogTemp, Warning, TEXT("UE_MOBILE_PARITY_SCREENSHOT: Exiting cleanly %d frames after screenshot request (Path=%s)."),
					FramesAfterScreenshot, *AutoScreenshotPath);
				FPlatformMisc::RequestExit(false);
			}
		}
	}
}
