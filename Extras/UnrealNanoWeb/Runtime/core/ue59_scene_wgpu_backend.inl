// Copyright Call Me Sensei / Unreal Engine Fork Contributors.
// Unreal Engine components governed by LICENSE.txt.
//
// WebGPU Backend & WGSL Shaders for UE 5.9 Tier 1 Tree-Grown Scene Core (`ue59_scene_core.wasm`).
// Included into `ue59_scene_core.cpp` ONLY when compiled for Emscripten with UE59_WEB_BACKEND_WGPU=1.
// Shares 100% of math, dynamic POD tables, camera, project/unproject, sorting, batching, LOD,
// skinning palette packing, VFX queues, and telemetry with the WebGL2/GLES3 backend.

#if defined(__EMSCRIPTEN__) && UE59_WEB_BACKEND_WGPU

extern "C"
{
	extern int  ue59w_init(int width, int height, int shadowRes, int featMask);
	extern int  ue59w_attach_canvas(const char* canvasSelector);
	extern int  ue59w_is_lost(void);
	extern int  ue59w_set_shaders(const char* skyWgsl, const char* bdWgsl,
	                              const char* sceneWgsl, const char* sceneSkinWgsl,
	                              const char* shadowWgsl, const char* shadowSkinWgsl,
	                              const char* vfxWgsl,
	                              const char* bloomDownWgsl, const char* bloomUpWgsl, const char* compWgsl);
	extern void ue59w_resize(int width, int height);
	extern void ue59w_dispose(int contextLost);
	extern int  ue59w_create_buffer(int usageBits, const void* dataPtr, int byteLen);
	extern void ue59w_update_buffer(int handle, int dstOff, const void* dataPtr, int byteLen);
	extern void ue59w_destroy_buffer(int handle);
	extern int  ue59w_upload_tex(int handle, int width, int height, const uint8_t* rgbaPtr, uint32_t flags);
	extern int  ue59w_upload_tex_dom(int handle, int width, int height, uint32_t flags);
	extern int  ue59w_begin_frame(int maxUniformBytes, int maxInstMatBytes, int maxInstColBytes, int maxVfxBytes, int* outW, int* outH);
	extern void ue59w_begin_pass(int passKind, int subIdx, float cr, float cg, float cb, float ca);
	extern void ue59w_end_pass(void);
	extern void ue59w_draw_sky(int uOff, int isRefl);
	extern void ue59w_draw_backdrop(int uOff, int vboId, int iboId, int indexCount, int texAId, int texBId, int isRefl);
	extern void ue59w_draw_shadow_batch(int uOff, int skinOff, int vboId, int iboId, int indexCount, int isU32,
	                                    int instBaseByte, int instCount, int texId, int pipeFlags);
	extern void ue59w_draw_scene_batch(int frameOff, int matOff, int skinOff, int vboId, int colorVboId, int iboId,
	                                   int indexCount, int isU32, int instMatBaseByte, int instColBaseByte,
	                                   int instCount, int texAlb, int texNorm, int texMr, int texEm, int pipeKey);
	extern void ue59w_draw_vfx(int uOff, int instByteOff, int instCount, int additive);
	extern void ue59w_draw_post(int kind, int uOff, int srcKind, int srcIdx, int bloomIdx);
	extern void ue59w_end_frame(const void* uPtr, int uBytes, const void* mPtr, int mBytes,
	                            const void* cPtr, int cBytes, const void* vPtr, int vBytes);
}

namespace
{
	// ---- WGSL Shaders (compile-time #if UE59_FEAT_* Tree-Growing: unused shaders = 0 B!) ----

	// 1. Sky Dome Gradient
	static const char* kWgpuSkyWGSL =
		"struct SkyU {\n"
		"  camFwd_tan: vec4f,\n"
		"  camRight_asp: vec4f,\n"
		"  camUp_pad: vec4f,\n"
		"  zenith_pad: vec4f,\n"
		"  horizon_pad: vec4f,\n"
		"};\n"
		"@group(0) @binding(0) var<uniform> u: SkyU;\n"
		"struct VOut { @builtin(position) pos: vec4f, @location(0) ndc: vec2f };\n"
		"@vertex fn vs_main(@builtin(vertex_index) vi: u32) -> VOut {\n"
		"  var p = vec2f(-1.0, -1.0);\n"
		"  if (vi == 1u) { p = vec2f(3.0, -1.0); }\n"
		"  else if (vi == 2u) { p = vec2f(-1.0, 3.0); }\n"
		"  var o: VOut;\n"
		"  o.pos = vec4f(p, 0.9999, 1.0);\n"
		"  o.ndc = p;\n"
		"  return o;\n"
		"}\n"
		"@fragment fn fs_main(i: VOut) -> @location(0) vec4f {\n"
		"  let dir = normalize(u.camFwd_tan.xyz + i.ndc.x * u.camRight_asp.w * u.camFwd_tan.w * u.camRight_asp.xyz + i.ndc.y * u.camFwd_tan.w * u.camUp_pad.xyz);\n"
		"  let h = smoothstep(0.0, 0.6, dir.y);\n"
		"  var col = mix(u.horizon_pad.xyz, u.zenith_pad.xyz, h);\n"
#if UE59_FEAT_BLOOM
		"  col = col * (col * (col * 0.305306011 + 0.682171111) + 0.012522878);\n"
		"  return vec4f(max(col, vec3f(0.0)), 1.0);\n"
#else
		"  let d = (fract(sin(dot(i.pos.xy, vec2f(12.9898, 78.233))) * 43758.5453) - 0.5) / 255.0;\n"
		"  return vec4f(clamp(col + vec3f(d), vec3f(0.0), vec3f(1.0)), 1.0);\n"
#endif
		"}\n";

	// 2. Dual-Layer Crossfading Panoramic Backdrop Cylinder
	static const char* kWgpuBackdropWGSL =
		"struct BdU {\n"
		"  viewProj: mat4x4f,\n"
		"  camPos_blendB: vec4f,\n"
		"  hasB_pad: vec4f,\n"
		"};\n"
		"@group(0) @binding(0) var<uniform> u: BdU;\n"
		"@group(0) @binding(1) var u_texA: texture_2d<f32>;\n"
		"@group(0) @binding(2) var u_sampA: sampler;\n"
		"@group(0) @binding(3) var u_texB: texture_2d<f32>;\n"
		"@group(0) @binding(4) var u_sampB: sampler;\n"
		"struct VOut { @builtin(position) pos: vec4f, @location(0) uv: vec2f };\n"
		"@vertex fn vs_main(@location(0) a_pos: vec3f, @location(2) a_uv: vec2f) -> VOut {\n"
		"  var clip = u.viewProj * vec4f(a_pos + u.camPos_blendB.xyz, 1.0);\n"
		"  clip.z = (clip.z + clip.w) * 0.5;\n"
		"  var o: VOut;\n"
		"  o.pos = clip;\n"
		"  o.uv = a_uv;\n"
		"  return o;\n"
		"}\n"
		"@fragment fn fs_main(i: VOut) -> @location(0) vec4f {\n"
		"  var col = textureSample(u_texA, u_sampA, i.uv).rgb;\n"
		"  let colB = textureSample(u_texB, u_sampB, i.uv).rgb;\n"
		"  if (u.hasB_pad.x > 0.5 && u.camPos_blendB.w > 0.001) {\n"
		"    col = mix(col, colB, u.camPos_blendB.w);\n"
		"  }\n"
#if UE59_FEAT_BLOOM
		"  col = col * (col * (col * 0.305306011 + 0.682171111) + 0.012522878);\n"
#endif
		"  let alpha = smoothstep(0.0, 0.12, i.uv.y);\n"
		"  return vec4f(col, alpha);\n"
		"}\n";

	// 3. Hardware PCF Shadow Pass (Rigid + Optional Skinned)
#if UE59_FEAT_SHADOWS
	static const char* kWgpuShadowWGSL =
		"struct ShU { lightVP: mat4x4f, params: vec4f };\n"
		"@group(0) @binding(0) var<uniform> u: ShU;\n"
		"@group(0) @binding(1) var u_albedo: texture_2d<f32>;\n"
		"@group(0) @binding(2) var u_samp: sampler;\n"
		"struct VOut { @builtin(position) pos: vec4f, @location(0) uv: vec2f };\n"
		"@vertex fn vs_main(\n"
		"  @location(0) a_pos: vec3f, @location(2) a_uv: vec2f,\n"
		"  @location(3) a_m0: vec4f, @location(4) a_m1: vec4f, @location(5) a_m2: vec4f, @location(6) a_m3: vec4f\n"
		") -> VOut {\n"
		"  let M = mat4x4f(a_m0, a_m1, a_m2, a_m3);\n"
		"  var clip = u.lightVP * (M * vec4f(a_pos, 1.0));\n"
		"  clip.z = (clip.z + clip.w) * 0.5;\n"
		"  var o: VOut; o.pos = clip; o.uv = a_uv; return o;\n"
		"}\n"
		"@fragment fn fs_main(i: VOut) {\n"
		"  let a = textureSample(u_albedo, u_samp, i.uv).a;\n"
		"  if (u.params.x > 0.0 && a < u.params.x) { discard; }\n"
		"}\n";

#if UE59_FEAT_SKINNING
	static const char* kWgpuShadowSkinWGSL =
		"struct ShU { lightVP: mat4x4f, params: vec4f };\n"
		"struct SkinU { bones: array<vec4f, 240> };\n"
		"@group(0) @binding(0) var<uniform> u: ShU;\n"
		"@group(0) @binding(1) var u_albedo: texture_2d<f32>;\n"
		"@group(0) @binding(2) var u_samp: sampler;\n"
		"@group(1) @binding(0) var<uniform> u_skin: SkinU;\n"
		"struct VOut { @builtin(position) pos: vec4f, @location(0) uv: vec2f };\n"
		"@vertex fn vs_main(\n"
		"  @location(0) a_pos: vec3f, @location(2) a_uv: vec2f,\n"
		"  @location(3) a_m0: vec4f, @location(4) a_m1: vec4f, @location(5) a_m2: vec4f, @location(6) a_m3: vec4f,\n"
		"  @location(8) a_joints: vec4u, @location(9) a_weights: vec4f\n"
		") -> VOut {\n"
		"  var w = a_weights;\n"
		"  let wsum = w.x + w.y + w.z + w.w;\n"
		"  w = select(vec4f(1.0, 0.0, 0.0, 0.0), w / wsum, wsum > 1e-4);\n"
		"  let j0 = min(a_joints.x, 79u) * 3u;\n"
		"  let j1 = min(a_joints.y, 79u) * 3u;\n"
		"  let j2 = min(a_joints.z, 79u) * 3u;\n"
		"  let j3 = min(a_joints.w, 79u) * 3u;\n"
		"  let r0 = w.x * u_skin.bones[j0]      + w.y * u_skin.bones[j1]      + w.z * u_skin.bones[j2]      + w.w * u_skin.bones[j3];\n"
		"  let r1 = w.x * u_skin.bones[j0 + 1u] + w.y * u_skin.bones[j1 + 1u] + w.z * u_skin.bones[j2 + 1u] + w.w * u_skin.bones[j3 + 1u];\n"
		"  let r2 = w.x * u_skin.bones[j0 + 2u] + w.y * u_skin.bones[j1 + 2u] + w.z * u_skin.bones[j2 + 2u] + w.w * u_skin.bones[j3 + 2u];\n"
		"  let p = vec4f(a_pos, 1.0);\n"
		"  let sp = vec3f(dot(r0, p), dot(r1, p), dot(r2, p));\n"
		"  let M = mat4x4f(a_m0, a_m1, a_m2, a_m3);\n"
		"  var clip = u.lightVP * (M * vec4f(sp, 1.0));\n"
		"  clip.z = (clip.z + clip.w) * 0.5;\n"
		"  var o: VOut; o.pos = clip; o.uv = a_uv; return o;\n"
		"}\n"
		"@fragment fn fs_main(i: VOut) {\n"
		"  let a = textureSample(u_albedo, u_samp, i.uv).a;\n"
		"  if (u.params.x > 0.0 && a < u.params.x) { discard; }\n"
		"}\n";
#endif
#endif

	// 4. Stylized Outdoor Anime PBR / ToonLab-Grade Surface Shader (Shared Fragment + Rigid/Skinned VS)
#define UE59_WGPU_SCENE_HEADER \
		"struct FrameU {\n" \
		"  viewProj: mat4x4f,\n" \
		"  lightVP: mat4x4f,\n" \
		"  camPos_time: vec4f,\n" \
		"  sunDir_shadowTexel: vec4f,\n" \
		"  sunColor_sunInt: vec4f,\n" \
		"  ambColor_ambInt: vec4f,\n" \
		"  skyColor_pad: vec4f,\n" \
		"  fogColorMode: vec4f,\n" \
		"  fogParams: vec4f,\n" \
		"  clipPlane: vec4f,\n" \
		"  reflParams: vec4f,\n" \
		"  reflTint: vec4f,\n" \
		"  ptPosRange: array<vec4f, 8>,\n" \
		"  ptColInt: array<vec4f, 8>,\n" \
		"  spPosRange: array<vec4f, 4>,\n" \
		"  spDirCosO: array<vec4f, 4>,\n" \
		"  spColInt: array<vec4f, 4>,\n" \
		"  spCosI: vec4f,\n" \
		"};\n" \
		"struct MatU {\n" \
		"  baseColor: vec4f,\n" \
		"  uvXform: vec4f,\n" \
		"  emissiveColor_int: vec4f,\n" \
		"  pbrParams: vec4f,\n" \
		"  flags0: vec4u,\n" \
		"  mapFlags: vec4u,\n" \
		"};\n" \
		"@group(0) @binding(0) var<uniform> u_frame: FrameU;\n"

#if UE59_FEAT_SHADOWS
#define UE59_WGPU_SCENE_SHADOW_BIND \
		"@group(0) @binding(1) var u_shadowMap: texture_depth_2d;\n" \
		"@group(0) @binding(2) var u_shadowSamp: sampler_comparison;\n"
#define UE59_WGPU_SCENE_VOUT_LIGHT "  @location(4) lightPos: vec4f,\n"
#define UE59_WGPU_SCENE_VS_LIGHT   "  o.lightPos = u_frame.lightVP * vec4f(wp.xyz + o.worldNorm * 0.025, 1.0);\n"
#else
#define UE59_WGPU_SCENE_SHADOW_BIND ""
#define UE59_WGPU_SCENE_VOUT_LIGHT ""
#define UE59_WGPU_SCENE_VS_LIGHT ""
#endif

#if UE59_FEAT_PLANAR_REFL
#define UE59_WGPU_SCENE_REFL_BIND \
		"@group(0) @binding(3) var u_reflTex: texture_2d<f32>;\n" \
		"@group(0) @binding(4) var u_reflSamp: sampler;\n"
#else
#define UE59_WGPU_SCENE_REFL_BIND ""
#endif

#define UE59_WGPU_SCENE_MAT_BIND \
		"@group(1) @binding(0) var<uniform> u_mat: MatU;\n" \
		"@group(1) @binding(1) var u_albedo: texture_2d<f32>;\n" \
		"@group(1) @binding(2) var u_albedoSamp: sampler;\n" \
		"@group(1) @binding(3) var u_normalMap: texture_2d<f32>;\n" \
		"@group(1) @binding(4) var u_normalSamp: sampler;\n" \
		"@group(1) @binding(5) var u_mrMap: texture_2d<f32>;\n" \
		"@group(1) @binding(6) var u_mrSamp: sampler;\n" \
		"@group(1) @binding(7) var u_emissiveMap: texture_2d<f32>;\n" \
		"@group(1) @binding(8) var u_emissiveSamp: sampler;\n" \
		"struct VOut {\n" \
		"  @builtin(position) pos: vec4f,\n" \
		"  @location(0) worldPos: vec3f,\n" \
		"  @location(1) worldNorm: vec3f,\n" \
		"  @location(2) uv: vec2f,\n" \
		"  @location(3) instColor: vec4f,\n" \
		UE59_WGPU_SCENE_VOUT_LIGHT \
		"};\n"

	static const char* kWgpuSceneFSBody =
		"fn safeNorm(v: vec3f, fb: vec3f) -> vec3f {\n"
		"  let d = dot(v, v);\n"
		"  return select(fb, v * inverseSqrt(d), d > 1e-10);\n"
		"}\n"
		"fn srgbToLinear(c: vec3f) -> vec3f {\n"
		"  return c * (c * (c * 0.305306011 + 0.682171111) + 0.012522878);\n"
		"}\n"
		"fn linearToSrgb(c: vec3f) -> vec3f {\n"
		"  return pow(max(c, vec3f(0.0)), vec3f(1.0 / 2.2));\n"
		"}\n"
		"fn hash21(pIn: vec2f) -> f32 {\n"
		"  var p = fract(pIn * vec2f(123.34, 456.21));\n"
		"  p = p + dot(p, p + 45.32);\n"
		"  return fract(p.x * p.y);\n"
		"}\n"
		"fn vnoise(p: vec2f) -> f32 {\n"
		"  let i = floor(p);\n"
		"  var f = fract(p);\n"
		"  f = f * f * (3.0 - 2.0 * f);\n"
		"  let a = hash21(i);\n"
		"  let b = hash21(i + vec2f(1.0, 0.0));\n"
		"  let c = hash21(i + vec2f(0.0, 1.0));\n"
		"  let d = hash21(i + vec2f(1.0, 1.0));\n"
		"  return mix(mix(a, b, f.x), mix(c, d, f.x), f.y);\n"
		"}\n"
		"fn fbm2(p: vec2f) -> f32 {\n"
		"  var v = 0.55 * vnoise(p);\n"
		"  v = v + 0.30 * vnoise(p * 2.13 + vec2f(17.1, 9.2));\n"
		"  v = v + 0.15 * vnoise(p * 4.61 + vec2f(3.7, 29.4));\n"
		"  return v;\n"
		"}\n"
#if UE59_FEAT_SHADOWS
		"fn sampleSunShadow(lp: vec4f, fragXY: vec2f) -> f32 {\n"
		"  let invW = 1.0 / max(abs(lp.w), 1e-6);\n"
		"  let sx = lp.x * invW * 0.5 + 0.5;\n"
		"  let sy = 0.5 - lp.y * invW * 0.5;\n"
		"  let sz = lp.z * invW * 0.5 + 0.5;\n"
		"  let inB = (lp.w > 0.0) && (sx > 0.002) && (sx < 0.998) && (sy > 0.002) && (sy < 0.998) && (sz < 1.0);\n"
		"  let z = clamp(sz - 0.0005, 0.0, 1.0);\n"
		"  let ang = fract(52.9829189 * fract(dot(fragXY, vec2f(0.06711056, 0.00583715)))) * 6.2831853;\n"
		"  let ca = cos(ang); let sa = sin(ang);\n"
		"  let r = u_frame.sunDir_shadowTexel.w * 1.85;\n"
		"  var kP = array<vec2f, 8>(\n"
		"    vec2f(-0.613, 0.617), vec2f(0.170, -0.040),\n"
		"    vec2f(-0.299, 0.791), vec2f(0.645,  0.532),\n"
		"    vec2f(-0.818, -0.130), vec2f(0.366, -0.715),\n"
		"    vec2f(-0.275, -0.627), vec2f(0.854, -0.178)\n"
		"  );\n"
		"  var sum: f32 = 0.0;\n"
		"  for (var k: u32 = 0u; k < 8u; k = k + 1u) {\n"
		"    let p = kP[k];\n"
		"    let o = vec2f(ca * p.x - sa * p.y, sa * p.x + ca * p.y) * r;\n"
		"    sum = sum + textureSampleCompare(u_shadowMap, u_shadowSamp, vec2f(sx, sy) + o, z);\n"
		"  }\n"
		"  return select(1.0, sum * 0.125, inB);\n"
		"}\n"
#endif
		"@fragment fn fs_main(i: VOut, @builtin(front_facing) isFront: bool) -> @location(0) vec4f {\n"
#if UE59_FEAT_PLANAR_REFL
		"  if (u_frame.clipPlane.w != 0.0 || dot(u_frame.clipPlane.xyz, u_frame.clipPlane.xyz) > 0.0) {\n"
		"    if (dot(i.worldPos, u_frame.clipPlane.xyz) + u_frame.clipPlane.w < 0.0) { discard; }\n"
		"  }\n"
#endif
		"  let mf = u_mat.flags0.x;\n"
		"  let hasTex = u_mat.flags0.y != 0u;\n"
		"  let texSrgb = u_mat.flags0.z != 0u;\n"
		"  let isAlphaCutout = (mf & 1u) != 0u;\n"
		"  let isTranslucent = (mf & 2u) != 0u;\n"
		"  let isDoubleSided = (mf & 4u) != 0u;\n"
		"  let recvShadow    = (mf & 8u) != 0u;\n"
		"  let isGroundLawn  = (mf & 16u) != 0u;\n"
		"  let isUnlit       = (mf & 32u) != 0u;\n"
		"  let isAdditive    = (mf & 64u) != 0u;\n"
		"  let noTonemap     = (mf & 256u) != 0u;\n"
		"  let isWater       = (mf & 512u) != 0u;\n"
		"  let isPlanarRefl  = (mf & 2048u) != 0u;\n"
		"  let isPackedAlpha = (mf & 4096u) != 0u;\n"
		"  let uv = i.uv * u_mat.uvXform.zw + u_mat.uvXform.xy;\n"
		"  var texel = vec4f(1.0);\n"
		"  if (hasTex) {\n"
		"    if (isPackedAlpha) {\n"
		"      let tsz = textureDimensions(u_albedo, 0);\n"
		"      let hx = 1.0 / max(f32(tsz.x), 2.0);\n"
		"      let cx = clamp(uv.x, hx, 1.0 - hx) * 0.5;\n"
		"      let pRgb = textureSample(u_albedo, u_albedoSamp, vec2f(cx, uv.y)).rgb;\n"
		"      let pMatte = textureSample(u_albedo, u_albedoSamp, vec2f(cx + 0.5, uv.y)).r;\n"
		"      texel = vec4f(pRgb, smoothstep(0.06, 0.94, pMatte));\n"
		"    } else {\n"
		"      texel = textureSample(u_albedo, u_albedoSamp, uv);\n"
		"    }\n"
		"  }\n"
		"  let rawAlpha = texel.a * u_mat.baseColor.a * i.instColor.a;\n"
		"  if (isAlphaCutout && rawAlpha < u_mat.pbrParams.z) { discard; }\n"
		"  let outAlpha = select(1.0, clamp(rawAlpha, 0.0, 1.0), isTranslucent || isAdditive);\n"
		"  var albedo = select(texel.rgb, srgbToLinear(texel.rgb), hasTex && texSrgb);\n"
		"  albedo = albedo * (u_mat.baseColor.rgb * i.instColor.rgb);\n"
		"  let camPos = u_frame.camPos_time.xyz;\n"
		"  if (isGroundLawn) {\n"
		"    let macroN = fbm2(i.worldPos.xz * 0.14);\n"
		"    let midN   = fbm2(i.worldPos.xz * 0.72 + vec2f(4.3, 1.9));\n"
		"    let blade  = vnoise(i.worldPos.xz * 6.5);\n"
		"    let grassCool = vec3f(0.085, 0.165, 0.082);\n"
		"    let grassWarm = vec3f(0.155, 0.255, 0.105);\n"
		"    let grassTip  = vec3f(0.225, 0.315, 0.130);\n"
		"    var g = mix(grassCool, grassWarm, smoothstep(0.22, 0.78, macroN * 0.7 + midN * 0.3));\n"
		"    g = mix(g, grassTip, smoothstep(0.58, 0.92, blade) * 0.38);\n"
		"    let dist = length(i.worldPos.xz - camPos.xz);\n"
		"    let distFade = smoothstep(22.0, 68.0, dist);\n"
		"    albedo = mix(g, mix(grassCool, grassWarm, 0.45), distFade * 0.55);\n"
		"  }\n"
		"  var emissiveTerm = u_mat.emissiveColor_int.rgb * u_mat.emissiveColor_int.w;\n"
		"  if (u_mat.mapFlags.z != 0u) {\n"
		"    var emTex = textureSample(u_emissiveMap, u_emissiveSamp, uv).rgb;\n"
		"    if (u_mat.mapFlags.w != 0u) { emTex = srgbToLinear(emTex); }\n"
		"    emissiveTerm = emissiveTerm * emTex;\n"
		"  }\n"
		"  if (isUnlit) {\n"
		"    var outC = albedo + emissiveTerm;\n"
		"    if (u_frame.fogColorMode.w > 0.5 && !noTonemap) {\n"
		"      let fd = length(camPos - i.worldPos);\n"
		"      let ff = select(1.0 - exp(-(fd * u_frame.fogParams.z) * (fd * u_frame.fogParams.z)),\n"
		"        clamp((fd - u_frame.fogParams.x) / max(u_frame.fogParams.y - u_frame.fogParams.x, 0.001), 0.0, 1.0),\n"
		"        u_frame.fogColorMode.w < 1.5);\n"
		"      outC = select(mix(outC, u_frame.fogColorMode.rgb, ff), outC * (1.0 - ff), isAdditive);\n"
		"    }\n"
#if UE59_FEAT_BLOOM
		"    if (noTonemap && !texSrgb) { outC = srgbToLinear(clamp(outC, vec3f(0.0), vec3f(1.0))); }\n"
		"    return vec4f(max(outC, vec3f(0.0)), outAlpha);\n"
#else
		"    return vec4f(select(linearToSrgb(outC), clamp(outC, vec3f(0.0), vec3f(1.0)), noTonemap && !texSrgb), outAlpha);\n"
#endif
		"  }\n"
		"  var N = safeNorm(i.worldNorm, vec3f(0.0, 1.0, 0.0));\n"
		"  if ((isDoubleSided || isAlphaCutout || isTranslucent || isAdditive) && !isFront) { N = -N; }\n"
		"  if (u_mat.mapFlags.x != 0u) {\n"
		"    var mapN = textureSample(u_normalMap, u_normalSamp, uv).xyz * 2.0 - 1.0;\n"
		"    mapN = vec3f(mapN.xy * u_mat.pbrParams.w, mapN.z);\n"
		"    let dp1 = dpdx(i.worldPos);\n"
		"    let dp2 = -dpdy(i.worldPos);\n"
		"    let duv1 = dpdx(uv);\n"
		"    let duv2 = -dpdy(uv);\n"
		"    let dp2perp = cross(dp2, N);\n"
		"    let dp1perp = cross(N, dp1);\n"
		"    let T = dp2perp * duv1.x + dp1perp * duv2.x;\n"
		"    let B = dp2perp * duv1.y + dp1perp * duv2.y;\n"
		"    let invmax = max(dot(T, T), dot(B, B));\n"
		"    if (invmax > 1e-10) {\n"
		"      let s = inverseSqrt(invmax);\n"
		"      N = safeNorm(mat3x3f(T * s, B * s, N) * mapN, N);\n"
		"    }\n"
		"  }\n"
		"  let V = safeNorm(camPos - i.worldPos, vec3f(0.0, 0.0, 1.0));\n"
		"  let L = safeNorm(u_frame.sunDir_shadowTexel.xyz, vec3f(0.0, 1.0, 0.0));\n"
		"  let sunCol = u_frame.sunColor_sunInt.rgb;\n"
		"  let sunInt = u_frame.sunColor_sunInt.w;\n"
		"  let ambCol = u_frame.ambColor_ambInt.rgb;\n"
		"  let ambInt = u_frame.ambColor_ambInt.w;\n"
		"  let skyCol = u_frame.skyColor_pad.rgb;\n"
		"  if (isWater) {\n"
		"    let t = u_frame.camPos_time.w;\n"
		"    let wp1 = i.worldPos.xz * 1.45 + vec2f(t * 0.32, t * 0.18);\n"
		"    let wp2 = i.worldPos.xz * 2.35 - vec2f(t * 0.24, -t * 0.28);\n"
		"    let h0 = fbm2(wp1); let h1 = fbm2(wp2);\n"
		"    let caustic = smoothstep(0.60, 0.88, (h0 + h1) * 0.58);\n"
		"    N = safeNorm(N + vec3f((h0 - 0.5) * 0.26, 0.0, (h1 - 0.5) * 0.26), vec3f(0.0, 1.0, 0.0));\n"
		"    let fres = pow(max(1.0 - max(dot(N, V), 0.0), 0.0), 3.0);\n"
		"    albedo = mix(albedo, mix(albedo * 1.35, skyCol, 0.55), fres * 0.55);\n"
		"    albedo = albedo + sunCol * caustic * 0.14;\n"
		"  }\n"
		"  let H = safeNorm(V + L, N);\n"
		"  let NdotL = dot(N, L);\n"
		"  let NdotV = max(dot(N, V), 0.001);\n"
		"  let NdotH = max(dot(N, H), 0.0);\n"
		"  var shadow: f32 = 1.0;\n"
#if UE59_FEAT_SHADOWS
		"  if (recvShadow) {\n"
		"    let rawSh = sampleSunShadow(i.lightPos, i.pos.xy);\n"
		"    shadow = mix(1.0, rawSh, 0.78);\n"
		"  }\n"
#endif
		"  var rough = clamp(u_mat.pbrParams.x, 0.08, 1.0);\n"
		"  var metal = clamp(u_mat.pbrParams.y, 0.0, 1.0);\n"
		"  var ao: f32 = 1.0;\n"
		"  if (u_mat.mapFlags.y != 0u) {\n"
		"    let mr = textureSample(u_mrMap, u_mrSamp, uv).rgb;\n"
		"    ao = clamp(mr.r, 0.0, 1.0);\n"
		"    rough = clamp(rough * mr.g, 0.08, 1.0);\n"
		"    metal = clamp(metal * mr.b, 0.0, 1.0);\n"
		"  }\n"
		"  let wrapDiffuse = clamp((NdotL + 0.12) / 1.12, 0.0, 1.0);\n"
		"  let litTerm = smoothstep(0.0, 0.18, wrapDiffuse) * (0.28 + 0.72 * max(NdotL, 0.0));\n"
		"  let directMask = litTerm * shadow;\n"
		"  let a = rough * rough; let a2 = a * a;\n"
		"  let dDen = (NdotH * NdotH) * (a2 - 1.0) + 1.0;\n"
		"  let specD = a2 / (3.14159265 * dDen * dDen + 1e-4);\n"
		"  let F0 = mix(vec3f(0.04), albedo, metal);\n"
		"  let F = F0 + (vec3f(1.0) - F0) * pow(max(1.0 - max(dot(H, V), 0.0), 0.0), 5.0);\n"
		"  let spec = (specD * 0.25) * F * max(NdotL, 0.0) * shadow * sunCol * (sunInt * 0.42);\n"
		"  let diffAlbedo = albedo * (1.0 - metal * 0.75);\n"
		"  let directSun = diffAlbedo * sunCol * (sunInt * 0.48) * directMask;\n"
		"  let hemi = N.y * 0.5 + 0.5;\n"
		"  let ambGround = ambCol * 0.48;\n"
		"  let ambSky = mix(ambCol, skyCol, 0.35);\n"
		"  var ambient = diffAlbedo * mix(ambGround, ambSky, hemi) * (ambInt * 0.92 + 0.20) * ao;\n"
		"  ambient = ambient + diffAlbedo * skyCol * (1.0 - directMask) * 0.10 * ao;\n"
		"  let rim = pow(max(1.0 - NdotV, 0.0), 3.2) * (0.35 + 0.65 * max(dot(N, L) * 0.5 + 0.5, 0.0));\n"
		"  let rimCol = mix(skyCol, sunCol, 0.65) * rim * (0.08 + 0.12 * (1.0 - rough)) * (sunInt * 0.35);\n"
		"  var lighting = directSun + spec + ambient + rimCol;\n"
		"  for (var li: u32 = 0u; li < 8u; li = li + 1u) {\n"
		"    let intensity = u_frame.ptColInt[li].w;\n"
		"    if (intensity > 0.001) {\n"
		"      let toL = u_frame.ptPosRange[li].xyz - i.worldPos;\n"
		"      let d2 = dot(toL, toL);\n"
		"      let rng = u_frame.ptPosRange[li].w;\n"
		"      if (d2 < rng * rng) {\n"
		"        let d = sqrt(d2);\n"
		"        let pL = toL / max(d, 0.001);\n"
		"        var att = clamp(1.0 - d / rng, 0.0, 1.0);\n"
		"        att = att * att / (1.0 + 0.25 * d2);\n"
		"        let pNdL = max(dot(N, pL), 0.0);\n"
		"        lighting = lighting + diffAlbedo * u_frame.ptColInt[li].rgb * (intensity * 0.22 * att * pNdL);\n"
		"      }\n"
		"    }\n"
		"  }\n"
		"  for (var si: u32 = 0u; si < 4u; si = si + 1u) {\n"
		"    let intensity = u_frame.spColInt[si].w;\n"
		"    if (intensity > 0.001) {\n"
		"      let toL = u_frame.spPosRange[si].xyz - i.worldPos;\n"
		"      let d2 = dot(toL, toL);\n"
		"      let rng = u_frame.spPosRange[si].w;\n"
		"      if (d2 < rng * rng) {\n"
		"        let d = sqrt(d2);\n"
		"        let sL = toL / max(d, 0.001);\n"
		"        let cone = dot(-sL, safeNorm(u_frame.spDirCosO[si].xyz, vec3f(0.0, -1.0, 0.0)));\n"
		"        let spot = smoothstep(u_frame.spDirCosO[si].w, u_frame.spCosI[si], cone);\n"
		"        if (spot > 0.001) {\n"
		"          var att = clamp(1.0 - d / rng, 0.0, 1.0);\n"
		"          att = att * att / (1.0 + 0.04 * d2);\n"
		"          let sNdL = max(dot(N, sL), 0.0);\n"
		"          lighting = lighting + diffAlbedo * u_frame.spColInt[si].rgb * (intensity * 0.045 * att * spot * sNdL);\n"
		"        }\n"
		"      }\n"
		"    }\n"
		"  }\n"
#if UE59_FEAT_PLANAR_REFL
		"  if (u_frame.reflParams.w > 0.5 && (isPlanarRefl || isWater)) {\n"
		"    var ruv = i.pos.xy * u_frame.reflParams.yz;\n"
		"    if (isWater) { ruv = ruv + vec2f(N.x * 0.025, -N.z * 0.025); }\n"
		"    ruv = clamp(ruv, vec2f(0.002), vec2f(0.998));\n"
		"    var reflCol = textureSampleLevel(u_reflTex, u_reflSamp, ruv, 0.0).rgb;\n"
#if !UE59_FEAT_BLOOM
		"    reflCol = srgbToLinear(reflCol);\n"
#endif
		"    let rFres = clamp(0.18 + 0.82 * pow(max(1.0 - NdotV, 0.0), 4.0), 0.0, 1.0);\n"
		"    let rAmt = clamp(u_frame.reflParams.x * rFres * (1.0 - rough * 0.65), 0.0, 0.92);\n"
		"    lighting = mix(lighting, reflCol * u_frame.reflTint.rgb, rAmt);\n"
		"  }\n"
#endif
		"  lighting = lighting + emissiveTerm;\n"
		"  var col = lighting;\n"
		"  if (!noTonemap) {\n"
		"    col = lighting * 1.04;\n"
		"    let luma = dot(col, vec3f(0.2126, 0.7152, 0.0722));\n"
		"    col = mix(vec3f(luma), col, 1.06);\n"
		"    col = col / (vec3f(1.0) + max(col - vec3f(0.88), vec3f(0.0)) * 0.55);\n"
		"  }\n"
		"  if (u_frame.fogColorMode.w > 0.5) {\n"
		"    let fd = length(camPos - i.worldPos);\n"
		"    let ff = select(1.0 - exp(-(fd * u_frame.fogParams.z) * (fd * u_frame.fogParams.z)),\n"
		"      clamp((fd - u_frame.fogParams.x) / max(u_frame.fogParams.y - u_frame.fogParams.x, 0.001), 0.0, 1.0),\n"
		"      u_frame.fogColorMode.w < 1.5);\n"
		"    col = select(mix(col, u_frame.fogColorMode.rgb, ff), col * (1.0 - ff), isAdditive);\n"
		"  }\n"
#if UE59_FEAT_BLOOM
		"  return vec4f(max(col, vec3f(0.0)), outAlpha);\n"
#else
		"  return vec4f(linearToSrgb(col), outAlpha);\n"
#endif
		"}\n";

	static const char* kWgpuSceneRigidVS =
		UE59_WGPU_SCENE_HEADER
		UE59_WGPU_SCENE_SHADOW_BIND
		UE59_WGPU_SCENE_REFL_BIND
		UE59_WGPU_SCENE_MAT_BIND
		"@vertex fn vs_main(\n"
		"  @location(0) a_pos: vec3f, @location(1) a_norm: vec3f, @location(2) a_uv: vec2f,\n"
		"  @location(3) a_m0: vec4f, @location(4) a_m1: vec4f, @location(5) a_m2: vec4f, @location(6) a_m3: vec4f,\n"
		"  @location(7) a_instColor: vec4f, @location(10) a_vcolor: vec4f\n"
		") -> VOut {\n"
		"  let M = mat4x4f(a_m0, a_m1, a_m2, a_m3);\n"
		"  let wp = M * vec4f(a_pos, 1.0);\n"
		"  var N3 = mat3x3f(cross(M[1].xyz, M[2].xyz), cross(M[2].xyz, M[0].xyz), cross(M[0].xyz, M[1].xyz));\n"
		"  if (dot(M[0].xyz, N3[0]) < 0.0) { N3 = mat3x3f(-N3[0], -N3[1], -N3[2]); }\n"
		"  let wn = N3 * a_norm;\n"
		"  var o: VOut;\n"
		"  o.worldPos = wp.xyz;\n"
		"  o.worldNorm = select(vec3f(0.0, 1.0, 0.0), normalize(wn), dot(wn, wn) > 1e-12);\n"
		"  o.uv = a_uv;\n"
		"  o.instColor = a_instColor * a_vcolor;\n"
		UE59_WGPU_SCENE_VS_LIGHT
		"  var clip = u_frame.viewProj * wp;\n"
		"  clip.z = (clip.z + clip.w) * 0.5;\n"
		"  o.pos = clip;\n"
		"  return o;\n"
		"}\n";

#if UE59_FEAT_SKINNING
	static const char* kWgpuSceneSkinVS =
		UE59_WGPU_SCENE_HEADER
		UE59_WGPU_SCENE_SHADOW_BIND
		UE59_WGPU_SCENE_REFL_BIND
		UE59_WGPU_SCENE_MAT_BIND
		"struct SkinU { bones: array<vec4f, 240> };\n"
		"@group(2) @binding(0) var<uniform> u_skin: SkinU;\n"
		"@vertex fn vs_main(\n"
		"  @location(0) a_pos: vec3f, @location(1) a_norm: vec3f, @location(2) a_uv: vec2f,\n"
		"  @location(3) a_m0: vec4f, @location(4) a_m1: vec4f, @location(5) a_m2: vec4f, @location(6) a_m3: vec4f,\n"
		"  @location(7) a_instColor: vec4f, @location(8) a_joints: vec4u, @location(9) a_weights: vec4f,\n"
		"  @location(10) a_vcolor: vec4f\n"
		") -> VOut {\n"
		"  var w = a_weights;\n"
		"  let wsum = w.x + w.y + w.z + w.w;\n"
		"  w = select(vec4f(1.0, 0.0, 0.0, 0.0), w / wsum, wsum > 1e-4);\n"
		"  let j0 = min(a_joints.x, 79u) * 3u;\n"
		"  let j1 = min(a_joints.y, 79u) * 3u;\n"
		"  let j2 = min(a_joints.z, 79u) * 3u;\n"
		"  let j3 = min(a_joints.w, 79u) * 3u;\n"
		"  let r0 = w.x * u_skin.bones[j0]      + w.y * u_skin.bones[j1]      + w.z * u_skin.bones[j2]      + w.w * u_skin.bones[j3];\n"
		"  let r1 = w.x * u_skin.bones[j0 + 1u] + w.y * u_skin.bones[j1 + 1u] + w.z * u_skin.bones[j2 + 1u] + w.w * u_skin.bones[j3 + 1u];\n"
		"  let r2 = w.x * u_skin.bones[j0 + 2u] + w.y * u_skin.bones[j1 + 2u] + w.z * u_skin.bones[j2 + 2u] + w.w * u_skin.bones[j3 + 2u];\n"
		"  let p = vec4f(a_pos, 1.0);\n"
		"  let sp = vec3f(dot(r0, p), dot(r1, p), dot(r2, p));\n"
		"  let sn = vec3f(dot(r0.xyz, a_norm), dot(r1.xyz, a_norm), dot(r2.xyz, a_norm));\n"
		"  let M = mat4x4f(a_m0, a_m1, a_m2, a_m3);\n"
		"  let wp = M * vec4f(sp, 1.0);\n"
		"  var N3 = mat3x3f(cross(M[1].xyz, M[2].xyz), cross(M[2].xyz, M[0].xyz), cross(M[0].xyz, M[1].xyz));\n"
		"  if (dot(M[0].xyz, N3[0]) < 0.0) { N3 = mat3x3f(-N3[0], -N3[1], -N3[2]); }\n"
		"  let wn = N3 * sn;\n"
		"  var o: VOut;\n"
		"  o.worldPos = wp.xyz;\n"
		"  o.worldNorm = select(vec3f(0.0, 1.0, 0.0), normalize(wn), dot(wn, wn) > 1e-12);\n"
		"  o.uv = a_uv;\n"
		"  o.instColor = a_instColor * a_vcolor;\n"
		UE59_WGPU_SCENE_VS_LIGHT
		"  var clip = u_frame.viewProj * wp;\n"
		"  clip.z = (clip.z + clip.w) * 0.5;\n"
		"  o.pos = clip;\n"
		"  return o;\n"
		"}\n";
#endif

#if UE59_FEAT_MOTES
	// 5. GPU-Instanced Billboard Particles
	static const char* kWgpuVfxWGSL =
		"struct VfxU { viewProj: mat4x4f, camRight_mode: vec4f, camUp_pad: vec4f };\n"
		"@group(0) @binding(0) var<uniform> u: VfxU;\n"
		"struct VOut { @builtin(position) pos: vec4f, @location(0) uv: vec2f, @location(1) col: vec4f };\n"
		"@vertex fn vs_main(\n"
		"  @location(0) a_corner: vec2f, @location(1) a_pos: vec3f,\n"
		"  @location(2) a_sizeAngle: vec3f, @location(3) a_color: vec4f\n"
		") -> VOut {\n"
		"  let c = cos(a_sizeAngle.z); let s = sin(a_sizeAngle.z);\n"
		"  let q = a_corner * a_sizeAngle.xy;\n"
		"  let rq = vec2f(q.x * c - q.y * s, q.x * s + q.y * c);\n"
		"  let wp = a_pos + u.camRight_mode.xyz * rq.x + u.camUp_pad.xyz * rq.y;\n"
		"  var clip = u.viewProj * vec4f(wp, 1.0);\n"
		"  clip.z = (clip.z + clip.w) * 0.5;\n"
		"  var o: VOut; o.pos = clip; o.uv = a_corner * 2.0; o.col = a_color; return o;\n"
		"}\n"
		"@fragment fn fs_main(i: VOut) -> @location(0) vec4f {\n"
		"  if (u.camRight_mode.w < 0.5) {\n"
		"    let r2 = dot(i.uv, i.uv);\n"
		"    if (r2 > 1.0) { discard; }\n"
		"    let g = exp(-r2 * 4.2) * (1.0 - r2);\n"
		"    return vec4f(i.col.rgb * g, g * i.col.a);\n"
		"  } else {\n"
		"    let a = i.col.a;\n"
		"    if (a < 0.75) {\n"
		"      let r2 = dot(i.uv, i.uv);\n"
		"      if (r2 > 1.0) { discard; }\n"
		"      let soft = (1.0 - r2) * (1.0 - r2);\n"
		"      return vec4f(i.col.rgb, soft * a);\n"
		"    }\n"
		"    return vec4f(i.col.rgb, a);\n"
		"  }\n"
		"}\n";
#endif

#if UE59_FEAT_BLOOM
	// 6. Dual-Kawase Bloom + Filmic sRGB Composite
#define UE59_WGPU_POST_HEADER \
		"struct PostU { params: vec4f };\n" \
		"@group(0) @binding(0) var<uniform> u: PostU;\n" \
		"@group(0) @binding(1) var u_tex0: texture_2d<f32>;\n" \
		"@group(0) @binding(2) var u_samp: sampler;\n" \
		"@group(0) @binding(3) var u_tex1: texture_2d<f32>;\n" \
		"struct VOut { @builtin(position) pos: vec4f, @location(0) uv: vec2f };\n" \
		"@vertex fn vs_main(@builtin(vertex_index) vi: u32) -> VOut {\n" \
		"  var p = vec2f(-1.0, -1.0);\n" \
		"  if (vi == 1u) { p = vec2f(3.0, -1.0); }\n" \
		"  else if (vi == 2u) { p = vec2f(-1.0, 3.0); }\n" \
		"  var o: VOut;\n" \
		"  o.pos = vec4f(p, 0.0, 1.0);\n" \
		"  o.uv = vec2f(p.x * 0.5 + 0.5, 0.5 - p.y * 0.5);\n" \
		"  return o;\n" \
		"}\n"

	static const char* kWgpuBloomDownWGSL =
		UE59_WGPU_POST_HEADER
		"@fragment fn fs_main(i: VOut) -> @location(0) vec4f {\n"
		"  let tx = u.params.xy;\n"
		"  var c = textureSample(u_tex0, u_samp, i.uv).rgb * 4.0;\n"
		"  c = c + textureSample(u_tex0, u_samp, i.uv + tx * vec2f(-1.0, -1.0)).rgb;\n"
		"  c = c + textureSample(u_tex0, u_samp, i.uv + tx * vec2f( 1.0, -1.0)).rgb;\n"
		"  c = c + textureSample(u_tex0, u_samp, i.uv + tx * vec2f(-1.0,  1.0)).rgb;\n"
		"  c = c + textureSample(u_tex0, u_samp, i.uv + tx * vec2f( 1.0,  1.0)).rgb;\n"
		"  c = c * 0.125;\n"
		"  if (u.params.z > 0.5) {\n"
		"    let br = max(c.r, max(c.g, c.b));\n"
		"    let soft = clamp((br - u.params.w) / 0.55, 0.0, 1.0);\n"
		"    c = c * (soft * soft);\n"
		"  }\n"
		"  return vec4f(c, 1.0);\n"
		"}\n";

	static const char* kWgpuBloomUpWGSL =
		UE59_WGPU_POST_HEADER
		"@fragment fn fs_main(i: VOut) -> @location(0) vec4f {\n"
		"  let tx = u.params.xy;\n"
		"  var c = textureSample(u_tex0, u_samp, i.uv + tx * vec2f(-1.0,  0.0)).rgb * 2.0;\n"
		"  c = c + textureSample(u_tex0, u_samp, i.uv + tx * vec2f( 1.0,  0.0)).rgb * 2.0;\n"
		"  c = c + textureSample(u_tex0, u_samp, i.uv + tx * vec2f( 0.0, -1.0)).rgb * 2.0;\n"
		"  c = c + textureSample(u_tex0, u_samp, i.uv + tx * vec2f( 0.0,  1.0)).rgb * 2.0;\n"
		"  c = c + textureSample(u_tex0, u_samp, i.uv + tx * vec2f(-1.0, -1.0)).rgb;\n"
		"  c = c + textureSample(u_tex0, u_samp, i.uv + tx * vec2f( 1.0, -1.0)).rgb;\n"
		"  c = c + textureSample(u_tex0, u_samp, i.uv + tx * vec2f(-1.0,  1.0)).rgb;\n"
		"  c = c + textureSample(u_tex0, u_samp, i.uv + tx * vec2f( 1.0,  1.0)).rgb;\n"
		"  return vec4f(c * (1.0 / 12.0), 1.0);\n"
		"}\n";

	static const char* kWgpuCompWGSL =
		UE59_WGPU_POST_HEADER
		"@fragment fn fs_main(i: VOut) -> @location(0) vec4f {\n"
		"  let sc = textureSample(u_tex0, u_samp, i.uv);\n"
		"  let bl = max(textureSample(u_tex1, u_samp, i.uv).rgb * u.params.z, vec3f(0.0));\n"
		"  let a = clamp(sc.a, 0.0, 1.0);\n"
		"  if (a > 0.999) {\n"
		"    let col = pow(max(sc.rgb + bl, vec3f(0.0)), vec3f(1.0 / 2.2));\n"
		"    return vec4f(clamp(col, vec3f(0.0), vec3f(1.0)), 1.0);\n"
		"  }\n"
		"  let straight = select(vec3f(0.0), max(sc.rgb / a, vec3f(0.0)), a > 1e-4);\n"
		"  let srgbPremul = pow(straight, vec3f(1.0 / 2.2)) * a;\n"
		"  let bloomSrgb = pow(max(bl, vec3f(0.0)), vec3f(1.0 / 2.2));\n"
		"  return vec4f(clamp(srgbPremul + bloomSrgb, vec3f(0.0), vec3f(1.0)), a);\n"
		"}\n";
#endif

	// ---- WebGPU CPU Staging Ring State ----
	static int       GWgpuUniformAlign = 256;
	static uint8_t*  GWgpuUniformCpu = nullptr;
	static int       GWgpuUniformCpuCap = 0;
	static int       GWgpuUniformFrameLimit = 0;
	static int       GWgpuUniformCursor = 0;
	static float*    GWgpuInstMatCpu = nullptr;
	static float*    GWgpuInstColCpu = nullptr;
	static int       GWgpuInstCpuCap = 0;
	static int       GWgpuInstCursor = 0;
#if UE59_FEAT_MOTES
	static UE59VfxBillboard* GWgpuVfxCpu = nullptr;
	static int               GWgpuVfxCpuCap = 0;
#endif

	static void WgpuFreeStaging()
	{
		free(GWgpuUniformCpu); GWgpuUniformCpu = nullptr; GWgpuUniformCpuCap = 0; GWgpuUniformFrameLimit = 0; GWgpuUniformCursor = 0;
		free(GWgpuInstMatCpu); GWgpuInstMatCpu = nullptr;
		free(GWgpuInstColCpu); GWgpuInstColCpu = nullptr; GWgpuInstCpuCap = 0; GWgpuInstCursor = 0;
#if UE59_FEAT_MOTES
		free(GWgpuVfxCpu); GWgpuVfxCpu = nullptr; GWgpuVfxCpuCap = 0;
#endif
	}

	static bool WgpuEnsureStaging(int needUniformBytes, int needInsts, int needVfx)
	{
		if (needUniformBytes > GWgpuUniformCpuCap)
		{
			int cap = GWgpuUniformCpuCap > 0 ? GWgpuUniformCpuCap : 16384;
			while (cap < needUniformBytes) cap *= 2;
			uint8_t* p = (uint8_t*)realloc(GWgpuUniformCpu, (size_t)cap);
			if (!p) return false;
			GWgpuUniformCpu = p;
			GWgpuUniformCpuCap = cap;
		}
		if (needInsts > GWgpuInstCpuCap)
		{
			int cap = GWgpuInstCpuCap > 0 ? GWgpuInstCpuCap : 64;
			while (cap < needInsts) cap *= 2;
			float* m = (float*)realloc(GWgpuInstMatCpu, (size_t)cap * 16u * sizeof(float));
			if (!m) return false;
			GWgpuInstMatCpu = m;
			float* c = (float*)realloc(GWgpuInstColCpu, (size_t)cap * 4u * sizeof(float));
			if (!c) return false;
			GWgpuInstColCpu = c;
			GWgpuInstCpuCap = cap;
		}
#if UE59_FEAT_MOTES
		if (needVfx > GWgpuVfxCpuCap)
		{
			int cap = GWgpuVfxCpuCap > 0 ? GWgpuVfxCpuCap : 64;
			while (cap < needVfx) cap *= 2;
			UE59VfxBillboard* v = (UE59VfxBillboard*)realloc(GWgpuVfxCpu, (size_t)cap * sizeof(UE59VfxBillboard));
			if (!v) return false;
			GWgpuVfxCpu = v;
			GWgpuVfxCpuCap = cap;
		}
#else
		(void)needVfx;
#endif
		return true;
	}

	static int WgpuAllocUniform(int bytes, void** outPtr)
	{
		const int align = GWgpuUniformAlign;
		const int stride = (bytes + align - 1) & ~(align - 1);
		const int limit = (GWgpuUniformFrameLimit > 0 && GWgpuUniformFrameLimit < GWgpuUniformCpuCap)
			? GWgpuUniformFrameLimit : GWgpuUniformCpuCap;
		if (GWgpuUniformCursor + stride > limit) return -1;
		int off = GWgpuUniformCursor;
		GWgpuUniformCursor += stride;
		*outPtr = GWgpuUniformCpu + off;
		return off;
	}

	static char* WgpuConcatTwo(const char* a, const char* b)
	{
		size_t la = strlen(a), lb = strlen(b);
		char* out = (char*)malloc(la + lb + 1);
		if (!out) return nullptr;
		memcpy(out, a, la);
		memcpy(out + la, b, lb + 1);
		return out;
	}

	static bool WgpuInitShaders()
	{
		char* sceneSrc = WgpuConcatTwo(kWgpuSceneRigidVS, kWgpuSceneFSBody);
		if (!sceneSrc) return false;
#if UE59_FEAT_SKINNING
		char* sceneSkinSrc = WgpuConcatTwo(kWgpuSceneSkinVS, kWgpuSceneFSBody);
		if (!sceneSkinSrc) { free(sceneSrc); return false; }
#else
		const char* sceneSkinSrc = nullptr;
#endif
#if UE59_FEAT_SHADOWS
		const char* shSrc = kWgpuShadowWGSL;
#if UE59_FEAT_SKINNING
		const char* shSkinSrc = kWgpuShadowSkinWGSL;
#else
		const char* shSkinSrc = nullptr;
#endif
#else
		const char* shSrc = nullptr;
		const char* shSkinSrc = nullptr;
#endif
#if UE59_FEAT_MOTES
		const char* vfxSrc = kWgpuVfxWGSL;
#else
		const char* vfxSrc = nullptr;
#endif
#if UE59_FEAT_BLOOM
		const char* bdDown = kWgpuBloomDownWGSL;
		const char* bdUp = kWgpuBloomUpWGSL;
		const char* comp = kWgpuCompWGSL;
#else
		const char* bdDown = nullptr;
		const char* bdUp = nullptr;
		const char* comp = nullptr;
#endif
		int ok = ue59w_set_shaders(
			kWgpuSkyWGSL, kWgpuBackdropWGSL, sceneSrc, sceneSkinSrc,
			shSrc, shSkinSrc, vfxSrc, bdDown, bdUp, comp);
		free(sceneSrc);
#if UE59_FEAT_SKINNING
		free(sceneSkinSrc);
#endif
		return ok != 0;
	}

	static inline void WgpuPackFrameUniforms(float* dst,
		const Mat4& viewProj, Vec3 camPos,
		const float* ptPR, const float* ptCI,
		const float* spPR, const float* spDC, const float* spCI, const float* spI,
		const Mat4& lightVP, float shadowTexel,
		const float clipPlane[4], const float reflParams[4], const float reflTint[3])
	{
		// Exact layout matching FrameU (752 bytes = 188 floats)
		memcpy(dst + 0,  viewProj.m, 64);
		memcpy(dst + 16, lightVP.m,  64);
		dst[32] = camPos.x; dst[33] = camPos.y; dst[34] = camPos.z; dst[35] = GElapsedTime;
		dst[36] = GSunDir.x; dst[37] = GSunDir.y; dst[38] = GSunDir.z; dst[39] = shadowTexel;
		dst[40] = GSunCol.x; dst[41] = GSunCol.y; dst[42] = GSunCol.z; dst[43] = GSunInt;
		dst[44] = GAmbCol.x; dst[45] = GAmbCol.y; dst[46] = GAmbCol.z; dst[47] = GAmbInt;
		dst[48] = GSkyLightCol.x; dst[49] = GSkyLightCol.y; dst[50] = GSkyLightCol.z; dst[51] = 0.0f;
		memcpy(dst + 52, GFogColorMode, 16);
		dst[56] = GFogParams[0]; dst[57] = GFogParams[1]; dst[58] = GFogParams[2]; dst[59] = 0.0f;
		memcpy(dst + 60, clipPlane, 16);
		memcpy(dst + 64, reflParams, 16);
		dst[68] = reflTint[0]; dst[69] = reflTint[1]; dst[70] = reflTint[2]; dst[71] = 0.0f;
		memcpy(dst + 72,  ptPR, 128);
		memcpy(dst + 104, ptCI, 128);
		memcpy(dst + 136, spPR, 64);
		memcpy(dst + 152, spDC, 64);
		memcpy(dst + 168, spCI, 64);
		memcpy(dst + 184, spI,  16);
	}

	static inline void WgpuPackMatUniforms(void* dstVoid, const MatSlot& mat,
		int hasTex, int texSrgb, int hasN, int hasMR, int hasEm, int emSrgb)
	{
		// Exact layout matching MatU (96 bytes = 24 dwords)
		float* f = (float*)dstVoid;
		uint32_t* u = (uint32_t*)dstVoid;
		memcpy(f + 0, mat.base, 16);
		memcpy(f + 4, mat.uvXform, 16);
		f[8]  = mat.emissive[0]; f[9]  = mat.emissive[1]; f[10] = mat.emissive[2]; f[11] = mat.emissiveIntensity;
		f[12] = mat.roughness;   f[13] = mat.metalness;   f[14] = mat.alphaTest;   f[15] = mat.normalScale;
		u[16] = mat.flags; u[17] = (uint32_t)hasTex; u[18] = (uint32_t)texSrgb; u[19] = 0u;
		u[20] = (uint32_t)hasN; u[21] = (uint32_t)hasMR; u[22] = (uint32_t)hasEm; u[23] = (uint32_t)emSrgb;
	}

	static int WgpuUploadMeshLod(int slot, int lodLevel,
		const void* verts, int vertCount, int vertStride, bool skinned,
		const void* indices, int indexCount, bool isU32, int dynamicVerts)
	{
#if !UE59_FEAT_LOD
		if (lodLevel != 0) return 0;
#else
		if (lodLevel < 0 || lodLevel >= MAX_LOD_LEVELS) return 0;
#endif
		if (!GInited || slot < 0 || !verts || vertCount <= 0 || !indices || indexCount <= 0) return 0;
		if (!EnsureMeshCap(slot + 1)) return 0;

		MeshSlot& m = GMeshes[slot];
#if UE59_FEAT_LOD
		if (lodLevel == 0 && m.valid)
		{
			for (int l = 1; l < MAX_LOD_LEVELS; ++l)
			{
				if (m.lods[l].vbo) ue59w_destroy_buffer((int)m.lods[l].vbo);
				if (m.lods[l].ibo) ue59w_destroy_buffer((int)m.lods[l].ibo);
				if (m.lods[l].colorVbo) ue59w_destroy_buffer((int)m.lods[l].colorVbo);
				m.lods[l] = {};
			}
		}
#endif
		MeshLod& lod = m.lods[lodLevel];
		const int vBytes = vertCount * vertStride;
		const int iBytes = indexCount * (isU32 ? 4 : 2);

		if (lod.vbo) ue59w_update_buffer((int)lod.vbo, 0, verts, vBytes);
		else lod.vbo = (uint32_t)ue59w_create_buffer(1, verts, vBytes);

		if (lod.ibo) ue59w_update_buffer((int)lod.ibo, 0, indices, iBytes);
		else lod.ibo = (uint32_t)ue59w_create_buffer(2, indices, iBytes);

		if (lod.colorVbo)
		{
			ue59w_destroy_buffer((int)lod.colorVbo);
			lod.colorVbo = 0;
			lod.colorDynamic = 0;
		}
		if (!lod.vbo || !lod.ibo) return 0;

		lod.vertCount = vertCount;
		lod.indexCount = indexCount;
		lod.isU32 = isU32;
		lod.dynamicVerts = dynamicVerts;
		lod.valid = true;
		if (lodLevel == 0)
		{
			m.skinned = skinned;
			m.valid = true;
		}
		return 1;
	}

	static int WgpuUploadMeshColors(int slot, int lodLevel, const float* rgba, int vertCount, int dynamic)
	{
#if UE59_FEAT_LOD
		if (lodLevel < 0 || lodLevel >= MAX_LOD_LEVELS) return 0;
#else
		if (lodLevel != 0) return 0;
#endif
		if (!GInited || slot < 0 || slot >= GMeshCap || !GMeshes[slot].valid) return 0;
		MeshLod& lod = GMeshes[slot].lods[lodLevel];
		if (!lod.valid) return 0;
		if (!rgba || vertCount <= 0)
		{
			if (lod.colorVbo) { ue59w_destroy_buffer((int)lod.colorVbo); lod.colorVbo = 0; lod.colorDynamic = 0; }
			return 1;
		}
		if (vertCount != lod.vertCount) return 0;
		const int bytes = vertCount * 16;
		if (lod.colorVbo) ue59w_update_buffer((int)lod.colorVbo, 0, rgba, bytes);
		else lod.colorVbo = (uint32_t)ue59w_create_buffer(1, rgba, bytes);
		lod.colorDynamic = dynamic ? 1 : 0;
		return lod.colorVbo ? 1 : 0;
	}

	static void WgpuRenderFrame(
		const float* ptPR, const float* ptCI,
		const float* spPR, const float* spDC, const float* spCI, const float* spI,
		Vec3 camFwd, Vec3 camRight, Vec3 camUp, float aspect)
	{
		// Count visible instances once up front to tightly pre-size frame staging buffers with zero mid-frame reallocation
		int visCount = 0;
		int cutoutVis = 0;
		int transVis = 0;
		for (int i = 0; i < GInstCap; ++i)
		{
			const InstanceSlot& inst = GInstances[i];
			if (!inst.used || !(inst.flags & UE59_INST_VISIBLE)) continue;
			++visCount;
			if (inst.matSlot >= 0 && inst.matSlot < GMatCap && GMats[inst.matSlot].valid)
			{
				const uint32_t mf = GMats[inst.matSlot].flags;
				if (mf & UE59_MAT_ALPHA_CUTOUT) ++cutoutVis;
				if (mf & (UE59_MAT_TRANSLUCENT | UE59_MAT_ADDITIVE)) ++transVis;
			}
		}

		const int align = GWgpuUniformAlign;
		const int frameStride = (752 + align - 1) & ~(align - 1);
		const int skinStride  = (3840 + align - 1) & ~(align - 1);
		const int skinSlots =
#if UE59_FEAT_SKINNING
			(GSkinCap > 0 ? GSkinCap : 1);
#else
			1;
#endif
		int maxOpaqueMatChanges = (GMatCap > 0 ? GMatCap : 1) * (skinSlots + 1);
		if (maxOpaqueMatChanges > visCount) maxOpaqueMatChanges = visCount;
		int maxPassesInsts = (visCount > 0) ? (visCount * 3 + 16) : 32;
		int maxUniforms =
			frameStride * 4 +                                                      // Main + PlanarRefl frames
			align * (maxOpaqueMatChanges * 2 + transVis + cutoutVis + 64) +        // Materials + Shadow + Sky + Backdrop + Post + VFX
			skinStride * (skinSlots + 1);                                          // Active skin palettes (uploaded once/frame)

#if UE59_FEAT_MOTES
		const int totalVfx = GGlowCount + GPaperCount;
		const int vfxBytes = totalVfx * (int)sizeof(UE59VfxBillboard);
#else
		const int totalVfx = 0;
		const int vfxBytes = 0;
#endif

		if (!WgpuEnsureStaging(maxUniforms, maxPassesInsts, totalVfx)) return;
		int actualW = GWidth, actualH = GHeight;
		if (!ue59w_begin_frame(maxUniforms, maxPassesInsts * 64, maxPassesInsts * 16, vfxBytes, &actualW, &actualH)) return;
		if (actualW > 0 && actualH > 0 && (actualW != GWidth || actualH != GHeight))
		{
			GWidth = actualW;
			GHeight = actualH;
			UpdateCameraMatrices();
			aspect = (float)GWidth / (float)GHeight;
		}

		GWgpuUniformFrameLimit = maxUniforms;
		GWgpuUniformCursor = 0;
		GWgpuInstCursor = 0;

		// Pre-upload every active skinning palette ONCE for the entire frame
#if UE59_FEAT_SKINNING
		int skinOffsets[64];
		int* skinOffTable = skinOffsets;
		int* dynSkinOff = nullptr;
		if (GSkinCap > 64)
		{
			dynSkinOff = (int*)malloc((size_t)GSkinCap * sizeof(int));
			if (dynSkinOff) skinOffTable = dynSkinOff;
		}
		const int skinTableLen = dynSkinOff ? GSkinCap : (GSkinCap < 64 ? GSkinCap : 64);
		for (int p = 0; p < skinTableLen; ++p) skinOffTable[p] = -1;
		auto getSkinOff = [&](int paletteSlot) -> int {
			if (paletteSlot < 0 || paletteSlot >= GSkinCap) return -1;
			if (paletteSlot < skinTableLen && skinOffTable[paletteSlot] >= 0) return skinOffTable[paletteSlot];
			void* ptr = nullptr;
			int off = WgpuAllocUniform(3840, &ptr);
			if (off < 0) return -1;
			memcpy(ptr, GSkinPalettes[paletteSlot].rows, sizeof(GSkinPalettes[paletteSlot].rows));
			if (paletteSlot < skinTableLen) skinOffTable[paletteSlot] = off;
			return off;
		};
#endif

		auto appendGatheredInstances = [&](int instCount) -> int {
			int base = GWgpuInstCursor;
			if (instCount > 0 && base + instCount <= GWgpuInstCpuCap)
			{
				memcpy(GWgpuInstMatCpu + (size_t)base * 16u, GInstStaging, (size_t)instCount * 64u);
				memcpy(GWgpuInstColCpu + (size_t)base * 4u, GInstColorStaging, (size_t)instCount * 16u);
				GWgpuInstCursor += instCount;
			}
			return base;
		};

		// ---- Pass 1: Directional Sun Hardware PCF Shadow Map ----
		Mat4 lightVP = M4Ident();
#if UE59_FEAT_SHADOWS
		{
			Vec3 lightEye = V3Add(GShadowTarget, V3Mul(GSunDir, GShadowDist));
			Vec3 up = (fabsf(GSunDir.y) > 0.96f) ? V3(0.0f, 0.0f, 1.0f) : V3(0.0f, 1.0f, 0.0f);
			Mat4 lView = M4LookAt(lightEye, GShadowTarget, up);
			Mat4 lProj = M4Ortho(-GShadowHalf, GShadowHalf, -GShadowHalf, GShadowHalf, GShadowNear, GShadowFar);
			lightVP = M4Mul(lProj, lView);

			ue59w_begin_pass(0, 0, 0, 0, 0, 1);
			int instCount = 0;
			int batches = GatherBatchesCpu(true, false, false, GCamEye, &instCount);
			int instBase = appendGatheredInstances(instCount);

			void* shOpaquePtr = nullptr;
			int shOpaqueOff = WgpuAllocUniform(80, &shOpaquePtr);
			if (shOpaqueOff >= 0)
			{
				memcpy(shOpaquePtr, lightVP.m, 64);
				float* fp = (float*)shOpaquePtr;
				fp[16] = 0.0f; fp[17] = 0.0f; fp[18] = 0.0f; fp[19] = 0.0f;
			}

			for (int b = 0; b < batches; ++b)
			{
				const BatchKey& bk = GBatches[b];
				const MeshLod& lod = GMeshes[bk.meshSlot].lods[bk.lodLevel];
				const MatSlot& mat = GMats[bk.matSlot];
				const bool isCutout = (mat.flags & UE59_MAT_ALPHA_CUTOUT) != 0;
				const bool meshSkinned = GMeshes[bk.meshSlot].skinned;
				const bool wantSkin = (bk.skinSlot >= 0);
				int uOff = shOpaqueOff;
				int texHandle = 0;
				if (isCutout)
				{
					void* sp = nullptr;
					uOff = WgpuAllocUniform(80, &sp);
					if (uOff < 0) continue;
					memcpy(sp, lightVP.m, 64);
					float* fp = (float*)sp;
					fp[16] = mat.alphaTest; fp[17] = 0.0f; fp[18] = 0.0f; fp[19] = 0.0f;
					if (mat.texSlot >= 0 && mat.texSlot < GTexCap && GTextures[mat.texSlot].valid)
						texHandle = (int)GTextures[mat.texSlot].id;
				}
				else if (uOff < 0)
				{
					continue;
				}
				int pf = (wantSkin ? 1 : 0)
				       | ((!isCutout && !(mat.flags & UE59_MAT_DOUBLE_SIDED)) ? 2 : 0)
				       | (bk.negDet ? 4 : 0)
				       | (isCutout ? 8 : 0)
				       | (meshSkinned ? 16 : 0);
				int skOff = 0;
#if UE59_FEAT_SKINNING
				if (wantSkin)
				{
					skOff = getSkinOff(bk.skinSlot);
					if (skOff < 0) continue;
				}
#endif
				ue59w_draw_shadow_batch(uOff, skOff, (int)lod.vbo, (int)lod.ibo, lod.indexCount, lod.isU32 ? 1 : 0,
					(instBase + bk.offset) * 64, bk.count, texHandle, pf);
				GStatDraws++;
				GStatTris += (lod.indexCount / 3) * bk.count;
			}
			ue59w_end_pass();
		}
#endif

		auto drawSkyAndBackdropWgpu = [&](const Mat4& vp, Vec3 eye, Vec3 fwd, Vec3 right, Vec3 up, float asp, bool isRefl) {
			if (GDrawSky)
			{
				void* p = nullptr;
				int uOff = WgpuAllocUniform(80, &p);
				if (uOff >= 0)
				{
					float* f = (float*)p;
					f[0] = fwd.x; f[1] = fwd.y; f[2] = fwd.z; f[3] = tanf(GCamFov * 0.5f * DEG2RAD);
					f[4] = right.x; f[5] = right.y; f[6] = right.z; f[7] = asp;
					f[8] = up.x; f[9] = up.y; f[10] = up.z; f[11] = 0.0f;
					f[12] = GSkyZenith.x; f[13] = GSkyZenith.y; f[14] = GSkyZenith.z; f[15] = 0.0f;
					f[16] = GSkyHorizon.x; f[17] = GSkyHorizon.y; f[18] = GSkyHorizon.z; f[19] = 0.0f;
					ue59w_draw_sky(uOff, isRefl ? 1 : 0);
					GStatDraws++;
				}
			}
			if (GBackdropTexA >= 0 && GBackdropTexA < GTexCap && GTextures[GBackdropTexA].valid && GBackdropVBO && GBackdropIBO)
			{
				int hasB = (GBackdropTexB >= 0 && GBackdropTexB < GTexCap && GTextures[GBackdropTexB].valid) ? 1 : 0;
				void* p = nullptr;
				int uOff = WgpuAllocUniform(96, &p);
				if (uOff >= 0)
				{
					float* f = (float*)p;
					memcpy(f, vp.m, 64);
					f[16] = eye.x; f[17] = eye.y; f[18] = eye.z; f[19] = GBackdropBlendB;
					f[20] = hasB ? 1.0f : 0.0f; f[21] = 0.0f; f[22] = 0.0f; f[23] = 0.0f;
					ue59w_draw_backdrop(uOff, (int)GBackdropVBO, (int)GBackdropIBO, GBackdropIndices,
						(int)GTextures[GBackdropTexA].id, hasB ? (int)GTextures[GBackdropTexB].id : 0, isRefl ? 1 : 0);
					GStatDraws++;
					GStatTris += GBackdropIndices / 3;
				}
			}
		};

		auto drawScenePassWgpu = [&](bool translucentPass, bool skipPlanarRefl, bool invertWinding, bool isRefl,
			int frameOff, Vec3 camPos) {
			int instCount = 0;
			int batches = GatherBatchesCpu(false, translucentPass, skipPlanarRefl, camPos, &instCount);
			if (batches <= 0) return;
			int instBase = appendGatheredInstances(instCount);

			int lastMat = -1;
			int lastMatOff = -1;
			int lastTexAlb = 0, lastTexN = 0, lastTexMR = 0, lastTexEm = 0;
			int lastCull = 1, lastBlend = 0, lastDepthW = 1;

			for (int b = 0; b < batches; ++b)
			{
				const BatchKey& bk = GBatches[b];
				const MatSlot& mat = GMats[bk.matSlot];
				if (bk.matSlot != lastMat)
				{
					int hasTex = (mat.texSlot >= 0 && mat.texSlot < GTexCap && GTextures[mat.texSlot].valid) ? 1 : 0;
					int texSrgb = (hasTex && (GTextures[mat.texSlot].flags & UE59_TEX_SRGB)) ? 1 : 0;
					int hasN = (mat.normalTexSlot >= 0 && mat.normalTexSlot < GTexCap && GTextures[mat.normalTexSlot].valid) ? 1 : 0;
					int hasMR = (mat.mrTexSlot >= 0 && mat.mrTexSlot < GTexCap && GTextures[mat.mrTexSlot].valid) ? 1 : 0;
					int hasEm = (mat.emissiveTexSlot >= 0 && mat.emissiveTexSlot < GTexCap && GTextures[mat.emissiveTexSlot].valid) ? 1 : 0;
					int emSrgb = (hasEm && (GTextures[mat.emissiveTexSlot].flags & UE59_TEX_SRGB)) ? 1 : 0;

					void* mp = nullptr;
					int matOff = WgpuAllocUniform(96, &mp);
					if (matOff < 0) continue;
					lastMatOff = matOff;
					WgpuPackMatUniforms(mp, mat, hasTex, texSrgb, hasN, hasMR, hasEm, emSrgb);

					lastTexAlb = hasTex ? (int)GTextures[mat.texSlot].id : 0;
					lastTexN   = hasN   ? (int)GTextures[mat.normalTexSlot].id : 0;
					lastTexMR  = hasMR  ? (int)GTextures[mat.mrTexSlot].id : 0;
					lastTexEm  = hasEm  ? (int)GTextures[mat.emissiveTexSlot].id : 0;

					if (mat.flags & UE59_MAT_FRONT_CULL) lastCull = 2;
					else if (mat.flags & (UE59_MAT_DOUBLE_SIDED | UE59_MAT_ALPHA_CUTOUT | UE59_MAT_TRANSLUCENT | UE59_MAT_ADDITIVE)) lastCull = 0;
					else lastCull = 1;

					if (translucentPass)
					{
						lastBlend = (mat.flags & UE59_MAT_ADDITIVE) ? 2 : 1;
						lastDepthW = 0;
					}
					else
					{
						lastBlend = 0;
						lastDepthW = (mat.flags & UE59_MAT_NO_DEPTH_WRITE) ? 0 : 1;
					}
					lastMat = bk.matSlot;
				}
				if (lastMatOff < 0) continue;

				const MeshLod& lod = GMeshes[bk.meshSlot].lods[bk.lodLevel];
				const bool meshSkinned = GMeshes[bk.meshSlot].skinned;
				const bool wantSkin = (bk.skinSlot >= 0);
				const bool flipWinding = invertWinding ? !bk.negDet : bk.negDet;
				const bool hasVCol = (lod.colorVbo != 0);
				int pipeKey = (wantSkin ? 1 : 0)
				            | ((lastCull & 3) << 1)
				            | (flipWinding ? 8 : 0)
				            | ((lastBlend & 3) << 4)
				            | (lastDepthW ? 64 : 0)
				            | (hasVCol ? 128 : 0)
				            | (isRefl ? 256 : 0)
				            | (meshSkinned ? 512 : 0);

				int skOff = 0;
#if UE59_FEAT_SKINNING
				if (wantSkin)
				{
					skOff = getSkinOff(bk.skinSlot);
					if (skOff < 0) continue;
				}
#endif
				ue59w_draw_scene_batch(
					frameOff, lastMatOff, skOff,
					(int)lod.vbo, (int)lod.colorVbo, (int)lod.ibo, lod.indexCount, lod.isU32 ? 1 : 0,
					(instBase + bk.offset) * 64, (instBase + bk.offset) * 16, bk.count,
					lastTexAlb, lastTexN, lastTexMR, lastTexEm, pipeKey);
				GStatDraws++;
				GStatTris += (lod.indexCount / 3) * bk.count;
				GStatInstances += bk.count;
			}
		};

		float clearR = GUseCustomClear ? (GClearColor[0] * GClearColor[3]) : GSkyHorizon.x;
		float clearG = GUseCustomClear ? (GClearColor[1] * GClearColor[3]) : GSkyHorizon.y;
		float clearB = GUseCustomClear ? (GClearColor[2] * GClearColor[3]) : GSkyHorizon.z;
		float clearA = GUseCustomClear ? GClearColor[3] : 1.0f;
#if UE59_FEAT_SHADOWS
		const float shadowTexel = 1.0f / (float)GShadowRes;
#else
		const float shadowTexel = 0.0f;
#endif
		static const float kZero4[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
		static const float kOne3[3]  = { 1.0f, 1.0f, 1.0f };

		// ---- Pass 1.5: Optional Planar Reflection Pass ----
#if UE59_FEAT_PLANAR_REFL
		if (GReflEnabled)
		{
			Mat4 mirrorY = M4Ident();
			mirrorY.m[5] = -1.0f;
			mirrorY.m[13] = 2.0f * GReflPlaneY;
			Mat4 reflView = M4Mul(GView, mirrorY);
			Mat4 reflVP = M4Mul(GProj, reflView);
			Vec3 reflEye = { GCamEye.x, 2.0f * GReflPlaneY - GCamEye.y, GCamEye.z };
			Vec3 reflFwd = { camFwd.x, -camFwd.y, camFwd.z };
			Vec3 reflRight = { camRight.x, -camRight.y, camRight.z };
			Vec3 reflUp = { camUp.x, -camUp.y, camUp.z };
			float reflClip[4] = { 0.0f, 1.0f, 0.0f, -GReflPlaneY };
			float reflP[4] = { GReflStrength, 1.0f / (float)GWidth, 1.0f / (float)GHeight, 0.0f };

			void* fp = nullptr;
			int reflFrameOff = WgpuAllocUniform(752, &fp);
			if (reflFrameOff >= 0)
			{
				WgpuPackFrameUniforms((float*)fp, reflVP, reflEye, ptPR, ptCI, spPR, spDC, spCI, spI,
					lightVP, shadowTexel, reflClip, reflP, GReflTint);
				ue59w_begin_pass(1, 0, clearR, clearG, clearB, clearA);
				drawSkyAndBackdropWgpu(reflVP, reflEye, reflFwd, reflRight, reflUp, aspect, true);
				drawScenePassWgpu(false, true, true, true, reflFrameOff, reflEye);
				ue59w_end_pass();
			}
		}
#endif

		// ---- Pass 2: Main Forward Scene (4x MSAA) ----
		void* mainFp = nullptr;
		int mainFrameOff = WgpuAllocUniform(752, &mainFp);
		if (mainFrameOff >= 0)
		{
#if UE59_FEAT_PLANAR_REFL
			float mainReflP[4] = { GReflStrength, 1.0f / (float)GWidth, 1.0f / (float)GHeight, GReflEnabled ? 1.0f : 0.0f };
			WgpuPackFrameUniforms((float*)mainFp, GViewProj, GCamEye, ptPR, ptCI, spPR, spDC, spCI, spI,
				lightVP, shadowTexel, kZero4, mainReflP, GReflTint);
#else
			WgpuPackFrameUniforms((float*)mainFp, GViewProj, GCamEye, ptPR, ptCI, spPR, spDC, spCI, spI,
				lightVP, shadowTexel, kZero4, kZero4, kOne3);
#endif
			ue59w_begin_pass(2, 0, clearR, clearG, clearB, clearA);
			drawSkyAndBackdropWgpu(GViewProj, GCamEye, camFwd, camRight, camUp, aspect, false);
			drawScenePassWgpu(false, false, false, false, mainFrameOff, GCamEye);
			drawScenePassWgpu(true, false, false, false, mainFrameOff, GCamEye);

			// 2e. GPU-Instanced Billboard Particles
#if UE59_FEAT_MOTES
			if (GPaperCount > 0 || GGlowCount > 0)
			{
				int vCursor = 0;
				if (GPaperCount > 0)
				{
					memcpy(GWgpuVfxCpu + vCursor, GPaperBuf, (size_t)GPaperCount * sizeof(UE59VfxBillboard));
					void* vp = nullptr;
					int uOff = WgpuAllocUniform(96, &vp);
					if (uOff >= 0)
					{
						float* f = (float*)vp;
						memcpy(f, GViewProj.m, 64);
						f[16] = camRight.x; f[17] = camRight.y; f[18] = camRight.z; f[19] = 1.0f;
						f[20] = camUp.x;    f[21] = camUp.y;    f[22] = camUp.z;    f[23] = 0.0f;
						ue59w_draw_vfx(uOff, vCursor * (int)sizeof(UE59VfxBillboard), GPaperCount, 0);
						GStatDraws++;
						GStatTris += 2 * GPaperCount;
					}
					vCursor += GPaperCount;
				}
				if (GGlowCount > 0)
				{
					memcpy(GWgpuVfxCpu + vCursor, GGlowBuf, (size_t)GGlowCount * sizeof(UE59VfxBillboard));
					void* vp = nullptr;
					int uOff = WgpuAllocUniform(96, &vp);
					if (uOff >= 0)
					{
						float* f = (float*)vp;
						memcpy(f, GViewProj.m, 64);
						f[16] = camRight.x; f[17] = camRight.y; f[18] = camRight.z; f[19] = 0.0f;
						f[20] = camUp.x;    f[21] = camUp.y;    f[22] = camUp.z;    f[23] = 0.0f;
						ue59w_draw_vfx(uOff, vCursor * (int)sizeof(UE59VfxBillboard), GGlowCount, 1);
						GStatDraws++;
						GStatTris += 2 * GGlowCount;
					}
				}
			}
#endif
			ue59w_end_pass();
		}

		// ---- Pass 3: Optional Dual-Kawase Bloom + Composite ----
#if UE59_FEAT_BLOOM
		{
			int sw = GWidth, sh = GHeight;
			int bw[4], bh[4];
			int cw = GWidth, ch = GHeight;
			for (int i = 0; i < 4; ++i)
			{
				cw = cw > 2 ? cw / 2 : 1;
				ch = ch > 2 ? ch / 2 : 1;
				bw[i] = cw; bh[i] = ch;
			}
			for (int i = 0; i < 4; ++i)
			{
				void* pp = nullptr;
				int uOff = WgpuAllocUniform(16, &pp);
				if (uOff >= 0)
				{
					float* f = (float*)pp;
					f[0] = 1.0f / (float)sw; f[1] = 1.0f / (float)sh;
					f[2] = (i == 0) ? 1.0f : 0.0f; f[3] = GBloomThreshold;
					ue59w_begin_pass(3, i, 0, 0, 0, 1);
					ue59w_draw_post(0, uOff, (i == 0) ? 0 : 1, (i == 0) ? 0 : (i - 1), 0);
					ue59w_end_pass();
					GStatDraws++;
				}
				sw = bw[i]; sh = bh[i];
			}
			for (int i = 2; i >= 0; --i)
			{
				void* pp = nullptr;
				int uOff = WgpuAllocUniform(16, &pp);
				if (uOff >= 0)
				{
					float* f = (float*)pp;
					f[0] = 1.0f / (float)bw[i + 1]; f[1] = 1.0f / (float)bh[i + 1];
					f[2] = 0.0f; f[3] = 0.0f;
					ue59w_begin_pass(4, i, 0, 0, 0, 1);
					ue59w_draw_post(1, uOff, 1, i + 1, 0);
					ue59w_end_pass();
					GStatDraws++;
				}
			}
			void* cp = nullptr;
			int cOff = WgpuAllocUniform(16, &cp);
			if (cOff >= 0)
			{
				float* f = (float*)cp;
				f[0] = 0.0f; f[1] = 0.0f; f[2] = GBloomIntensity; f[3] = 0.0f;
				ue59w_begin_pass(5, 0, 0, 0, 0, 0);
				ue59w_draw_post(2, cOff, 0, 0, 0);
				ue59w_end_pass();
				GStatDraws++;
			}
		}
#endif

#if UE59_FEAT_SKINNING
		if (dynSkinOff) free(dynSkinOff);
#endif

		ue59w_end_frame(
			GWgpuUniformCpu, GWgpuUniformCursor,
			GWgpuInstMatCpu, GWgpuInstCursor * 64,
			GWgpuInstColCpu, GWgpuInstCursor * 16,
#if UE59_FEAT_MOTES
			GWgpuVfxCpu, (GPaperCount + GGlowCount) * (int)sizeof(UE59VfxBillboard)
#else
			nullptr, 0
#endif
		);
	}
} // anonymous namespace

#endif // defined(__EMSCRIPTEN__) && UE59_WEB_BACKEND_WGPU
