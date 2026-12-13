// Copyright Epic Games, Inc. All Rights Reserved.
// Use of this file is governed by the Unreal Engine End User License Agreement in LICENSE.txt (https://www.unrealengine.com/eula), unless a custom license from Epic governs your use.

#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "LowSpecBenchActor.generated.h"

class UCameraComponent;
class UDirectionalLightComponent;
class USkyLightComponent;
class UStaticMesh;
class USkeletalMesh;
class UAnimSequence;
class UMaterialInterface;
class USkeletalMeshComponent;

UCLASS()
class ALowSpecBenchActor : public AActor
{
	GENERATED_BODY()

public:
	ALowSpecBenchActor();
	virtual void BeginPlay() override;
	virtual void Tick(float DeltaTime) override;

private:
	UPROPERTY()
	TObjectPtr<USceneComponent> RootScene;

	UPROPERTY()
	TObjectPtr<UCameraComponent> BenchCamera;

	UPROPERTY()
	TObjectPtr<UDirectionalLightComponent> SunLight;

	UPROPERTY()
	TObjectPtr<USkyLightComponent> SkyLight;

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

	UPROPERTY()
	TObjectPtr<USkeletalMesh> QuinnMesh;

	UPROPERTY()
	TObjectPtr<USkeletalMesh> MannyMesh;

	UPROPERTY()
	TObjectPtr<UAnimSequence> JogAnim;

	UPROPERTY()
	TObjectPtr<UAnimSequence> AttackAnim;

	UPROPERTY()
	TObjectPtr<UAnimSequence> IdleAnim;

	UPROPERTY()
	TArray<TObjectPtr<USkeletalMeshComponent>> OrbitingCharacters;

	float ElapsedTime = 0.0f;
};
