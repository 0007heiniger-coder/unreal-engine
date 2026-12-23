// Copyright Epic Games, Inc. All Rights Reserved.
// Use of this file is governed by the Unreal Engine End User License Agreement in LICENSE.txt (https://www.unrealengine.com/eula), unless a custom license from Epic governs your use.

#include "WebBrowserModule.h"
#include "WebBrowserLog.h"
#include "WebBrowserSingleton.h"
#include "CoreGlobals.h"
#include "Misc/App.h"
#include "Misc/CommandLine.h"
#include "Misc/EngineVersion.h"
#include "Misc/LowSpecEditor.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"
#if WITH_CEF3
#	include "CEF3Utils.h"
#	if CEF_VERSION_MAJOR >= 147
#		include "include/cef_version_info.h"
#	else
#		include "include/cef_version.h"
#	endif
#	if PLATFORM_MAC
#		include "include/wrapper/cef_library_loader.h"
#	endif
#endif

DEFINE_LOG_CATEGORY(LogWebBrowser);

static FWebBrowserSingleton* WebBrowserSingleton = nullptr;

FString IWebBrowserModule::MakeUserAgentApplication(const FString& ApplicationName, const FString& ApplicationVersion)
{
	return FString::Printf(TEXT("%s/%s UnrealEngine/%s"), *ApplicationName, ApplicationVersion.IsEmpty() ? TEXT("1.0") : *ApplicationVersion, *FEngineVersion::Current().ToString());
}

// Sites the editor and programs open use bot checks that read a project name and branch tags in the user agent as automation.
FWebBrowserInitSettings::FWebBrowserInitSettings()
	: ProductVersion(GIsEditor || FApp::GetBuildTargetType() == EBuildTargetType::Program
		? FString::Printf(TEXT("UnrealEngine/%s"), *FEngineVersion::Current().ToString(EVersionComponent::Patch))
		: IWebBrowserModule::MakeUserAgentApplication(FApp::GetProjectName(), FApp::GetBuildVersion()))
{
}

class FWebBrowserModule : public IWebBrowserModule
{
private:
	// IModuleInterface Interface
	virtual void StartupModule() override;
	virtual void ShutdownModule() override;

public:
	virtual bool IsWebModuleAvailable() const override;
	virtual IWebBrowserSingleton* GetSingleton() override;
	virtual bool CustomInitialize(const FWebBrowserInitSettings& WebBrowserInitSettings) override;

private:
#if WITH_CEF3
	void EnsureCEF3Loaded();
	bool bLoadedCEFModule = false;
	bool bMatchingCEFVersion = false;
	bool bAttemptedCEF3Load = false;
	bool bDeferredCEF3Load = false;
#if PLATFORM_MAC
	// Dynamically load the CEF framework library.
	CefScopedLibraryLoader *CEFLibraryLoader = nullptr;
#endif
#endif
};

IMPLEMENT_MODULE( FWebBrowserModule, WebBrowser );

#if WITH_CEF3
void FWebBrowserModule::EnsureCEF3Loaded()
{
	if (bAttemptedCEF3Load)
	{
		return;
	}
	bAttemptedCEF3Load = true;
	bDeferredCEF3Load = false;

	if (!IsRunningCommandlet())
	{
		CEF3Utils::BackupCEF3Logfile(FPaths::ProjectLogDir());
	}
	bLoadedCEFModule = CEF3Utils::LoadCEF3Modules(true);
	if (!bLoadedCEFModule)
	{
		UE_LOGF(LogWebBrowser, Error, "Failed to load all required CEF3 DLLs!");
		return;
	}
#if PLATFORM_MAC
	// Dynamically load the CEF framework library into this dylibs memory space.
	// CEF now loads function pointers at runtime so we need this to be dylib specific.
	CEFLibraryLoader = new CefScopedLibraryLoader();
	if (!CEFLibraryLoader->LoadInMain(TCHAR_TO_ANSI(*CEF3Utils::GetCEF3ModulePath())))
	{
		UE_LOGF(LogWebBrowser, Error, "Chromium loader initialization failed");
		return;
	}
#endif // PLATFORM_MAC
	const int CefVersionMajor = cef_version_info(0);
	const int CefVersionMinor = cef_version_info(1);
	const int CefVersionPatch = cef_version_info(2);
	const int CefCommitNumber = cef_version_info(3);
	UE_LOGF(LogWebBrowser, Log, "Loaded CEF3 version %i.%i.%i.%i from %ls", CefVersionMajor, CefVersionMinor, CefVersionPatch, CefCommitNumber, *CEF3Utils::GetCEF3ModulePath());
	if (CefVersionMajor != CEF_VERSION_MAJOR || CefVersionMinor != CEF_VERSION_MINOR || CefVersionPatch != CEF_VERSION_PATCH || CefCommitNumber != CEF_COMMIT_NUMBER)
	{
		UE_LOGF(LogWebBrowser, Warning, "CEF3 loaded version mismatch! Module was built against %i.%i.%i.%i, check if library loading path is correct", CEF_VERSION_MAJOR, CEF_VERSION_MINOR, CEF_VERSION_PATCH, CEF_COMMIT_NUMBER);
	}
	else
	{
		bMatchingCEFVersion = true;
	}
}
#endif

void FWebBrowserModule::StartupModule()
{
#if WITH_CEF3
	// In LowSpecEditor sessions, defer loading CEF3 DLLs/frameworks until a browser widget/singleton
	// is actually requested, saving ~200-400 MB RAM and ~0.5-1.0s startup when Fab/Bridge/WebBrowser are unused.
	const bool bShouldDeferCEF3 =
		UE::LowSpecEditor::IsEnabled() &&
		!(FCommandLine::IsInitialized() && FParse::Param(FCommandLine::Get(), TEXT("NoLazyCEF")));
	if (bShouldDeferCEF3)
	{
		bDeferredCEF3Load = true;
		UE_LOGF(LogWebBrowser, Display, "LowSpecEditor: deferring CEF3 Chromium library load until first web browser use (override with -NoLazyCEF).");
		return;
	}

	EnsureCEF3Loaded();
#endif
}

void FWebBrowserModule::ShutdownModule()
{
	if (WebBrowserSingleton != nullptr)
	{
		delete WebBrowserSingleton;
		WebBrowserSingleton = nullptr;
	}

#if WITH_CEF3
	if (bAttemptedCEF3Load)
	{
		CEF3Utils::UnloadCEF3Modules();
	}
	bLoadedCEFModule = false;
	bMatchingCEFVersion = false;
	bAttemptedCEF3Load = false;
	bDeferredCEF3Load = false;
#if PLATFORM_MAC
	delete CEFLibraryLoader;
	CEFLibraryLoader = nullptr;
#endif // PLATFORM_MAC
#endif
}

bool FWebBrowserModule::CustomInitialize(const FWebBrowserInitSettings& WebBrowserInitSettings)
{
	if (WebBrowserSingleton == nullptr)
	{
#if WITH_CEF3
		EnsureCEF3Loaded();
#endif
		WebBrowserSingleton = new FWebBrowserSingleton(WebBrowserInitSettings);
		return true;
	}
	return false;
}

IWebBrowserSingleton* FWebBrowserModule::GetSingleton()
{
	if (WebBrowserSingleton == nullptr)
	{
#if WITH_CEF3
		EnsureCEF3Loaded();
#endif
		WebBrowserSingleton = new FWebBrowserSingleton(FWebBrowserInitSettings());
	}
	return WebBrowserSingleton;
}


bool FWebBrowserModule::IsWebModuleAvailable() const
{
#if WITH_CEF3
	if (bDeferredCEF3Load && !bAttemptedCEF3Load)
	{
		return true;
	}
	return bLoadedCEFModule && bMatchingCEFVersion;
#else
	return true;
#endif
}

