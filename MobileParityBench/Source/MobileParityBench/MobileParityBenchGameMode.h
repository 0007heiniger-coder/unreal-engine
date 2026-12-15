// Copyright Epic Games, Inc. All Rights Reserved.
// Use of this file is governed by the Unreal Engine End User License Agreement in LICENSE.txt (https://www.unrealengine.com/eula), unless a custom license from Epic governs your use.

#pragma once

#include "CoreMinimal.h"
#include "GameFramework/GameModeBase.h"
#include "MobileParityBenchGameMode.generated.h"

class AMobileParityBenchActor;

UCLASS()
class MOBILEPARITYBENCH_API AMobileParityBenchGameMode : public AGameModeBase
{
	GENERATED_BODY()

public:
	AMobileParityBenchGameMode();
	virtual void StartPlay() override;
	virtual void PostLogin(APlayerController* NewPlayer) override;

private:
	AMobileParityBenchActor* FindOrSpawnBenchActor();

	UPROPERTY()
	TObjectPtr<AMobileParityBenchActor> CachedBenchActor;
};
