// Copyright Epic Games, Inc. All Rights Reserved.
// Use of this file is governed by the Unreal Engine End User License Agreement in LICENSE.txt (https://www.unrealengine.com/eula), unless a custom license from Epic governs your use.

/*=============================================================================================
	ApplePlatformRunnableThread.h: Apple platform threading functions
==============================================================================================*/

#pragma once

#include <atomic>
#include "Runtime/Core/Private/HAL/PThreadRunnableThread.h"
#include "Apple/PreAppleSystemHeaders.h"
#include <pthread/qos.h>
#include "Apple/PostAppleSystemHeaders.h"

extern CORE_API std::atomic<int32> GAppleSiliconThreadQoS;
extern CORE_API std::atomic<int32> GAppleSiliconPowerEfficientQoS;

/**
* Apple implementation of the Process OS functions
**/
class FRunnableThreadApple : public FRunnableThreadPThread
{
public:
    FRunnableThreadApple()
    :   Pool(NULL)
    ,   DesiredQoSPriority(static_cast<int32>(TPri_Num))
    ,   bPreRunCompleted(false)
    {
    }

	~FRunnableThreadApple()
	{
		// Call the parent destructor body before the parent does it - see comment on that function for explanation why.
		FRunnableThreadPThread_DestructorBody();
	}

	using FRunnableThreadPThread::SetThreadPriority;

protected:
	struct FAppleThreadQoS
	{
		qos_class_t Class;
		int RelativePriority;
	};

	virtual void SetThreadPriority(pthread_t InThread, EThreadPriority NewPriority) override
	{
		if (GAppleSiliconThreadQoS.load(std::memory_order_relaxed) != 0)
		{
			DesiredQoSPriority.store(static_cast<int32>(NewPriority), std::memory_order_release);
			if (pthread_equal(InThread, pthread_self()))
			{
				const FAppleThreadQoS QoS = TranslateToQoS(NewPriority);
				(void)pthread_set_qos_class_self_np(QoS.Class, QoS.RelativePriority);
				return;
			}
			if (!bPreRunCompleted.load(std::memory_order_acquire))
			{
				// PreRun() on the target thread will apply DesiredQoSPriority without opting out of QoS.
				return;
			}
			// Cross-thread runtime priority change after PreRun(): Darwin has no remote QoS API, so fall back cleanly.
		}
		FRunnableThreadPThread::SetThreadPriority(InThread, NewPriority);
	}

private:
	static FAppleThreadQoS TranslateToQoS(EThreadPriority Priority)
	{
		if (GAppleSiliconPowerEfficientQoS.load(std::memory_order_relaxed) != 0)
		{
			// Power-efficient embedded mode: keep render/RHI/critical threads responsive at DEFAULT
			// while allowing background TaskGraph/IO/pool workers to stay on Efficiency cores (UTILITY).
			switch (Priority)
			{
				case TPri_TimeCritical:
					return { QOS_CLASS_DEFAULT, 0 };
				case TPri_Highest:
					return { QOS_CLASS_DEFAULT, -1 };
				case TPri_AboveNormal:
					return { QOS_CLASS_DEFAULT, -2 };
				case TPri_Normal:
				case TPri_SlightlyBelowNormal:
				case TPri_BelowNormal:
				case TPri_Lowest:
				case TPri_Num:
				default:
					return { QOS_CLASS_UTILITY, 0 };
			}
		}

		// Keep foreground/background TaskGraph workers (TPri_SlightlyBelowNormal / TPri_BelowNormal)
		// in QOS_CLASS_USER_INITIATED with negative relative priority so AMP iPhones schedule parallel
		// rendering, culling, and animation tasks on P-cores rather than demoting them to E-cores,
		// and map TPri_Lowest to QOS_CLASS_UTILITY to avoid QOS_CLASS_BACKGROUND disk I/O throttling.
		switch (Priority)
		{
			case TPri_TimeCritical:
				return { QOS_CLASS_USER_INTERACTIVE, 0 };
			case TPri_Highest:
				return { QOS_CLASS_USER_INTERACTIVE, -2 };
			case TPri_AboveNormal:
				return { QOS_CLASS_USER_INITIATED, 0 };
			case TPri_Normal:
				return { QOS_CLASS_USER_INITIATED, -2 };
			case TPri_SlightlyBelowNormal:
				return { QOS_CLASS_USER_INITIATED, -6 };
			case TPri_BelowNormal:
				return { QOS_CLASS_USER_INITIATED, -10 };
			case TPri_Lowest:
				return { QOS_CLASS_UTILITY, 0 };
			case TPri_Num:
			default:
				return { QOS_CLASS_USER_INITIATED, -2 };
		}
	}

	virtual int CreateThreadWithName(pthread_t* HandlePtr, pthread_attr_t* AttrPtr, PthreadEntryPoint Proc, void* Arg, const ANSICHAR* Name) override
	{
		if (GAppleSiliconThreadQoS.load(std::memory_order_relaxed) != 0)
		{
			const FAppleThreadQoS QoS = TranslateToQoS(ThreadPriority);
			if (AttrPtr != nullptr)
			{
				(void)pthread_attr_set_qos_class_np(AttrPtr, QoS.Class, QoS.RelativePriority);
				return FRunnableThreadPThread::CreateThreadWithName(HandlePtr, AttrPtr, Proc, Arg, Name);
			}

			pthread_attr_t LocalAttr;
			if (pthread_attr_init(&LocalAttr) == 0)
			{
				(void)pthread_attr_set_qos_class_np(&LocalAttr, QoS.Class, QoS.RelativePriority);
				const int Result = FRunnableThreadPThread::CreateThreadWithName(HandlePtr, &LocalAttr, Proc, Arg, Name);
				pthread_attr_destroy(&LocalAttr);
				return Result;
			}
		}

		return FRunnableThreadPThread::CreateThreadWithName(HandlePtr, AttrPtr, Proc, Arg, Name);
	}

	/**
	 * Allows a platform subclass to setup anything needed on the thread before running the Run function
	 */
	virtual void PreRun() override
	{
		if (GAppleSiliconThreadQoS.load(std::memory_order_relaxed) != 0)
		{
			const int32 DesiredRaw = DesiredQoSPriority.load(std::memory_order_acquire);
			const EThreadPriority EffectivePriority = (DesiredRaw != static_cast<int32>(TPri_Num))
				? static_cast<EThreadPriority>(DesiredRaw)
				: ThreadPriority;
			const FAppleThreadQoS QoS = TranslateToQoS(EffectivePriority);
			(void)pthread_set_qos_class_self_np(QoS.Class, QoS.RelativePriority);
		}
		bPreRunCompleted.store(true, std::memory_order_release);
		//@todo - zombie - This and the following build somehow. It makes no sense to me. -astarkey
		Pool = FPlatformMisc::CreateAutoreleasePool();
		pthread_setname_np(TCHAR_TO_ANSI(*ThreadName));
	}

	/**
	 * Allows a platform subclass to teardown anything needed on the thread after running the Run function
	 */
	virtual void PostRun() override
	{
		FPlatformMisc::ReleaseAutoreleasePool(Pool);
	}
	
	virtual int GetDefaultStackSize() override
	{
		// default is 512 KB, we need more
		return FPlatformMisc::GetDefaultStackSize();
	}
    
	/**
	 * Allows platforms to adjust stack size
	 */
	virtual uint32 AdjustStackSize(uint32 InStackSize) override
	{
		InStackSize = FRunnableThreadPThread::AdjustStackSize(InStackSize);
        
		// If it's set, make sure it's at least 128 KB or stack allocations (e.g. in Logf) may fail
		if (InStackSize < GetDefaultStackSize())
		{
			InStackSize = GetDefaultStackSize();
		}
        
		return InStackSize;
	}
	
	/**
	 * Converts an EThreadPriority to a value that can be used in pthread_setschedparam. Virtual
	 * so that platforms can override priority values
	 */
	virtual int32 TranslateThreadPriority(EThreadPriority Priority) override
	{
		// these are some default priorities
		switch (Priority)
		{
			// 0 is the lowest, 47 is the high priority for Apple
			case TPri_TimeCritical: return 47;
			case TPri_Highest:  return 45;
			case TPri_AboveNormal: return 37;
			case TPri_Normal: return 31;
			case TPri_SlightlyBelowNormal: return 30;
			case TPri_BelowNormal: return 25;
			case TPri_Lowest: return 20;
			case TPri_Num:
			default: UE_LOGF(LogHAL, Fatal, "Unknown Priority passed to FRunnableThreadApple::TranslateThreadPriority()"); return 31;
		}
	}
    
    void*      Pool;
	std::atomic<int32> DesiredQoSPriority;
	std::atomic<bool> bPreRunCompleted;
};

