// Copyright Epic Games, Inc. All Rights Reserved.
// Use of this file is governed by the Unreal Engine End User License Agreement in LICENSE.txt (https://www.unrealengine.com/eula), unless a custom license from Epic governs your use.

/*==============================================================================
	MetalTransitionData.h: Metal RHI Resource Transition Definitions.
==============================================================================*/

#pragma once

#include "RHITransition.h"
#include "MetalFence.h"
#include "MetalSubmission.h"

//------------------------------------------------------------------------------

#pragma mark - Metal RHI Resource Transition Info Array Type Definition -


typedef TArray<FRHITransitionInfo, TInlineAllocator<4> > FMetalTransitionInfoArray;


//------------------------------------------------------------------------------

#pragma mark - Metal RHI Resource Transition Data Class -

class FMetalCommandEncoder;
class FMetalRHICommandContext;
class FMetalTransitionData
{
public:
	explicit FMetalTransitionData(ERHIPipeline                         InSrcPipelines,
								  ERHIPipeline                         InDstPipelines,
								  ERHITransitionCreateFlags            InCreateFlags,
								  TArrayView<const FRHITransitionInfo> InInfos,
								  TArrayView<const FRHITransientAliasingInfo> InAliasingInfos = {});

	// The default destructor is sufficient.
	~FMetalTransitionData() = default;

	// Disallow default, copy and move constructors.
	FMetalTransitionData()                             = delete;
	FMetalTransitionData(const FMetalTransitionData&)  = delete;
	FMetalTransitionData(const FMetalTransitionData&&) = delete;

	// Begin resource transitions (signals cross-pipeline sync points when needed).
	void BeginResourceTransitions(FMetalRHICommandContext& Context) const;

	// Wait on cross-pipeline sync points before ending transitions on the destination pipeline.
	void WaitCrossPipelineSyncPoints(FMetalRHICommandContext& Context) const;

	// End resource transitions.
	void EndResourceTransitions(FMetalCommandEncoder& CurrentEncoder, MTL::BarrierScope& OutBarrierScope) const;

	bool HasAliasingInfo() const { return bHasAliasingInfo; }

private:
	ERHIPipeline              SrcPipelines   = ERHIPipeline::Num;
	ERHIPipeline              DstPipelines   = ERHIPipeline::Num;
	ERHITransitionCreateFlags CreateFlags    = ERHITransitionCreateFlags::None;
	bool                      bCrossPipeline   = false;
	bool                      bHasAliasingInfo = false;
	bool                      bHasSyncPoints   = false;
	TRHIPipelineArray<FMetalSyncPointRef> SyncPoints;
	FMetalTransitionInfoArray Infos            = {};
	TRefCountPtr<FMetalFence> Fence          = nullptr;
};
