// Copyright Call Me Sensei / Unreal Engine Fork Contributors.
// Unreal Engine components governed by LICENSE.txt.

package com.epicgames.unreal;

import android.content.Context;
import android.content.res.AssetManager;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.util.Log;

import com.callmesensei.ue59nano.NanoBridge;

import java.io.InputStream;
import java.nio.ByteBuffer;

/**
 * Tier 1 PBR runtime adapter compiled into drop-in PBR UnrealNano .aar packages.
 */
final class NanoRuntimeFactory {
	private static final String TAG = "UE59_NANO_EMBED";

	static NanoRuntimeAdapter create() {
		return new PbrAdapter();
	}

	private static final class PbrAdapter implements NanoRuntimeAdapter {
		private int currentAnim = 0;

		@Override
		public String getRuntimeKind() {
			return "pbr";
		}

		@Override
		public int init(Context context, int width, int height, UnrealEmbedHost.MessageListener messageSink) {
			int rc = NanoBridge.nativeInit(width, height, (t, m, p) -> {
				if (messageSink != null) {
					messageSink.onMessage(t, m, p);
				}
			});
			if (rc >= 0 && context != null) {
				loadBundledAssetsIfPresent(context.getAssets());
			}
			return rc;
		}

		private static void uploadTexIfPresent(AssetManager am, int slot, String path) {
			try (InputStream is = am.open(path)) {
				BitmapFactory.Options opts = new BitmapFactory.Options();
				opts.inPreferredConfig = Bitmap.Config.ARGB_8888;
				opts.inPremultiplied = false;
				Bitmap bmp = BitmapFactory.decodeStream(is, null, opts);
				if (bmp == null) {
					return;
				}
				int w = bmp.getWidth();
				int h = bmp.getHeight();
				ByteBuffer bb = ByteBuffer.allocate(w * h * 4);
				bmp.copyPixelsToBuffer(bb);
				bmp.recycle();
				NanoBridge.nativeUploadTexRgba(slot, w, h, bb.array());
			} catch (Throwable ignored) {
			}
		}

		private static void loadBundledAssetsIfPresent(AssetManager am) {
			if (am == null) {
				return;
			}
			try {
				NanoBridge.nativeLoadAssetMeshLod(am, 0, 0, "assets/quinn.ue59mesh");
				NanoBridge.nativeLoadAssetMeshLod(am, 0, 1, "assets/quinn_lod1.ue59mesh");
				NanoBridge.nativeLoadAssetMeshLod(am, 0, 2, "assets/quinn_lod2.ue59mesh");
				NanoBridge.nativeLoadAssetMeshLod(am, 1, 0, "assets/manny.ue59mesh");
				NanoBridge.nativeLoadAssetMeshLod(am, 1, 1, "assets/manny_lod1.ue59mesh");
				NanoBridge.nativeLoadAssetMeshLod(am, 1, 2, "assets/manny_lod2.ue59mesh");
				NanoBridge.nativeLoadAssetAnim(am, 0, "assets/idle.ue59anim");
				NanoBridge.nativeLoadAssetAnim(am, 1, "assets/attack.ue59anim");
				NanoBridge.nativeLoadAssetAnim(am, 2, "assets/jog.ue59anim");
				String[] texNames = new String[] {
					"assets/quinn_01_d.webp", "assets/quinn_01_n.webp", "assets/quinn_01_mra.webp",
					"assets/quinn_02_d.webp", "assets/quinn_02_n.webp", "assets/quinn_02_mra.webp",
					"assets/manny_01_d.webp", "assets/manny_01_n.webp", "assets/manny_01_mra.webp",
					"assets/manny_02_d.webp", "assets/manny_02_n.webp", "assets/manny_02_mra.webp",
				};
				for (int i = 0; i < texNames.length; ++i) {
					uploadTexIfPresent(am, i, texNames[i]);
				}
			} catch (Throwable e) {
				Log.w(TAG, "Optional bundled PBR assets load skipped: " + e.getMessage());
			}
		}

		@Override
		public int getSessionGen() {
			return NanoBridge.nativeGetSessionGen();
		}

		@Override
		public void resize(int width, int height) {
			NanoBridge.nativeResize(width, height);
		}

		@Override
		public void renderFrame(float dt) {
			NanoBridge.nativeFrame(dt);
		}

		@Override
		public void onContextLost() {
			NanoBridge.nativeContextLost();
		}

		@Override
		public void shutdownForSession(int sessionGen) {
			NanoBridge.nativeShutdownForSession(sessionGen);
		}

		@Override
		public void onDrag(float dx, float dy) {
			NanoBridge.nativeDrag(dx, dy, 0);
		}

		@Override
		public void onZoom(float delta) {
			NanoBridge.nativeSetZoom(delta);
		}

		@Override
		public void emitMetrics() {
			NanoBridge.nativeEmitMetrics();
		}

		@Override
		public void trimMemory() {
			System.gc();
		}

		@Override
		public int getFeatureMask() {
			return 0;
		}

		@Override
		public int getLoadedSideMask() {
			return NanoBridge.nativeGetLoadedSideMask();
		}

		@Override
		public boolean handleMessage(String target, String method, String payload) {
			String m = method != null ? method.trim() : "";
			String p = payload != null ? payload.trim() : "";
			if ("setPreset".equalsIgnoreCase(m)) {
				NanoBridge.nativeSetPreset(parseIntSafe(p, 0));
				return true;
			}
			if ("setWetness".equalsIgnoreCase(m)) {
				NanoBridge.nativeSetWetness(parseFloatSafe(p, 0.5f));
				return true;
			}
			if ("setZoom".equalsIgnoreCase(m)) {
				NanoBridge.nativeSetZoom(parseFloatSafe(p, 0.0f));
				return true;
			}
			if ("setLodBias".equalsIgnoreCase(m)) {
				NanoBridge.nativeSetLodBias(parseIntSafe(p, 0));
				return true;
			}
			if ("setAnim".equalsIgnoreCase(m) || "setAnims".equalsIgnoreCase(m)) {
				int idx = currentAnim;
				String lower = p.toLowerCase();
				if (lower.contains("idle")) {
					idx = 0;
				} else if (lower.contains("attack") || lower.contains("wave") || lower.contains("jump")) {
					idx = 1;
				} else if (lower.contains("jog") || lower.contains("run") || lower.contains("walk")) {
					idx = 2;
				} else {
					idx = parseIntSafe(p, currentAnim);
				}
				currentAnim = Math.max(0, Math.min(2, idx));
				NanoBridge.nativeSetAnims(currentAnim, currentAnim);
				return true;
			}
			if ("emitMetrics".equalsIgnoreCase(m)) {
				NanoBridge.nativeEmitMetrics();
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
