// Copyright Call Me Sensei / Unreal Engine Fork Contributors.
// Unreal Engine components governed by LICENSE.txt.
//
// Zero-dependency glTF 2.0 / GLB Binary Parser + Skeletal Animation Evaluator
// for the UE 5.9 Fork Tree-Grown Tier 1 Scene Runtime (`UE59_FEAT_SKINNING=1`).

import {
  createMat4,
  mulMat4,
  quatSlerp,
  setMat4Identity,
  setMat4Quat,
  type PackedMesh,
  type PackedSkinnedMesh,
  type Quat,
  type RGB,
} from './ue59_scene_kit';

interface GltfJson {
  asset?: { version?: string };
  scene?: number;
  scenes?: Array<{ nodes?: number[] }>;
  nodes?: Array<{
    name?: string;
    children?: number[];
    mesh?: number;
    skin?: number;
    matrix?: number[];
    translation?: [number, number, number];
    rotation?: [number, number, number, number];
    scale?: [number, number, number];
  }>;
  meshes?: Array<{
    name?: string;
    primitives: Array<{
      attributes: Record<string, number>;
      indices?: number;
      material?: number;
      mode?: number;
    }>;
  }>;
  materials?: Array<{
    name?: string;
    doubleSided?: boolean;
    alphaMode?: 'OPAQUE' | 'MASK' | 'BLEND';
    alphaCutoff?: number;
    emissiveFactor?: [number, number, number];
    normalTexture?: { index: number; scale?: number };
    emissiveTexture?: { index: number };
    pbrMetallicRoughness?: {
      baseColorFactor?: [number, number, number, number];
      baseColorTexture?: { index: number };
      metallicRoughnessTexture?: { index: number };
      roughnessFactor?: number;
      metallicFactor?: number;
    };
  }>;
  textures?: Array<{ source?: number }>;
  images?: Array<{ bufferView?: number; mimeType?: string; uri?: string }>;
  skins?: Array<{ joints: number[]; inverseBindMatrices?: number; skeleton?: number }>;
  animations?: Array<{
    name?: string;
    channels: Array<{ sampler: number; target: { node?: number; path: 'translation' | 'rotation' | 'scale' | 'weights' } }>;
    samplers: Array<{ input: number; output: number; interpolation?: 'LINEAR' | 'STEP' | 'CUBICSPLINE' }>;
  }>;
  accessors?: Array<{
    bufferView?: number;
    byteOffset?: number;
    componentType: number;
    normalized?: boolean;
    count: number;
    type: string;
  }>;
  bufferViews?: Array<{ buffer: number; byteOffset?: number; byteLength: number; byteStride?: number }>;
}

export interface ParsedGlbMaterial {
  name: string;
  baseColor: RGB;
  opacity: number;
  roughness: number;
  metalness: number;
  emissive: RGB;
  alphaMode: 'OPAQUE' | 'MASK' | 'BLEND';
  alphaCutoff: number;
  doubleSided: boolean;
  textureIndex: number;
  normalTextureIndex: number;
  normalScale: number;
  mrTextureIndex: number;
  emissiveTextureIndex: number;
}

export interface ParsedGlbPrimitive {
  nodeIndex: number;
  nodeName: string;
  materialIndex: number;
  skinIndex: number;
  skinned: boolean;
  rigidMesh?: PackedMesh;
  skinnedMesh?: PackedSkinnedMesh;
  worldMatrix: Float32Array;
}

export interface ParsedGlbClip {
  name: string;
  duration: number;
  tracks: Array<{
    nodeIndex: number;
    path: 'translation' | 'rotation' | 'scale';
    interpolation: 'LINEAR' | 'STEP' | 'CUBICSPLINE';
    times: Float32Array;
    values: Float32Array;
  }>;
}

export interface ParsedGlbSkin {
  joints: number[];
  inverseBindMatrices: Float32Array[]; // per joint 16-float column-major
}

export interface ParsedGlbNode {
  name: string;
  parent: number;
  children: number[];
  translation: [number, number, number];
  rotation: Quat;
  scale: [number, number, number];
  localMatrix: Float32Array;
  worldMatrix: Float32Array;
}

export interface ParsedGlbAsset {
  nodes: ParsedGlbNode[];
  materials: ParsedGlbMaterial[];
  images: Array<HTMLImageElement | null>;
  primitives: ParsedGlbPrimitive[];
  skins: ParsedGlbSkin[];
  clips: ParsedGlbClip[];
}

const TYPE_COMPS: Record<string, number> = { SCALAR: 1, VEC2: 2, VEC3: 3, VEC4: 4, MAT4: 16 };

function readAccessor(json: GltfJson, bin: Uint8Array, accIdx: number): Float32Array {
  const acc = json.accessors?.[accIdx];
  if (!acc || acc.bufferView === undefined) return new Float32Array(0);
  const bv = json.bufferViews?.[acc.bufferView];
  if (!bv) return new Float32Array(0);
  const comps = TYPE_COMPS[acc.type] ?? 1;
  const compBytes = acc.componentType === 5126 || acc.componentType === 5125 ? 4
    : acc.componentType === 5123 || acc.componentType === 5122 ? 2 : 1;
  const stride = bv.byteStride ?? (comps * compBytes);
  const base = (bv.byteOffset ?? 0) + (acc.byteOffset ?? 0);
  const dv = new DataView(bin.buffer, bin.byteOffset, bin.byteLength);
  const out = new Float32Array(acc.count * comps);
  const norm = Boolean(acc.normalized);

  for (let i = 0; i < acc.count; i += 1) {
    const row = base + i * stride;
    for (let c = 0; c < comps; c += 1) {
      const off = row + c * compBytes;
      let val = 0;
      switch (acc.componentType) {
        case 5126: val = dv.getFloat32(off, true); break;
        case 5125: val = dv.getUint32(off, true); break;
        case 5123: val = dv.getUint16(off, true); if (norm) val /= 65535; break;
        case 5122: val = dv.getInt16(off, true); if (norm) val = Math.max(-1, val / 32767); break;
        case 5121: val = dv.getUint8(off); if (norm) val /= 255; break;
        case 5120: val = dv.getInt8(off); if (norm) val = Math.max(-1, val / 127); break;
      }
      out[i * comps + c] = val;
    }
  }
  return out;
}

async function decodeBufferImage(bin: Uint8Array, bv: { byteOffset?: number; byteLength: number }, mime: string): Promise<HTMLImageElement | null> {
  try {
    const slice = bin.slice(bv.byteOffset ?? 0, (bv.byteOffset ?? 0) + bv.byteLength);
    const blob = new Blob([slice], { type: mime || 'image/png' });
    const url = URL.createObjectURL(blob);
    try {
      const img = new Image();
      img.decoding = 'async';
      img.src = url;
      await img.decode();
      return img;
    } finally {
      URL.revokeObjectURL(url);
    }
  } catch {
    return null;
  }
}

export async function parseGlb(buffer: ArrayBuffer): Promise<ParsedGlbAsset> {
  const dv = new DataView(buffer);
  if (dv.getUint32(0, true) !== 0x46546c67) throw new Error('Invalid GLB magic header.');
  let offset = 12;
  let json: GltfJson | null = null;
  let bin = new Uint8Array(0);
  while (offset + 8 <= buffer.byteLength) {
    const chunkLen = dv.getUint32(offset, true);
    const chunkType = dv.getUint32(offset + 4, true);
    offset += 8;
    if (chunkType === 0x4e4f534a) {
      json = JSON.parse(new TextDecoder().decode(new Uint8Array(buffer, offset, chunkLen))) as GltfJson;
    } else if (chunkType === 0x004e4942) {
      bin = new Uint8Array(buffer, offset, chunkLen);
    }
    offset += chunkLen;
  }
  if (!json) throw new Error('GLB missing JSON chunk.');

  const nodes: ParsedGlbNode[] = (json.nodes ?? []).map((n) => ({
    name: n.name ?? '',
    parent: -1,
    children: [...(n.children ?? [])],
    translation: n.translation ? [...n.translation] : [0, 0, 0],
    rotation: n.rotation ? [...n.rotation] : [0, 0, 0, 1],
    scale: n.scale ? [...n.scale] : [1, 1, 1],
    localMatrix: n.matrix ? new Float32Array(n.matrix) : createMat4(),
    worldMatrix: createMat4(),
  }));
  nodes.forEach((n, idx) => {
    for (const c of n.children) if (nodes[c]) nodes[c]!.parent = idx;
    if (!json!.nodes?.[idx]?.matrix) {
      setMat4Quat(
        n.localMatrix,
        n.translation[0], n.translation[1], n.translation[2],
        n.rotation[0], n.rotation[1], n.rotation[2], n.rotation[3],
        n.scale[0], n.scale[1], n.scale[2],
      );
    }
  });
  computeGlbWorldMatrices(nodes);

  // Decode embedded images
  const images = await Promise.all((json.images ?? []).map(async (im) => {
    if (im.bufferView !== undefined && json!.bufferViews?.[im.bufferView]) {
      return decodeBufferImage(bin, json!.bufferViews[im.bufferView]!, im.mimeType ?? 'image/png');
    }
    return null;
  }));

  const resolveTexImage = (texIdx: number | undefined): number =>
    texIdx !== undefined ? (json!.textures?.[texIdx]?.source ?? -1) : -1;

  const materials: ParsedGlbMaterial[] = (json.materials ?? []).map((m) => {
    const pbr = m.pbrMetallicRoughness;
    const bc = pbr?.baseColorFactor ?? [1, 1, 1, 1];
    const em = m.emissiveFactor ?? [0, 0, 0];
    return {
      name: m.name ?? '',
      baseColor: { r: bc[0]!, g: bc[1]!, b: bc[2]! },
      opacity: bc[3] ?? 1,
      roughness: pbr?.roughnessFactor ?? 0.75,
      metalness: pbr?.metallicFactor ?? 0,
      emissive: { r: em[0]!, g: em[1]!, b: em[2]! },
      alphaMode: m.alphaMode ?? 'OPAQUE',
      alphaCutoff: m.alphaCutoff ?? 0.5,
      doubleSided: Boolean(m.doubleSided),
      textureIndex: resolveTexImage(pbr?.baseColorTexture?.index),
      normalTextureIndex: resolveTexImage(m.normalTexture?.index),
      normalScale: m.normalTexture?.scale ?? 1,
      mrTextureIndex: resolveTexImage(pbr?.metallicRoughnessTexture?.index),
      emissiveTextureIndex: resolveTexImage(m.emissiveTexture?.index),
    };
  });

  const skins: ParsedGlbSkin[] = (json.skins ?? []).map((s) => {
    const ibmFlat = s.inverseBindMatrices !== undefined ? readAccessor(json!, bin, s.inverseBindMatrices) : new Float32Array(0);
    const inverseBindMatrices: Float32Array[] = [];
    for (let i = 0; i < s.joints.length; i += 1) {
      if ((i + 1) * 16 <= ibmFlat.length) inverseBindMatrices.push(ibmFlat.slice(i * 16, (i + 1) * 16));
      else inverseBindMatrices.push(createMat4());
    }
    return { joints: [...s.joints], inverseBindMatrices };
  });

  const primitives: ParsedGlbPrimitive[] = [];
  (json.nodes ?? []).forEach((n, nodeIndex) => {
    if (n.mesh === undefined) return;
    const meshDef = json!.meshes?.[n.mesh];
    if (!meshDef) return;
    for (const prim of meshDef.primitives) {
      if (prim.mode !== undefined && prim.mode !== 4) continue;
      const pos = prim.attributes.POSITION !== undefined ? readAccessor(json!, bin, prim.attributes.POSITION) : new Float32Array(0);
      const vertCount = Math.floor(pos.length / 3);
      if (vertCount <= 0) continue;
      let norm = prim.attributes.NORMAL !== undefined ? readAccessor(json!, bin, prim.attributes.NORMAL) : null;
      const uv = prim.attributes.TEXCOORD_0 !== undefined ? readAccessor(json!, bin, prim.attributes.TEXCOORD_0) : null;
      const rawIdx = prim.indices !== undefined ? readAccessor(json!, bin, prim.indices) : null;
      const useU32 = vertCount > 65535;
      const indices: Uint16Array | Uint32Array = useU32
        ? (rawIdx ? Uint32Array.from(rawIdx, (x) => x >>> 0) : Uint32Array.from({ length: vertCount }, (_, i) => i))
        : (rawIdx ? Uint16Array.from(rawIdx, (x) => x & 0xffff) : Uint16Array.from({ length: vertCount }, (_, i) => i));
      // Compute smooth vertex normals when glTF primitive omits optional NORMAL attribute
      if (!norm) {
        norm = new Float32Array(vertCount * 3);
        for (let t = 0; t + 2 < indices.length; t += 3) {
          const ia = indices[t]! * 3, ib = indices[t + 1]! * 3, ic = indices[t + 2]! * 3;
          const ux = pos[ib]! - pos[ia]!, uy = pos[ib + 1]! - pos[ia + 1]!, uz = pos[ib + 2]! - pos[ia + 2]!;
          const vx = pos[ic]! - pos[ia]!, vy = pos[ic + 1]! - pos[ia + 1]!, vz = pos[ic + 2]! - pos[ia + 2]!;
          const nx = uy * vz - uz * vy, ny = uz * vx - ux * vz, nz = ux * vy - uy * vx;
          norm[ia] = (norm[ia] ?? 0) + nx; norm[ia + 1] = (norm[ia + 1] ?? 0) + ny; norm[ia + 2] = (norm[ia + 2] ?? 0) + nz;
          norm[ib] = (norm[ib] ?? 0) + nx; norm[ib + 1] = (norm[ib + 1] ?? 0) + ny; norm[ib + 2] = (norm[ib + 2] ?? 0) + nz;
          norm[ic] = (norm[ic] ?? 0) + nx; norm[ic + 1] = (norm[ic + 1] ?? 0) + ny; norm[ic + 2] = (norm[ic + 2] ?? 0) + nz;
        }
        for (let i = 0; i < vertCount; i += 1) {
          const o = i * 3;
          const l = Math.hypot(norm[o]!, norm[o + 1]!, norm[o + 2]!);
          if (l > 1e-6) { norm[o] = norm[o]! / l; norm[o + 1] = norm[o + 1]! / l; norm[o + 2] = norm[o + 2]! / l; }
          else { norm[o] = 0; norm[o + 1] = 1; norm[o + 2] = 0; }
        }
      }
      const skinIndex = n.skin ?? -1;
      const hasSkin = skinIndex >= 0 && prim.attributes.JOINTS_0 !== undefined && prim.attributes.WEIGHTS_0 !== undefined;

      if (hasSkin) {
        const joints = readAccessor(json!, bin, prim.attributes.JOINTS_0!);
        const weights = readAccessor(json!, bin, prim.attributes.WEIGHTS_0!);
        const buf = new ArrayBuffer(vertCount * 40);
        const f32 = new Float32Array(buf);
        const u8 = new Uint8Array(buf);
        for (let i = 0; i < vertCount; i += 1) {
          const fo = i * 10;
          f32[fo] = pos[i * 3]!; f32[fo + 1] = pos[i * 3 + 1]!; f32[fo + 2] = pos[i * 3 + 2]!;
          f32[fo + 3] = norm ? norm[i * 3]! : 0; f32[fo + 4] = norm ? norm[i * 3 + 1]! : 1; f32[fo + 5] = norm ? norm[i * 3 + 2]! : 0;
          f32[fo + 6] = uv ? uv[i * 2]! : 0; f32[fo + 7] = uv ? uv[i * 2 + 1]! : 0;
          const bo = i * 40 + 32;
          u8[bo] = Math.min(79, Math.max(0, Math.round(joints[i * 4] ?? 0)));
          u8[bo + 1] = Math.min(79, Math.max(0, Math.round(joints[i * 4 + 1] ?? 0)));
          u8[bo + 2] = Math.min(79, Math.max(0, Math.round(joints[i * 4 + 2] ?? 0)));
          u8[bo + 3] = Math.min(79, Math.max(0, Math.round(joints[i * 4 + 3] ?? 0)));
          const w0 = Math.max(0, weights[i * 4] ?? 0);
          const w1 = Math.max(0, weights[i * 4 + 1] ?? 0);
          const w2 = Math.max(0, weights[i * 4 + 2] ?? 0);
          const w3 = Math.max(0, weights[i * 4 + 3] ?? 0);
          const ws = (w0 + w1 + w2 + w3) || 1;
          u8[bo + 4] = Math.min(255, Math.round((w0 / ws) * 255));
          u8[bo + 5] = Math.min(255, Math.round((w1 / ws) * 255));
          u8[bo + 6] = Math.min(255, Math.round((w2 / ws) * 255));
          u8[bo + 7] = Math.min(255, Math.round((w3 / ws) * 255));
        }
        primitives.push({
          nodeIndex, nodeName: n.name ?? '', materialIndex: prim.material ?? -1, skinIndex, skinned: true,
          skinnedMesh: { verts: u8, indices, vertCount, indexCount: indices.length },
          worldMatrix: new Float32Array(nodes[nodeIndex]!.worldMatrix),
        });
      } else {
        const verts = new Float32Array(vertCount * 8);
        for (let i = 0; i < vertCount; i += 1) {
          const o = i * 8;
          verts[o] = pos[i * 3]!; verts[o + 1] = pos[i * 3 + 1]!; verts[o + 2] = pos[i * 3 + 2]!;
          verts[o + 3] = norm ? norm[i * 3]! : 0; verts[o + 4] = norm ? norm[i * 3 + 1]! : 1; verts[o + 5] = norm ? norm[i * 3 + 2]! : 0;
          verts[o + 6] = uv ? uv[i * 2]! : 0; verts[o + 7] = uv ? uv[i * 2 + 1]! : 0;
        }
        primitives.push({
          nodeIndex, nodeName: n.name ?? '', materialIndex: prim.material ?? -1, skinIndex: -1, skinned: false,
          rigidMesh: { verts, indices, vertCount, indexCount: indices.length },
          worldMatrix: new Float32Array(nodes[nodeIndex]!.worldMatrix),
        });
      }
    }
  });

  const clips: ParsedGlbClip[] = (json.animations ?? []).map((anim) => {
    let duration = 0;
    const tracks: ParsedGlbClip['tracks'] = [];
    for (const ch of anim.channels) {
      if (ch.target.node === undefined || ch.target.path === 'weights') continue;
      const sampler = anim.samplers[ch.sampler];
      if (!sampler) continue;
      const times = readAccessor(json!, bin, sampler.input);
      const values = readAccessor(json!, bin, sampler.output);
      if (times.length > 0) duration = Math.max(duration, times[times.length - 1]!);
      tracks.push({
        nodeIndex: ch.target.node,
        path: ch.target.path,
        interpolation: sampler.interpolation ?? 'LINEAR',
        times,
        values,
      });
    }
    return { name: anim.name ?? '', duration, tracks };
  });

  return { nodes, materials, images, primitives, skins, clips };
}

export function computeGlbWorldMatrices(nodes: ParsedGlbNode[]): void {
  const visited = new Uint8Array(nodes.length);
  const visit = (idx: number) => {
    if (visited[idx]) return;
    visited[idx] = 1;
    const node = nodes[idx]!;
    if (node.parent >= 0) {
      visit(node.parent);
      mulMat4(node.worldMatrix, nodes[node.parent]!.worldMatrix, node.localMatrix);
    } else {
      node.worldMatrix.set(node.localMatrix);
    }
  };
  for (let i = 0; i < nodes.length; i += 1) visit(i);
}

/** Evaluates a glTF animation clip into a 16-float-per-bone palette ready for `ue59s_set_skin_palette`. */
export class GlbSkeletonAnimator {
  readonly asset: ParsedGlbAsset;
  readonly skinIndex: number;
  readonly nodes: ParsedGlbNode[];
  readonly paletteBuf: Float32Array;
  private readonly tmpMat = createMat4();

  constructor(asset: ParsedGlbAsset, skinIndex = 0) {
    this.asset = asset;
    this.skinIndex = skinIndex;
    this.nodes = asset.nodes.map((n) => ({
      ...n,
      translation: [...n.translation] as [number, number, number],
      rotation: [...n.rotation] as Quat,
      scale: [...n.scale] as [number, number, number],
      localMatrix: new Float32Array(n.localMatrix),
      worldMatrix: new Float32Array(n.worldMatrix),
    }));
    const count = Math.min(80, asset.skins[skinIndex]?.joints.length ?? 1);
    this.paletteBuf = new Float32Array(count * 16);
    this.bakeSkinMatrices();
  }

  sampleClip(clipIndex: number, timeSec: number, loop = true): void {
    const clip = this.asset.clips[clipIndex];
    if (!clip || clip.duration <= 0) return;
    const t = loop ? ((timeSec % clip.duration) + clip.duration) % clip.duration : Math.max(0, Math.min(clip.duration, timeSec));
    for (const tr of clip.tracks) {
      const node = this.nodes[tr.nodeIndex];
      if (!node || tr.times.length === 0) continue;
      let i0 = 0;
      let i1 = 0;
      if (t >= tr.times[tr.times.length - 1]!) {
        i0 = i1 = tr.times.length - 1;
      } else {
        for (let k = 0; k < tr.times.length - 1; k += 1) {
          if (t >= tr.times[k]! && t <= tr.times[k + 1]!) { i0 = k; i1 = k + 1; break; }
        }
      }
      const span = tr.times[i1]! - tr.times[i0]!;
      const alpha = tr.interpolation === 'STEP' || span <= 1e-6 ? 0 : (t - tr.times[i0]!) / span;
      const stride = tr.path === 'rotation' ? 4 : 3;
      const mult = tr.interpolation === 'CUBICSPLINE' ? 3 : 1;
      const o0 = i0 * stride * mult + (mult === 3 ? stride : 0);
      const o1 = i1 * stride * mult + (mult === 3 ? stride : 0);
      if (tr.path === 'rotation') {
        const qa: Quat = [tr.values[o0]!, tr.values[o0 + 1]!, tr.values[o0 + 2]!, tr.values[o0 + 3]!];
        const qb: Quat = [tr.values[o1]!, tr.values[o1 + 1]!, tr.values[o1 + 2]!, tr.values[o1 + 3]!];
        node.rotation = alpha <= 0 ? qa : quatSlerp(qa, qb, alpha);
      } else if (tr.path === 'translation') {
        node.translation[0] = tr.values[o0]! + (tr.values[o1]! - tr.values[o0]!) * alpha;
        node.translation[1] = tr.values[o0 + 1]! + (tr.values[o1 + 1]! - tr.values[o0 + 1]!) * alpha;
        node.translation[2] = tr.values[o0 + 2]! + (tr.values[o1 + 2]! - tr.values[o0 + 2]!) * alpha;
      } else {
        node.scale[0] = tr.values[o0]! + (tr.values[o1]! - tr.values[o0]!) * alpha;
        node.scale[1] = tr.values[o0 + 1]! + (tr.values[o1 + 1]! - tr.values[o0 + 1]!) * alpha;
        node.scale[2] = tr.values[o0 + 2]! + (tr.values[o1 + 2]! - tr.values[o0 + 2]!) * alpha;
      }
    }
    this.bakeSkinMatrices();
  }

  bakeSkinMatrices(): number {
    for (const n of this.nodes) {
      setMat4Quat(
        n.localMatrix,
        n.translation[0], n.translation[1], n.translation[2],
        n.rotation[0], n.rotation[1], n.rotation[2], n.rotation[3],
        n.scale[0], n.scale[1], n.scale[2],
      );
    }
    computeGlbWorldMatrices(this.nodes);
    const skin = this.asset.skins[this.skinIndex];
    if (!skin) {
      setMat4Identity(this.paletteBuf);
      return 1;
    }
    const count = Math.min(80, skin.joints.length);
    for (let i = 0; i < count; i += 1) {
      const jointNode = this.nodes[skin.joints[i]!]!;
      mulMat4(this.tmpMat, jointNode.worldMatrix, skin.inverseBindMatrices[i]!);
      this.paletteBuf.set(this.tmpMat, i * 16);
    }
    return count;
  }
}
