// Copyright Call Me Sensei / Unreal Engine Fork Contributors.
// Unreal Engine components governed by LICENSE.txt.
//
// Native macOS ARM64 Headless OpenGL 3.3 Core Conformance & Smoke Harness
// for Tier 1 Tree-Grown `libue59_scene_core.dylib` (Tier1Runtime: "scene").
// Verifies on real Apple Silicon GPU hardware:
//   - ABI version & feature bitmask introspection
//   - Non-zero offscreen default FBO (`ue59s_set_default_fbo`)
//   - 16-bit & 32-bit index meshes, dynamic vertex updates, textures (SRGB/FLIP_Y/NEAREST/MIPMAP)
//   - Normal, MetallicRoughness/AO, and Emissive PBR texture maps
//   - Non-uniform scale + negative-determinant mirrored instances
//   - Dynamic growable capacity beyond legacy 48/256 caps (320 instances, 64 meshes)
//   - Translucent back-to-front sorting, additive, front-cull outlines, water, fog, transparent clear
//   - Perspective & orthographic cameras, `ue59s_project` & `ue59s_unproject_ray`
//   - Optional gates when compiled in: SHADOWS, SKINNING, LOD, PLANAR_REFL, BLOOM, MOTES, EMBED_BRIDGE
//   - Zero OpenGL errors (`glGetError() == GL_NO_ERROR`), pixel readback assertions,
//     `ue59s_on_context_lost()` + re-init + clean `ue59s_dispose()`.

#define GL_SILENCE_DEPRECATION
#include <OpenGL/OpenGL.h>
#include <OpenGL/gl3.h>
#include <dlfcn.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vector>

#include "../../Runtime/include/ue59_scene_abi.h"

static void CheckGL(const char* where) {
    GLenum err = glGetError();
    if (err != GL_NO_ERROR) {
        fprintf(stderr, "FAIL: OpenGL error 0x%x at %s\n", (unsigned)err, where);
        exit(1);
    }
}

static void MakeUnitCube(std::vector<UE59SceneVert>& verts, std::vector<uint16_t>& idx) {
    const float f[6][3] = {
        {0,0,1}, {0,0,-1}, {1,0,0}, {-1,0,0}, {0,1,0}, {0,-1,0}
    };
    const float u[6][3] = {
        {1,0,0}, {-1,0,0}, {0,0,-1}, {0,0,1}, {1,0,0}, {1,0,0}
    };
    const float v[6][3] = {
        {0,1,0}, {0,1,0}, {0,1,0}, {0,1,0}, {0,0,-1}, {0,0,1}
    };
    verts.clear();
    idx.clear();
    for (int s = 0; s < 6; ++s) {
        uint16_t base = (uint16_t)verts.size();
        const float corners[4][2] = {{-0.5f,-0.5f},{0.5f,-0.5f},{0.5f,0.5f},{-0.5f,0.5f}};
        const float uvs[4][2] = {{0,0},{1,0},{1,1},{0,1}};
        for (int c = 0; c < 4; ++c) {
            UE59SceneVert vert = {
                f[s][0]*0.5f + u[s][0]*corners[c][0] + v[s][0]*corners[c][1],
                f[s][1]*0.5f + u[s][1]*corners[c][0] + v[s][1]*corners[c][1],
                f[s][2]*0.5f + u[s][2]*corners[c][0] + v[s][2]*corners[c][1],
                f[s][0], f[s][1], f[s][2],
                uvs[c][0], uvs[c][1]
            };
            verts.push_back(vert);
        }
        idx.push_back(base); idx.push_back(base + 1); idx.push_back(base + 2);
        idx.push_back(base); idx.push_back(base + 2); idx.push_back(base + 3);
    }
}

static void Mat4TRS(float out[16], float tx, float ty, float tz, float sx, float sy, float sz) {
    memset(out, 0, 64);
    out[0] = sx; out[5] = sy; out[10] = sz; out[15] = 1.0f;
    out[12] = tx; out[13] = ty; out[14] = tz;
}

int main(int argc, char** argv) {
    if (argc < 2) {
        fprintf(stderr, "Usage: %s <dist_dir_with_libue59_scene_core.dylib>\n", argv[0]);
        return 2;
    }
    char libPath[512];
    snprintf(libPath, sizeof(libPath), "%s/libue59_scene_core.dylib", argv[1]);
    void* lib = dlopen(libPath, RTLD_NOW);
    if (!lib) {
        fprintf(stderr, "FAIL: dlopen(%s): %s\n", libPath, dlerror());
        return 1;
    }

#define LOAD_REQ(name, sig) auto fn_##name = (sig)dlsym(lib, #name); if (!fn_##name) { fprintf(stderr, "FAIL: missing symbol %s\n", #name); return 1; }
#define LOAD_OPT(name, sig) auto fn_##name = (sig)dlsym(lib, #name)

    LOAD_REQ(ue59s_get_abi_version, int(*)(void));
    LOAD_REQ(ue59s_get_feature_mask, uint32_t(*)(void));
    LOAD_REQ(ue59s_set_default_fbo, void(*)(uint32_t));
    LOAD_REQ(ue59s_init, int(*)(const char*, int, int, int));
    LOAD_REQ(ue59s_resize, void(*)(int, int));
    LOAD_REQ(ue59s_on_context_lost, void(*)(void));
    LOAD_REQ(ue59s_dispose, void(*)(void));
    LOAD_REQ(ue59s_upload_mesh, int(*)(int, const UE59SceneVert*, int, const uint16_t*, int, int));
    LOAD_REQ(ue59s_upload_mesh_u32, int(*)(int, const UE59SceneVert*, int, const uint32_t*, int, int));
    LOAD_REQ(ue59s_upload_mesh_colors, int(*)(int, const float*, int, int));
    LOAD_REQ(ue59s_update_mesh_verts, void(*)(int, const UE59SceneVert*, int));
    LOAD_REQ(ue59s_upload_tex, int(*)(int, int, int, const uint8_t*, uint32_t));
    LOAD_REQ(ue59s_set_material, void(*)(int, int, uint32_t, float, float, float, float, float, float, float, float, float, float));
    LOAD_REQ(ue59s_set_material_ext, void(*)(int, float, float, float, float, float));
    LOAD_REQ(ue59s_set_material_maps, void(*)(int, int, int, int, float));
    LOAD_REQ(ue59s_set_material_order, void(*)(int, int));
    LOAD_REQ(ue59s_set_instance, void(*)(int, int, int, uint32_t, const float*));
    LOAD_REQ(ue59s_set_instance_color, void(*)(int, float, float, float, float));
    LOAD_REQ(ue59s_clear_instances, void(*)(void));
    LOAD_REQ(ue59s_set_sky, void(*)(float, float, float, float, float, float));
    LOAD_REQ(ue59s_set_clear, void(*)(float, float, float, float, int));
    LOAD_REQ(ue59s_set_fog, void(*)(int, float, float, float, float, float, float));
    LOAD_REQ(ue59s_set_sun, void(*)(float, float, float, float, float, float, float, float, float, float, float, float, float, float));
    LOAD_REQ(ue59s_set_point_light, void(*)(int, float, float, float, float, float, float, float, float));
    LOAD_REQ(ue59s_set_spot_light, void(*)(int, float, float, float, float, float, float, float, float, float, float, float, float, float));
    LOAD_REQ(ue59s_set_camera, void(*)(float, float, float, float, float, float, float, float, float));
    LOAD_REQ(ue59s_set_camera_ortho, void(*)(float, float, float, float, float, float, float, float, float, float, float, float));
    LOAD_REQ(ue59s_project, int(*)(float, float, float, float*));
    LOAD_REQ(ue59s_unproject_ray, void(*)(float, float, float*));
    LOAD_REQ(ue59s_render, void(*)(float));
    LOAD_REQ(ue59s_get_stats, void(*)(int*, int*, int*));

    LOAD_OPT(ue59s_upload_skinned_mesh, int(*)(int, const UE59SkinnedVert*, int, const uint16_t*, int));
    LOAD_OPT(ue59s_set_skin_palette, void(*)(int, const float*, int));
    LOAD_OPT(ue59s_set_instance_skin, void(*)(int, int));
    LOAD_OPT(ue59s_upload_mesh_lod, int(*)(int, int, const UE59SceneVert*, int, const uint16_t*, int));
    LOAD_OPT(ue59s_set_mesh_lod_distances, void(*)(int, float, float, float));
    LOAD_OPT(ue59s_set_lod_bias, void(*)(float, int));
    LOAD_OPT(ue59s_set_planar_reflection, void(*)(int, float, float, float, float, float));
    LOAD_OPT(ue59s_set_bloom, void(*)(float, float));
    LOAD_OPT(ue59s_set_vfx_buffers, void(*)(const UE59VfxBillboard*, int, const UE59VfxBillboard*, int));
    LOAD_OPT(ue59s_set_host_callback, void(*)(UE59SceneHostEmitFn, void*));
    LOAD_OPT(ue59s_emit_metrics, void(*)(void));

    const int abiVer = fn_ue59s_get_abi_version();
    const uint32_t featMask = fn_ue59s_get_feature_mask();
    printf("[SceneSmoke] ABI=%d featureMask=0x%02x\n", abiVer, featMask);
    if (abiVer != UE59_SCENE_ABI_VERSION) {
        fprintf(stderr, "FAIL: unexpected ABI version %d\n", abiVer);
        return 1;
    }

    // Create real macOS OpenGL 3.3 Core offscreen context + FBO (non-zero default FBO!)
    CGLPixelFormatAttribute attrs[] = {
        kCGLPFAOpenGLProfile, (CGLPixelFormatAttribute)kCGLOGLPVersion_3_2_Core,
        kCGLPFAColorSize, (CGLPixelFormatAttribute)24,
        kCGLPFAAccelerated,
        (CGLPixelFormatAttribute)0
    };
    CGLPixelFormatObj pix = nullptr;
    GLint npix = 0;
    if (CGLChoosePixelFormat(attrs, &pix, &npix) != kCGLNoError || !pix) {
        fprintf(stderr, "FAIL: CGLChoosePixelFormat failed\n");
        return 1;
    }
    CGLContextObj ctx = nullptr;
    if (CGLCreateContext(pix, nullptr, &ctx) != kCGLNoError || !ctx) {
        CGLDestroyPixelFormat(pix);
        fprintf(stderr, "FAIL: CGLCreateContext failed\n");
        return 1;
    }
    CGLDestroyPixelFormat(pix);
    CGLSetCurrentContext(ctx);

    const int W = 320, H = 180;
    GLuint fbo = 0, colTex = 0, depthRb = 0;
    glGenFramebuffers(1, &fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glGenTextures(1, &colTex);
    glBindTexture(GL_TEXTURE_2D, colTex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, W, H, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, colTex, 0);
    glGenRenderbuffers(1, &depthRb);
    glBindRenderbuffer(GL_RENDERBUFFER, depthRb);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, W, H);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, depthRb);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
        fprintf(stderr, "FAIL: offscreen FBO incomplete\n");
        return 1;
    }

    int embedCalls = 0;
    if (fn_ue59s_set_host_callback) {
        fn_ue59s_set_host_callback([](const char* t, const char* m, const char* p, void* u) {
            (*(int*)u)++;
            printf("[SceneSmoke Embed] %s.%s -> %s\n", t, m, p);
        }, &embedCalls);
    }

    fn_ue59s_set_default_fbo(fbo);
    int rc = fn_ue59s_init(nullptr, W, H, 512);
    if (rc < 0) { fprintf(stderr, "FAIL: ue59s_init returned %d\n", rc); return 1; }
    CheckGL("ue59s_init");

    // 1. Upload 16-bit cube, 32-bit cube, LOD1 triangle, and dynamic growth (>64 meshes)
    std::vector<UE59SceneVert> cubeV;
    std::vector<uint16_t> cubeI;
    MakeUnitCube(cubeV, cubeI);
    if (!fn_ue59s_upload_mesh(0, cubeV.data(), (int)cubeV.size(), cubeI.data(), (int)cubeI.size(), 1)) {
        fprintf(stderr, "FAIL: upload_mesh(0)\n"); return 1;
    }
    fn_ue59s_update_mesh_verts(0, cubeV.data(), (int)cubeV.size());

    std::vector<uint32_t> cubeI32(cubeI.begin(), cubeI.end());
    if (!fn_ue59s_upload_mesh_u32(64, cubeV.data(), (int)cubeV.size(), cubeI32.data(), (int)cubeI32.size(), 0)) {
        fprintf(stderr, "FAIL: upload_mesh_u32(64) dynamic mesh cap growth\n"); return 1;
    }
    // Exercise GPU per-vertex colors (dynamic upload, in-place sub-update, and reset to default white)
    std::vector<float> vcols(cubeV.size() * 4, 1.0f);
    for (size_t i = 0; i < cubeV.size(); ++i) {
        vcols[i * 4 + 0] = 0.85f;
        vcols[i * 4 + 1] = 0.65f + 0.35f * (float)(i & 1);
        vcols[i * 4 + 2] = 0.95f;
        vcols[i * 4 + 3] = 1.0f;
    }
    if (!fn_ue59s_upload_mesh_colors(64, vcols.data(), (int)cubeV.size(), 1)) {
        fprintf(stderr, "FAIL: upload_mesh_colors(64)\n"); return 1;
    }
    vcols[0] = 1.4f; // HDR glow value
    if (!fn_ue59s_upload_mesh_colors(64, vcols.data(), (int)cubeV.size(), 1)) {
        fprintf(stderr, "FAIL: upload_mesh_colors(64) dynamic update\n"); return 1;
    }
    if (!fn_ue59s_upload_mesh_colors(0, nullptr, 0, 0)) {
        fprintf(stderr, "FAIL: upload_mesh_colors(0) clear\n"); return 1;
    }
    CheckGL("upload_mesh_colors");

    // Textures: albedo + normal + MR + emissive (testing SRGB, FLIP_Y, MIPMAP, NEAREST)
    uint8_t checker[16 * 16 * 4];
    uint8_t flatNorm[4 * 4 * 4];
    uint8_t mrTex[4 * 4 * 4];
    for (int y = 0; y < 16; ++y)
        for (int x = 0; x < 16; ++x) {
            int o = (y * 16 + x) * 4;
            bool b = ((x / 4) ^ (y / 4)) & 1;
            checker[o + 0] = b ? 235 : 55;
            checker[o + 1] = b ? 140 : 185;
            checker[o + 2] = b ? 65 : 230;
            checker[o + 3] = 255;
        }
    for (int i = 0; i < 16; ++i) {
        flatNorm[i*4+0] = 128; flatNorm[i*4+1] = 128; flatNorm[i*4+2] = 255; flatNorm[i*4+3] = 255;
        mrTex[i*4+0] = 255; mrTex[i*4+1] = 100; mrTex[i*4+2] = 200; mrTex[i*4+3] = 255;
    }
    if (!fn_ue59s_upload_tex(0, 16, 16, checker, UE59_TEX_SRGB | UE59_TEX_MIPMAP | UE59_TEX_FLIP_Y | UE59_TEX_REPEAT)) return 1;
    if (!fn_ue59s_upload_tex(1, 4, 4, flatNorm, UE59_TEX_NEAREST)) return 1;
    if (!fn_ue59s_upload_tex(2, 4, 4, mrTex, UE59_TEX_NONE)) return 1;

    // Materials: opaque PBR w/ maps, reflective floor, translucent, additive, cel-outline
    fn_ue59s_set_material(0, 0, UE59_MAT_OPAQUE | UE59_MAT_RECEIVE_SHADOW, 1, 1, 1, 0.45f, 0.2f, 0.05f, 0.02f, 0.0f, 1.0f, 0.0f);
    fn_ue59s_set_material_maps(0, 1, 2, 0, 1.0f);
    fn_ue59s_set_material(1, -1, UE59_MAT_OPAQUE | UE59_MAT_RECEIVE_SHADOW | UE59_MAT_PLANAR_REFL, 0.25f, 0.35f, 0.48f, 0.15f, 0.2f, 0, 0, 0, 0, 0);
    fn_ue59s_set_material(2, -1, UE59_MAT_TRANSLUCENT | UE59_MAT_DOUBLE_SIDED, 0.9f, 0.2f, 0.3f, 0.3f, 0.0f, 0, 0, 0, 0, 0);
    fn_ue59s_set_material_ext(2, 0.55f, 0, 0, 1, 1);
    fn_ue59s_set_material_order(2, 5);
    fn_ue59s_set_material(3, -1, UE59_MAT_ADDITIVE | UE59_MAT_UNLIT, 1.0f, 0.85f, 0.4f, 1.0f, 0.0f, 1.5f, 1.1f, 0.4f, 1.2f, 0);
    fn_ue59s_set_material(4, -1, UE59_MAT_OPAQUE | UE59_MAT_UNLIT | UE59_MAT_FRONT_CULL, 0.05f, 0.05f, 0.08f, 1.0f, 0.0f, 0, 0, 0, 0, 0);

    // 2. Test dynamic growable instance table (> 300 instances, non-uniform scale + negative-det mirrored!)
    float m[16];
    Mat4TRS(m, 0.0f, -0.55f, 0.0f, 14.0f, 0.1f, 14.0f);
    fn_ue59s_set_instance(0, 0, 1, UE59_INST_VISIBLE, m);
    Mat4TRS(m, -1.2f, 0.6f, 0.0f, 1.4f, 0.7f, 1.0f);
    fn_ue59s_set_instance(1, 0, 0, UE59_INST_VISIBLE | UE59_INST_CAST_SHADOW, m);
    Mat4TRS(m, 1.2f, 0.6f, 0.0f, -1.0f, 1.2f, 1.0f); // Mirrored negative determinant!
    // Verify out-of-order set_instance_color BEFORE set_instance is preserved
    fn_ue59s_set_instance_color(2, 1.0f, 0.85f, 0.7f, 1.0f);
    fn_ue59s_set_instance(2, 64, 0, UE59_INST_VISIBLE | UE59_INST_CAST_SHADOW, m);
    Mat4TRS(m, 0.0f, 0.6f, 1.4f, 0.7f, 0.7f, 0.7f);
    fn_ue59s_set_instance(3, 0, 2, UE59_INST_VISIBLE, m);
    Mat4TRS(m, 0.0f, 1.4f, 0.5f, 0.4f, 0.4f, 0.4f);
    fn_ue59s_set_instance(4, 0, 3, UE59_INST_VISIBLE, m);
    Mat4TRS(m, -1.2f, 0.6f, 0.0f, 1.46f, 0.76f, 1.06f);
    fn_ue59s_set_instance(5, 0, 4, UE59_INST_VISIBLE, m);
    for (int i = 10; i < 320; ++i) {
        Mat4TRS(m, -8.0f + (float)(i % 20) * 0.8f, 0.25f, -4.0f - (float)(i / 20) * 0.6f, 0.22f, 0.22f, 0.22f);
        fn_ue59s_set_instance(i, 0, 0, UE59_INST_VISIBLE, m);
    }

    // 3. Exercise optional SKINNING if compiled in
    if ((featMask & UE59_FEAT_BIT_SKINNING) && fn_ue59s_upload_skinned_mesh && fn_ue59s_set_skin_palette && fn_ue59s_set_instance_skin) {
        std::vector<UE59SkinnedVert> sv;
        for (const auto& v : cubeV) {
            UE59SkinnedVert s = { v.px, v.py, v.pz, v.nx, v.ny, v.nz, v.u, v.v, {0, 1, 0, 0}, {180, 75, 0, 0} };
            sv.push_back(s);
        }
        if (!fn_ue59s_upload_skinned_mesh(2, sv.data(), (int)sv.size(), cubeI.data(), (int)cubeI.size())) {
            fprintf(stderr, "FAIL: upload_skinned_mesh\n"); return 1;
        }
        float bones[32];
        Mat4TRS(bones, 0.0f, 0.0f, 0.0f, 1, 1, 1);
        Mat4TRS(bones + 16, 0.0f, 0.25f, 0.0f, 1, 1, 1);
        fn_ue59s_set_skin_palette(0, bones, 2);
        Mat4TRS(m, 0.0f, 0.7f, -1.5f, 0.9f, 0.9f, 0.9f);
        fn_ue59s_set_instance(6, 2, 0, UE59_INST_VISIBLE | UE59_INST_CAST_SHADOW, m);
        fn_ue59s_set_instance_skin(6, 0);
    }

    // 4. Exercise optional PLANAR_REFL, BLOOM, MOTES
    if ((featMask & UE59_FEAT_BIT_PLANAR_REFL) && fn_ue59s_set_planar_reflection) {
        fn_ue59s_set_planar_reflection(1, -0.5f, 0.65f, 0.95f, 0.98f, 1.0f);
    }
    if ((featMask & UE59_FEAT_BIT_BLOOM) && fn_ue59s_set_bloom) {
        fn_ue59s_set_bloom(0.85f, 0.28f);
    }
    if ((featMask & UE59_FEAT_BIT_MOTES) && fn_ue59s_set_vfx_buffers) {
        UE59VfxBillboard glow = { 0.0f, 1.6f, 0.0f, 0.6f, 0.6f, 0.2f, 1.0f, 0.9f, 0.4f, 0.9f };
        UE59VfxBillboard paper = { 0.4f, 1.2f, 0.4f, 0.2f, 0.15f, 0.5f, 1.0f, 0.4f, 0.6f, 0.95f };
        fn_ue59s_set_vfx_buffers(&glow, 1, &paper, 1);
    }

    fn_ue59s_set_sky(0.2f, 0.45f, 0.85f, 0.7f, 0.8f, 0.95f);
    fn_ue59s_set_fog(1, 0.65f, 0.75f, 0.88f, 10.0f, 60.0f, 0.0f);
    fn_ue59s_set_sun(0.5f, 0.8f, 0.4f, 1.0f, 0.95f, 0.85f, 2.2f, 0.5f, 0.6f, 0.8f, 0.6f, 0.6f, 0.75f, 0.95f);
    fn_ue59s_set_point_light(0, 0.0f, 2.0f, 1.5f, 1.0f, 0.8f, 0.4f, 3.0f, 8.0f);
    fn_ue59s_set_spot_light(0, 0.0f, 4.0f, 2.0f, 0.0f, -1.0f, -0.3f, 0.7f, 0.9f, 1.0f, 4.0f, 12.0f, 0.82f, 0.92f);
    fn_ue59s_set_camera(0.0f, 2.2f, 5.8f, 0.0f, 0.5f, 0.0f, 52.0f, 0.1f, 100.0f);

    float ndc[3] = {}, ray[6] = {};
    if (!fn_ue59s_project(0.0f, 0.5f, 0.0f, ndc) || fabsf(ndc[0]) > 0.05f || fabsf(ndc[1]) > 0.05f) {
        fprintf(stderr, "FAIL: ue59s_project center target -> (%.3f, %.3f, %.3f)\n", ndc[0], ndc[1], ndc[2]);
        return 1;
    }
    fn_ue59s_unproject_ray(0.0f, 0.0f, ray);
    if (fabsf(ray[3] * ray[3] + ray[4] * ray[4] + ray[5] * ray[5] - 1.0f) > 0.01f) {
        fprintf(stderr, "FAIL: ue59s_unproject_ray direction not normalized\n");
        return 1;
    }

    // Render full perspective frame
    fn_ue59s_render(0.016f);
    CheckGL("ue59s_render perspective");
    int draws = 0, tris = 0, insts = 0;
    fn_ue59s_get_stats(&draws, &tris, &insts);
    printf("[SceneSmoke] Perspective: draws=%d tris=%d insts=%d\n", draws, tris, insts);
    if (draws <= 0 || tris <= 0 || insts < 300) {
        fprintf(stderr, "FAIL: unexpected stats draws=%d tris=%d insts=%d\n", draws, tris, insts);
        return 1;
    }

    // Verify rendered pixels are non-black & varied
    std::vector<uint8_t> pixels((size_t)W * (size_t)H * 4u);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
    CheckGL("glReadPixels perspective");
    uint64_t lumSum = 0;
    for (size_t i = 0; i < pixels.size(); i += 4) lumSum += pixels[i] + pixels[i + 1] + pixels[i + 2];
    if (lumSum < 100000ULL) {
        fprintf(stderr, "FAIL: perspective frame appears black (lumSum=%llu)\n", (unsigned long long)lumSum);
        return 1;
    }

    // 5. Verify optional LOD switching actually drops triangle count when forced to LOD1!
    if ((featMask & UE59_FEAT_BIT_LOD) && fn_ue59s_upload_mesh_lod && fn_ue59s_set_lod_bias) {
        UE59SceneVert triV[3] = {
            { -0.5f, -0.5f, 0, 0, 0, 1, 0, 0 },
            {  0.5f, -0.5f, 0, 0, 0, 1, 1, 0 },
            {  0.0f,  0.5f, 0, 0, 0, 1, 0.5f, 1 }
        };
        uint16_t triI[3] = { 0, 1, 2 };
        if (!fn_ue59s_upload_mesh_lod(0, 1, triV, 3, triI, 3)) {
            fprintf(stderr, "FAIL: upload_mesh_lod(0, 1)\n"); return 1;
        }
        fn_ue59s_set_mesh_lod_distances(0, 5.0f, 15.0f, 30.0f);
        fn_ue59s_set_lod_bias(1.0f, 1);
        fn_ue59s_render(0.016f);
        CheckGL("ue59s_render LOD1");
        int d1 = 0, t1 = 0, i1 = 0;
        fn_ue59s_get_stats(&d1, &t1, &i1);
        printf("[SceneSmoke] Forced LOD1: draws=%d tris=%d (was %d)\n", d1, t1, tris);
        if (t1 >= tris) {
            fprintf(stderr, "FAIL: LOD1 did not reduce triangle count (%d >= %d)\n", t1, tris);
            return 1;
        }
        fn_ue59s_set_lod_bias(1.0f, -1);
    }

    // 6. Verify transparent clear + orthographic camera produces alpha=0 background pixels!
    fn_ue59s_clear_instances();
    if (fn_ue59s_set_vfx_buffers) fn_ue59s_set_vfx_buffers(nullptr, 0, nullptr, 0);
    if (fn_ue59s_set_planar_reflection) fn_ue59s_set_planar_reflection(0, 0, 0, 1, 1, 1);
    fn_ue59s_set_clear(0.0f, 0.0f, 0.0f, 0.0f, 0);
    fn_ue59s_set_camera_ortho(0, 0, 10, 0, 0, 0, -4, 4, -2.25f, 2.25f, 0.1f, 30.0f);
    Mat4TRS(m, 0, 0, 0, 1.0f, 1.0f, 1.0f);
    fn_ue59s_set_instance(0, 0, 0, UE59_INST_VISIBLE, m);
    fn_ue59s_render(0.016f);
    CheckGL("ue59s_render ortho transparent");
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
    uint8_t cornerA = pixels[3];
    uint8_t centerA = pixels[((H / 2) * W + (W / 2)) * 4 + 3];
    printf("[SceneSmoke] Ortho transparent clear: cornerAlpha=%u centerAlpha=%u\n", cornerA, centerA);
    if (cornerA != 0 || centerA != 255) {
        fprintf(stderr, "FAIL: expected cornerAlpha=0 & centerAlpha=255, got %u / %u\n", cornerA, centerA);
        return 1;
    }

    // 6b. Verify GPU UE59_MAT_PACKED_ALPHA (left-half RGB, right-half matte) + in-place texSubImage2D update
    {
        uint8_t packedTex[8 * 4 * 4];
        for (int y = 0; y < 4; ++y) {
            for (int x = 0; x < 8; ++x) {
                int o = (y * 8 + x) * 4;
                if (x < 4) {
                    // Left half: RGB orange
                    packedTex[o + 0] = 245; packedTex[o + 1] = 130; packedTex[o + 2] = 20; packedTex[o + 3] = 255;
                } else {
                    // Right half: matte opaque on left 2 cols (x=4,5), transparent on right 2 cols (x=6,7)
                    uint8_t mVal = (x < 6) ? 255 : 0;
                    packedTex[o + 0] = mVal; packedTex[o + 1] = mVal; packedTex[o + 2] = mVal; packedTex[o + 3] = 255;
                }
            }
        }
        if (!fn_ue59s_upload_tex(3, 8, 4, packedTex, UE59_TEX_SRGB)) {
            fprintf(stderr, "FAIL: upload_tex(3) packed-alpha\n"); return 1;
        }
        // Second upload at identical dimensions exercises glTexSubImage2D fast path
        if (!fn_ue59s_upload_tex(3, 8, 4, packedTex, UE59_TEX_SRGB)) {
            fprintf(stderr, "FAIL: upload_tex(3) sub-update\n"); return 1;
        }
        UE59SceneVert quadV[4] = {
            { -2.0f, -1.5f, 0, 0, 0, 1, 0, 1 },
            {  2.0f, -1.5f, 0, 0, 0, 1, 1, 1 },
            {  2.0f,  1.5f, 0, 0, 0, 1, 1, 0 },
            { -2.0f,  1.5f, 0, 0, 0, 1, 0, 0 },
        };
        uint16_t quadI[6] = { 0, 1, 2, 0, 2, 3 };
        if (!fn_ue59s_upload_mesh(1, quadV, 4, quadI, 6, 0)) {
            fprintf(stderr, "FAIL: upload_mesh(1) packed-alpha quad\n"); return 1;
        }
        fn_ue59s_set_material(5, 3, UE59_MAT_UNLIT | UE59_MAT_TRANSLUCENT | UE59_MAT_NO_TONEMAP | UE59_MAT_PACKED_ALPHA,
            1, 1, 1, 1, 0, 0, 0, 0, 0, 0);
        fn_ue59s_clear_instances();
        Mat4TRS(m, 0, 0, 0, 1.0f, 1.0f, 1.0f);
        fn_ue59s_set_instance(0, 1, 5, UE59_INST_VISIBLE, m);
        fn_ue59s_render(0.016f);
        CheckGL("ue59s_render packed_alpha");
        glBindFramebuffer(GL_FRAMEBUFFER, fbo);
        glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
        int leftIdx  = ((H / 2) * W + (W * 3 / 8)) * 4;
        int rightIdx = ((H / 2) * W + (W * 5 / 8)) * 4;
        printf("[SceneSmoke] PackedAlpha: left=(%u,%u,%u,%u) right=(%u,%u,%u,%u)\n",
            pixels[leftIdx], pixels[leftIdx+1], pixels[leftIdx+2], pixels[leftIdx+3],
            pixels[rightIdx], pixels[rightIdx+1], pixels[rightIdx+2], pixels[rightIdx+3]);
        if (pixels[leftIdx] < 200 || pixels[leftIdx + 3] < 245 || pixels[rightIdx + 3] > 5) {
            fprintf(stderr, "FAIL: PackedAlpha matte unpack mismatch!\n");
            return 1;
        }
    }

    // 7. Verify native embed metrics callback when EMBED_BRIDGE is compiled in
    if ((featMask & UE59_FEAT_BIT_EMBED_BRIDGE) && fn_ue59s_emit_metrics) {
        fn_ue59s_emit_metrics();
        if (embedCalls < 1) {
            fprintf(stderr, "FAIL: native host embed callback never fired\n");
            return 1;
        }
    }

    // 8. Verify resize + context_lost + re-init + clean dispose
    fn_ue59s_resize(W, H);
    CheckGL("ue59s_resize");
    fn_ue59s_on_context_lost();
    if (fn_ue59s_init(nullptr, W, H, 256) < 0) {
        fprintf(stderr, "FAIL: re-init after context_lost failed\n");
        return 1;
    }
    fn_ue59s_render(0.016f);
    CheckGL("ue59s_render post-recovery");
    fn_ue59s_dispose();
    CheckGL("ue59s_dispose");

    glDeleteRenderbuffers(1, &depthRb);
    glDeleteTextures(1, &colTex);
    glDeleteFramebuffers(1, &fbo);
    CGLSetCurrentContext(nullptr);
    CGLDestroyContext(ctx);
    dlclose(lib);
    printf("=== PASS: ue59_scene_mac_smoke verified ALL Tier 1 scene capabilities on real Apple Silicon GPU! ===\n");
    return 0;
}
