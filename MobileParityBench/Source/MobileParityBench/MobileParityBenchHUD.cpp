// Copyright Epic Games, Inc. All Rights Reserved.
// Use of this file is governed by the Unreal Engine End User License Agreement in LICENSE.txt (https://www.unrealengine.com/eula), unless a custom license from Epic governs your use.

#include "MobileParityBenchHUD.h"
#include "DataDrivenShaderPlatformInfo.h"
#include "DeviceProfiles/DeviceProfile.h"
#include "DeviceProfiles/DeviceProfileManager.h"
#include "Engine/Canvas.h"
#include "Engine/Engine.h"
#include "Engine/Font.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformMemory.h"
#include "HAL/PlatformMisc.h"
#include "HAL/PlatformTime.h"
#include "Misc/App.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "RHI.h"
#include "RHIGlobals.h"
#include "RHIStrings.h"
#include "RenderUtils.h"
#include "SceneManagement.h"

#include <cstdio>

#if PLATFORM_ANDROID
#include <android/log.h>
#endif

#if PLATFORM_APPLE
#include <os/log.h>
#endif

void AMobileParityBenchHUD::BeginPlay()
{
	Super::BeginPlay();

	if (FParse::Param(FCommandLine::Get(), TEXT("HideHUD")))
	{
		bShowDebugOverlay = false;
	}
}

void AMobileParityBenchHUD::EmitParityLog(const TCHAR* AndroidTag, const FString& Line)
{
#if PLATFORM_ANDROID
	__android_log_print(ANDROID_LOG_INFO, TCHAR_TO_UTF8(AndroidTag), "%s", TCHAR_TO_UTF8(*Line));
#elif PLATFORM_APPLE
	// %{public}s ensures iOS/macOS unified syslog does not redact telemetry in Shipping builds
	os_log(OS_LOG_DEFAULT, "%{public}s", TCHAR_TO_UTF8(*Line));
	std::fprintf(stderr, "%s\n", TCHAR_TO_UTF8(*Line));
	std::fflush(stderr);
	FPlatformMisc::LowLevelOutputDebugString(*(Line + TEXT("\n")));
#else
	std::fprintf(stderr, "%s\n", TCHAR_TO_UTF8(*Line));
	std::fflush(stderr);
	FPlatformMisc::LowLevelOutputDebugString(*(Line + TEXT("\n")));
#endif
	UE_LOG(LogTemp, Warning, TEXT("%s"), *Line);
}

FString AMobileParityBenchHUD::ReadCVarValue(const TCHAR* CVarName)
{
	if (const IConsoleVariable* CVar = IConsoleManager::Get().FindConsoleVariable(CVarName))
	{
		return CVar->GetString();
	}
	return TEXT("NA");
}

int32 AMobileParityBenchHUD::ReadCVarInt(const TCHAR* CVarName, int32 DefaultValue)
{
	if (const IConsoleVariable* CVar = IConsoleManager::Get().FindConsoleVariable(CVarName))
	{
		return CVar->GetInt();
	}
	return DefaultValue;
}

void AMobileParityBenchHUD::LogStartupCapabilities()
{
	UDeviceProfile* ActiveProfile = UDeviceProfileManager::Get().GetActiveProfile();
	const FString ProfileName = ActiveProfile ? ActiveProfile->GetName() : TEXT("Unknown");
	const FString RHIName = FApp::GetGraphicsRHI();
	const FString GPUName = GRHIAdapterName;

	const EShaderPlatform SP = GMaxRHIShaderPlatform;
	const FString ShaderPlatformStr = LexToString(SP, /*bError=*/false);
	const FString ShaderFormatStr = LegacyShaderPlatformToShaderFormat(SP).ToString();

	FString FeatureLevelStr;
	GetFeatureLevelName(GMaxRHIFeatureLevel, FeatureLevelStr);

	const int32 bPSUAVs = GRHISupportsPixelShaderUAVs ? 1 : 0;
	const int32 bWaveOps = GRHISupportsWaveOperations ? 1 : 0;
	const int32 bScalarBlock = GRHISupportsScalarBlockLayout ? 1 : 0;

	const int32 bDDSupportsNanite = FDataDrivenShaderPlatformInfo::GetSupportsNanite(SP) ? 1 : 0;
	const int32 bDDUInt64ImageAtomics = FDataDrivenShaderPlatformInfo::GetSupportsUInt64ImageAtomics(SP) ? 1 : 0;
	const int32 bDDNaniteVis32 = FDataDrivenShaderPlatformInfo::GetSupportsNaniteVisBufferAtomics32(SP) ? 1 : 0;

	const int32 bNaniteVis32 = NaniteUsesVisBufferAtomics32(SP) ? 1 : 0;
	const int32 bNaniteAtomics = NaniteAtomicsSupported(SP) ? 1 : 0;
	const int32 bUseNanite = UseNanite(SP) ? 1 : 0;
	const int32 bLumenGISupported = DoesPlatformSupportLumenGI(SP) ? 1 : 0;
	const int32 bDistanceFieldsSupported = DoesPlatformSupportDistanceFields(SP) ? 1 : 0;

	FString AndroidVulkanClause;
#if PLATFORM_ANDROID
	const int32 bVkScalar = FAndroidMisc::HasVulkanScalarBlockLayout() ? 1 : 0;
	const int32 bVkInt64 = FAndroidMisc::HasVulkanInt64Atomics() ? 1 : 0;
	const int32 bVkImgInt64 = FAndroidMisc::HasVulkanImageInt64Atomics() ? 1 : 0;
	const uint32 VkSubgroupMin = FAndroidMisc::GetVulkanSubgroupMinSize();
	const int32 bVkSM5Capable = FAndroidMisc::IsVulkanSM5Capable() ? 1 : 0;

	AndroidVulkanClause = FString::Printf(
		TEXT(" VkScalarBlockLayout=%d VkInt64Atomics=%d VkImageInt64Atomics=%d VkSubgroupMinSize=%u VkSM5Capable=%d"),
		bVkScalar, bVkInt64, bVkImgInt64, VkSubgroupMin, bVkSM5Capable);
#endif

	const FString CVarNanite = ReadCVarValue(TEXT("r.Nanite"));
	const FString CVarDGI = ReadCVarValue(TEXT("r.DynamicGlobalIlluminationMethod"));
	const FString CVarRefl = ReadCVarValue(TEXT("r.ReflectionMethod"));
	const FString CVarLumenDiff = ReadCVarValue(TEXT("r.Lumen.DiffuseIndirect.Allow"));
	const FString CVarLumenRefl = ReadCVarValue(TEXT("r.Lumen.Reflections.Allow"));
	const FString CVarLumenScratch = ReadCVarValue(TEXT("r.LumenScene.SurfaceCache.ScratchCopy"));
	const FString CVarLumenCompact = ReadCVarValue(TEXT("r.LumenScene.Radiosity.CompactFilteredTraceAtlas"));
	const FString CVarGDFCovAtomics = ReadCVarValue(TEXT("r.GlobalDistanceField.CoverageBufferAtomics"));
	const FString CVarVSM = ReadCVarValue(TEXT("r.Shadow.Virtual.Enable"));
	const FString CVarDF = ReadCVarValue(TEXT("r.DistanceFields"));
	const FString CVarMetalTRA = ReadCVarValue(TEXT("r.Metal.EnableTransientResourceAllocator"));
	const FString CVarScreenPct = ReadCVarValue(TEXT("r.ScreenPercentage"));
	const FString CVarMCSF = ReadCVarValue(TEXT("r.MobileContentScaleFactor"));

	// Single-line machine-parseable census
	const FString SingleLine = FString::Printf(
		TEXT("UE_MOBILE_PARITY_CAPS: Profile=%s RHI=%s GPU=\"%s\" ShaderPlatform=%s ShaderFormat=%s FeatureLevel=%s ")
		TEXT("PSUAVs=%d WaveOps=%d ScalarBlockLayout=%d SupportsNanite=%d UInt64ImageAtomics=%d SupportsNaniteVis32=%d ")
		TEXT("NaniteUsesVis32=%d NaniteAtomicsSupported=%d UseNanite=%d SupportsLumenGI=%d SupportsDistanceFields=%d%s ")
		TEXT("r.Nanite=%s r.DynamicGlobalIlluminationMethod=%s r.ReflectionMethod=%s ")
		TEXT("r.Lumen.DiffuseIndirect.Allow=%s r.Lumen.Reflections.Allow=%s ")
		TEXT("r.LumenScene.SurfaceCache.ScratchCopy=%s r.LumenScene.Radiosity.CompactFilteredTraceAtlas=%s ")
		TEXT("r.GlobalDistanceField.CoverageBufferAtomics=%s r.Shadow.Virtual.Enable=%s r.DistanceFields=%s ")
		TEXT("r.Metal.EnableTransientResourceAllocator=%s r.ScreenPercentage=%s r.MobileContentScaleFactor=%s"),
		*ProfileName, *RHIName, *GPUName, *ShaderPlatformStr, *ShaderFormatStr, *FeatureLevelStr,
		bPSUAVs, bWaveOps, bScalarBlock, bDDSupportsNanite, bDDUInt64ImageAtomics, bDDNaniteVis32,
		bNaniteVis32, bNaniteAtomics, bUseNanite, bLumenGISupported, bDistanceFieldsSupported, *AndroidVulkanClause,
		*CVarNanite, *CVarDGI, *CVarRefl,
		*CVarLumenDiff, *CVarLumenRefl,
		*CVarLumenScratch, *CVarLumenCompact,
		*CVarGDFCovAtomics, *CVarVSM, *CVarDF,
		*CVarMetalTRA, *CVarScreenPct, *CVarMCSF);

	EmitParityLog(TEXT("UE_MOBILE_PARITY_CAPS"), SingleLine);

	// Multi-line human-readable breakdown (each line tagged for grep/logcat filtering)
	EmitParityLog(TEXT("UE_MOBILE_PARITY_CAPS"), FString::Printf(
		TEXT("UE_MOBILE_PARITY_CAPS: [Platform] Profile=%s | RHI=%s | GPU=%s | ShaderPlatform=%s (%s) | FeatureLevel=%s"),
		*ProfileName, *RHIName, *GPUName, *ShaderPlatformStr, *ShaderFormatStr, *FeatureLevelStr));

	EmitParityLog(TEXT("UE_MOBILE_PARITY_CAPS"), FString::Printf(
		TEXT("UE_MOBILE_PARITY_CAPS: [RHI] GRHISupportsPixelShaderUAVs=%d | GRHISupportsWaveOperations=%d | GRHISupportsScalarBlockLayout=%d"),
		bPSUAVs, bWaveOps, bScalarBlock));

	EmitParityLog(TEXT("UE_MOBILE_PARITY_CAPS"), FString::Printf(
		TEXT("UE_MOBILE_PARITY_CAPS: [Features] GetSupportsNanite=%d | GetSupportsUInt64ImageAtomics=%d | GetSupportsNaniteVisBufferAtomics32=%d | NaniteUsesVisBufferAtomics32=%d | NaniteAtomicsSupported=%d | UseNanite=%d | DoesPlatformSupportLumenGI=%d | DoesPlatformSupportDistanceFields=%d"),
		bDDSupportsNanite, bDDUInt64ImageAtomics, bDDNaniteVis32, bNaniteVis32, bNaniteAtomics, bUseNanite, bLumenGISupported, bDistanceFieldsSupported));

#if PLATFORM_ANDROID
	EmitParityLog(TEXT("UE_MOBILE_PARITY_CAPS"), FString::Printf(
		TEXT("UE_MOBILE_PARITY_CAPS: [AndroidVulkan] HasVulkanScalarBlockLayout=%d | HasVulkanInt64Atomics=%d | HasVulkanImageInt64Atomics=%d | GetVulkanSubgroupMinSize=%u | IsVulkanSM5Capable=%d | VulkanVer=%s | VulkanDevice=%s"),
		bVkScalar, bVkInt64, bVkImgInt64, VkSubgroupMin, bVkSM5Capable, *FAndroidMisc::GetVulkanVersion(), *FAndroidMisc::GetVulkanDeviceNameString()));
#endif

	EmitParityLog(TEXT("UE_MOBILE_PARITY_CAPS"), FString::Printf(
		TEXT("UE_MOBILE_PARITY_CAPS: [CVars] r.Nanite=%s r.DGI=%s r.Refl=%s r.Lumen.Diff=%s r.Lumen.Refl=%s r.Lumen.ScratchCopy=%s r.Lumen.CompactAtlas=%s r.GDF.CovAtomics=%s r.VSM=%s r.DF=%s r.Metal.TRA=%s r.ScreenPct=%s r.MCSF=%s"),
		*CVarNanite, *CVarDGI, *CVarRefl, *CVarLumenDiff, *CVarLumenRefl,
		*CVarLumenScratch, *CVarLumenCompact, *CVarGDFCovAtomics, *CVarVSM, *CVarDF,
		*CVarMetalTRA, *CVarScreenPct, *CVarMCSF));
}

void AMobileParityBenchHUD::DrawHUD()
{
	Super::DrawHUD();

	if (!bLoggedStartupCaps)
	{
		bLoggedStartupCaps = true;
		LogStartupCapabilities();
	}

	const double Now = FPlatformTime::Seconds();
	const float FrameMs = FMath::Max(0.01f, RenderDelta * 1000.0f);
	if (WindowStartTime <= 0.0)
	{
		WindowStartTime = Now;
		LastLogTime = Now;
	}

	++WindowFrames;
	++TotalFrames;
	WindowMinMs = FMath::Min(WindowMinMs, FrameMs);
	WindowMaxMs = FMath::Max(WindowMaxMs, FrameMs);

	const double WindowDuration = Now - WindowStartTime;
	if (WindowDuration >= 0.5)
	{
		WindowAvgMs = static_cast<float>((WindowDuration * 1000.0) / FMath::Max(1, WindowFrames));
		SmoothedFPS = 1000.0f / FMath::Max(0.01f, WindowAvgMs);
		WindowStartTime = Now;
		WindowFrames = 0;
	}

	const FPlatformMemoryStats MemStats = FPlatformMemory::GetStats();
	const double UsedMB = static_cast<double>(MemStats.UsedPhysical) / (1024.0 * 1024.0);
	const double FreeMB = static_cast<double>(MemStats.AvailablePhysical) / (1024.0 * 1024.0);
	const double TotalMB = static_cast<double>(MemStats.TotalPhysical) / (1024.0 * 1024.0);
	const double PeakUsedMB = static_cast<double>(MemStats.PeakUsedPhysical) / (1024.0 * 1024.0);
	const double TexPoolMB = static_cast<double>(GTexturePoolSize) / (1024.0 * 1024.0);
	const float GpuMs = FPlatformTime::ToMilliseconds(RHIGetGPUFrameCycles());

	UDeviceProfile* ActiveProfile = UDeviceProfileManager::Get().GetActiveProfile();
	const FString ProfileName = ActiveProfile ? ActiveProfile->GetName() : TEXT("Unknown");
	const FString RHIName = FApp::GetGraphicsRHI();
	const FString GPUName = GRHIAdapterName;

	const EShaderPlatform SP = GMaxRHIShaderPlatform;
	const bool bNaniteActive = UseNanite(SP);
	const TCHAR* NaniteModeStr = TEXT("OFF");
	if (bNaniteActive)
	{
		NaniteModeStr = NaniteUsesVisBufferAtomics32(SP) ? TEXT("TWOPASS32") : TEXT("IMAGE64");
	}
	const bool bLumenGI = DoesPlatformSupportLumenGI(SP)
		&& ReadCVarInt(TEXT("r.DynamicGlobalIlluminationMethod"), 0) == 1
		&& ReadCVarInt(TEXT("r.Lumen.DiffuseIndirect.Allow"), 1) != 0;

	const int32 ResX = Canvas ? Canvas->SizeX : 0;
	const int32 ResY = Canvas ? Canvas->SizeY : 0;

	const bool bShouldEmitInitial = (!bLoggedInitialBench && (Now - LastLogTime) >= 0.5 && TotalFrames >= 10);
	const bool bShouldEmitPeriodic = ((Now - LastLogTime) >= 2.0);
	if (bShouldEmitInitial || bShouldEmitPeriodic)
	{
		bLoggedInitialBench = true;
		LastLogTime = Now;

		const float ReportAvgMs = (WindowAvgMs > 0.0f) ? WindowAvgMs : FrameMs;
		const float ReportFPS = (SmoothedFPS > 0.0f) ? SmoothedFPS : (1000.0f / FMath::Max(0.01f, FrameMs));

		const FString BenchLine = FString::Printf(
			TEXT("UE_MOBILE_PARITY_BENCH: Frame=%lld FPS=%.1f AvgMs=%.2f MinMs=%.2f MaxMs=%.2f GpuMs=%.2f Res=%dx%d UsedMB=%.1f FreeMB=%.1f TotalMB=%.1f PeakUsedMB=%.1f TexPoolMB=%.1f NaniteActive=%d NaniteMode=%s LumenGI=%d Profile=%s RHI=%s GPU=\"%s\""),
			TotalFrames,
			ReportFPS,
			ReportAvgMs,
			WindowMinMs,
			WindowMaxMs,
			GpuMs,
			ResX,
			ResY,
			UsedMB,
			FreeMB,
			TotalMB,
			PeakUsedMB,
			TexPoolMB,
			bNaniteActive ? 1 : 0,
			NaniteModeStr,
			bLumenGI ? 1 : 0,
			*ProfileName,
			*RHIName,
			*GPUName);

		EmitParityLog(TEXT("UE_MOBILE_PARITY_BENCH"), BenchLine);

		WindowMinMs = 999.0f;
		WindowMaxMs = 0.0f;
	}

	if (Canvas && bShowDebugOverlay)
	{
		UFont* Font = GEngine ? GEngine->GetLargeFont() : nullptr;
		const float Scale = 1.45f;
		const float BoxW = FMath::Max(820.0f, Canvas->SizeX * 0.78f);
		DrawRect(FLinearColor(0.0f, 0.0f, 0.0f, 0.65f), 20.0f, 20.0f, BoxW, 210.0f);

		DrawText(
			TEXT("UE 5.9 MobileParityBench (Nanite + Lumen GI/Refl + VSM)"),
			FLinearColor(0.35f, 0.95f, 1.0f),
			34.0f, 32.0f, Font, Scale);

		DrawText(
			FString::Printf(TEXT("FPS: %.1f | Avg: %.2f ms (Min %.2f / Max %.2f) | GPU: %.2f ms | Frame: %lld"),
				SmoothedFPS, WindowAvgMs, WindowMinMs, WindowMaxMs, GpuMs, TotalFrames),
			FLinearColor(0.45f, 1.0f, 0.45f),
			34.0f, 70.0f, Font, Scale);

		DrawText(
			FString::Printf(TEXT("Nanite: %s (%s) | LumenGI: %s | SP: %s"),
				bNaniteActive ? TEXT("ON") : TEXT("OFF"),
				NaniteModeStr,
				bLumenGI ? TEXT("ON") : TEXT("OFF"),
				*LexToString(SP, false)),
			FLinearColor(1.0f, 0.85f, 0.40f),
			34.0f, 108.0f, Font, Scale);

		DrawText(
			FString::Printf(TEXT("Profile: %s | RHI: %s | GPU: %s"),
				*ProfileName, *RHIName, *GPUName),
			FLinearColor(0.95f, 0.95f, 0.80f),
			34.0f, 146.0f, Font, Scale);

		DrawText(
			FString::Printf(TEXT("Res: %dx%d | RAM: %.0f / %.0f MB (Peak %.0f, Free %.0f) | TexPool: %.0f MB"),
				ResX, ResY, UsedMB, TotalMB, PeakUsedMB, FreeMB, TexPoolMB),
			FLinearColor::White,
			34.0f, 184.0f, Font, Scale);
	}
}
