// Copyright Epic Games, Inc. All Rights Reserved.
// Use of this file is governed by the Unreal Engine End User License Agreement in LICENSE.txt (https://www.unrealengine.com/eula), unless a custom license from Epic governs your use.

#pragma once

#include "CoreMinimal.h"
#include "GameFramework/GameModeBase.h"
#include "LowSpecBenchGameMode.generated.h"

UCLASS()
class ALowSpecBenchGameMode : public AGameModeBase
{
	GENERATED_BODY()

public:
	ALowSpecBenchGameMode();
	virtual void StartPlay() override;
};
