// Copyright Epic Games, Inc. All Rights Reserved.
// Use of this file is governed by the Unreal Engine End User License Agreement in LICENSE.txt (https://www.unrealengine.com/eula), unless a custom license from Epic governs your use.

#include "MobileParityBenchGameMode.h"
#include "MobileParityBenchActor.h"
#include "MobileParityBenchHUD.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/PlayerController.h"

AMobileParityBenchGameMode::AMobileParityBenchGameMode()
{
	DefaultPawnClass = nullptr;
	HUDClass = AMobileParityBenchHUD::StaticClass();
}

AMobileParityBenchActor* AMobileParityBenchGameMode::FindOrSpawnBenchActor()
{
	if (IsValid(CachedBenchActor))
	{
		return CachedBenchActor;
	}

	UWorld* World = GetWorld();
	if (!World)
	{
		return nullptr;
	}

	for (TActorIterator<AMobileParityBenchActor> It(World); It; ++It)
	{
		if (IsValid(*It))
		{
			CachedBenchActor = *It;
			return CachedBenchActor;
		}
	}

	FActorSpawnParameters SpawnParams;
	SpawnParams.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	CachedBenchActor = World->SpawnActor<AMobileParityBenchActor>(
		AMobileParityBenchActor::StaticClass(),
		FVector::ZeroVector,
		FRotator::ZeroRotator,
		SpawnParams);

	return CachedBenchActor;
}

void AMobileParityBenchGameMode::StartPlay()
{
	Super::StartPlay();

	AMobileParityBenchActor* BenchActor = FindOrSpawnBenchActor();
	if (BenchActor)
	{
		if (UWorld* World = GetWorld())
		{
			if (APlayerController* PC = World->GetFirstPlayerController())
			{
				PC->SetViewTarget(BenchActor);
			}
		}
	}
}

void AMobileParityBenchGameMode::PostLogin(APlayerController* NewPlayer)
{
	Super::PostLogin(NewPlayer);

	if (NewPlayer)
	{
		if (AMobileParityBenchActor* BenchActor = FindOrSpawnBenchActor())
		{
			NewPlayer->SetViewTarget(BenchActor);
		}
	}
}
