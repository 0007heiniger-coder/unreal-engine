// Copyright Call Me Sensei / Unreal Engine Fork Contributors.
// Unreal Engine components governed by LICENSE.txt.

package com.epicgames.unreal;

import android.content.Context;

/**
 * Package-private adapter bridging Tier 1 Tree-Grown UnrealNano runtimes (pbr or scene)
 * to the drop-in Unreal-as-a-Library (UEAL) UnrealEmbedHost / UnrealEmbedView API.
 */
interface NanoRuntimeAdapter {
	String getRuntimeKind();
	int init(Context context, int width, int height, UnrealEmbedHost.MessageListener messageSink);
	int getSessionGen();
	void resize(int width, int height);
	void renderFrame(float dt);
	void onContextLost();
	void shutdownForSession(int sessionGen);
	void onDrag(float dx, float dy);
	void onZoom(float delta);
	void emitMetrics();
	void trimMemory();
	int getFeatureMask();
	int getLoadedSideMask();
	boolean handleMessage(String target, String method, String payload);
}
