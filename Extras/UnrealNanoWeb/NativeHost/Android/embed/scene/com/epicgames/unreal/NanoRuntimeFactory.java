// Copyright Call Me Sensei / Unreal Engine Fork Contributors.
// Unreal Engine components governed by LICENSE.txt.

package com.epicgames.unreal;

import android.content.Context;

import com.callmesensei.ue59nano.SceneBridge;

/**
 * Tier 1 general-purpose 3D Scene Core runtime adapter compiled into drop-in Scene UnrealNano .aar packages.
 */
final class NanoRuntimeFactory {
	static NanoRuntimeAdapter create() {
		return new SceneAdapter();
	}

	private static final class SceneAdapter implements NanoRuntimeAdapter {
		@Override
		public String getRuntimeKind() {
			return "scene";
		}

		@Override
		public int init(Context context, int width, int height, UnrealEmbedHost.MessageListener messageSink) {
			return SceneBridge.nativeInit(width, height, 512, (t, m, p) -> {
				if (messageSink != null) {
					messageSink.onMessage(t, m, p);
				}
			});
		}

		@Override
		public int getSessionGen() {
			return SceneBridge.nativeGetSessionGen();
		}

		@Override
		public void resize(int width, int height) {
			SceneBridge.nativeResize(width, height);
		}

		@Override
		public void renderFrame(float dt) {
			SceneBridge.nativeRender(dt);
		}

		@Override
		public void onContextLost() {
			SceneBridge.nativeContextLost();
		}

		@Override
		public void shutdownForSession(int sessionGen) {
			if (sessionGen <= 0 || sessionGen == SceneBridge.nativeGetSessionGen()) {
				SceneBridge.nativeDispose();
			}
		}

		@Override
		public void onDrag(float dx, float dy) {
			// Scene apps handle custom camera/input or listen via UnrealEmbedHost.MessageListener
		}

		@Override
		public void onZoom(float delta) {
		}

		@Override
		public void emitMetrics() {
			SceneBridge.nativeEmitMetrics();
		}

		@Override
		public void trimMemory() {
			System.gc();
		}

		@Override
		public int getFeatureMask() {
			return SceneBridge.nativeGetFeatureMask();
		}

		@Override
		public int getLoadedSideMask() {
			return 0;
		}

		@Override
		public boolean handleMessage(String target, String method, String payload) {
			String m = method != null ? method.trim() : "";
			String p = payload != null ? payload.trim() : "";
			if ("setBloom".equalsIgnoreCase(m)) {
				String[] parts = p.split("[,\\s]+");
				float thr = parts.length > 0 ? parseFloatSafe(parts[0], 0.85f) : 0.85f;
				float intensity = parts.length > 1 ? parseFloatSafe(parts[1], 0.25f) : 0.25f;
				SceneBridge.nativeSetBloom(thr, intensity);
				return true;
			}
			if ("setLodBias".equalsIgnoreCase(m)) {
				String[] parts = p.split("[,\\s]+");
				float scale = parts.length > 0 ? parseFloatSafe(parts[0], 1.0f) : 1.0f;
				int forced = parts.length > 1 ? parseIntSafe(parts[1], -1) : -1;
				SceneBridge.nativeSetLodBias(scale, forced);
				return true;
			}
			if ("emitMetrics".equalsIgnoreCase(m)) {
				SceneBridge.nativeEmitMetrics();
				return true;
			}
			return false;
		}

		private static int parseIntSafe(String s, int fallback) {
			try {
				return Integer.parseInt(s.replaceAll("[^0-9-]", ""));
			} catch (Throwable ignored) {
				return fallback;
			}
		}

		private static float parseFloatSafe(String s, float fallback) {
			try {
				return Float.parseFloat(s.replaceAll("[^0-9.eE+-]", ""));
			} catch (Throwable ignored) {
				return fallback;
			}
		}
	}
}
