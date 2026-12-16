// Copyright Epic Games, Inc. All Rights Reserved.
// Use of this file is governed by the Unreal Engine End User License Agreement in LICENSE.txt (https://www.unrealengine.com/eula), unless a custom license from Epic governs your use.

#include "AgentEditor/AgentEditorCli.h"
#include "AgentEditor/AgentEditorHost.h"

#include "Camera/CameraActor.h"
#include "Components/ActorComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Editor.h"
#include "Editor/EditorEngine.h"
#include "Editor/UnrealEdEngine.h"
#include "Engine/DirectionalLight.h"
#include "Engine/PointLight.h"
#include "Engine/StaticMesh.h"
#include "Engine/StaticMeshActor.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "FileHelpers.h"
#include "Framework/Application/SlateApplication.h"
#include "GameFramework/Actor.h"
#include "Interfaces/IPluginManager.h"
#include "LevelEditor.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformMemory.h"
#include "HAL/PlatformProcess.h"
#include "HAL/PlatformTime.h"
#include "HAL/RunnableThread.h"
#include "Misc/AgentMode.h"
#include "Misc/App.h"
#include "Misc/CommandLine.h"
#include "Misc/ConfigCacheIni.h"
#include "Misc/FileHelper.h"
#include "Misc/OutputDevice.h"
#include "Misc/PackageName.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"
#include "Modules/ModuleManager.h"
#include "Policies/CondensedJsonPrintPolicy.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "UnrealEdGlobals.h"
#include "UObject/UnrealType.h"

#include <cstdio>
#include <string>

#if PLATFORM_MAC || PLATFORM_UNIX
#include <errno.h>
#include <poll.h>
#include <unistd.h>
#elif PLATFORM_WINDOWS
#include "Windows/AllowWindowsPlatformTypes.h"
#include <io.h>
#include "Windows/HideWindowsPlatformTypes.h"
#endif

DEFINE_LOG_CATEGORY_STATIC(LogAgentEditorCli, Log, All);

namespace UE::AgentEditor
{
	namespace CliHelpers
	{
		static TArray<TSharedPtr<FJsonValue>> MakeVectorArray(const FVector& V)
		{
			TArray<TSharedPtr<FJsonValue>> Arr;
			Arr.Reserve(3);
			Arr.Add(MakeShared<FJsonValueNumber>(V.X));
			Arr.Add(MakeShared<FJsonValueNumber>(V.Y));
			Arr.Add(MakeShared<FJsonValueNumber>(V.Z));
			return Arr;
		}

		static TArray<TSharedPtr<FJsonValue>> MakeRotatorArray(const FRotator& R)
		{
			TArray<TSharedPtr<FJsonValue>> Arr;
			Arr.Reserve(3);
			Arr.Add(MakeShared<FJsonValueNumber>(R.Pitch));
			Arr.Add(MakeShared<FJsonValueNumber>(R.Yaw));
			Arr.Add(MakeShared<FJsonValueNumber>(R.Roll));
			return Arr;
		}

		static bool TryParseVector(const TSharedPtr<FJsonObject>& Obj, const TCHAR* Field, FVector& OutVec)
		{
			if (!Obj.IsValid())
			{
				return false;
			}
			const TArray<TSharedPtr<FJsonValue>>* Arr = nullptr;
			if (Obj->TryGetArrayField(Field, Arr) && Arr && Arr->Num() == 3)
			{
				OutVec.X = (*Arr)[0]->AsNumber();
				OutVec.Y = (*Arr)[1]->AsNumber();
				OutVec.Z = (*Arr)[2]->AsNumber();
				return true;
			}
			const TSharedPtr<FJsonObject>* VecObj = nullptr;
			if (Obj->TryGetObjectField(Field, VecObj) && VecObj && VecObj->IsValid())
			{
				OutVec.X = (*VecObj)->GetNumberField(TEXT("x"));
				OutVec.Y = (*VecObj)->GetNumberField(TEXT("y"));
				OutVec.Z = (*VecObj)->GetNumberField(TEXT("z"));
				return true;
			}
			return false;
		}

		static bool TryParseRotator(const TSharedPtr<FJsonObject>& Obj, const TCHAR* Field, FRotator& OutRot)
		{
			if (!Obj.IsValid())
			{
				return false;
			}
			const TArray<TSharedPtr<FJsonValue>>* Arr = nullptr;
			if (Obj->TryGetArrayField(Field, Arr) && Arr && Arr->Num() == 3)
			{
				OutRot.Pitch = (*Arr)[0]->AsNumber();
				OutRot.Yaw = (*Arr)[1]->AsNumber();
				OutRot.Roll = (*Arr)[2]->AsNumber();
				return true;
			}
			const TSharedPtr<FJsonObject>* RotObj = nullptr;
			if (Obj->TryGetObjectField(Field, RotObj) && RotObj && RotObj->IsValid())
			{
				OutRot.Pitch = (*RotObj)->GetNumberField(TEXT("pitch"));
				OutRot.Yaw = (*RotObj)->GetNumberField(TEXT("yaw"));
				OutRot.Roll = (*RotObj)->GetNumberField(TEXT("roll"));
				return true;
			}
			return false;
		}

		static AActor* FindActorByNameOrLabel(UWorld* World, const FString& TargetName)
		{
			if (!World || TargetName.IsEmpty())
			{
				return nullptr;
			}
			AActor* LabelMatch = nullptr;
			for (TActorIterator<AActor> It(World); It; ++It)
			{
				AActor* Actor = *It;
				if (!IsValid(Actor))
				{
					continue;
				}
				if (Actor->GetName().Equals(TargetName, ESearchCase::IgnoreCase))
				{
					return Actor;
				}
#if WITH_EDITOR
				if (!LabelMatch && Actor->GetActorLabel().Equals(TargetName, ESearchCase::IgnoreCase))
				{
					LabelMatch = Actor;
				}
#endif
			}
			return LabelMatch;
		}

		static UClass* ResolveActorClass(const FString& ClassName)
		{
			if (ClassName.IsEmpty() || ClassName.Equals(TEXT("StaticMeshActor"), ESearchCase::IgnoreCase))
			{
				return AStaticMeshActor::StaticClass();
			}
			if (ClassName.Equals(TEXT("PointLight"), ESearchCase::IgnoreCase))
			{
				return APointLight::StaticClass();
			}
			if (ClassName.Equals(TEXT("DirectionalLight"), ESearchCase::IgnoreCase))
			{
				return ADirectionalLight::StaticClass();
			}
			if (ClassName.Equals(TEXT("CameraActor"), ESearchCase::IgnoreCase))
			{
				return ACameraActor::StaticClass();
			}
			if (ClassName.Equals(TEXT("Actor"), ESearchCase::IgnoreCase))
			{
				return AActor::StaticClass();
			}
			if (UClass* Loaded = LoadClass<AActor>(nullptr, *ClassName))
			{
				return Loaded;
			}
			if (!ClassName.StartsWith(TEXT("/")))
			{
				const FString EnginePath = FString::Printf(TEXT("/Script/Engine.%s"), *ClassName);
				if (UClass* Loaded = LoadClass<AActor>(nullptr, *EnginePath))
				{
					return Loaded;
				}
			}
			return nullptr;
		}

		static bool TryParseViewMode(const FString& ModeStr, EViewModeIndex& OutMode)
		{
			const FString Lower = ModeStr.ToLower();
			if (Lower == TEXT("lit")) { OutMode = VMI_Lit; return true; }
			if (Lower == TEXT("unlit")) { OutMode = VMI_Unlit; return true; }
			if (Lower == TEXT("wireframe")) { OutMode = VMI_Wireframe; return true; }
			if (Lower == TEXT("brush_wireframe")) { OutMode = VMI_BrushWireframe; return true; }
			if (Lower == TEXT("detail_lighting")) { OutMode = VMI_Lit_DetailLighting; return true; }
			if (Lower == TEXT("lighting_only")) { OutMode = VMI_LightingOnly; return true; }
			if (Lower == TEXT("shader_complexity")) { OutMode = VMI_ShaderComplexity; return true; }
			if (Lower == TEXT("collision")) { OutMode = VMI_CollisionPawn; return true; }
			if (Lower == TEXT("light_complexity")) { OutMode = VMI_LightComplexity; return true; }
			if (Lower == TEXT("visualize_buffer") || Lower == TEXT("buffer")) { OutMode = VMI_VisualizeBuffer; return true; }
			return false;
		}

		static UObject* ResolveActorOrComponent(AActor* Actor, const FString& ComponentName)
		{
			if (!Actor)
			{
				return nullptr;
			}
			if (ComponentName.IsEmpty())
			{
				return Actor;
			}
			TArray<UActorComponent*> Components;
			Actor->GetComponents(Components);
			for (UActorComponent* Comp : Components)
			{
				if (Comp && Comp->GetName().Equals(ComponentName, ESearchCase::IgnoreCase))
				{
					return Comp;
				}
			}
			for (UActorComponent* Comp : Components)
			{
				if (Comp && Comp->GetClass()->GetName().Equals(ComponentName, ESearchCase::IgnoreCase))
				{
					return Comp;
				}
			}
			return nullptr;
		}

		class FCaptureOutputDevice : public FOutputDevice
		{
		public:
			FString Captured;

			virtual void Serialize(const TCHAR* V, ELogVerbosity::Type Verbosity, const FName& Category) override
			{
				if (!Captured.IsEmpty())
				{
					Captured.AppendChar(TEXT('\n'));
				}
				Captured.Append(V);
			}
		};
	}

	// =========================================================================
	// FStdinReaderRunnable
	// =========================================================================

	FAgentEditorCli::FStdinReaderRunnable::FStdinReaderRunnable(FAgentEditorCli& InOwner)
		: Owner(InOwner)
	{
	}

	void FAgentEditorCli::FStdinReaderRunnable::Stop()
	{
		bStopRequested.store(true);
	}

	uint32 FAgentEditorCli::FStdinReaderRunnable::Run()
	{
		std::string Buffer;
		char Chunk[4096];

		while (!bStopRequested.load() && !IsEngineExitRequested())
		{
#if PLATFORM_MAC || PLATFORM_UNIX
			struct pollfd Pfd;
			Pfd.fd = STDIN_FILENO;
			Pfd.events = POLLIN | POLLHUP | POLLERR;
			Pfd.revents = 0;

			const int PollRes = ::poll(&Pfd, 1, 50);
			if (PollRes < 0)
			{
				if (errno == EINTR)
				{
					continue;
				}
				break;
			}
			if (PollRes == 0)
			{
				continue;
			}

			if (Pfd.revents & (POLLIN | POLLHUP))
			{
				const ssize_t BytesRead = ::read(STDIN_FILENO, Chunk, sizeof(Chunk));
				if (BytesRead <= 0)
				{
					break;
				}
				Buffer.append(Chunk, static_cast<size_t>(BytesRead));
				size_t NewlinePos = std::string::npos;
				while ((NewlinePos = Buffer.find('\n')) != std::string::npos)
				{
					std::string Line = Buffer.substr(0, NewlinePos);
					if (!Line.empty() && Line.back() == '\r')
					{
						Line.pop_back();
					}
					Buffer.erase(0, NewlinePos + 1);
					if (!Line.empty())
					{
						Owner.EnqueueLine(FString(UTF8_TO_TCHAR(Line.c_str())));
					}
				}
			}
			else if (Pfd.revents & (POLLERR | POLLNVAL))
			{
				break;
			}
#else
			if (std::fgets(Chunk, sizeof(Chunk), stdin) == nullptr)
			{
				break;
			}
			Buffer.append(Chunk);
			if (!Buffer.empty() && Buffer.back() == '\n')
			{
				Buffer.pop_back();
				if (!Buffer.empty() && Buffer.back() == '\r')
				{
					Buffer.pop_back();
				}
				if (!Buffer.empty())
				{
					Owner.EnqueueLine(FString(UTF8_TO_TCHAR(Buffer.c_str())));
				}
				Buffer.clear();
			}
#endif
		}

		// Flush any final line without trailing newline.
		if (!Buffer.empty())
		{
			if (Buffer.back() == '\r')
			{
				Buffer.pop_back();
			}
			if (!Buffer.empty())
			{
				Owner.EnqueueLine(FString(UTF8_TO_TCHAR(Buffer.c_str())));
			}
		}

		Owner.OnStdinEof();
		return 0;
	}

	// =========================================================================
	// FAgentEditorCli
	// =========================================================================

	FAgentEditorCli::FAgentEditorCli(FAgentEditorHost& InHost)
		: Host(InHost)
	{
	}

	FAgentEditorCli::~FAgentEditorCli()
	{
		Stop();
	}

	void FAgentEditorCli::Start(const FString& InScriptPath)
	{
		if (bStarted)
		{
			return;
		}

		FParse::Value(FCommandLine::Get(), TEXT("AgentEditorOut="), OutputFilePath);
		FParse::Value(FCommandLine::Get(), TEXT("AgentEditorResponsePrefix="), ResponsePrefix);
		bQuitOnEof = FParse::Param(FCommandLine::Get(), TEXT("AgentEditorQuitOnEof"));

		if (!OutputFilePath.IsEmpty())
		{
			OutputFilePath = FPaths::ConvertRelativePathToFull(OutputFilePath);
			IFileManager::Get().MakeDirectory(*FPaths::GetPath(OutputFilePath), true);
			FFileHelper::SaveStringToFile(TEXT(""), *OutputFilePath, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM);
		}

		bStarted = true;
		EmitReadyNotification();

		if (!InScriptPath.IsEmpty())
		{
			bScriptMode = true;
			TArray<FString> ScriptLines;
			const FString ResolvedScript = FPaths::ConvertRelativePathToFull(InScriptPath);
			if (FFileHelper::LoadFileToStringArray(ScriptLines, *ResolvedScript))
			{
				for (FString& Line : ScriptLines)
				{
					Line.TrimStartAndEndInline();
					if (!Line.IsEmpty() && !Line.StartsWith(TEXT("#")) && !Line.StartsWith(TEXT("//")))
					{
						PendingLines.Enqueue(MoveTemp(Line));
					}
				}
			}
			else
			{
				UE_LOG(LogAgentEditorCli, Error, TEXT("Failed to read -AgentEditorScript file: %s"), *ResolvedScript);
			}
			bInputEof.store(true);
		}
		else
		{
			ReaderRunnable = MakeUnique<FStdinReaderRunnable>(*this);
			ReaderThread = FRunnableThread::Create(ReaderRunnable.Get(), TEXT("AgentEditorCliStdin"), 0, TPri_Normal);
		}
	}

	void FAgentEditorCli::Stop()
	{
		if (!bStarted)
		{
			return;
		}
		bStarted = false;

		if (ReaderRunnable)
		{
			ReaderRunnable->Stop();
		}
		if (ReaderThread)
		{
			ReaderThread->WaitForCompletion();
			delete ReaderThread;
			ReaderThread = nullptr;
		}
		ReaderRunnable.Reset();
		ActivePendingCommand.Reset();
	}

	void FAgentEditorCli::EnqueueLine(FString&& Line)
	{
		PendingLines.Enqueue(MoveTemp(Line));
	}

	void FAgentEditorCli::OnStdinEof()
	{
		bInputEof.store(true);
	}

	void FAgentEditorCli::Tick(float DeltaTime)
	{
		if (!bStarted)
		{
			return;
		}

		if (ActivePendingCommand.IsSet())
		{
			TickPendingCommand();
			return;
		}

		FString NextLine;
		while (!ActivePendingCommand.IsSet() && PendingLines.Dequeue(NextLine))
		{
			ProcessLine(NextLine);
		}

		if (!ActivePendingCommand.IsSet() && bInputEof.load() && PendingLines.IsEmpty() && (bQuitOnEof || bScriptMode))
		{
			if (!IsEngineExitRequested())
			{
				RequestEngineExit(TEXT("AgentEditor CLI input EOF"));
			}
		}
	}

	void FAgentEditorCli::ProcessLine(const FString& Line)
	{
		TSharedPtr<FJsonObject> RequestObj;
		const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(Line);
		if (!FJsonSerializer::Deserialize(Reader, RequestObj) || !RequestObj.IsValid())
		{
			SendError(nullptr, -32700, FString::Printf(TEXT("Invalid JSON: %s"), *Line.Left(120)));
			return;
		}

		TSharedPtr<FJsonValue> Id = RequestObj->TryGetField(TEXT("id"));
		FString Method;
		if (!RequestObj->TryGetStringField(TEXT("method"), Method) || Method.IsEmpty())
		{
			SendError(Id, -32600, TEXT("Missing required string field 'method'"));
			return;
		}

		TSharedPtr<FJsonObject> Params;
		const TSharedPtr<FJsonObject>* ParamsPtr = nullptr;
		if (RequestObj->TryGetObjectField(TEXT("params"), ParamsPtr) && ParamsPtr && ParamsPtr->IsValid())
		{
			Params = *ParamsPtr;
		}
		else
		{
			Params = MakeShared<FJsonObject>();
		}

		DispatchCommand(Id, Method, Params);
	}

	UWorld* FAgentEditorCli::GetActiveWorld() const
	{
		if (!GEditor)
		{
			return nullptr;
		}
		if (GEditor->PlayWorld)
		{
			return GEditor->PlayWorld;
		}
		return GEditor->GetEditorWorldContext().World();
	}

	TSharedRef<FJsonObject> FAgentEditorCli::BuildStatusObject() const
	{
		TSharedRef<FJsonObject> Status = MakeShared<FJsonObject>();
		Status->SetStringField(TEXT("project"), FApp::HasProjectName() ? FApp::GetProjectName() : TEXT(""));

		UWorld* ActiveWorld = GetActiveWorld();
		Status->SetStringField(TEXT("map"), ActiveWorld ? ActiveWorld->GetOutermost()->GetName() : TEXT(""));
		Status->SetStringField(TEXT("world"), ActiveWorld ? ActiveWorld->GetName() : TEXT(""));

		const TCHAR* ModeStr = TEXT("edit");
		if (Host.IsInSIE())
		{
			ModeStr = TEXT("sie");
		}
		else if (Host.IsInPIE())
		{
			ModeStr = TEXT("pie");
		}
		Status->SetStringField(TEXT("mode"), ModeStr);
		Status->SetBoolField(TEXT("realtime"), Host.IsRealtime());

		FIntPoint VpSize = Host.GetDesiredResolution();
		if (FViewport* ActiveVp = Host.GetActiveViewport())
		{
			const FIntPoint LiveSize = ActiveVp->GetSizeXY();
			if (LiveSize.X > 0 && LiveSize.Y > 0)
			{
				VpSize = LiveSize;
			}
		}
		TArray<TSharedPtr<FJsonValue>> SizeArr;
		SizeArr.Add(MakeShared<FJsonValueNumber>(VpSize.X));
		SizeArr.Add(MakeShared<FJsonValueNumber>(VpSize.Y));
		Status->SetArrayField(TEXT("viewport_size"), SizeArr);

		FLevelEditorModule* LevelEditorModule = FModuleManager::Get().GetModulePtr<FLevelEditorModule>(TEXT("LevelEditor"));
		const bool bLevelEditorUiActive = LevelEditorModule && LevelEditorModule->GetLevelEditorInstance().IsValid();
		const int32 TopLevelWindows = FSlateApplication::IsInitialized() ? FSlateApplication::Get().GetTopLevelWindows().Num() : 0;

		Status->SetBoolField(TEXT("level_editor_ui_active"), bLevelEditorUiActive);
		Status->SetNumberField(TEXT("top_level_windows"), TopLevelWindows);
		Status->SetNumberField(TEXT("enabled_plugins"), IPluginManager::Get().GetEnabledPlugins().Num());
		Status->SetNumberField(TEXT("desired_max_tick_rate"), Host.GetDesiredMaxTickRate());
		Status->SetBoolField(TEXT("level_editor_module_loaded"), LevelEditorModule != nullptr);
		Status->SetBoolField(TEXT("property_editor_module_loaded"), FModuleManager::Get().IsModuleLoaded(TEXT("PropertyEditor")));
		Status->SetBoolField(TEXT("status_bar_module_loaded"), FModuleManager::Get().IsModuleLoaded(TEXT("StatusBar")));
		Status->SetBoolField(TEXT("content_browser_module_loaded"), FModuleManager::Get().IsModuleLoaded(TEXT("ContentBrowser")));
		Status->SetBoolField(TEXT("render_offscreen"), FSlateApplication::IsInitialized() && FSlateApplication::Get().IsRenderingOffScreen());

		const bool bMcpLoaded = FModuleManager::Get().IsModuleLoaded(TEXT("ModelContextProtocol"));
		uint32 McpPort = 0;
		FParse::Value(FCommandLine::Get(), TEXT("ModelContextProtocolPort="), McpPort);
		Status->SetBoolField(TEXT("mcp_module_loaded"), bMcpLoaded);
		Status->SetNumberField(TEXT("mcp_port"), static_cast<double>(McpPort));
		Status->SetBoolField(TEXT("streaming_active"), UE::AgentMode::IsStreamingActive());
		Status->SetNumberField(TEXT("streaming_peers"), UE::AgentMode::GetStreamingPeerCount());
		Status->SetBoolField(TEXT("low_mem"), Host.IsLowMemEnabled());

		Status->SetNumberField(TEXT("pid"), static_cast<double>(FPlatformProcess::GetCurrentProcessId()));
		Status->SetNumberField(TEXT("uptime_sec"), FPlatformTime::Seconds() - GStartTime);

		const FPlatformMemoryStats MemStats = FPlatformMemory::GetStats();
		Status->SetNumberField(TEXT("memory_mb"), static_cast<double>(MemStats.UsedPhysical) / (1024.0 * 1024.0));
		Status->SetNumberField(TEXT("peak_memory_mb"), static_cast<double>(MemStats.PeakUsedPhysical) / (1024.0 * 1024.0));
		return Status;
	}

	void FAgentEditorCli::DispatchCommand(const TSharedPtr<FJsonValue>& Id, const FString& Method, const TSharedPtr<FJsonObject>& Params)
	{
		if (Method == TEXT("ping"))
		{
			TSharedRef<FJsonObject> Res = MakeShared<FJsonObject>();
			Res->SetBoolField(TEXT("pong"), true);
			Res->SetNumberField(TEXT("uptime_sec"), FPlatformTime::Seconds() - GStartTime);
			SendResult(Id, Res);
			return;
		}

		if (Method == TEXT("status"))
		{
			SendResult(Id, BuildStatusObject());
			return;
		}

		if (Method == TEXT("list_plugins"))
		{
			TArray<FString> EnabledNames;
			for (const TSharedRef<IPlugin>& Plugin : IPluginManager::Get().GetEnabledPlugins())
			{
				EnabledNames.Add(Plugin->GetName());
			}
			EnabledNames.Sort();

			TArray<TSharedPtr<FJsonValue>> PluginValues;
			PluginValues.Reserve(EnabledNames.Num());
			for (const FString& Name : EnabledNames)
			{
				PluginValues.Add(MakeShared<FJsonValueString>(Name));
			}

			static const TCHAR* PresetNames[] = {
				TEXT("minimal"), TEXT("static"), TEXT("mcp"), TEXT("full-mcp"),
				TEXT("vfx"), TEXT("audio"), TEXT("python"), TEXT("import"),
				TEXT("sequencer"), TEXT("pcg"), TEXT("streaming"), TEXT("modeling"),
				TEXT("cloth"), TEXT("gameplay-abilities"), TEXT("water")
			};
			TArray<TSharedPtr<FJsonValue>> PresetValues;
			for (const TCHAR* Preset : PresetNames)
			{
				PresetValues.Add(MakeShared<FJsonValueString>(Preset));
			}

			TSharedRef<FJsonObject> Res = MakeShared<FJsonObject>();
			Res->SetNumberField(TEXT("count"), EnabledNames.Num());
			Res->SetArrayField(TEXT("plugins"), PluginValues);
			Res->SetArrayField(TEXT("available_presets"), PresetValues);
			SendResult(Id, Res);
			return;
		}

		if (Method == TEXT("get_camera"))
		{
			TSharedPtr<FAgentEditorViewportClient> Client = Host.GetViewportClient();
			if (!Client.IsValid())
			{
				SendError(Id, -32001, TEXT("Viewport client not available"));
				return;
			}
			TSharedRef<FJsonObject> Res = MakeShared<FJsonObject>();
			Res->SetArrayField(TEXT("location"), CliHelpers::MakeVectorArray(Client->GetViewLocation()));
			Res->SetArrayField(TEXT("rotation"), CliHelpers::MakeRotatorArray(Client->GetViewRotation()));
			Res->SetNumberField(TEXT("fov"), Client->ViewFOV);
			SendResult(Id, Res);
			return;
		}

		if (Method == TEXT("set_camera"))
		{
			TSharedPtr<FAgentEditorViewportClient> Client = Host.GetViewportClient();
			if (!Client.IsValid())
			{
				SendError(Id, -32001, TEXT("Viewport client not available"));
				return;
			}
			FVector Location = Client->GetViewLocation();
			FRotator Rotation = Client->GetViewRotation();
			if (CliHelpers::TryParseVector(Params, TEXT("location"), Location))
			{
				Client->SetViewLocation(Location);
			}
			if (CliHelpers::TryParseRotator(Params, TEXT("rotation"), Rotation))
			{
				Client->SetViewRotation(Rotation);
			}
			double Fov = 0.0;
			if (Params->TryGetNumberField(TEXT("fov"), Fov) && Fov > 5.0 && Fov < 175.0)
			{
				Client->ViewFOV = static_cast<float>(Fov);
			}
			Client->RequestSettleFrames(2);

			TSharedRef<FJsonObject> Res = MakeShared<FJsonObject>();
			Res->SetArrayField(TEXT("location"), CliHelpers::MakeVectorArray(Client->GetViewLocation()));
			Res->SetArrayField(TEXT("rotation"), CliHelpers::MakeRotatorArray(Client->GetViewRotation()));
			Res->SetNumberField(TEXT("fov"), Client->ViewFOV);
			SendResult(Id, Res);
			return;
		}

		if (Method == TEXT("set_view_mode"))
		{
			TSharedPtr<FAgentEditorViewportClient> Client = Host.GetViewportClient();
			if (!Client.IsValid())
			{
				SendError(Id, -32001, TEXT("Viewport client not available"));
				return;
			}
			FString ModeStr;
			if (Params->TryGetStringField(TEXT("mode"), ModeStr) && !ModeStr.IsEmpty())
			{
				EViewModeIndex ModeIndex = VMI_Lit;
				if (!CliHelpers::TryParseViewMode(ModeStr, ModeIndex))
				{
					SendError(Id, -32602, FString::Printf(TEXT("Unknown view mode: %s"), *ModeStr));
					return;
				}
				Client->SetViewMode(ModeIndex);
			}
			FString BufferStr;
			if (Params->TryGetStringField(TEXT("buffer"), BufferStr) && !BufferStr.IsEmpty())
			{
				Client->ChangeBufferVisualizationMode(FName(*BufferStr));
				Client->SetViewMode(VMI_VisualizeBuffer);
			}
			bool bGameView = false;
			if (Params->TryGetBoolField(TEXT("game_view"), bGameView))
			{
				Client->SetGameView(bGameView);
			}
			bool bGrid = false;
			if (Params->TryGetBoolField(TEXT("grid"), bGrid))
			{
				Client->SetGridEnabled(bGrid);
			}
			Client->RequestSettleFrames(2);

			TSharedRef<FJsonObject> Res = MakeShared<FJsonObject>();
			Res->SetBoolField(TEXT("ok"), true);
			Res->SetBoolField(TEXT("game_view"), Client->IsInGameView());
			Res->SetBoolField(TEXT("grid"), Client->IsGridEnabled());
			Res->SetStringField(TEXT("buffer"), Client->CurrentBufferVisualizationMode.ToString());
			SendResult(Id, Res);
			return;
		}

		if (Method == TEXT("set_realtime"))
		{
			bool bEnabled = false;
			if (!Params->TryGetBoolField(TEXT("enabled"), bEnabled))
			{
				SendError(Id, -32602, TEXT("Missing boolean field 'enabled'"));
				return;
			}
			Host.SetRealtime(bEnabled);
			TSharedRef<FJsonObject> Res = MakeShared<FJsonObject>();
			Res->SetBoolField(TEXT("realtime"), Host.IsRealtime());
			SendResult(Id, Res);
			return;
		}

		if (Method == TEXT("load_map"))
		{
			FString MapPath;
			if (!Params->TryGetStringField(TEXT("path"), MapPath) || MapPath.IsEmpty())
			{
				SendError(Id, -32602, TEXT("Missing string field 'path'"));
				return;
			}
			if (Host.IsInPIE())
			{
				SendError(Id, -32002, TEXT("Cannot load_map while PIE is active; call stop_pie first"));
				return;
			}

			FString FileToLoad = MapPath;
			if (FPackageName::IsValidLongPackageName(MapPath))
			{
				FString ResolvedFilename;
				if (FPackageName::TryConvertLongPackageNameToFilename(MapPath, ResolvedFilename, FPackageName::GetMapPackageExtension()))
				{
					FileToLoad = ResolvedFilename;
				}
			}

			const bool bLoaded = FEditorFileUtils::LoadMap(FileToLoad, /*LoadAsTemplate=*/false, /*bShowProgress=*/false);
			if (!bLoaded)
			{
				SendError(Id, -32003, FString::Printf(TEXT("Failed to load map: %s"), *MapPath));
				return;
			}

			double BeforeMB = 0.0;
			double AfterMB = 0.0;
			Host.TrimMemory(/*bFlushRendering=*/false, BeforeMB, AfterMB);
			Host.RequestRedraw(true, 3);
			UWorld* LoadedWorld = GetActiveWorld();
			TSharedRef<FJsonObject> Res = MakeShared<FJsonObject>();
			Res->SetBoolField(TEXT("loaded"), true);
			Res->SetStringField(TEXT("map"), LoadedWorld ? LoadedWorld->GetOutermost()->GetName() : MapPath);
			SendResult(Id, Res);
			return;
		}

		if (Method == TEXT("save_map"))
		{
			if (Host.IsInPIE())
			{
				SendError(Id, -32002, TEXT("Cannot save_map while PIE is active"));
				return;
			}
			const bool bSaved = FEditorFileUtils::SaveCurrentLevel();
			TSharedRef<FJsonObject> Res = MakeShared<FJsonObject>();
			Res->SetBoolField(TEXT("saved"), bSaved);
			SendResult(Id, Res);
			return;
		}

		if (Method == TEXT("list_actors"))
		{
			UWorld* World = GetActiveWorld();
			if (!World)
			{
				SendError(Id, -32001, TEXT("No active world"));
				return;
			}

			FString ClassFilter;
			Params->TryGetStringField(TEXT("class"), ClassFilter);
			FString NameFilter;
			Params->TryGetStringField(TEXT("filter"), NameFilter);
			int32 Limit = 200;
			Params->TryGetNumberField(TEXT("limit"), Limit);
			Limit = FMath::Clamp(Limit, 1, 5000);

			TArray<TSharedPtr<FJsonValue>> ActorsJson;
			int32 TotalMatching = 0;
			for (TActorIterator<AActor> It(World); It; ++It)
			{
				AActor* Actor = *It;
				if (!IsValid(Actor))
				{
					continue;
				}
				const FString ActorClassName = Actor->GetClass()->GetName();
				if (!ClassFilter.IsEmpty() && !ActorClassName.Contains(ClassFilter, ESearchCase::IgnoreCase))
				{
					continue;
				}
				const FString ActorName = Actor->GetName();
#if WITH_EDITOR
				const FString ActorLabel = Actor->GetActorLabel();
#else
				const FString ActorLabel = ActorName;
#endif
				if (!NameFilter.IsEmpty()
					&& !ActorName.Contains(NameFilter, ESearchCase::IgnoreCase)
					&& !ActorLabel.Contains(NameFilter, ESearchCase::IgnoreCase))
				{
					continue;
				}

				++TotalMatching;
				if (ActorsJson.Num() < Limit)
				{
					TSharedRef<FJsonObject> Entry = MakeShared<FJsonObject>();
					Entry->SetStringField(TEXT("name"), ActorName);
					Entry->SetStringField(TEXT("label"), ActorLabel);
					Entry->SetStringField(TEXT("class"), ActorClassName);
					Entry->SetArrayField(TEXT("location"), CliHelpers::MakeVectorArray(Actor->GetActorLocation()));
					Entry->SetArrayField(TEXT("rotation"), CliHelpers::MakeRotatorArray(Actor->GetActorRotation()));
					Entry->SetArrayField(TEXT("scale"), CliHelpers::MakeVectorArray(Actor->GetActorScale3D()));
					ActorsJson.Add(MakeShared<FJsonValueObject>(Entry));
				}
			}

			TSharedRef<FJsonObject> Res = MakeShared<FJsonObject>();
			Res->SetStringField(TEXT("world"), World->GetName());
			Res->SetNumberField(TEXT("total"), TotalMatching);
			Res->SetArrayField(TEXT("actors"), ActorsJson);
			SendResult(Id, Res);
			return;
		}

		if (Method == TEXT("spawn_actor"))
		{
			UWorld* World = GetActiveWorld();
			if (!World)
			{
				SendError(Id, -32001, TEXT("No active world"));
				return;
			}

			FString ClassStr;
			Params->TryGetStringField(TEXT("class"), ClassStr);
			UClass* ActorClass = CliHelpers::ResolveActorClass(ClassStr);
			if (!ActorClass)
			{
				SendError(Id, -32602, FString::Printf(TEXT("Could not resolve actor class: %s"), *ClassStr));
				return;
			}

			FVector Location = FVector::ZeroVector;
			FRotator Rotation = FRotator::ZeroRotator;
			FVector Scale = FVector::OneVector;
			CliHelpers::TryParseVector(Params, TEXT("location"), Location);
			CliHelpers::TryParseRotator(Params, TEXT("rotation"), Rotation);
			CliHelpers::TryParseVector(Params, TEXT("scale"), Scale);

			FActorSpawnParameters SpawnParams;
			SpawnParams.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;

			FTransform SpawnTransform(Rotation, Location, Scale);
			AActor* NewActor = World->SpawnActor<AActor>(ActorClass, SpawnTransform, SpawnParams);
			if (!NewActor)
			{
				SendError(Id, -32004, FString::Printf(TEXT("SpawnActor failed for class %s"), *ActorClass->GetName()));
				return;
			}

			FString MeshPath;
			if (Params->TryGetStringField(TEXT("mesh"), MeshPath) && !MeshPath.IsEmpty())
			{
				if (AStaticMeshActor* StaticMeshActor = Cast<AStaticMeshActor>(NewActor))
				{
					if (UStaticMesh* Mesh = LoadObject<UStaticMesh>(nullptr, *MeshPath))
					{
						if (UStaticMeshComponent* MeshComp = StaticMeshActor->GetStaticMeshComponent())
						{
							MeshComp->SetMobility(EComponentMobility::Movable);
							MeshComp->SetStaticMesh(Mesh);
						}
					}
				}
			}

			FString Label;
			if (Params->TryGetStringField(TEXT("label"), Label) && !Label.IsEmpty())
			{
#if WITH_EDITOR
				if (World->WorldType == EWorldType::Editor)
				{
					NewActor->SetActorLabel(Label);
				}
#endif
			}

			NewActor->SetActorTransform(SpawnTransform);
			Host.RequestRedraw(true, 2);

			TSharedRef<FJsonObject> Res = MakeShared<FJsonObject>();
			Res->SetStringField(TEXT("name"), NewActor->GetName());
#if WITH_EDITOR
			Res->SetStringField(TEXT("label"), NewActor->GetActorLabel());
#else
			Res->SetStringField(TEXT("label"), NewActor->GetName());
#endif
			Res->SetStringField(TEXT("class"), NewActor->GetClass()->GetName());
			Res->SetArrayField(TEXT("location"), CliHelpers::MakeVectorArray(NewActor->GetActorLocation()));
			Res->SetArrayField(TEXT("rotation"), CliHelpers::MakeRotatorArray(NewActor->GetActorRotation()));
			Res->SetArrayField(TEXT("scale"), CliHelpers::MakeVectorArray(NewActor->GetActorScale3D()));
			SendResult(Id, Res);
			return;
		}

		if (Method == TEXT("set_actor_transform"))
		{
			UWorld* World = GetActiveWorld();
			FString TargetName;
			if (!World || !Params->TryGetStringField(TEXT("name"), TargetName) || TargetName.IsEmpty())
			{
				SendError(Id, -32602, TEXT("Missing required field 'name'"));
				return;
			}

			AActor* Actor = CliHelpers::FindActorByNameOrLabel(World, TargetName);
			if (!Actor)
			{
				SendError(Id, -32005, FString::Printf(TEXT("Actor not found: %s"), *TargetName));
				return;
			}

			FVector Location = Actor->GetActorLocation();
			FRotator Rotation = Actor->GetActorRotation();
			FVector Scale = Actor->GetActorScale3D();
			if (CliHelpers::TryParseVector(Params, TEXT("location"), Location))
			{
				Actor->SetActorLocation(Location);
			}
			if (CliHelpers::TryParseRotator(Params, TEXT("rotation"), Rotation))
			{
				Actor->SetActorRotation(Rotation);
			}
			if (CliHelpers::TryParseVector(Params, TEXT("scale"), Scale))
			{
				Actor->SetActorScale3D(Scale);
			}

			Host.RequestRedraw(true, 2);

			TSharedRef<FJsonObject> Res = MakeShared<FJsonObject>();
			Res->SetStringField(TEXT("name"), Actor->GetName());
			Res->SetArrayField(TEXT("location"), CliHelpers::MakeVectorArray(Actor->GetActorLocation()));
			Res->SetArrayField(TEXT("rotation"), CliHelpers::MakeRotatorArray(Actor->GetActorRotation()));
			Res->SetArrayField(TEXT("scale"), CliHelpers::MakeVectorArray(Actor->GetActorScale3D()));
			SendResult(Id, Res);
			return;
		}

		if (Method == TEXT("destroy_actor"))
		{
			UWorld* World = GetActiveWorld();
			FString TargetName;
			if (!World || !Params->TryGetStringField(TEXT("name"), TargetName) || TargetName.IsEmpty())
			{
				SendError(Id, -32602, TEXT("Missing required field 'name'"));
				return;
			}

			AActor* Actor = CliHelpers::FindActorByNameOrLabel(World, TargetName);
			if (!Actor)
			{
				SendError(Id, -32005, FString::Printf(TEXT("Actor not found: %s"), *TargetName));
				return;
			}

			const FString DestroyedName = Actor->GetName();
			const bool bDestroyed = World->DestroyActor(Actor);
			Host.RequestRedraw(true, 2);

			TSharedRef<FJsonObject> Res = MakeShared<FJsonObject>();
			Res->SetBoolField(TEXT("destroyed"), bDestroyed);
			Res->SetStringField(TEXT("name"), DestroyedName);
			SendResult(Id, Res);
			return;
		}

		if (Method == TEXT("get_actor_properties"))
		{
			UWorld* World = GetActiveWorld();
			FString TargetName;
			if (!World || !Params->TryGetStringField(TEXT("name"), TargetName) || TargetName.IsEmpty())
			{
				SendError(Id, -32602, TEXT("Missing required field 'name'"));
				return;
			}
			AActor* Actor = CliHelpers::FindActorByNameOrLabel(World, TargetName);
			if (!Actor)
			{
				SendError(Id, -32005, FString::Printf(TEXT("Actor not found: %s"), *TargetName));
				return;
			}

			FString ComponentName;
			Params->TryGetStringField(TEXT("component"), ComponentName);
			UObject* TargetObj = CliHelpers::ResolveActorOrComponent(Actor, ComponentName);
			if (!TargetObj)
			{
				SendError(Id, -32006, FString::Printf(TEXT("Component not found on %s: %s"), *TargetName, *ComponentName));
				return;
			}

			FString FilterStr;
			Params->TryGetStringField(TEXT("filter"), FilterStr);
			int32 Limit = 100;
			Params->TryGetNumberField(TEXT("limit"), Limit);
			Limit = FMath::Clamp(Limit, 1, 500);

			TSharedRef<FJsonObject> PropsObj = MakeShared<FJsonObject>();
			int32 ReturnedCount = 0;
			for (TFieldIterator<FProperty> PropIt(TargetObj->GetClass()); PropIt && ReturnedCount < Limit; ++PropIt)
			{
				FProperty* Prop = *PropIt;
				if (!Prop || Prop->HasAnyPropertyFlags(CPF_Deprecated | CPF_Transient))
				{
					continue;
				}
				const FString PropName = Prop->GetName();
				if (!FilterStr.IsEmpty() && !PropName.Contains(FilterStr, ESearchCase::IgnoreCase))
				{
					continue;
				}
				FString ValueStr;
				Prop->ExportTextItem_Direct(ValueStr, Prop->ContainerPtrToValuePtr<void>(TargetObj), nullptr, TargetObj, PPF_None);
				if (ValueStr.Len() > 512)
				{
					ValueStr = ValueStr.Left(512) + TEXT("...");
				}
				PropsObj->SetStringField(PropName, ValueStr);
				++ReturnedCount;
			}

			TSharedRef<FJsonObject> Res = MakeShared<FJsonObject>();
			Res->SetStringField(TEXT("object"), TargetObj->GetName());
			Res->SetStringField(TEXT("class"), TargetObj->GetClass()->GetName());
			Res->SetNumberField(TEXT("count"), ReturnedCount);
			Res->SetObjectField(TEXT("properties"), PropsObj);
			SendResult(Id, Res);
			return;
		}

		if (Method == TEXT("set_actor_property"))
		{
			UWorld* World = GetActiveWorld();
			FString TargetName;
			FString PropName;
			FString ValueText;
			if (!World || !Params->TryGetStringField(TEXT("name"), TargetName) || TargetName.IsEmpty())
			{
				SendError(Id, -32602, TEXT("Missing required field 'name'"));
				return;
			}
			if (!Params->TryGetStringField(TEXT("property"), PropName) || PropName.IsEmpty())
			{
				SendError(Id, -32602, TEXT("Missing required field 'property'"));
				return;
			}
			if (!Params->TryGetStringField(TEXT("value"), ValueText))
			{
				// Allow numeric/bool JSON values by converting to text cleanly.
				double NumVal = 0.0;
				bool BoolVal = false;
				if (Params->TryGetBoolField(TEXT("value"), BoolVal))
				{
					ValueText = BoolVal ? TEXT("True") : TEXT("False");
				}
				else if (Params->TryGetNumberField(TEXT("value"), NumVal))
				{
					ValueText = FString::SanitizeFloat(NumVal);
				}
				else
				{
					SendError(Id, -32602, TEXT("Missing required field 'value'"));
					return;
				}
			}

			AActor* Actor = CliHelpers::FindActorByNameOrLabel(World, TargetName);
			if (!Actor)
			{
				SendError(Id, -32005, FString::Printf(TEXT("Actor not found: %s"), *TargetName));
				return;
			}

			FString ComponentName;
			Params->TryGetStringField(TEXT("component"), ComponentName);
			UObject* TargetObj = CliHelpers::ResolveActorOrComponent(Actor, ComponentName);
			if (!TargetObj)
			{
				SendError(Id, -32006, FString::Printf(TEXT("Component not found on %s: %s"), *TargetName, *ComponentName));
				return;
			}

			FProperty* Prop = TargetObj->GetClass()->FindPropertyByName(FName(*PropName));
			if (!Prop)
			{
				SendError(Id, -32007, FString::Printf(TEXT("Property not found on %s (%s): %s"),
					*TargetObj->GetName(), *TargetObj->GetClass()->GetName(), *PropName));
				return;
			}

			TargetObj->Modify();
			TargetObj->PreEditChange(Prop);
			const TCHAR* ImportResult = Prop->ImportText_Direct(*ValueText, Prop->ContainerPtrToValuePtr<void>(TargetObj), TargetObj, PPF_None);
			FPropertyChangedEvent ChangedEvent(Prop, EPropertyChangeType::ValueSet);
			TargetObj->PostEditChangeProperty(ChangedEvent);

			if (ImportResult == nullptr)
			{
				SendError(Id, -32008, FString::Printf(TEXT("Failed to parse value '%s' for property '%s'"), *ValueText, *PropName));
				return;
			}

			FString ExportedAfter;
			Prop->ExportTextItem_Direct(ExportedAfter, Prop->ContainerPtrToValuePtr<void>(TargetObj), nullptr, TargetObj, PPF_None);
			Host.RequestRedraw(true, 2);

			TSharedRef<FJsonObject> Res = MakeShared<FJsonObject>();
			Res->SetBoolField(TEXT("ok"), true);
			Res->SetStringField(TEXT("object"), TargetObj->GetName());
			Res->SetStringField(TEXT("property"), PropName);
			Res->SetStringField(TEXT("value"), ExportedAfter);
			SendResult(Id, Res);
			return;
		}

		if (Method == TEXT("send_key"))
		{
			FString KeyName;
			if (!Params->TryGetStringField(TEXT("key"), KeyName) || KeyName.IsEmpty())
			{
				SendError(Id, -32602, TEXT("Missing required string field 'key'"));
				return;
			}
			const FKey Key(*KeyName);
			if (!Key.IsValid())
			{
				SendError(Id, -32602, FString::Printf(TEXT("Unknown FKey name: %s"), *KeyName));
				return;
			}

			FString Action = TEXT("press");
			Params->TryGetStringField(TEXT("action"), Action);
			Action = Action.ToLower();

			if (Action == TEXT("down"))
			{
				const bool bOk = Host.InjectKeyEvent(Key, IE_Pressed);
				TSharedRef<FJsonObject> Res = MakeShared<FJsonObject>();
				Res->SetBoolField(TEXT("ok"), bOk);
				Res->SetStringField(TEXT("key"), Key.GetFName().ToString());
				Res->SetStringField(TEXT("action"), TEXT("down"));
				SendResult(Id, Res);
				return;
			}
			if (Action == TEXT("up"))
			{
				const bool bOk = Host.InjectKeyEvent(Key, IE_Released);
				TSharedRef<FJsonObject> Res = MakeShared<FJsonObject>();
				Res->SetBoolField(TEXT("ok"), bOk);
				Res->SetStringField(TEXT("key"), Key.GetFName().ToString());
				Res->SetStringField(TEXT("action"), TEXT("up"));
				SendResult(Id, Res);
				return;
			}

			int32 HoldFrames = 4;
			Params->TryGetNumberField(TEXT("hold_frames"), HoldFrames);
			HoldFrames = FMath::Clamp(HoldFrames, 1, 300);

			if (!Host.InjectKeyEvent(Key, IE_Pressed))
			{
				SendError(Id, -32001, TEXT("No active viewport to receive key input"));
				return;
			}

			FPendingCommand Cmd;
			Cmd.Type = EPendingOpType::ReleaseKey;
			Cmd.Id = Id;
			Cmd.InputKey = Key;
			Cmd.RemainingFrames = HoldFrames;
			Cmd.StartTimeSeconds = FPlatformTime::Seconds();
			ActivePendingCommand = MoveTemp(Cmd);
			return;
		}

		if (Method == TEXT("send_mouse"))
		{
			FString Action = TEXT("move");
			Params->TryGetStringField(TEXT("action"), Action);
			Action = Action.ToLower();

			FViewport* ActiveVp = Host.GetActiveViewport();
			if (!ActiveVp)
			{
				SendError(Id, -32001, TEXT("No active viewport to receive mouse input"));
				return;
			}

			double X = -1.0, Y = -1.0;
			if (Params->TryGetNumberField(TEXT("x"), X) && Params->TryGetNumberField(TEXT("y"), Y))
			{
				ActiveVp->SetMouse(static_cast<int32>(X), static_cast<int32>(Y));
			}

			double Dx = 0.0, Dy = 0.0;
			const bool bHasDx = Params->TryGetNumberField(TEXT("dx"), Dx);
			const bool bHasDy = Params->TryGetNumberField(TEXT("dy"), Dy);

			if (Action == TEXT("move"))
			{
				if (bHasDx && !FMath::IsNearlyZero(Dx))
				{
					Host.InjectAxisEvent(EKeys::MouseX, static_cast<float>(Dx), 1.0f / 60.0f);
				}
				if (bHasDy && !FMath::IsNearlyZero(Dy))
				{
					Host.InjectAxisEvent(EKeys::MouseY, static_cast<float>(Dy), 1.0f / 60.0f);
				}
				TSharedRef<FJsonObject> Res = MakeShared<FJsonObject>();
				Res->SetBoolField(TEXT("ok"), true);
				Res->SetStringField(TEXT("action"), TEXT("move"));
				SendResult(Id, Res);
				return;
			}

			if (Action == TEXT("wheel"))
			{
				double WheelDelta = 1.0;
				Params->TryGetNumberField(TEXT("delta"), WheelDelta);
				const FKey WheelKey = WheelDelta >= 0.0 ? EKeys::MouseScrollUp : EKeys::MouseScrollDown;
				Host.InjectKeyEvent(WheelKey, IE_Pressed);
				Host.InjectKeyEvent(WheelKey, IE_Released);
				TSharedRef<FJsonObject> Res = MakeShared<FJsonObject>();
				Res->SetBoolField(TEXT("ok"), true);
				Res->SetStringField(TEXT("action"), TEXT("wheel"));
				SendResult(Id, Res);
				return;
			}

			FString ButtonStr = TEXT("left");
			Params->TryGetStringField(TEXT("button"), ButtonStr);
			ButtonStr = ButtonStr.ToLower();
			FKey ButtonKey = EKeys::LeftMouseButton;
			if (ButtonStr == TEXT("right")) { ButtonKey = EKeys::RightMouseButton; }
			else if (ButtonStr == TEXT("middle")) { ButtonKey = EKeys::MiddleMouseButton; }

			if (Action == TEXT("down"))
			{
				const bool bOk = Host.InjectKeyEvent(ButtonKey, IE_Pressed);
				TSharedRef<FJsonObject> Res = MakeShared<FJsonObject>();
				Res->SetBoolField(TEXT("ok"), bOk);
				Res->SetStringField(TEXT("action"), TEXT("down"));
				SendResult(Id, Res);
				return;
			}
			if (Action == TEXT("up"))
			{
				const bool bOk = Host.InjectKeyEvent(ButtonKey, IE_Released);
				TSharedRef<FJsonObject> Res = MakeShared<FJsonObject>();
				Res->SetBoolField(TEXT("ok"), bOk);
				Res->SetStringField(TEXT("action"), TEXT("up"));
				SendResult(Id, Res);
				return;
			}

			// Default: "click" (press + hold_frames + release)
			int32 HoldFrames = 2;
			Params->TryGetNumberField(TEXT("hold_frames"), HoldFrames);
			HoldFrames = FMath::Clamp(HoldFrames, 1, 120);
			Host.InjectKeyEvent(ButtonKey, IE_Pressed);

			FPendingCommand Cmd;
			Cmd.Type = EPendingOpType::ReleaseKey;
			Cmd.Id = Id;
			Cmd.InputKey = ButtonKey;
			Cmd.RemainingFrames = HoldFrames;
			Cmd.StartTimeSeconds = FPlatformTime::Seconds();
			ActivePendingCommand = MoveTemp(Cmd);
			return;
		}

		if (Method == TEXT("send_axis"))
		{
			FString KeyName;
			if (!Params->TryGetStringField(TEXT("key"), KeyName) || KeyName.IsEmpty())
			{
				SendError(Id, -32602, TEXT("Missing required string field 'key'"));
				return;
			}
			const FKey Key(*KeyName);
			if (!Key.IsValid())
			{
				SendError(Id, -32602, FString::Printf(TEXT("Unknown FKey name: %s"), *KeyName));
				return;
			}
			double Value = 1.0;
			Params->TryGetNumberField(TEXT("value"), Value);
			int32 Frames = 6;
			Params->TryGetNumberField(TEXT("frames"), Frames);
			Frames = FMath::Clamp(Frames, 1, 300);

			if (!Host.InjectAxisEvent(Key, static_cast<float>(Value), 1.0f / 60.0f))
			{
				SendError(Id, -32001, TEXT("No active viewport to receive axis input"));
				return;
			}

			FPendingCommand Cmd;
			Cmd.Type = EPendingOpType::HoldAxis;
			Cmd.Id = Id;
			Cmd.InputKey = Key;
			Cmd.AxisValue = static_cast<float>(Value);
			Cmd.RemainingFrames = Frames - 1;
			Cmd.StartTimeSeconds = FPlatformTime::Seconds();
			ActivePendingCommand = MoveTemp(Cmd);
			return;
		}

		if (Method == TEXT("trim_memory"))
		{
			bool bFlushRendering = true;
			Params->TryGetBoolField(TEXT("flush_rendering"), bFlushRendering);
			double BeforeMB = 0.0;
			double AfterMB = 0.0;
			Host.TrimMemory(bFlushRendering, BeforeMB, AfterMB);

			TSharedRef<FJsonObject> Res = MakeShared<FJsonObject>();
			Res->SetBoolField(TEXT("ok"), true);
			Res->SetNumberField(TEXT("before_mb"), BeforeMB);
			Res->SetNumberField(TEXT("after_mb"), AfterMB);
			Res->SetNumberField(TEXT("freed_mb"), BeforeMB - AfterMB);
			SendResult(Id, Res);
			return;
		}

		if (Method == TEXT("exec"))
		{
			FString Command;
			if (!Params->TryGetStringField(TEXT("command"), Command) || Command.IsEmpty())
			{
				SendError(Id, -32602, TEXT("Missing string field 'command'"));
				return;
			}

			CliHelpers::FCaptureOutputDevice OutputCapture;
			UWorld* World = GetActiveWorld();
			const bool bHandled = GEditor ? GEditor->Exec(World, *Command, OutputCapture) : false;
			Host.RequestRedraw(false, 2);

			TSharedRef<FJsonObject> Res = MakeShared<FJsonObject>();
			Res->SetBoolField(TEXT("handled"), bHandled);
			Res->SetStringField(TEXT("output"), OutputCapture.Captured);
			SendResult(Id, Res);
			return;
		}

		if (Method == TEXT("capture"))
		{
			FString OutputPath;
			if (!Params->TryGetStringField(TEXT("path"), OutputPath) || OutputPath.IsEmpty())
			{
				OutputPath = FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("AgentEditor"), TEXT("capture.png"));
			}
			int32 SettleFrames = Host.IsInPIE() ? 1 : 2;
			Params->TryGetNumberField(TEXT("settle_frames"), SettleFrames);
			SettleFrames = FMath::Clamp(SettleFrames, 0, 120);

			FPendingCommand Cmd;
			Cmd.Type = EPendingOpType::Capture;
			Cmd.Id = Id;
			Cmd.OutputPath = OutputPath;
			Cmd.RemainingFrames = SettleFrames;
			Cmd.StartTimeSeconds = FPlatformTime::Seconds();

			// Optional one-shot buffer visualization override (e.g. BaseColor, Roughness, WorldNormal, SceneDepth).
			FString BufferStr;
			if (!Host.IsInPIE() && Params->TryGetStringField(TEXT("buffer"), BufferStr) && !BufferStr.IsEmpty())
			{
				if (TSharedPtr<FAgentEditorViewportClient> Client = Host.GetViewportClient())
				{
					Cmd.bRestoreViewMode = true;
					Cmd.SavedViewMode = Client->GetViewMode();
					Cmd.SavedBufferVisualizationMode = Client->CurrentBufferVisualizationMode;
					Client->ChangeBufferVisualizationMode(FName(*BufferStr));
					Client->SetViewMode(VMI_VisualizeBuffer);
					Cmd.RemainingFrames = FMath::Max(2, SettleFrames);
				}
			}

			if (!Host.IsInPIE())
			{
				Host.RequestRedraw(false, FMath::Max(1, Cmd.RemainingFrames));
			}

			ActivePendingCommand = MoveTemp(Cmd);
			return;
		}

		if (Method == TEXT("start_pie"))
		{
			if (!GEditor)
			{
				SendError(Id, -32001, TEXT("GEditor not available"));
				return;
			}
			if (Host.IsInPIE())
			{
				TSharedRef<FJsonObject> Res = MakeShared<FJsonObject>();
				Res->SetBoolField(TEXT("playing"), true);
				Res->SetBoolField(TEXT("already_running"), true);
				Res->SetStringField(TEXT("world"), GEditor->PlayWorld ? GEditor->PlayWorld->GetName() : TEXT(""));
				SendResult(Id, Res);
				return;
			}

			bool bSimulate = false;
			Params->TryGetBoolField(TEXT("simulate"), bSimulate);
			int32 SettleFrames = 3;
			Params->TryGetNumberField(TEXT("settle_frames"), SettleFrames);
			SettleFrames = FMath::Clamp(SettleFrames, 1, 120);

			FRequestPlaySessionParams SessionParams;
			SessionParams.WorldType = bSimulate ? EPlaySessionWorldType::SimulateInEditor : EPlaySessionWorldType::PlayInEditor;
			SessionParams.SessionDestination = EPlaySessionDestinationType::InProcess;
			if (TSharedPtr<IAssetViewport> AssetVp = Host.GetAssetViewport())
			{
				SessionParams.DestinationSlateViewport = AssetVp;
			}

			GEditor->RequestPlaySession(SessionParams);

			FPendingCommand Cmd;
			Cmd.Type = EPendingOpType::StartPIE;
			Cmd.Id = Id;
			Cmd.bSimulate = bSimulate;
			Cmd.bWaitForPlayWorld = true;
			Cmd.RemainingFrames = SettleFrames;
			Cmd.StartTimeSeconds = FPlatformTime::Seconds();
			Cmd.TimeoutSeconds = 30.0;
			ActivePendingCommand = MoveTemp(Cmd);
			return;
		}

		if (Method == TEXT("stop_pie"))
		{
			if (!GEditor)
			{
				SendError(Id, -32001, TEXT("GEditor not available"));
				return;
			}
			if (!Host.IsInPIE())
			{
				TSharedRef<FJsonObject> Res = MakeShared<FJsonObject>();
				Res->SetBoolField(TEXT("playing"), false);
				Res->SetStringField(TEXT("mode"), TEXT("edit"));
				SendResult(Id, Res);
				return;
			}

			GEditor->RequestEndPlayMap();

			FPendingCommand Cmd;
			Cmd.Type = EPendingOpType::StopPIE;
			Cmd.Id = Id;
			Cmd.RemainingFrames = 2;
			Cmd.StartTimeSeconds = FPlatformTime::Seconds();
			Cmd.TimeoutSeconds = 30.0;
			ActivePendingCommand = MoveTemp(Cmd);
			return;
		}

		if (Method == TEXT("wait_frames"))
		{
			int32 Frames = 1;
			Params->TryGetNumberField(TEXT("frames"), Frames);
			Frames = FMath::Clamp(Frames, 1, 600);

			if (!Host.IsInPIE())
			{
				Host.RequestRedraw(false, Frames);
			}

			FPendingCommand Cmd;
			Cmd.Type = EPendingOpType::WaitFrames;
			Cmd.Id = Id;
			Cmd.RemainingFrames = Frames;
			Cmd.StartTimeSeconds = FPlatformTime::Seconds();
			ActivePendingCommand = MoveTemp(Cmd);
			return;
		}

		if (Method == TEXT("quit"))
		{
			TSharedRef<FJsonObject> Res = MakeShared<FJsonObject>();
			Res->SetBoolField(TEXT("quitting"), true);
			SendResult(Id, Res);
			if (GEditor && Host.IsInPIE())
			{
				GEditor->RequestEndPlayMap();
			}
			RequestEngineExit(TEXT("AgentEditor CLI quit"));
			return;
		}

		SendError(Id, -32601, FString::Printf(TEXT("Unknown method: %s"), *Method));
	}

	void FAgentEditorCli::TickPendingCommand()
	{
		if (!ActivePendingCommand.IsSet())
		{
			return;
		}

		FPendingCommand& Cmd = ActivePendingCommand.GetValue();

		switch (Cmd.Type)
		{
		case EPendingOpType::Capture:
			if (Cmd.RemainingFrames > 0)
			{
				--Cmd.RemainingFrames;
				if (!Host.IsInPIE())
				{
					Host.RequestRedraw(false, 1);
				}
				return;
			}
			{
				TSharedPtr<FJsonValue> CmdId = Cmd.Id;
				const FString OutputPath = Cmd.OutputPath;
				const bool bRestoreView = Cmd.bRestoreViewMode;
				const EViewModeIndex SavedMode = Cmd.SavedViewMode;
				const FName SavedBuf = Cmd.SavedBufferVisualizationMode;
				ActivePendingCommand.Reset();

				TSharedPtr<SAgentEditorViewport> Viewport = Host.GetAgentViewport();
				if (!Viewport.IsValid())
				{
					SendError(CmdId, -32001, TEXT("AgentEditor viewport widget not available"));
					return;
				}

				const FAgentCaptureResult Capture = Viewport->CaptureFrameToPng(OutputPath);

				if (bRestoreView)
				{
					if (TSharedPtr<FAgentEditorViewportClient> Client = Host.GetViewportClient())
					{
						Client->CurrentBufferVisualizationMode = SavedBuf;
						Client->SetViewMode(SavedMode);
						Client->RequestSettleFrames(1);
					}
				}

				if (!Capture.bSuccess)
				{
					SendError(CmdId, -32010, Capture.ErrorMessage);
					return;
				}

				TSharedRef<FJsonObject> Res = MakeShared<FJsonObject>();
				Res->SetStringField(TEXT("path"), Capture.OutputPath);
				Res->SetNumberField(TEXT("width"), Capture.Width);
				Res->SetNumberField(TEXT("height"), Capture.Height);
				Res->SetNumberField(TEXT("bytes"), static_cast<double>(Capture.FileSizeBytes));
				Res->SetNumberField(TEXT("non_black_ratio"), Capture.NonBlackRatio);
				Res->SetStringField(TEXT("mode"), Host.IsInSIE() ? TEXT("sie") : (Host.IsInPIE() ? TEXT("pie") : TEXT("edit")));
				SendResult(CmdId, Res);
			}
			return;

		case EPendingOpType::StartPIE:
			if (Cmd.bWaitForPlayWorld)
			{
				if (Host.IsInPIE())
				{
					Cmd.bWaitForPlayWorld = false;
				}
				else if (FPlatformTime::Seconds() - Cmd.StartTimeSeconds > Cmd.TimeoutSeconds)
				{
					TSharedPtr<FJsonValue> CmdId = Cmd.Id;
					ActivePendingCommand.Reset();
					SendError(CmdId, -32020, TEXT("Timed out waiting for PIE session to start"));
					return;
				}
				return;
			}
			if (Cmd.RemainingFrames > 0)
			{
				--Cmd.RemainingFrames;
				return;
			}
			{
				TSharedPtr<FJsonValue> CmdId = Cmd.Id;
				const bool bSim = Cmd.bSimulate;
				ActivePendingCommand.Reset();

				TSharedRef<FJsonObject> Res = MakeShared<FJsonObject>();
				Res->SetBoolField(TEXT("playing"), Host.IsInPIE());
				Res->SetBoolField(TEXT("simulate"), bSim || Host.IsInSIE());
				Res->SetStringField(TEXT("world"), (GEditor && GEditor->PlayWorld) ? GEditor->PlayWorld->GetName() : TEXT(""));
				FIntPoint Size = Host.GetDesiredResolution();
				if (FViewport* ActiveVp = Host.GetActiveViewport())
				{
					Size = ActiveVp->GetSizeXY();
				}
				TArray<TSharedPtr<FJsonValue>> SizeArr;
				SizeArr.Add(MakeShared<FJsonValueNumber>(Size.X));
				SizeArr.Add(MakeShared<FJsonValueNumber>(Size.Y));
				Res->SetArrayField(TEXT("viewport_size"), SizeArr);
				SendResult(CmdId, Res);
			}
			return;

		case EPendingOpType::StopPIE:
			if (Host.IsInPIE())
			{
				if (FPlatformTime::Seconds() - Cmd.StartTimeSeconds > Cmd.TimeoutSeconds)
				{
					TSharedPtr<FJsonValue> CmdId = Cmd.Id;
					ActivePendingCommand.Reset();
					SendError(CmdId, -32021, TEXT("Timed out waiting for PIE session to stop"));
				}
				return;
			}
			if (Cmd.RemainingFrames > 0)
			{
				--Cmd.RemainingFrames;
				Host.RequestRedraw(false, 1);
				return;
			}
			{
				TSharedPtr<FJsonValue> CmdId = Cmd.Id;
				ActivePendingCommand.Reset();

				TSharedRef<FJsonObject> Res = MakeShared<FJsonObject>();
				Res->SetBoolField(TEXT("playing"), false);
				Res->SetStringField(TEXT("mode"), TEXT("edit"));
				SendResult(CmdId, Res);
			}
			return;

		case EPendingOpType::WaitFrames:
			if (Cmd.RemainingFrames > 0)
			{
				--Cmd.RemainingFrames;
				if (!Host.IsInPIE())
				{
					Host.RequestRedraw(false, 1);
				}
				return;
			}
			{
				TSharedPtr<FJsonValue> CmdId = Cmd.Id;
				ActivePendingCommand.Reset();
				TSharedRef<FJsonObject> Res = MakeShared<FJsonObject>();
				Res->SetBoolField(TEXT("ok"), true);
				SendResult(CmdId, Res);
			}
			return;

		case EPendingOpType::ReleaseKey:
			if (Cmd.RemainingFrames > 0)
			{
				--Cmd.RemainingFrames;
				return;
			}
			{
				TSharedPtr<FJsonValue> CmdId = Cmd.Id;
				const FKey ReleaseKey = Cmd.InputKey;
				ActivePendingCommand.Reset();
				const bool bOk = Host.InjectKeyEvent(ReleaseKey, IE_Released);
				TSharedRef<FJsonObject> Res = MakeShared<FJsonObject>();
				Res->SetBoolField(TEXT("ok"), bOk);
				Res->SetStringField(TEXT("key"), ReleaseKey.GetFName().ToString());
				Res->SetStringField(TEXT("action"), TEXT("press"));
				SendResult(CmdId, Res);
			}
			return;

		case EPendingOpType::HoldAxis:
			if (Cmd.RemainingFrames > 0)
			{
				--Cmd.RemainingFrames;
				Host.InjectAxisEvent(Cmd.InputKey, Cmd.AxisValue, 1.0f / 60.0f);
				return;
			}
			{
				TSharedPtr<FJsonValue> CmdId = Cmd.Id;
				const FKey AxisKey = Cmd.InputKey;
				ActivePendingCommand.Reset();
				Host.InjectAxisEvent(AxisKey, 0.0f, 1.0f / 60.0f);
				TSharedRef<FJsonObject> Res = MakeShared<FJsonObject>();
				Res->SetBoolField(TEXT("ok"), true);
				Res->SetStringField(TEXT("key"), AxisKey.GetFName().ToString());
				SendResult(CmdId, Res);
			}
			return;
		}
	}

	void FAgentEditorCli::EmitReadyNotification()
	{
		TSharedRef<FJsonObject> Notification = MakeShared<FJsonObject>();
		Notification->SetStringField(TEXT("jsonrpc"), TEXT("2.0"));
		Notification->SetStringField(TEXT("method"), TEXT("agent/ready"));
		Notification->SetObjectField(TEXT("params"), BuildStatusObject());
		WriteJsonLine(Notification);
	}

	void FAgentEditorCli::SendResult(const TSharedPtr<FJsonValue>& Id, const TSharedRef<FJsonObject>& ResultObj)
	{
		TSharedRef<FJsonObject> Resp = MakeShared<FJsonObject>();
		Resp->SetStringField(TEXT("jsonrpc"), TEXT("2.0"));
		if (Id.IsValid())
		{
			Resp->SetField(TEXT("id"), Id);
		}
		else
		{
			Resp->SetField(TEXT("id"), MakeShared<FJsonValueNull>());
		}
		Resp->SetObjectField(TEXT("result"), ResultObj);
		WriteJsonLine(Resp);
	}

	void FAgentEditorCli::SendError(const TSharedPtr<FJsonValue>& Id, int32 Code, const FString& Message)
	{
		TSharedRef<FJsonObject> ErrObj = MakeShared<FJsonObject>();
		ErrObj->SetNumberField(TEXT("code"), Code);
		ErrObj->SetStringField(TEXT("message"), Message);

		TSharedRef<FJsonObject> Resp = MakeShared<FJsonObject>();
		Resp->SetStringField(TEXT("jsonrpc"), TEXT("2.0"));
		if (Id.IsValid())
		{
			Resp->SetField(TEXT("id"), Id);
		}
		else
		{
			Resp->SetField(TEXT("id"), MakeShared<FJsonValueNull>());
		}
		Resp->SetObjectField(TEXT("error"), ErrObj);
		WriteJsonLine(Resp);
	}

	void FAgentEditorCli::WriteJsonLine(const TSharedRef<FJsonObject>& JsonObj)
	{
		FString Serialized;
		const TSharedRef<TJsonWriter<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>> Writer =
			TJsonWriterFactory<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>::Create(&Serialized);
		FJsonSerializer::Serialize(JsonObj, Writer);

		const FString FullLine = ResponsePrefix + Serialized + TEXT("\n");

		FScopeLock Lock(&OutputMutex);
		if (!OutputFilePath.IsEmpty())
		{
			FFileHelper::SaveStringToFile(
				FullLine,
				*OutputFilePath,
				FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM,
				&IFileManager::Get(),
				FILEWRITE_Append);
		}

		FTCHARToUTF8 Utf8(*FullLine);
		std::fwrite(Utf8.Get(), 1, static_cast<size_t>(Utf8.Length()), stdout);
		std::fflush(stdout);
	}
}
