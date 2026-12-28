// Copyright Call Me Sensei / Unreal Engine Fork Contributors.
// Unreal Engine components governed by LICENSE.txt.
//
// UE 5.9 Cross-Platform Tree-Grown Scene Core (ue59_scene_core.{wasm,so,dylib,a})
// Game-agnostic Tier 1 UnrealNano 3D WebGL2 / GLES 3.0 / OpenGL 3.3 Core forward renderer.
// Starts from a minimal seed and grows ONLY the #ifdef UE59_FEAT_* render passes proven required
// by Engine/Extras/AgentTools/ue59_auto_trim.py (Tree-Growing):
//   - UE59_FEAT_SHADOWS      : Hardware sampler2DShadow 8-tap IGN-rotated Poisson PCF shadows
//   - UE59_FEAT_BLOOM        : RGBA16F HDR framebuffer + 4-mip Dual-Kawase bloom + Filmic tonemap
//   - UE59_FEAT_MOTES        : GPU-instanced additive glow + alpha paper billboard particle passes
//   - UE59_FEAT_EMBED_BRIDGE : Cross-platform host telemetry (Web + Native callback)
//   - UE59_FEAT_SKINNING     : 80-bone GPU linear-blend skeletal skinning (main + shadow passes)
//   - UE59_FEAT_PLANAR_REFL  : Half-resolution mirrored planar reflections with Fresnel blending
//   - UE59_FEAT_LOD          : Multi-LOD (LOD0..LOD3) camera-distance mesh switching & bias
// Unused feature gates compile to 0 bytes; all slot tables grow dynamically (zero arbitrary caps).

#include "../include/ue59_scene_abi.h"

#ifndef UE59_FEAT_SHADOWS
#define UE59_FEAT_SHADOWS 1
#endif
#ifndef UE59_FEAT_BLOOM
#define UE59_FEAT_BLOOM 0
#endif
#ifndef UE59_FEAT_MOTES
#define UE59_FEAT_MOTES 1
#endif
#ifndef UE59_FEAT_EMBED_BRIDGE
#define UE59_FEAT_EMBED_BRIDGE 1
#endif
#ifndef UE59_FEAT_SKINNING
#define UE59_FEAT_SKINNING 0
#endif
#ifndef UE59_FEAT_PLANAR_REFL
#define UE59_FEAT_PLANAR_REFL 0
#endif
#ifndef UE59_FEAT_LOD
#define UE59_FEAT_LOD 0
#endif

// Web graphics backend selection (native Android/iOS/macOS/Linux always compile GLES3/GL33 only).
#if defined(__EMSCRIPTEN__)
#ifndef UE59_WEB_BACKEND_WGPU
#define UE59_WEB_BACKEND_WGPU 1
#endif
#ifndef UE59_WEB_BACKEND_GL2
#define UE59_WEB_BACKEND_GL2 1
#endif
#else
#undef UE59_WEB_BACKEND_WGPU
#define UE59_WEB_BACKEND_WGPU 0
#undef UE59_WEB_BACKEND_GL2
#define UE59_WEB_BACKEND_GL2 1
#endif

#if defined(__EMSCRIPTEN__)
#include <emscripten/emscripten.h>
#if UE59_WEB_BACKEND_GL2
#include <GLES3/gl3.h>
#include <emscripten/html5.h>
#endif
#elif defined(__ANDROID__)
#include <GLES3/gl3.h>
#include <android/log.h>
#elif defined(__APPLE__)
#include <TargetConditionals.h>
#if TARGET_OS_IPHONE
#include <OpenGLES/ES3/gl.h>
#else
#define GL_SILENCE_DEPRECATION
#include <OpenGL/gl3.h>
#define UE59_DESKTOP_GL33 1
#endif
#include <stdio.h>
#else
#include <GLES3/gl3.h>
#include <stdio.h>
#endif

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef GL_TEXTURE_MAX_ANISOTROPY_EXT
#define GL_TEXTURE_MAX_ANISOTROPY_EXT 0x84FE
#endif
#ifndef GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT
#define GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT 0x84FF
#endif

#if defined(__EMSCRIPTEN__) && UE59_WEB_BACKEND_WGPU
extern "C"
{
	extern int  ue59w_create_buffer(int usageBits, const void* dataPtr, int byteLen);
	extern void ue59w_update_buffer(int handle, int dstOff, const void* dataPtr, int byteLen);
}
#endif

namespace
{
	static constexpr float PI_F = 3.14159265359f;
	static constexpr float DEG2RAD = PI_F / 180.0f;

	// Sanity ceiling protecting dynamic realloc growth from corrupt/huge slot indices
	static constexpr int MAX_HARD_SLOTS = 65536;
	// GLSL uniform array sizes (guaranteed well within GLES 3.0 fragment uniform minimums)
	static constexpr int MAX_POINT_LIGHTS = 8;
	static constexpr int MAX_SPOT_LIGHTS = 4;
#if UE59_FEAT_SKINNING
	static constexpr int MAX_SKIN_BONES = 80;
#endif
#if UE59_FEAT_LOD
	static constexpr int MAX_LOD_LEVELS = 4;
#endif

	struct Vec3 { float x, y, z; };
	struct Mat4 { float m[16]; };

	static inline Vec3 V3(float x, float y, float z) { return { x, y, z }; }
	static inline Vec3 V3Sub(Vec3 a, Vec3 b) { return { a.x - b.x, a.y - b.y, a.z - b.z }; }
	static inline Vec3 V3Add(Vec3 a, Vec3 b) { return { a.x + b.x, a.y + b.y, a.z + b.z }; }
	static inline Vec3 V3Mul(Vec3 a, float s) { return { a.x * s, a.y * s, a.z * s }; }
	static inline float V3Dot(Vec3 a, Vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
	static inline Vec3 V3Cross(Vec3 a, Vec3 b)
	{
		return { a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x };
	}
	static inline Vec3 V3Norm(Vec3 a)
	{
		float l = sqrtf(V3Dot(a, a));
		return l > 1e-6f ? V3Mul(a, 1.0f / l) : V3(0.0f, 1.0f, 0.0f);
	}

	static Mat4 M4Ident() { Mat4 r = {}; r.m[0] = r.m[5] = r.m[10] = r.m[15] = 1.0f; return r; }

	static Mat4 M4Mul(const Mat4& a, const Mat4& b)
	{
		Mat4 r = {};
		for (int c = 0; c < 4; ++c)
			for (int row = 0; row < 4; ++row)
				r.m[c * 4 + row] =
					a.m[0 * 4 + row] * b.m[c * 4 + 0] +
					a.m[1 * 4 + row] * b.m[c * 4 + 1] +
					a.m[2 * 4 + row] * b.m[c * 4 + 2] +
					a.m[3 * 4 + row] * b.m[c * 4 + 3];
		return r;
	}

	static Mat4 M4LookAt(Vec3 eye, Vec3 tgt, Vec3 up)
	{
		Vec3 f = V3Norm(V3Sub(tgt, eye));
		Vec3 uIn = V3Norm(up);
		if (fabsf(V3Dot(f, uIn)) > 0.998f)
			uIn = (fabsf(f.z) < 0.9f) ? V3(0.0f, 0.0f, -1.0f) : V3(1.0f, 0.0f, 0.0f);
		Vec3 r = V3Norm(V3Cross(f, uIn));
		Vec3 u = V3Cross(r, f);
		Mat4 m = M4Ident();
		m.m[0] = r.x;  m.m[4] = r.y;  m.m[8]  = r.z;  m.m[12] = -V3Dot(r, eye);
		m.m[1] = u.x;  m.m[5] = u.y;  m.m[9]  = u.z;  m.m[13] = -V3Dot(u, eye);
		m.m[2] = -f.x; m.m[6] = -f.y; m.m[10] = -f.z; m.m[14] =  V3Dot(f, eye);
		return m;
	}

	static Mat4 M4Persp(float fovYDeg, float aspect, float zn, float zf)
	{
		float f = 1.0f / tanf(fovYDeg * 0.5f * DEG2RAD);
		Mat4 m = {};
		m.m[0] = f / aspect;
		m.m[5] = f;
		m.m[10] = (zf + zn) / (zn - zf);
		m.m[11] = -1.0f;
		m.m[14] = (2.0f * zf * zn) / (zn - zf);
		return m;
	}

	static Mat4 M4Ortho(float l, float r, float b, float t, float n, float f)
	{
		if (fabsf(r - l) < 1e-5f) { r = l + 1.0f; }
		if (fabsf(t - b) < 1e-5f) { t = b + 1.0f; }
		if (fabsf(f - n) < 1e-5f) { f = n + 1.0f; }
		Mat4 m = M4Ident();
		m.m[0] = 2.0f / (r - l);
		m.m[5] = 2.0f / (t - b);
		m.m[10] = -2.0f / (f - n);
		m.m[12] = -(r + l) / (r - l);
		m.m[13] = -(t + b) / (t - b);
		m.m[14] = -(f + n) / (f - n);
		return m;
	}

	static inline float Det3(const float* m)
	{
		return m[0] * (m[5] * m[10] - m[9] * m[6])
		     - m[4] * (m[1] * m[10] - m[9] * m[2])
		     + m[8] * (m[1] * m[6]  - m[5] * m[2]);
	}

#if UE59_WEB_BACKEND_GL2
	static void LogError(const char* tag, const char* msg)
	{
#if defined(__EMSCRIPTEN__)
		emscripten_log(EM_LOG_ERROR, "[UE59Scene] %s: %s", tag, msg);
#elif defined(__ANDROID__)
		__android_log_print(ANDROID_LOG_ERROR, "UE59Scene", "%s: %s", tag, msg);
#else
		fprintf(stderr, "[UE59Scene] %s: %s\n", tag, msg);
#endif
	}

	// ---- GLSL ES 3.00 Shaders (auto-patched to GLSL 330 core on macOS Desktop GL) ----

	// 1. Sky Dome Gradient (full-screen triangle, zero geometry)
	static const char* kSkyVS = R"(#version 300 es
precision highp float;
out vec2 v_ndc;
void main() {
	vec2 p = vec2((gl_VertexID == 1) ? 3.0 : -1.0, (gl_VertexID == 2) ? 3.0 : -1.0);
	v_ndc = p;
	gl_Position = vec4(p, 0.9999, 1.0);
})";

	static const char* kSkyFS = R"(#version 300 es
precision highp float;
in vec2 v_ndc;
uniform vec3 u_camFwd, u_camRight, u_camUp;
uniform float u_tanHalfFov, u_aspect;
uniform vec3 u_zenith, u_horizon;
out vec4 fragColor;
void main() {
	vec3 dir = normalize(u_camFwd + v_ndc.x * u_aspect * u_tanHalfFov * u_camRight + v_ndc.y * u_tanHalfFov * u_camUp);
	float h = smoothstep(0.0, 0.6, dir.y);
	vec3 col = mix(u_horizon, u_zenith, h);
#if UE59_FEAT_BLOOM
	col = col * (col * (col * 0.305306011 + 0.682171111) + 0.012522878);
	fragColor = vec4(max(col, vec3(0.0)), 1.0);
#else
	// Dither prevents 8-bit sky gradient banding
	float d = (fract(sin(dot(gl_FragCoord.xy, vec2(12.9898, 78.233))) * 43758.5453) - 0.5) / 255.0;
	fragColor = vec4(clamp(col + d, 0.0, 1.0), 1.0);
#endif
})";

	// 2. Dual-Layer Crossfading Panoramic Backdrop Cylinder
	static const char* kBackdropVS = R"(#version 300 es
precision highp float;
layout(location = 0) in vec3 a_pos;
layout(location = 2) in vec2 a_uv;
uniform mat4 u_viewProj;
uniform vec3 u_camPos;
out vec2 v_uv;
void main() {
	v_uv = a_uv;
	gl_Position = u_viewProj * vec4(a_pos + u_camPos, 1.0);
})";

	static const char* kBackdropFS = R"(#version 300 es
precision highp float;
in vec2 v_uv;
uniform sampler2D u_texA;
uniform sampler2D u_texB;
uniform float u_blendB;
uniform int u_hasB;
out vec4 fragColor;
void main() {
	vec3 col = texture(u_texA, v_uv).rgb;
	if (u_hasB != 0 && u_blendB > 0.001) {
		vec3 colB = texture(u_texB, v_uv).rgb;
		col = mix(col, colB, u_blendB);
	}
#if UE59_FEAT_BLOOM
	col = col * (col * (col * 0.305306011 + 0.682171111) + 0.012522878);
#endif
	// Smooth vertical fade at top edge (v_uv.y = 0 at top -> 1 at bottom) into the sky dome
	float alpha = smoothstep(0.0, 0.12, v_uv.y);
	fragColor = vec4(col, alpha);
})";

#if UE59_FEAT_SHADOWS
	// 3. Hardware Shadow Map Pass (instanced, supports alpha-cutout net shadows)
	static const char* kShadowVS = R"(#version 300 es
precision highp float;
layout(location = 0) in vec3 a_pos;
layout(location = 2) in vec2 a_uv;
layout(location = 3) in vec4 a_m0;
layout(location = 4) in vec4 a_m1;
layout(location = 5) in vec4 a_m2;
layout(location = 6) in vec4 a_m3;
uniform mat4 u_lightVP;
out vec2 v_uv;
void main() {
	mat4 M = mat4(a_m0, a_m1, a_m2, a_m3);
	v_uv = a_uv;
	gl_Position = u_lightVP * (M * vec4(a_pos, 1.0));
})";

#if UE59_FEAT_SKINNING
	static const char* kShadowSkinnedVS = R"(#version 300 es
precision highp float;
layout(location = 0) in vec3 a_pos;
layout(location = 2) in vec2 a_uv;
layout(location = 3) in vec4 a_m0;
layout(location = 4) in vec4 a_m1;
layout(location = 5) in vec4 a_m2;
layout(location = 6) in vec4 a_m3;
layout(location = 8) in uvec4 a_joints;
layout(location = 9) in vec4 a_weights;
uniform mat4 u_lightVP;
uniform vec4 u_bones[240];
out vec2 v_uv;
void main() {
	vec4 w = a_weights;
	float wsum = w.x + w.y + w.z + w.w;
	w = (wsum > 1e-4) ? (w / wsum) : vec4(1.0, 0.0, 0.0, 0.0);
	int j0 = min(int(a_joints.x), 79) * 3;
	int j1 = min(int(a_joints.y), 79) * 3;
	int j2 = min(int(a_joints.z), 79) * 3;
	int j3 = min(int(a_joints.w), 79) * 3;
	vec4 r0 = w.x * u_bones[j0]     + w.y * u_bones[j1]     + w.z * u_bones[j2]     + w.w * u_bones[j3];
	vec4 r1 = w.x * u_bones[j0 + 1] + w.y * u_bones[j1 + 1] + w.z * u_bones[j2 + 1] + w.w * u_bones[j3 + 1];
	vec4 r2 = w.x * u_bones[j0 + 2] + w.y * u_bones[j1 + 2] + w.z * u_bones[j2 + 2] + w.w * u_bones[j3 + 2];
	vec4 p = vec4(a_pos, 1.0);
	vec3 sp = vec3(dot(r0, p), dot(r1, p), dot(r2, p));
	mat4 M = mat4(a_m0, a_m1, a_m2, a_m3);
	v_uv = a_uv;
	gl_Position = u_lightVP * (M * vec4(sp, 1.0));
})";
#endif

	static const char* kShadowFS = R"(#version 300 es
precision highp float;
in vec2 v_uv;
uniform sampler2D u_albedo;
uniform float u_alphaTest;
void main() {
	if (u_alphaTest > 0.0) {
		float a = texture(u_albedo, v_uv).a;
		if (a < u_alphaTest) discard;
	}
})";
#endif

	// 4. Stylized Outdoor Anime PBR / ToonLab-Grade Surface Shader (Instanced)
	static const char* kSceneVS = R"(#version 300 es
precision highp float;
layout(location = 0) in vec3 a_pos;
layout(location = 1) in vec3 a_norm;
layout(location = 2) in vec2 a_uv;
layout(location = 3) in vec4 a_m0;
layout(location = 4) in vec4 a_m1;
layout(location = 5) in vec4 a_m2;
layout(location = 6) in vec4 a_m3;
layout(location = 7) in vec4 a_instColor;
layout(location = 10) in vec4 a_vcolor;
uniform mat4 u_viewProj;
#if UE59_FEAT_SHADOWS
uniform mat4 u_lightVP;
out vec4 v_lightPos;
#endif
out vec3 v_worldPos;
out vec3 v_worldNorm;
out vec2 v_uv;
out vec4 v_instColor;
void main() {
	mat4 M = mat4(a_m0, a_m1, a_m2, a_m3);
	vec4 wp = M * vec4(a_pos, 1.0);
	v_worldPos = wp.xyz;
	// Exact cofactor normal matrix (safe for arbitrary non-uniform & mirrored scales)
	mat3 N3 = mat3(
		cross(M[1].xyz, M[2].xyz),
		cross(M[2].xyz, M[0].xyz),
		cross(M[0].xyz, M[1].xyz)
	);
	if (dot(M[0].xyz, N3[0]) < 0.0) N3 = -N3;
	vec3 wn = N3 * a_norm;
	v_worldNorm = (dot(wn, wn) > 1e-12) ? normalize(wn) : vec3(0.0, 1.0, 0.0);
	v_uv = a_uv;
	v_instColor = a_instColor * a_vcolor;
#if UE59_FEAT_SHADOWS
	v_lightPos = u_lightVP * vec4(wp.xyz + v_worldNorm * 0.025, 1.0);
#endif
	gl_Position = u_viewProj * wp;
})";

#if UE59_FEAT_SKINNING
	static const char* kSceneSkinnedVS = R"(#version 300 es
precision highp float;
layout(location = 0) in vec3 a_pos;
layout(location = 1) in vec3 a_norm;
layout(location = 2) in vec2 a_uv;
layout(location = 3) in vec4 a_m0;
layout(location = 4) in vec4 a_m1;
layout(location = 5) in vec4 a_m2;
layout(location = 6) in vec4 a_m3;
layout(location = 7) in vec4 a_instColor;
layout(location = 8) in uvec4 a_joints;
layout(location = 9) in vec4 a_weights;
layout(location = 10) in vec4 a_vcolor;
uniform mat4 u_viewProj;
uniform vec4 u_bones[240];
#if UE59_FEAT_SHADOWS
uniform mat4 u_lightVP;
out vec4 v_lightPos;
#endif
out vec3 v_worldPos;
out vec3 v_worldNorm;
out vec2 v_uv;
out vec4 v_instColor;
void main() {
	vec4 w = a_weights;
	float wsum = w.x + w.y + w.z + w.w;
	w = (wsum > 1e-4) ? (w / wsum) : vec4(1.0, 0.0, 0.0, 0.0);
	int j0 = min(int(a_joints.x), 79) * 3;
	int j1 = min(int(a_joints.y), 79) * 3;
	int j2 = min(int(a_joints.z), 79) * 3;
	int j3 = min(int(a_joints.w), 79) * 3;
	vec4 r0 = w.x * u_bones[j0]     + w.y * u_bones[j1]     + w.z * u_bones[j2]     + w.w * u_bones[j3];
	vec4 r1 = w.x * u_bones[j0 + 1] + w.y * u_bones[j1 + 1] + w.z * u_bones[j2 + 1] + w.w * u_bones[j3 + 1];
	vec4 r2 = w.x * u_bones[j0 + 2] + w.y * u_bones[j1 + 2] + w.z * u_bones[j2 + 2] + w.w * u_bones[j3 + 2];
	vec4 p = vec4(a_pos, 1.0);
	vec3 sp = vec3(dot(r0, p), dot(r1, p), dot(r2, p));
	vec3 sn = vec3(dot(r0.xyz, a_norm), dot(r1.xyz, a_norm), dot(r2.xyz, a_norm));
	mat4 M = mat4(a_m0, a_m1, a_m2, a_m3);
	vec4 wp = M * vec4(sp, 1.0);
	v_worldPos = wp.xyz;
	mat3 N3 = mat3(
		cross(M[1].xyz, M[2].xyz),
		cross(M[2].xyz, M[0].xyz),
		cross(M[0].xyz, M[1].xyz)
	);
	if (dot(M[0].xyz, N3[0]) < 0.0) N3 = -N3;
	vec3 wn = N3 * sn;
	v_worldNorm = (dot(wn, wn) > 1e-12) ? normalize(wn) : vec3(0.0, 1.0, 0.0);
	v_uv = a_uv;
	v_instColor = a_instColor * a_vcolor;
#if UE59_FEAT_SHADOWS
	v_lightPos = u_lightVP * vec4(wp.xyz + v_worldNorm * 0.025, 1.0);
#endif
	gl_Position = u_viewProj * wp;
})";
#endif

	static const char* kSceneFS = R"(#version 300 es
precision highp float;
precision highp sampler2D;
#if UE59_FEAT_SHADOWS
precision highp sampler2DShadow;
#endif

in vec3 v_worldPos;
in vec3 v_worldNorm;
in vec2 v_uv;
in vec4 v_instColor;
#if UE59_FEAT_SHADOWS
in vec4 v_lightPos;
uniform sampler2DShadow u_shadowMap;
uniform float u_shadowTexel;
#endif
#if UE59_FEAT_PLANAR_REFL
uniform sampler2D u_reflTex;
uniform vec4 u_clipPlane;
uniform vec4 u_reflParams; // x=strength, y=invW, z=invH, w=active
uniform vec3 u_reflTint;
#endif

uniform sampler2D u_albedo;
uniform sampler2D u_normalMap;
uniform sampler2D u_mrMap;
uniform sampler2D u_emissiveMap;
uniform int u_hasTex;
uniform int u_texSrgb;
uniform ivec4 u_mapFlags; // x=hasNormal, y=hasMR, z=hasEmissive, w=emissiveSrgb
uniform float u_normalScale;
uniform int u_matFlags;
uniform vec4 u_baseColor;
uniform vec4 u_uvXform;
uniform float u_roughness;
uniform float u_metalness;
uniform vec3 u_emissiveColor;
uniform float u_emissiveIntensity;
uniform float u_alphaTest;
uniform float u_time;

uniform vec3 u_camPos;
uniform vec3 u_sunDir;
uniform vec3 u_sunColor;
uniform float u_sunIntensity;
uniform vec3 u_ambColor;
uniform float u_ambIntensity;
uniform vec3 u_skyColor;
uniform vec4 u_fogColorMode;
uniform vec3 u_fogParams;

uniform vec4 u_ptPosRange[8];
uniform vec4 u_ptColInt[8];
uniform vec4 u_spPosRange[4];
uniform vec4 u_spDirCosO[4];
uniform vec4 u_spColInt[4];
uniform float u_spCosI[4];

out vec4 fragColor;

vec3 safeNorm(vec3 v, vec3 fb) {
	float d = dot(v, v);
	return (d > 1e-10) ? (v * inversesqrt(d)) : fb;
}

vec3 srgbToLinear(vec3 c) {
	return c * (c * (c * 0.305306011 + 0.682171111) + 0.012522878);
}

vec3 linearToSrgb(vec3 c) {
	c = max(c, vec3(0.0));
	return pow(c, vec3(1.0 / 2.2));
}

// Fast value noise for stylized park lawn & anime water
float hash21(vec2 p) {
	p = fract(p * vec2(123.34, 456.21));
	p += dot(p, p + 45.32);
	return fract(p.x * p.y);
}

float vnoise(vec2 p) {
	vec2 i = floor(p);
	vec2 f = fract(p);
	f = f * f * (3.0 - 2.0 * f);
	float a = hash21(i);
	float b = hash21(i + vec2(1.0, 0.0));
	float c = hash21(i + vec2(0.0, 1.0));
	float d = hash21(i + vec2(1.0, 1.0));
	return mix(mix(a, b, f.x), mix(c, d, f.x), f.y);
}

float fbm2(vec2 p) {
	float v = 0.55 * vnoise(p);
	v += 0.30 * vnoise(p * 2.13 + vec2(17.1, 9.2));
	v += 0.15 * vnoise(p * 4.61 + vec2(3.7, 29.4));
	return v;
}

#if UE59_FEAT_SHADOWS
// 8-tap IGN-rotated Poisson-disk hardware PCF shadow
float sampleSunShadow(vec4 lp) {
	vec3 sc = lp.xyz / lp.w * 0.5 + 0.5;
	if (sc.x <= 0.002 || sc.x >= 0.998 || sc.y <= 0.002 || sc.y >= 0.998 || sc.z >= 1.0) return 1.0;
	float z = sc.z - 0.0005;
	float ang = fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715)))) * 6.2831853;
	float ca = cos(ang), sa = sin(ang);
	mat2 rot = mat2(ca, -sa, sa, ca);
	float r = u_shadowTexel * 1.85;
	float sum = 0.0;
	const vec2 kPoisson[8] = vec2[8](
		vec2(-0.613,  0.617), vec2( 0.170, -0.040),
		vec2(-0.299,  0.791), vec2( 0.645,  0.532),
		vec2(-0.818, -0.130), vec2( 0.366, -0.715),
		vec2(-0.275, -0.627), vec2( 0.854, -0.178)
	);
	for (int i = 0; i < 8; ++i) {
		vec2 o = rot * kPoisson[i] * r;
		sum += texture(u_shadowMap, vec3(sc.xy + o, z));
	}
	return sum * 0.125;
}
#endif

void main() {
#if UE59_FEAT_PLANAR_REFL
	if (u_clipPlane.w != 0.0 || dot(u_clipPlane.xyz, u_clipPlane.xyz) > 0.0) {
		if (dot(v_worldPos, u_clipPlane.xyz) + u_clipPlane.w < 0.0) discard;
	}
#endif

	bool isAlphaCutout = (u_matFlags & 1) != 0;
	bool isTranslucent = (u_matFlags & 2) != 0;
	bool isDoubleSided = (u_matFlags & 4) != 0;
	bool recvShadow    = (u_matFlags & 8) != 0;
	bool isGroundLawn  = (u_matFlags & 16) != 0;
	bool isUnlit       = (u_matFlags & 32) != 0;
	bool isAdditive    = (u_matFlags & 64) != 0;
	bool noTonemap     = (u_matFlags & 256) != 0;
	bool isWater       = (u_matFlags & 512) != 0;
	bool isPlanarRefl  = (u_matFlags & 2048) != 0;
	bool isPackedAlpha = (u_matFlags & 4096) != 0;

	vec2 uv = v_uv * u_uvXform.zw + u_uvXform.xy;
	vec4 texel;
	if (u_hasTex == 0) {
		texel = vec4(1.0);
	} else if (isPackedAlpha) {
		ivec2 tsz = textureSize(u_albedo, 0);
		float hx = 1.0 / max(float(tsz.x), 2.0);
		float cx = clamp(uv.x, hx, 1.0 - hx) * 0.5;
		vec3 pRgb = texture(u_albedo, vec2(cx, uv.y)).rgb;
		float pMatte = texture(u_albedo, vec2(cx + 0.5, uv.y)).r;
		texel = vec4(pRgb, smoothstep(0.06, 0.94, pMatte));
	} else {
		texel = texture(u_albedo, uv);
	}
	float rawAlpha = texel.a * u_baseColor.a * v_instColor.a;
	if (isAlphaCutout && rawAlpha < u_alphaTest) discard;
	float outAlpha = (isTranslucent || isAdditive) ? clamp(rawAlpha, 0.0, 1.0) : 1.0;

	vec3 albedo = (u_hasTex != 0 && u_texSrgb != 0) ? srgbToLinear(texel.rgb) : texel.rgb;
	albedo *= u_baseColor.rgb * v_instColor.rgb;

	if (isGroundLawn) {
		float macro = fbm2(v_worldPos.xz * 0.14);
		float mid   = fbm2(v_worldPos.xz * 0.72 + vec2(4.3, 1.9));
		float blade = vnoise(v_worldPos.xz * 6.5);
		vec3 grassCool = vec3(0.085, 0.165, 0.082);
		vec3 grassWarm = vec3(0.155, 0.255, 0.105);
		vec3 grassTip  = vec3(0.225, 0.315, 0.130);
		vec3 g = mix(grassCool, grassWarm, smoothstep(0.22, 0.78, macro * 0.7 + mid * 0.3));
		g = mix(g, grassTip, smoothstep(0.58, 0.92, blade) * 0.38);
		float dist = length(v_worldPos.xz - u_camPos.xz);
		float distFade = smoothstep(22.0, 68.0, dist);
		albedo = mix(g, mix(grassCool, grassWarm, 0.45), distFade * 0.55);
	}

	vec3 emissiveTerm = u_emissiveColor * u_emissiveIntensity;
	if (u_mapFlags.z != 0) {
		vec3 emTex = texture(u_emissiveMap, uv).rgb;
		if (u_mapFlags.w != 0) emTex = srgbToLinear(emTex);
		emissiveTerm *= emTex;
	}

	if (isUnlit) {
		vec3 outC = albedo + emissiveTerm;
		if (u_fogColorMode.w > 0.5 && !noTonemap) {
			float fd = length(u_camPos - v_worldPos);
			float ff = (u_fogColorMode.w < 1.5)
				? clamp((fd - u_fogParams.x) / max(u_fogParams.y - u_fogParams.x, 0.001), 0.0, 1.0)
				: (1.0 - exp(-(fd * u_fogParams.z) * (fd * u_fogParams.z)));
			outC = isAdditive ? (outC * (1.0 - ff)) : mix(outC, u_fogColorMode.rgb, ff);
		}
#if UE59_FEAT_BLOOM
		if (noTonemap && u_texSrgb == 0) outC = srgbToLinear(clamp(outC, 0.0, 1.0));
		fragColor = vec4(max(outC, vec3(0.0)), outAlpha);
#else
		fragColor = vec4((noTonemap && u_texSrgb == 0) ? clamp(outC, 0.0, 1.0) : linearToSrgb(outC), outAlpha);
#endif
		return;
	}

	vec3 N = safeNorm(v_worldNorm, vec3(0.0, 1.0, 0.0));
	if ((isDoubleSided || isAlphaCutout || isTranslucent || isAdditive) && !gl_FrontFacing) N = -N;

	// Optional tangentless Schuler screen-space cotangent normal mapping
	if (u_mapFlags.x != 0) {
		vec3 mapN = texture(u_normalMap, uv).xyz * 2.0 - 1.0;
		mapN.xy *= u_normalScale;
		vec3 dp1 = dFdx(v_worldPos);
		vec3 dp2 = dFdy(v_worldPos);
		vec2 duv1 = dFdx(uv);
		vec2 duv2 = dFdy(uv);
		vec3 dp2perp = cross(dp2, N);
		vec3 dp1perp = cross(N, dp1);
		vec3 T = dp2perp * duv1.x + dp1perp * duv2.x;
		vec3 B = dp2perp * duv1.y + dp1perp * duv2.y;
		float invmax = max(dot(T, T), dot(B, B));
		if (invmax > 1e-10) {
			float s = inversesqrt(invmax);
			N = safeNorm(mat3(T * s, B * s, N) * mapN, N);
		}
	}

	vec3 V = safeNorm(u_camPos - v_worldPos, vec3(0.0, 0.0, 1.0));
	vec3 L = safeNorm(u_sunDir, vec3(0.0, 1.0, 0.0));

	if (isWater) {
		// Stylized anime water: dual-scrolling ripples + caustic glints + fresnel sky sheen
		vec2 wp1 = v_worldPos.xz * 1.45 + vec2(u_time * 0.32, u_time * 0.18);
		vec2 wp2 = v_worldPos.xz * 2.35 - vec2(u_time * 0.24, -u_time * 0.28);
		float h0 = fbm2(wp1);
		float h1 = fbm2(wp2);
		float caustic = smoothstep(0.60, 0.88, (h0 + h1) * 0.58);
		N = safeNorm(N + vec3((h0 - 0.5) * 0.26, 0.0, (h1 - 0.5) * 0.26), vec3(0.0, 1.0, 0.0));
		float fres = pow(1.0 - max(dot(N, V), 0.0), 3.0);
		albedo = mix(albedo, mix(albedo * 1.35, u_skyColor, 0.55), fres * 0.55);
		albedo += u_sunColor * caustic * 0.14;
	}

	vec3 H = safeNorm(V + L, N);

	float NdotL = dot(N, L);
	float NdotV = max(dot(N, V), 0.001);
	float NdotH = max(dot(N, H), 0.0);

	float shadow = 1.0;
#if UE59_FEAT_SHADOWS
	if (recvShadow) {
		float rawSh = sampleSunShadow(v_lightPos);
		shadow = mix(1.0, rawSh, 0.78);
	}
#endif

	// Optional glTF 2.0 MetallicRoughness / AO map (R=AO, G=Roughness, B=Metalness)
	float rough = clamp(u_roughness, 0.08, 1.0);
	float metal = clamp(u_metalness, 0.0, 1.0);
	float ao = 1.0;
	if (u_mapFlags.y != 0) {
		vec3 mr = texture(u_mrMap, uv).rgb;
		ao = clamp(mr.r, 0.0, 1.0);
		rough = clamp(rough * mr.g, 0.08, 1.0);
		metal = clamp(metal * mr.b, 0.0, 1.0);
	}

	// Stylized anime outdoor diffuse: crisp lit side with soft shadow-lift terminator
	float wrapDiffuse = clamp((NdotL + 0.12) / 1.12, 0.0, 1.0);
	float litTerm = smoothstep(0.0, 0.18, wrapDiffuse) * (0.28 + 0.72 * max(NdotL, 0.0));
	float directMask = litTerm * shadow;

	// Energy-conserving specular (GGX approximation matching ToonLab DirectBRDFSpecular)
	float a = rough * rough;
	float a2 = a * a;
	float dDen = (NdotH * NdotH) * (a2 - 1.0) + 1.0;
	float specD = a2 / (3.14159265 * dDen * dDen + 1e-4);
	vec3 F0 = mix(vec3(0.04), albedo, metal);
	vec3 F = F0 + (1.0 - F0) * pow(1.0 - max(dot(H, V), 0.0), 5.0);
	vec3 spec = (specD * 0.25) * F * max(NdotL, 0.0) * shadow * u_sunColor * (u_sunIntensity * 0.42);

	vec3 diffAlbedo = albedo * (1.0 - metal * 0.75);
	vec3 directSun = diffAlbedo * u_sunColor * (u_sunIntensity * 0.48) * directMask;

	// Cool-sky / warm-bounce hemisphere ambient + ToonLab shadowLift
	float hemi = N.y * 0.5 + 0.5;
	vec3 ambGround = u_ambColor * 0.48;
	vec3 ambSky = mix(u_ambColor, u_skyColor, 0.35);
	vec3 ambient = diffAlbedo * mix(ambGround, ambSky, hemi) * (u_ambIntensity * 0.92 + 0.20) * ao;
	ambient += diffAlbedo * u_skyColor * (1.0 - directMask) * 0.10 * ao;

	// Subtle rim accent on curved silhouettes
	float rim = pow(1.0 - NdotV, 3.2) * (0.35 + 0.65 * max(dot(N, L) * 0.5 + 0.5, 0.0));
	vec3 rimCol = mix(u_skyColor, u_sunColor, 0.65) * rim * (0.08 + 0.12 * (1.0 - rough)) * (u_sunIntensity * 0.35);

	vec3 lighting = directSun + spec + ambient + rimCol;

	// Dynamic Point Lights
	for (int i = 0; i < 8; ++i) {
		float intensity = u_ptColInt[i].w;
		if (intensity <= 0.001) continue;
		vec3 toL = u_ptPosRange[i].xyz - v_worldPos;
		float d2 = dot(toL, toL);
		float range = u_ptPosRange[i].w;
		if (d2 >= range * range) continue;
		float d = sqrt(d2);
		vec3 pL = toL / max(d, 0.001);
		float att = clamp(1.0 - d / range, 0.0, 1.0);
		att = att * att / (1.0 + 0.25 * d2);
		float pNdL = max(dot(N, pL), 0.0);
		lighting += diffAlbedo * u_ptColInt[i].rgb * (intensity * 0.22 * att * pNdL);
	}

	// Dynamic Spot Lights
	for (int i = 0; i < 4; ++i) {
		float intensity = u_spColInt[i].w;
		if (intensity <= 0.001) continue;
		vec3 toL = u_spPosRange[i].xyz - v_worldPos;
		float d2 = dot(toL, toL);
		float range = u_spPosRange[i].w;
		if (d2 >= range * range) continue;
		float d = sqrt(d2);
		vec3 sL = toL / max(d, 0.001);
		float cone = dot(-sL, safeNorm(u_spDirCosO[i].xyz, vec3(0.0, -1.0, 0.0)));
		float spot = smoothstep(u_spDirCosO[i].w, u_spCosI[i], cone);
		if (spot <= 0.001) continue;
		float att = clamp(1.0 - d / range, 0.0, 1.0);
		att = att * att / (1.0 + 0.04 * d2);
		float sNdL = max(dot(N, sL), 0.0);
		lighting += diffAlbedo * u_spColInt[i].rgb * (intensity * 0.045 * att * spot * sNdL);
	}

#if UE59_FEAT_PLANAR_REFL
	if (u_reflParams.w > 0.5 && (isPlanarRefl || isWater)) {
		vec2 ruv = gl_FragCoord.xy * u_reflParams.yz;
		if (isWater) ruv += N.xz * 0.025;
		ruv = clamp(ruv, vec2(0.002), vec2(0.998));
		vec3 reflCol = texture(u_reflTex, ruv).rgb;
#if !UE59_FEAT_BLOOM
		reflCol = srgbToLinear(reflCol);
#endif
		float rFres = clamp(0.18 + 0.82 * pow(1.0 - NdotV, 4.0), 0.0, 1.0);
		float rAmt = clamp(u_reflParams.x * rFres * (1.0 - rough * 0.65), 0.0, 0.92);
		lighting = mix(lighting, reflCol * u_reflTint, rAmt);
	}
#endif

	// Emissive
	lighting += emissiveTerm;

	vec3 col = lighting;
	if (!noTonemap) {
		col = lighting * 1.04;
		float luma = dot(col, vec3(0.2126, 0.7152, 0.0722));
		col = mix(vec3(luma), col, 1.06);
		col = col / (1.0 + max(col - vec3(0.88), vec3(0.0)) * 0.55);
	}

	// Distance Fog (linear or exp2)
	if (u_fogColorMode.w > 0.5) {
		float fd = length(u_camPos - v_worldPos);
		float ff = (u_fogColorMode.w < 1.5)
			? clamp((fd - u_fogParams.x) / max(u_fogParams.y - u_fogParams.x, 0.001), 0.0, 1.0)
			: (1.0 - exp(-(fd * u_fogParams.z) * (fd * u_fogParams.z)));
		col = isAdditive ? (col * (1.0 - ff)) : mix(col, u_fogColorMode.rgb, ff);
	}

#if UE59_FEAT_BLOOM
	fragColor = vec4(max(col, vec3(0.0)), outAlpha);
#else
	fragColor = vec4(linearToSrgb(col), outAlpha);
#endif
})";

#if UE59_FEAT_MOTES
	// 5. GPU-Instanced Billboard Particles (Additive Glow + Alpha Paper/Confetti/Dust)
	static const char* kVfxVS = R"(#version 300 es
precision highp float;
layout(location = 0) in vec2 a_corner;     // [-0.5, 0.5] quad
layout(location = 1) in vec3 a_pos;        // instance center
layout(location = 2) in vec3 a_sizeAngle;  // sizeX, sizeY, angle
layout(location = 3) in vec4 a_color;      // rgba
uniform mat4 u_viewProj;
uniform vec3 u_camRight;
uniform vec3 u_camUp;
out vec2 v_uv;
out vec4 v_color;
void main() {
	float c = cos(a_sizeAngle.z), s = sin(a_sizeAngle.z);
	vec2 q = a_corner * a_sizeAngle.xy;
	vec2 rq = vec2(q.x * c - q.y * s, q.x * s + q.y * c);
	vec3 wp = a_pos + u_camRight * rq.x + u_camUp * rq.y;
	v_uv = a_corner * 2.0; // [-1, 1]
	v_color = a_color;
	gl_Position = u_viewProj * vec4(wp, 1.0);
})";

	static const char* kVfxFS = R"(#version 300 es
precision highp float;
in vec2 v_uv;
in vec4 v_color;
uniform int u_mode; // 0 = radial additive glow, 1 = paper shard/dust
out vec4 fragColor;
void main() {
	if (u_mode == 0) {
		float r2 = dot(v_uv, v_uv);
		if (r2 > 1.0) discard;
		float g = exp(-r2 * 4.2) * (1.0 - r2);
		fragColor = vec4(v_color.rgb * g, g * v_color.a);
	} else {
		// Soft-edged shard (confetti) or soft puff (dust when alpha < 0.75)
		float a = v_color.a;
		if (a < 0.75) {
			float r2 = dot(v_uv, v_uv);
			if (r2 > 1.0) discard;
			float soft = (1.0 - r2) * (1.0 - r2);
			fragColor = vec4(v_color.rgb, soft * a);
		} else {
			fragColor = vec4(v_color.rgb, a);
		}
	}
})";
#endif

#if UE59_FEAT_BLOOM
	// 6. Optional Dual-Kawase Bloom + Filmic sRGB Composite (0 B when UE59_FEAT_BLOOM=0)
	static const char* kFullVS = R"(#version 300 es
precision highp float;
out vec2 v_uv;
void main() {
	vec2 p = vec2((gl_VertexID == 1) ? 3.0 : -1.0, (gl_VertexID == 2) ? 3.0 : -1.0);
	v_uv = p * 0.5 + 0.5;
	gl_Position = vec4(p, 0.0, 1.0);
})";

	static const char* kBloomDownFS = R"(#version 300 es
precision highp float;
in vec2 v_uv;
uniform sampler2D u_tex;
uniform vec2 u_texel;
uniform int u_first;
uniform float u_threshold;
out vec4 fragColor;
void main() {
	vec3 c = texture(u_tex, v_uv).rgb * 4.0;
	c += texture(u_tex, v_uv + u_texel * vec2(-1.0, -1.0)).rgb;
	c += texture(u_tex, v_uv + u_texel * vec2( 1.0, -1.0)).rgb;
	c += texture(u_tex, v_uv + u_texel * vec2(-1.0,  1.0)).rgb;
	c += texture(u_tex, v_uv + u_texel * vec2( 1.0,  1.0)).rgb;
	c *= 0.125;
	if (u_first != 0) {
		float br = max(c.r, max(c.g, c.b));
		float soft = clamp((br - u_threshold) / 0.55, 0.0, 1.0);
		c *= soft * soft;
	}
	fragColor = vec4(c, 1.0);
})";

	static const char* kBloomUpFS = R"(#version 300 es
precision highp float;
in vec2 v_uv;
uniform sampler2D u_tex;
uniform vec2 u_texel;
out vec4 fragColor;
void main() {
	vec3 c = texture(u_tex, v_uv + u_texel * vec2(-1.0,  0.0)).rgb * 2.0;
	c += texture(u_tex, v_uv + u_texel * vec2( 1.0,  0.0)).rgb * 2.0;
	c += texture(u_tex, v_uv + u_texel * vec2( 0.0, -1.0)).rgb * 2.0;
	c += texture(u_tex, v_uv + u_texel * vec2( 0.0,  1.0)).rgb * 2.0;
	c += texture(u_tex, v_uv + u_texel * vec2(-1.0, -1.0)).rgb;
	c += texture(u_tex, v_uv + u_texel * vec2( 1.0, -1.0)).rgb;
	c += texture(u_tex, v_uv + u_texel * vec2(-1.0,  1.0)).rgb;
	c += texture(u_tex, v_uv + u_texel * vec2( 1.0,  1.0)).rgb;
	fragColor = vec4(c * (1.0 / 12.0), 1.0);
})";

	static const char* kCompositeFS = R"(#version 300 es
precision highp float;
in vec2 v_uv;
uniform sampler2D u_scene;
uniform sampler2D u_bloom;
uniform float u_intensity;
out vec4 fragColor;
void main() {
	vec4 sc = texture(u_scene, v_uv);
	vec3 bl = max(texture(u_bloom, v_uv).rgb * u_intensity, vec3(0.0));
	float a = clamp(sc.a, 0.0, 1.0);
	if (a > 0.999) {
		vec3 col = pow(max(sc.rgb + bl, vec3(0.0)), vec3(1.0 / 2.2));
		fragColor = vec4(clamp(col, 0.0, 1.0), 1.0);
	} else {
		// Exact premultiplied sRGB composite + additive bloom glow over transparent canvas
		vec3 straight = (a > 1e-4) ? max(sc.rgb / a, vec3(0.0)) : vec3(0.0);
		vec3 srgbPremul = pow(straight, vec3(1.0 / 2.2)) * a;
		vec3 bloomSrgb = pow(bl, vec3(1.0 / 2.2));
		fragColor = vec4(clamp(srgbPremul + bloomSrgb, 0.0, 1.0), a);
	}
})";
#endif // UE59_FEAT_BLOOM
#endif // UE59_WEB_BACKEND_GL2

	// ---- Runtime State (Dynamically Growable POD Tables — Zero Arbitrary Caps, Zero STL) ----

	struct MeshLod
	{
		uint32_t vao;
		uint32_t vbo;
		uint32_t ibo;
		uint32_t colorVbo;
		int vertCount;
		int indexCount;
		bool isU32;
		int dynamicVerts;
		int colorDynamic;
		bool valid;
	};

	struct MeshSlot
	{
#if UE59_FEAT_LOD
		MeshLod lods[MAX_LOD_LEVELS];
		float lodDistSq[3];
#else
		MeshLod lods[1];
#endif
		bool skinned;
		bool valid;
	};

	struct TexSlot
	{
		uint32_t id;
		int w, h;
		uint32_t flags;
		bool valid;
	};

	struct MatSlot
	{
		int texSlot;
		int normalTexSlot;
		int mrTexSlot;
		int emissiveTexSlot;
		float normalScale;
		uint32_t flags;
		float base[4];
		float uvXform[4];
		float roughness;
		float metalness;
		float emissive[3];
		float emissiveIntensity;
		float alphaTest;
		int renderOrder;
		bool valid;
	};

	struct InstanceSlot
	{
		int meshSlot;
		int matSlot;
		uint32_t flags;
		float mat[16];
		float color[4];
		int skinSlot;
		bool used;
	};

	struct BatchKey
	{
		int meshSlot;
		int lodLevel;
		int matSlot;
		int offset;
		int count;
		int skinSlot;
		bool negDet;
	};

#if UE59_FEAT_SKINNING
	struct SkinPalette
	{
		float rows[MAX_SKIN_BONES * 12]; // 3x4 rows per bone
		int boneCount;
	};
#endif

	struct PointLight { float pos[3], range, col[3], intensity; };
	struct SpotLight  { float pos[3], range, dir[3], cosOuter, col[3], intensity, cosInner; };

#if UE59_WEB_BACKEND_GL2
	struct SceneUniforms
	{
		GLint viewProj, lightVP, shadowMap, shadowTexel;
		GLint reflTex, clipPlane, reflParams, reflTint;
		GLint albedo, normalMap, mrMap, emissiveMap;
		GLint hasTex, texSrgb, mapFlags, normalScale, matFlags, baseColor, uvXform, roughness, metalness;
		GLint emissiveColor, emissiveIntensity, alphaTest, time;
		GLint camPos, sunDir, sunColor, sunIntensity, ambColor, ambIntensity, skyColor;
		GLint fogColorMode, fogParams;
		GLint ptPosRange, ptColInt, spPosRange, spDirCosO, spColInt, spCosI;
		GLint bones;
	};
#endif

	static int  GActiveBackend = UE59_BACKEND_NONE;
	static bool GInited = false;
	static int  GWidth = 1, GHeight = 1;
	static float GElapsedTime = 0.0f;

#if UE59_WEB_BACKEND_GL2
#if defined(__EMSCRIPTEN__)
	static EMSCRIPTEN_WEBGL_CONTEXT_HANDLE GWebGL = 0;
#endif
	static GLuint GDefaultFbo = 0;
	static GLuint GDummyWhiteTex = 0;
	static float  GMaxAniso = 1.0f;
	static GLuint GInstMatVBO = 0;
	static GLuint GInstColorVBO = 0;
	static GLuint GProgSky = 0, GProgBackdrop = 0, GProgScene = 0;
	static GLuint GEmptyVAO = 0;
	static struct {
		GLint camFwd, camRight, camUp, tanHalfFov, aspect, zenith, horizon;
	} U_Sky;
	static struct {
		GLint viewProj, camPos, texA, texB, blendB, hasB;
	} U_Bd;
	static SceneUniforms U_Sc;
#endif

	// Dynamic POD slot tables
	static MeshSlot*     GMeshes = nullptr;     static int GMeshCap = 0;
	static TexSlot*      GTextures = nullptr;   static int GTexCap = 0;
	static MatSlot*      GMats = nullptr;       static int GMatCap = 0;
	static InstanceSlot* GInstances = nullptr;  static int GInstCap = 0;

	// Shared CPU instanced staging buffers
	static float*    GInstStaging = nullptr;
	static float*    GInstColorStaging = nullptr;
	static int*      GInstBatchIdx = nullptr;
	static float*    GInstDistSq = nullptr;
	static int*      GInstLodSel = nullptr;
	static BatchKey* GBatches = nullptr;
	static int       GWorkCap = 0;

	// Sky, Clear, Fog & Backdrop (shared GPU buffer handle IDs)
	static uint32_t GBackdropVAO = 0, GBackdropVBO = 0, GBackdropIBO = 0;
	static int      GBackdropIndices = 0;
	static float    GBackdropArc = 0.0f, GBackdropRadius = 0.0f, GBackdropHorizonV = 0.0f;
	static int      GBackdropTexA = -1, GBackdropTexB = -1;
	static float    GBackdropBlendB = 0.0f;
	static Vec3     GSkyZenith = { 0.247f, 0.498f, 0.816f };
	static Vec3     GSkyHorizon = { 0.624f, 0.769f, 0.925f };
	static float    GClearColor[4] = { 0.624f, 0.769f, 0.925f, 1.0f };
	static bool     GUseCustomClear = false;
	static bool     GDrawSky = true;
	static float    GFogColorMode[4] = { 0.7f, 0.78f, 0.88f, 0.0f };
	static float    GFogParams[3] = { 20.0f, 120.0f, 0.0f };

#if UE59_FEAT_SKINNING
#if UE59_WEB_BACKEND_GL2
	static GLuint GProgSceneSkin = 0;
	static SceneUniforms U_ScSkin;
#endif
	static SkinPalette* GSkinPalettes = nullptr;
	static int GSkinCap = 0;
#endif

#if UE59_FEAT_LOD
	static float GLodDistScale = 1.0f;
	static int   GForcedLod = -1;
#endif

#if UE59_FEAT_SHADOWS
#if UE59_WEB_BACKEND_GL2
	static GLuint GProgShadow = 0;
	static GLuint GShadowFBO = 0, GShadowTex = 0;
	static GLint  U_ShLightVP = -1, U_ShAlbedo = -1, U_ShAlphaTest = -1;
#if UE59_FEAT_SKINNING
	static GLuint GProgShadowSkin = 0;
	static GLint  U_ShSkinLightVP = -1, U_ShSkinAlbedo = -1, U_ShSkinAlphaTest = -1, U_ShSkinBones = -1;
#endif
#endif
	static int    GShadowRes = 1024;
	static Vec3   GShadowTarget = { 0.0f, 0.0f, 3.0f };
	static float  GShadowHalf = 15.0f, GShadowDist = 45.0f, GShadowNear = 1.0f, GShadowFar = 90.0f;
#endif

#if UE59_FEAT_PLANAR_REFL
#if UE59_WEB_BACKEND_GL2
	static GLuint GReflFBO = 0, GReflColorTex = 0, GReflDepthRB = 0;
	static int    GReflW = 1, GReflH = 1;
#endif
	static bool   GReflEnabled = false;
	static float  GReflPlaneY = 0.0f, GReflStrength = 0.65f;
	static float  GReflTint[3] = { 1.0f, 1.0f, 1.0f };
#endif

#if UE59_FEAT_MOTES
#if UE59_WEB_BACKEND_GL2
	static GLuint GProgVfx = 0, GVfxVAO = 0, GVfxQuadVBO = 0, GVfxInstVBO = 0;
	static GLint  U_VfxVP = -1, U_VfxRight = -1, U_VfxUp = -1, U_VfxMode = -1;
#endif
	static UE59VfxBillboard* GGlowBuf = nullptr;  static int GGlowCap = 0;
	static UE59VfxBillboard* GPaperBuf = nullptr; static int GPaperCap = 0;
	static int GGlowCount = 0, GPaperCount = 0;
#endif

#if UE59_FEAT_BLOOM
#if UE59_WEB_BACKEND_GL2
	static GLuint GProgBloomDown = 0, GProgBloomUp = 0, GProgComp = 0;
	static GLuint GSceneFBO = 0, GSceneColorTex = 0, GSceneDepthRB = 0;
	static GLuint GBloomFBO[4] = {}, GBloomTex[4] = {};
	static int    GBloomW[4] = {}, GBloomH[4] = {};
	static bool   GHdr16F = false;
	static GLint  U_BD_Tex = -1, U_BD_Texel = -1, U_BD_First = -1, U_BD_Thresh = -1;
	static GLint  U_BU_Tex = -1, U_BU_Texel = -1;
	static GLint  U_Comp_Scene = -1, U_Comp_Bloom = -1, U_Comp_Intensity = -1;
#endif
	static float  GBloomThreshold = 0.92f, GBloomIntensity = 0.22f;
#endif

	// Lighting state
	static Vec3 GSunDir = { -0.84f, 0.29f, -0.45f };
	static Vec3 GSunCol = { 1.0f, 0.8f, 0.56f };
	static float GSunInt = 2.35f;
	static Vec3 GAmbCol = { 0.62f, 0.72f, 0.9f };
	static float GAmbInt = 0.62f;
	static Vec3 GSkyLightCol = { 0.66f, 0.78f, 0.95f };
	static PointLight GPointLights[MAX_POINT_LIGHTS];
	static SpotLight  GSpotLights[MAX_SPOT_LIGHTS];

	// Camera state (perspective or orthographic)
	static Vec3 GCamEye = { 0.0f, 1.8f, 5.5f };
	static Vec3 GCamTgt = { 0.0f, 2.6f, 0.0f };
	static Vec3 GCamUp  = { 0.0f, 1.0f, 0.0f };
	static float GCamFov = 60.0f, GCamNear = 0.05f, GCamFar = 200.0f;
	static float GFrustumOffX = 0.0f, GFrustumOffY = 0.0f;
	static bool  GCamOrtho = false;
	static float GOrthoL = -10.0f, GOrthoR = 10.0f, GOrthoB = -10.0f, GOrthoT = 10.0f;
	static Mat4 GView = M4Ident(), GProj = M4Ident(), GViewProj = M4Ident();

	// Stats & Telemetry
	static int GStatDraws = 0, GStatTris = 0, GStatInstances = 0;
#if UE59_FEAT_EMBED_BRIDGE
	static float GStatAccumTime = 0.0f;
	static int   GStatFrames = 0;
	static UE59SceneHostEmitFn GHostCb = nullptr;
	static void* GHostUser = nullptr;
#endif

	// ---- Dynamic POD Capacity Helpers ----

	static int NextPow2Cap(int cur, int minCap)
	{
		int next = (cur > 0) ? cur : 32;
		while (next < minCap) next *= 2;
		if (next > MAX_HARD_SLOTS) next = MAX_HARD_SLOTS;
		return next;
	}

	static bool EnsureMeshCap(int minCap)
	{
		if (minCap <= GMeshCap) return true;
		if (minCap > MAX_HARD_SLOTS) return false;
		int next = NextPow2Cap(GMeshCap, minCap);
		MeshSlot* grown = (MeshSlot*)realloc(GMeshes, (size_t)next * sizeof(MeshSlot));
		if (!grown) return false;
		memset(grown + GMeshCap, 0, (size_t)(next - GMeshCap) * sizeof(MeshSlot));
#if UE59_FEAT_LOD
		for (int i = GMeshCap; i < next; ++i)
		{
			grown[i].lodDistSq[0] = 25.0f * 25.0f;
			grown[i].lodDistSq[1] = 60.0f * 60.0f;
			grown[i].lodDistSq[2] = 120.0f * 120.0f;
		}
#endif
		GMeshes = grown;
		GMeshCap = next;
		return true;
	}

	static bool EnsureTexCap(int minCap)
	{
		if (minCap <= GTexCap) return true;
		if (minCap > MAX_HARD_SLOTS) return false;
		int next = NextPow2Cap(GTexCap, minCap);
		TexSlot* grown = (TexSlot*)realloc(GTextures, (size_t)next * sizeof(TexSlot));
		if (!grown) return false;
		memset(grown + GTexCap, 0, (size_t)(next - GTexCap) * sizeof(TexSlot));
		GTextures = grown;
		GTexCap = next;
		return true;
	}

	static bool EnsureMatCap(int minCap)
	{
		if (minCap <= GMatCap) return true;
		if (minCap > MAX_HARD_SLOTS) return false;
		int next = NextPow2Cap(GMatCap, minCap);
		MatSlot* grown = (MatSlot*)realloc(GMats, (size_t)next * sizeof(MatSlot));
		if (!grown) return false;
		for (int i = GMatCap; i < next; ++i)
		{
			MatSlot& m = grown[i];
			memset(&m, 0, sizeof(MatSlot));
			m.texSlot = -1;
			m.normalTexSlot = -1;
			m.mrTexSlot = -1;
			m.emissiveTexSlot = -1;
			m.normalScale = 1.0f;
			m.flags = UE59_MAT_OPAQUE | UE59_MAT_RECEIVE_SHADOW;
			m.base[0] = m.base[1] = m.base[2] = m.base[3] = 1.0f;
			m.uvXform[2] = m.uvXform[3] = 1.0f;
			m.roughness = 0.7f;
		}
		GMats = grown;
		GMatCap = next;
		return true;
	}

	static bool EnsureInstCap(int minCap)
	{
		if (minCap <= GInstCap) return true;
		if (minCap > MAX_HARD_SLOTS) return false;
		int next = NextPow2Cap(GInstCap, minCap);
		InstanceSlot* grown = (InstanceSlot*)realloc(GInstances, (size_t)next * sizeof(InstanceSlot));
		if (!grown) return false;
		for (int i = GInstCap; i < next; ++i)
		{
			InstanceSlot& inst = grown[i];
			memset(&inst, 0, sizeof(InstanceSlot));
			inst.meshSlot = -1;
			inst.matSlot = -1;
			inst.skinSlot = -1;
			inst.color[0] = inst.color[1] = inst.color[2] = inst.color[3] = 1.0f;
		}
		GInstances = grown;
		GInstCap = next;
		return true;
	}

	static bool EnsureWorkCap(int minCap)
	{
		if (minCap <= GWorkCap) return true;
		if (minCap > MAX_HARD_SLOTS) return false;
		int next = NextPow2Cap(GWorkCap, minCap);
		float* st = (float*)realloc(GInstStaging, (size_t)next * 16u * sizeof(float));
		if (!st) return false;
		GInstStaging = st;
		float* cs = (float*)realloc(GInstColorStaging, (size_t)next * 4u * sizeof(float));
		if (!cs) return false;
		GInstColorStaging = cs;
		int* bi = (int*)realloc(GInstBatchIdx, (size_t)next * sizeof(int));
		if (!bi) return false;
		GInstBatchIdx = bi;
		float* ds = (float*)realloc(GInstDistSq, (size_t)next * sizeof(float));
		if (!ds) return false;
		GInstDistSq = ds;
		int* ls = (int*)realloc(GInstLodSel, (size_t)next * sizeof(int));
		if (!ls) return false;
		GInstLodSel = ls;
		BatchKey* bk = (BatchKey*)realloc(GBatches, (size_t)next * sizeof(BatchKey));
		if (!bk) return false;
		GBatches = bk;
		GWorkCap = next;
		return true;
	}

#if UE59_FEAT_SKINNING
	static bool EnsureSkinCap(int minCap)
	{
		if (minCap <= GSkinCap) return true;
		if (minCap > MAX_HARD_SLOTS) return false;
		int next = NextPow2Cap(GSkinCap, minCap);
		SkinPalette* grown = (SkinPalette*)realloc(GSkinPalettes, (size_t)next * sizeof(SkinPalette));
		if (!grown) return false;
		for (int p = GSkinCap; p < next; ++p)
		{
			grown[p].boneCount = 1;
			for (int b = 0; b < MAX_SKIN_BONES; ++b)
			{
				float* dst = &grown[p].rows[b * 12];
				memset(dst, 0, 12 * sizeof(float));
				dst[0] = 1.0f; dst[5] = 1.0f; dst[10] = 1.0f;
			}
		}
		GSkinPalettes = grown;
		GSkinCap = next;
		return true;
	}
#endif

#if UE59_FEAT_MOTES
	static bool EnsureVfxCap(UE59VfxBillboard*& buf, int& cap, int minCap)
	{
		if (minCap <= cap) return true;
		if (minCap > MAX_HARD_SLOTS) return false;
		int next = NextPow2Cap(cap, minCap);
		UE59VfxBillboard* grown = (UE59VfxBillboard*)realloc(buf, (size_t)next * sizeof(UE59VfxBillboard));
		if (!grown) return false;
		buf = grown;
		cap = next;
		return true;
	}
#endif

	static void FreeHostTables()
	{
		free(GMeshes);           GMeshes = nullptr;           GMeshCap = 0;
		free(GTextures);         GTextures = nullptr;         GTexCap = 0;
		free(GMats);             GMats = nullptr;             GMatCap = 0;
		free(GInstances);        GInstances = nullptr;        GInstCap = 0;
		free(GInstStaging);      GInstStaging = nullptr;
		free(GInstColorStaging); GInstColorStaging = nullptr;
		free(GInstBatchIdx);     GInstBatchIdx = nullptr;
		free(GInstDistSq);       GInstDistSq = nullptr;
		free(GInstLodSel);       GInstLodSel = nullptr;
		free(GBatches);          GBatches = nullptr;          GWorkCap = 0;
#if UE59_FEAT_SKINNING
		free(GSkinPalettes);     GSkinPalettes = nullptr;     GSkinCap = 0;
#endif
#if UE59_FEAT_MOTES
		free(GGlowBuf);          GGlowBuf = nullptr;          GGlowCap = 0; GGlowCount = 0;
		free(GPaperBuf);         GPaperBuf = nullptr;         GPaperCap = 0; GPaperCount = 0;
#endif
	}

	// ---- Shader Compiler (with automatic Desktop GL 3.3 Core patching + feature defines) ----
#if UE59_WEB_BACKEND_GL2

	static char* AppendStr(char* dst, const char* s)
	{
		while (*s) *dst++ = *s++;
		return dst;
	}

	static GLuint CompileShader(GLenum type, const char* src)
	{
		char* buf = (char*)malloc(strlen(src) + 512);
		if (!buf) return 0;
		char* dst = buf;
#if defined(UE59_DESKTOP_GL33)
		dst = AppendStr(dst, "#version 330 core\n");
#else
		dst = AppendStr(dst, "#version 300 es\n");
#endif
		dst = AppendStr(dst, UE59_FEAT_SHADOWS ? "#define UE59_FEAT_SHADOWS 1\n" : "#define UE59_FEAT_SHADOWS 0\n");
		dst = AppendStr(dst, UE59_FEAT_BLOOM ? "#define UE59_FEAT_BLOOM 1\n" : "#define UE59_FEAT_BLOOM 0\n");
		dst = AppendStr(dst, UE59_FEAT_PLANAR_REFL ? "#define UE59_FEAT_PLANAR_REFL 1\n" : "#define UE59_FEAT_PLANAR_REFL 0\n");

		const char* p = src;
		if (strncmp(p, "#version", 8) == 0)
		{
			while (*p && *p != '\n') ++p;
			if (*p == '\n') ++p;
		}
		while (*p)
		{
#if defined(UE59_DESKTOP_GL33)
			if (strncmp(p, "precision ", 10) == 0)
			{
				while (*p && *p != '\n') ++p;
				if (*p == '\n') ++p;
				continue;
			}
#endif
			*dst++ = *p++;
		}
		*dst = '\0';

		GLuint s = glCreateShader(type);
		const char* csrc = buf;
		glShaderSource(s, 1, &csrc, nullptr);
		glCompileShader(s);
		free(buf);

		GLint ok = 0;
		glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
		if (!ok)
		{
			char log[512];
			glGetShaderInfoLog(s, sizeof(log), nullptr, log);
			LogError("Shader compile error", log);
			glDeleteShader(s);
			return 0;
		}
		return s;
	}

	static GLuint LinkProgram(const char* vsSrc, const char* fsSrc)
	{
		GLuint vs = CompileShader(GL_VERTEX_SHADER, vsSrc);
		GLuint fs = CompileShader(GL_FRAGMENT_SHADER, fsSrc);
		if (!vs || !fs) { if (vs) glDeleteShader(vs); if (fs) glDeleteShader(fs); return 0; }
		GLuint prog = glCreateProgram();
		glAttachShader(prog, vs);
		glAttachShader(prog, fs);
		glLinkProgram(prog);
		glDeleteShader(vs);
		glDeleteShader(fs);
		GLint ok = 0;
		glGetProgramiv(prog, GL_LINK_STATUS, &ok);
		if (!ok)
		{
			char log[512];
			glGetProgramInfoLog(prog, sizeof(log), nullptr, log);
			LogError("Program link error", log);
			glDeleteProgram(prog);
			return 0;
		}
		return prog;
	}
#endif // UE59_WEB_BACKEND_GL2

	static void UpdateCameraMatrices()
	{
		float aspect = (GHeight > 0) ? ((float)GWidth / (float)GHeight) : 1.0f;
		GView = M4LookAt(GCamEye, GCamTgt, GCamUp);
		if (GCamOrtho)
		{
			GProj = M4Ortho(GOrthoL, GOrthoR, GOrthoB, GOrthoT, GCamNear, GCamFar);
		}
		else
		{
			GProj = M4Persp(GCamFov, aspect, GCamNear, GCamFar);
			GProj.m[8] = GFrustumOffX;
			GProj.m[9] = GFrustumOffY;
		}
		GViewProj = M4Mul(GProj, GView);
	}

	static void RebuildBackdropCylinder(float arcDeg, float radius, float horizonV)
	{
		if ((GBackdropVAO || GBackdropVBO) && fabsf(arcDeg - GBackdropArc) < 0.01f &&
			fabsf(radius - GBackdropRadius) < 0.01f && fabsf(horizonV - GBackdropHorizonV) < 0.001f)
		{
			return;
		}
		GBackdropArc = arcDeg;
		GBackdropRadius = radius;
		GBackdropHorizonV = horizonV;

		const int segs = 64;
		const float arc = arcDeg * DEG2RAD;
		const float height = (arc * radius) / 3.0f;
		const float yShift = height * 0.5f - height * horizonV;
		const float thetaStart = PI_F - arc * 0.5f;

		UE59SceneVert verts[(segs + 1) * 2];
		uint16_t indices[segs * 6];
		for (int i = 0; i <= segs; ++i)
		{
			float frac = (float)i / (float)segs;
			float theta = thetaStart + frac * arc;
			float x = sinf(theta) * radius;
			float z = cosf(theta) * radius;
			float u = 1.0f - frac;
			verts[i * 2 + 0] = { x,  height * 0.5f + yShift, z, -sinf(theta), 0.0f, -cosf(theta), u, 0.0f };
			verts[i * 2 + 1] = { x, -height * 0.5f + yShift, z, -sinf(theta), 0.0f, -cosf(theta), u, 1.0f };
		}
		int idx = 0;
		for (int i = 0; i < segs; ++i)
		{
			uint16_t t0 = (uint16_t)(i * 2);
			uint16_t b0 = (uint16_t)(t0 + 1);
			uint16_t t1 = (uint16_t)(t0 + 2);
			uint16_t b1 = (uint16_t)(t0 + 3);
			indices[idx++] = t0; indices[idx++] = t1; indices[idx++] = b0;
			indices[idx++] = t1; indices[idx++] = b1; indices[idx++] = b0;
		}
		GBackdropIndices = idx;

#if defined(__EMSCRIPTEN__) && UE59_WEB_BACKEND_WGPU
		if (GActiveBackend == UE59_BACKEND_WEBGPU)
		{
			if (GBackdropVBO) ::ue59w_update_buffer((int)GBackdropVBO, 0, verts, (int)sizeof(verts));
			else GBackdropVBO = (uint32_t)::ue59w_create_buffer(1, verts, (int)sizeof(verts));
			if (GBackdropIBO) ::ue59w_update_buffer((int)GBackdropIBO, 0, indices, (int)sizeof(indices));
			else GBackdropIBO = (uint32_t)::ue59w_create_buffer(2, indices, (int)sizeof(indices));
			return;
		}
#endif
#if UE59_WEB_BACKEND_GL2
		if (!GBackdropVAO) glGenVertexArrays(1, &GBackdropVAO);
		if (!GBackdropVBO) glGenBuffers(1, &GBackdropVBO);
		if (!GBackdropIBO) glGenBuffers(1, &GBackdropIBO);
		glBindVertexArray(GBackdropVAO);
		glBindBuffer(GL_ARRAY_BUFFER, GBackdropVBO);
		glBufferData(GL_ARRAY_BUFFER, sizeof(verts), verts, GL_STATIC_DRAW);
		glEnableVertexAttribArray(0);
		glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(UE59SceneVert), (void*)0);
		glEnableVertexAttribArray(2);
		glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, sizeof(UE59SceneVert), (void*)24);
		glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, GBackdropIBO);
		glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof(indices), indices, GL_STATIC_DRAW);
		glBindVertexArray(0);
#endif
	}

#if UE59_WEB_BACKEND_GL2
#if UE59_FEAT_SHADOWS
	static void InitShadowTarget(int res)
	{
		if (res < 256) res = 512;
		if (res > 2048) res = 2048;
		GShadowRes = res;
		if (!GShadowFBO) glGenFramebuffers(1, &GShadowFBO);
		if (!GShadowTex) glGenTextures(1, &GShadowTex);
		glBindTexture(GL_TEXTURE_2D, GShadowTex);
		glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24, GShadowRes, GShadowRes, 0, GL_DEPTH_COMPONENT, GL_UNSIGNED_INT, nullptr);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_MODE, GL_COMPARE_REF_TO_TEXTURE);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_FUNC, GL_LEQUAL);
		glBindFramebuffer(GL_FRAMEBUFFER, GShadowFBO);
		glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, GShadowTex, 0);
		GLenum none = GL_NONE;
		glDrawBuffers(1, &none);
		glReadBuffer(GL_NONE);
		glBindFramebuffer(GL_FRAMEBUFFER, GDefaultFbo);
	}
#endif

#if UE59_FEAT_PLANAR_REFL
	static void ResizeReflTarget(int w, int h)
	{
		GReflW = w > 2 ? w / 2 : 1;
		GReflH = h > 2 ? h / 2 : 1;
		if (!GReflFBO) glGenFramebuffers(1, &GReflFBO);
		if (!GReflColorTex) glGenTextures(1, &GReflColorTex);
		if (!GReflDepthRB) glGenRenderbuffers(1, &GReflDepthRB);

		GLint intFmt = GL_RGBA8;
		GLenum pixType = GL_UNSIGNED_BYTE;
#if UE59_FEAT_BLOOM
		if (GHdr16F) { intFmt = GL_RGBA16F; pixType = GL_HALF_FLOAT; }
#endif
		glBindTexture(GL_TEXTURE_2D, GReflColorTex);
		glTexImage2D(GL_TEXTURE_2D, 0, intFmt, GReflW, GReflH, 0, GL_RGBA, pixType, nullptr);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

		glBindRenderbuffer(GL_RENDERBUFFER, GReflDepthRB);
		glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, GReflW, GReflH);

		glBindFramebuffer(GL_FRAMEBUFFER, GReflFBO);
		glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, GReflColorTex, 0);
		glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, GReflDepthRB);
		if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
		{
			glBindTexture(GL_TEXTURE_2D, GReflColorTex);
			glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, GReflW, GReflH, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
			glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, GReflColorTex, 0);
		}
		glBindFramebuffer(GL_FRAMEBUFFER, GDefaultFbo);
	}
#endif

#if UE59_FEAT_BLOOM
	static void ResizeBloomTargets(int w, int h)
	{
		if (!GSceneFBO) glGenFramebuffers(1, &GSceneFBO);
		if (!GSceneColorTex) glGenTextures(1, &GSceneColorTex);
		if (!GSceneDepthRB) glGenRenderbuffers(1, &GSceneDepthRB);

		GLint intFmt = GL_RGBA16F;
		GLenum pixType = GL_HALF_FLOAT;
		glBindTexture(GL_TEXTURE_2D, GSceneColorTex);
		glTexImage2D(GL_TEXTURE_2D, 0, intFmt, w, h, 0, GL_RGBA, pixType, nullptr);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

		glBindRenderbuffer(GL_RENDERBUFFER, GSceneDepthRB);
		glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, w, h);

		glBindFramebuffer(GL_FRAMEBUFFER, GSceneFBO);
		glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, GSceneColorTex, 0);
		glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, GSceneDepthRB);
		GHdr16F = (glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE);
		if (!GHdr16F)
		{
			intFmt = GL_RGBA8;
			pixType = GL_UNSIGNED_BYTE;
			glBindTexture(GL_TEXTURE_2D, GSceneColorTex);
			glTexImage2D(GL_TEXTURE_2D, 0, intFmt, w, h, 0, GL_RGBA, pixType, nullptr);
			glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, GSceneColorTex, 0);
		}
		int bw = w, bh = h;
		for (int i = 0; i < 4; ++i)
		{
			bw = bw > 2 ? bw / 2 : 1;
			bh = bh > 2 ? bh / 2 : 1;
			GBloomW[i] = bw; GBloomH[i] = bh;
			if (!GBloomFBO[i]) glGenFramebuffers(1, &GBloomFBO[i]);
			if (!GBloomTex[i]) glGenTextures(1, &GBloomTex[i]);
			glBindTexture(GL_TEXTURE_2D, GBloomTex[i]);
			glTexImage2D(GL_TEXTURE_2D, 0, intFmt, bw, bh, 0, GL_RGBA, pixType, nullptr);
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
			glBindFramebuffer(GL_FRAMEBUFFER, GBloomFBO[i]);
			glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, GBloomTex[i], 0);
		}
		glBindFramebuffer(GL_FRAMEBUFFER, GDefaultFbo);
	}
#endif
#endif // UE59_WEB_BACKEND_GL2

	static inline bool IsInstanceNegDet(const InstanceSlot& inst)
	{
		return Det3(inst.mat) < 0.0f;
	}

	static inline int EffectiveSkinSlot(const InstanceSlot& inst)
	{
#if UE59_FEAT_SKINNING
		if (inst.skinSlot >= 0 && inst.skinSlot < GSkinCap && GMeshes[inst.meshSlot].skinned)
			return inst.skinSlot;
#else
		(void)inst;
#endif
		return -1;
	}

	static inline int SelectMeshLod(const MeshSlot& mesh, float distSq)
	{
#if UE59_FEAT_LOD
		int want = 0;
		if (GForcedLod >= 0)
		{
			want = GForcedLod < MAX_LOD_LEVELS ? GForcedLod : (MAX_LOD_LEVELS - 1);
		}
		else
		{
			float scaled = distSq * (GLodDistScale * GLodDistScale);
			if (scaled >= mesh.lodDistSq[2]) want = 3;
			else if (scaled >= mesh.lodDistSq[1]) want = 2;
			else if (scaled >= mesh.lodDistSq[0]) want = 1;
		}
		while (want > 0 && !mesh.lods[want].valid) --want;
		return want;
#else
		(void)mesh; (void)distSq;
		return 0;
#endif
	}

	static inline int CompareInstSort(int idxA, int idxB, bool translucentPass)
	{
		const InstanceSlot& a = GInstances[idxA];
		const InstanceSlot& b = GInstances[idxB];
		int oa = GMats[a.matSlot].renderOrder, ob = GMats[b.matSlot].renderOrder;
		if (oa != ob) return (oa < ob) ? -1 : 1;
		int aa = (GMats[a.matSlot].flags & UE59_MAT_ADDITIVE) ? 1 : 0;
		int ab = (GMats[b.matSlot].flags & UE59_MAT_ADDITIVE) ? 1 : 0;
		if (aa != ab) return (aa < ab) ? -1 : 1;
		if (translucentPass && !aa)
		{
			// Back-to-front painter's sort for alpha-blended geometry (quantized to preserve batching at equal depth)
			float diff = GInstDistSq[idxA] - GInstDistSq[idxB];
			if (fabsf(diff) > 1e-3f) return (diff > 0.0f) ? -1 : 1;
		}
		int sa = EffectiveSkinSlot(a), sb = EffectiveSkinSlot(b);
		if (sa != sb) return (sa < sb) ? -1 : 1;
		if (a.matSlot != b.matSlot) return (a.matSlot < b.matSlot) ? -1 : 1;
		if (a.meshSlot != b.meshSlot) return (a.meshSlot < b.meshSlot) ? -1 : 1;
#if UE59_FEAT_LOD
		if (GInstLodSel[idxA] != GInstLodSel[idxB]) return (GInstLodSel[idxA] < GInstLodSel[idxB]) ? -1 : 1;
#endif
		int na = IsInstanceNegDet(a) ? 1 : 0;
		int nb = IsInstanceNegDet(b) ? 1 : 0;
		return na - nb;
	}

	// Packs visible instances filtered by pass into GInstStaging / GInstColorStaging and emits grouped draw batches (CPU-only, shared across WebGPU & WebGL2)
	static int GatherBatchesCpu(bool shadowPass, bool translucentPass, bool skipPlanarRefl, Vec3 refCamPos, int* outInstCount)
	{
		if (outInstCount) *outInstCount = 0;
		if (GInstCap <= 0 || !EnsureWorkCap(GInstCap)) return 0;

		int count = 0;
		for (int i = 0; i < GInstCap; ++i)
		{
			const InstanceSlot& inst = GInstances[i];
			if (!inst.used || !(inst.flags & UE59_INST_VISIBLE)) continue;
			if (inst.meshSlot < 0 || inst.meshSlot >= GMeshCap || !GMeshes[inst.meshSlot].valid) continue;
			if (inst.matSlot < 0 || inst.matSlot >= GMatCap || !GMats[inst.matSlot].valid) continue;
			const MatSlot& mat = GMats[inst.matSlot];
			if (skipPlanarRefl && (mat.flags & (UE59_MAT_PLANAR_REFL | UE59_MAT_WATER))) continue;
			const bool isTrans = (mat.flags & (UE59_MAT_TRANSLUCENT | UE59_MAT_ADDITIVE)) != 0;
			if (shadowPass)
			{
				if (!(inst.flags & UE59_INST_CAST_SHADOW) || isTrans) continue;
			}
			else
			{
				if (isTrans != translucentPass) continue;
			}
			float dx = inst.mat[12] - refCamPos.x;
			float dy = inst.mat[13] - refCamPos.y;
			float dz = inst.mat[14] - refCamPos.z;
			float d2 = dx * dx + dy * dy + dz * dz;
			GInstDistSq[i] = d2;
			GInstLodSel[i] = SelectMeshLod(GMeshes[inst.meshSlot], d2);
			GInstBatchIdx[count++] = i;
		}
		if (count == 0) return 0;

		// Insertion sort (O(n) on nearly-sorted frame-to-frame lists, zero extra alloc)
		for (int i = 1; i < count; ++i)
		{
			int key = GInstBatchIdx[i];
			int j = i - 1;
			while (j >= 0 && CompareInstSort(GInstBatchIdx[j], key, translucentPass) > 0)
			{
				GInstBatchIdx[j + 1] = GInstBatchIdx[j];
				--j;
			}
			GInstBatchIdx[j + 1] = key;
		}

		int batchCount = 0;
		for (int i = 0; i < count; ++i)
		{
			int id = GInstBatchIdx[i];
			const InstanceSlot& inst = GInstances[id];
			memcpy(&GInstStaging[i * 16], inst.mat, 64);
			memcpy(&GInstColorStaging[i * 4], inst.color, 16);
			int sSlot = EffectiveSkinSlot(inst);
			int lod = GInstLodSel[id];
			bool negDet = IsInstanceNegDet(inst);
			if (batchCount > 0 &&
				GBatches[batchCount - 1].meshSlot == inst.meshSlot &&
				GBatches[batchCount - 1].lodLevel == lod &&
				GBatches[batchCount - 1].matSlot == inst.matSlot &&
				GBatches[batchCount - 1].skinSlot == sSlot &&
				GBatches[batchCount - 1].negDet == negDet)
			{
				GBatches[batchCount - 1].count++;
			}
			else
			{
				GBatches[batchCount++] = { inst.meshSlot, lod, inst.matSlot, i, 1, sSlot, negDet };
			}
		}
		if (outInstCount) *outInstCount = count;
		return batchCount;
	}

#if UE59_WEB_BACKEND_GL2
	static int GatherBatches(bool shadowPass, bool translucentPass, bool skipPlanarRefl, Vec3 refCamPos)
	{
		int count = 0;
		int batchCount = GatherBatchesCpu(shadowPass, translucentPass, skipPlanarRefl, refCamPos, &count);
		if (batchCount <= 0) return 0;
		glBindBuffer(GL_ARRAY_BUFFER, GInstMatVBO);
		glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(count * 64), GInstStaging, GL_STREAM_DRAW);
		glBindBuffer(GL_ARRAY_BUFFER, GInstColorVBO);
		glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(count * 16), GInstColorStaging, GL_STREAM_DRAW);
		return batchCount;
	}

	static void BindInstanceMatOffset(int baseInstance, bool bindColor)
	{
		glBindBuffer(GL_ARRAY_BUFFER, GInstMatVBO);
		const uintptr_t baseByte = (uintptr_t)baseInstance * 64u;
		for (int col = 0; col < 4; ++col)
		{
			glVertexAttribPointer((GLuint)(3 + col), 4, GL_FLOAT, GL_FALSE, 64, (const void*)(baseByte + (uintptr_t)(col * 16)));
		}
		if (bindColor)
		{
			glBindBuffer(GL_ARRAY_BUFFER, GInstColorVBO);
			glVertexAttribPointer(7, 4, GL_FLOAT, GL_FALSE, 16, (const void*)((uintptr_t)baseInstance * 16u));
		}
	}

	static void QuerySceneUniforms(GLuint prog, SceneUniforms& u)
	{
		u.viewProj          = glGetUniformLocation(prog, "u_viewProj");
		u.lightVP           = glGetUniformLocation(prog, "u_lightVP");
		u.shadowMap         = glGetUniformLocation(prog, "u_shadowMap");
		u.shadowTexel       = glGetUniformLocation(prog, "u_shadowTexel");
		u.reflTex           = glGetUniformLocation(prog, "u_reflTex");
		u.clipPlane         = glGetUniformLocation(prog, "u_clipPlane");
		u.reflParams        = glGetUniformLocation(prog, "u_reflParams");
		u.reflTint          = glGetUniformLocation(prog, "u_reflTint");
		u.albedo            = glGetUniformLocation(prog, "u_albedo");
		u.normalMap         = glGetUniformLocation(prog, "u_normalMap");
		u.mrMap             = glGetUniformLocation(prog, "u_mrMap");
		u.emissiveMap       = glGetUniformLocation(prog, "u_emissiveMap");
		u.hasTex            = glGetUniformLocation(prog, "u_hasTex");
		u.texSrgb           = glGetUniformLocation(prog, "u_texSrgb");
		u.mapFlags          = glGetUniformLocation(prog, "u_mapFlags");
		u.normalScale       = glGetUniformLocation(prog, "u_normalScale");
		u.matFlags          = glGetUniformLocation(prog, "u_matFlags");
		u.baseColor         = glGetUniformLocation(prog, "u_baseColor");
		u.uvXform           = glGetUniformLocation(prog, "u_uvXform");
		u.roughness         = glGetUniformLocation(prog, "u_roughness");
		u.metalness         = glGetUniformLocation(prog, "u_metalness");
		u.emissiveColor     = glGetUniformLocation(prog, "u_emissiveColor");
		u.emissiveIntensity = glGetUniformLocation(prog, "u_emissiveIntensity");
		u.alphaTest         = glGetUniformLocation(prog, "u_alphaTest");
		u.time              = glGetUniformLocation(prog, "u_time");
		u.camPos            = glGetUniformLocation(prog, "u_camPos");
		u.sunDir            = glGetUniformLocation(prog, "u_sunDir");
		u.sunColor          = glGetUniformLocation(prog, "u_sunColor");
		u.sunIntensity      = glGetUniformLocation(prog, "u_sunIntensity");
		u.ambColor          = glGetUniformLocation(prog, "u_ambColor");
		u.ambIntensity      = glGetUniformLocation(prog, "u_ambIntensity");
		u.skyColor          = glGetUniformLocation(prog, "u_skyColor");
		u.fogColorMode      = glGetUniformLocation(prog, "u_fogColorMode");
		u.fogParams         = glGetUniformLocation(prog, "u_fogParams");
		u.ptPosRange        = glGetUniformLocation(prog, "u_ptPosRange");
		u.ptColInt          = glGetUniformLocation(prog, "u_ptColInt");
		u.spPosRange        = glGetUniformLocation(prog, "u_spPosRange");
		u.spDirCosO         = glGetUniformLocation(prog, "u_spDirCosO");
		u.spColInt          = glGetUniformLocation(prog, "u_spColInt");
		u.spCosI            = glGetUniformLocation(prog, "u_spCosI");
		u.bones             = glGetUniformLocation(prog, "u_bones");
		glUseProgram(prog);
		// Bind every distinct sampler to its own fixed unit (required by Desktop OpenGL 3.3 Core!)
		glUniform1i(u.albedo, 0);
#if UE59_FEAT_SHADOWS
		glUniform1i(u.shadowMap, 1);
#endif
#if UE59_FEAT_PLANAR_REFL
		glUniform1i(u.reflTex, 2);
#endif
		glUniform1i(u.normalMap, 3);
		glUniform1i(u.mrMap, 4);
		glUniform1i(u.emissiveMap, 5);
	}

	static void UploadSceneFrameUniforms(const SceneUniforms& u,
		const Mat4& viewProj, Vec3 camPos,
		const float* ptPR, const float* ptCI,
		const float* spPR, const float* spDC, const float* spCI, const float* spI
#if UE59_FEAT_SHADOWS
		, const Mat4& lightVP
#endif
#if UE59_FEAT_PLANAR_REFL
		, const float clipPlane[4], int reflActive
#endif
	)
	{
		glUniformMatrix4fv(u.viewProj, 1, GL_FALSE, viewProj.m);
		glUniform3f(u.camPos, camPos.x, camPos.y, camPos.z);
		glUniform3f(u.sunDir, GSunDir.x, GSunDir.y, GSunDir.z);
		glUniform3f(u.sunColor, GSunCol.x, GSunCol.y, GSunCol.z);
		glUniform1f(u.sunIntensity, GSunInt);
		glUniform3f(u.ambColor, GAmbCol.x, GAmbCol.y, GAmbCol.z);
		glUniform1f(u.ambIntensity, GAmbInt);
		glUniform3f(u.skyColor, GSkyLightCol.x, GSkyLightCol.y, GSkyLightCol.z);
		glUniform4fv(u.fogColorMode, 1, GFogColorMode);
		glUniform3fv(u.fogParams, 1, GFogParams);
		glUniform1f(u.time, GElapsedTime);
		glUniform4fv(u.ptPosRange, MAX_POINT_LIGHTS, ptPR);
		glUniform4fv(u.ptColInt, MAX_POINT_LIGHTS, ptCI);
		glUniform4fv(u.spPosRange, MAX_SPOT_LIGHTS, spPR);
		glUniform4fv(u.spDirCosO, MAX_SPOT_LIGHTS, spDC);
		glUniform4fv(u.spColInt, MAX_SPOT_LIGHTS, spCI);
		glUniform1fv(u.spCosI, MAX_SPOT_LIGHTS, spI);
#if UE59_FEAT_SHADOWS
		glUniformMatrix4fv(u.lightVP, 1, GL_FALSE, lightVP.m);
		glUniform1f(u.shadowTexel, 1.0f / (float)GShadowRes);
#endif
#if UE59_FEAT_PLANAR_REFL
		glUniform4fv(u.clipPlane, 1, clipPlane);
		glUniform4f(u.reflParams, GReflStrength, 1.0f / (float)GWidth, 1.0f / (float)GHeight, reflActive ? 1.0f : 0.0f);
		glUniform3fv(u.reflTint, 1, GReflTint);
#endif
	}

	static void ApplyMaterialUniforms(const SceneUniforms& u, const MatSlot& mat, bool translucentPass)
	{
		int hasTex = (mat.texSlot >= 0 && mat.texSlot < GTexCap && GTextures[mat.texSlot].valid) ? 1 : 0;
		glUniform1i(u.hasTex, hasTex);
		glActiveTexture(GL_TEXTURE0);
		if (hasTex)
		{
			glBindTexture(GL_TEXTURE_2D, GTextures[mat.texSlot].id);
			glUniform1i(u.texSrgb, (GTextures[mat.texSlot].flags & UE59_TEX_SRGB) ? 1 : 0);
		}
		else
		{
			glBindTexture(GL_TEXTURE_2D, GDummyWhiteTex);
			glUniform1i(u.texSrgb, 0);
		}

		int hasN = (mat.normalTexSlot >= 0 && mat.normalTexSlot < GTexCap && GTextures[mat.normalTexSlot].valid) ? 1 : 0;
		int hasMR = (mat.mrTexSlot >= 0 && mat.mrTexSlot < GTexCap && GTextures[mat.mrTexSlot].valid) ? 1 : 0;
		int hasEm = (mat.emissiveTexSlot >= 0 && mat.emissiveTexSlot < GTexCap && GTextures[mat.emissiveTexSlot].valid) ? 1 : 0;
		int emSrgb = (hasEm && (GTextures[mat.emissiveTexSlot].flags & UE59_TEX_SRGB)) ? 1 : 0;
		glUniform4i(u.mapFlags, hasN, hasMR, hasEm, emSrgb);
		glUniform1f(u.normalScale, mat.normalScale);
		if (hasN) { glActiveTexture(GL_TEXTURE3); glBindTexture(GL_TEXTURE_2D, GTextures[mat.normalTexSlot].id); }
		if (hasMR) { glActiveTexture(GL_TEXTURE4); glBindTexture(GL_TEXTURE_2D, GTextures[mat.mrTexSlot].id); }
		if (hasEm) { glActiveTexture(GL_TEXTURE5); glBindTexture(GL_TEXTURE_2D, GTextures[mat.emissiveTexSlot].id); }

		glUniform1i(u.matFlags, (int)mat.flags);
		glUniform4fv(u.baseColor, 1, mat.base);
		glUniform4fv(u.uvXform, 1, mat.uvXform);
		glUniform1f(u.roughness, mat.roughness);
		glUniform1f(u.metalness, mat.metalness);
		glUniform3fv(u.emissiveColor, 1, mat.emissive);
		glUniform1f(u.emissiveIntensity, mat.emissiveIntensity);
		glUniform1f(u.alphaTest, mat.alphaTest);

		if (mat.flags & UE59_MAT_FRONT_CULL)
		{
			glEnable(GL_CULL_FACE);
			glCullFace(GL_FRONT);
			glEnable(GL_POLYGON_OFFSET_FILL);
			glPolygonOffset(4.0f, 12.0f);
		}
		else if (mat.flags & (UE59_MAT_DOUBLE_SIDED | UE59_MAT_ALPHA_CUTOUT | UE59_MAT_TRANSLUCENT | UE59_MAT_ADDITIVE))
		{
			glDisable(GL_CULL_FACE);
			glCullFace(GL_BACK);
			glDisable(GL_POLYGON_OFFSET_FILL);
		}
		else
		{
			glEnable(GL_CULL_FACE);
			glCullFace(GL_BACK);
			glDisable(GL_POLYGON_OFFSET_FILL);
		}

		if (translucentPass)
		{
			if (mat.flags & UE59_MAT_ADDITIVE)
				glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE, GL_ZERO, GL_ONE);
			else
				glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
			glDepthMask(GL_FALSE);
		}
		else
		{
			glDepthMask((mat.flags & UE59_MAT_NO_DEPTH_WRITE) ? GL_FALSE : GL_TRUE);
		}
	}

	static int UploadMeshLodInternal(int slot, int lodLevel,
		const void* verts, int vertCount, int vertStride, bool skinned,
		const void* indices, int indexCount, GLenum indexType, int dynamicVerts)
	{
#if !UE59_FEAT_LOD
		if (lodLevel != 0) return 0;
#else
		if (lodLevel < 0 || lodLevel >= MAX_LOD_LEVELS) return 0;
#endif
		if (!GInited || slot < 0 || !verts || vertCount <= 0 || !indices || indexCount <= 0)
			return 0;
		if (!EnsureMeshCap(slot + 1)) return 0;

		MeshSlot& m = GMeshes[slot];
#if UE59_FEAT_LOD
		if (lodLevel == 0 && m.valid)
		{
			for (int l = 1; l < MAX_LOD_LEVELS; ++l)
			{
				if (m.lods[l].vao) glDeleteVertexArrays(1, &m.lods[l].vao);
				if (m.lods[l].vbo) glDeleteBuffers(1, &m.lods[l].vbo);
				if (m.lods[l].ibo) glDeleteBuffers(1, &m.lods[l].ibo);
				if (m.lods[l].colorVbo) glDeleteBuffers(1, &m.lods[l].colorVbo);
				m.lods[l] = {};
			}
		}
#endif
		MeshLod& lod = m.lods[lodLevel];
		if (!lod.vao) glGenVertexArrays(1, &lod.vao);
		if (!lod.vbo) glGenBuffers(1, &lod.vbo);
		if (!lod.ibo) glGenBuffers(1, &lod.ibo);

		glBindVertexArray(lod.vao);
		glBindBuffer(GL_ARRAY_BUFFER, lod.vbo);
		glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)((size_t)vertCount * (size_t)vertStride), verts,
			dynamicVerts ? GL_DYNAMIC_DRAW : GL_STATIC_DRAW);
		glEnableVertexAttribArray(0);
		glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, vertStride, (void*)0);
		glEnableVertexAttribArray(1);
		glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, vertStride, (void*)12);
		glEnableVertexAttribArray(2);
		glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, vertStride, (void*)24);

		if (skinned)
		{
			glEnableVertexAttribArray(8);
			glVertexAttribIPointer(8, 4, GL_UNSIGNED_BYTE, vertStride, (void*)32);
			glEnableVertexAttribArray(9);
			glVertexAttribPointer(9, 4, GL_UNSIGNED_BYTE, GL_TRUE, vertStride, (void*)36);
		}
		else
		{
			glDisableVertexAttribArray(8);
			glDisableVertexAttribArray(9);
		}

		// Attach shared instanced mat4 attributes at locations 3..6 and instColor at location 7
		glBindBuffer(GL_ARRAY_BUFFER, GInstMatVBO);
		for (int col = 0; col < 4; ++col)
		{
			glEnableVertexAttribArray((GLuint)(3 + col));
			glVertexAttribPointer((GLuint)(3 + col), 4, GL_FLOAT, GL_FALSE, 64, (void*)(uintptr_t)(col * 16));
			glVertexAttribDivisor((GLuint)(3 + col), 1);
		}
		glBindBuffer(GL_ARRAY_BUFFER, GInstColorVBO);
		glEnableVertexAttribArray(7);
		glVertexAttribPointer(7, 4, GL_FLOAT, GL_FALSE, 16, (void*)0);
		glVertexAttribDivisor(7, 1);

		if (lod.colorVbo)
		{
			glDeleteBuffers(1, &lod.colorVbo);
			lod.colorVbo = 0;
			lod.colorDynamic = 0;
		}
		glDisableVertexAttribArray(10);

		const size_t idxElemSize = (indexType == GL_UNSIGNED_INT) ? sizeof(uint32_t) : sizeof(uint16_t);
		glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, lod.ibo);
		glBufferData(GL_ELEMENT_ARRAY_BUFFER, (GLsizeiptr)((size_t)indexCount * idxElemSize), indices, GL_STATIC_DRAW);
		glBindVertexArray(0);

		lod.vertCount = vertCount;
		lod.indexCount = indexCount;
		lod.isU32 = (indexType == GL_UNSIGNED_INT);
		lod.dynamicVerts = dynamicVerts;
		lod.valid = true;
		if (lodLevel == 0)
		{
			m.skinned = skinned;
			m.valid = true;
		}
		return 1;
	}

	static int UploadMeshColorsInternal(int slot, int lodLevel, const float* rgba, int vertCount, int dynamic)
	{
#if UE59_FEAT_LOD
		if (lodLevel < 0 || lodLevel >= MAX_LOD_LEVELS) return 0;
#else
		if (lodLevel != 0) return 0;
#endif
		if (!GInited || slot < 0 || slot >= GMeshCap || !GMeshes[slot].valid) return 0;
		MeshLod& lod = GMeshes[slot].lods[lodLevel];
		if (!lod.valid || !lod.vao) return 0;

		if (!rgba || vertCount <= 0)
		{
			if (lod.colorVbo)
			{
				glDeleteBuffers(1, &lod.colorVbo);
				lod.colorVbo = 0;
				lod.colorDynamic = 0;
			}
			glBindVertexArray(lod.vao);
			glDisableVertexAttribArray(10);
			glBindVertexArray(0);
			return 1;
		}
		if (vertCount != lod.vertCount) return 0;

		const GLsizeiptr bytes = (GLsizeiptr)((size_t)vertCount * 4u * sizeof(float));
		if (lod.colorVbo && lod.colorDynamic && dynamic)
		{
			glBindBuffer(GL_ARRAY_BUFFER, lod.colorVbo);
			glBufferSubData(GL_ARRAY_BUFFER, 0, bytes, rgba);
			return 1;
		}
		if (!lod.colorVbo) glGenBuffers(1, &lod.colorVbo);
		glBindVertexArray(lod.vao);
		glBindBuffer(GL_ARRAY_BUFFER, lod.colorVbo);
		glBufferData(GL_ARRAY_BUFFER, bytes, rgba, dynamic ? GL_DYNAMIC_DRAW : GL_STATIC_DRAW);
		glEnableVertexAttribArray(10);
		glVertexAttribPointer(10, 4, GL_FLOAT, GL_FALSE, 0, (void*)0);
		glVertexAttribDivisor(10, 0);
		glBindVertexArray(0);
		lod.colorDynamic = dynamic ? 1 : 0;
		return 1;
	}
#endif // UE59_WEB_BACKEND_GL2
}

#if defined(__EMSCRIPTEN__) && UE59_WEB_BACKEND_WGPU
#include "ue59_scene_wgpu_backend.inl"
#endif

#if UE59_FEAT_EMBED_BRIDGE && defined(__EMSCRIPTEN__)
EM_JS(void, ue59s_js_emit_metrics, (float fps, float avgMs, int draws, int tris, int insts, int shadowRes, int backend), {
	var m = {
		"fps": Number(fps.toFixed(1)),
		"avgMs": Number(avgMs.toFixed(2)),
		"drawCalls": draws,
		"triangles": tris,
		"instances": insts,
		"shadowRes": shadowRes,
		"gpu": backend === 2 ? "WebGPU" : (backend === 1 ? "WebGL2" : "None"),
		"wasmHeapBytes": HEAPU8.buffer.byteLength
	};
	globalThis["__ue59SceneMetrics"] = m;
	if (typeof globalThis["__ue59Emit"] === "function") {
		globalThis["__ue59Emit"]("__embed", "metrics", JSON.stringify(m));
	}
});
#endif

#if UE59_FEAT_EMBED_BRIDGE
namespace
{
	static void EmitMetricsNow(float fps, float avgMs)
	{
#if UE59_FEAT_SHADOWS
		const int shRes = GShadowRes;
#else
		const int shRes = 0;
#endif
		if (GHostCb)
		{
			const char* gpuName =
#if defined(__EMSCRIPTEN__)
				(GActiveBackend == UE59_BACKEND_WEBGPU) ? "WebGPU" : (GActiveBackend == UE59_BACKEND_WEBGL2 ? "WebGL2" : "None");
#elif defined(UE59_DESKTOP_GL33)
				"GL33";
#else
				"GLES3";
#endif
			char json[256];
			snprintf(json, sizeof(json),
				"{\"fps\":%.1f,\"avgMs\":%.2f,\"drawCalls\":%d,\"triangles\":%d,\"instances\":%d,\"shadowRes\":%d,\"gpu\":\"%s\"}",
				(double)fps, (double)avgMs, GStatDraws, GStatTris, GStatInstances, shRes, gpuName);
			GHostCb("__embed", "metrics", json, GHostUser);
		}
#if defined(__EMSCRIPTEN__)
		ue59s_js_emit_metrics(fps, avgMs, GStatDraws, GStatTris, GStatInstances, shRes, GActiveBackend);
#endif
	}
}
#endif

#if defined(__EMSCRIPTEN__) && UE59_WEB_BACKEND_GL2
EM_JS(int, ue59s_js_tex_image_2d_dom, (int texId, int flipY, int subUpdate, int expectW, int expectH), {
	var src = globalThis["__ue59TexSource"];
	if (!src) return 0;
	var tex = GL.textures[texId];
	if (!tex) { globalThis["__ue59TexSource"] = null; return 0; }
	try {
		GLctx.bindTexture(0x0DE1 /* GL_TEXTURE_2D */, tex);
		GLctx.pixelStorei(0x0CF5 /* GL_UNPACK_ALIGNMENT */, 1);
		if (flipY) GLctx.pixelStorei(0x9240 /* UNPACK_FLIP_Y_WEBGL */, 1);
		var sw = src.videoWidth || src.naturalWidth || src.width || 0;
		var sh = src.videoHeight || src.naturalHeight || src.height || 0;
		if (subUpdate && sw === expectW && sh === expectH) {
			GLctx.texSubImage2D(0x0DE1, 0, 0, 0, 0x1908 /* GL_RGBA */, 0x1401 /* GL_UNSIGNED_BYTE */, src);
		} else {
			GLctx.texImage2D(0x0DE1, 0, 0x8058 /* GL_RGBA8 */, 0x1908 /* GL_RGBA */, 0x1401 /* GL_UNSIGNED_BYTE */, src);
		}
		if (flipY) GLctx.pixelStorei(0x9240 /* UNPACK_FLIP_Y_WEBGL */, 0);
		return 1;
	} catch (e) {
		if (flipY) GLctx.pixelStorei(0x9240 /* UNPACK_FLIP_Y_WEBGL */, 0);
		return 0;
	} finally {
		globalThis["__ue59TexSource"] = null;
	}
});
#endif

extern "C"
{
UE59S_API int ue59s_get_abi_version(void)
{
	return UE59_SCENE_ABI_VERSION;
}

UE59S_API uint32_t ue59s_get_feature_mask(void)
{
	uint32_t mask = 0;
#if UE59_FEAT_SHADOWS
	mask |= UE59_FEAT_BIT_SHADOWS;
#endif
#if UE59_FEAT_BLOOM
	mask |= UE59_FEAT_BIT_BLOOM;
#endif
#if UE59_FEAT_MOTES
	mask |= UE59_FEAT_BIT_MOTES;
#endif
#if UE59_FEAT_EMBED_BRIDGE
	mask |= UE59_FEAT_BIT_EMBED_BRIDGE;
#endif
#if UE59_FEAT_SKINNING
	mask |= UE59_FEAT_BIT_SKINNING;
#endif
#if UE59_FEAT_PLANAR_REFL
	mask |= UE59_FEAT_BIT_PLANAR_REFL;
#endif
#if UE59_FEAT_LOD
	mask |= UE59_FEAT_BIT_LOD;
#endif
	return mask;
}

UE59S_API int ue59s_get_backend(void)
{
#if defined(__EMSCRIPTEN__) && UE59_WEB_BACKEND_WGPU
	if (GActiveBackend == UE59_BACKEND_WEBGPU && ue59w_is_lost())
		return UE59_BACKEND_NONE;
#endif
	return GActiveBackend;
}

#if defined(__EMSCRIPTEN__) && UE59_WEB_BACKEND_WGPU
UE59S_API int ue59s_wgpu_prepare_shaders(void)
{
	return WgpuInitShaders() ? 1 : 0;
}
#endif

UE59S_API void ue59s_set_default_fbo(uint32_t fbo)
{
#if UE59_WEB_BACKEND_GL2
	GDefaultFbo = (GLuint)fbo;
#else
	(void)fbo;
#endif
}

UE59S_API void ue59s_on_context_lost(void)
{
	// Zero all GPU object handles WITHOUT calling delete APIs on a lost context/device.
	if (GMeshes)
	{
#if UE59_FEAT_LOD
		const int lodCount = MAX_LOD_LEVELS;
#else
		const int lodCount = 1;
#endif
		for (int i = 0; i < GMeshCap; ++i)
		{
			for (int l = 0; l < lodCount; ++l) GMeshes[i].lods[l] = {};
			GMeshes[i].valid = false;
		}
	}
	if (GTextures)
	{
		for (int i = 0; i < GTexCap; ++i) GTextures[i] = {};
	}
	GBackdropVAO = 0; GBackdropVBO = 0; GBackdropIBO = 0;
	GBackdropArc = 0.0f; GBackdropRadius = 0.0f; GBackdropHorizonV = 0.0f;
#if defined(__EMSCRIPTEN__) && UE59_WEB_BACKEND_WGPU
	if (GActiveBackend == UE59_BACKEND_WEBGPU)
	{
		ue59w_dispose(1);
		WgpuFreeStaging();
	}
#endif
#if UE59_WEB_BACKEND_GL2
	GDummyWhiteTex = 0;
	GInstMatVBO = 0;
	GInstColorVBO = 0;
	GEmptyVAO = 0;
	GProgSky = 0; GProgBackdrop = 0; GProgScene = 0;
#if UE59_FEAT_SKINNING
	GProgSceneSkin = 0;
#endif
#if UE59_FEAT_SHADOWS
	GProgShadow = 0;
#if UE59_FEAT_SKINNING
	GProgShadowSkin = 0;
#endif
	GShadowFBO = 0; GShadowTex = 0;
#endif
#if UE59_FEAT_PLANAR_REFL
	GReflFBO = 0; GReflColorTex = 0; GReflDepthRB = 0;
#endif
#if UE59_FEAT_MOTES
	GProgVfx = 0; GVfxVAO = 0; GVfxQuadVBO = 0; GVfxInstVBO = 0;
#endif
#if UE59_FEAT_BLOOM
	GProgBloomDown = 0; GProgBloomUp = 0; GProgComp = 0;
	GSceneFBO = 0; GSceneColorTex = 0; GSceneDepthRB = 0;
	for (int i = 0; i < 4; ++i) { GBloomFBO[i] = 0; GBloomTex[i] = 0; }
#endif
#if defined(__EMSCRIPTEN__)
	GWebGL = 0;
#endif
#endif
	FreeHostTables();
	GActiveBackend = UE59_BACKEND_NONE;
	GInited = false;
}

UE59S_API int ue59s_init(const char* canvasSelector, int width, int height, int shadowRes)
{
	if (GInited) ue59s_dispose();

	GWidth = width > 0 ? width : 1;
	GHeight = height > 0 ? height : 1;
	GActiveBackend = UE59_BACKEND_NONE;

	// Reset shared host state before backend selection
	FreeHostTables();
	memset(GPointLights, 0, sizeof(GPointLights));
	memset(GSpotLights, 0, sizeof(GSpotLights));
	GElapsedTime = 0.0f;
	GUseCustomClear = false;
	GDrawSky = true;
	GFogColorMode[3] = 0.0f;
	GBackdropTexA = -1;
	GBackdropTexB = -1;
	GBackdropBlendB = 0.0f;
	GCamUp = { 0.0f, 1.0f, 0.0f };
	GFrustumOffX = 0.0f;
	GFrustumOffY = 0.0f;
	GCamOrtho = false;
#if UE59_FEAT_LOD
	GLodDistScale = 1.0f;
	GForcedLod = -1;
#endif
#if UE59_FEAT_PLANAR_REFL
	GReflEnabled = false;
	GReflPlaneY = 0.0f;
	GReflStrength = 0.65f;
	GReflTint[0] = GReflTint[1] = GReflTint[2] = 1.0f;
#endif
#if UE59_FEAT_BLOOM
	GBloomThreshold = 0.92f;
	GBloomIntensity = 0.22f;
#endif
#if UE59_FEAT_MOTES
	GGlowCount = 0;
	GPaperCount = 0;
#endif
#if UE59_FEAT_SHADOWS
	int effShadowRes = shadowRes > 0 ? shadowRes : 1024;
	if (effShadowRes < 256) effShadowRes = 512;
	if (effShadowRes > 2048) effShadowRes = 2048;
	GShadowRes = effShadowRes;
#else
	(void)shadowRes;
#endif

	// 1. Try WebGPU first (Web default when available & healthy; falls back cleanly to WebGL2)
	//    Create all device layouts/targets/shaders BEFORE calling canvas.getContext('webgpu') so any
	//    initialization failure leaves the real <canvas> untouched for immediate WebGL2 fallback.
#if defined(__EMSCRIPTEN__) && UE59_WEB_BACKEND_WGPU
	{
		const int shArg =
#if UE59_FEAT_SHADOWS
			GShadowRes;
#else
			0;
#endif
		int align = ue59w_init(GWidth, GHeight, shArg, (int)ue59s_get_feature_mask());
		if (align > 0)
		{
			GWgpuUniformAlign = align;
			if (WgpuInitShaders() && ue59w_attach_canvas(canvasSelector))
			{
#if UE59_FEAT_SKINNING
				EnsureSkinCap(8);
#endif
				GActiveBackend = UE59_BACKEND_WEBGPU;
				GInited = true;
				RebuildBackdropCylinder(180.0f, 60.0f, 0.215f);
				UpdateCameraMatrices();
				return 1;
			}
			ue59w_dispose(0);
		}
	}
#endif

	// 2. WebGL2 fallback (Web) or native GLES 3.0 / OpenGL 3.3 Core (Android/iOS/macOS/Linux)
#if UE59_WEB_BACKEND_GL2
#if defined(__EMSCRIPTEN__)
	EmscriptenWebGLContextAttributes attrs;
	emscripten_webgl_init_context_attributes(&attrs);
	attrs.majorVersion = 2;
	attrs.minorVersion = 0;
	attrs.alpha = EM_TRUE;
	attrs.depth = EM_TRUE;
	attrs.stencil = EM_FALSE;
	attrs.antialias = EM_TRUE;
	attrs.premultipliedAlpha = EM_TRUE;
	attrs.preserveDrawingBuffer = EM_FALSE;
	attrs.powerPreference = EM_WEBGL_POWER_PREFERENCE_HIGH_PERFORMANCE;
	GWebGL = emscripten_webgl_create_context(canvasSelector ? canvasSelector : "#canvas", &attrs);
	if (GWebGL <= 0) return -1;
	emscripten_webgl_make_context_current(GWebGL);
	if (emscripten_webgl_enable_extension(GWebGL, "EXT_texture_filter_anisotropic") ||
		emscripten_webgl_enable_extension(GWebGL, "WEBKIT_EXT_texture_filter_anisotropic"))
	{
		glGetFloatv(GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT, &GMaxAniso);
		if (GMaxAniso > 8.0f) GMaxAniso = 8.0f;
		if (GMaxAniso < 1.0f) GMaxAniso = 1.0f;
	}
#if UE59_FEAT_BLOOM
	emscripten_webgl_enable_extension(GWebGL, "EXT_color_buffer_float");
	emscripten_webgl_enable_extension(GWebGL, "EXT_color_buffer_half_float");
#endif
#else
	(void)canvasSelector;
	GMaxAniso = 1.0f;
	GLint numExt = 0;
	glGetIntegerv(GL_NUM_EXTENSIONS, &numExt);
	for (GLint ei = 0; ei < numExt; ++ei)
	{
		const char* ext = (const char*)glGetStringi(GL_EXTENSIONS, (GLuint)ei);
		if (ext && strcmp(ext, "GL_EXT_texture_filter_anisotropic") == 0)
		{
			glGetFloatv(GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT, &GMaxAniso);
			if (GMaxAniso > 8.0f) GMaxAniso = 8.0f;
			if (GMaxAniso < 1.0f) GMaxAniso = 1.0f;
			break;
		}
	}
#endif

	// 1x1 white dummy texture so all sampler2D units always reference a complete texture object
	{
		static const uint8_t kWhite[4] = { 255, 255, 255, 255 };
		glGenTextures(1, &GDummyWhiteTex);
		glBindTexture(GL_TEXTURE_2D, GDummyWhiteTex);
		glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, kWhite);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
		for (int unit = 0; unit <= 5; ++unit)
		{
			if (unit == 1) continue; // unit 1 is reserved for sampler2DShadow
			glActiveTexture((GLenum)(GL_TEXTURE0 + unit));
			glBindTexture(GL_TEXTURE_2D, GDummyWhiteTex);
		}
		glActiveTexture(GL_TEXTURE0);
	}

	GProgSky = LinkProgram(kSkyVS, kSkyFS);
	GProgBackdrop = LinkProgram(kBackdropVS, kBackdropFS);
	GProgScene = LinkProgram(kSceneVS, kSceneFS);
	if (!GProgSky || !GProgBackdrop || !GProgScene) return -2;

	U_Sky.camFwd     = glGetUniformLocation(GProgSky, "u_camFwd");
	U_Sky.camRight   = glGetUniformLocation(GProgSky, "u_camRight");
	U_Sky.camUp      = glGetUniformLocation(GProgSky, "u_camUp");
	U_Sky.tanHalfFov = glGetUniformLocation(GProgSky, "u_tanHalfFov");
	U_Sky.aspect     = glGetUniformLocation(GProgSky, "u_aspect");
	U_Sky.zenith     = glGetUniformLocation(GProgSky, "u_zenith");
	U_Sky.horizon    = glGetUniformLocation(GProgSky, "u_horizon");

	U_Bd.viewProj = glGetUniformLocation(GProgBackdrop, "u_viewProj");
	U_Bd.camPos   = glGetUniformLocation(GProgBackdrop, "u_camPos");
	U_Bd.texA     = glGetUniformLocation(GProgBackdrop, "u_texA");
	U_Bd.texB     = glGetUniformLocation(GProgBackdrop, "u_texB");
	U_Bd.blendB   = glGetUniformLocation(GProgBackdrop, "u_blendB");
	U_Bd.hasB     = glGetUniformLocation(GProgBackdrop, "u_hasB");
	glUseProgram(GProgBackdrop);
	glUniform1i(U_Bd.texA, 0);
	glUniform1i(U_Bd.texB, 2);

	QuerySceneUniforms(GProgScene, U_Sc);

#if UE59_FEAT_SKINNING
	GProgSceneSkin = LinkProgram(kSceneSkinnedVS, kSceneFS);
	if (!GProgSceneSkin) return -6;
	QuerySceneUniforms(GProgSceneSkin, U_ScSkin);
	EnsureSkinCap(8);
#endif

#if UE59_FEAT_SHADOWS
	GProgShadow = LinkProgram(kShadowVS, kShadowFS);
	if (!GProgShadow) return -3;
	U_ShLightVP   = glGetUniformLocation(GProgShadow, "u_lightVP");
	U_ShAlbedo    = glGetUniformLocation(GProgShadow, "u_albedo");
	U_ShAlphaTest = glGetUniformLocation(GProgShadow, "u_alphaTest");
	glUseProgram(GProgShadow);
	glUniform1i(U_ShAlbedo, 0);
#if UE59_FEAT_SKINNING
	GProgShadowSkin = LinkProgram(kShadowSkinnedVS, kShadowFS);
	if (!GProgShadowSkin) return -7;
	U_ShSkinLightVP   = glGetUniformLocation(GProgShadowSkin, "u_lightVP");
	U_ShSkinAlbedo    = glGetUniformLocation(GProgShadowSkin, "u_albedo");
	U_ShSkinAlphaTest = glGetUniformLocation(GProgShadowSkin, "u_alphaTest");
	U_ShSkinBones     = glGetUniformLocation(GProgShadowSkin, "u_bones");
	glUseProgram(GProgShadowSkin);
	glUniform1i(U_ShSkinAlbedo, 0);
#endif
	InitShadowTarget(GShadowRes);
#endif

	glGenVertexArrays(1, &GEmptyVAO);
	glGenBuffers(1, &GInstMatVBO);
	glBindBuffer(GL_ARRAY_BUFFER, GInstMatVBO);
	glBufferData(GL_ARRAY_BUFFER, 64 * 32, nullptr, GL_STREAM_DRAW);
	glGenBuffers(1, &GInstColorVBO);
	glBindBuffer(GL_ARRAY_BUFFER, GInstColorVBO);
	glBufferData(GL_ARRAY_BUFFER, 16 * 32, nullptr, GL_STREAM_DRAW);

#if UE59_FEAT_MOTES
	GProgVfx = LinkProgram(kVfxVS, kVfxFS);
	if (!GProgVfx) return -4;
	U_VfxVP    = glGetUniformLocation(GProgVfx, "u_viewProj");
	U_VfxRight = glGetUniformLocation(GProgVfx, "u_camRight");
	U_VfxUp    = glGetUniformLocation(GProgVfx, "u_camUp");
	U_VfxMode  = glGetUniformLocation(GProgVfx, "u_mode");

	static const float kQuad[8] = { -0.5f, -0.5f,  0.5f, -0.5f, -0.5f,  0.5f,  0.5f,  0.5f };
	glGenVertexArrays(1, &GVfxVAO);
	glGenBuffers(1, &GVfxQuadVBO);
	glGenBuffers(1, &GVfxInstVBO);
	glBindVertexArray(GVfxVAO);
	glBindBuffer(GL_ARRAY_BUFFER, GVfxQuadVBO);
	glBufferData(GL_ARRAY_BUFFER, sizeof(kQuad), kQuad, GL_STATIC_DRAW);
	glEnableVertexAttribArray(0);
	glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 8, (void*)0);
	glBindBuffer(GL_ARRAY_BUFFER, GVfxInstVBO);
	glBufferData(GL_ARRAY_BUFFER, sizeof(UE59VfxBillboard) * 64, nullptr, GL_STREAM_DRAW);
	glEnableVertexAttribArray(1);
	glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(UE59VfxBillboard), (void*)0);
	glVertexAttribDivisor(1, 1);
	glEnableVertexAttribArray(2);
	glVertexAttribPointer(2, 3, GL_FLOAT, GL_FALSE, sizeof(UE59VfxBillboard), (void*)12);
	glVertexAttribDivisor(2, 1);
	glEnableVertexAttribArray(3);
	glVertexAttribPointer(3, 4, GL_FLOAT, GL_FALSE, sizeof(UE59VfxBillboard), (void*)24);
	glVertexAttribDivisor(3, 1);
	glBindVertexArray(0);
#endif

#if UE59_FEAT_BLOOM
	GProgBloomDown = LinkProgram(kFullVS, kBloomDownFS);
	GProgBloomUp   = LinkProgram(kFullVS, kBloomUpFS);
	GProgComp      = LinkProgram(kFullVS, kCompositeFS);
	if (!GProgBloomDown || !GProgBloomUp || !GProgComp) return -5;
	U_BD_Tex   = glGetUniformLocation(GProgBloomDown, "u_tex");
	U_BD_Texel = glGetUniformLocation(GProgBloomDown, "u_texel");
	U_BD_First = glGetUniformLocation(GProgBloomDown, "u_first");
	U_BD_Thresh = glGetUniformLocation(GProgBloomDown, "u_threshold");
	U_BU_Tex   = glGetUniformLocation(GProgBloomUp, "u_tex");
	U_BU_Texel = glGetUniformLocation(GProgBloomUp, "u_texel");
	U_Comp_Scene     = glGetUniformLocation(GProgComp, "u_scene");
	U_Comp_Bloom     = glGetUniformLocation(GProgComp, "u_bloom");
	U_Comp_Intensity = glGetUniformLocation(GProgComp, "u_intensity");
	ResizeBloomTargets(GWidth, GHeight);
#endif

#if UE59_FEAT_PLANAR_REFL
	ResizeReflTarget(GWidth, GHeight);
#endif

	GActiveBackend = UE59_BACKEND_WEBGL2;
	RebuildBackdropCylinder(180.0f, 60.0f, 0.215f);
	UpdateCameraMatrices();

	glBindFramebuffer(GL_FRAMEBUFFER, GDefaultFbo);
	glEnable(GL_DEPTH_TEST);
	glDepthFunc(GL_LEQUAL);
	glEnable(GL_CULL_FACE);
	glCullFace(GL_BACK);
	glFrontFace(GL_CCW);
	glVertexAttrib4f(10, 1.0f, 1.0f, 1.0f, 1.0f);

	GInited = true;
	return 1;
#else
	return -1;
#endif
}

UE59S_API void ue59s_resize(int width, int height)
{
	if (width < 1) width = 1;
	if (height < 1) height = 1;
	GWidth = width;
	GHeight = height;
	if (!GInited) return;
#if defined(__EMSCRIPTEN__) && UE59_WEB_BACKEND_WGPU
	if (GActiveBackend == UE59_BACKEND_WEBGPU)
	{
		ue59w_resize(GWidth, GHeight);
		UpdateCameraMatrices();
		return;
	}
#endif
#if UE59_WEB_BACKEND_GL2
#if UE59_FEAT_BLOOM
	ResizeBloomTargets(GWidth, GHeight);
#endif
#if UE59_FEAT_PLANAR_REFL
	ResizeReflTarget(GWidth, GHeight);
#endif
#endif
	UpdateCameraMatrices();
}

UE59S_API void ue59s_dispose(void)
{
	if (!GInited) return;
#if defined(__EMSCRIPTEN__) && UE59_WEB_BACKEND_WGPU
	if (GActiveBackend == UE59_BACKEND_WEBGPU)
	{
		ue59w_dispose(0);
		WgpuFreeStaging();
		GBackdropVAO = 0; GBackdropVBO = 0; GBackdropIBO = 0;
		GBackdropArc = 0.0f; GBackdropRadius = 0.0f; GBackdropHorizonV = 0.0f;
		FreeHostTables();
		GActiveBackend = UE59_BACKEND_NONE;
		GInited = false;
		return;
	}
#endif
#if UE59_WEB_BACKEND_GL2
	if (GMeshes)
	{
#if UE59_FEAT_LOD
		const int lodCount = MAX_LOD_LEVELS;
#else
		const int lodCount = 1;
#endif
		for (int i = 0; i < GMeshCap; ++i)
		{
			for (int l = 0; l < lodCount; ++l)
			{
				if (GMeshes[i].lods[l].vao) glDeleteVertexArrays(1, &GMeshes[i].lods[l].vao);
				if (GMeshes[i].lods[l].vbo) glDeleteBuffers(1, &GMeshes[i].lods[l].vbo);
				if (GMeshes[i].lods[l].ibo) glDeleteBuffers(1, &GMeshes[i].lods[l].ibo);
				if (GMeshes[i].lods[l].colorVbo) glDeleteBuffers(1, &GMeshes[i].lods[l].colorVbo);
			}
		}
	}
	if (GTextures)
	{
		for (int i = 0; i < GTexCap; ++i)
		{
			if (GTextures[i].id) glDeleteTextures(1, &GTextures[i].id);
		}
	}
	if (GDummyWhiteTex) { glDeleteTextures(1, &GDummyWhiteTex); GDummyWhiteTex = 0; }
	if (GInstMatVBO) { glDeleteBuffers(1, &GInstMatVBO); GInstMatVBO = 0; }
	if (GInstColorVBO) { glDeleteBuffers(1, &GInstColorVBO); GInstColorVBO = 0; }
	if (GEmptyVAO) { glDeleteVertexArrays(1, &GEmptyVAO); GEmptyVAO = 0; }
	if (GBackdropVAO) { glDeleteVertexArrays(1, &GBackdropVAO); GBackdropVAO = 0; }
	if (GBackdropVBO) { glDeleteBuffers(1, &GBackdropVBO); GBackdropVBO = 0; }
	if (GBackdropIBO) { glDeleteBuffers(1, &GBackdropIBO); GBackdropIBO = 0; }
	GBackdropArc = 0.0f; GBackdropRadius = 0.0f; GBackdropHorizonV = 0.0f;
	if (GProgSky) { glDeleteProgram(GProgSky); GProgSky = 0; }
	if (GProgBackdrop) { glDeleteProgram(GProgBackdrop); GProgBackdrop = 0; }
	if (GProgScene) { glDeleteProgram(GProgScene); GProgScene = 0; }
#if UE59_FEAT_SKINNING
	if (GProgSceneSkin) { glDeleteProgram(GProgSceneSkin); GProgSceneSkin = 0; }
#endif
#if UE59_FEAT_SHADOWS
	if (GProgShadow) { glDeleteProgram(GProgShadow); GProgShadow = 0; }
#if UE59_FEAT_SKINNING
	if (GProgShadowSkin) { glDeleteProgram(GProgShadowSkin); GProgShadowSkin = 0; }
#endif
	if (GShadowFBO) { glDeleteFramebuffers(1, &GShadowFBO); GShadowFBO = 0; }
	if (GShadowTex) { glDeleteTextures(1, &GShadowTex); GShadowTex = 0; }
#endif
#if UE59_FEAT_PLANAR_REFL
	if (GReflFBO) { glDeleteFramebuffers(1, &GReflFBO); GReflFBO = 0; }
	if (GReflColorTex) { glDeleteTextures(1, &GReflColorTex); GReflColorTex = 0; }
	if (GReflDepthRB) { glDeleteRenderbuffers(1, &GReflDepthRB); GReflDepthRB = 0; }
#endif
#if UE59_FEAT_MOTES
	if (GProgVfx) { glDeleteProgram(GProgVfx); GProgVfx = 0; }
	if (GVfxVAO) { glDeleteVertexArrays(1, &GVfxVAO); GVfxVAO = 0; }
	if (GVfxQuadVBO) { glDeleteBuffers(1, &GVfxQuadVBO); GVfxQuadVBO = 0; }
	if (GVfxInstVBO) { glDeleteBuffers(1, &GVfxInstVBO); GVfxInstVBO = 0; }
#endif
#if UE59_FEAT_BLOOM
	if (GProgBloomDown) { glDeleteProgram(GProgBloomDown); GProgBloomDown = 0; }
	if (GProgBloomUp) { glDeleteProgram(GProgBloomUp); GProgBloomUp = 0; }
	if (GProgComp) { glDeleteProgram(GProgComp); GProgComp = 0; }
	if (GSceneFBO) { glDeleteFramebuffers(1, &GSceneFBO); GSceneFBO = 0; }
	if (GSceneColorTex) { glDeleteTextures(1, &GSceneColorTex); GSceneColorTex = 0; }
	if (GSceneDepthRB) { glDeleteRenderbuffers(1, &GSceneDepthRB); GSceneDepthRB = 0; }
	for (int i = 0; i < 4; ++i)
	{
		if (GBloomFBO[i]) { glDeleteFramebuffers(1, &GBloomFBO[i]); GBloomFBO[i] = 0; }
		if (GBloomTex[i]) { glDeleteTextures(1, &GBloomTex[i]); GBloomTex[i] = 0; }
	}
#endif
#if defined(__EMSCRIPTEN__)
	if (GWebGL > 0) { emscripten_webgl_destroy_context(GWebGL); GWebGL = 0; }
#endif
#endif // UE59_WEB_BACKEND_GL2
	FreeHostTables();
	GActiveBackend = UE59_BACKEND_NONE;
	GInited = false;
}

static int DispatchUploadMeshLod(int slot, int lodLevel,
	const void* verts, int vertCount, int vertStride, bool skinned,
	const void* indices, int indexCount, bool isU32, int dynamicVerts)
{
#if defined(__EMSCRIPTEN__) && UE59_WEB_BACKEND_WGPU
	if (GActiveBackend == UE59_BACKEND_WEBGPU)
		return WgpuUploadMeshLod(slot, lodLevel, verts, vertCount, vertStride, skinned, indices, indexCount, isU32, dynamicVerts);
#endif
#if UE59_WEB_BACKEND_GL2
	return UploadMeshLodInternal(slot, lodLevel, verts, vertCount, vertStride, skinned,
		indices, indexCount, isU32 ? GL_UNSIGNED_INT : GL_UNSIGNED_SHORT, dynamicVerts);
#else
	(void)slot; (void)lodLevel; (void)verts; (void)vertCount; (void)vertStride;
	(void)skinned; (void)indices; (void)indexCount; (void)isU32; (void)dynamicVerts;
	return 0;
#endif
}

static int DispatchUploadMeshColors(int slot, int lodLevel, const float* rgba, int vertCount, int dynamic)
{
#if defined(__EMSCRIPTEN__) && UE59_WEB_BACKEND_WGPU
	if (GActiveBackend == UE59_BACKEND_WEBGPU)
		return WgpuUploadMeshColors(slot, lodLevel, rgba, vertCount, dynamic);
#endif
#if UE59_WEB_BACKEND_GL2
	return UploadMeshColorsInternal(slot, lodLevel, rgba, vertCount, dynamic);
#else
	(void)slot; (void)lodLevel; (void)rgba; (void)vertCount; (void)dynamic;
	return 0;
#endif
}

UE59S_API int ue59s_upload_mesh(int slot, const UE59SceneVert* verts, int vertCount,
                                const uint16_t* indices, int indexCount, int dynamicVerts)
{
	return DispatchUploadMeshLod(slot, 0, verts, vertCount, (int)sizeof(UE59SceneVert), false,
		indices, indexCount, false, dynamicVerts);
}

UE59S_API int ue59s_upload_mesh_u32(int slot, const UE59SceneVert* verts, int vertCount,
                                    const uint32_t* indices, int indexCount, int dynamicVerts)
{
	return DispatchUploadMeshLod(slot, 0, verts, vertCount, (int)sizeof(UE59SceneVert), false,
		indices, indexCount, true, dynamicVerts);
}

UE59S_API int ue59s_upload_mesh_colors(int slot, const float* rgba, int vertCount, int dynamic)
{
	return DispatchUploadMeshColors(slot, 0, rgba, vertCount, dynamic);
}

#if UE59_FEAT_SKINNING
UE59S_API int ue59s_upload_skinned_mesh(int slot, const UE59SkinnedVert* verts, int vertCount,
                                        const uint16_t* indices, int indexCount)
{
	return DispatchUploadMeshLod(slot, 0, verts, vertCount, (int)sizeof(UE59SkinnedVert), true,
		indices, indexCount, false, 0);
}

UE59S_API int ue59s_upload_skinned_mesh_u32(int slot, const UE59SkinnedVert* verts, int vertCount,
                                            const uint32_t* indices, int indexCount)
{
	return DispatchUploadMeshLod(slot, 0, verts, vertCount, (int)sizeof(UE59SkinnedVert), true,
		indices, indexCount, true, 0);
}

UE59S_API void ue59s_set_skin_palette(int paletteSlot, const float* boneMat4ColMajor, int boneCount)
{
	if (paletteSlot < 0 || !boneMat4ColMajor || boneCount <= 0) return;
	if (!EnsureSkinCap(paletteSlot + 1)) return;
	if (boneCount > MAX_SKIN_BONES) boneCount = MAX_SKIN_BONES;
	GSkinPalettes[paletteSlot].boneCount = boneCount;
	float* dst = GSkinPalettes[paletteSlot].rows;
	for (int b = 0; b < boneCount; ++b)
	{
		const float* m = boneMat4ColMajor + b * 16;
		float* r = dst + b * 12;
		// Pack top 3 rows of column-major 4x4 into 3 vec4 rows
		r[0] = m[0]; r[1] = m[4]; r[2]  = m[8];  r[3]  = m[12];
		r[4] = m[1]; r[5] = m[5]; r[6]  = m[9];  r[7]  = m[13];
		r[8] = m[2]; r[9] = m[6]; r[10] = m[10]; r[11] = m[14];
	}
}

UE59S_API void ue59s_set_instance_skin(int id, int paletteSlot)
{
	if (id < 0 || !EnsureInstCap(id + 1)) return;
	GInstances[id].skinSlot = paletteSlot;
}
#endif

#if UE59_FEAT_LOD
UE59S_API int ue59s_upload_mesh_lod(int slot, int lodLevel, const UE59SceneVert* verts, int vertCount,
                                    const uint16_t* indices, int indexCount)
{
	return DispatchUploadMeshLod(slot, lodLevel, verts, vertCount, (int)sizeof(UE59SceneVert), false,
		indices, indexCount, false, 0);
}

UE59S_API int ue59s_upload_mesh_lod_u32(int slot, int lodLevel, const UE59SceneVert* verts, int vertCount,
                                        const uint32_t* indices, int indexCount)
{
	return DispatchUploadMeshLod(slot, lodLevel, verts, vertCount, (int)sizeof(UE59SceneVert), false,
		indices, indexCount, true, 0);
}

UE59S_API int ue59s_upload_mesh_lod_colors(int slot, int lodLevel, const float* rgba, int vertCount, int dynamic)
{
	return DispatchUploadMeshColors(slot, lodLevel, rgba, vertCount, dynamic);
}

#if UE59_FEAT_SKINNING
UE59S_API int ue59s_upload_skinned_mesh_lod(int slot, int lodLevel, const UE59SkinnedVert* verts, int vertCount,
                                            const uint16_t* indices, int indexCount)
{
	return DispatchUploadMeshLod(slot, lodLevel, verts, vertCount, (int)sizeof(UE59SkinnedVert), true,
		indices, indexCount, false, 0);
}
#endif

UE59S_API void ue59s_set_mesh_lod_distances(int slot, float d1, float d2, float d3)
{
	if (slot < 0 || !EnsureMeshCap(slot + 1)) return;
	if (d1 < 0.0f) d1 = 0.0f;
	if (d2 < d1) d2 = d1;
	if (d3 < d2) d3 = d2;
	GMeshes[slot].lodDistSq[0] = d1 * d1;
	GMeshes[slot].lodDistSq[1] = d2 * d2;
	GMeshes[slot].lodDistSq[2] = d3 * d3;
}

UE59S_API void ue59s_set_lod_bias(float distScale, int forcedLod)
{
	GLodDistScale = (distScale > 0.01f) ? distScale : 0.01f;
	GForcedLod = forcedLod;
}
#endif

UE59S_API void ue59s_update_mesh_verts(int slot, const UE59SceneVert* verts, int vertCount)
{
	if (!GInited || slot < 0 || slot >= GMeshCap || !GMeshes[slot].valid || GMeshes[slot].skinned || !verts || vertCount <= 0) return;
	MeshLod& lod = GMeshes[slot].lods[0];
	if (!lod.valid || !lod.vbo) return;
	int n = vertCount < lod.vertCount ? vertCount : lod.vertCount;
#if defined(__EMSCRIPTEN__) && UE59_WEB_BACKEND_WGPU
	if (GActiveBackend == UE59_BACKEND_WEBGPU)
	{
		ue59w_update_buffer((int)lod.vbo, 0, verts, n * (int)sizeof(UE59SceneVert));
		return;
	}
#endif
#if UE59_WEB_BACKEND_GL2
	glBindBuffer(GL_ARRAY_BUFFER, lod.vbo);
	glBufferSubData(GL_ARRAY_BUFFER, 0, (GLsizeiptr)(n * (int)sizeof(UE59SceneVert)), verts);
#endif
}

UE59S_API int ue59s_upload_tex(int slot, int width, int height, const uint8_t* rgba, uint32_t flags)
{
	if (!GInited || slot < 0 || width <= 0 || height <= 0 || !rgba) return 0;
	if (!EnsureTexCap(slot + 1)) return 0;
	TexSlot& t = GTextures[slot];

	const uint8_t* src = rgba;
	uint8_t* flipped = nullptr;
	if (flags & UE59_TEX_FLIP_Y)
	{
		size_t rowBytes = (size_t)width * 4u;
		flipped = (uint8_t*)malloc(rowBytes * (size_t)height);
		if (flipped)
		{
			for (int y = 0; y < height; ++y)
				memcpy(flipped + (size_t)y * rowBytes, rgba + (size_t)(height - 1 - y) * rowBytes, rowBytes);
			src = flipped;
		}
	}

#if defined(__EMSCRIPTEN__) && UE59_WEB_BACKEND_WGPU
	if (GActiveBackend == UE59_BACKEND_WEBGPU)
	{
		int id = ue59w_upload_tex((int)t.id, width, height, src, flags);
		if (flipped) free(flipped);
		if (!id) return 0;
		t.id = (uint32_t)id; t.w = width; t.h = height; t.flags = flags; t.valid = true;
		return 1;
	}
#endif
#if UE59_WEB_BACKEND_GL2
	if (!t.id) glGenTextures(1, &t.id);
	glBindTexture(GL_TEXTURE_2D, t.id);
	glPixelStorei(GL_UNPACK_ALIGNMENT, 1);

	// Always upload as GL_RGBA8 so glGenerateMipmap is 100% legal in WebGL2/GLES3 (sRGB decoded in shader)
	const bool subUpdate = (t.valid && t.w == width && t.h == height);
	if (subUpdate)
		glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, src);
	else
		glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, src);
	if (flipped) free(flipped);

	if (!subUpdate || t.flags != flags || (flags & UE59_TEX_MIPMAP))
	{
		GLenum wrap = (flags & UE59_TEX_REPEAT) ? GL_REPEAT : GL_CLAMP_TO_EDGE;
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, (GLint)wrap);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, (GLint)wrap);
		if (flags & UE59_TEX_NEAREST)
		{
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
		}
		else if (flags & UE59_TEX_MIPMAP)
		{
			glGenerateMipmap(GL_TEXTURE_2D);
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
			if (GMaxAniso > 1.0f)
				glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MAX_ANISOTROPY_EXT, GMaxAniso);
		}
		else
		{
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
		}
	}

	t.w = width; t.h = height; t.flags = flags; t.valid = true;
	return 1;
#else
	if (flipped) free(flipped);
	return 0;
#endif
}

#if defined(__EMSCRIPTEN__)
UE59S_API int ue59s_upload_tex_js(int slot, int width, int height, uint32_t flags)
{
	if (!GInited || slot < 0 || width <= 0 || height <= 0) return 0;
	if (!EnsureTexCap(slot + 1)) return 0;
	TexSlot& t = GTextures[slot];
#if UE59_WEB_BACKEND_WGPU
	if (GActiveBackend == UE59_BACKEND_WEBGPU)
	{
		int id = ue59w_upload_tex_dom((int)t.id, width, height, flags);
		if (!id) return 0;
		t.id = (uint32_t)id; t.w = width; t.h = height; t.flags = flags; t.valid = true;
		return 1;
	}
#endif
#if UE59_WEB_BACKEND_GL2
	if (!t.id) glGenTextures(1, &t.id);
	const bool subUpdate = (t.valid && t.w == width && t.h == height);
	if (!ue59s_js_tex_image_2d_dom((int)t.id, (flags & UE59_TEX_FLIP_Y) ? 1 : 0, subUpdate ? 1 : 0, t.w, t.h)) return 0;

	if (!subUpdate || t.flags != flags || (flags & UE59_TEX_MIPMAP))
	{
		GLenum wrap = (flags & UE59_TEX_REPEAT) ? GL_REPEAT : GL_CLAMP_TO_EDGE;
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, (GLint)wrap);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, (GLint)wrap);
		if (flags & UE59_TEX_NEAREST)
		{
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
		}
		else if (flags & UE59_TEX_MIPMAP)
		{
			glGenerateMipmap(GL_TEXTURE_2D);
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
			if (GMaxAniso > 1.0f)
				glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MAX_ANISOTROPY_EXT, GMaxAniso);
		}
		else
		{
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
		}
	}

	t.w = width; t.h = height; t.flags = flags; t.valid = true;
	return 1;
#else
	return 0;
#endif
}
#endif

UE59S_API void ue59s_set_material(int slot, int texSlot, uint32_t flags,
                                  float baseR, float baseG, float baseB,
                                  float roughness, float metalness,
                                  float emissiveR, float emissiveG, float emissiveB,
                                  float emissiveIntensity, float alphaTest)
{
	if (slot < 0 || !EnsureMatCap(slot + 1)) return;
	MatSlot& m = GMats[slot];
	m.texSlot = texSlot;
	m.normalTexSlot = -1;
	m.mrTexSlot = -1;
	m.emissiveTexSlot = -1;
	m.normalScale = 1.0f;
	m.flags = flags;
	m.base[0] = baseR; m.base[1] = baseG; m.base[2] = baseB; m.base[3] = 1.0f;
	m.uvXform[0] = 0.0f; m.uvXform[1] = 0.0f; m.uvXform[2] = 1.0f; m.uvXform[3] = 1.0f;
	m.roughness = roughness;
	m.metalness = metalness;
	m.emissive[0] = emissiveR; m.emissive[1] = emissiveG; m.emissive[2] = emissiveB;
	m.emissiveIntensity = emissiveIntensity;
	m.alphaTest = alphaTest;
	m.renderOrder = 0;
	m.valid = true;
}

UE59S_API void ue59s_set_material_ext(int slot, float opacity,
                                      float uvOffU, float uvOffV,
                                      float uvScaleU, float uvScaleV)
{
	if (slot < 0 || !EnsureMatCap(slot + 1)) return;
	MatSlot& m = GMats[slot];
	m.base[3] = opacity;
	m.uvXform[0] = uvOffU;
	m.uvXform[1] = uvOffV;
	m.uvXform[2] = uvScaleU;
	m.uvXform[3] = uvScaleV;
}

UE59S_API void ue59s_set_material_maps(int slot, int normalTexSlot, int mrTexSlot,
                                       int emissiveTexSlot, float normalScale)
{
	if (slot < 0 || !EnsureMatCap(slot + 1)) return;
	MatSlot& m = GMats[slot];
	m.normalTexSlot = normalTexSlot;
	m.mrTexSlot = mrTexSlot;
	m.emissiveTexSlot = emissiveTexSlot;
	m.normalScale = normalScale;
}

UE59S_API void ue59s_set_material_order(int slot, int renderOrder)
{
	if (slot < 0 || !EnsureMatCap(slot + 1)) return;
	GMats[slot].renderOrder = renderOrder;
}

UE59S_API void ue59s_set_instance(int id, int meshSlot, int matSlot, uint32_t flags, const float* mat4ColMajor)
{
	if (id < 0 || !mat4ColMajor || !EnsureInstCap(id + 1)) return;
	InstanceSlot& inst = GInstances[id];
	inst.meshSlot = meshSlot;
	inst.matSlot = matSlot;
	inst.flags = flags;
	memcpy(inst.mat, mat4ColMajor, 64);
	inst.used = true;
}

UE59S_API void ue59s_set_instance_xform(int id, const float* mat4ColMajor)
{
	if (id < 0 || id >= GInstCap || !GInstances[id].used || !mat4ColMajor) return;
	memcpy(GInstances[id].mat, mat4ColMajor, 64);
}

UE59S_API void ue59s_set_instance_color(int id, float r, float g, float b, float a)
{
	if (id < 0 || !EnsureInstCap(id + 1)) return;
	InstanceSlot& inst = GInstances[id];
	inst.color[0] = r; inst.color[1] = g; inst.color[2] = b; inst.color[3] = a;
}

UE59S_API void ue59s_set_instance_visible(int id, int visible)
{
	if (id < 0 || id >= GInstCap || !GInstances[id].used) return;
	if (visible) GInstances[id].flags |= UE59_INST_VISIBLE;
	else GInstances[id].flags &= ~UE59_INST_VISIBLE;
}

UE59S_API void ue59s_clear_instances(void)
{
	if (!GInstances) return;
	for (int i = 0; i < GInstCap; ++i)
	{
		GInstances[i].used = false;
		GInstances[i].meshSlot = -1;
		GInstances[i].matSlot = -1;
		GInstances[i].skinSlot = -1;
		GInstances[i].flags = 0;
		GInstances[i].color[0] = GInstances[i].color[1] = GInstances[i].color[2] = GInstances[i].color[3] = 1.0f;
	}
}

UE59S_API void ue59s_set_sky(float zenithR, float zenithG, float zenithB,
                             float horizonR, float horizonG, float horizonB)
{
	GSkyZenith  = { zenithR, zenithG, zenithB };
	GSkyHorizon = { horizonR, horizonG, horizonB };
}

UE59S_API void ue59s_set_clear(float r, float g, float b, float a, int drawSky)
{
	GClearColor[0] = r; GClearColor[1] = g; GClearColor[2] = b; GClearColor[3] = a;
	GUseCustomClear = true;
	GDrawSky = (drawSky != 0);
}

UE59S_API void ue59s_set_fog(int enabled, float r, float g, float b,
                             float nearDist, float farDist, float expDensity)
{
	GFogColorMode[0] = r; GFogColorMode[1] = g; GFogColorMode[2] = b;
	GFogColorMode[3] = !enabled ? 0.0f : (expDensity > 0.0f ? 2.0f : 1.0f);
	GFogParams[0] = nearDist;
	GFogParams[1] = farDist;
	GFogParams[2] = expDensity;
}

#if UE59_FEAT_PLANAR_REFL
UE59S_API void ue59s_set_planar_reflection(int enabled, float planeY, float strength,
                                           float tintR, float tintG, float tintB)
{
	GReflEnabled = (enabled != 0);
	GReflPlaneY = planeY;
	GReflStrength = strength < 0.0f ? 0.0f : (strength > 1.0f ? 1.0f : strength);
	GReflTint[0] = tintR; GReflTint[1] = tintG; GReflTint[2] = tintB;
}
#endif

#if UE59_FEAT_BLOOM
UE59S_API void ue59s_set_bloom(float threshold, float intensity)
{
	GBloomThreshold = threshold;
	GBloomIntensity = intensity;
}
#endif

UE59S_API void ue59s_set_backdrop(int texSlotA, int texSlotB, float blendB,
                                  float arcDeg, float radius, float horizonV)
{
	GBackdropTexA = texSlotA;
	GBackdropTexB = texSlotB;
	GBackdropBlendB = blendB;
	if (GInited && arcDeg > 1.0f && radius > 1.0f)
		RebuildBackdropCylinder(arcDeg, radius, horizonV);
}

UE59S_API void ue59s_set_sun(float dirX, float dirY, float dirZ,
                             float sunR, float sunG, float sunB, float sunIntensity,
                             float ambR, float ambG, float ambB, float ambIntensity,
                             float skyR, float skyG, float skyB)
{
	GSunDir = V3Norm(V3(dirX, dirY, dirZ));
	GSunCol = { sunR, sunG, sunB };
	GSunInt = sunIntensity;
	GAmbCol = { ambR, ambG, ambB };
	GAmbInt = ambIntensity;
	GSkyLightCol = { skyR, skyG, skyB };
}

UE59S_API void ue59s_set_shadow_bounds(float targetX, float targetY, float targetZ,
                                       float halfExtent, float dist, float nearZ, float farZ)
{
#if UE59_FEAT_SHADOWS
	GShadowTarget = { targetX, targetY, targetZ };
	GShadowHalf = (halfExtent > 0.1f) ? halfExtent : 0.1f;
	GShadowDist = (dist > 0.1f) ? dist : 0.1f;
	GShadowNear = (nearZ > 0.001f) ? nearZ : 0.001f;
	GShadowFar  = (farZ > GShadowNear + 0.1f) ? farZ : (GShadowNear + 1.0f);
#else
	(void)targetX; (void)targetY; (void)targetZ; (void)halfExtent; (void)dist; (void)nearZ; (void)farZ;
#endif
}

UE59S_API void ue59s_set_point_light(int idx, float x, float y, float z,
                                     float r, float g, float b, float intensity, float range)
{
	if (idx < 0 || idx >= MAX_POINT_LIGHTS) return;
	GPointLights[idx] = { { x, y, z }, range, { r, g, b }, intensity };
}

UE59S_API void ue59s_set_spot_light(int idx, float x, float y, float z,
                                    float dirX, float dirY, float dirZ,
                                    float r, float g, float b, float intensity,
                                    float range, float cosOuter, float cosInner)
{
	if (idx < 0 || idx >= MAX_SPOT_LIGHTS) return;
	if (cosInner < cosOuter + 1e-4f) cosInner = cosOuter + 1e-4f;
	Vec3 d = V3Norm(V3(dirX, dirY, dirZ));
	GSpotLights[idx] = { { x, y, z }, range, { d.x, d.y, d.z }, cosOuter, { r, g, b }, intensity, cosInner };
}

UE59S_API void ue59s_set_camera(float eyeX, float eyeY, float eyeZ,
                                float tgtX, float tgtY, float tgtZ,
                                float fovYDeg, float nearZ, float farZ)
{
	GCamEye = { eyeX, eyeY, eyeZ };
	GCamTgt = { tgtX, tgtY, tgtZ };
	GCamFov = (fovYDeg < 1.0f) ? 1.0f : (fovYDeg > 175.0f ? 175.0f : fovYDeg);
	GCamNear = (nearZ > 0.001f) ? nearZ : 0.001f;
	GCamFar = (farZ > GCamNear + 0.01f) ? farZ : (GCamNear + 1.0f);
	GCamOrtho = false;
	UpdateCameraMatrices();
}

UE59S_API void ue59s_set_camera_up(float upX, float upY, float upZ)
{
	GCamUp = V3Norm(V3(upX, upY, upZ));
	UpdateCameraMatrices();
}

UE59S_API void ue59s_set_camera_view_offset(float ndcShiftX, float ndcShiftY)
{
	GFrustumOffX = ndcShiftX;
	GFrustumOffY = ndcShiftY;
	UpdateCameraMatrices();
}

UE59S_API void ue59s_set_camera_ortho(float eyeX, float eyeY, float eyeZ,
                                      float tgtX, float tgtY, float tgtZ,
                                      float left, float right, float bottom, float top,
                                      float nearZ, float farZ)
{
	GCamEye = { eyeX, eyeY, eyeZ };
	GCamTgt = { tgtX, tgtY, tgtZ };
	GOrthoL = left; GOrthoR = right; GOrthoB = bottom; GOrthoT = top;
	GCamNear = nearZ; GCamFar = farZ;
	GCamOrtho = true;
	UpdateCameraMatrices();
}

UE59S_API int ue59s_project(float wx, float wy, float wz, float* outNdcXyz)
{
	if (!outNdcXyz) return 0;
	const float* m = GViewProj.m;
	float cx = m[0] * wx + m[4] * wy + m[8]  * wz + m[12];
	float cy = m[1] * wx + m[5] * wy + m[9]  * wz + m[13];
	float cz = m[2] * wx + m[6] * wy + m[10] * wz + m[14];
	float cw = m[3] * wx + m[7] * wy + m[11] * wz + m[15];
	if (fabsf(cw) < 1e-6f) { outNdcXyz[0] = outNdcXyz[1] = outNdcXyz[2] = 0.0f; return 0; }
	float invW = 1.0f / cw;
	outNdcXyz[0] = cx * invW;
	outNdcXyz[1] = cy * invW;
	outNdcXyz[2] = cz * invW;
	return (cw > 0.0f && outNdcXyz[2] > -1.0f && outNdcXyz[2] < 1.0f) ? 1 : 0;
}

UE59S_API void ue59s_unproject_ray(float ndcX, float ndcY, float* outOriginAndDir6)
{
	if (!outOriginAndDir6) return;
	Vec3 fwd = V3Norm(V3Sub(GCamTgt, GCamEye));
	Vec3 uIn = V3Norm(GCamUp);
	if (fabsf(V3Dot(fwd, uIn)) > 0.998f)
		uIn = (fabsf(fwd.z) < 0.9f) ? V3(0.0f, 0.0f, -1.0f) : V3(1.0f, 0.0f, 0.0f);
	Vec3 right = V3Norm(V3Cross(fwd, uIn));
	Vec3 up = V3Cross(right, fwd);
	if (GCamOrtho)
	{
		float ox = 0.5f * (GOrthoL + GOrthoR) + ndcX * 0.5f * (GOrthoR - GOrthoL);
		float oy = 0.5f * (GOrthoB + GOrthoT) + ndcY * 0.5f * (GOrthoT - GOrthoB);
		Vec3 o = V3Add(GCamEye, V3Add(V3Mul(right, ox), V3Mul(up, oy)));
		outOriginAndDir6[0] = o.x; outOriginAndDir6[1] = o.y; outOriginAndDir6[2] = o.z;
		outOriginAndDir6[3] = fwd.x; outOriginAndDir6[4] = fwd.y; outOriginAndDir6[5] = fwd.z;
	}
	else
	{
		float aspect = (GHeight > 0) ? ((float)GWidth / (float)GHeight) : 1.0f;
		float th = tanf(GCamFov * 0.5f * DEG2RAD);
		Vec3 d = V3Norm(V3Add(fwd, V3Add(V3Mul(right, (ndcX + GFrustumOffX) * aspect * th), V3Mul(up, (ndcY + GFrustumOffY) * th))));
		outOriginAndDir6[0] = GCamEye.x; outOriginAndDir6[1] = GCamEye.y; outOriginAndDir6[2] = GCamEye.z;
		outOriginAndDir6[3] = d.x; outOriginAndDir6[4] = d.y; outOriginAndDir6[5] = d.z;
	}
}

UE59S_API void ue59s_set_vfx_buffers(const UE59VfxBillboard* glowPtr, int glowCount,
                                     const UE59VfxBillboard* paperPtr, int paperCount)
{
#if UE59_FEAT_MOTES
	if (glowPtr && glowCount > 0)
	{
		if (glowCount > MAX_HARD_SLOTS) glowCount = MAX_HARD_SLOTS;
		if (EnsureVfxCap(GGlowBuf, GGlowCap, glowCount))
		{
			memcpy(GGlowBuf, glowPtr, (size_t)glowCount * sizeof(UE59VfxBillboard));
			GGlowCount = glowCount;
		}
		else GGlowCount = 0;
	}
	else GGlowCount = 0;

	if (paperPtr && paperCount > 0)
	{
		if (paperCount > MAX_HARD_SLOTS) paperCount = MAX_HARD_SLOTS;
		if (EnsureVfxCap(GPaperBuf, GPaperCap, paperCount))
		{
			memcpy(GPaperBuf, paperPtr, (size_t)paperCount * sizeof(UE59VfxBillboard));
			GPaperCount = paperCount;
		}
		else GPaperCount = 0;
	}
	else GPaperCount = 0;
#else
	(void)glowPtr; (void)glowCount; (void)paperPtr; (void)paperCount;
#endif
}

#if UE59_FEAT_EMBED_BRIDGE
UE59S_API void ue59s_set_host_callback(UE59SceneHostEmitFn cb, void* user)
{
	GHostCb = cb;
	GHostUser = user;
}

UE59S_API void ue59s_emit_metrics(void)
{
	float avgMs = (GStatFrames > 0 && GStatAccumTime > 0.0f) ? ((GStatAccumTime / (float)GStatFrames) * 1000.0f) : 16.67f;
	float fps = (avgMs > 0.01f) ? (1000.0f / avgMs) : 60.0f;
	EmitMetricsNow(fps, avgMs);
}
#endif

UE59S_API void ue59s_render(float dtSeconds)
{
	if (!GInited) return;
	if (dtSeconds > 0.0f && dtSeconds < 1.0f) GElapsedTime += dtSeconds;
	GStatDraws = 0;
	GStatTris = 0;
	GStatInstances = 0;

	// Pack light uniform arrays and camera basis once (shared across WebGPU & WebGL2)
	float ptPR[MAX_POINT_LIGHTS * 4], ptCI[MAX_POINT_LIGHTS * 4];
	for (int i = 0; i < MAX_POINT_LIGHTS; ++i)
	{
		ptPR[i * 4 + 0] = GPointLights[i].pos[0]; ptPR[i * 4 + 1] = GPointLights[i].pos[1];
		ptPR[i * 4 + 2] = GPointLights[i].pos[2]; ptPR[i * 4 + 3] = GPointLights[i].range;
		ptCI[i * 4 + 0] = GPointLights[i].col[0]; ptCI[i * 4 + 1] = GPointLights[i].col[1];
		ptCI[i * 4 + 2] = GPointLights[i].col[2]; ptCI[i * 4 + 3] = GPointLights[i].intensity;
	}
	float spPR[MAX_SPOT_LIGHTS * 4], spDC[MAX_SPOT_LIGHTS * 4], spCI[MAX_SPOT_LIGHTS * 4], spI[MAX_SPOT_LIGHTS];
	for (int i = 0; i < MAX_SPOT_LIGHTS; ++i)
	{
		spPR[i * 4 + 0] = GSpotLights[i].pos[0]; spPR[i * 4 + 1] = GSpotLights[i].pos[1];
		spPR[i * 4 + 2] = GSpotLights[i].pos[2]; spPR[i * 4 + 3] = GSpotLights[i].range;
		spDC[i * 4 + 0] = GSpotLights[i].dir[0]; spDC[i * 4 + 1] = GSpotLights[i].dir[1];
		spDC[i * 4 + 2] = GSpotLights[i].dir[2]; spDC[i * 4 + 3] = GSpotLights[i].cosOuter;
		spCI[i * 4 + 0] = GSpotLights[i].col[0]; spCI[i * 4 + 1] = GSpotLights[i].col[1];
		spCI[i * 4 + 2] = GSpotLights[i].col[2]; spCI[i * 4 + 3] = GSpotLights[i].intensity;
		spI[i] = GSpotLights[i].cosInner;
	}

	Vec3 camFwd = V3Norm(V3Sub(GCamTgt, GCamEye));
	Vec3 camUpIn = V3Norm(GCamUp);
	if (fabsf(V3Dot(camFwd, camUpIn)) > 0.998f)
		camUpIn = (fabsf(camFwd.z) < 0.9f) ? V3(0.0f, 0.0f, -1.0f) : V3(1.0f, 0.0f, 0.0f);
	Vec3 camRight = V3Norm(V3Cross(camFwd, camUpIn));
	Vec3 camUp = V3Cross(camRight, camFwd);
	float aspect = (GHeight > 0) ? ((float)GWidth / (float)GHeight) : 1.0f;

#if defined(__EMSCRIPTEN__) && UE59_WEB_BACKEND_WGPU
	if (GActiveBackend == UE59_BACKEND_WEBGPU)
	{
		WgpuRenderFrame(ptPR, ptCI, spPR, spDC, spCI, spI, camFwd, camRight, camUp, aspect);
	}
	else
#endif
	{
#if UE59_WEB_BACKEND_GL2
	glVertexAttrib4f(10, 1.0f, 1.0f, 1.0f, 1.0f);

	// ---- Pass 1: Directional Sun Hardware PCF Shadow Map ----
#if UE59_FEAT_SHADOWS
	Mat4 lightVP = M4Ident();
	{
		Vec3 lightEye = V3Add(GShadowTarget, V3Mul(GSunDir, GShadowDist));
		Vec3 up = (fabsf(GSunDir.y) > 0.96f) ? V3(0.0f, 0.0f, 1.0f) : V3(0.0f, 1.0f, 0.0f);
		Mat4 lView = M4LookAt(lightEye, GShadowTarget, up);
		Mat4 lProj = M4Ortho(-GShadowHalf, GShadowHalf, -GShadowHalf, GShadowHalf, GShadowNear, GShadowFar);
		lightVP = M4Mul(lProj, lView);

		glBindFramebuffer(GL_FRAMEBUFFER, GShadowFBO);
		glViewport(0, 0, GShadowRes, GShadowRes);
		glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
		glDepthMask(GL_TRUE);
		glEnable(GL_DEPTH_TEST);
		glClear(GL_DEPTH_BUFFER_BIT);
		glEnable(GL_POLYGON_OFFSET_FILL);
		glPolygonOffset(2.2f, 4.0f);

		int batches = GatherBatches(true, false, false, GCamEye);
		int activeSkinMode = -1;
		int lastSkinPalette = -1;
		for (int b = 0; b < batches; ++b)
		{
			const BatchKey& bk = GBatches[b];
			const MeshLod& lod = GMeshes[bk.meshSlot].lods[bk.lodLevel];
			const MatSlot& mat = GMats[bk.matSlot];
			const bool isCutout = (mat.flags & UE59_MAT_ALPHA_CUTOUT) != 0;
			const int wantSkin = (bk.skinSlot >= 0) ? 1 : 0;
#if UE59_FEAT_SKINNING
			if (wantSkin != activeSkinMode)
			{
				glUseProgram(wantSkin ? GProgShadowSkin : GProgShadow);
				glUniformMatrix4fv(wantSkin ? U_ShSkinLightVP : U_ShLightVP, 1, GL_FALSE, lightVP.m);
				activeSkinMode = wantSkin;
				lastSkinPalette = -1;
			}
			if (wantSkin && bk.skinSlot != lastSkinPalette)
			{
				glUniform4fv(U_ShSkinBones, GSkinPalettes[bk.skinSlot].boneCount * 3, GSkinPalettes[bk.skinSlot].rows);
				lastSkinPalette = bk.skinSlot;
			}
			glUniform1f(wantSkin ? U_ShSkinAlphaTest : U_ShAlphaTest, isCutout ? mat.alphaTest : 0.0f);
#else
			(void)wantSkin; (void)lastSkinPalette;
			if (activeSkinMode < 0)
			{
				glUseProgram(GProgShadow);
				glUniformMatrix4fv(U_ShLightVP, 1, GL_FALSE, lightVP.m);
				activeSkinMode = 0;
			}
			glUniform1f(U_ShAlphaTest, isCutout ? mat.alphaTest : 0.0f);
#endif
			if (isCutout && mat.texSlot >= 0 && mat.texSlot < GTexCap && GTextures[mat.texSlot].valid)
			{
				glActiveTexture(GL_TEXTURE0);
				glBindTexture(GL_TEXTURE_2D, GTextures[mat.texSlot].id);
				glDisable(GL_CULL_FACE);
			}
			else if (mat.flags & UE59_MAT_DOUBLE_SIDED)
			{
				glDisable(GL_CULL_FACE);
			}
			else
			{
				glEnable(GL_CULL_FACE);
				glFrontFace(bk.negDet ? GL_CW : GL_CCW);
			}
			glBindVertexArray(lod.vao);
			BindInstanceMatOffset(bk.offset, false);
			glDrawElementsInstanced(GL_TRIANGLES, lod.indexCount, lod.isU32 ? GL_UNSIGNED_INT : GL_UNSIGNED_SHORT, 0, bk.count);
			GStatDraws++;
			GStatTris += (lod.indexCount / 3) * bk.count;
		}
		glFrontFace(GL_CCW);
		glDisable(GL_POLYGON_OFFSET_FILL);
		glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
		glBindFramebuffer(GL_FRAMEBUFFER, GDefaultFbo);
	}
#endif

#if UE59_FEAT_SHADOWS
	glActiveTexture(GL_TEXTURE1);
	glBindTexture(GL_TEXTURE_2D, GShadowTex);
#endif

	auto drawSkyAndBackdrop = [&](const Mat4& vp, Vec3 eye, Vec3 fwd, Vec3 right, Vec3 up, float asp) {
		if (GDrawSky)
		{
			glDisable(GL_DEPTH_TEST);
			glDepthMask(GL_FALSE);
			glDisable(GL_CULL_FACE);
			glDisable(GL_BLEND);
			glUseProgram(GProgSky);
			glUniform3f(U_Sky.camFwd, fwd.x, fwd.y, fwd.z);
			glUniform3f(U_Sky.camRight, right.x, right.y, right.z);
			glUniform3f(U_Sky.camUp, up.x, up.y, up.z);
			glUniform1f(U_Sky.tanHalfFov, tanf(GCamFov * 0.5f * DEG2RAD));
			glUniform1f(U_Sky.aspect, asp);
			glUniform3f(U_Sky.zenith, GSkyZenith.x, GSkyZenith.y, GSkyZenith.z);
			glUniform3f(U_Sky.horizon, GSkyHorizon.x, GSkyHorizon.y, GSkyHorizon.z);
			glBindVertexArray(GEmptyVAO);
			glDrawArrays(GL_TRIANGLES, 0, 3);
			GStatDraws++;
		}
		if (GBackdropTexA >= 0 && GBackdropTexA < GTexCap && GTextures[GBackdropTexA].valid)
		{
			glDisable(GL_DEPTH_TEST);
			glDepthMask(GL_FALSE);
			glDisable(GL_CULL_FACE);
			glEnable(GL_BLEND);
			glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
			glUseProgram(GProgBackdrop);
			glUniformMatrix4fv(U_Bd.viewProj, 1, GL_FALSE, vp.m);
			glUniform3f(U_Bd.camPos, eye.x, eye.y, eye.z);
			glActiveTexture(GL_TEXTURE0);
			glBindTexture(GL_TEXTURE_2D, GTextures[GBackdropTexA].id);
			int hasB = (GBackdropTexB >= 0 && GBackdropTexB < GTexCap && GTextures[GBackdropTexB].valid) ? 1 : 0;
			glActiveTexture(GL_TEXTURE2);
			glBindTexture(GL_TEXTURE_2D, hasB ? GTextures[GBackdropTexB].id : GDummyWhiteTex);
			glUniform1i(U_Bd.hasB, hasB);
			glUniform1f(U_Bd.blendB, GBackdropBlendB);
			glBindVertexArray(GBackdropVAO);
			glDrawElements(GL_TRIANGLES, GBackdropIndices, GL_UNSIGNED_SHORT, 0);
			GStatDraws++;
			GStatTris += GBackdropIndices / 3;
		}
	};

	auto drawPassBatches = [&](bool translucentPass, bool skipPlanarRefl, bool invertWinding,
		const Mat4& vp, Vec3 camPos
#if UE59_FEAT_PLANAR_REFL
		, const float clipPlane[4], int reflActive
#endif
	) {
		int batches = GatherBatches(false, translucentPass, skipPlanarRefl, camPos);
		if (batches <= 0) return;
		if (translucentPass)
		{
			glEnable(GL_BLEND);
			glDepthMask(GL_FALSE);
		}
		else
		{
			glDisable(GL_BLEND);
			glDepthMask(GL_TRUE);
		}
		bool rigidUploaded = false;
#if UE59_FEAT_SKINNING
		bool skinUploaded = false;
#endif
		int activeSkin = -1;
		int lastMat = -1;
		int lastSkinPalette = -1;
		const SceneUniforms* curU = &U_Sc;
		for (int b = 0; b < batches; ++b)
		{
			const BatchKey& bk = GBatches[b];
			const int wantSkin = (bk.skinSlot >= 0) ? 1 : 0;
			if (wantSkin != activeSkin)
			{
#if UE59_FEAT_SKINNING
				if (wantSkin)
				{
					glUseProgram(GProgSceneSkin);
					curU = &U_ScSkin;
					if (!skinUploaded)
					{
						UploadSceneFrameUniforms(U_ScSkin, vp, camPos, ptPR, ptCI, spPR, spDC, spCI, spI
#if UE59_FEAT_SHADOWS
							, lightVP
#endif
#if UE59_FEAT_PLANAR_REFL
							, clipPlane, reflActive
#endif
						);
						skinUploaded = true;
					}
				}
				else
#endif
				{
					glUseProgram(GProgScene);
					curU = &U_Sc;
					if (!rigidUploaded)
					{
						UploadSceneFrameUniforms(U_Sc, vp, camPos, ptPR, ptCI, spPR, spDC, spCI, spI
#if UE59_FEAT_SHADOWS
							, lightVP
#endif
#if UE59_FEAT_PLANAR_REFL
							, clipPlane, reflActive
#endif
						);
						rigidUploaded = true;
					}
				}
				activeSkin = wantSkin;
				lastMat = -1;
				lastSkinPalette = -1;
			}
#if UE59_FEAT_SKINNING
			if (wantSkin && bk.skinSlot != lastSkinPalette)
			{
				glUniform4fv(curU->bones, GSkinPalettes[bk.skinSlot].boneCount * 3, GSkinPalettes[bk.skinSlot].rows);
				lastSkinPalette = bk.skinSlot;
			}
#else
			(void)lastSkinPalette;
#endif
			if (bk.matSlot != lastMat)
			{
				ApplyMaterialUniforms(*curU, GMats[bk.matSlot], translucentPass);
				lastMat = bk.matSlot;
			}
			const bool flipWinding = invertWinding ? !bk.negDet : bk.negDet;
			glFrontFace(flipWinding ? GL_CW : GL_CCW);
			const MeshLod& lod = GMeshes[bk.meshSlot].lods[bk.lodLevel];
			glBindVertexArray(lod.vao);
			BindInstanceMatOffset(bk.offset, true);
			glDrawElementsInstanced(GL_TRIANGLES, lod.indexCount, lod.isU32 ? GL_UNSIGNED_INT : GL_UNSIGNED_SHORT, 0, bk.count);
			GStatDraws++;
			GStatTris += (lod.indexCount / 3) * bk.count;
			GStatInstances += bk.count;
		}
		glFrontFace(GL_CCW);
		glCullFace(GL_BACK);
		glDisable(GL_POLYGON_OFFSET_FILL);
	};

	// ---- Pass 1.5: Optional Half-Res Mirrored Planar Reflection Pass (0 B when unused) ----
#if UE59_FEAT_PLANAR_REFL
	if (GReflEnabled && GReflFBO)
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

		glBindFramebuffer(GL_FRAMEBUFFER, GReflFBO);
		glViewport(0, 0, GReflW, GReflH);
		glDepthMask(GL_TRUE);
		if (GUseCustomClear)
			glClearColor(GClearColor[0] * GClearColor[3], GClearColor[1] * GClearColor[3], GClearColor[2] * GClearColor[3], GClearColor[3]);
		else
			glClearColor(GSkyHorizon.x, GSkyHorizon.y, GSkyHorizon.z, 1.0f);
		glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

		drawSkyAndBackdrop(reflVP, reflEye, reflFwd, reflRight, reflUp, aspect);
		glEnable(GL_DEPTH_TEST);
		drawPassBatches(false, true, true, reflVP, reflEye, reflClip, 0);
		glBindFramebuffer(GL_FRAMEBUFFER, GDefaultFbo);
	}
#endif

	// ---- Pass 2: Main Forward Scene ----
#if UE59_FEAT_BLOOM
	glBindFramebuffer(GL_FRAMEBUFFER, GSceneFBO);
#else
	glBindFramebuffer(GL_FRAMEBUFFER, GDefaultFbo);
#endif
	glViewport(0, 0, GWidth, GHeight);
	glDepthMask(GL_TRUE);
	if (GUseCustomClear)
		glClearColor(GClearColor[0] * GClearColor[3], GClearColor[1] * GClearColor[3], GClearColor[2] * GClearColor[3], GClearColor[3]);
	else
		glClearColor(GSkyHorizon.x, GSkyHorizon.y, GSkyHorizon.z, 1.0f);
	glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

	// 2a + 2b. Sky Dome Gradient & Panoramic Backdrop
	drawSkyAndBackdrop(GViewProj, GCamEye, camFwd, camRight, camUp, aspect);

#if UE59_FEAT_PLANAR_REFL
	glActiveTexture(GL_TEXTURE2);
	glBindTexture(GL_TEXTURE_2D, (GReflEnabled && GReflColorTex) ? GReflColorTex : GDummyWhiteTex);
	static const float kNoClip[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
	const int reflActive = (GReflEnabled && GReflColorTex) ? 1 : 0;
#endif

	// 2c. Opaque + Alpha-Cutout Scene Geometry (Instanced)
	glEnable(GL_DEPTH_TEST);
	drawPassBatches(false, false, false, GViewProj, GCamEye
#if UE59_FEAT_PLANAR_REFL
		, kNoClip, reflActive
#endif
	);

	// 2d. Translucent & Additive Scene Geometry (Back-to-Front Sorted + Instanced)
	drawPassBatches(true, false, false, GViewProj, GCamEye
#if UE59_FEAT_PLANAR_REFL
		, kNoClip, reflActive
#endif
	);

	// 2e. GPU-Instanced Billboard Particles (Additive Glow + Alpha Paper/Confetti/Dust)
#if UE59_FEAT_MOTES
	if (GGlowCount > 0 || GPaperCount > 0)
	{
		glDisable(GL_CULL_FACE);
		glDepthMask(GL_FALSE);
		glEnable(GL_BLEND);
		glUseProgram(GProgVfx);
		glUniformMatrix4fv(U_VfxVP, 1, GL_FALSE, GViewProj.m);
		glUniform3f(U_VfxRight, camRight.x, camRight.y, camRight.z);
		glUniform3f(U_VfxUp, camUp.x, camUp.y, camUp.z);
		glBindVertexArray(GVfxVAO);
		glBindBuffer(GL_ARRAY_BUFFER, GVfxInstVBO);

		if (GPaperCount > 0)
		{
			glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
			glUniform1i(U_VfxMode, 1);
			glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(GPaperCount * (int)sizeof(UE59VfxBillboard)), GPaperBuf, GL_STREAM_DRAW);
			glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, GPaperCount);
			GStatDraws++;
			GStatTris += 2 * GPaperCount;
		}
		if (GGlowCount > 0)
		{
			glBlendFuncSeparate(GL_ONE, GL_ONE, GL_ZERO, GL_ONE);
			glUniform1i(U_VfxMode, 0);
			glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(GGlowCount * (int)sizeof(UE59VfxBillboard)), GGlowBuf, GL_STREAM_DRAW);
			glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, GGlowCount);
			GStatDraws++;
			GStatTris += 2 * GGlowCount;
		}
	}
#endif

	glDepthMask(GL_TRUE);
	glDisable(GL_BLEND);

	// ---- Pass 3: Optional Dual-Kawase Bloom + Composite ----
#if UE59_FEAT_BLOOM
	{
		glDisable(GL_DEPTH_TEST);
		glDisable(GL_CULL_FACE);
		glBindVertexArray(GEmptyVAO);

		glUseProgram(GProgBloomDown);
		glUniform1i(U_BD_Tex, 0);
		glUniform1f(U_BD_Thresh, GBloomThreshold);
		GLuint srcTex = GSceneColorTex;
		int sw = GWidth, sh = GHeight;
		for (int i = 0; i < 4; ++i)
		{
			glBindFramebuffer(GL_FRAMEBUFFER, GBloomFBO[i]);
			glViewport(0, 0, GBloomW[i], GBloomH[i]);
			glActiveTexture(GL_TEXTURE0);
			glBindTexture(GL_TEXTURE_2D, srcTex);
			glUniform2f(U_BD_Texel, 1.0f / (float)sw, 1.0f / (float)sh);
			glUniform1i(U_BD_First, i == 0 ? 1 : 0);
			glDrawArrays(GL_TRIANGLES, 0, 3);
			srcTex = GBloomTex[i];
			sw = GBloomW[i]; sh = GBloomH[i];
			GStatDraws++;
		}
		glUseProgram(GProgBloomUp);
		glUniform1i(U_BU_Tex, 0);
		glEnable(GL_BLEND);
		glBlendFunc(GL_ONE, GL_ONE);
		for (int i = 2; i >= 0; --i)
		{
			glBindFramebuffer(GL_FRAMEBUFFER, GBloomFBO[i]);
			glViewport(0, 0, GBloomW[i], GBloomH[i]);
			glActiveTexture(GL_TEXTURE0);
			glBindTexture(GL_TEXTURE_2D, GBloomTex[i + 1]);
			glUniform2f(U_BU_Texel, 1.0f / (float)GBloomW[i + 1], 1.0f / (float)GBloomH[i + 1]);
			glDrawArrays(GL_TRIANGLES, 0, 3);
			GStatDraws++;
		}
		glDisable(GL_BLEND);
		glBindFramebuffer(GL_FRAMEBUFFER, GDefaultFbo);
		glViewport(0, 0, GWidth, GHeight);
		glUseProgram(GProgComp);
		glActiveTexture(GL_TEXTURE0);
		glBindTexture(GL_TEXTURE_2D, GSceneColorTex);
		glUniform1i(U_Comp_Scene, 0);
		glActiveTexture(GL_TEXTURE2);
		glBindTexture(GL_TEXTURE_2D, GBloomTex[0]);
		glUniform1i(U_Comp_Bloom, 2);
		glUniform1f(U_Comp_Intensity, GBloomIntensity);
		glDrawArrays(GL_TRIANGLES, 0, 3);
		GStatDraws++;
	}
#endif

	glBindVertexArray(0);
#endif // UE59_WEB_BACKEND_GL2
	}

#if UE59_FEAT_EMBED_BRIDGE
	GStatAccumTime += dtSeconds;
	GStatFrames++;
	if (GStatAccumTime >= 0.5f && GStatFrames > 0)
	{
		float avgMs = (GStatAccumTime / (float)GStatFrames) * 1000.0f;
		float fps = (avgMs > 0.01f) ? (1000.0f / avgMs) : 0.0f;
		EmitMetricsNow(fps, avgMs);
		GStatAccumTime = 0.0f;
		GStatFrames = 0;
	}
#else
	(void)dtSeconds;
#endif
}

UE59S_API void ue59s_get_stats(int* outDrawCalls, int* outTriangles, int* outInstances)
{
	if (outDrawCalls) *outDrawCalls = GStatDraws;
	if (outTriangles) *outTriangles = GStatTris;
	if (outInstances) *outInstances = GStatInstances;
}
} // extern "C"
