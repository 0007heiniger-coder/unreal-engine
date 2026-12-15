// Copyright Epic Games, Inc. All Rights Reserved.
// Use of this file is governed by the Unreal Engine End User License Agreement in LICENSE.txt (https://www.unrealengine.com/eula), unless a custom license from Epic governs your use.

#pragma once

#include "MetalThirdParty.h"
#include "MetalBuffer.h"
#include "MetalResources.h"
#include "RHICoreTransientResourceAllocator.h"

class FMetalDevice;

class FMetalTransientHeap final
	: public FRHITransientHeap
	, public FRefCountedObject
{
public:
	FMetalTransientHeap(const FInitializer& Initializer, FMetalDevice& InDevice);
	~FMetalTransientHeap();

	MTL::Heap* GetMTLHeap() const { return Heap.get(); }

private:
	FMetalDevice& Device;
	MTLHeapPtr Heap;
};

class FMetalTransientHeapCache final
	: public FRHITransientHeapCache
{
public:
	static FMetalTransientHeapCache* Create(FMetalDevice& InDevice);

	FRHITransientHeap* CreateHeap(const FRHITransientHeap::FInitializer& Initializer) override;

	FMetalDevice& Device;

private:
	FMetalTransientHeapCache(const FInitializer& Initializer, FMetalDevice& InDevice);
};

class FMetalTransientResourceAllocator final
	: public FRHITransientResourceHeapAllocator
{
public:
	FMetalTransientResourceAllocator(FMetalTransientHeapCache& InHeapCache);

	bool SupportsResourceType(ERHITransientResourceType InType) const override
	{
		switch (InType)
		{
		case ERHITransientResourceType::Texture: return true;
		case ERHITransientResourceType::Buffer:  return false;
		default: checkNoEntry(); return false;
		}
	}

	FRHITransientTexture* CreateTexture(const FRHITextureCreateInfo& InCreateInfo, const TCHAR* InDebugName, const FRHITransientAllocationFences& Fences) override;
	FRHITransientBuffer* CreateBuffer(const FRHIBufferCreateInfo& InCreateInfo, const TCHAR* InDebugName, const FRHITransientAllocationFences& Fences) override;

	FMetalDevice& Device;
};
