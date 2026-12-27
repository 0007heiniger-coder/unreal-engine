// Copyright Call Me Sensei / Unreal Engine Fork Contributors.
// Unreal Engine components governed by LICENSE.txt.
//
// Pure-Native Android ARM64 JNI Bridge for Tier 1 Tree-Grown Scene Core (`libue59_scene_core.so`).
// ZERO WebView, ZERO libc++_shared.so, 16 KB page aligned, thread/null/exception-safe JNI.

#include <android/log.h>
#include <dlfcn.h>
#include <jni.h>
#include <stdint.h>
#include <stdlib.h>

#include "../../Runtime/include/ue59_scene_abi.h"

namespace {
using FnSetHostCb = void (*)(UE59SceneHostEmitFn, void*);
using FnEmitMetrics = void (*)(void);
using FnSetBloom = void (*)(float, float);
using FnSetPlanarRefl = void (*)(int, float, float, float, float, float);
using FnSetLodBias = void (*)(float, int);

FnSetHostCb gSetHostCb = nullptr;
FnEmitMetrics gEmitMetrics = nullptr;
FnSetBloom gSetBloom = nullptr;
FnSetPlanarRefl gSetPlanarRefl = nullptr;
FnSetLodBias gSetLodBias = nullptr;
JavaVM* gVm = nullptr;
jobject gListener = nullptr;
jmethodID gOnMsgMethod = nullptr;
int gSessionGen = 0;

void ResolveOptionalSymbols() {
    void* coreHandle = dlopen("libue59_scene_core.so", RTLD_NOLOAD);
    void* lookup = coreHandle ? coreHandle : RTLD_DEFAULT;
    gSetHostCb = (FnSetHostCb)dlsym(lookup, "ue59s_set_host_callback");
    gEmitMetrics = (FnEmitMetrics)dlsym(lookup, "ue59s_emit_metrics");
    gSetBloom = (FnSetBloom)dlsym(lookup, "ue59s_set_bloom");
    gSetPlanarRefl = (FnSetPlanarRefl)dlsym(lookup, "ue59s_set_planar_reflection");
    gSetLodBias = (FnSetLodBias)dlsym(lookup, "ue59s_set_lod_bias");
    if (coreHandle) dlclose(coreHandle);
    if (gSetHostCb) {
        gSetHostCb([](const char* t, const char* m, const char* p, void*) {
            if (!gVm || !gListener || !gOnMsgMethod) return;
            JNIEnv* env = nullptr;
            if (gVm->GetEnv((void**)&env, JNI_VERSION_1_6) != JNI_OK || !env) return;
            jstring jt = env->NewStringUTF(t ? t : "");
            jstring jm = env->NewStringUTF(m ? m : "");
            jstring jp = env->NewStringUTF(p ? p : "");
            if (jt && jm && jp) {
                env->CallVoidMethod(gListener, gOnMsgMethod, jt, jm, jp);
                if (env->ExceptionCheck()) env->ExceptionClear();
            }
            if (jt) env->DeleteLocalRef(jt);
            if (jm) env->DeleteLocalRef(jm);
            if (jp) env->DeleteLocalRef(jp);
        }, nullptr);
    }
}
} // namespace

extern "C" {

JNIEXPORT jint JNICALL JNI_OnLoad(JavaVM* vm, void*) {
    gVm = vm;
    return JNI_VERSION_1_6;
}

JNIEXPORT jint JNICALL Java_com_callmesensei_ue59nano_SceneBridge_nativeGetAbiVersion(JNIEnv*, jclass) {
    return ue59s_get_abi_version();
}

JNIEXPORT jint JNICALL Java_com_callmesensei_ue59nano_SceneBridge_nativeGetFeatureMask(JNIEnv*, jclass) {
    return (jint)ue59s_get_feature_mask();
}

JNIEXPORT jint JNICALL Java_com_callmesensei_ue59nano_SceneBridge_nativeInit(
    JNIEnv* env, jclass, jint w, jint h, jint shadowRes, jobject listener) {
    if (gListener) { env->DeleteGlobalRef(gListener); gListener = nullptr; gOnMsgMethod = nullptr; }
    if (listener) {
        gListener = env->NewGlobalRef(listener);
        jclass cls = env->GetObjectClass(listener);
        gOnMsgMethod = cls ? env->GetMethodID(cls, "onEmbedMessage", "(Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;)V") : nullptr;
        if (env->ExceptionCheck()) { env->ExceptionClear(); gOnMsgMethod = nullptr; }
    }
    ++gSessionGen;
    ResolveOptionalSymbols();
    return ue59s_init(nullptr, (int)w, (int)h, (int)shadowRes);
}

JNIEXPORT jint JNICALL Java_com_callmesensei_ue59nano_SceneBridge_nativeGetSessionGen(JNIEnv*, jclass) {
    return gSessionGen;
}

JNIEXPORT void JNICALL Java_com_callmesensei_ue59nano_SceneBridge_nativeResize(JNIEnv*, jclass, jint w, jint h) {
    ue59s_resize((int)w, (int)h);
}

JNIEXPORT void JNICALL Java_com_callmesensei_ue59nano_SceneBridge_nativeRender(JNIEnv*, jclass, jfloat dt) {
    ue59s_render((float)dt);
}

JNIEXPORT void JNICALL Java_com_callmesensei_ue59nano_SceneBridge_nativeContextLost(JNIEnv*, jclass) {
    ue59s_on_context_lost();
}

JNIEXPORT void JNICALL Java_com_callmesensei_ue59nano_SceneBridge_nativeDispose(JNIEnv* env, jclass) {
    ue59s_dispose();
    if (gListener) { env->DeleteGlobalRef(gListener); gListener = nullptr; gOnMsgMethod = nullptr; }
}

JNIEXPORT void JNICALL Java_com_callmesensei_ue59nano_SceneBridge_nativeEmitMetrics(JNIEnv*, jclass) {
    if (gEmitMetrics) gEmitMetrics();
}

JNIEXPORT void JNICALL Java_com_callmesensei_ue59nano_SceneBridge_nativeSetBloom(JNIEnv*, jclass, jfloat threshold, jfloat intensity) {
    if (gSetBloom) gSetBloom((float)threshold, (float)intensity);
}

JNIEXPORT void JNICALL Java_com_callmesensei_ue59nano_SceneBridge_nativeSetPlanarReflection(
    JNIEnv*, jclass, jboolean enabled, jfloat planeY, jfloat strength, jfloat r, jfloat g, jfloat b) {
    if (gSetPlanarRefl) gSetPlanarRefl(enabled ? 1 : 0, (float)planeY, (float)strength, (float)r, (float)g, (float)b);
}

JNIEXPORT void JNICALL Java_com_callmesensei_ue59nano_SceneBridge_nativeSetLodBias(JNIEnv*, jclass, jfloat distScale, jint forcedLod) {
    if (gSetLodBias) gSetLodBias((float)distScale, (int)forcedLod);
}

} // extern "C"
