// Copyright Epic Games, Inc. All Rights Reserved.
// Use of this file is governed by the Unreal Engine End User License Agreement in LICENSE.txt (https://www.unrealengine.com/eula), unless a custom license from Epic governs your use.

#pragma once

#include "VulkanMemory.h"
#include "VulkanResources.h"
#include "RHICoreTransientResourceAllocator.h"

class FVulkanTransientHeap final
	: public FRHITransientHeap
	, public FRefCountedObject
{
public:
	FVulkanTransientHeap(const FInitializer& Initializer, FVulkanDevice& InDevice, uint32 InOptimalImageMemoryTypeBits = 0);
	~FVulkanTransientHeap();

	VkDeviceMemory GetMemoryHandle();
	uint32 GetMemoryTypeIndex() const { return MemoryTypeIndex; }
	static VulkanRHI::FVulkanAllocation GetVulkanAllocation(const FRHITransientHeapAllocation& TransientInitializer);

private:
	FVulkanDevice& Device;
	VkBuffer VulkanBuffer = VK_NULL_HANDLE;
	uint32 HandleID = 0;
	uint32 MemoryTypeIndex = 0;
	VkMemoryRequirements MemoryRequirements;
	VulkanRHI::FVulkanAllocation InternalAllocation;
};


class FVulkanTransientHeapCache final
	: public FRHITransientHeapCache
{
public:
	static FVulkanTransientHeapCache* Create(FVulkanDevice& InDevice);

	FRHITransientHeap* CreateHeap(const FRHITransientHeap::FInitializer& Initializer) override;

	FVulkanDevice& Device;

private:
	FVulkanTransientHeapCache(const FInitializer& Initializer, FVulkanDevice& InDevice, uint32 InOptimalImageMemoryTypeBits);
	uint32 OptimalImageMemoryTypeBits = 0;
};


class FVulkanTransientResourceAllocator final
	: public FRHITransientResourceHeapAllocator
{
public:
	FVulkanTransientResourceAllocator(FVulkanTransientHeapCache& InHeapCache);

	//! IRHITransientResourceAllocator Overrides
	bool SupportsResourceType(ERHITransientResourceType InType) const override
	{
		switch (InType)
		{
#if PLATFORM_ANDROID
		// Keep transient buffers in UE's pooled buffer allocator on Android mobile GPUs (matching MetalRHI),
		// avoiding VkBuffer/VkImage UBWC/AFBC aliasing hazards while still aliasing all large transient textures.
		case ERHITransientResourceType::Buffer: return false;
#else
		case ERHITransientResourceType::Buffer: return true;
#endif
		case ERHITransientResourceType::Texture: return true;
		default: checkNoEntry(); return false;
		}
	}
	FRHITransientTexture* CreateTexture(const FRHITextureCreateInfo& InCreateInfo, const TCHAR* InDebugName, const FRHITransientAllocationFences& Fences) override;
	FRHITransientBuffer* CreateBuffer(const FRHIBufferCreateInfo& InCreateInfo, const TCHAR* InDebugName, const FRHITransientAllocationFences& Fences) override;

	FVulkanDevice& Device;
};