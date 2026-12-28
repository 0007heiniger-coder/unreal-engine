// Copyright Call Me Sensei / Unreal Engine Fork Contributors.
// Unreal Engine components governed by LICENSE.txt.
//
// UE 5.9 Cross-Platform Tree-Grown Scene Core ABI (ue59_scene_core.{wasm,so,dylib,a})
// Generic, game-agnostic Tier 1 UnrealNano 3D scene renderer with compile-time #ifdef UE59_FEAT_*
// Tree-Growing gates (shadows, bloom, planar reflections, instanced VFX billboards, embed telemetry,
// 80-bone GPU skeletal skinning, and multi-LOD mesh switching — 0 B when unused).

#pragma once

#include <stdint.h>

#define UE59_SCENE_ABI_VERSION 2

#if defined(__EMSCRIPTEN__)
#include <emscripten/emscripten.h>
#define UE59S_API EMSCRIPTEN_KEEPALIVE
#elif defined(_WIN32)
#define UE59S_API __declspec(dllexport)
#else
#define UE59S_API __attribute__((visibility("default")))
#endif

#ifdef __cplusplus
extern "C" {
#endif

// Active graphics backend returned by ue59s_get_backend()
enum UE59SceneBackend : int32_t
{
	UE59_BACKEND_NONE   = 0,
	UE59_BACKEND_WEBGL2 = 1, // WebGL2 (Web), GLES 3.0 (Android/iOS), OpenGL 3.3 Core (macOS)
	UE59_BACKEND_WEBGPU = 2, // WebGPU (Web default when available)
};

// Compiled-in feature mask returned by ue59s_get_feature_mask()
enum UE59SceneFeatureBits : uint32_t
{
	UE59_FEAT_BIT_SHADOWS      = 1u << 0,
	UE59_FEAT_BIT_BLOOM        = 1u << 1,
	UE59_FEAT_BIT_MOTES        = 1u << 2,
	UE59_FEAT_BIT_EMBED_BRIDGE = 1u << 3,
	UE59_FEAT_BIT_SKINNING     = 1u << 4,
	UE59_FEAT_BIT_PLANAR_REFL  = 1u << 5,
	UE59_FEAT_BIT_LOD          = 1u << 6,
};

// Texture upload flags
enum UE59TexFlags : uint32_t
{
	UE59_TEX_NONE       = 0,
	UE59_TEX_SRGB       = 1u << 0, // Decode sRGB -> Linear in shader
	UE59_TEX_REPEAT     = 1u << 1, // GL_REPEAT wrap (default: GL_CLAMP_TO_EDGE)
	UE59_TEX_MIPMAP     = 1u << 2, // Generate mipmaps + trilinear + max anisotropy
	UE59_TEX_FLIP_Y     = 1u << 3, // Flip texture rows vertically on upload
	UE59_TEX_NEAREST    = 1u << 4, // Nearest-neighbor filtering (pixel art / palette LUTs)
};

// Material flags
enum UE59MatFlags : uint32_t
{
	UE59_MAT_OPAQUE         = 0,
	UE59_MAT_ALPHA_CUTOUT   = 1u << 0,  // Double-sided alpha test discard
	UE59_MAT_TRANSLUCENT    = 1u << 1,  // Alpha-blended (drawn after opaque, back-to-front sorted)
	UE59_MAT_DOUBLE_SIDED   = 1u << 2,  // Disable backface culling
	UE59_MAT_RECEIVE_SHADOW = 1u << 3,  // Sample hardware PCF directional shadow map
	UE59_MAT_GROUND_LAWN    = 1u << 4,  // Stylized world-space procedural anime park grass shader
	UE59_MAT_UNLIT          = 1u << 5,  // Bypass scene lighting
	UE59_MAT_ADDITIVE       = 1u << 6,  // Additive glow blend (SRC_ALPHA, ONE; depth write off)
	UE59_MAT_NO_DEPTH_WRITE = 1u << 7,  // Disable depth buffer writes
	UE59_MAT_NO_TONEMAP     = 1u << 8,  // Bypass highlight knee & saturation boost (crisp UI/plaques)
	UE59_MAT_WATER          = 1u << 9,  // Stylized animated anime water surface (ripples + fresnel + caustics)
	UE59_MAT_FRONT_CULL     = 1u << 10, // Cull front faces (inverted-hull cel outlines)
	UE59_MAT_PLANAR_REFL    = 1u << 11, // Sample planar reflection FBO (active when UE59_FEAT_PLANAR_REFL=1)
	UE59_MAT_PACKED_ALPHA   = 1u << 12, // Side-by-side packed alpha (left half RGB, right half alpha matte)
};

// Instance flags
enum UE59InstFlags : uint32_t
{
	UE59_INST_VISIBLE     = 1u << 0,
	UE59_INST_CAST_SHADOW = 1u << 1,
};

// Native/cross-platform host embed telemetry callback (active when UE59_FEAT_EMBED_BRIDGE=1)
typedef void (*UE59SceneHostEmitFn)(const char* target, const char* method, const char* payloadJson, void* user);

#pragma pack(push, 1)

// Generic static/dynamic 3D vertex (32 bytes: pos3 + norm3 + uv2)
struct UE59SceneVert
{
	float px, py, pz;
	float nx, ny, nz;
	float u, v;
};

// Skinned 3D vertex (40 bytes: pos3 + norm3 + uv2 + u8 joints[4] + u8 norm weights[4])
// Active only when compiled with -DUE59_FEAT_SKINNING=1 (0 B when unused)
struct UE59SkinnedVert
{
	float px, py, pz;
	float nx, ny, nz;
	float u, v;
	uint8_t joints[4];
	uint8_t weights[4];
};

// Pooled instanced billboard particle record (40 bytes, written by NIAGARA_VFX side-module)
// Matches both additive glow sprites and alpha-blended paper/confetti/dust sprites.
struct UE59VfxBillboard
{
	float px, py, pz;
	float sizeX, sizeY;
	float angle;
	float r, g, b, a;
};

#pragma pack(pop)

// ABI & capability introspection
UE59S_API int      ue59s_get_abi_version(void);
UE59S_API uint32_t ue59s_get_feature_mask(void);
UE59S_API int      ue59s_get_backend(void);

// Core lifecycle & native FBO/context management
UE59S_API void ue59s_set_default_fbo(uint32_t fbo);
UE59S_API int  ue59s_init(const char* canvasSelector, int width, int height, int shadowRes);
UE59S_API void ue59s_resize(int width, int height);
UE59S_API void ue59s_on_context_lost(void);
UE59S_API void ue59s_dispose(void);

// Asset upload (meshes: 16-bit & 32-bit indices; textures: RGBA8 + DOM upload on Web)
UE59S_API int  ue59s_upload_mesh(int slot, const UE59SceneVert* verts, int vertCount,
                                 const uint16_t* indices, int indexCount, int dynamicVerts);
UE59S_API int  ue59s_upload_mesh_u32(int slot, const UE59SceneVert* verts, int vertCount,
                                     const uint32_t* indices, int indexCount, int dynamicVerts);
UE59S_API int  ue59s_upload_mesh_colors(int slot, const float* rgba, int vertCount, int dynamic);
UE59S_API void ue59s_update_mesh_verts(int slot, const UE59SceneVert* verts, int vertCount);
UE59S_API int  ue59s_upload_tex(int slot, int width, int height, const uint8_t* rgba, uint32_t flags);

// Optional skeletal skinning (gated by UE59_FEAT_SKINNING; 0 B when unused)
UE59S_API int  ue59s_upload_skinned_mesh(int slot, const UE59SkinnedVert* verts, int vertCount,
                                         const uint16_t* indices, int indexCount);
UE59S_API int  ue59s_upload_skinned_mesh_u32(int slot, const UE59SkinnedVert* verts, int vertCount,
                                             const uint32_t* indices, int indexCount);
UE59S_API void ue59s_set_skin_palette(int paletteSlot, const float* boneMat4ColMajor, int boneCount);
UE59S_API void ue59s_set_instance_skin(int id, int paletteSlot);

// Optional multi-LOD mesh switching (gated by UE59_FEAT_LOD; 0 B when unused)
UE59S_API int  ue59s_upload_mesh_lod(int slot, int lodLevel, const UE59SceneVert* verts, int vertCount,
                                     const uint16_t* indices, int indexCount);
UE59S_API int  ue59s_upload_mesh_lod_u32(int slot, int lodLevel, const UE59SceneVert* verts, int vertCount,
                                         const uint32_t* indices, int indexCount);
UE59S_API int  ue59s_upload_mesh_lod_colors(int slot, int lodLevel, const float* rgba, int vertCount, int dynamic);
UE59S_API int  ue59s_upload_skinned_mesh_lod(int slot, int lodLevel, const UE59SkinnedVert* verts, int vertCount,
                                             const uint16_t* indices, int indexCount);
UE59S_API void ue59s_set_mesh_lod_distances(int slot, float d1, float d2, float d3);
UE59S_API void ue59s_set_lod_bias(float distScale, int forcedLod);

// Material configuration (albedo + optional normal / metallic-roughness-AO / emissive PBR maps)
UE59S_API void ue59s_set_material(int slot, int texSlot, uint32_t flags,
                                  float baseR, float baseG, float baseB,
                                  float roughness, float metalness,
                                  float emissiveR, float emissiveG, float emissiveB,
                                  float emissiveIntensity, float alphaTest);
UE59S_API void ue59s_set_material_ext(int slot, float opacity,
                                      float uvOffU, float uvOffV,
                                      float uvScaleU, float uvScaleV);
UE59S_API void ue59s_set_material_maps(int slot, int normalTexSlot, int mrTexSlot,
                                       int emissiveTexSlot, float normalScale);
UE59S_API void ue59s_set_material_order(int slot, int renderOrder);

// Scene graph instances (column-major 4x4 world matrix; growable capacity)
UE59S_API void ue59s_set_instance(int id, int meshSlot, int matSlot, uint32_t flags, const float* mat4ColMajor);
UE59S_API void ue59s_set_instance_xform(int id, const float* mat4ColMajor);
UE59S_API void ue59s_set_instance_color(int id, float r, float g, float b, float a);
UE59S_API void ue59s_set_instance_visible(int id, int visible);
UE59S_API void ue59s_clear_instances(void);

// Sky dome, clear mode, fog & dual-layer crossfading panoramic backdrop
UE59S_API void ue59s_set_sky(float zenithR, float zenithG, float zenithB,
                             float horizonR, float horizonG, float horizonB);
UE59S_API void ue59s_set_clear(float r, float g, float b, float a, int drawSky);
UE59S_API void ue59s_set_fog(int enabled, float r, float g, float b,
                             float nearDist, float farDist, float expDensity);
UE59S_API void ue59s_set_backdrop(int texSlotA, int texSlotB, float blendB,
                                  float arcDeg, float radius, float horizonV);

// Optional planar reflections (gated by UE59_FEAT_PLANAR_REFL; 0 B when unused)
UE59S_API void ue59s_set_planar_reflection(int enabled, float planeY, float strength,
                                           float tintR, float tintG, float tintB);

// Optional bloom tuning (gated by UE59_FEAT_BLOOM; 0 B when unused)
UE59S_API void ue59s_set_bloom(float threshold, float intensity);

// Lighting (directional sun + hemisphere ambient + 8 point lights + 4 spot lights)
UE59S_API void ue59s_set_sun(float dirX, float dirY, float dirZ,
                             float sunR, float sunG, float sunB, float sunIntensity,
                             float ambR, float ambG, float ambB, float ambIntensity,
                             float skyR, float skyG, float skyB);
UE59S_API void ue59s_set_shadow_bounds(float targetX, float targetY, float targetZ,
                                       float halfExtent, float dist, float nearZ, float farZ);
UE59S_API void ue59s_set_point_light(int idx, float x, float y, float z,
                                     float r, float g, float b, float intensity, float range);
UE59S_API void ue59s_set_spot_light(int idx, float x, float y, float z,
                                    float dirX, float dirY, float dirZ,
                                    float r, float g, float b, float intensity,
                                    float range, float cosOuter, float cosInner);

// Camera (perspective or orthographic), world-to-NDC projection & NDC-to-world ray unprojection
UE59S_API void ue59s_set_camera(float eyeX, float eyeY, float eyeZ,
                                float tgtX, float tgtY, float tgtZ,
                                float fovYDeg, float nearZ, float farZ);
UE59S_API void ue59s_set_camera_up(float upX, float upY, float upZ);
UE59S_API void ue59s_set_camera_view_offset(float ndcShiftX, float ndcShiftY);
UE59S_API void ue59s_set_camera_ortho(float eyeX, float eyeY, float eyeZ,
                                      float tgtX, float tgtY, float tgtZ,
                                      float left, float right, float bottom, float top,
                                      float nearZ, float farZ);
UE59S_API int  ue59s_project(float wx, float wy, float wz, float* outNdcXyz);
UE59S_API void ue59s_unproject_ray(float ndcX, float ndcY, float* outOriginAndDir6);

// Optional NIAGARA_VFX instanced billboard particles (gated by UE59_FEAT_MOTES)
UE59S_API void ue59s_set_vfx_buffers(const UE59VfxBillboard* glowPtr, int glowCount,
                                     const UE59VfxBillboard* paperPtr, int paperCount);

// Frame render & cross-platform telemetry
UE59S_API void ue59s_render(float dtSeconds);
UE59S_API void ue59s_get_stats(int* outDrawCalls, int* outTriangles, int* outInstances);
UE59S_API void ue59s_set_host_callback(UE59SceneHostEmitFn cb, void* user);
UE59S_API void ue59s_emit_metrics(void);

#ifdef __cplusplus
}
#endif
