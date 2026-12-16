// Copyright Epic Games, Inc. All Rights Reserved.
// Use of this file is governed by the Unreal Engine End User License Agreement in LICENSE.txt (https://www.unrealengine.com/eula), unless a custom license from Epic governs your use.

#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "MobileParityBenchActor.generated.h"

class UCameraComponent;
class UPointLightComponent;
class UStaticMesh;
class UMaterialInterface;

UCLASS()
class MOBILEPARITYBENCH_API AMobileParityBenchActor : public AActor
{
	GENERATED_BODY()

public:
	AMobileParityBenchActor();
	virtual void BeginPlay() override;
	virtual void Tick(float DeltaTime) override;

private:
	void UpdateCameraPose(float AzimuthOffsetDeg, float HeightOffset);
	void SpawnFallbackScene();
	void SetupMegaLightsBenchScene();

	UPROPERTY(VisibleAnywhere, Category = "Bench")
	TObjectPtr<USceneComponent> RootScene;

	UPROPERTY(VisibleAnywhere, Category = "Bench")
	TObjectPtr<UCameraComponent> BenchCamera;

	UPROPERTY()
	TObjectPtr<UStaticMesh> CubeMesh;

	UPROPERTY()
	TObjectPtr<UStaticMesh> CylinderMesh;

	UPROPERTY()
	TObjectPtr<UStaticMesh> SphereMesh;

	UPROPERTY()
	TObjectPtr<UStaticMesh> PlaneMesh;

	UPROPERTY()
	TObjectPtr<UMaterialInterface> BaseShapeMat;

	float ElapsedTime = 0.0f;
	float CameraRadius = 540.0f;
	float CameraBaseHeight = 215.0f;
	FVector LookAtTarget = FVector(80.0f, 0.0f, 155.0f);

	bool bFreezeCamera = false;
	float FixedCameraAngleDeg = 0.0f;
	bool bHideHUD = false;
	bool bMegaLightsBench = false;

	UPROPERTY()
	TArray<TObjectPtr<UPointLightComponent>> OrbitingMegaLights;

	bool bAutoScreenshot = false;
	FString AutoScreenshotPath;
	int32 AutoScreenshotFrame = 60;
	bool bAutoExitAfterScreenshot = false;

	int32 TickFrameCount = 0;
	bool bScreenshotRequested = false;
	int32 FramesAfterScreenshot = 0;
};
