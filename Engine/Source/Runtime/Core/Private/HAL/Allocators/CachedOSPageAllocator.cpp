// Copyright Epic Games, Inc. All Rights Reserved.
// Use of this file is governed by the Unreal Engine End User License Agreement in LICENSE.txt (https://www.unrealengine.com/eula), unless a custom license from Epic governs your use.

#include "HAL/Allocators/CachedOSPageAllocator.h"
#include "CoreGlobals.h"
#include "HAL/IConsoleManager.h"
#include "HAL/LowLevelMemTracker.h"
#include "HAL/UnrealMemory.h"
#include "Logging/LogMacros.h"
#include "Misc/ScopeLock.h"

#if PLATFORM_APPLE
#include <atomic>
#include <errno.h>
#include <sys/mman.h>

namespace UE::CachedOSPageAllocator::Private
{
	// Pre-main safe atomic toggle; active by default on iOS so FMallocBinned2/3's cached free OS pages
	// are immediately marked MADV_FREE_REUSABLE for Jetsam footprint relief.
	static std::atomic<int32> GAppleSiliconBinned2Reusable{
#if PLATFORM_IOS
		1
#else
		0
#endif
	};
	static TAutoConsoleVariable<int32> CVarAppleSiliconBinned2Reusable(
		TEXT("r.AppleSilicon.Binned2Reusable"),
#if PLATFORM_IOS
		1,
#else
		0,
#endif
		TEXT("When non-zero on Apple Silicon (default 1 on iOS), marks CachedOSPageAllocator (Binned2/Binned3) free blocks with Darwin MADV_FREE_REUSABLE and pairs reuse with MADV_FREE_REUSE to reduce Jetsam physical footprint without munmap/page-fault churn."),
		FConsoleVariableDelegate::CreateLambda([](IConsoleVariable* Var)
		{
			GAppleSiliconBinned2Reusable.store(Var->GetInt(), std::memory_order_relaxed);
		}),
		ECVF_Default);

	static FORCEINLINE SIZE_T GetPageAlignedMadviseSize(void* Ptr, SIZE_T Size)
	{
		static const SIZE_T OSPageSize = FPlatformMemory::GetConstants().PageSize;
		if (Ptr == nullptr || OSPageSize == 0 || (reinterpret_cast<UPTRINT>(Ptr) & (OSPageSize - 1)) != 0)
		{
			return 0;
		}
		// Round down so we never touch any trailing FOSAllocationDescriptor at Ptr + Size.
		return Size & ~(OSPageSize - 1);
	}

	static FORCEINLINE bool MarkBlockReusable(void* Ptr, SIZE_T Size)
	{
#if defined(MADV_FREE_REUSABLE)
		if (GAppleSiliconBinned2Reusable.load(std::memory_order_relaxed) == 0)
		{
			return false;
		}
		const SIZE_T AlignedSize = GetPageAlignedMadviseSize(Ptr, Size);
		if (AlignedSize == 0)
		{
			return false;
		}
		int Err = 0;
		while ((Err = madvise(Ptr, AlignedSize, MADV_FREE_REUSABLE)) != 0 && errno == EAGAIN)
		{
		}
		return Err == 0;
#else
		(void)Ptr;
		(void)Size;
		return false;
#endif
	}

	static FORCEINLINE void MarkBlockReuse(void* Ptr, SIZE_T Size)
	{
#if defined(MADV_FREE_REUSE)
		const SIZE_T AlignedSize = GetPageAlignedMadviseSize(Ptr, Size);
		if (AlignedSize == 0)
		{
			return;
		}
		while (madvise(Ptr, AlignedSize, MADV_FREE_REUSE) != 0 && errno == EAGAIN)
		{
		}
#else
		(void)Ptr;
		(void)Size;
#endif
	}
}
#elif PLATFORM_ANDROID
#include <atomic>
#include <errno.h>
#include <sys/mman.h>

namespace UE::CachedOSPageAllocator::Private
{
	static std::atomic<int32> GAndroidBinned2DontNeed{ 1 };
	static TAutoConsoleVariable<int32> CVarAndroidBinned2DontNeed(
		TEXT("r.Android.Binned2DontNeed"),
		1,
		TEXT("When non-zero on Android (default 1), marks CachedOSPageAllocator (Binned2/Binned3) free blocks with madvise(MADV_DONTNEED) to immediately release physical RSS pages back to the kernel without munmap VA churn."),
		FConsoleVariableDelegate::CreateLambda([](IConsoleVariable* Var)
		{
			GAndroidBinned2DontNeed.store(Var->GetInt(), std::memory_order_relaxed);
		}),
		ECVF_Default);

	static FORCEINLINE void DiscardBlockPagesAndroid(void* Ptr, SIZE_T Size)
	{
#if defined(MADV_DONTNEED)
		if (GAndroidBinned2DontNeed.load(std::memory_order_relaxed) == 0)
		{
			return;
		}
		static const SIZE_T OSPageSize = FPlatformMemory::GetConstants().PageSize;
		if (Ptr == nullptr || OSPageSize == 0 || (reinterpret_cast<UPTRINT>(Ptr) & (OSPageSize - 1)) != 0)
		{
			return;
		}
		const SIZE_T AlignedSize = Size & ~(OSPageSize - 1);
		if (AlignedSize > 0)
		{
			madvise(Ptr, AlignedSize, MADV_DONTNEED);
		}
#else
		(void)Ptr;
		(void)Size;
#endif
	}
}
#endif // PLATFORM_APPLE / PLATFORM_ANDROID


void* FCachedOSPageAllocator::AllocateImpl(SIZE_T Size, uint32 CachedByteLimit, FFreePageBlock* First, FFreePageBlock* Last, uint32& FreedPageBlocksNum, SIZE_T& CachedTotal, UE::FPlatformRecursiveMutex* Mutex)
{
	if (!IsOSAllocation(Size, CachedByteLimit))
	{
		if (First != Last)
		{
			FFreePageBlock* Found = nullptr;

			for (FFreePageBlock* Block = First; Block != Last; ++Block)
			{
				// look for exact matches first, these are aligned to the page size, so it should be quite common to hit these on small pages sizes
				if (Block->ByteSize == Size)
				{
					Found = Block;
					break;
				}
			}

			/* This is dubious - it results in larger block than Size bytes being returned, with no way for the client code to know the proper size
			if (!Found)
			{
				SIZE_T SizeTimes4 = Size * 4;

				for (FFreePageBlock* Block = First; Block != Last; ++Block)
				{
					// is it possible (and worth i.e. <25% overhead) to use this block
					if (Block->ByteSize >= Size && Block->ByteSize * 3 <= SizeTimes4)
					{
						Found = Block;
						break;
					}
				}
			}
			*/

			if (Found)
			{
				void* Result = Found->Ptr;
				const SIZE_T FoundSize = Found->ByteSize;
#if PLATFORM_APPLE
				const bool bWasMarkedReusable = Found->bMarkedReusable;
#endif
				UE_CLOGF(!Result, LogMemory, Fatal, "OS memory allocation cache has been corrupted!");
				CachedTotal -= FoundSize;
				if (Found + 1 != Last)
				{
					FMemory::Memmove(Found, Found + 1, sizeof(FFreePageBlock) * ((Last - Found) - 1));
				}
				--FreedPageBlocksNum;
#if PLATFORM_APPLE
				if (bWasMarkedReusable)
				{
					UE::CachedOSPageAllocator::Private::MarkBlockReuse(Result, FoundSize);
				}
#endif
				return Result;
			}

			{
#if UE_ALLOW_OSMEMORYLOCKFREE
				UE::TScopeUnlock ScopeUnlock(Mutex);
#endif
				LLM_PLATFORM_SCOPE(ELLMTag::FMalloc);
				void* Ptr = FPlatformMemory::BinnedAllocFromOS(Size);
				if (Ptr)
				{
					return Ptr;
				}
			}

			// Are we holding on to much mem? Release it all.
			for (FFreePageBlock* Block = First; Block != Last; ++Block)
			{
				FPlatformMemory::BinnedFreeToOS(Block->Ptr, Block->ByteSize);
				Block->Ptr = nullptr;
				Block->ByteSize = 0;
			}
			FreedPageBlocksNum = 0;
			CachedTotal = 0;
		}
	}

	void* Ret = nullptr;
	{
#if UE_ALLOW_OSMEMORYLOCKFREE
		UE::TScopeUnlock ScopeUnlock(Mutex);
#endif
		LLM_PLATFORM_SCOPE(ELLMTag::FMalloc);
		Ret = FPlatformMemory::BinnedAllocFromOS(Size);
	}
	return Ret;
}

void FCachedOSPageAllocator::FreeImpl(void* Ptr, SIZE_T Size, uint32 NumCacheBlocks, uint32 CachedByteLimit, FFreePageBlock* First, uint32& FreedPageBlocksNum, SIZE_T& CachedTotal, UE::FPlatformRecursiveMutex* Mutex, bool ThreadIsTimeCritical)
{
	if (IsOSAllocation(Size, CachedByteLimit))
	{
#if UE_ALLOW_OSMEMORYLOCKFREE
		UE::TScopeUnlock ScopeUnlock(Mutex);
#endif
		FPlatformMemory::BinnedFreeToOS(Ptr, Size);
		return;
	}

	while (FreedPageBlocksNum && (FreedPageBlocksNum >= NumCacheBlocks || CachedTotal + Size > CachedByteLimit))
	{
		//Remove the oldest one
		void* FreePtr = First->Ptr;
		SIZE_T FreeSize = First->ByteSize;
		CachedTotal -= FreeSize;
		FreedPageBlocksNum--;
		if (FreedPageBlocksNum)
		{
			FMemory::Memmove(First, First + 1, sizeof(FFreePageBlock) * FreedPageBlocksNum);
		}
		{
#if UE_ALLOW_OSMEMORYLOCKFREE
			UE::TScopeUnlock ScopeUnlock(Mutex);
#endif
			FPlatformMemory::BinnedFreeToOS(FreePtr, FreeSize);
		}
	}

	First[FreedPageBlocksNum].Ptr      = Ptr;
	First[FreedPageBlocksNum].ByteSize = Size;
#if PLATFORM_APPLE
	First[FreedPageBlocksNum].bMarkedReusable = UE::CachedOSPageAllocator::Private::MarkBlockReusable(Ptr, Size);
#elif PLATFORM_ANDROID
	UE::CachedOSPageAllocator::Private::DiscardBlockPagesAndroid(Ptr, Size);
#endif

	CachedTotal += Size;
	++FreedPageBlocksNum;
}

void FCachedOSPageAllocator::FreeAllImpl(FFreePageBlock* First, uint32& FreedPageBlocksNum, SIZE_T& CachedTotal, UE::FPlatformRecursiveMutex* Mutex)
{
	while (FreedPageBlocksNum)
	{
		//Remove the oldest one
		void* FreePtr = First->Ptr;
		SIZE_T FreeSize = First->ByteSize;
		CachedTotal -= FreeSize;
		FreedPageBlocksNum--;
		if (FreedPageBlocksNum)
		{
			FMemory::Memmove(First, First + 1, sizeof(FFreePageBlock)* FreedPageBlocksNum);
		}
		FPlatformMemory::BinnedFreeToOS(FreePtr, FreeSize);
	}
}
