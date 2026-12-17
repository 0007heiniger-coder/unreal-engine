// Copyright Epic Games, Inc. All Rights Reserved.
// Use of this file is governed by the Unreal Engine End User License Agreement in LICENSE.txt (https://www.unrealengine.com/eula), unless a custom license from Epic governs your use.

#include "CoreMinimal.h"
#include "Misc/AutomationTest.h"
#include "OpenXRMetaQuestAdaptiveScaler.h"
#include "OpenXRMetaQuestExtension.h"
#include "IOpenXRMetaQuestModule.h"
#include "InputCoreTypes.h"

#if WITH_DEV_AUTOMATION_TESTS

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FOpenXRMetaQuestAdaptiveScalerTest,
	"XR.OpenXRMetaQuest.AdaptiveScaler",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FOpenXRMetaQuestAdaptiveScalerTest::RunTest(const FString& Parameters)
{
	FOpenXRMetaQuestAdaptiveScaler Scaler;
	FOpenXRMetaQuestAdaptiveScaleConfig Config;
	Config.bEnableDynamicResolution = true;
	Config.bEnableAdaptiveFoveation = true;
	Config.MinResolutionScale = 0.75f;
	Config.MaxResolutionScale = 1.0f;
	Config.TargetGPUBudgetFraction = 0.85f; // 90Hz -> 9.444ms high threshold
	Config.DownCooldownFrames = 2;
	Config.UpCooldownFrames = 4;
	Config.MinFoveationLevel = 1;
	Config.MaxFoveationLevel = 3;

	Scaler.Reset(1.0f, 2);

	// 1. Verify values > 1.0 are strictly clamped to 1.0 for xr.MobilePrimaryScalingMode=2 RawOutput safety.
	FOpenXRMetaQuestAdaptiveScaleConfig OverMaxConfig = Config;
	OverMaxConfig.MaxResolutionScale = 1.35f;
	FOpenXRMetaQuestAdaptiveScaleStepResult ClampRes = Scaler.Update(4.0f, 90.0f, OverMaxConfig);
	for (int32 i = 0; i < 12; ++i)
	{
		ClampRes = Scaler.Update(4.0f, 90.0f, OverMaxConfig);
	}
	TestTrue(TEXT("RawOutput max resolution scale never exceeds 1.0"), ClampRes.ResolutionScale <= 1.0f + 1e-4f);

	Scaler.Reset(1.0f, 2);

	// 2. Within budget hysteresis band -> no change
	FOpenXRMetaQuestAdaptiveScaleStepResult StepRes = Scaler.Update(8.5f, 90.0f, Config);
	TestFalse(TEXT("No scale change inside budget band"), StepRes.bScaleChanged);
	TestFalse(TEXT("No foveation change inside budget band"), StepRes.bFoveationChanged);
	TestEqual(TEXT("Initial scale preserved"), StepRes.ResolutionScale, 1.0f);

	// 3. Mild overload (10.0ms at 90Hz) -> raises foveation first before dropping resolution
	for (int32 i = 0; i < 6; ++i)
	{
		StepRes = Scaler.Update(10.0f, 90.0f, Config);
	}
	TestEqual(TEXT("Foveation stepped up to High (3) under mild overload"), StepRes.FoveationLevel, 3);

	// 4. Sustained heavy overload (12.5ms at 90Hz) -> drops resolution toward min clamp
	for (int32 i = 0; i < 40; ++i)
	{
		StepRes = Scaler.Update(12.5f, 90.0f, Config);
	}
	TestTrue(TEXT("Scale stepped down under sustained heavy overload"), StepRes.ResolutionScale < 0.90f);
	TestTrue(TEXT("Scale never drops below MinResolutionScale"), StepRes.ResolutionScale >= Config.MinResolutionScale - 1e-4f);

	// 5. Ample headroom (5.0ms at 90Hz) -> recovers scale first, then relaxes foveation
	for (int32 i = 0; i < 120; ++i)
	{
		StepRes = Scaler.Update(5.0f, 90.0f, Config);
	}
	TestTrue(TEXT("Scale recovered to 1.0 under ample headroom"), StepRes.ResolutionScale >= 0.99f && StepRes.ResolutionScale <= 1.0f + 1e-4f);
	TestEqual(TEXT("Foveation relaxed back to MinFoveationLevel"), StepRes.FoveationLevel, Config.MinFoveationLevel);

	// 6. Invalid / zero GPU time samples are safely ignored
	const float ScaleBeforeZero = StepRes.ResolutionScale;
	StepRes = Scaler.Update(0.0f, 120.0f, Config);
	TestEqual(TEXT("Zero GPU sample preserves scale"), StepRes.ResolutionScale, ScaleBeforeZero);
	TestTrue(TEXT("120Hz budget calculated correctly (~7.08ms)"), FMath::IsNearlyEqual(StepRes.BudgetMs, (1000.0f / 120.0f) * 0.85f, 0.05f));

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FOpenXRMetaQuestConversionsAndKeysTest,
	"XR.OpenXRMetaQuest.ConversionsAndTouchPlusKeys",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ProductFilter)

bool FOpenXRMetaQuestConversionsAndKeysTest::RunTest(const FString& Parameters)
{
	TestEqual(TEXT("CPU domain"), FOpenXRMetaQuestModule::ToXrPerfDomain(EOpenXRMetaQuestPerfDomain::CPU), XR_PERF_SETTINGS_DOMAIN_CPU_EXT);
	TestEqual(TEXT("GPU domain"), FOpenXRMetaQuestModule::ToXrPerfDomain(EOpenXRMetaQuestPerfDomain::GPU), XR_PERF_SETTINGS_DOMAIN_GPU_EXT);
	TestEqual(TEXT("Boost perf level"), FOpenXRMetaQuestModule::ToXrPerfLevel(EOpenXRMetaQuestPerfLevel::Boost), XR_PERF_SETTINGS_LEVEL_BOOST_EXT);
	TestEqual(TEXT("Rec709 color space roundtrip"),
		FOpenXRMetaQuestModule::FromXrColorSpace(FOpenXRMetaQuestModule::ToXrColorSpace(EOpenXRMetaQuestColorSpace::Rec709)),
		EOpenXRMetaQuestColorSpace::Rec709);
	TestEqual(TEXT("Quest color space roundtrip"),
		FOpenXRMetaQuestModule::FromXrColorSpace(FOpenXRMetaQuestModule::ToXrColorSpace(EOpenXRMetaQuestColorSpace::Quest)),
		EOpenXRMetaQuestColorSpace::Quest);

	// Verify module StartupModule registered all 10 Touch Plus keys with NotBlueprintBindableKey.
	TestTrue(TEXT("OpenXRMetaQuest module loaded"), IOpenXRMetaQuestModule::IsAvailable());
	const FKey AllTouchPlusKeys[] = {
		OpenXRMetaQuestKeys::TouchPlus_Left_Trigger_Force,
		OpenXRMetaQuestKeys::TouchPlus_Right_Trigger_Force,
		OpenXRMetaQuestKeys::TouchPlus_Left_Trigger_Curl,
		OpenXRMetaQuestKeys::TouchPlus_Right_Trigger_Curl,
		OpenXRMetaQuestKeys::TouchPlus_Left_Trigger_Slide,
		OpenXRMetaQuestKeys::TouchPlus_Right_Trigger_Slide,
		OpenXRMetaQuestKeys::TouchPlus_Left_Trigger_Proximity,
		OpenXRMetaQuestKeys::TouchPlus_Right_Trigger_Proximity,
		OpenXRMetaQuestKeys::TouchPlus_Left_Thumb_Proximity,
		OpenXRMetaQuestKeys::TouchPlus_Right_Thumb_Proximity,
	};
	for (const FKey& Key : AllTouchPlusKeys)
	{
		TSharedPtr<FKeyDetails> Details = EKeys::GetKeyDetails(Key);
		TestTrue(FString::Printf(TEXT("TouchPlus key registered: %s"), *Key.ToString()), Details.IsValid());
		if (Details.IsValid())
		{
			TestFalse(FString::Printf(TEXT("TouchPlus key marked NotBlueprintBindableKey for OpenXRInput legacy compatibility: %s"), *Key.ToString()), Details->IsBindableInBlueprints());
		}
	}

	// Verify headless self-test passes with zero failures when session is optional, and fails when active session is required.
	const FOpenXRMetaQuestSelfTestResult HeadlessSelfTest = IOpenXRMetaQuestModule::Get().RunHardwareSelfTest(false);
	TestTrue(TEXT("Headless self-test passes with zero failures"), HeadlessSelfTest.bPassed && HeadlessSelfTest.FailedChecks == 0);

	const FOpenXRMetaQuestSelfTestResult StrictSelfTest = IOpenXRMetaQuestModule::Get().RunHardwareSelfTest(true);
	TestFalse(TEXT("Strict hardware self-test fails when no OpenXR session is active"), StrictSelfTest.bPassed);

	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
