// Copyright Epic Games, Inc. All Rights Reserved.
// Use of this file is governed by the Unreal Engine End User License Agreement in LICENSE.txt (https://www.unrealengine.com/eula), unless a custom license from Epic governs your use.

#include "LowSpecBenchGameMode.h"
#include "LowSpecBenchActor.h"
#include "LowSpecBenchHUD.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"

ALowSpecBenchGameMode::ALowSpecBenchGameMode()
{
	DefaultPawnClass = nullptr;
	HUDClass = ALowSpecBenchHUD::StaticClass();
}

void ALowSpecBenchGameMode::StartPlay()
{
	Super::StartPlay();

	if (UWorld* World = GetWorld())
	{
		FActorSpawnParameters SpawnParams;
		SpawnParams.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		ALowSpecBenchActor* BenchActor = World->SpawnActor<ALowSpecBenchActor>(
			ALowSpecBenchActor::StaticClass(),
			FVector::ZeroVector,
			FRotator::ZeroRotator,
			SpawnParams);

		if (BenchActor)
		{
			if (APlayerController* PC = World->GetFirstPlayerController())
			{
				PC->SetViewTarget(BenchActor);
			}
		}
	}
}
