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
		case ERHITransientResourceType::Buffer: return true;
		case ERHITransientResourceType::Texture: return true;
		default: checkNoEntry(); return false;
		}
	}
	FRHITransientTexture* CreateTexture(const FRHITextureCreateInfo& InCreateInfo, const TCHAR* InDebugName, const FRHITransientAllocationFences& Fences) override;
	FRHITransientBuffer* CreateBuffer(const FRHIBufferCreateInfo& InCreateInfo, const TCHAR* InDebugName, const FRHITransientAllocationFences& Fences) override;

	FVulkanDevice& Device;

private:
	struct FTransientTextureSizeKey
	{
		ETextureDimension Dimension;
		EPixelFormat Format;
		EPixelFormat UAVFormat;
		FIntPoint Extent;
		uint16 Depth;
		uint16 ArraySize;
		uint8 NumMips;
		uint8 NumSamples;
		ETextureCreateFlags Flags;
		uint32 ExtData;
		TArray<EPixelFormat, TInlineAllocator<1>> AliasableFormats;

		bool operator==(const FTransientTextureSizeKey& Other) const
		{
			return Dimension == Other.Dimension
				&& Format == Other.Format
				&& UAVFormat == Other.UAVFormat
				&& Extent == Other.Extent
				&& Depth == Other.Depth
				&& ArraySize == Other.ArraySize
				&& NumMips == Other.NumMips
				&& NumSamples == Other.NumSamples
				&& Flags == Other.Flags
				&& ExtData == Other.ExtData
				&& AliasableFormats == Other.AliasableFormats;
		}

		friend FORCEINLINE uint32 GetTypeHash(const FTransientTextureSizeKey& Key)
		{
			uint32 Hash = GetTypeHash(Key.Dimension);
			Hash = HashCombine(Hash, GetTypeHash(Key.Format));
			Hash = HashCombine(Hash, GetTypeHash(Key.UAVFormat));
			Hash = HashCombine(Hash, GetTypeHash(Key.Extent));
			Hash = HashCombine(Hash, GetTypeHash(Key.Depth));
			Hash = HashCombine(Hash, GetTypeHash(Key.ArraySize));
			Hash = HashCombine(Hash, GetTypeHash(Key.NumMips));
			Hash = HashCombine(Hash, GetTypeHash(Key.NumSamples));
			Hash = HashCombine(Hash, GetTypeHash(Key.Flags));
			Hash = HashCombine(Hash, GetTypeHash(Key.ExtData));
			Hash = HashCombine(Hash, GetTypeHash(Key.AliasableFormats));
			return Hash;
		}
	};

	FCriticalSection CachedTextureSizeReqsCS;
	TMap<FTransientTextureSizeKey, FDynamicRHI::FRHICalcTextureSizeResult> CachedTextureSizeReqs;
};