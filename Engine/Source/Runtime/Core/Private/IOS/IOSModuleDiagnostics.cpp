// Copyright Epic Games, Inc. All Rights Reserved.
// Use of this file is governed by the Unreal Engine End User License Agreement in LICENSE.txt (https://www.unrealengine.com/eula), unless a custom license from Epic governs your use.

#include "CoreTypes.h"
#include "Apple/AppleStringUtils.h"

#if UE_BUILD_SHIPPING

void Modules_Initialize() {}

#else // !UE_BUILD_SHIPPING

#include "HAL/LowLevelMemTracker.h"
#include "HAL/PlatformProcess.h"
#include "Math/UnrealMathUtility.h"
#include "Misc/Paths.h"
#include "ProfilingDebugging/ModuleDiagnostics.h"
#include "ProfilingDebugging/MemoryTrace.h"
#include "ProfilingDebugging/MetadataTrace.h"

#include "Apple/PreAppleSystemHeaders.h"
#include <mach/mach.h>
#include <mach-o/dyld.h>
#include <mach-o/loader.h>
#include "Apple/PostAppleSystemHeaders.h"

//#include "CoreGlobals.h"
//#define TRACE_MODULES_DEBUG_LOG(Format, ...) \
//	{ \
//		FPlatformMisc::LowLevelOutputDebugStringf(TEXT("[Modules]") Format TEXT("\n"), ##__VA_ARGS__); \
//		UE_LOG(LogTemp, Display, TEXT("[Modules]") Format, ##__VA_ARGS__); \
//	}
#define TRACE_MODULES_DEBUG_LOG(Format, ...)

void Modules_Initialize()
{
	using namespace UE::Trace;

	constexpr uint32 SizeOfSymbolFormatString = 4;
	UE_TRACE_LOG(Diagnostics, ModuleInit, ModuleChannel, sizeof(ANSICHAR) * SizeOfSymbolFormatString)
		<< ModuleInit.SymbolFormat("psym", SizeOfSymbolFormatString)
		<< ModuleInit.ModuleBaseShift(uint8(0));

	// Use dyld's thread-safe public image enumeration API rather than walking
	// dyld_all_image_infos->infoArray directly, which dyld explicitly nulls while
	// mutating the loaded-image list (e.g. concurrent UIKit/QuickLook dlopen on iOS 27).
	{
#if UE_MEMORY_TRACE_ENABLED
		HeapId ProgramHeapId = MemoryTrace_HeapSpec(EMemoryTraceRootHeap::SystemMemory, TEXT("Program"), EMemoryTraceHeapFlags::NeverFrees);
		FString ExecutablePath = FPaths::GetPath(FString([[NSBundle mainBundle]executablePath]));
#endif // UE_MEMORY_TRACE_ENABLED

		const uint32 ImageCount = _dyld_image_count();
		TRACE_MODULES_DEBUG_LOG(TEXT("Found %u modules"), ImageCount);

		// Send Mach-O's uuid as the BuildId. Psym generation seems to have an extra 0 but we will ignore it on the other end.
		constexpr uint32 BuildIdSize = 16;

		for (uint32 ImageInfoIndex = 0; ImageInfoIndex < ImageCount; ++ImageInfoIndex)
		{
			const struct mach_header_64* Header = (const struct mach_header_64*)_dyld_get_image_header(ImageInfoIndex);
			const char* RawImagePath = _dyld_get_image_name(ImageInfoIndex);
			if (!Header || Header->magic != MH_MAGIC_64 || !RawImagePath)
			{
				continue;
			}
			uint8 BuildId[BuildIdSize] = {0};
			TRACE_MODULES_DEBUG_LOG(TEXT("Found module %s"), ANSI_TO_TCHAR(RawImagePath));

			const uint64 ModuleBase = uint64(Header);
			TRACE_MODULES_DEBUG_LOG(TEXT("    Base: 0x%llX"), ModuleBase);

			// calc image size by adding header and size of segments
			uint64 ImageSize = sizeof(*Header) + Header->sizeofcmds;
			constexpr uint64 PageMask = (1 << 12) - 1;
			ImageSize = (ImageSize + PageMask) & ~PageMask; // 4K page aligned
			TRACE_MODULES_DEBUG_LOG(TEXT("    Header: %llu + %llu (%d cmds) -> %llu"), sizeof(*Header), Header->sizeofcmds, Header->ncmds, ImageSize);

			char* CmdPtr = (char*)(Header + 1);
			for (int CommandIndex = 0; CommandIndex < Header->ncmds; ++CommandIndex)
			{
				const struct load_command* LoadCommand = (const struct load_command*)CmdPtr;
				if (LoadCommand->cmd == LC_SEGMENT_64)
				{
					const struct segment_command_64* Segment = (const struct segment_command_64*)LoadCommand;
					TRACE_MODULES_DEBUG_LOG(TEXT("    LC_SEGMENT_64 %s (vmaddr=0x%llX, vmsize=%llu, filesize=%llu)"),
						ANSI_TO_TCHAR(Segment->segname), uint64(Segment->vmaddr), uint64(Segment->vmsize), uint64(Segment->filesize));

					if (uint64(Segment->vmaddr) != 0 && // skips __PAGEZERO segment (4 GiB; reserved virtual memory)
						FPlatformString::Strcmp(Segment->segname, "__LINKEDIT") != 0) // skips __LINKEDIT segment
					{
						ImageSize += uint64(Segment->vmsize);
					}
				}
				else if (LoadCommand->cmd == LC_UUID)
				{
					FMemory::Memcpy(BuildId, ((const struct uuid_command*)LoadCommand)->uuid, BuildIdSize);
				}
				CmdPtr = CmdPtr + LoadCommand->cmdsize;
			}

			TRACE_MODULES_DEBUG_LOG(TEXT("    ImageSize: %llu (end=0x%llX)"), ImageSize, ModuleBase + ImageSize);

			FString ImageName(RawImagePath);

#if UE_MEMORY_TRACE_ENABLED
			bool bInsideExecutablePath = ImageName.StartsWith(ExecutablePath);
#endif // UE_MEMORY_TRACE_ENABLED

			// trim path to leave just image name
			ImageName = FPaths::GetCleanFilename(ImageName);

			const uint32 ModuleSize = uint32(ImageSize);

			UE_TRACE_LOG(Diagnostics, ModuleLoad, ModuleChannel, sizeof(TCHAR) * ImageName.Len() + BuildIdSize)
				<< ModuleLoad.Name(*ImageName, ImageName.Len())
				<< ModuleLoad.Base(ModuleBase)
				<< ModuleLoad.Size(ModuleSize)
				<< ModuleLoad.ImageId(BuildId, BuildIdSize);

#if UE_MEMORY_TRACE_ENABLED
			// Only count the main executable and any other libraries inside our bundle as "Program Size"
			if (bInsideExecutablePath)
			{
				UE_TRACE_METADATA_CLEAR_SCOPE();
				LLM(UE_MEMSCOPE(ELLMTag::ProgramSize));
				MemoryTrace_Alloc(ModuleBase, ImageSize, 1);
				MemoryTrace_MarkAllocAsHeap(ModuleBase, ProgramHeapId);
				MemoryTrace_Alloc(ModuleBase, ImageSize, 1);
			}
#endif // UE_MEMORY_TRACE_ENABLED
		}
	}
}

#undef TRACE_MODULES_DEBUG_LOG

#endif // !UE_BUILD_SHIPPING
