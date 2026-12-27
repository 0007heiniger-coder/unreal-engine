package com.callmesensei.ue59nano;

/**
 * Public JNI bridge API for Tier 1 Tree-Grown Scene Core (`libue59_scene_core.so`)
 * in standalone native Android APKs and drop-in UnrealNano.aar libraries.
 */
public final class SceneBridge {
    static {
        System.loadLibrary("ue59_scene_core");
        System.loadLibrary("ue59_scene_jni");
    }

    public interface EmbedListener {
        void onEmbedMessage(String target, String method, String payload);
    }

    public static native int nativeGetAbiVersion();
    public static native int nativeGetFeatureMask();
    public static native int nativeInit(int w, int h, int shadowRes, EmbedListener listener);
    public static native int nativeGetSessionGen();
    public static native void nativeResize(int w, int h);
    public static native void nativeRender(float dt);
    public static native void nativeContextLost();
    public static native void nativeDispose();
    public static native void nativeEmitMetrics();
    public static native void nativeSetBloom(float threshold, float intensity);
    public static native void nativeSetPlanarReflection(boolean enabled, float planeY, float strength, float r, float g, float b);
    public static native void nativeSetLodBias(float distScale, int forcedLod);
}
