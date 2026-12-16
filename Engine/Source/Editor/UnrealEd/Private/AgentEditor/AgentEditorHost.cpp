// Copyright Epic Games, Inc. All Rights Reserved.
// Use of this file is governed by the Unreal Engine End User License Agreement in LICENSE.txt (https://www.unrealengine.com/eula), unless a custom license from Epic governs your use.

#include "AgentEditor/AgentEditorHost.h"
#include "AgentEditor/AgentEditorCli.h"

#include "Editor.h"
#include "Editor/EditorEngine.h"
#include "Editor/UnrealEdEngine.h"
#include "EditorModeManager.h"
#include "Elements/Framework/TypedElementSelectionSet.h"
#include "Engine/GameViewportClient.h"
#include "Engine/Selection.h"
#include "Engine/World.h"
#include "Features/IModularFeatures.h"
#include "Framework/Application/SlateApplication.h"
#include "HAL/IConsoleManager.h"
#include "IImageWrapper.h"
#include "IImageWrapperModule.h"
#include "Interfaces/IEditorMainFrameProvider.h"
#include "Misc/AgentMode.h"
#include "Misc/App.h"
#include "Misc/CommandLine.h"
#include "Misc/FileHelper.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"
#include "Modules/ModuleManager.h"
#include "RenderingThread.h"
#include "Settings/LevelEditorPlaySettings.h"
#include "Slate/SGameLayerManager.h"
#include "Slate/SceneViewport.h"
#include "UnrealClient.h"
#include "UnrealEdGlobals.h"

DEFINE_LOG_CATEGORY_STATIC(LogAgentEditor, Log, All);

namespace UE::AgentEditor
{
	namespace Private
	{
		static TAutoConsoleVariable<int32> CVarAgentEditorRealtime(
			TEXT("AgentEditor.Realtime"),
			0,
			TEXT("When 1, the -AgentEditor viewport renders continuously in Edit Mode. When 0 (default), it renders on demand when dirty or during PIE."),
			ECVF_Default);

		static TAutoConsoleVariable<int32> CVarAgentEditorGrid(
			TEXT("AgentEditor.Grid"),
			0,
			TEXT("When 1, draws the editor floor grid in the -AgentEditor viewport (default 0 for clean agent renders)."),
			ECVF_Default);

		static TAutoConsoleVariable<int32> CVarAgentEditorSettleFrames(
			TEXT("AgentEditor.SettleFrames"),
			2,
			TEXT("Default number of on-demand frames rendered after scene/camera mutations in -AgentEditor mode."),
			ECVF_Default);

		static TAutoConsoleVariable<float> CVarAgentEditorIdleTickRate(
			TEXT("AgentEditor.IdleTickRate"),
			15.0f,
			TEXT("Max engine tick rate (Hz) while -AgentEditor is idle in Edit Mode (not in PIE, not realtime, no pending settle frames or CLI work). 0 disables throttling."),
			ECVF_Default);

		static const FText DisableRealtimeOnPIEText = NSLOCTEXT("AgentEditor", "DisableRealtimeOnPIE", "Disable AgentEditor Viewport Realtime for PIE");
		static const FText AgentEditorRealtimeOverrideText = NSLOCTEXT("AgentEditor", "AgentEditorRealtimeOverride", "AgentEditor Explicit Realtime");
	}

	// =========================================================================
	// FAgentEditorMainFrameProvider
	// =========================================================================

	class FAgentEditorMainFrameProvider : public IEditorMainFrameProvider
	{
	public:
		explicit FAgentEditorMainFrameProvider(FAgentEditorHost& InHost)
			: Host(InHost)
		{
		}

		virtual bool IsRequestingMainFrameControl() const override
		{
			return UE::AgentMode::IsAgentEditorEnabled();
		}

		virtual FMainFrameWindowOverrides GetDesiredWindowConfiguration() const override
		{
			FMainFrameWindowOverrides Overrides;
			const FString ProjectName = FApp::HasProjectName() ? FString(FApp::GetProjectName()) : TEXT("UnrealEngine");
			Overrides.WindowTitle = FText::FromString(FString::Printf(TEXT("Unreal Agent Editor - %s"), *ProjectName));
			const FIntPoint Res = Host.GetDesiredResolution();
			Overrides.WindowSize = FVector2D(static_cast<double>(Res.X), static_cast<double>(Res.Y));
			Overrides.bInitiallyMaximized = false;
			Overrides.CenterRules = EAutoCenter::PreferredWorkArea;
			const bool bOffScreen = FSlateApplication::IsInitialized() && FSlateApplication::Get().IsRenderingOffScreen();
			Overrides.bEmbedTitleAreaContent = bOffScreen;
			Overrides.bIsUserSizable = !bOffScreen;
			Overrides.bSupportsMaximize = !bOffScreen;
			Overrides.bSupportsMinimize = !bOffScreen;
			return Overrides;
		}

		virtual TSharedRef<SWidget> CreateMainFrameContentWidget() const override
		{
			TSharedRef<SAgentEditorViewport> NewViewport = SNew(SAgentEditorViewport);
			Host.SetViewportWidget(NewViewport);
			return NewViewport;
		}

	private:
		FAgentEditorHost& Host;
	};

	// =========================================================================
	// FAgentEditorViewportClient
	// =========================================================================

	FAgentEditorViewportClient::FAgentEditorViewportClient(const TSharedPtr<SEditorViewport>& InViewport)
		: FLevelEditorViewportClient(nullptr)
	{
		EditorViewportWidget = InViewport;

		SetViewportType(LVT_Perspective);
		SetViewModes(VMI_Lit, VMI_Lit);
		SetViewLocation(FVector(-400.0, 0.0, 200.0));
		SetViewRotation(FRotator(-15.0, 0.0, 0.0));

		// Clean visual defaults for agentic rendering (toggleable via CVar or CLI).
		DrawHelper.bDrawGrid = (Private::CVarAgentEditorGrid.GetValueOnGameThread() != 0);
		DrawHelper.bDrawPivot = false;
		DrawHelper.bDrawBaseInfo = false;
		DrawHelper.bDrawWorldBox = false;
		DrawHelper.bDrawKillZ = false;
		EngineShowFlags.SetGrid(DrawHelper.bDrawGrid);
		EngineShowFlags.SetSelectionOutline(false);
		bSetListenerPosition = true;

		// Default to on-demand rendering in Edit Mode unless explicitly enabled.
		const bool bStartRealtime =
			FParse::Param(FCommandLine::Get(), TEXT("AgentEditorRealtime")) ||
			(Private::CVarAgentEditorRealtime.GetValueOnGameThread() != 0);
		SetRealtime(bStartRealtime);

		// Register as the active level editing viewport so built-in toolsets
		// (SceneCaptureToolset, EditorToolset, RedrawAllViewports) find us immediately.
		GCurrentLevelEditingViewportClient = this;

		// Render initial settle frames once Slate lays out the viewport.
		RequestSettleFrames(FMath::Max(2, Private::CVarAgentEditorSettleFrames.GetValueOnGameThread()));
	}

	FAgentEditorViewportClient::~FAgentEditorViewportClient()
	{
		if (GCurrentLevelEditingViewportClient == this)
		{
			GCurrentLevelEditingViewportClient = nullptr;
		}
		if (GLastKeyLevelEditingViewportClient == this)
		{
			GLastKeyLevelEditingViewportClient = nullptr;
		}
	}

	void FAgentEditorViewportClient::Tick(float DeltaSeconds)
	{
		FLevelEditorViewportClient::Tick(DeltaSeconds);
	}

	bool FAgentEditorViewportClient::InputKey(const FInputKeyEventArgs& InEventArgs)
	{
		// Wake on-demand rendering and unthrottle ticks when a local user interacts with the viewport window.
		LastInputTimeSeconds = FPlatformTime::Seconds();
		RequestSettleFrames(2);
		return FLevelEditorViewportClient::InputKey(InEventArgs);
	}

	bool FAgentEditorViewportClient::InputAxis(const FInputKeyEventArgs& InEventArgs)
	{
		LastInputTimeSeconds = FPlatformTime::Seconds();
		RequestSettleFrames(2);
		return FLevelEditorViewportClient::InputAxis(InEventArgs);
	}

	void FAgentEditorViewportClient::RequestSettleFrames(int32 NumFrames)
	{
		PendingSettleFrames = FMath::Max(PendingSettleFrames, FMath::Max(1, NumFrames));
		Invalidate(true, false);
		if (TSharedPtr<SEditorViewport> ViewportPtr = EditorViewportWidget.Pin())
		{
			ViewportPtr->Invalidate();
		}
	}

	bool FAgentEditorViewportClient::ConsumeSettleFrame()
	{
		if (PendingSettleFrames > 0)
		{
			--PendingSettleFrames;
			Invalidate(false, false);
			if (TSharedPtr<SEditorViewport> ViewportPtr = EditorViewportWidget.Pin())
			{
				ViewportPtr->Invalidate();
			}
		}
		return PendingSettleFrames > 0;
	}

	void FAgentEditorViewportClient::HandleMapChanged(UWorld* InWorld, EMapChangeType MapChangeType)
	{
		OnMapChanged(InWorld, MapChangeType);
	}

	void FAgentEditorViewportClient::SetGridEnabled(bool bEnabled)
	{
		DrawHelper.bDrawGrid = bEnabled;
		EngineShowFlags.SetGrid(bEnabled);
		RequestSettleFrames(2);
	}

	// =========================================================================
	// SAgentEditorViewport
	// =========================================================================

	void SAgentEditorViewport::Construct(const FArguments& InArgs)
	{
		SEditorViewport::Construct(SEditorViewport::FArguments());

		ActiveViewport = SceneViewport;

		if (AgentViewportClient.IsValid())
		{
			// Always report visible in -AgentEditor mode so -RenderOffScreen and
			// on-demand rendering never get suppressed by idle LastTickTime thresholds.
			AgentViewportClient->VisibilityDelegate.BindSP(this, &SAgentEditorViewport::IsVisible);
		}
	}

	SAgentEditorViewport::~SAgentEditorViewport()
	{
		if (PIEPreviewFeatureLevelChangedHandle.IsValid() && GEditor)
		{
			GEditor->OnPreviewShaderPlatformChanged().Remove(PIEPreviewFeatureLevelChangedHandle);
			PIEPreviewFeatureLevelChangedHandle.Reset();
		}

		if (HasPlayInEditorViewport() && FSlateApplication::IsInitialized())
		{
			FSlateApplication::Get().UnregisterGameViewport();
		}

		// Release extra references to SceneViewport before ~SEditorViewport() asserts SceneViewport.IsUnique().
		InactiveViewportWidgetEditorContent.Reset();
		InactiveViewport.Reset();
		ActiveViewport.Reset();
		PlayClient.Reset();
		AgentViewportClient.Reset();
	}

	TSharedRef<FEditorViewportClient> SAgentEditorViewport::MakeEditorViewportClient()
	{
		AgentViewportClient = MakeShared<FAgentEditorViewportClient>(SharedThis(this));
		return AgentViewportClient.ToSharedRef();
	}

	bool SAgentEditorViewport::IsVisible() const
	{
		return true;
	}

	void SAgentEditorViewport::Tick(const FGeometry& AllottedGeometry, const double InCurrentTime, const float InDeltaTime)
	{
		SEditorViewport::Tick(AllottedGeometry, InCurrentTime, InDeltaTime);

		if (!IsPlayInEditorViewportActive() && AgentViewportClient.IsValid())
		{
			if (!AgentViewportClient->IsRealtime() && AgentViewportClient->GetPendingSettleFrames() > 0)
			{
				AgentViewportClient->ConsumeSettleFrame();
			}
		}
	}

	void SAgentEditorViewport::StartPlayInEditorSession(UGameViewportClient* InPlayClient, const bool bInSimulateInEditor)
	{
		check(!HasPlayInEditorViewport());
		check(!InactiveViewport.IsValid());
		check(ActiveViewport.IsValid() && AgentViewportClient.IsValid());
		check(ActiveViewport->GetClient() == AgentViewportClient.Get());

		SavedPrePIELocation = AgentViewportClient->GetViewLocation();
		SavedPrePIERotation = AgentViewportClient->GetViewRotation();
		bHasSavedPrePIECamera = true;

		AgentViewportClient->PrepareCameraForPIE();
		PlayClient = InPlayClient;

		InactiveViewport = ActiveViewport;
		InactiveViewportWidgetEditorContent = ViewportWidget->GetContent();

		FSlateApplication::Get().ClearKeyboardFocus(EFocusCause::SetDirectly);

		ActiveViewport = FSceneViewport::Create(PlayClient.Get(), ViewportWidget.ToSharedRef());
		ActiveViewport->SetPlayInEditorViewport(true);

		const ULevelEditorPlaySettings* PlaySettings = GetDefault<ULevelEditorPlaySettings>();
		const bool bGameGetsMouseControl = PlaySettings ? PlaySettings->GameGetsMouseControl : false;
		ActiveViewport->SetPlayInEditorGetsMouseControl(bGameGetsMouseControl);
		ActiveViewport->SetPlayInEditorIsSimulate(bInSimulateInEditor);
		ActiveViewport->OnPlayWorldViewportSwapped(*InactiveViewport);

		AgentViewportClient->AddRealtimeOverride(false, Private::DisableRealtimeOnPIEText);

		FSlateApplication::Get().RegisterGameViewport(ViewportWidget.ToSharedRef());

		if (GEngine)
		{
			GEngine->BroadcastLevelActorListChanged();
		}

		if (GEditor)
		{
			PIEPreviewFeatureLevelChangedHandle = GEditor->OnPreviewShaderPlatformChanged().AddLambda(
				[WeakPlayClient = TWeakObjectPtr<UGameViewportClient>(InPlayClient)](EShaderPlatform NewShaderPlatform)
				{
					if (UGameViewportClient* PinnedClient = WeakPlayClient.Get())
					{
						if (UWorld* PlayWorld = PinnedClient->GetWorld())
						{
							PlayWorld->ShaderPlatformChanged(NewShaderPlatform, true);
						}
					}
				});
		}

		UE_LOG(LogAgentEditor, Log, TEXT("Started in-window %s session in SAgentEditorViewport."),
			bInSimulateInEditor ? TEXT("SIE") : TEXT("PIE"));
	}

	void SAgentEditorViewport::EndPlayInEditorSession()
	{
		if (!HasPlayInEditorViewport())
		{
			return;
		}

		if (FSlateApplication::IsInitialized())
		{
			FSlateApplication::Get().UnregisterGameViewport();
		}

		if (AgentViewportClient.IsValid())
		{
			AgentViewportClient->RemoveRealtimeOverride(Private::DisableRealtimeOnPIEText, /*bCheckMissingOverride=*/false);
		}

		PlayClient.Reset();

		if (IsPlayInEditorViewportActive() && InactiveViewport.IsValid())
		{
			{
				TSharedPtr<FSceneViewport> EndingGameViewport = ActiveViewport;
				ActiveViewport = InactiveViewport;
				ActiveViewport->OnPlayWorldViewportSwapped(*EndingGameViewport);
			}

			if (AgentViewportClient.IsValid())
			{
				AgentViewportClient->RestoreCameraFromPIE();
				AgentViewportClient->RemoveCameraRoll();
				if (bHasSavedPrePIECamera)
				{
					AgentViewportClient->SetViewLocation(SavedPrePIELocation);
					AgentViewportClient->SetViewRotation(SavedPrePIERotation);
					bHasSavedPrePIECamera = false;
				}
			}
		}

		InactiveViewport.Reset();

		if (ViewportWidget.IsValid() && ActiveViewport.IsValid())
		{
			ViewportWidget->SetViewportInterface(ActiveViewport.ToSharedRef());
			ViewportWidget->SetContent(InactiveViewportWidgetEditorContent);
		}
		InactiveViewportWidgetEditorContent.Reset();

		if (PIEPreviewFeatureLevelChangedHandle.IsValid() && GEditor)
		{
			GEditor->OnPreviewShaderPlatformChanged().Remove(PIEPreviewFeatureLevelChangedHandle);
			PIEPreviewFeatureLevelChangedHandle.Reset();
		}

		if (GEngine)
		{
			GEngine->BroadcastLevelActorListChanged();
		}

		// Force fresh frames back in Edit Mode.
		RequestRenderFrames(FMath::Max(2, Private::CVarAgentEditorSettleFrames.GetValueOnGameThread()));

		UE_LOG(LogAgentEditor, Log, TEXT("Ended in-window PIE session; restored SAgentEditorViewport to Edit Mode."));
	}

	void SAgentEditorViewport::SwapViewportsForSimulateInEditor()
	{
		if (!IsPlayInEditorViewportActive() || !InactiveViewport.IsValid())
		{
			return;
		}

		FSlateApplication::Get().UnregisterGameViewport();

		TSharedPtr<FSceneViewport> TempViewport = ActiveViewport;
		ActiveViewport = InactiveViewport;
		InactiveViewport = TempViewport;

		ViewportWidget->SetContent(InactiveViewportWidgetEditorContent);
		ActiveViewport->OnPlayWorldViewportSwapped(*InactiveViewport);

		if (TSharedPtr<IGameLayerManager> GameLayerManager = PlayClient.IsValid() ? PlayClient->GetGameLayerManager() : nullptr)
		{
			GameLayerManager->SetSceneViewport(ActiveViewport.Get());
		}

		ViewportWidget->SetViewportInterface(ActiveViewport.ToSharedRef());
		RequestRenderFrames(2);
	}

	void SAgentEditorViewport::SwapViewportsForPlayInEditor()
	{
		if (IsPlayInEditorViewportActive() || !HasPlayInEditorViewport() || !InactiveViewport.IsValid())
		{
			return;
		}

		TSharedPtr<FSceneViewport> TempViewport = ActiveViewport;
		ActiveViewport = InactiveViewport;
		InactiveViewport = TempViewport;

		ActiveViewport->OnPlayWorldViewportSwapped(*InactiveViewport);

		if (TSharedPtr<IGameLayerManager> GameLayerManager = PlayClient.IsValid() ? PlayClient->GetGameLayerManager() : nullptr)
		{
			GameLayerManager->SetSceneViewport(ActiveViewport.Get());
		}

		InactiveViewportWidgetEditorContent = ViewportWidget->GetContent();
		ViewportWidget->SetViewportInterface(ActiveViewport.ToSharedRef());
		FSlateApplication::Get().RegisterGameViewport(ViewportWidget.ToSharedRef());
	}

	void SAgentEditorViewport::OnSimulateSessionStarted()
	{
		if (AgentViewportClient.IsValid())
		{
			AgentViewportClient->SetIsSimulateInEditorViewport(true);
		}
	}

	void SAgentEditorViewport::OnSimulateSessionFinished()
	{
		if (AgentViewportClient.IsValid())
		{
			AgentViewportClient->SetIsSimulateInEditorViewport(false);
		}
	}

	void SAgentEditorViewport::RegisterGameViewportIfPIE()
	{
		if (ActiveViewport.IsValid() && ActiveViewport->IsPlayInEditorViewport())
		{
			FSlateApplication::Get().RegisterGameViewport(ViewportWidget.ToSharedRef());
		}
	}

	bool SAgentEditorViewport::HasPlayInEditorViewport() const
	{
		return (ActiveViewport.IsValid() && ActiveViewport->IsPlayInEditorViewport()) ||
			(InactiveViewport.IsValid() && InactiveViewport->IsPlayInEditorViewport());
	}

	bool SAgentEditorViewport::IsPlayInEditorViewportActive() const
	{
		return ActiveViewport.IsValid() && ActiveViewport->IsPlayInEditorViewport();
	}

	TSharedPtr<FSceneViewport> SAgentEditorViewport::GetSharedActiveViewport() const
	{
		return ActiveViewport;
	}

	FEditorViewportClient& SAgentEditorViewport::GetAssetViewportClient()
	{
		check(AgentViewportClient.IsValid());
		return *AgentViewportClient;
	}

	FViewport* SAgentEditorViewport::GetActiveViewport()
	{
		return ActiveViewport.Get();
	}

	void SAgentEditorViewport::MakeImmersive(const bool bWantImmersive, const bool bAllowAnimation)
	{
		bImmersive = bWantImmersive;
	}

	bool SAgentEditorViewport::IsImmersive() const
	{
		return bImmersive;
	}

	void SAgentEditorViewport::ToggleGameView()
	{
		if (AgentViewportClient.IsValid())
		{
			AgentViewportClient->SetGameView(!AgentViewportClient->IsInGameView());
			RequestRenderFrames(2);
		}
	}

	bool SAgentEditorViewport::IsInGameView() const
	{
		return AgentViewportClient.IsValid() && AgentViewportClient->IsInGameView();
	}

	void SAgentEditorViewport::AddOverlayWidget(TSharedRef<SWidget> OverlaidWidget, int32 ZOrder)
	{
		SEditorViewport::AddOverlayWidget(OverlaidWidget, ZOrder);
	}

	void SAgentEditorViewport::RemoveOverlayWidget(TSharedRef<SWidget> OverlaidWidget)
	{
		SEditorViewport::RemoveOverlayWidget(OverlaidWidget);
	}

	TSharedRef<const SWidget> SAgentEditorViewport::AsWidget() const
	{
		return SharedThis(this);
	}

	TSharedRef<SWidget> SAgentEditorViewport::AsWidget()
	{
		return SharedThis(this);
	}

	TWeakPtr<SViewport> SAgentEditorViewport::GetViewportWidget()
	{
		return ViewportWidget;
	}

	void SAgentEditorViewport::RequestRenderFrames(int32 NumFrames)
	{
		if (AgentViewportClient.IsValid())
		{
			AgentViewportClient->RequestSettleFrames(NumFrames);
		}
		Invalidate();
	}

	void SAgentEditorViewport::SetRealtimeEnabled(bool bEnabled)
	{
		if (!AgentViewportClient.IsValid())
		{
			return;
		}
		AgentViewportClient->RemoveRealtimeOverride(Private::AgentEditorRealtimeOverrideText, /*bCheckMissingOverride=*/false);
		if (AgentViewportClient->IsRealtime() != bEnabled)
		{
			if (CanToggleRealtime())
			{
				OnToggleRealtime();
			}
			else
			{
				AgentViewportClient->SetRealtime(bEnabled);
				AgentViewportClient->AddRealtimeOverride(bEnabled, Private::AgentEditorRealtimeOverrideText);
				if (bEnabled)
				{
					Invalidate();
				}
			}
		}
		Private::CVarAgentEditorRealtime->Set(bEnabled ? 1 : 0, ECVF_SetByCode);
	}

	bool SAgentEditorViewport::IsRealtimeEnabled() const
	{
		return AgentViewportClient.IsValid() && AgentViewportClient->IsRealtime();
	}

	FAgentCaptureResult SAgentEditorViewport::CaptureFrameToPng(const FString& OutputPath) const
	{
		FAgentCaptureResult Result;
		Result.OutputPath = OutputPath;

		FSceneViewport* TargetViewport = ActiveViewport.Get();
		if (!TargetViewport)
		{
			Result.ErrorMessage = TEXT("No active FSceneViewport available");
			return Result;
		}

		// Ensure viewport has valid non-zero dimensions and a freshly drawn backbuffer.
		FIntPoint Size = TargetViewport->GetSizeXY();
		if (Size.X <= 0 || Size.Y <= 0)
		{
			const FIntPoint FallbackRes = FAgentEditorHost::Get().GetDesiredResolution();
			TargetViewport->UpdateViewportRHI(false, FallbackRes.X, FallbackRes.Y, EWindowMode::Windowed, PF_Unknown);
			Size = TargetViewport->GetSizeXY();
		}

		if (Size.X <= 0 || Size.Y <= 0)
		{
			Result.ErrorMessage = TEXT("Viewport size is zero (cannot capture)");
			return Result;
		}

		// Synchronously draw the active viewport (Edit or PIE) and flush GPU commands before ReadPixels.
		TargetViewport->Draw(true);
		FlushRenderingCommands();

		TArray<FColor> Pixels;
		if (!TargetViewport->ReadPixels(Pixels))
		{
			Result.ErrorMessage = TEXT("FViewport::ReadPixels returned false");
			return Result;
		}

		if (Pixels.Num() != Size.X * Size.Y)
		{
			Result.ErrorMessage = FString::Printf(TEXT("Pixel count mismatch: got %d expected %d (%dx%d)"),
				Pixels.Num(), Size.X * Size.Y, Size.X, Size.Y);
			return Result;
		}

		int64 NonBlackPixels = 0;
		for (FColor& Pixel : Pixels)
		{
			if (Pixel.R > 2 || Pixel.G > 2 || Pixel.B > 2)
			{
				++NonBlackPixels;
			}
			Pixel.A = 255;
		}

		IImageWrapperModule& ImageWrapperModule = FModuleManager::LoadModuleChecked<IImageWrapperModule>(FName("ImageWrapper"));
		TSharedPtr<IImageWrapper> ImageWrapper = ImageWrapperModule.CreateImageWrapper(EImageFormat::PNG);
		if (!ImageWrapper.IsValid() ||
			!ImageWrapper->SetRaw(Pixels.GetData(), Pixels.Num() * sizeof(FColor), Size.X, Size.Y, ERGBFormat::BGRA, 8))
		{
			Result.ErrorMessage = TEXT("Failed to initialize PNG ImageWrapper");
			return Result;
		}

		const TArray64<uint8> CompressedPng = ImageWrapper->GetCompressed(0);
		if (CompressedPng.Num() == 0)
		{
			Result.ErrorMessage = TEXT("PNG compression produced 0 bytes");
			return Result;
		}

		const FString FullPath = FPaths::ConvertRelativePathToFull(OutputPath);
		IFileManager::Get().MakeDirectory(*FPaths::GetPath(FullPath), true);

		if (!FFileHelper::SaveArrayToFile(CompressedPng, *FullPath))
		{
			Result.ErrorMessage = FString::Printf(TEXT("Failed to write PNG file: %s"), *FullPath);
			return Result;
		}

		Result.bSuccess = true;
		Result.OutputPath = FullPath;
		Result.Width = Size.X;
		Result.Height = Size.Y;
		Result.FileSizeBytes = CompressedPng.Num();
		Result.NonBlackRatio = Pixels.Num() > 0 ? static_cast<double>(NonBlackPixels) / static_cast<double>(Pixels.Num()) : 0.0;
		return Result;
	}

	// =========================================================================
	// FAgentEditorHost
	// =========================================================================

	FAgentEditorHost& FAgentEditorHost::Get()
	{
		static FAgentEditorHost Instance;
		return Instance;
	}

	FAgentEditorHost::~FAgentEditorHost()
	{
		Shutdown();
	}

	void FAgentEditorHost::Initialize()
	{
		if (bInitialized || !UE::AgentMode::IsAgentEditorEnabled())
		{
			return;
		}

		int32 ResX = 1280;
		int32 ResY = 720;
		FParse::Value(FCommandLine::Get(), TEXT("ResX="), ResX);
		FParse::Value(FCommandLine::Get(), TEXT("ResY="), ResY);
		DesiredResolution = FIntPoint(FMath::Clamp(ResX, 320, 7680), FMath::Clamp(ResY, 240, 4320));

		float CmdIdleHz = -1.0f;
		if (FParse::Value(FCommandLine::Get(), TEXT("AgentEditorIdleHz="), CmdIdleHz) && CmdIdleHz >= 0.0f)
		{
			Private::CVarAgentEditorIdleTickRate->Set(CmdIdleHz, ECVF_SetByCommandline);
		}

		// SLevelEditor normally creates and binds the editor's UTypedElementSelectionSet.
		// Since -AgentEditor bypasses SLevelEditor, bind our own lightweight selection set so
		// UEdMode::Enter(), FEditorModeTools, and EditorActorSubsystem never dereference null.
		if (GUnrealEd && (!GUnrealEd->GetSelectedActors()->GetElementSelectionSet()))
		{
			UTypedElementSelectionSet* NewSelectionSet = NewObject<UTypedElementSelectionSet>(GetTransientPackage(), NAME_None, RF_Transactional);
			SelectionSet.Reset(NewSelectionSet);
			GUnrealEd->GetSelectedActors()->SetElementSelectionSet(NewSelectionSet);
			GUnrealEd->GetSelectedComponents()->SetElementSelectionSet(NewSelectionSet);
		}

		MainFrameProvider = MakeUnique<FAgentEditorMainFrameProvider>(*this);
		IModularFeatures::Get().RegisterModularFeature(
			IEditorMainFrameProvider::GetModularFeatureName(),
			MainFrameProvider.Get());

		TickerHandle = FTSTicker::GetCoreTicker().AddTicker(
			FTickerDelegate::CreateRaw(this, &FAgentEditorHost::TickHost),
			0.0f);

		bInitialized = true;

		UE_LOG(LogAgentEditor, Log, TEXT("Initialized -AgentEditor single-viewport host (%dx%d, RenderOffScreen=%s)."),
			DesiredResolution.X,
			DesiredResolution.Y,
			FParse::Param(FCommandLine::Get(), TEXT("RenderOffScreen")) ? TEXT("true") : TEXT("false"));
	}

	void FAgentEditorHost::OnEditorInitialized()
	{
		if (!bInitialized)
		{
			return;
		}

		// Sync CVar realtime state if toggled via CLI/ini.
		if (TSharedPtr<SAgentEditorViewport> Viewport = ViewportWidget.Pin())
		{
			Viewport->RequestRenderFrames(FMath::Max(2, Private::CVarAgentEditorSettleFrames.GetValueOnGameThread()));
		}

		// Start CLI JSON-RPC bridge if requested.
		FString ScriptPath;
		const bool bEnableCli =
			FParse::Param(FCommandLine::Get(), TEXT("AgentEditorCLI")) ||
			FParse::Value(FCommandLine::Get(), TEXT("AgentEditorScript="), ScriptPath);

		if (bEnableCli)
		{
			CliBridge = MakeUnique<FAgentEditorCli>(*this);
			CliBridge->Start(ScriptPath);
		}
	}

	void FAgentEditorHost::Shutdown()
	{
		if (CliBridge)
		{
			CliBridge->Stop();
			CliBridge.Reset();
		}

		if (TickerHandle.IsValid())
		{
			FTSTicker::GetCoreTicker().RemoveTicker(TickerHandle);
			TickerHandle.Reset();
		}

		if (MainFrameProvider)
		{
			IModularFeatures::Get().UnregisterModularFeature(
				IEditorMainFrameProvider::GetModularFeatureName(),
				MainFrameProvider.Get());
			MainFrameProvider.Reset();
		}

		if (SelectionSet.IsValid())
		{
			if (GUnrealEd && UObjectInitialized())
			{
				if (USelection* SelectedActors = GUnrealEd->GetSelectedActors())
				{
					if (SelectedActors->GetElementSelectionSet() == SelectionSet.Get())
					{
						SelectedActors->SetElementSelectionSet(nullptr);
					}
				}
				if (USelection* SelectedComponents = GUnrealEd->GetSelectedComponents())
				{
					if (SelectedComponents->GetElementSelectionSet() == SelectionSet.Get())
					{
						SelectedComponents->SetElementSelectionSet(nullptr);
					}
				}
			}
			SelectionSet.Reset();
		}

		ViewportWidget.Reset();
		bInitialized = false;
	}

	void FAgentEditorHost::SetViewportWidget(const TSharedPtr<SAgentEditorViewport>& InViewport)
	{
		ViewportWidget = InViewport;
	}

	TSharedPtr<IAssetViewport> FAgentEditorHost::GetAssetViewport() const
	{
		return ViewportWidget.Pin();
	}

	TSharedPtr<FAgentEditorViewportClient> FAgentEditorHost::GetViewportClient() const
	{
		if (TSharedPtr<SAgentEditorViewport> Viewport = ViewportWidget.Pin())
		{
			return Viewport->GetAgentViewportClient();
		}
		return nullptr;
	}

	FViewport* FAgentEditorHost::GetActiveViewport() const
	{
		if (TSharedPtr<SAgentEditorViewport> Viewport = ViewportWidget.Pin())
		{
			return Viewport->GetActiveViewport();
		}
		return nullptr;
	}

	void FAgentEditorHost::NotifyMapChanged(UWorld* InWorld, EMapChangeType MapChangeType)
	{
		if (TSharedPtr<FAgentEditorViewportClient> Client = GetViewportClient())
		{
			Client->HandleMapChanged(InWorld, MapChangeType);
			if (MapChangeType == EMapChangeType::LoadMap || MapChangeType == EMapChangeType::NewMap)
			{
				Client->RequestSettleFrames(FMath::Max(3, Private::CVarAgentEditorSettleFrames.GetValueOnGameThread()));
			}
		}
	}

	void FAgentEditorHost::RequestRedraw(bool bInvalidateHitProxies, int32 NumSettleFrames)
	{
		if (TSharedPtr<FAgentEditorViewportClient> Client = GetViewportClient())
		{
			if (bInvalidateHitProxies && Client->Viewport)
			{
				Client->Viewport->InvalidateHitProxy();
			}
			Client->RequestSettleFrames(NumSettleFrames);
		}
	}

	void FAgentEditorHost::TakeHighResScreenShot()
	{
		if (FViewport* ActiveVp = GetActiveViewport())
		{
			ActiveVp->TakeHighResScreenShot();
		}
	}

	void FAgentEditorHost::SetRealtime(bool bEnabled)
	{
		if (TSharedPtr<SAgentEditorViewport> Viewport = ViewportWidget.Pin())
		{
			Viewport->SetRealtimeEnabled(bEnabled);
		}
	}

	bool FAgentEditorHost::IsRealtime() const
	{
		if (TSharedPtr<SAgentEditorViewport> Viewport = ViewportWidget.Pin())
		{
			return Viewport->IsRealtimeEnabled();
		}
		return false;
	}

	bool FAgentEditorHost::IsInPIE() const
	{
		return GEditor != nullptr && GEditor->PlayWorld != nullptr;
	}

	bool FAgentEditorHost::IsInSIE() const
	{
		return GEditor != nullptr && GEditor->bIsSimulatingInEditor;
	}

	float FAgentEditorHost::GetDesiredMaxTickRate() const
	{
		if (!bInitialized || IsInPIE() || IsInSIE() || IsRealtime())
		{
			return 0.0f;
		}
		if (CliBridge && CliBridge->HasPendingWork())
		{
			return 0.0f;
		}
		if (TSharedPtr<FAgentEditorViewportClient> Client = GetViewportClient())
		{
			if (Client->GetPendingSettleFrames() > 0)
			{
				return 0.0f;
			}
			const double LastInput = Client->GetLastInputTimeSeconds();
			if (LastInput > 0.0 && (FPlatformTime::Seconds() - LastInput) < 1.0)
			{
				return 0.0f;
			}
		}
		const float IdleHz = Private::CVarAgentEditorIdleTickRate.GetValueOnGameThread();
		return IdleHz > 0.0f ? FMath::Clamp(IdleHz, 1.0f, 120.0f) : 0.0f;
	}

	bool FAgentEditorHost::TickHost(float DeltaTime)
	{
		if (TSharedPtr<SAgentEditorViewport> Viewport = ViewportWidget.Pin())
		{
			// Keep CVar-driven realtime & grid changes synchronized cleanly.
			const bool bWantGrid = (Private::CVarAgentEditorGrid.GetValueOnGameThread() != 0);
			if (TSharedPtr<FAgentEditorViewportClient> Client = Viewport->GetAgentViewportClient())
			{
				if (Client->IsGridEnabled() != bWantGrid)
				{
					Client->SetGridEnabled(bWantGrid);
				}

				if (!Viewport->IsPlayInEditorViewportActive())
				{
					const bool bWantRealtime = (Private::CVarAgentEditorRealtime.GetValueOnGameThread() != 0);
					if (Client->IsRealtime() != bWantRealtime && !Client->IsRealtimeOverrideSet())
					{
						Viewport->SetRealtimeEnabled(bWantRealtime);
					}
				}
			}
		}

		if (CliBridge)
		{
			CliBridge->Tick(DeltaTime);
		}

		return true;
	}
}
