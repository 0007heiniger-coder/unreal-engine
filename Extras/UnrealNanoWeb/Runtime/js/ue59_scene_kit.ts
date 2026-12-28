// Copyright Call Me Sensei / Unreal Engine Fork Contributors.
// Unreal Engine components governed by LICENSE.txt.
//
// Zero-dependency TypeScript scene client, math library, and procedural geometry kit
// for the UE 5.9 Fork Tree-Grown Tier 1 Scene Runtime (`ue59_scene_core.wasm`).

export const UE59_SCENE_ABI_VERSION = 2;

export const UE59_BACKEND_NONE = 0;
export const UE59_BACKEND_WEBGL2 = 1;
export const UE59_BACKEND_WEBGPU = 2;
export type UE59BackendName = 'webgpu' | 'webgl2' | 'none';
export type UE59RendererPreference = 'auto' | 'webgpu' | 'webgl2';

export const FEAT_BIT_SHADOWS = 1 << 0;
export const FEAT_BIT_BLOOM = 1 << 1;
export const FEAT_BIT_MOTES = 1 << 2;
export const FEAT_BIT_EMBED_BRIDGE = 1 << 3;
export const FEAT_BIT_SKINNING = 1 << 4;
export const FEAT_BIT_PLANAR_REFL = 1 << 5;
export const FEAT_BIT_LOD = 1 << 6;

export const TEX_NONE = 0;
export const TEX_SRGB = 1 << 0;
export const TEX_REPEAT = 1 << 1;
export const TEX_MIPMAP = 1 << 2;
export const TEX_FLIP_Y = 1 << 3;
export const TEX_NEAREST = 1 << 4;

export const MAT_OPAQUE = 0;
export const MAT_ALPHA_CUTOUT = 1 << 0;
export const MAT_TRANSLUCENT = 1 << 1;
export const MAT_DOUBLE_SIDED = 1 << 2;
export const MAT_RECEIVE_SHADOW = 1 << 3;
export const MAT_GROUND_LAWN = 1 << 4;
export const MAT_UNLIT = 1 << 5;
export const MAT_ADDITIVE = 1 << 6;
export const MAT_NO_DEPTH_WRITE = 1 << 7;
export const MAT_NO_TONEMAP = 1 << 8;
export const MAT_WATER = 1 << 9;
export const MAT_FRONT_CULL = 1 << 10;
export const MAT_PLANAR_REFL = 1 << 11;
export const MAT_PACKED_ALPHA = 1 << 12;

export const INST_VISIBLE = 1 << 0;
export const INST_CAST_SHADOW = 1 << 1;

export const VFX_SPARK = 0;
export const VFX_FLAME = 1;
export const VFX_STREAK = 2;
export const VFX_DUST = 3;
export const VFX_CONFETTI = 4;

export interface UE59SceneModule {
  HEAPU8: Uint8Array;
  HEAPU16: Uint16Array;
  HEAPU32?: Uint32Array;
  HEAPF32: Float32Array;
  HEAP32: Int32Array;
  stringToNewUTF8(s: string): number;
  _malloc(n: number): number;
  _free(p: number): void;
  _ue59s_get_abi_version?(): number;
  _ue59s_get_feature_mask?(): number;
  _ue59s_get_backend?(): number;
  _ue59ValidateWgpu?(): Promise<boolean>;
  _ue59DestroyDevice?(): void;
  _ue59s_set_default_fbo?(fbo: number): void;
  _ue59s_init(selPtr: number, w: number, h: number, shadowRes: number): number;
  _ue59s_resize(w: number, h: number): void;
  _ue59s_on_context_lost?(): void;
  _ue59s_dispose(): void;
  _ue59s_upload_mesh(slot: number, vPtr: number, vCnt: number, iPtr: number, iCnt: number, dyn: number): number;
  _ue59s_upload_mesh_u32?(slot: number, vPtr: number, vCnt: number, iPtr: number, iCnt: number, dyn: number): number;
  _ue59s_upload_mesh_colors?(slot: number, rgbaPtr: number, vCnt: number, dyn: number): number;
  _ue59s_update_mesh_verts(slot: number, vPtr: number, vCnt: number): void;
  _ue59s_upload_tex(slot: number, w: number, h: number, rgbaPtr: number, flags: number): number;
  _ue59s_upload_tex_js(slot: number, w: number, h: number, flags: number): number;
  _ue59s_upload_skinned_mesh?(slot: number, vPtr: number, vCnt: number, iPtr: number, iCnt: number): number;
  _ue59s_upload_skinned_mesh_u32?(slot: number, vPtr: number, vCnt: number, iPtr: number, iCnt: number): number;
  _ue59s_set_skin_palette?(paletteSlot: number, matPtr: number, boneCount: number): void;
  _ue59s_set_instance_skin?(id: number, paletteSlot: number): void;
  _ue59s_upload_mesh_lod?(slot: number, lod: number, vPtr: number, vCnt: number, iPtr: number, iCnt: number): number;
  _ue59s_upload_mesh_lod_u32?(slot: number, lod: number, vPtr: number, vCnt: number, iPtr: number, iCnt: number): number;
  _ue59s_upload_mesh_lod_colors?(slot: number, lod: number, rgbaPtr: number, vCnt: number, dyn: number): number;
  _ue59s_upload_skinned_mesh_lod?(slot: number, lod: number, vPtr: number, vCnt: number, iPtr: number, iCnt: number): number;
  _ue59s_set_mesh_lod_distances?(slot: number, d1: number, d2: number, d3: number): void;
  _ue59s_set_lod_bias?(distScale: number, forcedLod: number): void;
  _ue59s_set_material(
    slot: number, texSlot: number, flags: number,
    br: number, bg: number, bb: number, rough: number, metal: number,
    er: number, eg: number, eb: number, eInt: number, alphaTest: number,
  ): void;
  _ue59s_set_material_ext(slot: number, opacity: number, uvOffU: number, uvOffV: number, uvScaleU: number, uvScaleV: number): void;
  _ue59s_set_material_maps?(slot: number, normalTex: number, mrTex: number, emissiveTex: number, normalScale: number): void;
  _ue59s_set_material_order(slot: number, renderOrder: number): void;
  _ue59s_set_instance(id: number, meshSlot: number, matSlot: number, flags: number, matPtr: number): void;
  _ue59s_set_instance_xform(id: number, matPtr: number): void;
  _ue59s_set_instance_color(id: number, r: number, g: number, b: number, a: number): void;
  _ue59s_set_instance_visible(id: number, visible: number): void;
  _ue59s_clear_instances(): void;
  _ue59s_set_sky(zr: number, zg: number, zb: number, hr: number, hg: number, hb: number): void;
  _ue59s_set_clear(r: number, g: number, b: number, a: number, drawSky: number): void;
  _ue59s_set_fog(enabled: number, r: number, g: number, b: number, nearDist: number, farDist: number, expDensity: number): void;
  _ue59s_set_backdrop(texA: number, texB: number, blendB: number, arcDeg: number, radius: number, horizonV: number): void;
  _ue59s_set_planar_reflection?(enabled: number, planeY: number, strength: number, tintR: number, tintG: number, tintB: number): void;
  _ue59s_set_bloom?(threshold: number, intensity: number): void;
  _ue59s_set_sun(
    dx: number, dy: number, dz: number,
    sr: number, sg: number, sb: number, sInt: number,
    ar: number, ag: number, ab: number, aInt: number,
    kr: number, kg: number, kb: number,
  ): void;
  _ue59s_set_shadow_bounds(tx: number, ty: number, tz: number, half: number, dist: number, near: number, far: number): void;
  _ue59s_set_point_light(idx: number, x: number, y: number, z: number, r: number, g: number, b: number, intensity: number, range: number): void;
  _ue59s_set_spot_light(
    idx: number, x: number, y: number, z: number,
    dx: number, dy: number, dz: number,
    r: number, g: number, b: number, intensity: number,
    range: number, cosOuter: number, cosInner: number,
  ): void;
  _ue59s_set_camera(ex: number, ey: number, ez: number, tx: number, ty: number, tz: number, fov: number, near: number, far: number): void;
  _ue59s_set_camera_up(ux: number, uy: number, uz: number): void;
  _ue59s_set_camera_view_offset(ndcShiftX: number, ndcShiftY: number): void;
  _ue59s_set_camera_ortho(
    ex: number, ey: number, ez: number,
    tx: number, ty: number, tz: number,
    left: number, right: number, bottom: number, top: number,
    near: number, far: number,
  ): void;
  _ue59s_project(wx: number, wy: number, wz: number, outPtr: number): number;
  _ue59s_unproject_ray(ndcX: number, ndcY: number, outOriginDirPtr: number): void;
  _ue59s_set_vfx_buffers?(glowPtr: number, glowCnt: number, paperPtr: number, paperCnt: number): void;
  _ue59s_render(dt: number): void;
  _ue59s_get_stats(drawsPtr: number, trisPtr: number, instsPtr: number): void;
  _ue59s_emit_metrics?(): void;
}

export interface NanoVfxExports {
  memory: WebAssembly.Memory;
  vfx_b_init(): void;
  vfx_b_clear(): void;
  vfx_b_emit(
    kind: number, count: number,
    ox: number, oy: number, oz: number,
    speed: number, spread: number, upBias: number,
    r0: number, g0: number, b0: number,
    r1: number, g1: number, b1: number,
    size0: number, size1: number,
    life: number, gravity: number, drag: number,
  ): void;
  vfx_b_step(dt: number): void;
  vfx_b_get_glow_ptr(): number;
  vfx_b_get_glow_count(): number;
  vfx_b_get_paper_ptr(): number;
  vfx_b_get_paper_count(): number;
}

export interface PackedMesh {
  verts: Float32Array; // 8 floats/vert: px,py,pz, nx,ny,nz, u,v
  indices: Uint16Array | Uint32Array;
  vertCount: number;
  indexCount: number;
  /** Optional linear per-vertex RGBA colors (4 floats/vert; supports HDR > 1.0 for bloom). */
  colors?: Float32Array;
}

export interface PackedSkinnedMesh {
  verts: Uint8Array; // 40 bytes/vert matching UE59SkinnedVert
  indices: Uint16Array | Uint32Array;
  vertCount: number;
  indexCount: number;
  /** Optional linear per-vertex RGBA colors (4 floats/vert; supports HDR > 1.0 for bloom). */
  colors?: Float32Array;
}

export interface RGB { r: number; g: number; b: number; }
export type Quat = [number, number, number, number];

export function hexToRgb(hex: number | string): RGB {
  let n = typeof hex === 'number' ? hex : Number.parseInt(hex.replace('#', ''), 16);
  if (!Number.isFinite(n)) n = 0xffffff;
  return { r: ((n >> 16) & 0xff) / 255, g: ((n >> 8) & 0xff) / 255, b: (n & 0xff) / 255 };
}

export function srgbToLinear(c: number): number {
  return c * (c * (c * 0.305306011 + 0.682171111) + 0.012522878);
}

export function hexToLinearRgb(hex: number | string): RGB {
  const c = hexToRgb(hex);
  return { r: srgbToLinear(c.r), g: srgbToLinear(c.g), b: srgbToLinear(c.b) };
}

export function createMat4(): Float32Array {
  const m = new Float32Array(16);
  m[0] = m[5] = m[10] = m[15] = 1;
  return m;
}

export function setMat4Identity(out: Float32Array): Float32Array {
  out.fill(0);
  out[0] = out[5] = out[10] = out[15] = 1;
  return out;
}

/** Column-major TRS with XYZ Euler order (matches Three.js default). */
export function setMat4Euler(
  out: Float32Array,
  tx: number, ty: number, tz: number,
  rx = 0, ry = 0, rz = 0,
  sx = 1, sy = 1, sz = 1,
): Float32Array {
  const a = Math.cos(rx), b = Math.sin(rx);
  const c = Math.cos(ry), d = Math.sin(ry);
  const e = Math.cos(rz), f = Math.sin(rz);
  const ae = a * e, af = a * f, be = b * e, bf = b * f;
  out[0] = (c * e) * sx;
  out[1] = (af + be * d) * sx;
  out[2] = (bf - ae * d) * sx;
  out[3] = 0;
  out[4] = (-c * f) * sy;
  out[5] = (ae - bf * d) * sy;
  out[6] = (be + af * d) * sy;
  out[7] = 0;
  out[8] = d * sz;
  out[9] = (-b * c) * sz;
  out[10] = (a * c) * sz;
  out[11] = 0;
  out[12] = tx;
  out[13] = ty;
  out[14] = tz;
  out[15] = 1;
  return out;
}

/** Column-major TRS with YXZ Euler order (common for yaw-pitch-roll cameras/characters). */
export function setMat4EulerYXZ(
  out: Float32Array,
  tx: number, ty: number, tz: number,
  rx = 0, ry = 0, rz = 0,
  sx = 1, sy = 1, sz = 1,
): Float32Array {
  const a = Math.cos(rx), b = Math.sin(rx);
  const c = Math.cos(ry), d = Math.sin(ry);
  const e = Math.cos(rz), f = Math.sin(rz);
  const ce = c * e, cf = c * f, de = d * e, df = d * f;
  out[0] = (ce + df * b) * sx;
  out[1] = (a * f) * sx;
  out[2] = (cf * b - de) * sx;
  out[3] = 0;
  out[4] = (de * b - cf) * sy;
  out[5] = (a * e) * sy;
  out[6] = (df + ce * b) * sy;
  out[7] = 0;
  out[8] = (a * d) * sz;
  out[9] = (-b) * sz;
  out[10] = (a * c) * sz;
  out[11] = 0;
  out[12] = tx;
  out[13] = ty;
  out[14] = tz;
  out[15] = 1;
  return out;
}

export function setMat4Quat(
  out: Float32Array,
  tx: number, ty: number, tz: number,
  qx: number, qy: number, qz: number, qw: number,
  sx = 1, sy = sx, sz = sx,
): Float32Array {
  const xx = qx * qx, yy = qy * qy, zz = qz * qz;
  const xy = qx * qy, xz = qx * qz, yz = qy * qz;
  const wx = qw * qx, wy = qw * qy, wz = qw * qz;
  out[0] = (1 - 2 * (yy + zz)) * sx;
  out[1] = (2 * (xy + wz)) * sx;
  out[2] = (2 * (xz - wy)) * sx;
  out[3] = 0;
  out[4] = (2 * (xy - wz)) * sy;
  out[5] = (1 - 2 * (xx + zz)) * sy;
  out[6] = (2 * (yz + wx)) * sy;
  out[7] = 0;
  out[8] = (2 * (xz + wy)) * sz;
  out[9] = (2 * (yz - wx)) * sz;
  out[10] = (1 - 2 * (xx + yy)) * sz;
  out[11] = 0;
  out[12] = tx;
  out[13] = ty;
  out[14] = tz;
  out[15] = 1;
  return out;
}

export function mulMat4(out: Float32Array, a: Float32Array, b: Float32Array): Float32Array {
  const a0 = a[0]!, a1 = a[1]!, a2 = a[2]!, a3 = a[3]!;
  const a4 = a[4]!, a5 = a[5]!, a6 = a[6]!, a7 = a[7]!;
  const a8 = a[8]!, a9 = a[9]!, a10 = a[10]!, a11 = a[11]!;
  const a12 = a[12]!, a13 = a[13]!, a14 = a[14]!, a15 = a[15]!;
  for (let col = 0; col < 4; col += 1) {
    const o = col * 4;
    const b0 = b[o]!, b1 = b[o + 1]!, b2 = b[o + 2]!, b3 = b[o + 3]!;
    out[o] = a0 * b0 + a4 * b1 + a8 * b2 + a12 * b3;
    out[o + 1] = a1 * b0 + a5 * b1 + a9 * b2 + a13 * b3;
    out[o + 2] = a2 * b0 + a6 * b1 + a10 * b2 + a14 * b3;
    out[o + 3] = a3 * b0 + a7 * b1 + a11 * b2 + a15 * b3;
  }
  return out;
}

export function quatFromUnitVectors(fx: number, fy: number, fz: number, tx: number, ty: number, tz: number): Quat {
  const fl = Math.hypot(fx, fy, fz) || 1;
  const tl = Math.hypot(tx, ty, tz) || 1;
  const ax = fx / fl, ay = fy / fl, az = fz / fl;
  const bx = tx / tl, by = ty / tl, bz = tz / tl;
  let r = ax * bx + ay * by + az * bz + 1;
  let qx: number, qy: number, qz: number, qw: number;
  if (r < 1e-6) {
    r = 0;
    if (Math.abs(ax) > Math.abs(az)) { qx = -ay; qy = ax; qz = 0; qw = 0; }
    else { qx = 0; qy = -az; qz = ay; qw = 0; }
  } else {
    qx = ay * bz - az * by;
    qy = az * bx - ax * bz;
    qz = ax * by - ay * bx;
    qw = r;
  }
  const inv = 1 / (Math.hypot(qx, qy, qz, qw) || 1);
  return [qx * inv, qy * inv, qz * inv, qw * inv];
}

export function quatFromAxisAngle(ax: number, ay: number, az: number, angle: number): Quat {
  const half = angle * 0.5;
  const s = Math.sin(half);
  const inv = 1 / (Math.hypot(ax, ay, az) || 1);
  return [ax * inv * s, ay * inv * s, az * inv * s, Math.cos(half)];
}

export function quatMul(a: Quat, b: Quat): Quat {
  const [ax, ay, az, aw] = a;
  const [bx, by, bz, bw] = b;
  return [
    ax * bw + aw * bx + ay * bz - az * by,
    ay * bw + aw * by + az * bx - ax * bz,
    az * bw + aw * bz + ax * by - ay * bx,
    aw * bw - ax * bx - ay * by - az * bz,
  ];
}

export function quatSlerp(a: Quat, b: Quat, t: number): Quat {
  let bx = b[0], by = b[1], bz = b[2], bw = b[3];
  let cos = a[0] * bx + a[1] * by + a[2] * bz + a[3] * bw;
  if (cos < 0) { cos = -cos; bx = -bx; by = -by; bz = -bz; bw = -bw; }
  if (1 - cos < 1e-4) {
    const rx = a[0] + (bx - a[0]) * t;
    const ry = a[1] + (by - a[1]) * t;
    const rz = a[2] + (bz - a[2]) * t;
    const rw = a[3] + (bw - a[3]) * t;
    const inv = 1 / (Math.hypot(rx, ry, rz, rw) || 1);
    return [rx * inv, ry * inv, rz * inv, rw * inv];
  }
  const theta = Math.acos(Math.min(1, cos));
  const sinT = Math.sin(theta);
  const w0 = Math.sin((1 - t) * theta) / sinT;
  const w1 = Math.sin(t * theta) / sinT;
  return [a[0] * w0 + bx * w1, a[1] * w0 + by * w1, a[2] * w0 + bz * w1, a[3] * w0 + bw * w1];
}

export function setMat4LookAtObj(out: Float32Array, px: number, py: number, pz: number, tx: number, ty: number, tz: number, ux = 0, uy = 1, uz = 0): Float32Array {
  // Object3D.lookAt: +Z points from position toward target
  let zx = tx - px, zy = ty - py, zz = tz - pz;
  let zl = Math.hypot(zx, zy, zz);
  if (zl < 1e-6) { zx = 0; zy = 0; zz = 1; zl = 1; }
  zx /= zl; zy /= zl; zz /= zl;
  let xx = uy * zz - uz * zy;
  let xy = uz * zx - ux * zz;
  let xz = ux * zy - uy * zx;
  let xl = Math.hypot(xx, xy, xz);
  if (xl < 1e-6) { xx = 1; xy = 0; xz = 0; xl = 1; }
  xx /= xl; xy /= xl; xz /= xl;
  const yx = zy * xz - zz * xy;
  const yy = zz * xx - zx * xz;
  const yz = zx * xy - zy * xx;
  out[0] = xx; out[1] = xy; out[2] = xz; out[3] = 0;
  out[4] = yx; out[5] = yy; out[6] = yz; out[7] = 0;
  out[8] = zx; out[9] = zy; out[10] = zz; out[11] = 0;
  out[12] = px; out[13] = py; out[14] = pz; out[15] = 1;
  return out;
}

// ---- Procedural Geometry Builders (UE59SceneVert: pos3 + norm3 + uv2) ----

export function transformPackedMesh(mesh: PackedMesh, m: Float32Array): PackedMesh {
  const out = new Float32Array(mesh.verts.length);
  // Cofactor normal matrix for arbitrary non-uniform scale
  const c0x = m[5]! * m[10]! - m[6]! * m[9]!;
  const c0y = m[6]! * m[8]! - m[4]! * m[10]!;
  const c0z = m[4]! * m[9]! - m[5]! * m[8]!;
  const c1x = m[9]! * m[2]! - m[10]! * m[1]!;
  const c1y = m[10]! * m[0]! - m[8]! * m[2]!;
  const c1z = m[8]! * m[1]! - m[9]! * m[0]!;
  const c2x = m[1]! * m[6]! - m[2]! * m[5]!;
  const c2y = m[2]! * m[4]! - m[0]! * m[6]!;
  const c2z = m[0]! * m[5]! - m[1]! * m[4]!;
  const det = m[0]! * c0x + m[1]! * c0y + m[2]! * c0z;
  const sign = det < 0 ? -1 : 1;

  for (let i = 0; i < mesh.vertCount; i += 1) {
    const o = i * 8;
    const px = mesh.verts[o]!, py = mesh.verts[o + 1]!, pz = mesh.verts[o + 2]!;
    const nx = mesh.verts[o + 3]!, ny = mesh.verts[o + 4]!, nz = mesh.verts[o + 5]!;
    out[o] = m[0]! * px + m[4]! * py + m[8]! * pz + m[12]!;
    out[o + 1] = m[1]! * px + m[5]! * py + m[9]! * pz + m[13]!;
    out[o + 2] = m[2]! * px + m[6]! * py + m[10]! * pz + m[14]!;
    const tnx = (c0x * nx + c1x * ny + c2x * nz) * sign;
    const tny = (c0y * nx + c1y * ny + c2y * nz) * sign;
    const tnz = (c0z * nx + c1z * ny + c2z * nz) * sign;
    const nl = Math.hypot(tnx, tny, tnz) || 1;
    out[o + 3] = tnx / nl;
    out[o + 4] = tny / nl;
    out[o + 5] = tnz / nl;
    out[o + 6] = mesh.verts[o + 6]!;
    out[o + 7] = mesh.verts[o + 7]!;
  }
  let indices: Uint16Array | Uint32Array;
  const useU32 = mesh.indices instanceof Uint32Array || mesh.vertCount > 65535;
  if (det < 0) {
    indices = useU32 ? new Uint32Array(mesh.indices.length) : new Uint16Array(mesh.indices.length);
    for (let i = 0; i < mesh.indices.length; i += 3) {
      indices[i] = mesh.indices[i]!;
      indices[i + 1] = mesh.indices[i + 2]!;
      indices[i + 2] = mesh.indices[i + 1]!;
    }
  } else {
    indices = useU32 ? new Uint32Array(mesh.indices) : new Uint16Array(mesh.indices);
  }
  return {
    verts: out,
    indices,
    vertCount: mesh.vertCount,
    indexCount: mesh.indexCount,
    ...(mesh.colors ? { colors: new Float32Array(mesh.colors) } : {}),
  };
}

export function mergePackedMeshes(meshes: PackedMesh[]): PackedMesh {
  let totalVerts = 0;
  let totalIndices = 0;
  let anyColors = false;
  for (const m of meshes) {
    totalVerts += m.vertCount;
    totalIndices += m.indexCount;
    if (m.colors) anyColors = true;
  }
  const verts = new Float32Array(totalVerts * 8);
  const indices = totalVerts > 65535 ? new Uint32Array(totalIndices) : new Uint16Array(totalIndices);
  const colors = anyColors ? new Float32Array(totalVerts * 4) : undefined;
  let vOff = 0;
  let iOff = 0;
  for (const m of meshes) {
    verts.set(m.verts, vOff * 8);
    if (colors) {
      if (m.colors) {
        colors.set(m.colors.subarray(0, m.vertCount * 4), vOff * 4);
      } else {
        colors.fill(1, vOff * 4, (vOff + m.vertCount) * 4);
      }
    }
    for (let i = 0; i < m.indexCount; i += 1) {
      indices[iOff + i] = m.indices[i]! + vOff;
    }
    vOff += m.vertCount;
    iOff += m.indexCount;
  }
  return { verts, indices, vertCount: totalVerts, indexCount: totalIndices, ...(colors ? { colors } : {}) };
}

/** Paint a solid UV coordinate onto all vertices of a mesh (for palette-textured vertex coloring). */
export function setMeshSolidUv(mesh: PackedMesh, u: number, v = 0.5): PackedMesh {
  const verts = new Float32Array(mesh.verts);
  for (let i = 0; i < mesh.vertCount; i += 1) {
    verts[i * 8 + 6] = u;
    verts[i * 8 + 7] = v;
  }
  const indices = mesh.indices instanceof Uint32Array ? new Uint32Array(mesh.indices) : new Uint16Array(mesh.indices);
  return {
    verts,
    indices,
    vertCount: mesh.vertCount,
    indexCount: mesh.indexCount,
    ...(mesh.colors ? { colors: new Float32Array(mesh.colors) } : {}),
  };
}

/** Paint a uniform linear RGBA per-vertex color onto a packed mesh (for vertex-colored batches). */
export function setMeshVertexColor(mesh: PackedMesh, r: number, g: number, b: number, a = 1): PackedMesh {
  const colors = new Float32Array(mesh.vertCount * 4);
  for (let i = 0; i < mesh.vertCount; i += 1) {
    const o = i * 4;
    colors[o] = r; colors[o + 1] = g; colors[o + 2] = b; colors[o + 3] = a;
  }
  const indices = mesh.indices instanceof Uint32Array ? new Uint32Array(mesh.indices) : new Uint16Array(mesh.indices);
  return { verts: new Float32Array(mesh.verts), indices, vertCount: mesh.vertCount, indexCount: mesh.indexCount, colors };
}

/** Build an inverted-hull outline mesh extruded along vertex normals (for cel-shaded ink lines). */
export function buildInvertedHull(mesh: PackedMesh, thickness: number): PackedMesh {
  const verts = new Float32Array(mesh.verts.length);
  for (let i = 0; i < mesh.vertCount; i += 1) {
    const o = i * 8;
    const nx = mesh.verts[o + 3]!, ny = mesh.verts[o + 4]!, nz = mesh.verts[o + 5]!;
    verts[o] = mesh.verts[o]! + nx * thickness;
    verts[o + 1] = mesh.verts[o + 1]! + ny * thickness;
    verts[o + 2] = mesh.verts[o + 2]! + nz * thickness;
    verts[o + 3] = -nx;
    verts[o + 4] = -ny;
    verts[o + 5] = -nz;
    verts[o + 6] = mesh.verts[o + 6]!;
    verts[o + 7] = mesh.verts[o + 7]!;
  }
  const indices = mesh.indices instanceof Uint32Array
    ? new Uint32Array(mesh.indices.length)
    : new Uint16Array(mesh.indices.length);
  for (let i = 0; i < mesh.indices.length; i += 3) {
    indices[i] = mesh.indices[i]!;
    indices[i + 1] = mesh.indices[i + 2]!;
    indices[i + 2] = mesh.indices[i + 1]!;
  }
  return { verts, indices, vertCount: mesh.vertCount, indexCount: mesh.indexCount };
}

/** Build a 256x1 RGBA palette LUT canvas for multi-colored procedural meshes in a single draw call. */
export class ColorPaletteBuilder {
  private readonly colors: number[] = [];
  private readonly index = new Map<number, number>();

  add(hex: number): number {
    const k = hex & 0xffffff;
    let idx = this.index.get(k);
    if (idx === undefined) {
      idx = Math.min(255, this.colors.length);
      this.colors.push(k);
      this.index.set(k, idx);
    }
    return (idx + 0.5) / 256;
  }

  toCanvas(): HTMLCanvasElement {
    const c = document.createElement('canvas');
    c.width = 256;
    c.height = 1;
    const ctx = c.getContext('2d')!;
    const img = ctx.createImageData(256, 1);
    for (let i = 0; i < 256; i += 1) {
      const hex = this.colors[i] ?? 0xffffff;
      img.data[i * 4] = (hex >> 16) & 0xff;
      img.data[i * 4 + 1] = (hex >> 8) & 0xff;
      img.data[i * 4 + 2] = hex & 0xff;
      img.data[i * 4 + 3] = 255;
    }
    ctx.putImageData(img, 0, 0);
    return c;
  }
}

export function buildGroundPlane(width: number, depth: number, uvU = 1, uvV = 1): PackedMesh {
  const hw = width * 0.5, hd = depth * 0.5;
  const verts = new Float32Array([
    -hw, 0, -hd, 0, 1, 0, 0, 0,
    -hw, 0, hd, 0, 1, 0, 0, uvV,
    hw, 0, hd, 0, 1, 0, uvU, uvV,
    hw, 0, -hd, 0, 1, 0, uvU, 0,
  ]);
  return { verts, indices: new Uint16Array([0, 1, 2, 0, 2, 3]), vertCount: 4, indexCount: 6 };
}

export function buildVerticalQuad(width: number, height: number, uvU = 1, uvV = 1): PackedMesh {
  const hw = width * 0.5, hh = height * 0.5;
  const verts = new Float32Array([
    -hw, hh, 0, 0, 0, 1, 0, 0,
    -hw, -hh, 0, 0, 0, 1, 0, uvV,
    hw, -hh, 0, 0, 0, 1, uvU, uvV,
    hw, hh, 0, 0, 0, 1, uvU, 0,
  ]);
  return { verts, indices: new Uint16Array([0, 1, 2, 0, 2, 3]), vertCount: 4, indexCount: 6 };
}

export function buildCircle(radius: number, segs = 32): PackedMesh {
  const verts = new Float32Array((segs + 2) * 8);
  const indices = new Uint16Array(segs * 3);
  verts[0] = 0; verts[1] = 0; verts[2] = 0; verts[3] = 0; verts[4] = 1; verts[5] = 0; verts[6] = 0.5; verts[7] = 0.5;
  for (let i = 0; i <= segs; i += 1) {
    const a = (i / segs) * Math.PI * 2;
    const ca = Math.cos(a), sa = Math.sin(a);
    const o = (i + 1) * 8;
    verts[o] = ca * radius; verts[o + 1] = 0; verts[o + 2] = sa * radius;
    verts[o + 3] = 0; verts[o + 4] = 1; verts[o + 5] = 0;
    verts[o + 6] = 0.5 + ca * 0.5; verts[o + 7] = 0.5 + sa * 0.5;
  }
  for (let i = 0; i < segs; i += 1) {
    indices[i * 3] = 0;
    indices[i * 3 + 1] = i + 2;
    indices[i * 3 + 2] = i + 1;
  }
  return { verts, indices, vertCount: segs + 2, indexCount: segs * 3 };
}

export function buildRing(innerR: number, outerR: number, segs = 32): PackedMesh {
  const verts = new Float32Array((segs + 1) * 2 * 8);
  const indices = new Uint16Array(segs * 6);
  for (let i = 0; i <= segs; i += 1) {
    const u = i / segs;
    const a = u * Math.PI * 2;
    const ca = Math.cos(a), sa = Math.sin(a);
    const o0 = i * 2 * 8;
    verts[o0] = ca * innerR; verts[o0 + 1] = 0; verts[o0 + 2] = sa * innerR;
    verts[o0 + 3] = 0; verts[o0 + 4] = 1; verts[o0 + 5] = 0; verts[o0 + 6] = u; verts[o0 + 7] = 0;
    const o1 = o0 + 8;
    verts[o1] = ca * outerR; verts[o1 + 1] = 0; verts[o1 + 2] = sa * outerR;
    verts[o1 + 3] = 0; verts[o1 + 4] = 1; verts[o1 + 5] = 0; verts[o1 + 6] = u; verts[o1 + 7] = 1;
  }
  for (let i = 0; i < segs; i += 1) {
    const b = i * 2;
    indices[i * 6] = b; indices[i * 6 + 1] = b + 2; indices[i * 6 + 2] = b + 1;
    indices[i * 6 + 3] = b + 2; indices[i * 6 + 4] = b + 3; indices[i * 6 + 5] = b + 1;
  }
  return { verts, indices, vertCount: (segs + 1) * 2, indexCount: segs * 6 };
}

export function buildBox(width: number, height: number, depth: number, excludeFrontZ = false): PackedMesh {
  const hx = width * 0.5, hy = height * 0.5, hz = depth * 0.5;
  const faces: Array<[number, number, number, Array<[number, number, number, number, number]>]> = [
    [1, 0, 0, [[hx, hy, hz, 0, 0], [hx, -hy, hz, 0, 1], [hx, -hy, -hz, 1, 1], [hx, hy, -hz, 1, 0]]],
    [-1, 0, 0, [[-hx, hy, -hz, 0, 0], [-hx, -hy, -hz, 0, 1], [-hx, -hy, hz, 1, 1], [-hx, hy, hz, 1, 0]]],
    [0, 1, 0, [[-hx, hy, -hz, 0, 0], [-hx, hy, hz, 0, 1], [hx, hy, hz, 1, 1], [hx, hy, -hz, 1, 0]]],
    [0, -1, 0, [[-hx, -hy, hz, 0, 0], [-hx, -hy, -hz, 0, 1], [hx, -hy, -hz, 1, 1], [hx, -hy, hz, 1, 0]]],
    [0, 0, -1, [[hx, hy, -hz, 0, 0], [hx, -hy, -hz, 0, 1], [-hx, -hy, -hz, 1, 1], [-hx, hy, -hz, 1, 0]]],
  ];
  if (!excludeFrontZ) {
    faces.push([0, 0, 1, [[-hx, hy, hz, 0, 0], [-hx, -hy, hz, 0, 1], [hx, -hy, hz, 1, 1], [hx, hy, hz, 1, 0]]]);
  }
  const verts = new Float32Array(faces.length * 4 * 8);
  const indices = new Uint16Array(faces.length * 6);
  let vo = 0, io = 0;
  faces.forEach(([nx, ny, nz, pts], fIdx) => {
    const base = fIdx * 4;
    for (const [px, py, pz, u, v] of pts) {
      verts[vo++] = px; verts[vo++] = py; verts[vo++] = pz;
      verts[vo++] = nx; verts[vo++] = ny; verts[vo++] = nz;
      verts[vo++] = u; verts[vo++] = v;
    }
    indices[io++] = base; indices[io++] = base + 1; indices[io++] = base + 2;
    indices[io++] = base; indices[io++] = base + 2; indices[io++] = base + 3;
  });
  return { verts, indices, vertCount: faces.length * 4, indexCount: faces.length * 6 };
}

/** Smoothly beveled box (fast replacement for Three.js RoundedBoxGeometry). */
export function buildRoundedBox(w: number, h: number, d: number, radius = 0.05, segs = 2): PackedMesh {
  const r = Math.min(radius, w * 0.45, h * 0.45, d * 0.45);
  if (r < 1e-4) return buildBox(w, h, d);
  const sub = Math.max(1, segs) * 2 + 1;
  const hx = w * 0.5 - r, hy = h * 0.5 - r, hz = d * 0.5 - r;
  const vList: number[] = [];
  const iList: number[] = [];

  // Build 6 subdivided faces and project corners onto rounded-box surface
  const faceDefs: Array<[number[], number[], number[]]> = [
    [[1, 0, 0], [0, 0, -1], [0, 1, 0]],
    [[-1, 0, 0], [0, 0, 1], [0, 1, 0]],
    [[0, 1, 0], [1, 0, 0], [0, 0, -1]],
    [[0, -1, 0], [1, 0, 0], [0, 0, 1]],
    [[0, 0, 1], [1, 0, 0], [0, 1, 0]],
    [[0, 0, -1], [-1, 0, 0], [0, 1, 0]],
  ];

  for (const [n, right, up] of faceDefs) {
    const base = vList.length / 8;
    for (let iy = 0; iy <= sub; iy += 1) {
      const v = iy / sub;
      const sy = v * 2 - 1;
      for (let ix = 0; ix <= sub; ix += 1) {
        const u = ix / sub;
        const sx = u * 2 - 1;
        const cx = n[0]! * (w * 0.5) + right[0]! * sx * (w * 0.5) + up[0]! * sy * (w * 0.5);
        const cy = n[1]! * (h * 0.5) + right[1]! * sx * (h * 0.5) + up[1]! * sy * (h * 0.5);
        const cz = n[2]! * (d * 0.5) + right[2]! * sx * (d * 0.5) + up[2]! * sy * (d * 0.5);
        const ixC = Math.max(-hx, Math.min(hx, cx));
        const iyC = Math.max(-hy, Math.min(hy, cy));
        const izC = Math.max(-hz, Math.min(hz, cz));
        let dx = cx - ixC, dy = cy - iyC, dz = cz - izC;
        const dl = Math.hypot(dx, dy, dz);
        if (dl > 1e-6) { dx /= dl; dy /= dl; dz /= dl; }
        else { dx = n[0]!; dy = n[1]!; dz = n[2]!; }
        vList.push(ixC + dx * r, iyC + dy * r, izC + dz * r, dx, dy, dz, u, 1 - v);
      }
    }
    const stride = sub + 1;
    for (let iy = 0; iy < sub; iy += 1) {
      for (let ix = 0; ix < sub; ix += 1) {
        const a = base + iy * stride + ix;
        const b = a + 1;
        const c = a + stride;
        const dIdx = c + 1;
        iList.push(a, b, c, b, dIdx, c);
      }
    }
  }
  return { verts: new Float32Array(vList), indices: new Uint16Array(iList), vertCount: vList.length / 8, indexCount: iList.length };
}

export function buildCylinder(
  rTop: number, rBot: number, height: number, segs = 20,
  openEnded = false, thetaStart = 0, thetaLength = Math.PI * 2,
): PackedMesh {
  const hh = height * 0.5;
  const vList: number[] = [];
  const iList: number[] = [];
  const slope = (rBot - rTop) / Math.max(height, 1e-6);

  const sideBase = 0;
  for (let i = 0; i <= segs; i += 1) {
    const u = i / segs;
    const a = thetaStart + u * thetaLength;
    const sa = Math.sin(a), ca = Math.cos(a);
    const nLen = Math.hypot(1, slope);
    const nx = sa / nLen, ny = slope / nLen, nz = ca / nLen;
    vList.push(rTop * sa, hh, rTop * ca, nx, ny, nz, u, 0);
    vList.push(rBot * sa, -hh, rBot * ca, nx, ny, nz, u, 1);
  }
  for (let i = 0; i < segs; i += 1) {
    const b = sideBase + i * 2;
    iList.push(b, b + 1, b + 2, b + 2, b + 1, b + 3);
  }

  if (!openEnded && rTop > 1e-4) {
    const center = vList.length / 8;
    vList.push(0, hh, 0, 0, 1, 0, 0.5, 0.5);
    for (let i = 0; i <= segs; i += 1) {
      const a = thetaStart + (i / segs) * thetaLength;
      const sa = Math.sin(a), ca = Math.cos(a);
      vList.push(rTop * sa, hh, rTop * ca, 0, 1, 0, 0.5 + sa * 0.5, 0.5 + ca * 0.5);
    }
    for (let i = 0; i < segs; i += 1) iList.push(center, center + 1 + i, center + 1 + i + 1);
  }
  if (!openEnded && rBot > 1e-4) {
    const center = vList.length / 8;
    vList.push(0, -hh, 0, 0, -1, 0, 0.5, 0.5);
    for (let i = 0; i <= segs; i += 1) {
      const a = thetaStart + (i / segs) * thetaLength;
      const sa = Math.sin(a), ca = Math.cos(a);
      vList.push(rBot * sa, -hh, rBot * ca, 0, -1, 0, 0.5 + sa * 0.5, 0.5 + ca * 0.5);
    }
    for (let i = 0; i < segs; i += 1) iList.push(center, center + 1 + i + 1, center + 1 + i);
  }

  return { verts: new Float32Array(vList), indices: new Uint16Array(iList), vertCount: vList.length / 8, indexCount: iList.length };
}

export function buildCone(radius: number, height: number, segs = 16, openEnded = false): PackedMesh {
  return buildCylinder(0.0001, radius, height, segs, openEnded);
}

export function buildSphere(radius: number, widthSegs = 24, heightSegs = 16): PackedMesh {
  const vList: number[] = [];
  const iList: number[] = [];
  for (let iy = 0; iy <= heightSegs; iy += 1) {
    const v = iy / heightSegs;
    const theta = v * Math.PI;
    const st = Math.sin(theta), ct = Math.cos(theta);
    for (let ix = 0; ix <= widthSegs; ix += 1) {
      const u = ix / widthSegs;
      const phi = u * Math.PI * 2;
      const nx = -Math.cos(phi) * st;
      const ny = ct;
      const nz = Math.sin(phi) * st;
      vList.push(nx * radius, ny * radius, nz * radius, nx, ny, nz, u, v);
    }
  }
  const stride = widthSegs + 1;
  for (let iy = 0; iy < heightSegs; iy += 1) {
    for (let ix = 0; ix < widthSegs; ix += 1) {
      const a = iy * stride + ix;
      const b = a + 1;
      const c = a + stride;
      const d = c + 1;
      if (iy !== 0) iList.push(a, c, b);
      if (iy !== heightSegs - 1) iList.push(b, c, d);
    }
  }
  return { verts: new Float32Array(vList), indices: new Uint16Array(iList), vertCount: vList.length / 8, indexCount: iList.length };
}

export function buildCapsule(radius: number, length: number, capSegs = 6, radialSegs = 14): PackedMesh {
  const half = length * 0.5;
  const profile: Array<[number, number]> = [];
  for (let i = 0; i <= capSegs; i += 1) {
    const a = (i / capSegs) * (Math.PI * 0.5);
    profile.push([Math.sin(a) * radius, -half - Math.cos(a) * radius]);
  }
  for (let i = 0; i <= capSegs; i += 1) {
    const a = (i / capSegs) * (Math.PI * 0.5);
    profile.push([Math.cos(a) * radius, half + Math.sin(a) * radius]);
  }
  return buildLathe(profile, radialSegs);
}

/** Torus lying flat in the XZ plane (y = vertical axis). Pass `inXY = true` for Three.js TorusGeometry orientation. */
export function buildTorus(majorR: number, tubeR: number, radialSegs = 10, tubularSegs = 32, inXY = false): PackedMesh {
  const vList: number[] = [];
  const iList: number[] = [];
  for (let j = 0; j <= radialSegs; j += 1) {
    const v = j / radialSegs;
    const phi = v * Math.PI * 2;
    const cp = Math.cos(phi), sp = Math.sin(phi);
    for (let i = 0; i <= tubularSegs; i += 1) {
      const u = i / tubularSegs;
      const theta = u * Math.PI * 2;
      const ct = Math.cos(theta), st = Math.sin(theta);
      const r = majorR + tubeR * cp;
      if (inXY) {
        vList.push(r * ct, r * st, tubeR * sp, cp * ct, cp * st, sp, u, v);
      } else {
        vList.push(r * ct, tubeR * sp, r * st, cp * ct, sp, cp * st, u, v);
      }
    }
  }
  const stride = tubularSegs + 1;
  for (let j = 0; j < radialSegs; j += 1) {
    for (let i = 0; i < tubularSegs; i += 1) {
      const a = j * stride + i;
      const b = a + stride;
      const c = b + 1;
      const d = a + 1;
      if (inXY) iList.push(a, d, b, d, c, b);
      else iList.push(a, b, d, b, c, d);
    }
  }
  return { verts: new Float32Array(vList), indices: new Uint16Array(iList), vertCount: vList.length / 8, indexCount: iList.length };
}

export function buildOctahedron(radius: number): PackedMesh {
  const pts: Array<[number, number, number]> = [
    [0, radius, 0], [radius, 0, 0], [0, 0, radius],
    [-radius, 0, 0], [0, 0, -radius], [0, -radius, 0],
  ];
  const tris: Array<[number, number, number]> = [
    [0, 2, 1], [0, 3, 2], [0, 4, 3], [0, 1, 4],
    [5, 1, 2], [5, 2, 3], [5, 3, 4], [5, 4, 1],
  ];
  const verts = new Float32Array(tris.length * 3 * 8);
  const indices = new Uint16Array(tris.length * 3);
  tris.forEach(([ia, ib, ic], t) => {
    const a = pts[ia]!, b = pts[ib]!, c = pts[ic]!;
    const ux = b[0] - a[0], uy = b[1] - a[1], uz = b[2] - a[2];
    const vx = c[0] - a[0], vy = c[1] - a[1], vz = c[2] - a[2];
    let nx = uy * vz - uz * vy, ny = uz * vx - ux * vz, nz = ux * vy - uy * vx;
    const nl = Math.hypot(nx, ny, nz) || 1;
    nx /= nl; ny /= nl; nz /= nl;
    [a, b, c].forEach((p, k) => {
      const idx = t * 3 + k;
      const o = idx * 8;
      verts[o] = p[0]; verts[o + 1] = p[1]; verts[o + 2] = p[2];
      verts[o + 3] = nx; verts[o + 4] = ny; verts[o + 5] = nz;
      verts[o + 6] = k === 1 ? 1 : 0; verts[o + 7] = k === 2 ? 1 : 0;
      indices[idx] = idx;
    });
  });
  return { verts, indices, vertCount: tris.length * 3, indexCount: tris.length * 3 };
}

/** Lathe revolution around Y axis from [radius, y] profile points (matches Three.js LatheGeometry). */
export function buildLathe(points: ReadonlyArray<readonly [number, number]>, segs = 24): PackedMesh {
  const nPts = points.length;
  const vList: number[] = [];
  const iList: number[] = [];
  // Compute 2D profile normals
  const pNorms: Array<[number, number]> = [];
  for (let j = 0; j < nPts; j += 1) {
    const prev = points[Math.max(0, j - 1)]!;
    const next = points[Math.min(nPts - 1, j + 1)]!;
    const dr = next[0] - prev[0];
    const dy = next[1] - prev[1];
    // Outward normal for ascending Y profile: (+dy, -dr)
    const l = Math.hypot(dr, dy) || 1;
    pNorms.push([dy / l, -dr / l]);
  }
  for (let i = 0; i <= segs; i += 1) {
    const u = i / segs;
    const phi = u * Math.PI * 2;
    const sp = Math.sin(phi), cp = Math.cos(phi);
    for (let j = 0; j < nPts; j += 1) {
      const [r, y] = points[j]!;
      const [nr, ny] = pNorms[j]!;
      vList.push(r * sp, y, r * cp, nr * sp, ny, nr * cp, u, j / Math.max(1, nPts - 1));
    }
  }
  for (let i = 0; i < segs; i += 1) {
    for (let j = 0; j < nPts - 1; j += 1) {
      const a = i * nPts + j;
      const b = (i + 1) * nPts + j;
      const c = b + 1;
      const d = a + 1;
      iList.push(a, b, d, b, c, d);
    }
  }
  return { verts: new Float32Array(vList), indices: new Uint16Array(iList), vertCount: vList.length / 8, indexCount: iList.length };
}

/** Extrude a 2D polygon along Z (centered around z=0) with ear-clipped front/back caps. */
export function buildExtrudePolygon(points: ReadonlyArray<readonly [number, number]>, depth: number): PackedMesh {
  const n = points.length;
  if (n < 3) return buildBox(0.1, 0.1, depth);
  // Ensure CCW winding in XY
  let area = 0;
  for (let i = 0; i < n; i += 1) {
    const [x0, y0] = points[i]!;
    const [x1, y1] = points[(i + 1) % n]!;
    area += x0 * y1 - x1 * y0;
  }
  const poly = area < 0 ? [...points].reverse() : [...points];
  const hz = depth * 0.5;
  const vList: number[] = [];
  const iList: number[] = [];

  // Ear-clipping triangulation for concave/convex simple polygons
  const tris: Array<[number, number, number]> = [];
  const avail = poly.map((_, i) => i);
  const cross2 = (a: readonly [number, number], b: readonly [number, number], c: readonly [number, number]) =>
    (b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0]);
  const ptInTri = (p: readonly [number, number], a: readonly [number, number], b: readonly [number, number], c: readonly [number, number]) =>
    cross2(a, b, p) >= -1e-6 && cross2(b, c, p) >= -1e-6 && cross2(c, a, p) >= -1e-6;

  let guard = n * n + 10;
  while (avail.length > 3 && guard-- > 0) {
    let clipped = false;
    for (let i = 0; i < avail.length; i += 1) {
      const ia = avail[(i + avail.length - 1) % avail.length]!;
      const ib = avail[i]!;
      const ic = avail[(i + 1) % avail.length]!;
      const a = poly[ia]!, b = poly[ib]!, c = poly[ic]!;
      if (cross2(a, b, c) <= 1e-7) continue;
      let hasInside = false;
      for (let j = 0; j < avail.length; j += 1) {
        const k = avail[j]!;
        if (k === ia || k === ib || k === ic) continue;
        if (ptInTri(poly[k]!, a, b, c)) { hasInside = true; break; }
      }
      if (!hasInside) {
        tris.push([ia, ib, ic]);
        avail.splice(i, 1);
        clipped = true;
        break;
      }
    }
    if (!clipped) {
      tris.push([avail[0]!, avail[1]!, avail[2]!]);
      avail.splice(1, 1);
    }
  }
  if (avail.length === 3) tris.push([avail[0]!, avail[1]!, avail[2]!]);

  // Front cap (+Z)
  const frontBase = 0;
  for (const [x, y] of poly) vList.push(x, y, hz, 0, 0, 1, x + 0.5, 0.5 - y);
  for (const [a, b, c] of tris) iList.push(frontBase + a, frontBase + b, frontBase + c);

  // Back cap (-Z)
  const backBase = vList.length / 8;
  for (const [x, y] of poly) vList.push(x, y, -hz, 0, 0, -1, x + 0.5, 0.5 - y);
  for (const [a, b, c] of tris) iList.push(backBase + a, backBase + c, backBase + b);

  // Side quads
  for (let i = 0; i < n; i += 1) {
    const [x0, y0] = poly[i]!;
    const [x1, y1] = poly[(i + 1) % n]!;
    const dx = x1 - x0, dy = y1 - y0;
    const len = Math.hypot(dx, dy) || 1;
    const nx = dy / len, ny = -dx / len;
    const b = vList.length / 8;
    vList.push(x0, y0, hz, nx, ny, 0, 0, 0);
    vList.push(x0, y0, -hz, nx, ny, 0, 0, 1);
    vList.push(x1, y1, -hz, nx, ny, 0, 1, 1);
    vList.push(x1, y1, hz, nx, ny, 0, 1, 0);
    iList.push(b, b + 1, b + 2, b, b + 2, b + 3);
  }
  return { verts: new Float32Array(vList), indices: new Uint16Array(iList), vertCount: vList.length / 8, indexCount: iList.length };
}

// ---- High-level Scene Host Client ----

type CreateUE59SceneFn = (opts: {
  locateFile: (path: string) => string;
  renderer?: UE59RendererPreference;
}) => Promise<UE59SceneModule>;

let cachedCoreFactory: Promise<CreateUE59SceneFn> | null = null;
let nextCanvasSeq = 1;

export function ue59NanoUrl(file: string): string {
  return new URL(`./ue59-nano/${file}`, document.baseURI).href;
}

export function loadUE59CoreFactory(): Promise<CreateUE59SceneFn> {
  if (!cachedCoreFactory) {
    cachedCoreFactory = (import(/* @vite-ignore */ ue59NanoUrl('ue59_scene_core.js')) as Promise<{ default: CreateUE59SceneFn }>)
      .then((mod) => {
        if (typeof mod.default !== 'function') throw new Error('UE 5.9 Tree-Grown scene module missing default export.');
        return mod.default;
      });
  }
  return cachedCoreFactory;
}

export async function loadUE59SideWasm<T>(file: string): Promise<T> {
  const resp = await fetch(ue59NanoUrl(file));
  if (!resp.ok) throw new Error(`Failed to fetch ${file}: ${resp.status}`);
  const { instance } = await WebAssembly.instantiate(await resp.arrayBuffer(), {});
  return instance.exports as unknown as T;
}

export async function loadHtmlImage(url: string): Promise<HTMLImageElement> {
  const img = new Image();
  img.crossOrigin = 'anonymous';
  img.decoding = 'async';
  img.src = url;
  await img.decode();
  return img;
}

export type UE59TexSource = HTMLCanvasElement | HTMLImageElement | HTMLVideoElement | ImageBitmap;

function getTexSourceSize(source: UE59TexSource): { w: number; h: number } {
  if (typeof HTMLVideoElement !== 'undefined' && source instanceof HTMLVideoElement) {
    return { w: source.videoWidth, h: source.videoHeight };
  }
  if (typeof HTMLImageElement !== 'undefined' && source instanceof HTMLImageElement) {
    return { w: source.naturalWidth || source.width, h: source.naturalHeight || source.height };
  }
  return { w: source.width, h: source.height };
}

function sourceToRgba(source: UE59TexSource): { w: number; h: number; data: Uint8Array } {
  if (source instanceof HTMLCanvasElement) {
    const ctx = source.getContext('2d');
    if (!ctx) throw new Error('2D canvas context unavailable.');
    const img = ctx.getImageData(0, 0, source.width, source.height);
    return { w: img.width, h: img.height, data: new Uint8Array(img.data.buffer) };
  }
  const { w, h } = getTexSourceSize(source);
  const c = document.createElement('canvas');
  c.width = w;
  c.height = h;
  const ctx = c.getContext('2d');
  if (!ctx) throw new Error('2D canvas context unavailable.');
  ctx.drawImage(source, 0, 0);
  const img = ctx.getImageData(0, 0, c.width, c.height);
  return { w: img.width, h: img.height, data: new Uint8Array(img.data.buffer) };
}

export class UE59SceneHost {
  readonly core: UE59SceneModule;
  readonly canvas: HTMLCanvasElement;
  private readonly matPtr: number;
  private readonly projPtr: number;
  private readonly rayPtr: number;
  private readonly statsPtr: number;
  private skinScratchPtr = 0;
  private vfxGlowPtr = 0;
  private vfxPaperPtr = 0;
  private nextMeshSlot = 0;
  private nextTexSlot = 0;
  private nextMatSlot = 0;
  private nextInstSlot = 0;
  private disposed = false;

  private constructor(core: UE59SceneModule, canvas: HTMLCanvasElement) {
    this.core = core;
    this.canvas = canvas;
    this.matPtr = core._malloc(64);
    this.projPtr = core._malloc(16);
    this.rayPtr = core._malloc(24);
    this.statsPtr = core._malloc(12);
  }

  /**
   * Create and initialize a Tier 1 Scene Core host (WebGPU default with automatic WebGL2 fallback).
   * Listen on `canvas` for `ue59contextlost` (WebGPU `device.lost`, `detail: { reason, message, backend }`)
   * alongside `webglcontextlost` (WebGL2), and call `host.onContextLost()` to release host state.
   */
  static async create(
    canvas: HTMLCanvasElement,
    width: number,
    height: number,
    shadowRes = 1024,
    renderer: UE59RendererPreference = 'auto',
  ): Promise<UE59SceneHost> {
    if (!canvas.id) canvas.id = `ue59-scene-canvas-${nextCanvasSeq++}`;
    canvas.width = Math.max(1, Math.round(width));
    canvas.height = Math.max(1, Math.round(height));
    const factory = await loadUE59CoreFactory();
    const moduleOpts: Parameters<CreateUE59SceneFn>[0] = renderer !== 'auto'
      ? { locateFile: (p) => ue59NanoUrl(p), renderer }
      : { locateFile: (p) => ue59NanoUrl(p) };
    const core = await factory(moduleOpts);
    if (typeof core._ue59ValidateWgpu === 'function') {
      await core._ue59ValidateWgpu();
    }
    const selPtr = core.stringToNewUTF8(`#${canvas.id}`);
    const rc = core._ue59s_init(selPtr, canvas.width, canvas.height, shadowRes);
    core._free(selPtr);
    if (rc < 0) {
      core._ue59DestroyDevice?.();
      throw new Error(`UE 5.9 graphics context init failed (WebGPU/WebGL2, rc=${rc}).`);
    }
    return new UE59SceneHost(core, canvas);
  }

  getBackend(): UE59BackendName {
    const id = this.core._ue59s_get_backend?.() ?? UE59_BACKEND_WEBGL2;
    if (id === UE59_BACKEND_WEBGPU) return 'webgpu';
    if (id === UE59_BACKEND_WEBGL2) return 'webgl2';
    return 'none';
  }

  isWebGPU(): boolean {
    return this.getBackend() === 'webgpu';
  }

  getAbiVersion(): number {
    return this.core._ue59s_get_abi_version?.() ?? 1;
  }

  getFeatureMask(): number {
    return this.core._ue59s_get_feature_mask?.() ?? 0;
  }

  hasFeature(bit: number): boolean {
    return (this.getFeatureMask() & bit) !== 0;
  }

  allocMesh(mesh: PackedMesh, dynamicVerts = false): number {
    const slot = this.nextMeshSlot++;
    this.uploadMesh(slot, mesh, dynamicVerts);
    return slot;
  }

  uploadMesh(slot: number, mesh: PackedMesh, dynamicVerts = false): void {
    if (mesh.indices instanceof Uint32Array) {
      this.uploadMeshU32(slot, mesh.verts, mesh.vertCount, mesh.indices, dynamicVerts);
      if (mesh.colors) this.uploadMeshColors(slot, mesh.colors, dynamicVerts);
      return;
    }
    const vPtr = this.core._malloc(mesh.verts.byteLength);
    const iPtr = this.core._malloc(mesh.indices.byteLength);
    if (!vPtr || !iPtr) throw new Error('UE59 Wasm OOM uploading mesh.');
    this.core.HEAPF32.set(mesh.verts, vPtr >> 2);
    this.core.HEAPU16.set(mesh.indices, iPtr >> 1);
    const ok = this.core._ue59s_upload_mesh(slot, vPtr, mesh.vertCount, iPtr, mesh.indexCount, dynamicVerts ? 1 : 0);
    this.core._free(vPtr);
    this.core._free(iPtr);
    if (!ok) throw new Error(`UE59 failed to upload mesh slot ${slot}.`);
    if (mesh.colors) this.uploadMeshColors(slot, mesh.colors, dynamicVerts);
  }

  uploadMeshColors(slot: number, rgba: Float32Array | null, dynamic = false): void {
    if (!this.core._ue59s_upload_mesh_colors) return;
    if (!rgba || rgba.length === 0) {
      this.core._ue59s_upload_mesh_colors(slot, 0, 0, 0);
      return;
    }
    const vertCount = Math.floor(rgba.length / 4);
    const cPtr = this.core._malloc(vertCount * 16);
    if (!cPtr) throw new Error('UE59 Wasm OOM uploading mesh colors.');
    this.core.HEAPF32.set(rgba.subarray(0, vertCount * 4), cPtr >> 2);
    const ok = this.core._ue59s_upload_mesh_colors(slot, cPtr, vertCount, dynamic ? 1 : 0);
    this.core._free(cPtr);
    if (!ok) throw new Error(`UE59 failed to upload mesh colors for slot ${slot}.`);
  }

  uploadMeshU32(slot: number, verts: Float32Array, vertCount: number, indices: Uint32Array, dynamicVerts = false): void {
    if (!this.core._ue59s_upload_mesh_u32 || !this.core.HEAPU32) {
      throw new Error('UE59 32-bit mesh index upload unavailable in this runtime build.');
    }
    const vPtr = this.core._malloc(verts.byteLength);
    const iPtr = this.core._malloc(indices.byteLength);
    if (!vPtr || !iPtr) throw new Error('UE59 Wasm OOM uploading u32 mesh.');
    this.core.HEAPF32.set(verts, vPtr >> 2);
    this.core.HEAPU32.set(indices, iPtr >> 2);
    const ok = this.core._ue59s_upload_mesh_u32(slot, vPtr, vertCount, iPtr, indices.length, dynamicVerts ? 1 : 0);
    this.core._free(vPtr);
    this.core._free(iPtr);
    if (!ok) throw new Error(`UE59 failed to upload u32 mesh slot ${slot}.`);
  }

  uploadMeshLod(slot: number, lodLevel: number, mesh: PackedMesh): void {
    const isU32 = mesh.indices instanceof Uint32Array;
    if (isU32) {
      if (!this.core._ue59s_upload_mesh_lod_u32 || !this.core.HEAPU32) {
        throw new Error('[UE59 AutoTrim] Capability \'LOD_MANAGER\' was stripped at build time (0 B). Pin LOD_MANAGER in AutoTrim.json.');
      }
    } else if (!this.core._ue59s_upload_mesh_lod) {
      throw new Error('[UE59 AutoTrim] Capability \'LOD_MANAGER\' was stripped at build time (0 B). Pin LOD_MANAGER in AutoTrim.json.');
    }
    const vPtr = this.core._malloc(mesh.verts.byteLength);
    const iPtr = this.core._malloc(mesh.indices.byteLength);
    if (!vPtr || !iPtr) throw new Error('UE59 Wasm OOM uploading mesh LOD.');
    this.core.HEAPF32.set(mesh.verts, vPtr >> 2);
    let ok = 0;
    if (isU32) {
      this.core.HEAPU32!.set(mesh.indices, iPtr >> 2);
      ok = this.core._ue59s_upload_mesh_lod_u32!(slot, lodLevel, vPtr, mesh.vertCount, iPtr, mesh.indexCount);
    } else {
      this.core.HEAPU16.set(mesh.indices, iPtr >> 1);
      ok = this.core._ue59s_upload_mesh_lod!(slot, lodLevel, vPtr, mesh.vertCount, iPtr, mesh.indexCount);
    }
    this.core._free(vPtr);
    this.core._free(iPtr);
    if (!ok) throw new Error(`UE59 failed to upload mesh slot ${slot} LOD ${lodLevel}.`);
    if (mesh.colors && this.core._ue59s_upload_mesh_lod_colors) {
      const cPtr = this.core._malloc(mesh.vertCount * 16);
      if (cPtr) {
        this.core.HEAPF32.set(mesh.colors.subarray(0, mesh.vertCount * 4), cPtr >> 2);
        this.core._ue59s_upload_mesh_lod_colors(slot, lodLevel, cPtr, mesh.vertCount, 0);
        this.core._free(cPtr);
      }
    }
  }

  setMeshLodDistances(slot: number, d1: number, d2: number, d3: number): void {
    this.core._ue59s_set_mesh_lod_distances?.(slot, d1, d2, d3);
  }

  setLodBias(distScale: number, forcedLod = -1): void {
    this.core._ue59s_set_lod_bias?.(distScale, forcedLod);
  }

  setPlanarReflection(enabled: boolean, planeY = 0, strength = 0.65, tint: RGB = { r: 1, g: 1, b: 1 }): void {
    if (!this.core._ue59s_set_planar_reflection) {
      if (enabled) throw new Error('[UE59 AutoTrim] Capability \'PLANAR_REFL\' was stripped at build time (0 B). Pin PLANAR_REFL in AutoTrim.json.');
      return;
    }
    this.core._ue59s_set_planar_reflection(enabled ? 1 : 0, planeY, strength, tint.r, tint.g, tint.b);
  }

  updateMeshVerts(slot: number, verts: Float32Array, vertCount: number): void {
    const vPtr = this.core._malloc(verts.byteLength);
    if (!vPtr) return;
    this.core.HEAPF32.set(verts, vPtr >> 2);
    this.core._ue59s_update_mesh_verts(slot, vPtr, vertCount);
    this.core._free(vPtr);
  }

  allocSkinnedMesh(mesh: PackedSkinnedMesh): number {
    const slot = this.nextMeshSlot++;
    const isU32 = mesh.indices instanceof Uint32Array;
    if (isU32) {
      if (!this.core._ue59s_upload_skinned_mesh_u32 || !this.core.HEAPU32) {
        throw new Error('UE59 skinning (u32) was stripped (UE59_FEAT_SKINNING=0). Enable SKINNING in ue59/Source.');
      }
    } else if (!this.core._ue59s_upload_skinned_mesh) {
      throw new Error('UE59 skinning was stripped (UE59_FEAT_SKINNING=0). Enable SKINNING in ue59/Source.');
    }
    const vPtr = this.core._malloc(mesh.verts.byteLength);
    const iPtr = this.core._malloc(mesh.indices.byteLength);
    if (!vPtr || !iPtr) throw new Error('UE59 Wasm OOM uploading skinned mesh.');
    this.core.HEAPU8.set(mesh.verts, vPtr);
    let ok = 0;
    if (isU32) {
      this.core.HEAPU32!.set(mesh.indices, iPtr >> 2);
      ok = this.core._ue59s_upload_skinned_mesh_u32!(slot, vPtr, mesh.vertCount, iPtr, mesh.indexCount);
    } else {
      this.core.HEAPU16.set(mesh.indices, iPtr >> 1);
      ok = this.core._ue59s_upload_skinned_mesh!(slot, vPtr, mesh.vertCount, iPtr, mesh.indexCount);
    }
    this.core._free(vPtr);
    this.core._free(iPtr);
    if (!ok) throw new Error(`UE59 failed to upload skinned mesh slot ${slot}.`);
    if (mesh.colors) this.uploadMeshColors(slot, mesh.colors, false);
    return slot;
  }

  setSkinPalette(paletteSlot: number, boneMatrices: Float32Array, boneCount: number): void {
    if (!this.core._ue59s_set_skin_palette) return;
    const count = Math.min(80, boneCount);
    if (!this.skinScratchPtr) this.skinScratchPtr = this.core._malloc(80 * 64);
    this.core.HEAPF32.set(boneMatrices.subarray(0, count * 16), this.skinScratchPtr >> 2);
    this.core._ue59s_set_skin_palette(paletteSlot, this.skinScratchPtr, count);
  }

  setInstanceSkin(id: number, paletteSlot: number): void {
    this.core._ue59s_set_instance_skin?.(id, paletteSlot);
  }

  allocTex(source: UE59TexSource, flags = TEX_SRGB | TEX_MIPMAP): number {
    const slot = this.nextTexSlot++;
    this.uploadTex(slot, source, flags);
    return slot;
  }

  uploadTex(slot: number, source: UE59TexSource, flags = TEX_SRGB | TEX_MIPMAP): void {
    if (this.disposed || this.core._ue59s_get_backend?.() === UE59_BACKEND_NONE) return;
    if (typeof HTMLVideoElement !== 'undefined' && source instanceof HTMLVideoElement && source.readyState < 2) {
      return;
    }
    const { w, h } = getTexSourceSize(source);
    if (w < 1 || h < 1) return;
    (globalThis as Record<string, unknown>)['__ue59TexSource'] = source;
    let ok = 0;
    try {
      ok = this.core._ue59s_upload_tex_js(slot, w, h, flags);
    } finally {
      (globalThis as Record<string, unknown>)['__ue59TexSource'] = null;
    }
    if (!ok) {
      const { data } = sourceToRgba(source);
      const ptr = this.core._malloc(data.byteLength);
      if (!ptr) throw new Error('UE59 Wasm OOM uploading texture.');
      this.core.HEAPU8.set(data, ptr);
      const okFb = this.core._ue59s_upload_tex(slot, w, h, ptr, flags);
      this.core._free(ptr);
      if (!okFb) throw new Error(`UE59 failed to upload texture slot ${slot}.`);
    }
  }

  allocMaterial(opts: {
    texSlot?: number;
    normalTexSlot?: number;
    mrTexSlot?: number;
    emissiveTexSlot?: number;
    normalScale?: number;
    flags?: number;
    color?: number | string | RGB;
    roughness?: number;
    metalness?: number;
    emissive?: number | string | RGB;
    emissiveIntensity?: number;
    alphaTest?: number;
    opacity?: number;
    uvOffset?: [number, number];
    uvScale?: [number, number];
    renderOrder?: number;
  }): number {
    const slot = this.nextMatSlot++;
    this.setMaterial(slot, opts);
    return slot;
  }

  setMaterial(slot: number, opts: {
    texSlot?: number;
    normalTexSlot?: number;
    mrTexSlot?: number;
    emissiveTexSlot?: number;
    normalScale?: number;
    flags?: number;
    color?: number | string | RGB;
    roughness?: number;
    metalness?: number;
    emissive?: number | string | RGB;
    emissiveIntensity?: number;
    alphaTest?: number;
    opacity?: number;
    uvOffset?: [number, number];
    uvScale?: [number, number];
    renderOrder?: number;
  }): void {
    const col = opts.color === undefined ? { r: 1, g: 1, b: 1 }
      : (typeof opts.color === 'object' ? opts.color : hexToLinearRgb(opts.color));
    const em = opts.emissive === undefined ? { r: 0, g: 0, b: 0 }
      : (typeof opts.emissive === 'object' ? opts.emissive : hexToLinearRgb(opts.emissive));
    this.core._ue59s_set_material(
      slot, opts.texSlot ?? -1, opts.flags ?? (MAT_OPAQUE | MAT_RECEIVE_SHADOW),
      col.r, col.g, col.b, opts.roughness ?? 0.65, opts.metalness ?? 0,
      em.r, em.g, em.b, opts.emissiveIntensity ?? 0, opts.alphaTest ?? 0,
    );
    if (opts.normalTexSlot !== undefined || opts.mrTexSlot !== undefined || opts.emissiveTexSlot !== undefined) {
      this.core._ue59s_set_material_maps?.(
        slot,
        opts.normalTexSlot ?? -1,
        opts.mrTexSlot ?? -1,
        opts.emissiveTexSlot ?? -1,
        opts.normalScale ?? 1,
      );
    }
    if (opts.opacity !== undefined || opts.uvOffset || opts.uvScale) {
      this.core._ue59s_set_material_ext(
        slot, opts.opacity ?? 1,
        opts.uvOffset?.[0] ?? 0, opts.uvOffset?.[1] ?? 0,
        opts.uvScale?.[0] ?? 1, opts.uvScale?.[1] ?? 1,
      );
    }
    if (opts.renderOrder !== undefined) {
      this.core._ue59s_set_material_order(slot, opts.renderOrder);
    }
  }

  allocInstance(meshSlot: number, matSlot: number, mat: Float32Array, flags = INST_VISIBLE | INST_CAST_SHADOW): number {
    const id = this.nextInstSlot++;
    this.setInstance(id, meshSlot, matSlot, mat, flags);
    return id;
  }

  setInstance(id: number, meshSlot: number, matSlot: number, mat: Float32Array, flags = INST_VISIBLE | INST_CAST_SHADOW): void {
    this.core.HEAPF32.set(mat, this.matPtr >> 2);
    this.core._ue59s_set_instance(id, meshSlot, matSlot, flags, this.matPtr);
  }

  setInstanceXform(id: number, mat: Float32Array): void {
    this.core.HEAPF32.set(mat, this.matPtr >> 2);
    this.core._ue59s_set_instance_xform(id, this.matPtr);
  }

  setInstanceColor(id: number, r: number, g: number, b: number, a = 1): void {
    this.core._ue59s_set_instance_color(id, r, g, b, a);
  }

  setInstanceVisible(id: number, visible: boolean): void {
    this.core._ue59s_set_instance_visible(id, visible ? 1 : 0);
  }

  uploadVfx(vfx: NanoVfxExports): void {
    if (!this.core._ue59s_set_vfx_buffers) return;
    if (!this.vfxGlowPtr) this.vfxGlowPtr = this.core._malloc(1024 * 40);
    if (!this.vfxPaperPtr) this.vfxPaperPtr = this.core._malloc(1024 * 40);
    const gc = Math.min(1024, vfx.vfx_b_get_glow_count());
    const pc = Math.min(1024, vfx.vfx_b_get_paper_count());
    if (gc > 0) this.core.HEAPU8.set(new Uint8Array(vfx.memory.buffer, vfx.vfx_b_get_glow_ptr(), gc * 40), this.vfxGlowPtr);
    if (pc > 0) this.core.HEAPU8.set(new Uint8Array(vfx.memory.buffer, vfx.vfx_b_get_paper_ptr(), pc * 40), this.vfxPaperPtr);
    this.core._ue59s_set_vfx_buffers(this.vfxGlowPtr, gc, this.vfxPaperPtr, pc);
  }

  project(wx: number, wy: number, wz: number): { ndcX: number; ndcY: number; ndcZ: number; visible: boolean } {
    const vis = this.core._ue59s_project(wx, wy, wz, this.projPtr);
    const base = this.projPtr >> 2;
    return {
      ndcX: this.core.HEAPF32[base]!,
      ndcY: this.core.HEAPF32[base + 1]!,
      ndcZ: this.core.HEAPF32[base + 2]!,
      visible: vis !== 0,
    };
  }

  unprojectRay(ndcX: number, ndcY: number): { ox: number; oy: number; oz: number; dx: number; dy: number; dz: number } {
    this.core._ue59s_unproject_ray(ndcX, ndcY, this.rayPtr);
    const b = this.rayPtr >> 2;
    return {
      ox: this.core.HEAPF32[b]!, oy: this.core.HEAPF32[b + 1]!, oz: this.core.HEAPF32[b + 2]!,
      dx: this.core.HEAPF32[b + 3]!, dy: this.core.HEAPF32[b + 4]!, dz: this.core.HEAPF32[b + 5]!,
    };
  }

  getStats(): { drawCalls: number; triangles: number; instances: number } {
    this.core._ue59s_get_stats(this.statsPtr, this.statsPtr + 4, this.statsPtr + 8);
    const b = this.statsPtr >> 2;
    return { drawCalls: this.core.HEAP32[b]!, triangles: this.core.HEAP32[b + 1]!, instances: this.core.HEAP32[b + 2]! };
  }

  resize(pixelWidth: number, pixelHeight: number): void {
    const w = Math.max(1, Math.round(pixelWidth));
    const h = Math.max(1, Math.round(pixelHeight));
    if (this.canvas.width !== w || this.canvas.height !== h) {
      this.canvas.width = w;
      this.canvas.height = h;
    }
    this.core._ue59s_resize(w, h);
  }

  render(dtSeconds = 0.016): void {
    if (!this.disposed) this.core._ue59s_render(dtSeconds);
  }

  onContextLost(): void {
    this.disposed = true;
    this.core._ue59s_on_context_lost?.();
    this.core._ue59DestroyDevice?.();
  }

  emitMetrics(): void {
    this.core._ue59s_emit_metrics?.();
  }

  dispose(): void {
    if (this.disposed) return;
    this.disposed = true;
    if (this.matPtr) this.core._free(this.matPtr);
    if (this.projPtr) this.core._free(this.projPtr);
    if (this.rayPtr) this.core._free(this.rayPtr);
    if (this.statsPtr) this.core._free(this.statsPtr);
    if (this.skinScratchPtr) this.core._free(this.skinScratchPtr);
    if (this.vfxGlowPtr) this.core._free(this.vfxGlowPtr);
    if (this.vfxPaperPtr) this.core._free(this.vfxPaperPtr);
    this.core._ue59s_dispose();
    this.core._ue59DestroyDevice?.();
  }
}
