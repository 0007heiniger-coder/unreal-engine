// Copyright Epic Games, Inc. All Rights Reserved.
// Use of this file is governed by the Unreal Engine End User License Agreement in LICENSE.txt (https://www.unrealengine.com/eula), unless a custom license from Epic governs your use.

#pragma once

#include "CoreMinimal.h"
#include "GameFramework/HUD.h"
#include "MobileParityBenchHUD.generated.h"

struct FMobileTierSpec
{
	FString Name;
	bool bRequiresNanite = false;
	bool bRequiresLumen = false;
	int32 Nanite = 0;
	int32 GIQuality = 0;
	int32 ReflQuality = 0;
	int32 DGIMethod = 0;
	int32 ReflMethod = 0;
	int32 LumenDiffAllow = 0;
	int32 LumenReflAllow = 0;
	int32 FinalGatherMethod = 0;
	int32 SurfaceAtlasSize = 1024;
	int32 GlobalSDFRes = 128;
	int32 IFGGridRes = 48;
	int32 IFGProbeRes = 8;
	int32 IFGOccProbeRes = 8;
	int32 IFGAtlasProbes = 64;
	int32 IFGBudget = 50;
	int32 SPGDownsample = 16;
	int32 ShortRangeAO = 0;
	int32 VSM = 0;
	int32 TSRHistorySP = 100;
	int32 ScreenPct = 100;
	int32 SSRQuality = 0;
	int32 DFAO = 0;
	int32 DFShadow = 0;
	int32 MegaLightsAllowed = 0;
	int32 MegaLightsSamples = 2;
	int32 MegaLightsAllowNoHWRT = 0;
	int32 DynamicResMode = 0;
	float DynamicResBudgetMs = 33.3f;
	float DynamicResMinSP = 55.0f;
	float DynamicResMaxSP = 90.0f;
};

struct FMobileTierResult
{
	FString TierName;
	float AvgFPS = 0.0f;
	float AvgMs = 0.0f;
	float MinMs = 0.0f;
	float MaxMs = 0.0f;
	float P95Ms = 0.0f;
	float P99Ms = 0.0f;
	float AvgGpuMs = 0.0f;
	float AvgDrsSP = 100.0f;
	float MinDrsSP = 100.0f;
	float MaxDrsSP = 100.0f;
	double UsedMB = 0.0;
	double PeakUsedMB = 0.0;
	int32 ResX = 0;
	int32 ResY = 0;
	int32 ScreenPct = 100;
	int32 DrsActive = 0;
	int32 NaniteActive = 0;
	int32 LumenGI = 0;
	int32 LumenRefl = 0;
	int32 VSM = 0;
	int32 MegaLights = 0;
	FString SummaryLine;
};

UCLASS()
class MOBILEPARITYBENCH_API AMobileParityBenchHUD : public AHUD
{
	GENERATED_BODY()

public:
	virtual void BeginPlay() override;
	virtual void DrawHUD() override;

private:
	void LogStartupCapabilities();
	void InitTierLadder();
	void ApplyTier(int32 TierIndex);
	void UpdateAutoCycle(double Now, float FrameMs, float GpuMs, double UsedMB, double PeakUsedMB, int32 ResX, int32 ResY, bool bNaniteActive, bool bLumenGI);
	static void SetCVarInt(const TCHAR* CVarName, int32 Value);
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

	// Round 2/3 in-app auto-cycling tier benchmark (enabled in Test builds or via -AutoCycleTiers / -MegaLightsBench)
	bool bAutoCycleTiers = false;
	bool bMegaLightsBench = false;
	bool bTierCycleFinished = false;
	TArray<FMobileTierSpec> TierLadder;
	TArray<FMobileTierResult> TierResults;
	int32 CurrentTierIndex = -1;
	double TierStartTime = 0.0;
	double TierMeasureStartTime = 0.0;
	int32 TierWarmupFrames = 0;
	int32 TierMeasureFrames = 0;
	bool bInTierMeasure = false;
	double TierSumMs = 0.0;
	double TierSumGpuMs = 0.0;
	int32 TierGpuSamples = 0;
	double TierSumDrsSP = 0.0;
	float TierMinDrsSP = 999.0f;
	float TierMaxDrsSP = 0.0f;
	int32 TierDrsSamples = 0;
	TArray<float> TierFrameMsSamples;
	float TierMinMs = 999.0f;
	float TierMaxMs = 0.0f;
	double TierPeakMB = 0.0;
};
