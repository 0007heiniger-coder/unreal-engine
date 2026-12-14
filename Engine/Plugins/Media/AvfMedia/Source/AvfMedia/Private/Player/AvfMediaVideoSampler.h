// Copyright Epic Games, Inc. All Rights Reserved.
// Use of this file is governed by the Unreal Engine End User License Agreement in LICENSE.txt (https://www.unrealengine.com/eula), unless a custom license from Epic governs your use.

#pragma once

#include "HAL/CriticalSection.h"
#include "Templates/SharedPointer.h"

#include "IMediaTextureSample.h"

#if WITH_ENGINE
#include "RHI.h"
#endif

#if PLATFORM_MAC
#include "Mac/MacSystemIncludes.h"
#endif

#import <AVFoundation/AVFoundation.h>

class FAvfMediaTextureSamplePool;
class FMediaSamples;


/**
 * Creates samples from video frames.
 */
class DLLEXPORT FAvfMediaVideoSampler
{
public:

	/** Default constructor. */
	FAvfMediaVideoSampler(FMediaSamples& InSamples);

	/** Virtual destructor. */
	virtual ~FAvfMediaVideoSampler();

public:

	/**
	 * Set the video output object to be sampled.
	 *
	 * This method must be called on the render thread.
	 *
	 * @param Output The output object.
	 */
	void SetOutput(AVPlayerItemVideoOutput* Output, float InFrameRate, bool bFullRange = false);

	/** Tick the video sampler (on the render thread). */
	void Tick();

	void ProcessFrame(CVPixelBufferRef Frame, FTimespan SampleTime, FTimespan SampleDuration);

	void Reset();
	
protected:

	virtual void ProcessOutputSample(const TSharedRef<IMediaTextureSample, ESPMode::ThreadSafe>& Sample);
private:

	/** Mutex to ensure thread-safe access */
	FCriticalSection CriticalSection;

	/** The track's video output handle */
	AVPlayerItemVideoOutput* Output;

	/** The media sample queue. */
	FMediaSamples& Samples;

	/** Video sample object pool. */
	FAvfMediaTextureSamplePool* VideoSamplePool;

	/** Current Video cached decode information */
	float FrameDuration;
	FMatrix const* ColorTransform;

#if WITH_ENGINE

	/** The Metal texture cache for unbuffered texture uploads. */
	CVMetalTextureCacheRef MetalTextureCache;

	/** Ring buffer of reusable YCbCr->BGRA conversion render targets to avoid per-frame Metal texture allocation churn. */
	static constexpr int32 PlanarOutputRingSize = 4;
	TRefCountPtr<FRHITexture> PlanarOutputRing[PlanarOutputRingSize];
	FIntPoint PlanarOutputRingDim = FIntPoint::ZeroValue;
	int32 PlanarOutputRingIndex = 0;

	/** Reusable fullscreen quad vertex buffer for planar YCbCr->BGRA conversion. */
	FBufferRHIRef PlanarVertexBuffer;

#endif
};
