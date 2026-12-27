// Copyright Epic Games, Inc. All Rights Reserved.
// Use of this file is governed by the Unreal Engine End User License Agreement in LICENSE.txt (https://www.unrealengine.com/eula), unless a custom license from Epic governs your use.

#include "CoreMinimal.h"
#include "Engine/Engine.h"
#include "HAL/IConsoleManager.h"
#include "Misc/AutomationTest.h"
#include "Performance/AdaptiveThermalGovernor.h"
#include "Performance/AdaptiveThermalGovernorSubsystem.h"

#if WITH_APPLICATION_CORE
#include "HAL/PlatformFramePacer.h"
#endif

#include <limits>

#if WITH_DEV_AUTOMATION_TESTS

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FAdaptiveThermalGovernorTransitionsTest,
	"System.Engine.Performance.AdaptiveThermalGovernor.TransitionsAndHysteresis",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::SmokeFilter)

bool FAdaptiveThermalGovernorTransitionsTest::RunTest(const FString& Parameters)
{
	FAdaptiveThermalGovernorStateMachine SM;
	FThermalGovernorConfig Config;
	Config.AttackSeconds = 3.0;
	Config.EmergencyAttackSeconds = 1.0;
	Config.CooldownSeconds = 15.0;
	Config.HysteresisDeadband = 0.06f;
	Config.BatteryModeHeadroomBias = 0.08f;

	// 1. Cool baseline remains Nominal
	FThermalGovernorSample Sample;
	Sample.HeadroomForecast = 0.50f;
	Sample.DeviceThermalState = EDeviceThermalState::None;
	TestEqual(TEXT("Cool sample stays Nominal"), SM.Update(Sample, 0.0, Config), EThermalGovernorLevel::Nominal);

	// 2. Attack timer prevents single-sample spike from triggering prematurely
	Sample.HeadroomForecast = 0.78f;
	TestEqual(TEXT("t=1.0s spike below attack timer stays Nominal"), SM.Update(Sample, 1.0, Config), EThermalGovernorLevel::Nominal);
	TestEqual(TEXT("t=3.5s below 1.0+3.0 stays Nominal"), SM.Update(Sample, 3.5, Config), EThermalGovernorLevel::Nominal);
	TestEqual(TEXT("t=4.1s completes 3s attack -> EarlyHeadroom"), SM.Update(Sample, 4.1, Config), EThermalGovernorLevel::EarlyHeadroom);

	// 3. Anti-pumping deadband: dropping to 0.72 (above 0.75 - 0.06 = 0.69) must NOT cool down
	Sample.HeadroomForecast = 0.72f;
	TestEqual(TEXT("t=10.0s within deadband stays EarlyHeadroom"), SM.Update(Sample, 10.0, Config), EThermalGovernorLevel::EarlyHeadroom);
	TestEqual(TEXT("t=30.0s still within deadband stays EarlyHeadroom"), SM.Update(Sample, 30.0, Config), EThermalGovernorLevel::EarlyHeadroom);

	// 4. Escalate to PreCliff -> Emergency (fast 1s emergency attack)
	Sample.HeadroomForecast = 0.88f;
	TestEqual(TEXT("t=31.0s starts PreCliff attack"), SM.Update(Sample, 31.0, Config), EThermalGovernorLevel::EarlyHeadroom);
	TestEqual(TEXT("t=34.5s enters PreCliff"), SM.Update(Sample, 34.5, Config), EThermalGovernorLevel::PreCliff);

	Sample.HeadroomForecast = 0.97f;
	TestEqual(TEXT("t=35.0s starts fast Emergency attack"), SM.Update(Sample, 35.0, Config), EThermalGovernorLevel::PreCliff);
	TestEqual(TEXT("t=36.1s enters Emergency after 1s"), SM.Update(Sample, 36.1, Config), EThermalGovernorLevel::Emergency);

	// 5. Step-by-step cooldown (Emergency -> PreCliff -> EarlyHeadroom -> Nominal)
	Sample.HeadroomForecast = 0.40f;
	TestEqual(TEXT("t=40.0s starts cooldown from Emergency"), SM.Update(Sample, 40.0, Config), EThermalGovernorLevel::Emergency);
	TestEqual(TEXT("t=54.0s not yet cooled"), SM.Update(Sample, 54.0, Config), EThermalGovernorLevel::Emergency);
	TestEqual(TEXT("t=55.5s steps down one rung to PreCliff"), SM.Update(Sample, 55.5, Config), EThermalGovernorLevel::PreCliff);
	TestEqual(TEXT("t=56.0s starts PreCliff cooldown"), SM.Update(Sample, 56.0, Config), EThermalGovernorLevel::PreCliff);
	TestEqual(TEXT("t=71.5s steps down to EarlyHeadroom"), SM.Update(Sample, 71.5, Config), EThermalGovernorLevel::EarlyHeadroom);
	TestEqual(TEXT("t=72.0s starts EarlyHeadroom cooldown"), SM.Update(Sample, 72.0, Config), EThermalGovernorLevel::EarlyHeadroom);
	TestEqual(TEXT("t=87.5s returns cleanly to Nominal"), SM.Update(Sample, 87.5, Config), EThermalGovernorLevel::Nominal);

	// 6. Apple/discrete thermal state mapping (when HeadroomForecast < 0)
	SM.Reset();
	FThermalGovernorSample AppleSample;
	AppleSample.HeadroomForecast = -1.0f;
	AppleSample.DeviceThermalState = EDeviceThermalState::Severe;
	TestEqual(TEXT("Discrete Severe starts Emergency attack"), SM.Update(AppleSample, 100.0, Config), EThermalGovernorLevel::Nominal);
	TestEqual(TEXT("Discrete Severe enters Emergency after 1s"), SM.Update(AppleSample, 101.2, Config), EThermalGovernorLevel::Emergency);

	// 7. Battery mode bias lowers Light threshold (0.75 - 0.08 = 0.67)
	SM.Reset();
	FThermalGovernorSample BatterySample;
	BatterySample.HeadroomForecast = 0.70f;
	BatterySample.bBatteryMode = true;
	TestEqual(TEXT("Battery bias triggers EarlyHeadroom raw level at 0.70"),
		FAdaptiveThermalGovernorStateMachine::EvaluateRawLevel(BatterySample, Config),
		EThermalGovernorLevel::EarlyHeadroom);

	// 8. Sustained GPU drift fallback on platforms without OS thermal telemetry
	SM.Reset();
	FThermalGovernorConfig DriftConfig = Config;
	DriftConfig.bEnableGpuDriftFallback = true;
	DriftConfig.GpuDriftRatioThreshold = 1.15f;
	DriftConfig.GpuDriftHoldSeconds = 10.0;
	DriftConfig.AttackSeconds = 2.0;

	FThermalGovernorSample DriftSample;
	DriftSample.HeadroomForecast = -1.0f;
	DriftSample.DeviceThermalState = EDeviceThermalState::Unsupported;
	DriftSample.GpuFrameTimeMs = 20.0f;
	DriftSample.TargetFrameBudgetMs = 16.67f;
	TestEqual(TEXT("t=0 starts drift timer"), SM.Update(DriftSample, 0.0, DriftConfig), EThermalGovernorLevel::Nominal);
	TestEqual(TEXT("t=10.5 drift triggers raw EarlyHeadroom and starts attack"), SM.Update(DriftSample, 10.5, DriftConfig), EThermalGovernorLevel::Nominal);
	TestEqual(TEXT("t=13.0 drift completes attack -> EarlyHeadroom"), SM.Update(DriftSample, 13.0, DriftConfig), EThermalGovernorLevel::EarlyHeadroom);
	// Sustained overload must NOT oscillate back to Nominal while GPU drift remains active
	TestEqual(TEXT("t=20.0 sustained drift stays EarlyHeadroom"), SM.Update(DriftSample, 20.0, DriftConfig), EThermalGovernorLevel::EarlyHeadroom);
	TestEqual(TEXT("t=40.0 sustained drift still stays EarlyHeadroom"), SM.Update(DriftSample, 40.0, DriftConfig), EThermalGovernorLevel::EarlyHeadroom);
	// Once GPU frame time drops back within budget, cooldown returns to Nominal after CooldownSeconds
	DriftSample.GpuFrameTimeMs = 12.0f;
	TestEqual(TEXT("t=41.0 cool GPU starts cooldown"), SM.Update(DriftSample, 41.0, DriftConfig), EThermalGovernorLevel::EarlyHeadroom);
	TestEqual(TEXT("t=57.0 cool GPU completes cooldown -> Nominal"), SM.Update(DriftSample, 57.0, DriftConfig), EThermalGovernorLevel::Nominal);

	// 9. Linux sysfs millidegree-Celsius headroom conversion & sensor/battery filtering
	TestTrue(TEXT("Cool 45C -> 0.0 headroom"), FMath::IsNearlyEqual(FAdaptiveThermalGovernor::ComputeThermalHeadroomFromMilliC(45000, 95000), 0.0f, 1e-4f));
	TestTrue(TEXT("Warm 70C / 95C -> 0.5 headroom"), FMath::IsNearlyEqual(FAdaptiveThermalGovernor::ComputeThermalHeadroomFromMilliC(70000, 95000), 0.5f, 1e-4f));
	TestTrue(TEXT("Hot 95C / 95C -> 1.0 headroom"), FMath::IsNearlyEqual(FAdaptiveThermalGovernor::ComputeThermalHeadroomFromMilliC(95000, 95000), 1.0f, 1e-4f));
	TestTrue(TEXT("Invalid sensor reading returns -1"), FAdaptiveThermalGovernor::ComputeThermalHeadroomFromMilliC(0, 95000) < 0.0f);
	TestTrue(TEXT("Invalid trip point returns -1"), FAdaptiveThermalGovernor::ComputeThermalHeadroomFromMilliC(70000, 40000) < 0.0f);
	TestTrue(TEXT("x86_pkg_temp is eligible"), FAdaptiveThermalGovernor::IsEligibleLinuxThermalZoneType(TEXT("x86_pkg_temp")));
	TestTrue(TEXT("amdgpu is eligible"), FAdaptiveThermalGovernor::IsEligibleLinuxThermalZoneType(TEXT("amdgpu")));
	TestFalse(TEXT("iwlwifi_1 is excluded"), FAdaptiveThermalGovernor::IsEligibleLinuxThermalZoneType(TEXT("iwlwifi_1")));
	TestFalse(TEXT("nvme sensor is excluded"), FAdaptiveThermalGovernor::IsEligibleLinuxThermalZoneType(TEXT("nvme-composite")));
	TestTrue(TEXT("System battery accepted"), FAdaptiveThermalGovernor::IsSystemBatteryPowerSupply(TEXT("Battery"), TEXT("System")));
	TestTrue(TEXT("Battery without scope file accepted"), FAdaptiveThermalGovernor::IsSystemBatteryPowerSupply(TEXT("Battery"), TEXT("")));
	TestFalse(TEXT("Wireless peripheral battery excluded"), FAdaptiveThermalGovernor::IsSystemBatteryPowerSupply(TEXT("Battery"), TEXT("Device")));
	TestFalse(TEXT("Mains supply excluded"), FAdaptiveThermalGovernor::IsSystemBatteryPowerSupply(TEXT("Mains"), TEXT("System")));

	// 10. Windows SYSTEM_POWER_STATUS interpretation (AC charging laptop must NOT be classified as on-battery)
	TestFalse(TEXT("Windows AC online + Battery Saver off -> not battery mode"), FAdaptiveThermalGovernor::IsWindowsOnBatteryOrSaver(1, 0));
	TestTrue(TEXT("Windows AC online + Battery Saver on -> battery mode"), FAdaptiveThermalGovernor::IsWindowsOnBatteryOrSaver(1, 1));
	TestTrue(TEXT("Windows DC offline + Battery Saver off -> battery mode"), FAdaptiveThermalGovernor::IsWindowsOnBatteryOrSaver(0, 0));
	TestTrue(TEXT("Windows DC offline + Battery Saver on -> battery mode"), FAdaptiveThermalGovernor::IsWindowsOnBatteryOrSaver(0, 1));
	TestFalse(TEXT("Windows AC unknown + Battery Saver off -> conservative false"), FAdaptiveThermalGovernor::IsWindowsOnBatteryOrSaver(255, 0));

	// 11. Single-sample OEM cold-start headroom spike guard & forecast-only Emergency protection
	//     Replays the real physical Galaxy S24 (SC-51E, Android 16) cold-start extrapolation spike:
	//     OEM thresholds 0.8667 / 0.9333 / 0.95, 1.5s native poll cache, 1.0s governor tick.
	{
		SM.Reset();
		FThermalGovernorSample S24;
		S24.DeviceThermalState = EDeviceThermalState::None;
		S24.ThresholdLight = 0.866667f;
		S24.ThresholdModerate = 0.933333f;
		S24.ThresholdSevere = 0.95f;

		S24.HeadroomForecast = 0.6900f; S24.HeadroomSampleId = 1;
		TestEqual(TEXT("S24 t=0.0s idle baseline stays Nominal"), SM.Update(S24, 0.0, Config), EThermalGovernorLevel::Nominal);
		TestEqual(TEXT("S24 t=1.0s cached baseline stays Nominal"), SM.Update(S24, 1.0, Config), EThermalGovernorLevel::Nominal);

		// Single transient spike 1.1295 cached across t=2.0s and t=3.0s (same HeadroomSampleId=2)
		S24.HeadroomForecast = 1.1295f; S24.HeadroomSampleId = 2;
		TestEqual(TEXT("S24 t=2.0s single spike does not escalate"), SM.Update(S24, 2.0, Config), EThermalGovernorLevel::Nominal);
		TestEqual(TEXT("S24 t=3.0s cached repeat of same spike must NOT trigger Emergency"), SM.Update(S24, 3.0, Config), EThermalGovernorLevel::Nominal);
		// Even if cached longer than AttackSeconds with identical sample ID, a single reading must not escalate
		TestEqual(TEXT("S24 t=5.5s stale cached repeat of single sample stays Nominal"), SM.Update(S24, 5.5, Config), EThermalGovernorLevel::Nominal);

		// Re-run exact S24 falling tail (1.1295@G2 -> 0.9098@G3 -> 0.8418@G4) at real 1s timestamps
		SM.Reset();
		S24.HeadroomForecast = 0.6900f; S24.HeadroomSampleId = 1;
		SM.Update(S24, 0.0, Config);
		SM.Update(S24, 1.0, Config);
		S24.HeadroomForecast = 1.1295f; S24.HeadroomSampleId = 2;
		TestEqual(TEXT("S24 tail t=2.0s stays Nominal"), SM.Update(S24, 2.0, Config), EThermalGovernorLevel::Nominal);
		TestEqual(TEXT("S24 tail t=3.0s stays Nominal"), SM.Update(S24, 3.0, Config), EThermalGovernorLevel::Nominal);
		S24.HeadroomForecast = 0.9098f; S24.HeadroomSampleId = 3;
		TestEqual(TEXT("S24 tail t=4.0s receding to Light stays Nominal"), SM.Update(S24, 4.0, Config), EThermalGovernorLevel::Nominal);
		TestEqual(TEXT("S24 tail t=5.0s cached receding Light stays Nominal"), SM.Update(S24, 5.0, Config), EThermalGovernorLevel::Nominal);
		S24.HeadroomForecast = 0.8418f; S24.HeadroomSampleId = 4;
		TestEqual(TEXT("S24 tail t=6.0s settled cool stays Nominal"), SM.Update(S24, 6.0, Config), EThermalGovernorLevel::Nominal);

		// Sustained multi-sample forecast-only Emergency from Nominal requires full AttackSeconds (3s) + >=2 distinct samples
		SM.Reset();
		FThermalGovernorSample SustainedHot = S24;
		SustainedHot.HeadroomForecast = 1.02f; SustainedHot.HeadroomSampleId = 10;
		TestEqual(TEXT("Forecast-only Emergency t=0.0s G10 starts attack"), SM.Update(SustainedHot, 0.0, Config), EThermalGovernorLevel::Nominal);
		SustainedHot.HeadroomSampleId = 11;
		TestEqual(TEXT("Forecast-only Emergency t=1.6s G11 still waits full AttackSeconds from Nominal"), SM.Update(SustainedHot, 1.6, Config), EThermalGovernorLevel::Nominal);
		SustainedHot.HeadroomSampleId = 12;
		TestEqual(TEXT("Forecast-only Emergency t=3.1s G12 commits after AttackSeconds + fresh samples"), SM.Update(SustainedHot, 3.1, Config), EThermalGovernorLevel::Emergency);

		// Single Emergency spike while pending EarlyHeadroom must NOT jump straight to Emergency on one sample
		SM.Reset();
		FThermalGovernorSample SpikeOnWarm = S24;
		SpikeOnWarm.HeadroomForecast = 0.88f; SpikeOnWarm.HeadroomSampleId = 20;
		TestEqual(TEXT("Warm t=0.0s G20 starts EarlyHeadroom attack"), SM.Update(SpikeOnWarm, 0.0, Config), EThermalGovernorLevel::Nominal);
		SpikeOnWarm.HeadroomForecast = 1.13f; SpikeOnWarm.HeadroomSampleId = 21;
		TestEqual(TEXT("Warm t=2.5s G21 single Emergency spike stays Nominal before 3s"), SM.Update(SpikeOnWarm, 2.5, Config), EThermalGovernorLevel::Nominal);
		TestEqual(TEXT("Warm t=3.1s cached G21 commits EarlyHeadroom (2 samples >= Light), NOT Emergency"), SM.Update(SpikeOnWarm, 3.1, Config), EThermalGovernorLevel::EarlyHeadroom);

		// PreCliff -> Emergency on headroom keeps fast 1s timer once a second distinct sample confirms it
		SM.SetLevelForTesting(EThermalGovernorLevel::PreCliff);
		FThermalGovernorSample PreToEmerg = S24;
		PreToEmerg.HeadroomForecast = 0.98f; PreToEmerg.HeadroomSampleId = 30;
		TestEqual(TEXT("PreCliff->Emergency t=0.0s G30 starts fast attack"), SM.Update(PreToEmerg, 0.0, Config), EThermalGovernorLevel::PreCliff);
		TestEqual(TEXT("PreCliff->Emergency t=1.1s same G30 waits for fresh poll"), SM.Update(PreToEmerg, 1.1, Config), EThermalGovernorLevel::PreCliff);
		PreToEmerg.HeadroomSampleId = 31;
		TestEqual(TEXT("PreCliff->Emergency t=1.6s fresh G31 commits fast Emergency"), SM.Update(PreToEmerg, 1.6, Config), EThermalGovernorLevel::Emergency);

		// Unconfirmed headroom Emergency must NOT block corroborated discrete OS escalation (e.g. OS=Moderate -> PreCliff)
		SM.Reset();
		FThermalGovernorSample OsPlusStaleHR = S24;
		OsPlusStaleHR.DeviceThermalState = EDeviceThermalState::Moderate;
		OsPlusStaleHR.HeadroomForecast = 1.10f; OsPlusStaleHR.HeadroomSampleId = 40;
		TestEqual(TEXT("OS Moderate + single HR Emergency t=0.0s starts attack"), SM.Update(OsPlusStaleHR, 0.0, Config), EThermalGovernorLevel::Nominal);
		TestEqual(TEXT("OS Moderate + same cached HR G40 t=3.1s commits discrete PreCliff"), SM.Update(OsPlusStaleHR, 3.1, Config), EThermalGovernorLevel::PreCliff);

		// Discrete OS Severe still escalates in fast 1s even with unchanged HeadroomSampleId
		SM.Reset();
		FThermalGovernorSample OsSevere = S24;
		OsSevere.DeviceThermalState = EDeviceThermalState::Severe;
		OsSevere.HeadroomForecast = 1.10f; OsSevere.HeadroomSampleId = 50;
		TestEqual(TEXT("OS Severe t=0.0s starts fast Emergency"), SM.Update(OsSevere, 0.0, Config), EThermalGovernorLevel::Nominal);
		TestEqual(TEXT("OS Severe t=1.1s commits Emergency in 1s despite same HeadroomSampleId"), SM.Update(OsSevere, 1.1, Config), EThermalGovernorLevel::Emergency);

		// Non-finite headroom (+Inf / NaN) must never trigger Emergency (EvaluateRawLevel + Update + Cooldown + Drift)
		SM.Reset();
		FThermalGovernorSample NonFinite = S24;
		NonFinite.HeadroomForecast = std::numeric_limits<float>::infinity();
		TestEqual(TEXT("+Inf headroom treated as invalid (Nominal)"), FAdaptiveThermalGovernorStateMachine::EvaluateRawLevel(NonFinite, Config), EThermalGovernorLevel::Nominal);
		NonFinite.HeadroomForecast = std::numeric_limits<float>::quiet_NaN();
		TestEqual(TEXT("NaN headroom treated as invalid (Nominal)"), FAdaptiveThermalGovernorStateMachine::EvaluateRawLevel(NonFinite, Config), EThermalGovernorLevel::Nominal);
		SM.SetLevelForTesting(EThermalGovernorLevel::EarlyHeadroom);
		TestEqual(TEXT("NaN headroom starts cooldown cleanly when OS is None"), SM.Update(NonFinite, 0.0, Config), EThermalGovernorLevel::EarlyHeadroom);
		TestEqual(TEXT("NaN headroom completes cooldown to Nominal"), SM.Update(NonFinite, 16.0, Config), EThermalGovernorLevel::Nominal);

		// Boundary-oscillating forecasts (peak-start, valley-start, and untracked) must NOT livelock at Nominal
		SM.Reset();
		FThermalGovernorSample Osc = S24;
		Osc.HeadroomForecast = 0.96f; Osc.HeadroomSampleId = 1;
		TestEqual(TEXT("Peak-start osc t=0.0 Emergency G1 stays Nominal"), SM.Update(Osc, 0.0, Config), EThermalGovernorLevel::Nominal);
		Osc.HeadroomForecast = 0.94f; Osc.HeadroomSampleId = 2;
		TestEqual(TEXT("Peak-start osc t=1.5 PreCliff G2 resets unconfirmed spike"), SM.Update(Osc, 1.5, Config), EThermalGovernorLevel::Nominal);
		Osc.HeadroomForecast = 0.96f; Osc.HeadroomSampleId = 3;
		TestEqual(TEXT("Peak-start osc t=3.0 Emergency G3 confirms PreCliff rung"), SM.Update(Osc, 3.0, Config), EThermalGovernorLevel::Nominal);
		Osc.HeadroomForecast = 0.94f; Osc.HeadroomSampleId = 4;
		TestEqual(TEXT("Peak-start osc t=4.5 PreCliff G4 commits PreCliff without livelock"), SM.Update(Osc, 4.5, Config), EThermalGovernorLevel::PreCliff);

		SM.Reset();
		FThermalGovernorSample ValleyOsc;
		ValleyOsc.DeviceThermalState = EDeviceThermalState::None;
		ValleyOsc.HeadroomForecast = 0.86f; ValleyOsc.HeadroomSampleId = 1;
		TestEqual(TEXT("Valley-start osc t=0.0 PreCliff G1 stays Nominal"), SM.Update(ValleyOsc, 0.0, Config), EThermalGovernorLevel::Nominal);
		ValleyOsc.HeadroomForecast = 0.96f; ValleyOsc.HeadroomSampleId = 2;
		TestEqual(TEXT("Valley-start osc t=1.0 Emergency G2 confirms PreCliff"), SM.Update(ValleyOsc, 1.0, Config), EThermalGovernorLevel::Nominal);
		ValleyOsc.HeadroomForecast = 0.86f; ValleyOsc.HeadroomSampleId = 3;
		TestEqual(TEXT("Valley-start osc t=2.0 PreCliff G3 preserves PreCliff timer"), SM.Update(ValleyOsc, 2.0, Config), EThermalGovernorLevel::Nominal);
		ValleyOsc.HeadroomForecast = 0.96f; ValleyOsc.HeadroomSampleId = 4;
		TestEqual(TEXT("Valley-start osc t=3.0 Emergency G4 commits PreCliff"), SM.Update(ValleyOsc, 3.0, Config), EThermalGovernorLevel::PreCliff);

		SM.Reset();
		FThermalGovernorSample UntrackedOsc = S24;
		UntrackedOsc.HeadroomSampleId = 0;
		UntrackedOsc.HeadroomForecast = 0.96f;
		TestEqual(TEXT("Untracked osc t=0.0 stays Nominal"), SM.Update(UntrackedOsc, 0.0, Config), EThermalGovernorLevel::Nominal);
		UntrackedOsc.HeadroomForecast = 0.94f;
		TestEqual(TEXT("Untracked osc t=1.5 resets spike"), SM.Update(UntrackedOsc, 1.5, Config), EThermalGovernorLevel::Nominal);
		UntrackedOsc.HeadroomForecast = 0.96f;
		TestEqual(TEXT("Untracked osc t=3.0 stays Nominal"), SM.Update(UntrackedOsc, 3.0, Config), EThermalGovernorLevel::Nominal);
		UntrackedOsc.HeadroomForecast = 0.94f;
		TestEqual(TEXT("Untracked osc t=4.5 commits PreCliff"), SM.Update(UntrackedOsc, 4.5, Config), EThermalGovernorLevel::PreCliff);

		// Warm ramp + spike settling to PreCliff preserves confirmed EarlyHeadroom rung & post-partial-commit continuation
		SM.Reset();
		FThermalGovernorSample WarmSettle = S24;
		WarmSettle.HeadroomForecast = 0.88f; WarmSettle.HeadroomSampleId = 60;
		TestEqual(TEXT("WarmSettle t=0.0 G60 starts EarlyHeadroom"), SM.Update(WarmSettle, 0.0, Config), EThermalGovernorLevel::Nominal);
		WarmSettle.HeadroomForecast = 1.13f; WarmSettle.HeadroomSampleId = 61;
		TestEqual(TEXT("WarmSettle t=2.5 G61 spike confirms EarlyHeadroom"), SM.Update(WarmSettle, 2.5, Config), EThermalGovernorLevel::Nominal);
		WarmSettle.HeadroomForecast = 0.94f; WarmSettle.HeadroomSampleId = 62;
		TestEqual(TEXT("WarmSettle t=3.1 G62 settling to PreCliff still commits EarlyHeadroom"), SM.Update(WarmSettle, 3.1, Config), EThermalGovernorLevel::EarlyHeadroom);
		WarmSettle.HeadroomForecast = 0.94f; WarmSettle.HeadroomSampleId = 63;
		TestEqual(TEXT("WarmSettle t=6.2 G63 sustained PreCliff advances to PreCliff"), SM.Update(WarmSettle, 6.2, Config), EThermalGovernorLevel::PreCliff);

		// First-ever discrete OS report must NOT inherit elapsed attack time from an earlier unconfirmed forecast
		SM.Reset();
		FThermalGovernorSample DiscreteNoInherit = S24;
		DiscreteNoInherit.HeadroomForecast = 1.13f; DiscreteNoInherit.HeadroomSampleId = 70;
		TestEqual(TEXT("DiscreteNoInherit t=0.0 HR=1.13 starts forecast only"), SM.Update(DiscreteNoInherit, 0.0, Config), EThermalGovernorLevel::Nominal);
		DiscreteNoInherit.DeviceThermalState = EDeviceThermalState::Moderate;
		DiscreteNoInherit.HeadroomForecast = 0.20f; DiscreteNoInherit.HeadroomSampleId = 71;
		TestEqual(TEXT("DiscreteNoInherit t=3.0 first OS=Moderate must NOT immediately commit PreCliff"), SM.Update(DiscreteNoInherit, 3.0, Config), EThermalGovernorLevel::Nominal);
		TestEqual(TEXT("DiscreteNoInherit t=6.1 sustained OS=Moderate commits PreCliff after full 3s dwell"), SM.Update(DiscreteNoInherit, 6.1, Config), EThermalGovernorLevel::PreCliff);

		SM.Reset();
		FThermalGovernorSample SevereNoInherit = S24;
		SevereNoInherit.HeadroomForecast = 1.13f; SevereNoInherit.HeadroomSampleId = 72;
		TestEqual(TEXT("SevereNoInherit t=0.0 HR=1.13 starts forecast only"), SM.Update(SevereNoInherit, 0.0, Config), EThermalGovernorLevel::Nominal);
		SevereNoInherit.DeviceThermalState = EDeviceThermalState::Severe;
		SevereNoInherit.HeadroomForecast = 0.20f; SevereNoInherit.HeadroomSampleId = 73;
		TestEqual(TEXT("SevereNoInherit t=1.1 first OS=Severe must NOT inherit forecast timer"), SM.Update(SevereNoInherit, 1.1, Config), EThermalGovernorLevel::Nominal);
		TestEqual(TEXT("SevereNoInherit t=2.2 sustained OS=Severe commits Emergency after 1s OS dwell"), SM.Update(SevereNoInherit, 2.2, Config), EThermalGovernorLevel::Emergency);

		// Backward timestamp rollback must re-anchor sample ID baseline (pre-rollback sample must not confirm post-rollback)
		SM.Reset();
		FThermalGovernorSample Rollback = S24;
		Rollback.HeadroomForecast = 1.10f; Rollback.HeadroomSampleId = 80;
		TestEqual(TEXT("Rollback t=100.0 G80 starts"), SM.Update(Rollback, 100.0, Config), EThermalGovernorLevel::Nominal);
		Rollback.HeadroomSampleId = 81;
		TestEqual(TEXT("Rollback t=1.0 G81 re-anchors timeline and sample ID"), SM.Update(Rollback, 1.0, Config), EThermalGovernorLevel::Nominal);
		TestEqual(TEXT("Rollback t=4.5 same G81 must NOT commit using pre-rollback G80"), SM.Update(Rollback, 4.5, Config), EThermalGovernorLevel::Nominal);
		Rollback.HeadroomSampleId = 82;
		TestEqual(TEXT("Rollback t=5.0 fresh G82 confirms and commits Emergency"), SM.Update(Rollback, 5.0, Config), EThermalGovernorLevel::Emergency);

		// Negative monotonic timestamps work cleanly for both escalation and cooldown
		SM.Reset();
		FThermalGovernorSample NegTime = S24;
		NegTime.HeadroomForecast = 0.90f; NegTime.HeadroomSampleId = 90;
		TestEqual(TEXT("NegTime t=-20.0 G90 starts"), SM.Update(NegTime, -20.0, Config), EThermalGovernorLevel::Nominal);
		NegTime.HeadroomSampleId = 91;
		TestEqual(TEXT("NegTime t=-16.5 G91 commits EarlyHeadroom"), SM.Update(NegTime, -16.5, Config), EThermalGovernorLevel::EarlyHeadroom);
		NegTime.HeadroomForecast = 0.40f; NegTime.HeadroomSampleId = 92;
		TestEqual(TEXT("NegTime t=-16.0 cool starts cooldown"), SM.Update(NegTime, -16.0, Config), EThermalGovernorLevel::EarlyHeadroom);
		TestEqual(TEXT("NegTime t=-0.5 completes cooldown -> Nominal"), SM.Update(NegTime, -0.5, Config), EThermalGovernorLevel::Nominal);

		// 32-bit HeadroomSampleId wraparound (0xFFFFFFFF -> 1) + zero AttackSeconds still guards single-sample spike
		SM.Reset();
		FThermalGovernorConfig ZeroAttack = Config;
		ZeroAttack.AttackSeconds = 0.0;
		ZeroAttack.EmergencyAttackSeconds = 0.0;
		FThermalGovernorSample Wrap = S24;
		Wrap.HeadroomForecast = 1.10f; Wrap.HeadroomSampleId = 0xFFFFFFFFull;
		TestEqual(TEXT("ZeroAttack single sample 0xFFFFFFFF stays Nominal"), SM.Update(Wrap, 0.0, ZeroAttack), EThermalGovernorLevel::Nominal);
		Wrap.HeadroomSampleId = 1ull;
		TestEqual(TEXT("ZeroAttack wrapped fresh sample 1 commits Emergency"), SM.Update(Wrap, 0.0, ZeroAttack), EThermalGovernorLevel::Emergency);

		// Non-finite config / thresholds / NowSeconds degrade safely instead of locking out or bypassing deadband
		SM.Reset();
		FThermalGovernorConfig NanCfg = Config;
		NanCfg.AttackSeconds = std::numeric_limits<double>::quiet_NaN();
		NanCfg.EmergencyAttackSeconds = std::numeric_limits<double>::quiet_NaN();
		NanCfg.CooldownSeconds = std::numeric_limits<double>::quiet_NaN();
		NanCfg.HysteresisDeadband = std::numeric_limits<float>::quiet_NaN();
		NanCfg.BatteryModeHeadroomBias = std::numeric_limits<float>::quiet_NaN();
		FThermalGovernorSample BadThresh = S24;
		BadThresh.ThresholdLight = std::numeric_limits<float>::quiet_NaN();
		BadThresh.ThresholdModerate = std::numeric_limits<float>::infinity();
		BadThresh.ThresholdSevere = -std::numeric_limits<float>::infinity();
		BadThresh.HeadroomForecast = 0.55f;
		TestEqual(TEXT("-Inf ThresholdSevere falls back to 0.95 (0.55 stays Nominal)"),
			FAdaptiveThermalGovernorStateMachine::EvaluateRawLevel(BadThresh, NanCfg), EThermalGovernorLevel::Nominal);
		FThermalGovernorSample NanNowSample;
		NanNowSample.DeviceThermalState = EDeviceThermalState::Severe;
		TestEqual(TEXT("NaN NowSeconds leaves state untouched"),
			SM.Update(NanNowSample, std::numeric_limits<double>::quiet_NaN(), NanCfg), EThermalGovernorLevel::Nominal);
		TestEqual(TEXT("NaN AttackSeconds falls back cleanly (t=0 starts)"), SM.Update(NanNowSample, 0.0, NanCfg), EThermalGovernorLevel::Nominal);
		TestEqual(TEXT("NaN EmergencyAttackSeconds falls back to 1s (t=1.2 commits)"), SM.Update(NanNowSample, 1.2, NanCfg), EThermalGovernorLevel::Emergency);

		// Backward timestamp rollback on cooldown and GPU drift timers also self-heals cleanly
		SM.SetLevelForTesting(EThermalGovernorLevel::EarlyHeadroom);
		FThermalGovernorSample CoolRollback = S24;
		CoolRollback.HeadroomForecast = 0.40f; CoolRollback.HeadroomSampleId = 83;
		TestEqual(TEXT("Cooldown rollback t=100.0 starts cooldown"), SM.Update(CoolRollback, 100.0, Config), EThermalGovernorLevel::EarlyHeadroom);
		TestEqual(TEXT("Cooldown rollback t=10.0 re-anchors cooldown start"), SM.Update(CoolRollback, 10.0, Config), EThermalGovernorLevel::EarlyHeadroom);
		TestEqual(TEXT("Cooldown rollback t=20.0 still cooling (10s < 15s)"), SM.Update(CoolRollback, 20.0, Config), EThermalGovernorLevel::EarlyHeadroom);
		TestEqual(TEXT("Cooldown rollback t=26.0 completes cooldown -> Nominal"), SM.Update(CoolRollback, 26.0, Config), EThermalGovernorLevel::Nominal);

		SM.Reset();
		FThermalGovernorSample DriftRollback = DriftSample;
		DriftRollback.GpuFrameTimeMs = 20.0f;
		TestEqual(TEXT("Drift rollback t=100.0 starts drift"), SM.Update(DriftRollback, 100.0, DriftConfig), EThermalGovernorLevel::Nominal);
		TestEqual(TEXT("Drift rollback t=5.0 re-anchors drift start"), SM.Update(DriftRollback, 5.0, DriftConfig), EThermalGovernorLevel::Nominal);
		TestEqual(TEXT("Drift rollback t=15.5 completes drift hold & starts attack"), SM.Update(DriftRollback, 15.5, DriftConfig), EThermalGovernorLevel::Nominal);
		TestEqual(TEXT("Drift rollback t=18.0 commits EarlyHeadroom"), SM.Update(DriftRollback, 18.0, DriftConfig), EThermalGovernorLevel::EarlyHeadroom);

		// Post-partial-commit continuation: after EarlyHeadroom commits with Emergency still pending,
		// fresh Emergency advances after attack window, while dropping to EarlyHeadroom clears pending higher rungs
		SM.Reset();
		FThermalGovernorSample PartialCont = S24;
		PartialCont.HeadroomForecast = 0.88f; PartialCont.HeadroomSampleId = 85;
		SM.Update(PartialCont, 0.0, Config);
		PartialCont.HeadroomForecast = 1.13f; PartialCont.HeadroomSampleId = 86;
		SM.Update(PartialCont, 2.5, Config);
		TestEqual(TEXT("PartialCont t=3.1 commits EarlyHeadroom while Emergency stays pending"), SM.Update(PartialCont, 3.1, Config), EThermalGovernorLevel::EarlyHeadroom);
		PartialCont.HeadroomForecast = 0.88f; PartialCont.HeadroomSampleId = 87;
		TestEqual(TEXT("PartialCont t=4.0 dropping to EarlyHeadroom clears pending Emergency"), SM.Update(PartialCont, 4.0, Config), EThermalGovernorLevel::EarlyHeadroom);
		PartialCont.HeadroomForecast = 1.13f; PartialCont.HeadroomSampleId = 88;
		TestEqual(TEXT("PartialCont t=4.5 new Emergency spike starts fresh (not inherited)"), SM.Update(PartialCont, 4.5, Config), EThermalGovernorLevel::EarlyHeadroom);
		PartialCont.HeadroomSampleId = 89;
		TestEqual(TEXT("PartialCont t=6.0 waits full 3s from EarlyHeadroom"), SM.Update(PartialCont, 6.0, Config), EThermalGovernorLevel::EarlyHeadroom);
		PartialCont.HeadroomSampleId = 90;
		TestEqual(TEXT("PartialCont t=7.6 sustained Emergency commits"), SM.Update(PartialCont, 7.6, Config), EThermalGovernorLevel::Emergency);

		// Non-finite HysteresisDeadband must NOT bypass deadband during cooldown
		SM.SetLevelForTesting(EThermalGovernorLevel::EarlyHeadroom);
		FThermalGovernorSample DeadbandSample;
		DeadbandSample.DeviceThermalState = EDeviceThermalState::None;
		DeadbandSample.HeadroomForecast = 0.72f; // above 0.75 - 0.06 = 0.69 fallback deadband
		FThermalGovernorConfig NanDeadbandCfg = Config;
		NanDeadbandCfg.HysteresisDeadband = std::numeric_limits<float>::quiet_NaN();
		TestEqual(TEXT("NaN deadband falls back to 0.06 (0.72 must NOT cool down at t=0)"), SM.Update(DeadbandSample, 0.0, NanDeadbandCfg), EThermalGovernorLevel::EarlyHeadroom);
		TestEqual(TEXT("NaN deadband falls back to 0.06 (0.72 must NOT cool down at t=30)"), SM.Update(DeadbandSample, 30.0, NanDeadbandCfg), EThermalGovernorLevel::EarlyHeadroom);

		// Cached-generation reclassification (e.g. battery-mode bias toggling on cached generation) must NOT livelock
		SM.Reset();
		FThermalGovernorSample BattToggle;
		BattToggle.DeviceThermalState = EDeviceThermalState::None;
		BattToggle.HeadroomForecast = 0.90f; // PreCliff when bBatteryMode=false, Emergency when bBatteryMode=true (0.95-0.08=0.87)
		BattToggle.HeadroomSampleId = 1; BattToggle.bBatteryMode = false;
		TestEqual(TEXT("BattToggle t=0.0 G1 Off PreCliff stays Nominal"), SM.Update(BattToggle, 0.0, Config), EThermalGovernorLevel::Nominal);
		BattToggle.HeadroomSampleId = 1; BattToggle.bBatteryMode = true;
		TestEqual(TEXT("BattToggle t=1.0 G1 On Emergency stays Nominal"), SM.Update(BattToggle, 1.0, Config), EThermalGovernorLevel::Nominal);
		BattToggle.HeadroomSampleId = 2; BattToggle.bBatteryMode = false;
		TestEqual(TEXT("BattToggle t=2.0 G2 Off PreCliff preserves PreCliff timer and confirms"), SM.Update(BattToggle, 2.0, Config), EThermalGovernorLevel::Nominal);
		BattToggle.HeadroomSampleId = 2; BattToggle.bBatteryMode = true;
		TestEqual(TEXT("BattToggle t=3.0 G2 On commits PreCliff without starvation"), SM.Update(BattToggle, 3.0, Config), EThermalGovernorLevel::PreCliff);

		// Partial timestamp rollback within an active dwell (100 -> 102 -> 101 -> 104.5) must discard pre-rollback evidence
		SM.Reset();
		FThermalGovernorSample PartialRollback = S24;
		PartialRollback.HeadroomForecast = 1.10f; PartialRollback.HeadroomSampleId = 80;
		TestEqual(TEXT("PartialRollback t=100.0 G80 starts"), SM.Update(PartialRollback, 100.0, Config), EThermalGovernorLevel::Nominal);
		TestEqual(TEXT("PartialRollback t=102.0 G80 holds"), SM.Update(PartialRollback, 102.0, Config), EThermalGovernorLevel::Nominal);
		PartialRollback.HeadroomSampleId = 82;
		TestEqual(TEXT("PartialRollback t=101.0 G82 backward clock clears pre-rollback G80"), SM.Update(PartialRollback, 101.0, Config), EThermalGovernorLevel::Nominal);
		TestEqual(TEXT("PartialRollback t=104.5 same G82 must NOT commit using pre-rollback G80"), SM.Update(PartialRollback, 104.5, Config), EThermalGovernorLevel::Nominal);
		PartialRollback.HeadroomSampleId = 83;
		TestEqual(TEXT("PartialRollback t=105.0 fresh G83 confirms and commits Emergency"), SM.Update(PartialRollback, 105.0, Config), EThermalGovernorLevel::Emergency);

		// Partial rollback during cooldown also resets cooldown dwell cleanly
		SM.SetLevelForTesting(EThermalGovernorLevel::EarlyHeadroom);
		FThermalGovernorSample PartialCoolRB = S24;
		PartialCoolRB.HeadroomForecast = 0.40f; PartialCoolRB.HeadroomSampleId = 84;
		TestEqual(TEXT("PartialCoolRB t=100.0 starts cooldown"), SM.Update(PartialCoolRB, 100.0, Config), EThermalGovernorLevel::EarlyHeadroom);
		TestEqual(TEXT("PartialCoolRB t=110.0 mid-cooldown"), SM.Update(PartialCoolRB, 110.0, Config), EThermalGovernorLevel::EarlyHeadroom);
		TestEqual(TEXT("PartialCoolRB t=105.0 rollback resets cooldown start to 105.0"), SM.Update(PartialCoolRB, 105.0, Config), EThermalGovernorLevel::EarlyHeadroom);
		TestEqual(TEXT("PartialCoolRB t=116.0 only 11s since rollback stays EarlyHeadroom"), SM.Update(PartialCoolRB, 116.0, Config), EThermalGovernorLevel::EarlyHeadroom);
		TestEqual(TEXT("PartialCoolRB t=120.5 completes cooldown -> Nominal"), SM.Update(PartialCoolRB, 120.5, Config), EThermalGovernorLevel::Nominal);

		// Positional aggregate initialization source compatibility check (HeadroomSampleId appended at end)
		FThermalGovernorSample PositionalInit{ 0.70f, 0.75f, 0.85f, 0.95f, EDeviceThermalState::None };
		TestEqual(TEXT("Positional aggregate init preserves HeadroomSampleId=0"), PositionalInit.HeadroomSampleId, 0ull);
	}

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FAdaptiveThermalGovernorCVarRestoreTest,
	"System.Engine.Performance.AdaptiveThermalGovernor.CVarSnapshotRestore",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::SmokeFilter)

bool FAdaptiveThermalGovernorCVarRestoreTest::RunTest(const FString& Parameters)
{
	IConsoleVariable* DrsThrottleVar = IConsoleManager::Get().FindConsoleVariable(TEXT("r.DynamicRes.ThrottlingMaxScreenPercentage"));
	IConsoleVariable* SpinVar = IConsoleManager::Get().FindConsoleVariable(TEXT("TaskGraph.WorkerSpinCycles"));
	IConsoleVariable* LumenVar = IConsoleManager::Get().FindConsoleVariable(TEXT("r.LumenScene.Lighting.UpdateInterval"));

	if (!TestNotNull(TEXT("r.DynamicRes.ThrottlingMaxScreenPercentage exists"), DrsThrottleVar)
		|| !TestNotNull(TEXT("TaskGraph.WorkerSpinCycles exists"), SpinVar))
	{
		return false;
	}

	const FString OrigDrs = DrsThrottleVar->GetString();
	const uint32 OrigDrsSetBy = DrsThrottleVar->GetFlags() & ECVF_SetByMask;
	const FString OrigSpin = SpinVar->GetString();
	const uint32 OrigSpinSetBy = SpinVar->GetFlags() & ECVF_SetByMask;
	const FString OrigLumen = LumenVar ? LumenVar->GetString() : FString();

	FAdaptiveThermalGovernor& Gov = FAdaptiveThermalGovernor::Get();
	Gov.ResetToNominal();

	// Apply Level 1 EarlyHeadroom
	Gov.ApplyLevelForTesting(EThermalGovernorLevel::EarlyHeadroom);
	TestEqual(TEXT("ApplyLevelForTesting keeps GetCurrentLevel coherent"), Gov.GetCurrentLevel(), EThermalGovernorLevel::EarlyHeadroom);
	if (OrigDrsSetBy < ECVF_SetByCommandline)
	{
		TestTrue(TEXT("Level 1 clamps DRS throttling ceiling <= 85"), DrsThrottleVar->GetFloat() > 0.0f && DrsThrottleVar->GetFloat() <= 85.0f);
	}
	if (OrigSpinSetBy < ECVF_SetByCommandline)
	{
		TestEqual(TEXT("Level 1 zeroes WorkerSpinCycles"), SpinVar->GetInt(), 0);
	}
	if (LumenVar && (LumenVar->GetFlags() & ECVF_SetByMask) < ECVF_SetByCommandline)
	{
		TestTrue(TEXT("Level 1 widens Lumen update interval >= 2"), LumenVar->GetInt() >= 2);
	}

	// Apply Level 2 PreCliff
	Gov.ApplyLevelForTesting(EThermalGovernorLevel::PreCliff);
	TestEqual(TEXT("ApplyLevelForTesting advances to PreCliff"), Gov.GetCurrentLevel(), EThermalGovernorLevel::PreCliff);
	if (OrigDrsSetBy < ECVF_SetByCommandline)
	{
		TestTrue(TEXT("Level 2 tightens DRS throttling ceiling <= 72"), DrsThrottleVar->GetFloat() > 0.0f && DrsThrottleVar->GetFloat() <= 72.0f);
	}

	// Return to Nominal -> exact baseline value AND priority restoration via ECVF_SetByTemp Unset
	Gov.ResetToNominal();
	TestEqual(TEXT("Governor returns to Nominal"), Gov.GetCurrentLevel(), EThermalGovernorLevel::Nominal);
	TestEqual(TEXT("DRS throttling ceiling restored exactly"), DrsThrottleVar->GetString(), OrigDrs);
	TestEqual(TEXT("DRS throttling priority preserved"), static_cast<uint32>(DrsThrottleVar->GetFlags() & ECVF_SetByMask), OrigDrsSetBy);
	TestEqual(TEXT("WorkerSpinCycles restored exactly"), SpinVar->GetString(), OrigSpin);
	TestEqual(TEXT("WorkerSpinCycles priority preserved"), static_cast<uint32>(SpinVar->GetFlags() & ECVF_SetByMask), OrigSpinSetBy);
	if (LumenVar)
	{
		TestEqual(TEXT("Lumen update interval restored exactly"), LumenVar->GetString(), OrigLumen);
	}

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FAdaptiveThermalGovernorFramePaceAndSubsystemTest,
	"System.Engine.Performance.AdaptiveThermalGovernor.FramePaceOverrideAndSubsystem",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::SmokeFilter)

bool FAdaptiveThermalGovernorFramePaceAndSubsystemTest::RunTest(const FString& Parameters)
{
	// 1. Verify UAdaptiveThermalGovernorSubsystem, FAdaptiveThermalStatus, and EAdaptiveThermalLevel reflection
	//    unconditionally (including Dedicated Server / !WITH_APPLICATION_CORE builds).
	UClass* SubsysClass = UAdaptiveThermalGovernorSubsystem::StaticClass();
	TestNotNull(TEXT("UAdaptiveThermalGovernorSubsystem UClass exists"), SubsysClass);
	TestNotNull(TEXT("FAdaptiveThermalStatus UScriptStruct exists"), FAdaptiveThermalStatus::StaticStruct());
	TestNotNull(TEXT("EAdaptiveThermalLevel UEnum exists"), StaticEnum<EAdaptiveThermalLevel>());
	if (SubsysClass)
	{
#if WITH_EDITORONLY_DATA
		TestTrue(TEXT("UAdaptiveThermalGovernorSubsystem has BlueprintType metadata"), SubsysClass->GetBoolMetaData(TEXT("BlueprintType")));
#endif
		TestNotNull(TEXT("BP GetThermalStatus reflected"), SubsysClass->FindFunctionByName(TEXT("GetThermalStatus")));
		TestNotNull(TEXT("BP GetCurrentLevel reflected"), SubsysClass->FindFunctionByName(TEXT("GetCurrentLevel")));
		TestNotNull(TEXT("BP IsFramePaceReduced reflected"), SubsysClass->FindFunctionByName(TEXT("IsFramePaceReduced")));
		TestNotNull(TEXT("BP GetBaselineFramePace reflected"), SubsysClass->FindFunctionByName(TEXT("GetBaselineFramePace")));
		TestNotNull(TEXT("BP GetActiveEmergencyFramePace reflected"), SubsysClass->FindFunctionByName(TEXT("GetActiveEmergencyFramePace")));
		TestNotNull(TEXT("BP GetEffectiveFramePace reflected"), SubsysClass->FindFunctionByName(TEXT("GetEffectiveFramePace")));
		TestNotNull(TEXT("BP IsGovernorActive reflected"), SubsysClass->FindFunctionByName(TEXT("IsGovernorActive")));
		TestNotNull(TEXT("BP SetTargetFramePace reflected"), SubsysClass->FindFunctionByName(TEXT("SetTargetFramePace")));

		FProperty* LevelDelProp = SubsysClass->FindPropertyByName(TEXT("OnThermalLevelChanged"));
		FProperty* StatusDelProp = SubsysClass->FindPropertyByName(TEXT("OnThermalStatusChanged"));
		TestNotNull(TEXT("BP OnThermalLevelChanged delegate reflected"), LevelDelProp);
		TestNotNull(TEXT("BP OnThermalStatusChanged delegate reflected"), StatusDelProp);
		if (LevelDelProp)
		{
			TestTrue(TEXT("OnThermalLevelChanged is BlueprintAssignable"), LevelDelProp->HasAnyPropertyFlags(CPF_BlueprintAssignable));
		}
		if (StatusDelProp)
		{
			TestTrue(TEXT("OnThermalStatusChanged is BlueprintAssignable"), StatusDelProp->HasAnyPropertyFlags(CPF_BlueprintAssignable));
		}
	}

	UAdaptiveThermalGovernorSubsystem* Subsystem = GEngine ? GEngine->GetEngineSubsystem<UAdaptiveThermalGovernorSubsystem>() : nullptr;
	if (GEngine)
	{
		TestNotNull(TEXT("GEngine auto-instantiated UAdaptiveThermalGovernorSubsystem"), Subsystem);
	}

#if WITH_APPLICATION_CORE
	if (IsRunningDedicatedServer())
	{
		return true;
	}

	IConsoleVariable* AllowStepDownCVar = IConsoleManager::Get().FindConsoleVariable(TEXT("r.ThermalGovernor.AllowFramePaceStepDown"));
	IConsoleVariable* EmergencyPaceCVar = IConsoleManager::Get().FindConsoleVariable(TEXT("r.ThermalGovernor.EmergencyFramePace"));
	IConsoleVariable* MaxFpsCVar = IConsoleManager::Get().FindConsoleVariable(TEXT("t.MaxFPS"));
	if (!TestNotNull(TEXT("AllowFramePaceStepDown CVar exists"), AllowStepDownCVar)
		|| !TestNotNull(TEXT("EmergencyFramePace CVar exists"), EmergencyPaceCVar)
		|| !TestNotNull(TEXT("t.MaxFPS CVar exists"), MaxFpsCVar))
	{
		return false;
	}

	// Snapshot host state using tagged ECVF_SetByTemp so Cleanup restores exact original values & SetBy priorities.
	static const FName TestCVarTag(TEXT("ThermalGovernorUnitTest"));
	const EConsoleVariableFlags TestTempFlags = static_cast<EConsoleVariableFlags>(ECVF_SetByTemp | ECVF_Set_ReplaceExistingTag);
	const float OrigMaxFps = MaxFpsCVar->GetFloat();
	const uint32 OrigMaxFpsSetBy = MaxFpsCVar->GetFlags() & ECVF_SetByMask;
#if PLATFORM_ANDROID
	const int32 OrigAndroidFramePace = FAndroidPlatformRHIFramePacer::IsEnabled() ? FPlatformRHIFramePacer::GetFramePace() : 0;
#elif PLATFORM_IOS
	IConsoleVariable* IosPrefCVar = IConsoleManager::Get().FindConsoleVariable(TEXT("ios.PreferredFrameRate"));
	const int32 OrigIosPref = IosPrefCVar ? IosPrefCVar->GetInt() : 0;
	const uint32 OrigIosPrefSetBy = IosPrefCVar ? (IosPrefCVar->GetFlags() & ECVF_SetByMask) : 0;
#endif

	FAdaptiveThermalGovernor& Gov = FAdaptiveThermalGovernor::Get();
	Gov.ResetToNominal();

	// Track delegate firings and strict ordering (OnLevelChanged always strictly precedes OnFramePaceOverrideChanged).
	int32 LevelChangedCount = 0;
	int32 OverrideChangedCount = 0;
	bool bLastOverrideReduced = false;
	int32 LastOverrideBaseline = -1;
	int32 LastOverrideEmergency = -1;
	int32 LastEventSeq = 0;
	int32 LevelEventSeq = 0;
	int32 OverrideEventSeq = 0;

	const FDelegateHandle LevelHandle = Gov.OnLevelChanged.AddLambda([&](EThermalGovernorLevel, EThermalGovernorLevel)
	{
		++LevelChangedCount;
		LevelEventSeq = ++LastEventSeq;
	});
	const FDelegateHandle OverrideHandle = Gov.OnFramePaceOverrideChanged.AddLambda([&](bool bReduced, int32 Baseline, int32 Emergency)
	{
		++OverrideChangedCount;
		bLastOverrideReduced = bReduced;
		LastOverrideBaseline = Baseline;
		LastOverrideEmergency = Emergency;
		OverrideEventSeq = ++LastEventSeq;
	});

	int32 SubsystemStatusCount = 0;
	FAdaptiveThermalStatus LastSubsystemStatus;
	FDelegateHandle SubsystemStatusHandle;
	if (Subsystem)
	{
		SubsystemStatusHandle = Subsystem->OnThermalStatusChangedNative.AddLambda([&](const FAdaptiveThermalStatus& InStatus)
		{
			++SubsystemStatusCount;
			LastSubsystemStatus = InStatus;
		});
	}

	auto Cleanup = [&]()
	{
		if (Subsystem && SubsystemStatusHandle.IsValid())
		{
			Subsystem->OnThermalStatusChangedNative.Remove(SubsystemStatusHandle);
			SubsystemStatusHandle.Reset();
		}
		Gov.OnLevelChanged.Remove(LevelHandle);
		Gov.OnFramePaceOverrideChanged.Remove(OverrideHandle);
		Gov.ResetToNominal();
		AllowStepDownCVar->Unset(ECVF_SetByTemp, TestCVarTag);
		EmergencyPaceCVar->Unset(ECVF_SetByTemp, TestCVarTag);
		if (OrigMaxFpsSetBy < ECVF_SetByConsole)
		{
			MaxFpsCVar->Unset(ECVF_SetByConsole);
		}
		if (OrigMaxFpsSetBy < ECVF_SetByConsoleVariablesIni)
		{
			MaxFpsCVar->Unset(ECVF_SetByConsoleVariablesIni);
		}
		if (OrigMaxFpsSetBy < ECVF_SetByGameOverride)
		{
			MaxFpsCVar->Unset(ECVF_SetByGameOverride);
		}
		else if (OrigMaxFpsSetBy == ECVF_SetByGameOverride)
		{
			MaxFpsCVar->Set(OrigMaxFps, ECVF_SetByGameOverride);
		}
#if PLATFORM_ANDROID
		if (OrigAndroidFramePace > 0 && FAndroidPlatformRHIFramePacer::IsEnabled() && FPlatformRHIFramePacer::SupportsFramePace(OrigAndroidFramePace))
		{
			FPlatformRHIFramePacer::SetFramePace(OrigAndroidFramePace);
		}
#elif PLATFORM_IOS
		if (IosPrefCVar)
		{
			if (OrigIosPrefSetBy < ECVF_SetByGameOverride)
			{
				IosPrefCVar->Unset(ECVF_SetByGameOverride);
			}
			else if (OrigIosPrefSetBy == ECVF_SetByGameOverride)
			{
				IosPrefCVar->Set(OrigIosPref, ECVF_SetByGameOverride);
			}
		}
#endif
	};

	AllowStepDownCVar->Set(1, TestTempFlags, TestCVarTag);
	EmergencyPaceCVar->Set(30, TestTempFlags, TestCVarTag);

#if !PLATFORM_ANDROID && !PLATFORM_IOS
	// Desktop path (macOS / Windows / Linux): exercises t.MaxFPS uniformly regardless of host display refresh rate.
	if (OrigMaxFpsSetBy <= ECVF_SetByGameOverride)
	{
		// 2. Baseline 60 FPS -> EarlyHeadroom / PreCliff stay completely invisible (no FPS reduction).
		const int32 SubsysCountBeforeNominalSet = SubsystemStatusCount;
		TestEqual(TEXT("SetTargetFramePace(60) while Nominal applies 60"),
			Subsystem ? Subsystem->SetTargetFramePace(60) : Gov.SetTargetFramePace(60), 60);
		TestFalse(TEXT("Nominal is not frame-pace-reduced"), Gov.IsFramePaceReduced());
		TestEqual(TEXT("Nominal baseline query is 0"), Gov.GetBaselineFramePace(), 0);
		TestEqual(TEXT("Nominal emergency pace query is 0"), Gov.GetActiveEmergencyFramePace(), 0);
		TestEqual(TEXT("Nominal effective pace is 60"), Gov.GetEffectiveFramePace(), 60);
		if (Subsystem)
		{
			TestTrue(TEXT("SetTargetFramePace(60) while Nominal notified Subsystem if EffectiveFramePace changed"),
				SubsystemStatusCount >= SubsysCountBeforeNominalSet);
			const int32 SubsysCountBeforeNominal30 = SubsystemStatusCount;
			TestEqual(TEXT("Subsystem SetTargetFramePace(30) while Nominal applies 30"), Subsystem->SetTargetFramePace(30), 30);
			TestEqual(TEXT("EffectiveFramePace change at Nominal fires OnThermalStatusChanged"), SubsystemStatusCount, SubsysCountBeforeNominal30 + 1);
			TestEqual(TEXT("Subsystem broadcast reports EffectiveFramePace=30"), LastSubsystemStatus.EffectiveFramePace, 30);
			TestEqual(TEXT("Restore baseline to 60 for escalation test"), Subsystem->SetTargetFramePace(60), 60);
		}

		Gov.ApplyLevelForTesting(EThermalGovernorLevel::EarlyHeadroom);
		TestFalse(TEXT("EarlyHeadroom does NOT reduce frame pace"), Gov.IsFramePaceReduced());
		TestEqual(TEXT("EarlyHeadroom does not fire OnFramePaceOverrideChanged"), OverrideChangedCount, 0);

		Gov.ApplyLevelForTesting(EThermalGovernorLevel::PreCliff);
		TestFalse(TEXT("PreCliff does NOT reduce frame pace"), Gov.IsFramePaceReduced());
		TestEqual(TEXT("PreCliff does not fire OnFramePaceOverrideChanged"), OverrideChangedCount, 0);

		// 3. PreCliff -> Emergency steps down 60 -> 30 and fires OnLevelChanged strictly BEFORE OnFramePaceOverrideChanged.
		const int32 SubsysCountBeforeEmergency = SubsystemStatusCount;
		Gov.ApplyLevelForTesting(EThermalGovernorLevel::Emergency);
		TestTrue(TEXT("Emergency reduces 60 FPS baseline"), Gov.IsFramePaceReduced());
		TestEqual(TEXT("Saved baseline pace is 60"), Gov.GetBaselineFramePace(), 60);
		TestEqual(TEXT("Active emergency pace is 30"), Gov.GetActiveEmergencyFramePace(), 30);
		TestEqual(TEXT("Effective frame pace is 30"), Gov.GetEffectiveFramePace(), 30);
		TestEqual(TEXT("t.MaxFPS is capped to 30"), FMath::RoundToInt(MaxFpsCVar->GetFloat()), 30);
		TestEqual(TEXT("Override delegate fired once"), OverrideChangedCount, 1);
		TestTrue(TEXT("Override delegate payload bReduced=true"), bLastOverrideReduced);
		TestEqual(TEXT("Override delegate payload Baseline=60"), LastOverrideBaseline, 60);
		TestEqual(TEXT("Override delegate payload Emergency=30"), LastOverrideEmergency, 30);
		TestTrue(TEXT("OnLevelChanged fired strictly before OnFramePaceOverrideChanged"), LevelEventSeq > 0 && OverrideEventSeq > LevelEventSeq);

		if (Subsystem)
		{
			TestEqual(TEXT("Subsystem OnThermalStatusChanged deduplicated to 1 broadcast on combined transition"),
				SubsystemStatusCount, SubsysCountBeforeEmergency + 1);
			TestEqual(TEXT("Subsystem broadcast Level matches Emergency"), LastSubsystemStatus.Level, EAdaptiveThermalLevel::Emergency);
			TestTrue(TEXT("Subsystem broadcast bIsFramePaceReduced is true"), LastSubsystemStatus.bIsFramePaceReduced);
			TestEqual(TEXT("Subsystem broadcast BaselineFramePace is 60"), LastSubsystemStatus.BaselineFramePace, 60);
			TestEqual(TEXT("Subsystem broadcast ActiveEmergencyFramePace is 30"), LastSubsystemStatus.ActiveEmergencyFramePace, 30);

			// Steady Emergency reconciliation emits 0 redundant broadcasts.
			Gov.ApplyLevelForTesting(EThermalGovernorLevel::Emergency);
			TestEqual(TEXT("Steady Emergency reconciliation emits 0 redundant broadcasts"),
				SubsystemStatusCount, SubsysCountBeforeEmergency + 1);

			const FAdaptiveThermalStatus Status = Subsystem->GetThermalStatus();
			TestEqual(TEXT("Subsystem Level matches Emergency"), Status.Level, EAdaptiveThermalLevel::Emergency);
			TestTrue(TEXT("Subsystem bIsFramePaceReduced is true"), Status.bIsFramePaceReduced);
			TestEqual(TEXT("Subsystem BaselineFramePace is 60"), Status.BaselineFramePace, 60);
			TestEqual(TEXT("Subsystem ActiveEmergencyFramePace is 30"), Status.ActiveEmergencyFramePace, 30);
			TestEqual(TEXT("Subsystem EffectiveFramePace is 30"), Status.EffectiveFramePace, 30);
		}

		// 4. Cooldown Emergency -> PreCliff restores baseline 60 FPS and clears override.
		Gov.ApplyLevelForTesting(EThermalGovernorLevel::PreCliff);
		TestFalse(TEXT("Cooldown to PreCliff clears IsFramePaceReduced"), Gov.IsFramePaceReduced());
		TestEqual(TEXT("Cooldown restores t.MaxFPS to 60"), FMath::RoundToInt(MaxFpsCVar->GetFloat()), 60);
		TestEqual(TEXT("Override delegate fired on restore"), OverrideChangedCount, 2);
		TestFalse(TEXT("Restore delegate payload bReduced=false"), bLastOverrideReduced);
		TestEqual(TEXT("Restore delegate payload Baseline=0"), LastOverrideBaseline, 0);

		// 5. Player ALREADY at 30 FPS entering Emergency must NOT falsely report IsFramePaceReduced!
		Gov.ResetToNominal();
		const int32 PrevOverrideCount5 = OverrideChangedCount;
		TestEqual(TEXT("Player sets 30 FPS while Nominal"), Gov.SetTargetFramePace(30), 30);
		Gov.ApplyLevelForTesting(EThermalGovernorLevel::Emergency);
		TestFalse(TEXT("Already-30-FPS player does NOT report IsFramePaceReduced"), Gov.IsFramePaceReduced());
		TestEqual(TEXT("Already-30-FPS player gets Baseline=0"), Gov.GetBaselineFramePace(), 0);
		TestEqual(TEXT("Already-30-FPS player does not fire override delegate"), OverrideChangedCount, PrevOverrideCount5);

		// 6. While hot in Emergency at 30 FPS, player opens Settings and picks 60 FPS (then 120 FPS):
		//    Governor keeps 30 FPS while hot, updates Baseline=60 -> 120, and promotes to 120 FPS on cooldown!
		const int32 ReturnedPaceHot60 = Subsystem ? Subsystem->SetTargetFramePace(60) : Gov.SetTargetFramePace(60);
		TestEqual(TEXT("SetTargetFramePace(60) while hot keeps effective pace at 30"), ReturnedPaceHot60, 30);
		TestTrue(TEXT("SetTargetFramePace(60) while hot sets IsFramePaceReduced=true"), Gov.IsFramePaceReduced());
		TestEqual(TEXT("SetTargetFramePace(60) while hot saves Baseline=60"), Gov.GetBaselineFramePace(), 60);
		TestEqual(TEXT("SetTargetFramePace(60) while hot sets Active=30"), Gov.GetActiveEmergencyFramePace(), 30);
		TestEqual(TEXT("SetTargetFramePace(60) while hot fires override delegate"), OverrideChangedCount, PrevOverrideCount5 + 1);

		const int32 ReturnedPaceHot120 = Subsystem ? Subsystem->SetTargetFramePace(120) : Gov.SetTargetFramePace(120);
		TestEqual(TEXT("SetTargetFramePace(120) while hot keeps effective pace at 30"), ReturnedPaceHot120, 30);
		TestEqual(TEXT("SetTargetFramePace(120) updates saved Baseline=120"), Gov.GetBaselineFramePace(), 120);
		TestEqual(TEXT("SetTargetFramePace(120) fires override delegate"), OverrideChangedCount, PrevOverrideCount5 + 2);

		Gov.ApplyLevelForTesting(EThermalGovernorLevel::PreCliff);
		TestFalse(TEXT("Cooldown promotes to newly requested 120 FPS and clears override"), Gov.IsFramePaceReduced());
		TestEqual(TEXT("Cooldown applies saved 120 FPS"), FMath::RoundToInt(MaxFpsCVar->GetFloat()), 120);

		// 7. Player at 60 FPS hits Emergency (60 -> 30), then explicitly selects 30 FPS in Settings:
		//    Override clears immediately, and cooldown preserves the player's explicit 30 FPS!
		Gov.SetTargetFramePace(60);
		Gov.ApplyLevelForTesting(EThermalGovernorLevel::Emergency);
		TestTrue(TEXT("Re-entered Emergency with 60->30 clamp"), Gov.IsFramePaceReduced());
		const int32 LevelCountBeforeChoice = LevelChangedCount;
		const int32 OverrideCountBeforeChoice = OverrideChangedCount;
		const int32 SubsysCountBeforeChoice = SubsystemStatusCount;

		TestEqual(TEXT("Player picks 30 FPS in Settings during Emergency"), Gov.SetTargetFramePace(30), 30);
		TestFalse(TEXT("Explicit 30 FPS clears IsFramePaceReduced immediately"), Gov.IsFramePaceReduced());
		TestEqual(TEXT("Explicit 30 FPS does not spuriously fire OnLevelChanged"), LevelChangedCount, LevelCountBeforeChoice);
		TestEqual(TEXT("Explicit 30 FPS fires OnFramePaceOverrideChanged"), OverrideChangedCount, OverrideCountBeforeChoice + 1);
		TestFalse(TEXT("Explicit 30 FPS delegate payload bReduced=false"), bLastOverrideReduced);
		if (Subsystem)
		{
			TestEqual(TEXT("Explicit 30 FPS fires Subsystem OnThermalStatusChanged once in-place"), SubsystemStatusCount, SubsysCountBeforeChoice + 1);
			TestFalse(TEXT("Subsystem broadcast now reports bIsFramePaceReduced=false"), LastSubsystemStatus.bIsFramePaceReduced);
		}

		Gov.ApplyLevelForTesting(EThermalGovernorLevel::PreCliff);
		TestEqual(TEXT("Cooldown preserves player's explicit 30 FPS instead of snapping back to 60"), FMath::RoundToInt(MaxFpsCVar->GetFloat()), 30);
		Gov.ResetToNominal();
		TestEqual(TEXT("ResetToNominal also preserves player's explicit 30 FPS"), FMath::RoundToInt(MaxFpsCVar->GetFloat()), 30);

		// 8. Negative pace requests must never corrupt active Emergency state.
		Gov.SetTargetFramePace(60);
		Gov.ApplyLevelForTesting(EThermalGovernorLevel::Emergency);
		TestTrue(TEXT("Clamped 60->30 before invalid input check"), Gov.IsFramePaceReduced());
		TestEqual(TEXT("Negative target pace ignored"), Gov.SetTargetFramePace(-15), 30);
		TestTrue(TEXT("Negative target pace preserves IsFramePaceReduced"), Gov.IsFramePaceReduced());
		TestEqual(TEXT("Negative target pace preserves Baseline=60"), Gov.GetBaselineFramePace(), 60);

		// 9. Live CVar toggle AllowFramePaceStepDown=0 while staying in Emergency restores 60 and notifies.
		const int32 OverrideCountBeforeToggle = OverrideChangedCount;
		AllowStepDownCVar->Set(0, TestTempFlags, TestCVarTag);
		Gov.ApplyLevelForTesting(EThermalGovernorLevel::Emergency);
		TestFalse(TEXT("AllowFramePaceStepDown=0 clears IsFramePaceReduced in-place"), Gov.IsFramePaceReduced());
		TestEqual(TEXT("AllowFramePaceStepDown=0 restores 60 FPS"), FMath::RoundToInt(MaxFpsCVar->GetFloat()), 60);
		TestEqual(TEXT("AllowFramePaceStepDown=0 fires override delegate"), OverrideChangedCount, OverrideCountBeforeToggle + 1);

		// Re-enable AllowFramePaceStepDown=1 -> re-clamps 60 -> 30.
		AllowStepDownCVar->Set(1, TestTempFlags, TestCVarTag);
		Gov.ApplyLevelForTesting(EThermalGovernorLevel::Emergency);
		TestTrue(TEXT("Re-enabling AllowFramePaceStepDown re-clamps 60->30"), Gov.IsFramePaceReduced());
		TestEqual(TEXT("Re-clamped pace is 30"), FMath::RoundToInt(MaxFpsCVar->GetFloat()), 30);

		// 10. Live CVar adjustment EmergencyFramePace 30 -> 20 -> 30 -> 60 while in Emergency reconciles cleanly.
		EmergencyPaceCVar->Set(20, TestTempFlags, TestCVarTag);
		Gov.ApplyLevelForTesting(EThermalGovernorLevel::Emergency);
		TestTrue(TEXT("Live EmergencyFramePace=20 keeps IsFramePaceReduced"), Gov.IsFramePaceReduced());
		TestEqual(TEXT("Live EmergencyFramePace=20 preserves Baseline=60"), Gov.GetBaselineFramePace(), 60);
		TestEqual(TEXT("Live EmergencyFramePace=20 updates Active=20"), Gov.GetActiveEmergencyFramePace(), 20);
		TestEqual(TEXT("t.MaxFPS updated to 20"), FMath::RoundToInt(MaxFpsCVar->GetFloat()), 20);

		EmergencyPaceCVar->Set(60, TestTempFlags, TestCVarTag);
		Gov.ApplyLevelForTesting(EThermalGovernorLevel::Emergency);
		TestFalse(TEXT("EmergencyFramePace >= Baseline clears IsFramePaceReduced"), Gov.IsFramePaceReduced());
		TestEqual(TEXT("EmergencyFramePace >= Baseline restores 60 FPS"), FMath::RoundToInt(MaxFpsCVar->GetFloat()), 60);
		EmergencyPaceCVar->Set(30, TestTempFlags, TestCVarTag);

		// 11. Desktop uncapped (0): entering Emergency caps uncapped -> 30 (Baseline=0), and choosing 0 while hot keeps 30 until cooldown!
		Gov.ResetToNominal();
		Gov.SetTargetFramePace(0);
		TestEqual(TEXT("Uncapped t.MaxFPS is 0"), FMath::RoundToInt(MaxFpsCVar->GetFloat()), 0);
		Gov.ApplyLevelForTesting(EThermalGovernorLevel::Emergency);
		TestTrue(TEXT("Emergency caps uncapped desktop session to 30"), Gov.IsFramePaceReduced());
		TestEqual(TEXT("Uncapped baseline reports Baseline=0"), Gov.GetBaselineFramePace(), 0);
		TestEqual(TEXT("Uncapped emergency cap is 30"), Gov.GetActiveEmergencyFramePace(), 30);
		TestEqual(TEXT("t.MaxFPS is 30"), FMath::RoundToInt(MaxFpsCVar->GetFloat()), 30);
		Gov.ApplyLevelForTesting(EThermalGovernorLevel::PreCliff);
		TestFalse(TEXT("Cooldown clears uncapped override"), Gov.IsFramePaceReduced());
		TestEqual(TEXT("Cooldown restores uncapped t.MaxFPS=0"), FMath::RoundToInt(MaxFpsCVar->GetFloat()), 0);

		Gov.SetTargetFramePace(60);
		Gov.ApplyLevelForTesting(EThermalGovernorLevel::Emergency);
		TestEqual(TEXT("Selecting Uncapped (0) while hot keeps 30 FPS thermal protection"), Gov.SetTargetFramePace(0), 30);
		TestTrue(TEXT("Selecting Uncapped (0) while hot keeps IsFramePaceReduced=true"), Gov.IsFramePaceReduced());
		TestEqual(TEXT("Selecting Uncapped (0) while hot updates Baseline=0"), Gov.GetBaselineFramePace(), 0);
		Gov.ApplyLevelForTesting(EThermalGovernorLevel::PreCliff);
		TestEqual(TEXT("Cooldown restores player's chosen Uncapped (0)"), FMath::RoundToInt(MaxFpsCVar->GetFloat()), 0);

		// 12. Same-frame EmergencyFramePace drop (30 -> 20) + SetTargetFramePace(30) preserves Baseline > Active invariant (30 -> 20).
		Gov.ResetToNominal();
		Gov.SetTargetFramePace(60);
		Gov.ApplyLevelForTesting(EThermalGovernorLevel::Emergency);
		EmergencyPaceCVar->Set(20, TestTempFlags, TestCVarTag);
		TestEqual(TEXT("Same-frame SetTargetFramePace(30) under EmergencyFramePace=20 re-clamps to 20"), Gov.SetTargetFramePace(30), 20);
		TestTrue(TEXT("Same-frame re-clamp keeps IsFramePaceReduced=true"), Gov.IsFramePaceReduced());
		TestEqual(TEXT("Same-frame re-clamp saves Baseline=30"), Gov.GetBaselineFramePace(), 30);
		TestEqual(TEXT("Same-frame re-clamp updates Active=20"), Gov.GetActiveEmergencyFramePace(), 20);
		Gov.ApplyLevelForTesting(EThermalGovernorLevel::PreCliff);
		TestEqual(TEXT("Cooldown restores 30 FPS"), FMath::RoundToInt(MaxFpsCVar->GetFloat()), 30);
		EmergencyPaceCVar->Set(30, TestTempFlags, TestCVarTag);

		// 13. Console override (ECVF_SetByConsole) is respected without clobbering, and GetEffectiveFramePace reflects live pace immediately.
		Gov.ResetToNominal();
		Gov.SetTargetFramePace(60);
		Gov.ApplyLevelForTesting(EThermalGovernorLevel::Emergency);
		TestEqual(TEXT("Clamped to 30 before console override"), Gov.GetEffectiveFramePace(), 30);
		MaxFpsCVar->Set(75.0f, ECVF_SetByConsole);
		TestEqual(TEXT("GetEffectiveFramePace immediately reflects console 75 FPS before tick"), Gov.GetEffectiveFramePace(), 75);
		Gov.ApplyLevelForTesting(EThermalGovernorLevel::Emergency);
		TestFalse(TEXT("Console override clears IsFramePaceReduced cleanly"), Gov.IsFramePaceReduced());
		TestEqual(TEXT("Governor does not overwrite console 75 FPS"), FMath::RoundToInt(MaxFpsCVar->GetFloat()), 75);
		MaxFpsCVar->Unset(ECVF_SetByConsole);

		// 14. Re-entrant SetTargetFramePace(30) inside OnFramePaceOverrideChanged converges in strict chronological order.
		Gov.ResetToNominal();
		Gov.SetTargetFramePace(60);
		int32 ReentrantTriggerCount = 0;
		const FDelegateHandle ReentrantHandle = Gov.OnFramePaceOverrideChanged.AddLambda([&](bool bReduced, int32, int32)
		{
			if (bReduced && ReentrantTriggerCount == 0)
			{
				++ReentrantTriggerCount;
				Gov.SetTargetFramePace(30);
			}
		});
		Gov.ApplyLevelForTesting(EThermalGovernorLevel::Emergency);
		Gov.OnFramePaceOverrideChanged.Remove(ReentrantHandle);
		TestEqual(TEXT("Re-entrant callback fired exactly once"), ReentrantTriggerCount, 1);
		TestFalse(TEXT("Re-entrant SetTargetFramePace(30) converged to IsFramePaceReduced=false"), Gov.IsFramePaceReduced());
		TestFalse(TEXT("Earlier-bound OnFramePaceOverrideChanged listener received final bReduced=false"), bLastOverrideReduced);
		Gov.ResetToNominal();
		TestEqual(TEXT("Post-reentrant ResetToNominal preserves 30 FPS"), FMath::RoundToInt(MaxFpsCVar->GetFloat()), 30);

		// 15. Re-entrant Gov.SetTargetFramePace(30) & (120) inside Gov.OnLevelChanged never desyncs Subsystem or inverts ordering!
		if (Subsystem)
		{
			Gov.ResetToNominal();
			Gov.SetTargetFramePace(60);
			const FDelegateHandle LevelMutate30Handle = Gov.OnLevelChanged.AddLambda([&](EThermalGovernorLevel, EThermalGovernorLevel NewLevel)
			{
				if (NewLevel == EThermalGovernorLevel::Emergency)
				{
					Gov.SetTargetFramePace(30);
				}
			});
			Gov.ApplyLevelForTesting(EThermalGovernorLevel::Emergency);
			Gov.OnLevelChanged.Remove(LevelMutate30Handle);
			TestFalse(TEXT("Gov.SetTargetFramePace(30) inside OnLevelChanged converges Gov to false"), Gov.IsFramePaceReduced());
			TestFalse(TEXT("Gov.SetTargetFramePace(30) inside OnLevelChanged converges Subsystem HUD to false (no desync)"),
				LastSubsystemStatus.bIsFramePaceReduced);
			TestEqual(TEXT("Subsystem live status also reports bIsFramePaceReduced=false"), Subsystem->IsFramePaceReduced(), false);

			Gov.ResetToNominal();
			Gov.SetTargetFramePace(60);
			LevelEventSeq = 0;
			OverrideEventSeq = 0;
			const FDelegateHandle LevelMutate120Handle = Gov.OnLevelChanged.AddLambda([&](EThermalGovernorLevel, EThermalGovernorLevel NewLevel)
			{
				if (NewLevel == EThermalGovernorLevel::Emergency)
				{
					Gov.SetTargetFramePace(120);
				}
			});
			Gov.ApplyLevelForTesting(EThermalGovernorLevel::Emergency);
			Gov.OnLevelChanged.Remove(LevelMutate120Handle);
			TestTrue(TEXT("Gov.SetTargetFramePace(120) inside OnLevelChanged preserves OnLevelChanged before OnFramePaceOverrideChanged"),
				LevelEventSeq > 0 && OverrideEventSeq > LevelEventSeq);
			TestEqual(TEXT("Subsystem converged BaselineFramePace=120"), LastSubsystemStatus.BaselineFramePace, 120);
		}

		// 16. Subsystem native re-entrancy converges cleanly without stale overwrite.
		if (Subsystem)
		{
			Gov.ResetToNominal();
			Gov.SetTargetFramePace(60);
			int32 SubsysReentrantTriggers = 0;
			const FDelegateHandle SubsysReentrantHandle = Subsystem->OnThermalStatusChangedNative.AddLambda([&](const FAdaptiveThermalStatus& InStatus)
			{
				if (InStatus.bIsFramePaceReduced && SubsysReentrantTriggers == 0)
				{
					++SubsysReentrantTriggers;
					Subsystem->SetTargetFramePace(30);
				}
			});
			Gov.ApplyLevelForTesting(EThermalGovernorLevel::Emergency);
			Subsystem->OnThermalStatusChangedNative.Remove(SubsysReentrantHandle);
			TestEqual(TEXT("Subsystem re-entrant callback triggered once"), SubsysReentrantTriggers, 1);
			TestFalse(TEXT("Subsystem converged to bIsFramePaceReduced=false"), Subsystem->IsFramePaceReduced());
			TestFalse(TEXT("Subsystem last broadcast status converged to bIsFramePaceReduced=false"), LastSubsystemStatus.bIsFramePaceReduced);
		}

		// 17. ResetToNominal clears stale LastSample so GetThermalStatus does not leak old headroom.
		Gov.ResetToNominal();
		if (Subsystem)
		{
			const FAdaptiveThermalStatus CleanStatus = Subsystem->GetThermalStatus();
			TestTrue(TEXT("ResetToNominal resets HeadroomForecast < 0"), CleanStatus.HeadroomForecast < 0.0f);
			TestFalse(TEXT("ResetToNominal resets bBatteryMode=false"), CleanStatus.bBatteryMode);
		}

		// 18. Higher-priority ConsoleVariables.ini (0x0A) outranking GameOverride (0x09) must NOT drop an active Emergency clamp!
		//     And if AllowFramePaceStepDown flips 1->0 before Tick(), SetTargetFramePace immediately clears stale override state.
		Gov.ResetToNominal();
		MaxFpsCVar->Set(60.0f, ECVF_SetByConsoleVariablesIni);
		Gov.ApplyLevelForTesting(EThermalGovernorLevel::Emergency);
		TestTrue(TEXT("ConsoleVariables.ini 60 FPS still gets clamped to 30 in Emergency"), Gov.IsFramePaceReduced());
		TestEqual(TEXT("SetTargetFramePace(30) under ConsoleVariables.ini preserves active 30 clamp"), Gov.SetTargetFramePace(30), 30);
		TestTrue(TEXT("Active Emergency clamp stays intact under ConsoleVariables.ini"), Gov.IsFramePaceReduced());
		TestEqual(TEXT("t.MaxFPS remains 30 under Emergency clamp"), FMath::RoundToInt(MaxFpsCVar->GetFloat()), 30);
		if (AllowStepDownCVar)
		{
			AllowStepDownCVar->Set(0, TestTempFlags, TestCVarTag);
			TestEqual(TEXT("Disabling step-down before Tick + SetTargetFramePace immediately restores ConsoleVariables.ini 60 FPS"),
				Gov.SetTargetFramePace(30), 60);
			TestFalse(TEXT("Stale IsFramePaceReduced cleared immediately when step-down disabled under ConsoleVariables.ini"),
				Gov.IsFramePaceReduced());
			TestEqual(TEXT("Baseline cleared immediately when step-down disabled under ConsoleVariables.ini"),
				Gov.GetBaselineFramePace(), 0);
			AllowStepDownCVar->Set(1, TestTempFlags, TestCVarTag);
		}
		Gov.ResetToNominal();
		TestEqual(TEXT("Cooldown restores ConsoleVariables.ini 60 FPS"), FMath::RoundToInt(MaxFpsCVar->GetFloat()), 60);
		MaxFpsCVar->Unset(ECVF_SetByConsoleVariablesIni);

		// 19. UEngine::SetMaxFPS (called by UGameUserSettings::ApplyNonResolutionSettings) while clamped in Emergency
		//     must NOT echo an untagged ECVF_SetByTemp entry or brick thermal protection!
		if (GEngine)
		{
			Gov.ResetToNominal();
			Gov.SetTargetFramePace(60);
			Gov.ApplyLevelForTesting(EThermalGovernorLevel::Emergency);
			TestTrue(TEXT("Clamped 60->30 before UEngine::SetMaxFPS test"), Gov.IsFramePaceReduced());
			GEngine->SetMaxFPS(120.0f);
			TestTrue(TEXT("GEngine->SetMaxFPS(120) while hot keeps thermal clamp active"), Gov.IsFramePaceReduced());
			TestEqual(TEXT("GEngine->SetMaxFPS(120) while hot keeps t.MaxFPS=30"), FMath::RoundToInt(MaxFpsCVar->GetFloat()), 30);
			TestEqual(TEXT("GEngine->SetMaxFPS(120) while hot updates Baseline=120"), Gov.GetBaselineFramePace(), 120);
			Gov.ApplyLevelForTesting(EThermalGovernorLevel::PreCliff);
			TestFalse(TEXT("Cooldown after GEngine->SetMaxFPS(120) clears override"), Gov.IsFramePaceReduced());
			TestEqual(TEXT("Cooldown restores 120 FPS without untagged ECVF_SetByTemp lock"), FMath::RoundToInt(MaxFpsCVar->GetFloat()), 120);
			TestTrue(TEXT("Post-cooldown t.MaxFPS priority is <= ECVF_SetByGameOverride (not stuck at SetByTemp)"),
				(MaxFpsCVar->GetFlags() & ECVF_SetByMask) <= ECVF_SetByGameOverride);

			// Also verify GEngine->SetMaxFPS(30) while hot releases override & survives cooldown
			Gov.SetTargetFramePace(60);
			Gov.ApplyLevelForTesting(EThermalGovernorLevel::Emergency);
			GEngine->SetMaxFPS(30.0f);
			TestFalse(TEXT("GEngine->SetMaxFPS(30) while hot releases thermal override"), Gov.IsFramePaceReduced());
			Gov.ApplyLevelForTesting(EThermalGovernorLevel::PreCliff);
			TestEqual(TEXT("Cooldown preserves GEngine->SetMaxFPS(30)"), FMath::RoundToInt(MaxFpsCVar->GetFloat()), 30);
		}

		// 20. Shutdown() while in Emergency restores actuators silently (0 gameplay/UI delegate broadcasts during engine exit!).
		Gov.Init();
		Gov.SetTargetFramePace(60);
		Gov.ApplyLevelForTesting(EThermalGovernorLevel::Emergency);
		TestTrue(TEXT("Clamped 60->30 before Shutdown silence test"), Gov.IsFramePaceReduced());
		const int32 LevelCountBeforeShutdown = LevelChangedCount;
		const int32 OverrideCountBeforeShutdown = OverrideChangedCount;
		const int32 SubsysCountBeforeShutdown = SubsystemStatusCount;
		Gov.Shutdown();
		TestFalse(TEXT("Shutdown clears IsFramePaceReduced"), Gov.IsFramePaceReduced());
		TestEqual(TEXT("Shutdown restores t.MaxFPS to 60"), FMath::RoundToInt(MaxFpsCVar->GetFloat()), 60);
		TestEqual(TEXT("Shutdown emits 0 OnLevelChanged broadcasts"), LevelChangedCount, LevelCountBeforeShutdown);
		TestEqual(TEXT("Shutdown emits 0 OnFramePaceOverrideChanged broadcasts"), OverrideChangedCount, OverrideCountBeforeShutdown);
		TestEqual(TEXT("Shutdown emits 0 Subsystem OnThermalStatusChanged broadcasts"), SubsystemStatusCount, SubsysCountBeforeShutdown);
		Gov.Init();
		// Re-sync live Editor Subsystem cache cleanly back to Nominal after silent Shutdown test.
		Gov.ApplyLevelForTesting(EThermalGovernorLevel::EarlyHeadroom);
		Gov.ResetToNominal();
	}
#elif PLATFORM_ANDROID
	// Android-safe smoke check: never call FPlatformRHIFramePacer::SupportsFramePace(0) directly (Rate % 0 UB).
	TestEqual(TEXT("Android SetTargetFramePace(0) safely ignored without div-by-zero"), Gov.SetTargetFramePace(0), Gov.GetEffectiveFramePace());
	if (FAndroidPlatformRHIFramePacer::IsEnabled()
		&& FPlatformRHIFramePacer::SupportsFramePace(60)
		&& FPlatformRHIFramePacer::SupportsFramePace(30))
	{
		TestEqual(TEXT("Android SetTargetFramePace(60)"), Gov.SetTargetFramePace(60), 60);
		Gov.ApplyLevelForTesting(EThermalGovernorLevel::Emergency);
		TestTrue(TEXT("Android Emergency steps down 60->30"), Gov.IsFramePaceReduced());
		TestEqual(TEXT("Android Emergency Baseline=60"), Gov.GetBaselineFramePace(), 60);
		TestEqual(TEXT("Android Emergency Active=30"), Gov.GetActiveEmergencyFramePace(), 30);
		TestEqual(TEXT("Android SetTargetFramePace(30) clears override"), Gov.SetTargetFramePace(30), 30);
		TestFalse(TEXT("Android explicit 30 clears IsFramePaceReduced"), Gov.IsFramePaceReduced());
		Gov.ResetToNominal();
		TestEqual(TEXT("Android cooldown preserves explicit 30 FPS"), FPlatformRHIFramePacer::GetFramePace(), 30);
	}
#elif PLATFORM_IOS
	// iOS-safe smoke check: SetTargetFramePace(0) safely ignored; positive targets drive ios.PreferredFrameRate cleanly.
	TestEqual(TEXT("iOS SetTargetFramePace(0) safely ignored"), Gov.SetTargetFramePace(0), Gov.GetEffectiveFramePace());
	if (IosPrefCVar && OrigIosPrefSetBy <= ECVF_SetByGameOverride && FIOSPlatformRHIFramePacer::IsEnabled())
	{
		Gov.SetTargetFramePace(60);
		Gov.ApplyLevelForTesting(EThermalGovernorLevel::Emergency);
		TestTrue(TEXT("iOS Emergency steps down 60->30 via ios.PreferredFrameRate"), Gov.IsFramePaceReduced());
		TestEqual(TEXT("iOS Emergency ios.PreferredFrameRate=30"), IosPrefCVar->GetInt(), 30);
		Gov.ApplyLevelForTesting(EThermalGovernorLevel::PreCliff);
		TestFalse(TEXT("iOS cooldown clears IsFramePaceReduced"), Gov.IsFramePaceReduced());
		TestEqual(TEXT("iOS cooldown restores ios.PreferredFrameRate=60"), IosPrefCVar->GetInt(), 60);
	}
#endif

	Cleanup();
#endif // WITH_APPLICATION_CORE

	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
