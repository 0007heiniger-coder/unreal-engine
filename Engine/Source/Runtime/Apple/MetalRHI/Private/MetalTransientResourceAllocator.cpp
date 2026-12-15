// Copyright Epic Games, Inc. All Rights Reserved.
// Use of this file is governed by the Unreal Engine End User License Agreement in LICENSE.txt (https://www.unrealengine.com/eula), unless a custom license from Epic governs your use.

#include "MetalTransientResourceAllocator.h"
#include "MetalDevice.h"
#include "MetalDynamicRHI.h"
#include "MetalRHIPrivate.h"
#include "MetalLLM.h"

FMetalTransientHeap::FMetalTransientHeap(const FInitializer& Initializer, FMetalDevice& InDevice)
	: FRHITransientHeap(Initializer)
	, Device(InDevice)
{
	MTL_SCOPED_AUTORELEASE_POOL;

	MTL::HeapDescriptor* HeapDesc = MTL::HeapDescriptor::alloc()->init();
	check(HeapDesc);
	HeapDesc->setType(MTL::HeapTypePlacement);
	HeapDesc->setSize(Initializer.Size);
	HeapDesc->setStorageMode(MTL::StorageModePrivate);
	HeapDesc->setCpuCacheMode(MTL::CPUCacheModeDefaultCache);
	HeapDesc->setHazardTrackingMode(MTL::HazardTrackingModeTracked);

	Heap = NS::TransferPtr(Device.GetDevice()->newHeap(HeapDesc));
	HeapDesc->release();

	if (Heap)
	{
		Heap->setLabel(NS::String::string("MetalTransientHeap", NS::UTF8StringEncoding));
	}
}

FMetalTransientHeap::~FMetalTransientHeap()
{
	if (Heap)
	{
		if (GIsMetalInitialized && GDynamicRHI)
		{
			// Defer releasing the MTL::Heap until all in-flight GPU command buffers complete
			// (critical when command buffers use retainedReferences = 0 on iOS).
			FMetalDynamicRHI::Get().DeferredDelete([OldHeap = MoveTemp(Heap)]() mutable
			{
				OldHeap.reset();
			});
		}
		else
		{
			Heap.reset();
		}
	}
}

FMetalTransientHeapCache* FMetalTransientHeapCache::Create(FMetalDevice& InDevice)
{
	FRHITransientHeapCache::FInitializer Initializer = FRHITransientHeapCache::FInitializer::CreateDefault();

	// Keep individual mobile heaps compact (32 MiB) so iOS Jetsam does not see huge committed spikes.
	Initializer.MinimumHeapSize = 32 * 1024 * 1024;
	Initializer.HeapAlignment = 64 * 1024;
	Initializer.bSupportsAllHeapFlags = true;

	return new FMetalTransientHeapCache(Initializer, InDevice);
}

FMetalTransientHeapCache::FMetalTransientHeapCache(const FInitializer& Initializer, FMetalDevice& InDevice)
	: FRHITransientHeapCache(Initializer)
	, Device(InDevice)
{
}

FRHITransientHeap* FMetalTransientHeapCache::CreateHeap(const FRHITransientHeap::FInitializer& HeapInitializer)
{
	return new FMetalTransientHeap(HeapInitializer, Device);
}

FMetalTransientResourceAllocator::FMetalTransientResourceAllocator(FMetalTransientHeapCache& InHeapCache)
	: FRHITransientResourceHeapAllocator(InHeapCache)
	, Device(InHeapCache.Device)
{
}

FRHITransientTexture* FMetalTransientResourceAllocator::CreateTexture(const FRHITextureCreateInfo& InCreateInfo, const TCHAR* InDebugName, const FRHITransientAllocationFences& Fences)
{
	MTL_SCOPED_AUTORELEASE_POOL;

	const FDynamicRHI::FRHICalcTextureSizeResult MemReq = FMetalDynamicRHI::Get().CalcTransientTexturePlatformSize(InCreateInfo);
	const bool bCanPlaceInHeap = (MemReq.Align > 0 && MemReq.Size > 0);
	const uint64 Alignment = FMath::Max<uint64>(MemReq.Align, 256u);
	const uint64 Size = Align(MemReq.Size, Alignment);

	return CreateTextureInternal(InCreateInfo, InDebugName, Fences, Size, (uint32)Alignment,
		[this, InCreateInfo, InDebugName, Size, bCanPlaceInHeap](const FRHITransientHeap::FResourceInitializer& Initializer) -> FRHITransientTexture*
		{
			FMetalTransientHeap* MetalHeap = static_cast<FMetalTransientHeap*>(Initializer.Allocation.Heap);
			check(MetalHeap);

			FRHITextureCreateDesc CreateDesc(InCreateInfo, ERHIAccess::Discard, InDebugName);
			FMetalTextureCreateDesc MetalCreateDesc(Device, CreateDesc);

			MTL::Heap* PlacementHeap = bCanPlaceInHeap ? MetalHeap->GetMTLHeap() : nullptr;
			FMetalSurface* Surface = new FMetalSurface(Device, MetalCreateDesc, PlacementHeap, Initializer.Allocation.Offset, /*bInTransient*/ true);
			return new FRHITransientTexture(Surface, 0/*GpuVirtualAddress*/, Initializer.Hash, Size, ERHITransientAllocationType::Heap, InCreateInfo);
		});
}

FRHITransientBuffer* FMetalTransientResourceAllocator::CreateBuffer(const FRHIBufferCreateInfo& InCreateInfo, const TCHAR* InDebugName, const FRHITransientAllocationFences& Fences)
{
	checkNoEntry();
	return nullptr;
}
