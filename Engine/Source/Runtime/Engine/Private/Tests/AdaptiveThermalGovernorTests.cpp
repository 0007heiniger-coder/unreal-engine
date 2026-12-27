// Copyright Epic Games, Inc. All Rights Reserved.
// Use of this file is governed by the Unreal Engine End User License Agreement in LICENSE.txt (https://www.unrealengine.com/eula), unless a custom license from Epic governs your use.

#include "CoreMinimal.h"
#include "HAL/IConsoleManager.h"
#include "Misc/AutomationTest.h"
#include "Performance/AdaptiveThermalGovernor.h"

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

#endif // WITH_DEV_AUTOMATION_TESTS
