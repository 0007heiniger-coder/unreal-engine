// Copyright Epic Games, Inc. All Rights Reserved.
// Use of this file is governed by the Unreal Engine End User License Agreement in LICENSE.txt (https://www.unrealengine.com/eula), unless a custom license from Epic governs your use.

#include "MetalBindlessDescriptors.h"
#include "GlobalShader.h"
#include "PipelineStateCache.h"
#include "MetalRHIContext.h"
#include "UpdateDescriptorHandle.h"

#if PLATFORM_SUPPORTS_BINDLESS_RENDERING

#include "MetalDevice.h"
#include "MetalCommandBuffer.h"
#include "MetalCommandEncoder.h"
#include "MetalDynamicRHI.h"

#if PLATFORM_IOS
int32 GBindlessResourceDescriptorHeapCount = 256 * 1024;
#else
int32 GBindlessResourceDescriptorHeapCount = 768 * 1024;
#endif
static FAutoConsoleVariableRef CVarBindlessResourceDescriptorHeapCount(
	TEXT("Metal.Bindless.ResourceDescriptorHeapCount"),
	GBindlessResourceDescriptorHeapCount,
	TEXT("Number of elements in bindless resource descriptor heap"),
	ECVF_ReadOnly
);

int32 GBindlessSamplerDescriptorHeapCount = 4 * 1024;
static FAutoConsoleVariableRef CVarBindlessSamplerDescriptorHeapCount(
	TEXT("Metal.Bindless.SamplerDescriptorHeapCount"),
	GBindlessSamplerDescriptorHeapCount,
	TEXT("Number of elements in bindless sampler descriptor heap"),
	ECVF_ReadOnly
);

static IRDescriptorTableEntry CreateDescriptor(MTL::SamplerState* SamplerState)
{
	IRDescriptorTableEntry DescriptorData{};
	IRDescriptorTableSetSampler(&DescriptorData, SamplerState, 0.0f);
	return DescriptorData;
}

static IRDescriptorTableEntry CreateDescriptor(MTL::Texture* Texture)
{
	IRDescriptorTableEntry DescriptorData{};
	IRDescriptorTableSetTexture(&DescriptorData, Texture, 0.0f, 0u);
	return DescriptorData;
}

static IRDescriptorTableEntry CreateDescriptor(FMetalBuffer* Buffer, const uint32_t ExtraOffset = 0)
{
	IRDescriptorTableEntry DescriptorData{};
	IRDescriptorTableSetBuffer(&DescriptorData, Buffer->GetGPUAddress() + ExtraOffset, Buffer->GetLength());
	return DescriptorData;
}

static IRDescriptorTableEntry CreateDescriptor(const FMetalResourceViewBase::FBufferView& View)
{
	IRDescriptorTableEntry DescriptorData{};
	IRDescriptorTableSetBuffer(&DescriptorData, View.Buffer->GetGPUAddress() + View.Offset, View.Size);
	return DescriptorData;
}

static IRDescriptorTableEntry CreateDescriptor(const FMetalResourceViewBase::FTextureBufferBacked& View)
{
	IRDescriptorTableEntry DescriptorData{};
	
	IRBufferView BufferView;
	BufferView.buffer = View.Buffer->GetMTLBuffer();
	BufferView.bufferOffset = View.Buffer->GetOffset() + View.Offset;
	BufferView.bufferSize = View.Size;
	BufferView.typedBuffer = true;
	BufferView.textureBufferView = View.Texture.get();
	
	uint32 Stride = GPixelFormats[View.Format].BlockBytes;
	uint32 FirstElement = View.Offset / Stride;
	uint32 NumElement = View.Size / Stride;
	
	uint64 BufferVA = View.Buffer->GetGPUAddress() + View.Offset;
	uint64_t ExtraElement = (BufferVA % 16) / Stride;
	
	BufferView.textureViewOffsetInElements = ExtraElement;
	
	IRDescriptorTableSetBufferView(&DescriptorData, &BufferView);
	
	return DescriptorData;
}

#if METAL_RHI_RAYTRACING
static IRDescriptorTableEntry CreateDescriptor(FMetalAccelerationStructure* AccelerationStructure)
{
	IRDescriptorTableEntry DescriptorData{};
	
	// We may not have an indirect argument buffer so just generate an empty descriptor
	if(AccelerationStructure->GetIndirectArgumentBuffer())
	{
		IRDescriptorTableSetAccelerationStructure(&DescriptorData, AccelerationStructure->GetIndirectArgumentBuffer()->GetGPUAddress());
	}
	return DescriptorData;
}
#endif

static IRDescriptorTableEntry CreateDescriptor(FMetalResourceViewBase* Resource)
{
	switch (Resource->GetMetalType())
	{
	case FMetalResourceViewBase::EMetalType::TextureView:
		return CreateDescriptor(Resource->GetTextureView().get());
	case FMetalResourceViewBase::EMetalType::BufferView:
		return CreateDescriptor(Resource->GetBufferView());
	case FMetalResourceViewBase::EMetalType::TextureBufferBacked:
		return CreateDescriptor(Resource->GetTextureBufferBacked());
#if METAL_RHI_RAYTRACING
	case FMetalResourceViewBase::EMetalType::AccelerationStructure:
		return CreateDescriptor(Resource->GetAccelerationStructure());
#endif
	default:
		checkNoEntry();
		return IRDescriptorTableEntry{};
	};
}

FMetalDescriptorHeap::FMetalDescriptorHeap(FMetalDevice& MetalDevice, ERHIDescriptorTypeMask InTypeMask)
	: Device(MetalDevice)
	, TypeMask(InTypeMask)
{
}

FMetalDescriptorHeap::~FMetalDescriptorHeap()
{
	delete Manager;
	Manager = nullptr;
}

void FMetalDescriptorHeap::Init(FRHICommandListBase& RHICmdList, int32 HeapSize)
{
	const FRHIBufferCreateDesc CreateDesc =
		FRHIBufferCreateDesc::CreateStructured(TEXT("ResourceHeap"), HeapSize, 1)
		.AddUsage(EBufferUsageFlags::Dynamic | EBufferUsageFlags::KeepCPUAccessible | EBufferUsageFlags::UnorderedAccess | EBufferUsageFlags::StructuredBuffer)
		.DetermineInitialState();

	ResourceHeap = new FMetalRHIBuffer(RHICmdList, Device, CreateDesc, nullptr);
	
	Manager = new FRHIHeapDescriptorAllocator(TypeMask, HeapSize / sizeof(IRDescriptorTableEntry), {});
}

FRHIDescriptorHandle FMetalDescriptorHeap::AllocateDescriptor(ERHIDescriptorType DescriptorType)
{
	FRHIDescriptorHandle Handle = Manager->Allocate(DescriptorType);

	// Allocation fails silently when the heap is full; without this the invalid handle only surfaces
	// as an assert on the first descriptor update, far from the cause.
	const bool bIsSamplerHeap = (TypeMask == ERHIDescriptorTypeMask::Sampler);
	checkf(Handle.IsValid(), TEXT("Metal bindless %s descriptor heap exhausted (capacity %u). Increase Metal.Bindless.%s."),
		bIsSamplerHeap ? TEXT("sampler") : TEXT("resource"),
		Manager->GetCapacity(),
		bIsSamplerHeap ? TEXT("SamplerDescriptorHeapCount") : TEXT("ResourceDescriptorHeapCount"));

	return Handle;
}

FRHIDescriptorHandle FMetalDescriptorHeap::AllocateDescriptor(ERHIDescriptorType DescriptorType, IRDescriptorTableEntry DescriptorData)
{
	FRHIDescriptorHandle Handle = AllocateDescriptor(DescriptorType);
	UpdateDescriptorImmediately(Handle, DescriptorData);
	return Handle;
}

void FMetalDescriptorHeap::FreeDescriptor(FRHIDescriptorHandle DescriptorHandle)
{
	FMetalDynamicRHI::Get().DeferredDelete([this, DescriptorHandle]()
	{
		Manager->Free(DescriptorHandle);
	});
}

void FMetalDescriptorHeap::UpdateDescriptorImmediately(FRHIDescriptorHandle DescriptorHandle, IRDescriptorTableEntry DescriptorData)
{
	checkf(DescriptorHandle.IsValid(), TEXT("Attemping to update invalid descriptor handle!"));
	if (!DescriptorHandle.IsValid())
	{
		return;
	}

	const uint32 DescriptorIndex = DescriptorHandle.GetIndex();
	if (Manager && DescriptorIndex >= Manager->GetCapacity())
	{
		UE_LOGF(LogMetal, Error, "Metal bindless descriptor index %u out of bounds (capacity %u). Skipping update.", DescriptorIndex, Manager->GetCapacity());
		return;
	}
	GetDescriptorMemory()[DescriptorIndex] = DescriptorData;
}

void FMetalDescriptorHeap::BindToEncoder(FMetalCommandEncoder* Encoder, MTL::FunctionType FunctionType, uint32 BindIndex)
{
	FRHIDescriptorAllocatorRange AllocatedRange(0, 0);
	if (Manager && Manager->GetAllocatedRange(AllocatedRange))
	{
		// AllocatedRange.Last is an inclusive descriptor index, so the buffer must cover Last + 1 entries.
		const uint32 DescriptorCount = AllocatedRange.Last + 1;
		const uint64 HeapSize = DescriptorCount * sizeof(IRDescriptorTableEntry);
		
		Encoder->SetShaderBuffer(FunctionType, ResourceHeap->GetCurrentBuffer(), 0, HeapSize, BindIndex, MTL::ResourceUsageRead);
	}
}

FMetalBindlessDescriptorManager::FMetalBindlessDescriptorManager(FMetalDevice& MetalDevice)
	: Device(MetalDevice)
	, StandardResources(Device, ERHIDescriptorTypeMask::Standard)
	, SamplerResources(Device, ERHIDescriptorTypeMask::Sampler)
	, StagingHeapPool(MakeShared<FStagingHeapPool, ESPMode::ThreadSafe>())
{
}

FMetalBindlessDescriptorManager::~FMetalBindlessDescriptorManager()
{
	if (StagingHeapPool.IsValid())
	{
		FScopeLock ScopeLock(&StagingHeapPool->Lock);
		StagingHeapPool->bShuttingDown = true;
		for (FStagingHeapEntry& Entry : StagingHeapPool->FreeList)
		{
			delete Entry.Heap;
		}
		StagingHeapPool->FreeList.Empty();
		for (FStagingHeapEntry& Entry : StagingHeapPool->RetiredList)
		{
			delete Entry.Heap;
		}
		StagingHeapPool->RetiredList.Empty();
	}
}

void FMetalBindlessDescriptorManager::Init()
{
	FRHICommandListImmediate& RHICmdList = FRHICommandListImmediate::Get();
	
	StandardResources.Init(RHICmdList, GBindlessResourceDescriptorHeapCount * sizeof(IRDescriptorTableEntry));
	SamplerResources.Init(RHICmdList, GBindlessSamplerDescriptorHeapCount * sizeof(IRDescriptorTableEntry));

	// Add the types to the global groups
	GRHIGlobals.DescriptorTypeGroups.Emplace(StandardResources.GetTypeMask());
	GRHIGlobals.DescriptorTypeGroups.Emplace(SamplerResources.GetTypeMask());
	
	bIsSupported = true;
}

FRHIDescriptorHandle FMetalBindlessDescriptorManager::AllocateDescriptor(ERHIDescriptorType DescriptorType)
{
	if (StandardResources.HandlesAllocation(DescriptorType))
	{
		return StandardResources.AllocateDescriptor(DescriptorType);
	}
	
	if (SamplerResources.HandlesAllocation(DescriptorType))
	{
		return SamplerResources.AllocateDescriptor(DescriptorType);
	}
	
	return FRHIDescriptorHandle();
}

FRHIDescriptorHandle FMetalBindlessDescriptorManager::AllocateDescriptor(ERHIDescriptorType DescriptorType, MTL::Texture* Texture)
{
	IRDescriptorTableEntry Descriptor = CreateDescriptor(Texture);
	return StandardResources.AllocateDescriptor(DescriptorType, Descriptor);
}

FRHIDescriptorHandle FMetalBindlessDescriptorManager::AllocateDescriptor(ERHIDescriptorType DescriptorType, FMetalBuffer* Buffer, const uint32_t ExtraOffset)
{
	IRDescriptorTableEntry Descriptor = CreateDescriptor(Buffer, ExtraOffset);
	return StandardResources.AllocateDescriptor(DescriptorType, Descriptor);
}

FRHIDescriptorHandle FMetalBindlessDescriptorManager::AllocateDescriptor(MTL::SamplerState* SamplerState)
{
	IRDescriptorTableEntry Descriptor = CreateDescriptor(SamplerState);
	return SamplerResources.AllocateDescriptor(ERHIDescriptorType::Sampler, Descriptor);
}

void FMetalBindlessDescriptorManager::FreeDescriptor(FRHIDescriptorHandle DescriptorHandle)
{
	check(DescriptorHandle.IsValid());

	const ERHIDescriptorType DescriptorType = DescriptorHandle.GetType();

	if (StandardResources.HandlesAllocation(DescriptorType))
	{
		StandardResources.FreeDescriptor(DescriptorHandle);
	}
	else if (SamplerResources.HandlesAllocation(DescriptorType))
	{
		SamplerResources.FreeDescriptor(DescriptorHandle);
	}
	else
	{
		checkNoEntry();
	}
}


void FMetalBindlessDescriptorManager::UpdateDescriptor(FRHICommandListBase& RHICmdList, FRHIDescriptorHandle DescriptorHandle, IRDescriptorTableEntry Descriptor, EMetalDescriptorUpdateType InUpdateType)
{
	const EMetalDescriptorUpdateType UpdateType = !GIsRHIInitialized ? EMetalDescriptorUpdateType::Immediate : InUpdateType;

	RHICmdList.EnqueueLambda([this, UpdateType, Descriptor, DescriptorHandle](FRHICommandListBase& RHICmdList)
	{
		if (UpdateType == EMetalDescriptorUpdateType::Immediate)
		{
			StandardResources.UpdateDescriptorImmediately(DescriptorHandle, Descriptor);
		}
		else
		{
			FMetalRHICommandContext& Context = FMetalRHICommandContext::Get(RHICmdList);
			Context.EnqueueDescriptorUpdate(DescriptorHandle, Descriptor);
		}
	});

	if (RHICmdList.IsTopOfPipe())
	{
		RHICmdList.RHIThreadFence(true);
	}
}

void FMetalBindlessDescriptorManager::UpdateDescriptor(FRHICommandListBase& RHICmdList, FRHIDescriptorHandle DescriptorHandle, MTL::Texture* Texture, EMetalDescriptorUpdateType UpdateType)
{
	IRDescriptorTableEntry Descriptor = CreateDescriptor(Texture);
	UpdateDescriptor(RHICmdList, DescriptorHandle, Descriptor, UpdateType);
}

void FMetalBindlessDescriptorManager::UpdateDescriptor(FRHICommandListBase& RHICmdList, FRHIDescriptorHandle DescriptorHandle, FMetalBuffer* Buffer, EMetalDescriptorUpdateType UpdateType)
{
	IRDescriptorTableEntry Descriptor = CreateDescriptor(Buffer);
	UpdateDescriptor(RHICmdList, DescriptorHandle, Descriptor, UpdateType);
}

void FMetalBindlessDescriptorManager::UpdateDescriptor(FMetalRHICommandContext* Context, FRHIDescriptorHandle DescriptorHandle, FMetalResourceViewBase* Resource, EMetalDescriptorUpdateType UpdateType)
{
	IRDescriptorTableEntry Descriptor = CreateDescriptor(Resource);
	
	if (Context && UpdateType != EMetalDescriptorUpdateType::Immediate)
	{
		check(GIsRHIInitialized);
		Context->EnqueueDescriptorUpdate(DescriptorHandle, Descriptor);
	}
	else
	{
		StandardResources.UpdateDescriptorImmediately(DescriptorHandle, Descriptor);
	}
}

void FMetalBindlessDescriptorManager::FlushPendingDescriptorUpdates(FMetalRHICommandContext& Context, const FMetalPendingDescriptorUpdates& PendingDescriptorUpdates)
{
	const uint32_t NumDescriptors = PendingDescriptorUpdates.Num();
	
	if (!NumDescriptors)
	{
		return;
	}

	// Reuse pooled small staging descriptor heaps (in bytes) instead of allocating a new MTL::Buffer per flush.
	FStagingHeapEntry StagingEntry;
	bool bFromPool = false;
	TArray<FStagingHeapEntry> RetiredToDelete;
	if (StagingHeapPool.IsValid())
	{
		FScopeLock ScopeLock(&StagingHeapPool->Lock);
		if (!StagingHeapPool->FreeList.IsEmpty())
		{
			StagingEntry = StagingHeapPool->FreeList.Pop(EAllowShrinking::No);
			bFromPool = true;
		}
		if (!StagingHeapPool->RetiredList.IsEmpty())
		{
			RetiredToDelete = MoveTemp(StagingHeapPool->RetiredList);
		}
	}
	for (FStagingHeapEntry& Retired : RetiredToDelete)
	{
		delete Retired.Heap;
	}

	if (!bFromPool)
	{
		StagingEntry.Heap = new FMetalDescriptorHeap(Device, ERHIDescriptorTypeMask::Standard);
		TRHICommandList_RecursiveHazardous<FMetalRHICommandContext> RHICmdList(&Context);
		const int32 StagingHeapSizeBytes = FMath::Max<int32>(256, 8 * static_cast<int32>(sizeof(IRDescriptorTableEntry)));
		StagingEntry.Heap->Init(RHICmdList, StagingHeapSizeBytes);
		StagingEntry.EntriesHandle = StagingEntry.Heap->AllocateDescriptor(ERHIDescriptorType::BufferSRV);
		StagingEntry.IndicesHandle = StagingEntry.Heap->AllocateDescriptor(ERHIDescriptorType::BufferSRV);
		StagingEntry.DestHandle = StagingEntry.Heap->AllocateDescriptor(ERHIDescriptorType::BufferUAV);
	}

	FMetalDescriptorHeap* Heap = StagingEntry.Heap;
	
	TShaderMapRef<FUpdateDescriptorHandleCS> ComputeShader(GetGlobalShaderMap(GMaxRHIShaderPlatform));
	FRHIComputeShader* ShaderRHI = ComputeShader.GetComputeShader();
	
	FMetalTempAllocator* Allocator = Device.GetUniformAllocator();
	
	// Create the two temporary buffers for descriptor entries and indices
	FMetalBufferPtr DescriptorEntriesBuffer = Allocator->Allocate(NumDescriptors * sizeof(IRDescriptorTableEntry));
	FMemory::Memcpy(DescriptorEntriesBuffer->Contents(), PendingDescriptorUpdates.Descriptors.GetData(), NumDescriptors * sizeof(IRDescriptorTableEntry));
	
	FMetalBufferPtr DescriptorIndiciesBuffer = Allocator->Allocate(NumDescriptors * sizeof(uint32));
	FMemory::Memcpy(DescriptorIndiciesBuffer->Contents(), PendingDescriptorUpdates.Indices.GetData(), NumDescriptors * sizeof(uint32));
	
	// Update the 3 fixed staging descriptor slots in place
	FMetalRHIBuffer* DestBuffer = StandardResources.GetHeap();
	Heap->UpdateDescriptorImmediately(StagingEntry.EntriesHandle, CreateDescriptor(DescriptorEntriesBuffer.Get()));
	Heap->UpdateDescriptorImmediately(StagingEntry.IndicesHandle, CreateDescriptor(DescriptorIndiciesBuffer.Get()));
	Heap->UpdateDescriptorImmediately(StagingEntry.DestHandle, CreateDescriptor(DestBuffer->GetCurrentBuffer().Get()));

	// Stack-allocate uniform payload (IRBindPackedUniforms copies bytes immediately via IRSideUploadToBuffer)
	uint32 UBData[4] =
	{
		NumDescriptors,
		StagingEntry.IndicesHandle.GetIndex(),
		StagingEntry.EntriesHandle.GetIndex(),
		StagingEntry.DestHandle.GetIndex()
	};

	Context.GetStateCache().SetComputeShader((FMetalComputeShader*)ShaderRHI);

	FMetalRHIBuffer* Dest = StandardResources.GetHeap();

	Context.GetStateCache().CacheOrSkipResourceResidencyUpdate(DescriptorEntriesBuffer->GetMTLBuffer(), EMetalShaderStages::Compute, true, true);
	Context.GetStateCache().CacheOrSkipResourceResidencyUpdate(DescriptorIndiciesBuffer->GetMTLBuffer(), EMetalShaderStages::Compute, true, true);
	Context.GetStateCache().CacheOrSkipResourceResidencyUpdate(Dest->GetCurrentBuffer()->GetMTLBuffer(), EMetalShaderStages::Compute, false, true);

	Context.GetStateCache().SetOverriddenDescriptorHeap(Heap);

	FMetalBufferPtr NullBuffer;
	Context.GetStateCache().IRBindPackedUniforms(EMetalShaderStages::Compute, 0, reinterpret_cast<const uint8*>(UBData), sizeof(UBData), NullBuffer);
	Context.GetStateCache().GetShaderParameters(EMetalShaderStages::Compute).MarkAllDirty();

	Context.RHIDispatchComputeShader(1, 1, 1);
	
	// Insert a buffer-scoped compute memory barrier after this write for subsequent compute shader reads of bindless heap
	Context.InsertComputeMemoryBarrier(MTL::BarrierScopeBuffers);
	
	Context.GetStateCache().SetOverriddenDescriptorHeap(nullptr);

	TSharedPtr<FStagingHeapPool, ESPMode::ThreadSafe> PoolRef = StagingHeapPool;
	// Bind staging-heap return to the exact command buffer that encoded this dispatch so parallel RHI
	// contexts cannot recycle StagingEntry before its GPU dispatch finishes.
	FMetalCommandBuffer* CurrentCmdBuf = Context.GetCurrentCommandBuffer();
	if (CurrentCmdBuf && CurrentCmdBuf->GetMTLCmdBuffer())
	{
		CurrentCmdBuf->RetainTempBuffer(DescriptorEntriesBuffer);
		CurrentCmdBuf->RetainTempBuffer(DescriptorIndiciesBuffer);
		CurrentCmdBuf->RetainTempBuffer(NullBuffer);
		MTL::HandlerFunction Handler = [PoolRef, StagingEntry](MTL::CommandBuffer*)
		{
			if (PoolRef.IsValid())
			{
				FScopeLock ScopeLock(&PoolRef->Lock);
				if (!PoolRef->bShuttingDown)
				{
					if (PoolRef->FreeList.Num() < 16)
					{
						PoolRef->FreeList.Add(StagingEntry);
					}
					else
					{
						PoolRef->RetiredList.Add(StagingEntry);
					}
					return;
				}
			}
			delete StagingEntry.Heap;
		};
		CurrentCmdBuf->GetMTLCmdBuffer()->addCompletedHandler(Handler);
		FMetalDynamicRHI::Get().DeferredDelete([DescriptorEntriesBuffer, DescriptorIndiciesBuffer]() {});
	}
	else
	{
		FMetalDynamicRHI::Get().DeferredDelete([DescriptorEntriesBuffer, DescriptorIndiciesBuffer, PoolRef, StagingEntry]()
		{
			if (PoolRef.IsValid())
			{
				FScopeLock ScopeLock(&PoolRef->Lock);
				if (!PoolRef->bShuttingDown && PoolRef->FreeList.Num() < 16)
				{
					PoolRef->FreeList.Add(StagingEntry);
					return;
				}
			}
			delete StagingEntry.Heap;
		});
	}
}

void FMetalBindlessDescriptorManager::BindDescriptorHeapsToEncoder(FMetalCommandEncoder* Encoder, MTL::FunctionType FunctionType, EMetalShaderStages Frequency)
{
	StandardResources.BindToEncoder(Encoder, FunctionType, kIRStandardHeapBindPoint);
	SamplerResources.BindToEncoder(Encoder, FunctionType, kIRSamplerHeapBindPoint);
}

#endif //PLATFORM_SUPPORTS_BINDLESS_RENDERING
