// Copyright Epic Games, Inc. All Rights Reserved.
// Use of this file is governed by the Unreal Engine End User License Agreement in LICENSE.txt (https://www.unrealengine.com/eula), unless a custom license from Epic governs your use.

#pragma once

#include "CoreMinimal.h"
#include "GameFramework/HUD.h"
#include "MobileParityBenchHUD.generated.h"

UCLASS()
class MOBILEPARITYBENCH_API AMobileParityBenchHUD : public AHUD
{
	GENERATED_BODY()

public:
	virtual void BeginPlay() override;
	virtual void DrawHUD() override;

private:
	void LogStartupCapabilities();
	static void EmitParityLog(const TCHAR* AndroidTag, const FString& Line);
	static FString ReadCVarValue(const TCHAR* CVarName);
	static int32 ReadCVarInt(const TCHAR* CVarName, int32 DefaultValue = -1);

	bool bShowDebugOverlay = true;
	bool bLoggedStartupCaps = false;
	bool bLoggedInitialBench = false;

	double LastLogTime = 0.0;
	double WindowStartTime = 0.0;
	int32 WindowFrames = 0;
	float SmoothedFPS = 0.0f;
	float WindowAvgMs = 0.0f;
	float WindowMinMs = 999.0f;
	float WindowMaxMs = 0.0f;
	int64 TotalFrames = 0;
};
