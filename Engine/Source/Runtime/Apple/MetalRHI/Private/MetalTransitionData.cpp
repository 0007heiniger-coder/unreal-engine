// Copyright Epic Games, Inc. All Rights Reserved.
// Use of this file is governed by the Unreal Engine End User License Agreement in LICENSE.txt (https://www.unrealengine.com/eula), unless a custom license from Epic governs your use.

/*==============================================================================
	MetalTransitionData.cpp: Metal RHI Resource Transition Implementation.
==============================================================================*/

#include "MetalTransitionData.h"
#include "MetalCommandBuffer.h"
#include "MetalRHIContext.h"
#include "MetalRHIPrivate.h"

//------------------------------------------------------------------------------

#pragma mark - Metal RHI Resource Transition Data Definitions -

//------------------------------------------------------------------------------

#pragma mark - Metal RHI Resource Transition Data Implementation -


FMetalTransitionData::FMetalTransitionData(ERHIPipeline                         InSrcPipelines,
										   ERHIPipeline                         InDstPipelines,
										   ERHITransitionCreateFlags            InCreateFlags,
										   TArrayView<const FRHITransitionInfo> InInfos,
										   TArrayView<const FRHITransientAliasingInfo> InAliasingInfos)
{
	SrcPipelines     = InSrcPipelines;
	DstPipelines     = InDstPipelines;
	CreateFlags      = InCreateFlags;

	bCrossPipeline   = (SrcPipelines != DstPipelines);
	bHasAliasingInfo = !InAliasingInfos.IsEmpty();

	if (GSupportsEfficientAsyncCompute
		&& bCrossPipeline
		&& !EnumHasAnyFlags(CreateFlags, ERHITransitionCreateFlags::NoFence))
	{
		for (ERHIPipeline SrcPipeline : MakeFlagsRange(SrcPipelines))
		{
			// Only allocate a sync point when a different destination pipeline will wait on this source pipeline.
			if ((DstPipelines & ~SrcPipeline) != ERHIPipeline::None)
			{
				SyncPoints[SrcPipeline] = FMetalSyncPoint::Create(EMetalSyncPointType::GPUOnly);
				bHasSyncPoints = true;
			}
		}
	}

	Infos.Append(InInfos.GetData(), InInfos.Num());
}

void FMetalTransitionData::BeginResourceTransitions(FMetalRHICommandContext& Context) const
{
	if (bHasSyncPoints)
	{
		const ERHIPipeline CurrentPipeline = Context.GetPipeline();
		if (FMetalSyncPoint* SyncPoint = SyncPoints[CurrentPipeline])
		{
			Context.SignalSyncPoint(SyncPoint);
		}
	}
}

void FMetalTransitionData::WaitCrossPipelineSyncPoints(FMetalRHICommandContext& Context) const
{
	if (bHasSyncPoints)
	{
		const ERHIPipeline CurrentPipeline = Context.GetPipeline();
		for (ERHIPipeline SrcPipeline : MakeFlagsRange(SrcPipelines))
		{
			if (SrcPipeline != CurrentPipeline)
			{
				if (FMetalSyncPoint* SyncPoint = SyncPoints[SrcPipeline])
				{
					Context.WaitSyncPoint(SyncPoint);
				}
			}
		}
	}
}

static FORCEINLINE MTL::BarrierScope GetComputeBarrierScopeForInfo(const FRHITransitionInfo& Info)
{
	switch (Info.Type)
	{
	case FRHITransitionInfo::EType::UAV:
	{
		FMetalUnorderedAccessView* UAV = ResourceCast(Info.UAV);
		if (UAV && UAV->IsTexture())
		{
			return MTL::BarrierScopeTextures;
		}
		// Buffer UAVs may be bound as typed texture-buffer views (EMetalType::TextureBufferBacked),
		// so include BarrierScopeTextures alongside BarrierScopeBuffers for strict ordering.
		return MTL::BarrierScope(MTL::BarrierScopeBuffers | MTL::BarrierScopeTextures);
	}
	case FRHITransitionInfo::EType::Texture:
		return MTL::BarrierScopeTextures;
	case FRHITransitionInfo::EType::Buffer:
		// Typed buffer SRVs/UAVs in Metal use buffer-backed MTL::Texture views.
		return MTL::BarrierScope(MTL::BarrierScopeBuffers | MTL::BarrierScopeTextures);
	case FRHITransitionInfo::EType::BVH:
	default:
		return MTL::BarrierScopeBuffers;
	}
}

void FMetalTransitionData::EndResourceTransitions(FMetalCommandEncoder& CurrentEncoder, MTL::BarrierScope& OutBarrierScope) const
{
	if (!GSupportsEfficientAsyncCompute)
	{
		check(SrcPipelines == DstPipelines);
	}

	if (bHasAliasingInfo)
	{
		OutBarrierScope = MTL::BarrierScope(OutBarrierScope | MTL::BarrierScopeBuffers | MTL::BarrierScopeTextures);
	}

	for (const auto& Info : Infos)
	{
		if (nullptr == Info.Resource)
		{
			continue;
		}

		if (Info.AccessAfter == ERHIAccess::Discard)
		{
			if (EnumHasAnyFlags(Info.AccessBefore, ERHIAccess::UAVMask))
			{
				OutBarrierScope = MTL::BarrierScope(OutBarrierScope | GetComputeBarrierScopeForInfo(Info));
			}
			continue;
		}

		checkf(Info.AccessAfter != ERHIAccess::Unknown, TEXT("Transitioning a resource to an unknown state is not allowed."));

		// Skip UAV barrier only for non-aliased Discard -> UAV transitions (no prior producer/consumer dependency).
		// Preserve barriers for Unknown -> UAV in case a persistent resource had untracked prior writes.
		const bool bBeforeIsUAV = EnumHasAnyFlags(Info.AccessBefore, ERHIAccess::UAVMask);
		const bool bAfterIsUAV = EnumHasAnyFlags(Info.AccessAfter, ERHIAccess::UAVMask);
		const bool bNeedsUAVBarrier = bBeforeIsUAV || (bAfterIsUAV && (bHasAliasingInfo || Info.AccessBefore != ERHIAccess::Discard));
		if (bNeedsUAVBarrier)
		{
			OutBarrierScope = MTL::BarrierScope(OutBarrierScope | GetComputeBarrierScopeForInfo(Info));
		}
		
		switch (Info.Type)
		{
			case FRHITransitionInfo::EType::UAV:
			{
				FMetalUnorderedAccessView* UAV = ResourceCast(Info.UAV);
				
				if (UAV->IsTexture())
				{
					FMetalSurface* Surface = ResourceCast(UAV->GetTexture());
					if (Surface->Texture)
					{
						CurrentEncoder.TransitionResources(Surface->Texture.get());
						if (Surface->MSAATexture)
						{
							CurrentEncoder.TransitionResources(Surface->MSAATexture.get());
						}
					}
				}
				else
				{
					FMetalRHIBuffer* Buffer = ResourceCast(UAV->GetBuffer());
					CurrentEncoder.TransitionResources(Buffer->GetCurrentBuffer()->GetMTLBuffer());
				}
				break;
			}
			case FRHITransitionInfo::EType::Buffer:
			{
				auto Resource = ResourceCast(Info.Buffer);
				if (Resource->GetCurrentBufferOrNull())
				{
					CurrentEncoder.TransitionResources(Resource->GetCurrentBuffer()->GetMTLBuffer());
				}
				
				break;
			}
			case FRHITransitionInfo::EType::Texture:
			{
				FMetalSurface* Surface = GetMetalSurfaceFromRHITexture(Info.Texture);
				
				if ((Surface != nullptr) && Surface->Texture)
				{
					CurrentEncoder.TransitionResources(Surface->Texture.get());
					if (Surface->MSAATexture)
					{
						CurrentEncoder.TransitionResources(Surface->MSAATexture.get());
					}
				}
				break;
			}
			case FRHITransitionInfo::EType::BVH:
			{
				// TODO: Carl - Metal 4
				break;
			}
			default:
			{
				checkNoEntry();
				break;
			}
		}
	}
}

void FMetalRHICommandContext::RHIBeginTransitions(TArrayView<const FRHITransition*> Transitions)
{
	for (auto Transition : Transitions)
	{
		Transition->GetPrivateData<FMetalTransitionData>()->BeginResourceTransitions(*this);
	}
}

static TAutoConsoleVariable<int32> CVarMetalTransientAliasingBarrier(
	TEXT("r.Metal.TransientAliasingBarrier"),
	1,
	TEXT("Emit a GPU MTL::Event barrier on transient placement-heap aliasing transitions across encoders (required by Metal spec for MTLHeapTypePlacement aliasing)."),
	ECVF_RenderThreadSafe);

void FMetalRHICommandContext::RHIEndTransitions(TArrayView<const FRHITransition*> Transitions)
{
	for (auto Transition : Transitions)
	{
		Transition->GetPrivateData<FMetalTransitionData>()->WaitCrossPipelineSyncPoints(*this);
	}

	MTL::BarrierScope BarrierScope = MTL::BarrierScope(0);
	bool bHasAnyAliasing = false;
	
	for (auto Transition : Transitions)
	{
		const FMetalTransitionData* Data = Transition->GetPrivateData<FMetalTransitionData>();
		bHasAnyAliasing |= Data->HasAliasingInfo();
		Data->EndResourceTransitions(CurrentEncoder, BarrierScope);
	}
	
	if (bHasAnyAliasing
		&& CVarMetalTransientAliasingBarrier.GetValueOnAnyThread() != 0
		&& !bIsParallelContext
		&& !bWithinRenderPass
		&& CurrentEncoder.GetCommandBuffer() != nullptr
		&& CurrentEncoder.NumEncodedPasses() > 0)
	{
		// Metal MTLHeapTypePlacement requires an explicit GPU barrier (MTLEvent/MTLFence) across encoders
		// when aliasing different resources at overlapping heap offsets; compute memoryBarrier alone is a no-op
		// across Render<->Render, Render<->Compute, and Compute<->Render boundaries.
		if (CurrentEncoder.IsAnyCommandEncoderActive())
		{
			CurrentEncoder.EndEncoding();
			StateCache.ResetBindings();
		}
		CurrentEncoderFence = nullptr;
		if (!TransientAliasingEvent)
		{
			TransientAliasingEvent = NS::TransferPtr(Device.GetDevice()->newEvent());
		}
		if (TransientAliasingEvent)
		{
			const uint64 SyncVal = ++TransientAliasingEventValue;
			MTL::CommandBuffer* MTLCmdBuf = CurrentEncoder.GetCommandBuffer()->GetMTLCmdBuffer();
			MTLCmdBuf->encodeSignalEvent(TransientAliasingEvent.get(), SyncVal);
			MTLCmdBuf->encodeWait(TransientAliasingEvent.get(), SyncVal);
		}
	}
	else if (BarrierScope != MTL::BarrierScope(0))
	{
		InsertComputeMemoryBarrier(BarrierScope);
	}
}

void FMetalRHICommandContext::InsertComputeMemoryBarrier(MTL::BarrierScope Scope)
{
	if (CurrentEncoder.IsComputeCommandEncoderActive() && Scope != MTL::BarrierScope(0))
	{
		CurrentEncoder.GetComputeCommandEncoder()->memoryBarrier(Scope);
	}
}
