// Copyright Epic Games, Inc. All Rights Reserved.
// Use of this file is governed by the Unreal Engine End User License Agreement in LICENSE.txt (https://www.unrealengine.com/eula), unless a custom license from Epic governs your use.

#include "VulkanTransientResourceAllocator.h"

#include "Hash/CityHash.h"
#include "VulkanRHIPrivate.h"
#include "VulkanCommandWrappers.h"
#include "VulkanDevice.h"
#include "VulkanMemory.h"

static uint32 ProbeOptimalImageMemoryTypeBits(FVulkanDevice& InDevice)
{
	auto QueryFormatBits = [&InDevice](VkFormat Format, VkImageUsageFlags Usage) -> uint32
	{
		VkImageCreateInfo ImageInfo;
		ZeroVulkanStruct(ImageInfo, VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO);
		ImageInfo.flags = VK_IMAGE_CREATE_ALIAS_BIT;
		ImageInfo.imageType = VK_IMAGE_TYPE_2D;
		ImageInfo.format = Format;
		ImageInfo.extent = { 64, 64, 1 };
		ImageInfo.mipLevels = 1;
		ImageInfo.arrayLayers = 1;
		ImageInfo.samples = VK_SAMPLE_COUNT_1_BIT;
		ImageInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
		ImageInfo.usage = Usage;
		ImageInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
		ImageInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;

		VkImage ProbeImage = VK_NULL_HANDLE;
		if (VulkanRHI::vkCreateImage(InDevice.GetHandle(), &ImageInfo, VULKAN_CPU_ALLOCATOR, &ProbeImage) != VK_SUCCESS || ProbeImage == VK_NULL_HANDLE)
		{
			return 0;
		}
		VkMemoryRequirements Reqs;
		FMemory::Memzero(Reqs);
		VulkanRHI::vkGetImageMemoryRequirements(InDevice.GetHandle(), ProbeImage, &Reqs);
		VulkanRHI::vkDestroyImage(InDevice.GetHandle(), ProbeImage, VULKAN_CPU_ALLOCATOR);
		return Reqs.memoryTypeBits;
	};

	const uint32 ColorBits = QueryFormatBits(
		VK_FORMAT_R8G8B8A8_UNORM,
		VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT);
	const uint32 DepthBits = QueryFormatBits(
		VK_FORMAT_D32_SFLOAT,
		VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT);
	const uint32 BothBits = ColorBits & DepthBits;
	return (BothBits != 0) ? BothBits : ColorBits;
}

FVulkanTransientHeap::FVulkanTransientHeap(const FInitializer& Initializer, FVulkanDevice& InDevice, uint32 InOptimalImageMemoryTypeBits)
	: FRHITransientHeap(Initializer)
	, Device(InDevice)
{
	const bool bAllowsBuffers = EnumHasAnyFlags(Initializer.Flags, ERHITransientHeapFlags::AllowBuffers);
	if (!bAllowsBuffers)
	{
		// Texture-only transient heap: allocate raw DEVICE_LOCAL memory with no VkBuffer, no CPU mapping,
		// no buffer-device-address reservation, and zero VkBuffer/VkImage UBWC/AFBC aliasing hazards.
		const bool bImageAllocated = InDevice.GetMemoryManager().AllocateTransientHeapImageMemory(
			InternalAllocation,
			Initializer.Size,
			InOptimalImageMemoryTypeBits,
			Initializer.Alignment,
			TEXT("VulkanTransientTextureHeap"));

		if (bImageAllocated)
		{
			if (VulkanRHI::FVulkanSubresourceAllocator* SubAlloc = InternalAllocation.GetSubresourceAllocator(&Device))
			{
				MemoryTypeIndex = SubAlloc->GetMemoryTypeIndex();
				UE_LOGF(LogVulkanRHI, Display, "Created VulkanTransientTextureHeap (%llu MB, MemType=%u, ImageTypeBits=0x%x)",
					(uint64)(Initializer.Size / (1024 * 1024)), MemoryTypeIndex, InOptimalImageMemoryTypeBits);
			}
			return;
		}
	}

	EBufferUsageFlags UEBufferUsageFlags = BUF_UniformBuffer | BUF_VertexBuffer | BUF_IndexBuffer | BUF_DrawIndirect
		| BUF_UnorderedAccess | BUF_StructuredBuffer | BUF_ShaderResource | BUF_KeepCPUAccessible;

	if (InDevice.GetOptionalExtensions().HasRaytracingExtensions())
	{
		UEBufferUsageFlags |= BUF_RayTracingScratch;
		// AccelerationStructure not yet supported as TransientResource see FVulkanTransientResourceAllocator::CreateBuffer
		//UEBufferUsageFlags |= BUF_AccelerationStructure;
	}

	const bool bZeroSize = false;
	const VkBufferUsageFlags BufferUsageFlags = FVulkanBuffer::UEToVKBufferUsageFlags(InDevice, UEBufferUsageFlags, bZeroSize);
	VulkanBuffer = InDevice.CreateBuffer(Initializer.Size, BufferUsageFlags);
	if (UseVulkanDescriptorCache())
	{
		HandleID = ++GVulkanBufferHandleIdCounter;
	}

	// Find the alignment that works for everyone
	const uint32 MinBufferAlignment = FMath::Max<uint32>(Initializer.Alignment, VulkanRHI::FMemoryManager::CalculateBufferAlignment(InDevice, UEBufferUsageFlags, bZeroSize));

	bool bAllocated = false;
	if (InOptimalImageMemoryTypeBits != 0 && InDevice.HasUnifiedMemory())
	{
		FMemory::Memzero(MemoryRequirements);
		VulkanRHI::vkGetBufferMemoryRequirements(InDevice.GetHandle(), VulkanBuffer, &MemoryRequirements);
		const uint32 CommonBits = MemoryRequirements.memoryTypeBits & InOptimalImageMemoryTypeBits;
		if (CommonBits != 0)
		{
			uint32 ChosenType = 0;
			const VkMemoryPropertyFlags HostCoherentDeviceLocal = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT | VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
			if (InDevice.GetDeviceMemoryManager().GetMemoryTypeFromProperties(CommonBits, HostCoherentDeviceLocal, &ChosenType) == VK_SUCCESS)
			{
				bAllocated = InDevice.GetMemoryManager().AllocateTransientHeapMemory(InternalAllocation, VulkanBuffer, CommonBits, HostCoherentDeviceLocal, MinBufferAlignment, TEXT("VulkanTransientHeap"));
			}
			else if (InDevice.GetDeviceMemoryManager().GetMemoryTypeFromProperties(CommonBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, &ChosenType) == VK_SUCCESS)
			{
				bAllocated = InDevice.GetMemoryManager().AllocateTransientHeapMemory(InternalAllocation, VulkanBuffer, CommonBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, MinBufferAlignment, TEXT("VulkanTransientHeap"));
			}
		}
	}

	if (!bAllocated)
	{
		const VulkanRHI::EVulkanAllocationFlags AllocFlags = VulkanRHI::EVulkanAllocationFlags::Dedicated | VulkanRHI::EVulkanAllocationFlags::AutoBind;
		InDevice.GetMemoryManager().AllocateBufferMemory(InternalAllocation, VulkanBuffer, AllocFlags, TEXT("VulkanTransientHeap"), MinBufferAlignment);
	}

	if (VulkanRHI::FVulkanSubresourceAllocator* SubAlloc = InternalAllocation.GetSubresourceAllocator(&Device))
	{
		MemoryTypeIndex = SubAlloc->GetMemoryTypeIndex();
		const bool bIsMapped = SubAlloc->GetMemoryAllocation() ? SubAlloc->GetMemoryAllocation()->IsMapped() : false;
		UE_LOGF(LogVulkanRHI, Display, "Created VulkanTransientHeap (%llu MB, MemType=%u, Mapped=%d, ImageTypeBits=0x%x)",
			(uint64)(Initializer.Size / (1024 * 1024)), MemoryTypeIndex, bIsMapped ? 1 : 0, InOptimalImageMemoryTypeBits);
	}
}

FVulkanTransientHeap::~FVulkanTransientHeap()
{
	Device.GetMemoryManager().FreeVulkanAllocation(InternalAllocation);
	if (VulkanBuffer != VK_NULL_HANDLE)
	{
		Device.GetDeferredDeletionQueue().EnqueueResource(FVulkanDeferredDeletionQueue::EType::Buffer, VulkanBuffer);
		VulkanBuffer = VK_NULL_HANDLE;
	}
	HandleID = 0;
}

VkDeviceMemory FVulkanTransientHeap::GetMemoryHandle()
{
	return InternalAllocation.GetDeviceMemoryHandle(&Device);
}

VulkanRHI::FVulkanAllocation FVulkanTransientHeap::GetVulkanAllocation(const FRHITransientHeapAllocation& HeapAllocation)
{
	FVulkanTransientHeap* Heap = static_cast<FVulkanTransientHeap*>(HeapAllocation.Heap);
	check(Heap);

	VulkanRHI::FVulkanAllocation TransientAlloc;
	TransientAlloc.Reference(Heap->InternalAllocation);
	TransientAlloc.VulkanHandle = (uint64)Heap->VulkanBuffer;
	TransientAlloc.HandleId = Heap->HandleID;
	TransientAlloc.Offset += HeapAllocation.Offset;
	TransientAlloc.Size = HeapAllocation.Size;
	TransientAlloc.bTransient = true;
	check((TransientAlloc.Offset + TransientAlloc.Size) <= Heap->InternalAllocation.Size);
	return TransientAlloc;
}

FVulkanTransientHeapCache* FVulkanTransientHeapCache::Create(FVulkanDevice& InDevice)
{
	FRHITransientHeapCache::FInitializer Initializer = FRHITransientHeapCache::FInitializer::CreateDefault();

#if PLATFORM_ANDROID
	// Use 16 MB incremental transient heaps on Android with aggressive 4-frame GC latency, and isolate
	// texture-only heaps from buffer-only heaps so mobile GPUs avoid VkBuffer/VkImage UBWC/AFBC aliasing.
	Initializer.MinimumHeapSize = FMath::Min<uint64>(Initializer.MinimumHeapSize, 16ull * 1024ull * 1024ull);
	Initializer.GarbageCollectLatency = FMath::Min<uint32>(Initializer.GarbageCollectLatency, 4u);
	Initializer.HeapAlignment = FMath::Max((uint32)InDevice.GetLimits().bufferImageGranularity, 256u);
	Initializer.bSupportsAllHeapFlags = false;
#else
	// Respect a minimum alignment
	Initializer.HeapAlignment = FMath::Max((uint32)InDevice.GetLimits().bufferImageGranularity, 256u);

	// Mix resource types onto the same heap.
	Initializer.bSupportsAllHeapFlags = true;
#endif

	const uint32 OptimalImageTypeBits = InDevice.HasUnifiedMemory() ? ProbeOptimalImageMemoryTypeBits(InDevice) : 0u;
	return new FVulkanTransientHeapCache(Initializer, InDevice, OptimalImageTypeBits);
}

FVulkanTransientHeapCache::FVulkanTransientHeapCache(const FInitializer& Initializer, FVulkanDevice& InDevice, uint32 InOptimalImageMemoryTypeBits)
	: FRHITransientHeapCache(Initializer)
	, Device(InDevice)
	, OptimalImageMemoryTypeBits(InOptimalImageMemoryTypeBits)
{
}

FRHITransientHeap* FVulkanTransientHeapCache::CreateHeap(const FRHITransientHeap::FInitializer& HeapInitializer)
{
	FRHITransientHeap::FInitializer AdjustedInit = HeapInitializer;
	// Keep all texture types (render targets + UAV/sampled textures) unified in texture-only heaps
	// when buffers are isolated into separate heaps, preventing extra heap fragmentation.
	if (!EnumHasAnyFlags(AdjustedInit.Flags, ERHITransientHeapFlags::AllowBuffers)
		&& EnumHasAnyFlags(AdjustedInit.Flags, ERHITransientHeapFlags::AllowTextures | ERHITransientHeapFlags::AllowRenderTargets))
	{
		AdjustedInit.Flags |= (ERHITransientHeapFlags::AllowTextures | ERHITransientHeapFlags::AllowRenderTargets);
	}
	return new FVulkanTransientHeap(AdjustedInit, Device, OptimalImageMemoryTypeBits);
}


FVulkanTransientResourceAllocator::FVulkanTransientResourceAllocator(FVulkanTransientHeapCache& InHeapCache)
	: FRHITransientResourceHeapAllocator(InHeapCache)
	, Device(InHeapCache.Device)
{
}

FRHITransientTexture* FVulkanTransientResourceAllocator::CreateTexture(const FRHITextureCreateInfo& InCreateInfo, const TCHAR* InDebugName, const FRHITransientAllocationFences& Fences)
{
	FTransientTextureSizeKey SizeKey;
	SizeKey.Dimension = InCreateInfo.Dimension;
	SizeKey.Format = InCreateInfo.Format;
	SizeKey.UAVFormat = InCreateInfo.UAVFormat;
	SizeKey.Extent = InCreateInfo.Extent;
	SizeKey.Depth = InCreateInfo.Depth;
	SizeKey.ArraySize = InCreateInfo.ArraySize;
	SizeKey.NumMips = InCreateInfo.NumMips;
	SizeKey.NumSamples = InCreateInfo.NumSamples;
	SizeKey.Flags = InCreateInfo.Flags;
	SizeKey.ExtData = InCreateInfo.ExtData;
	SizeKey.AliasableFormats = InCreateInfo.AliasableFormats;

	FDynamicRHI::FRHICalcTextureSizeResult MemReq;
	bool bFoundCached = false;
	{
		FScopeLock Lock(&CachedTextureSizeReqsCS);
		if (const FDynamicRHI::FRHICalcTextureSizeResult* Cached = CachedTextureSizeReqs.Find(SizeKey))
		{
			MemReq = *Cached;
			bFoundCached = true;
		}
	}
	if (!bFoundCached)
	{
		MemReq = FVulkanDynamicRHI::Get().CalcTransientTexturePlatformSize(InCreateInfo);
		FScopeLock Lock(&CachedTextureSizeReqsCS);
		if (CachedTextureSizeReqs.Num() >= 512)
		{
			CachedTextureSizeReqs.Reset();
		}
		CachedTextureSizeReqs.Add(MoveTemp(SizeKey), MemReq);
	}

#if PLATFORM_ANDROID
	// Texture-only heaps on Android never mix linear buffers and optimal images, so bufferImageGranularity inflation is unnecessary.
	const uint32 Granularity = 1u;
#else
	const uint32 Granularity = FMath::Max((uint32)Device.GetLimits().bufferImageGranularity, 1u);
#endif
	const uint32 Alignment = FMath::Max<uint32>(FMath::Max<uint32>(MemReq.Align, Granularity), 1u);
	const uint64 Size = Align(MemReq.Size, (uint64)Granularity);

	return CreateTextureInternal(InCreateInfo, InDebugName, Fences, Size, Alignment,
		[InCreateInfo, InDebugName, Size](const FRHITransientHeap::FResourceInitializer& Initializer)
	{
		FRHITextureCreateDesc CreateDesc(InCreateInfo, ERHIAccess::Discard, InDebugName);

		FRHITexture* Texture = FVulkanDynamicRHI::Get().CreateTextureInternal(CreateDesc, Initializer.Allocation);
		return new FRHITransientTexture(Texture, 0/*GpuVirtualAddress*/, Initializer.Hash, Size, ERHITransientAllocationType::Heap, InCreateInfo);
	});
}

FRHITransientBuffer* FVulkanTransientResourceAllocator::CreateBuffer(const FRHIBufferCreateInfo& InCreateInfo, const TCHAR* InDebugName, const FRHITransientAllocationFences& Fences)
{
	const FRHIBufferCreateDesc CreateDesc =
		FRHIBufferCreateDesc::Create(InDebugName, InCreateInfo)
		.SetInitialState(ERHIAccess::Discard);

	checkf(!EnumHasAnyFlags(CreateDesc.Usage, BUF_AccelerationStructure), TEXT("AccelerationStructure not yet supported as TransientResource."));
	checkf(!EnumHasAnyFlags(CreateDesc.Usage, BUF_Volatile), TEXT("The volatile flag is not supported for transient resources."));

	const bool bZeroSize = (CreateDesc.Size == 0);
#if PLATFORM_ANDROID
	// Buffer-only heaps on Android never mix linear buffers and optimal images, so bufferImageGranularity inflation is unnecessary.
	const uint32 Granularity = 1u;
#else
	const uint32 Granularity = FMath::Max((uint32)Device.GetLimits().bufferImageGranularity, 1u);
#endif
	const uint32 Alignment = FMath::Max(VulkanRHI::FMemoryManager::CalculateBufferAlignment(Device, CreateDesc.Usage, bZeroSize), Granularity);
	uint64 Size = Align(CreateDesc.Size, (uint64)Alignment);

	return CreateBufferInternal(CreateDesc, InDebugName, Fences, Size, Alignment,
	[&Device=Device, CreateDesc, InDebugName, Size](const FRHITransientHeap::FResourceInitializer& Initializer)
	{
		FRHIBuffer* Buffer = new FVulkanBuffer(Device, CreateDesc, &Initializer.Allocation);
		return new FRHITransientBuffer(Buffer, 0/*GpuVirtualAddress*/, Initializer.Hash, Size, ERHITransientAllocationType::Heap, CreateDesc);
	});
}
