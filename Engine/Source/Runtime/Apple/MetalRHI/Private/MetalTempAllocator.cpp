// Copyright Epic Games, Inc. All Rights Reserved.
// Use of this file is governed by the Unreal Engine End User License Agreement in LICENSE.txt (https://www.unrealengine.com/eula), unless a custom license from Epic governs your use.

#include "MetalTempAllocator.h"
#include "MetalDevice.h"
#include "MetalRHIPrivate.h"
#include "MetalDynamicRHI.h"
#include "MetalProfiler.h"

extern int32 GMetalResourcePurgeOnDelete;

FMetalTempAllocator::FMetalTempAllocator(FMetalDevice& InDevice, uint32_t InMinAllocationSize, uint32_t InTargetAllocationLimit, uint32_t InAlignment)
    : Device(InDevice),
	MinAllocationSize(InMinAllocationSize),
	TargetAllocationLimit(InTargetAllocationLimit),
	Alignment(InAlignment)
{
	TotalAllocationStat = GET_STATID(STAT_MetalTempAllocatorAllocatedMemory);
}

FMetalBufferPtr FMetalTempAllocator::Allocate(const uint32_t Size)
{
    FScopeLock lock(&AllocatorLock);

	uint32 AlignedSize = Align(Size, Alignment);
	
	FTempBufferInfo* TempBuffer = nullptr;
	for(FTempBufferInfo& Buffer : Buffers)
	{
		if(Buffer.Size - Buffer.Offset >= AlignedSize)
		{
			TempBuffer = &Buffer;
			break;
		}
	}
	
	if(TempBuffer == nullptr)
	{
		uint32_t BufferSize = FMath::Max((uint32_t)MinAllocationSize, AlignedSize);
		TempBuffer = &Buffers.AddDefaulted_GetRef();
								  
		TotalAllocated += BufferSize;
		INC_MEMORY_STAT_BY_FName(TotalAllocationStat.GetName(), BufferSize);
		
		TempBuffer->Offset = 0;
		TempBuffer->Size = BufferSize; 
		TempBuffer->Buffer = Device.GetDevice()->newBuffer(BufferSize, 
														MTL::ResourceCPUCacheModeWriteCombined |
														MTL::ResourceStorageModeShared);
		
		if(!TempBuffer->Buffer)
		{
			UE_LOGF(LogMetal, Fatal, "Failed to allocate MTL::Buffer in MetalTempAllocator::Allocate");
		}
	}
	
	TempBuffer->Buffer->retain();
	LiveSubAllocCounts.FindOrAdd(TempBuffer->Buffer)++;
	FMetalBufferPtr Buffer = FMetalBufferPtr(new FMetalBuffer(TempBuffer->Buffer, NS::Range(TempBuffer->Offset, AlignedSize), this));
	TempBuffer->Offset += AlignedSize;
	
	if(!Buffer)
	{
		UE_LOGF(LogMetal, Fatal, "Failed to allocate FMetalBuffer in MetalTempAllocator::Allocate");
	}
	
	return Buffer;
}

void FMetalTempAllocator::ReleaseBuffer(FMetalBuffer* InBuffer)
{
	if (!InBuffer)
	{
		return;
	}
	MTL::Buffer* RawBuffer = InBuffer->GetMTLBuffer();
	if (RawBuffer)
	{
		{
			FScopeLock lock(&AllocatorLock);
			if (int32* Count = LiveSubAllocCounts.Find(RawBuffer))
			{
				if (--(*Count) <= 0)
				{
					LiveSubAllocCounts.Remove(RawBuffer);
				}
			}
		}
		RawBuffer->release();
	}
}

void FMetalTempAllocator::Cleanup()
{
	FScopeLock lock(&AllocatorLock);
	
	TArray<FTempBufferInfo> OldBuffers;
	
	// Move only used buffers that have no live CPU/RenderThread sub-allocations (e.g. pending TransferBuffers
	// allocated on RenderThread for Frame N+1 must not be recycled/freed by Frame N's RHIEndFrame Cleanup).
	for (int32 Index = Buffers.Num() - 1; Index >= 0; --Index)
	{
		FTempBufferInfo& TempBuffer = Buffers[Index];
		if (TempBuffer.Offset != 0 && LiveSubAllocCounts.FindRef(TempBuffer.Buffer) == 0)
		{
			TempBuffer.Offset = 0;
			OldBuffers.Add(TempBuffer);
			Buffers.RemoveAtSwap(Index, EAllowShrinking::No);
		}
	}
	
	if (OldBuffers.IsEmpty())
	{
		return;
	}
	
	// Ensure that buffers are re-added to the pool when fences are complete (if we are below the target limit)
	FMetalDynamicRHI::Get().DeferredDelete([this, OldBuffers]()
	{
		FScopeLock lock(&AllocatorLock);
		for(const FTempBufferInfo& Buffer : OldBuffers)
		{
			// TotalAllocated already includes Buffer.Size (it was never decremented when moved to OldBuffers).
			if(TotalAllocated <= TargetAllocationLimit)
			{
				Buffers.Add(Buffer);
			}
			else
			{
				if (GMetalResourcePurgeOnDelete)
				{
					Buffer.Buffer->setPurgeableState(MTL::PurgeableStateEmpty);
				}
				Buffer.Buffer->release();
				TotalAllocated -= Buffer.Size;
				DEC_MEMORY_STAT_BY_FName(TotalAllocationStat.GetName(), Buffer.Size);
			}
		}
	});
}
