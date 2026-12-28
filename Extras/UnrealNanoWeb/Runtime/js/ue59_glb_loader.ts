// Copyright Call Me Sensei / Unreal Engine Fork Contributors.
// Unreal Engine components governed by LICENSE.txt.
//
// Zero-dependency glTF 2.0 / GLB Binary Parser + Skeletal Animation Evaluator
// for the UE 5.9 Fork Tree-Grown Tier 1 Scene Runtime (`UE59_FEAT_SKINNING=1`).
//
// Supported glTF 2.0 features & extensions:
//   - Core PBR metallic-roughness + normal / metallicRoughness / emissive textures
//   - EXT_meshopt_compression (ATTRIBUTES v0/v1, TRIANGLES, INDICES + OCTAHEDRAL/QUATERNION/EXPONENTIAL/COLOR filters)
//     (Meshopt bitstream format per MIT-licensed meshoptimizer spec, Copyright Arseny Kapoulkine)
//   - EXT_texture_webp (native browser WebP image decode)
//   - KHR_mesh_quantization (signed/unsigned byte & short normalized/unnormalized accessors)
//   - KHR_materials_unlit & KHR_texture_transform (offset / scale)
//   - 16-bit & >65,535-vertex 32-bit index buffers, auto smooth normals when NORMAL omitted
//   - Node/clip/material/asset `extras` preservation + single-clip & weighted multi-clip skeletal blending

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

interface MeshoptBufferViewExt {
  buffer: number;
  byteOffset?: number;
  byteLength: number;
  byteStride: number;
  count: number;
  mode: 'ATTRIBUTES' | 'TRIANGLES' | 'INDICES';
  filter?: 'NONE' | 'OCTAHEDRAL' | 'QUATERNION' | 'EXPONENTIAL' | 'COLOR';
}

interface TextureInfoJson {
  index: number;
  texCoord?: number;
  scale?: number;
  extensions?: {
    KHR_texture_transform?: {
      offset?: [number, number];
      scale?: [number, number];
      rotation?: number;
    };
  };
}

interface GltfJson {
  asset?: { version?: string; extras?: Record<string, unknown> };
  extensionsUsed?: string[];
  extensionsRequired?: string[];
  scene?: number;
  scenes?: Array<{ nodes?: number[] }>;
  buffers?: Array<{ byteLength: number; uri?: string; extensions?: Record<string, unknown> }>;
  nodes?: Array<{
    name?: string;
    children?: number[];
    mesh?: number;
    skin?: number;
    matrix?: number[];
    translation?: [number, number, number];
    rotation?: [number, number, number, number];
    scale?: [number, number, number];
    extras?: Record<string, unknown>;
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
    normalTexture?: TextureInfoJson;
    emissiveTexture?: TextureInfoJson;
    pbrMetallicRoughness?: {
      baseColorFactor?: [number, number, number, number];
      baseColorTexture?: TextureInfoJson;
      metallicRoughnessTexture?: TextureInfoJson;
      roughnessFactor?: number;
      metallicFactor?: number;
    };
    extensions?: {
      KHR_materials_unlit?: Record<string, unknown>;
    };
    extras?: Record<string, unknown>;
  }>;
  textures?: Array<{
    source?: number;
    extensions?: {
      EXT_texture_webp?: { source?: number };
    };
  }>;
  images?: Array<{ bufferView?: number; mimeType?: string; uri?: string }>;
  skins?: Array<{ joints: number[]; inverseBindMatrices?: number; skeleton?: number }>;
  animations?: Array<{
    name?: string;
    channels: Array<{ sampler: number; target: { node?: number; path: 'translation' | 'rotation' | 'scale' | 'weights' } }>;
    samplers: Array<{ input: number; output: number; interpolation?: 'LINEAR' | 'STEP' | 'CUBICSPLINE' }>;
    extras?: Record<string, unknown>;
  }>;
  accessors?: Array<{
    bufferView?: number;
    byteOffset?: number;
    componentType: number;
    normalized?: boolean;
    count: number;
    type: string;
  }>;
  bufferViews?: Array<{
    buffer: number;
    byteOffset?: number;
    byteLength: number;
    byteStride?: number;
    extensions?: {
      EXT_meshopt_compression?: MeshoptBufferViewExt;
    };
  }>;
  extras?: Record<string, unknown>;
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
  unlit: boolean;
  uvOffset: [number, number];
  uvScale: [number, number];
  textureIndex: number;
  normalTextureIndex: number;
  normalScale: number;
  mrTextureIndex: number;
  emissiveTextureIndex: number;
  extras?: Record<string, unknown>;
}

export interface ParsedGlbPrimitive {
  nodeIndex: number;
  nodeName: string;
  materialIndex: number;
  skinIndex: number;
  skinned: boolean;
  rigidMesh?: PackedMesh;
  skinnedMesh?: PackedSkinnedMesh;
  /** Optional linear RGBA4 per-vertex colors from glTF COLOR_0 (alpha=1 when VEC3). */
  colors?: Float32Array;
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
  extras?: Record<string, unknown>;
}

export interface ParsedGlbSkin {
  joints: number[];
  inverseBindMatrices: Float32Array[]; // per joint 16-float column-major
}

export interface ParsedGlbNode {
  name: string;
  parent: number;
  children: number[];
  hasMatrix: boolean;
  translation: [number, number, number];
  rotation: Quat;
  scale: [number, number, number];
  localMatrix: Float32Array;
  worldMatrix: Float32Array;
  extras?: Record<string, unknown>;
}

export interface ParsedGlbAsset {
  nodes: ParsedGlbNode[];
  materials: ParsedGlbMaterial[];
  images: Array<HTMLImageElement | null>;
  primitives: ParsedGlbPrimitive[];
  skins: ParsedGlbSkin[];
  clips: ParsedGlbClip[];
  extras?: Record<string, unknown>;
}

export interface ClipBlendEntry {
  clipIndex: number;
  timeSec: number;
  weight: number;
  loop?: boolean;
}

// ---- Zero-Dependency EXT_meshopt_compression Decoder ----

function meshoptDezig(v: number): number {
  return (v & 1) !== 0 ? ~(v >>> 1) : (v >>> 1);
}

function meshoptPushFifo(fifo: Uint32Array, n: number): void {
  for (let i = fifo.length - 1; i > 0; i -= 1) fifo[i] = fifo[i - 1]!;
  fifo[0] = n;
}

function decodeMeshoptAttributes(
  target: Uint8Array,
  elementCount: number,
  byteStride: number,
  source: Uint8Array,
  filter?: MeshoptBufferViewExt['filter'],
): void {
  const hdr = source[0] ?? 0;
  if (hdr !== 0xa0 && hdr !== 0xa1) {
    throw new Error(`Invalid EXT_meshopt_compression vertex header: 0x${hdr.toString(16)}`);
  }
  const version = hdr & 0x0f;
  const maxBlockElements = Math.min(((0x2000 / byteStride) | 0) & ~0x000f, 0x100);
  const deltas = new Uint8Array(maxBlockElements * byteStride);
  const tailSize = version === 0 ? byteStride : byteStride + (byteStride >>> 2);
  const tailDataOffs = source.length - tailSize;
  const tempData = source.slice(tailDataOffs, tailDataOffs + byteStride);
  const channels = version === 0 ? null : source.slice(tailDataOffs + byteStride, tailDataOffs + tailSize);

  let srcOffs = 1;
  const headerModes = [
    [0, 2, 4, 8], // v0
    [0, 1, 2, 4], // v1 control=0
    [1, 2, 4, 8], // v1 control=1
  ];

  for (let dstElemBase = 0; dstElemBase < elementCount; dstElemBase += maxBlockElements) {
    const attrBlockElementCount = Math.min(elementCount - dstElemBase, maxBlockElements);
    const groupCount = ((attrBlockElementCount + 0x0f) & ~0x0f) >>> 4;
    const headerByteCount = ((groupCount + 0x03) & ~0x03) >>> 2;

    const controlBitsOffs = srcOffs;
    srcOffs += version === 0 ? 0 : (byteStride >>> 2);
    deltas.fill(0);

    for (let byte = 0; byte < byteStride; byte += 1) {
      const deltaBase = byte * attrBlockElementCount;
      const controlMode = version === 0 ? 0 : ((source[controlBitsOffs + (byte >>> 2)]! >>> ((byte & 0x03) << 1)) & 0x03);
      if (controlMode === 2) continue;
      if (controlMode === 3) {
        deltas.set(source.subarray(srcOffs, srcOffs + attrBlockElementCount), deltaBase);
        srcOffs += attrBlockElementCount;
        continue;
      }

      const headerBitsOffs = srcOffs;
      srcOffs += headerByteCount;
      const modeTable = headerModes[version === 0 ? 0 : controlMode + 1]!;

      for (let group = 0; group < groupCount; group += 1) {
        const mode = (source[headerBitsOffs + (group >>> 2)]! >>> ((group & 0x03) << 1)) & 0x03;
        const modeBits = modeTable[mode]!;
        const deltaOffs = deltaBase + (group << 4);

        if (modeBits === 0) {
          // all 16 byte deltas are 0
        } else if (modeBits === 1) {
          const srcBase = srcOffs;
          srcOffs += 2;
          for (let m = 0; m < 16; m += 1) {
            let delta = (source[srcBase + (m >>> 3)]! >>> (m & 7)) & 0x01;
            if (delta === 1) delta = source[srcOffs++]!;
            deltas[deltaOffs + m] = delta;
          }
        } else if (modeBits === 2) {
          const srcBase = srcOffs;
          srcOffs += 4;
          for (let m = 0; m < 16; m += 1) {
            const shift = 6 - ((m & 3) << 1);
            let delta = (source[srcBase + (m >>> 2)]! >>> shift) & 0x03;
            if (delta === 3) delta = source[srcOffs++]!;
            deltas[deltaOffs + m] = delta;
          }
        } else if (modeBits === 4) {
          const srcBase = srcOffs;
          srcOffs += 8;
          for (let m = 0; m < 16; m += 1) {
            const shift = 4 - ((m & 1) << 2);
            let delta = (source[srcBase + (m >>> 1)]! >>> shift) & 0x0f;
            if (delta === 0x0f) delta = source[srcOffs++]!;
            deltas[deltaOffs + m] = delta;
          }
        } else {
          deltas.set(source.subarray(srcOffs, srcOffs + 16), deltaOffs);
          srcOffs += 16;
        }
      }
    }

    for (let elem = 0; elem < attrBlockElementCount; elem += 1) {
      const dstElem = dstElemBase + elem;
      for (let byteGroup = 0; byteGroup < byteStride; byteGroup += 4) {
        const chByte = channels ? channels[byteGroup >>> 2]! : 0;
        const channelMode = chByte & 0x03;

        if (channelMode === 0) {
          for (let byte = byteGroup; byte < byteGroup + 4; byte += 1) {
            const delta = meshoptDezig(deltas[byte * attrBlockElementCount + elem]!);
            const temp = (tempData[byte]! + delta) & 0xff;
            target[dstElem * byteStride + byte] = tempData[byte] = temp;
          }
        } else if (channelMode === 1) {
          for (let byte = byteGroup; byte < byteGroup + 4; byte += 2) {
            const dVal = deltas[byte * attrBlockElementCount + elem]! + (deltas[(byte + 1) * attrBlockElementCount + elem]! << 8);
            const delta = meshoptDezig(dVal);
            let temp = tempData[byte]! + (tempData[byte + 1]! << 8);
            temp = (temp + delta) & 0xffff;
            const dstOffs = dstElem * byteStride + byte;
            target[dstOffs] = tempData[byte] = temp & 0xff;
            target[dstOffs + 1] = tempData[byte + 1] = temp >>> 8;
          }
        } else if (channelMode === 2) {
          const byte = byteGroup;
          const delta =
            deltas[byte * attrBlockElementCount + elem]! +
            (deltas[(byte + 1) * attrBlockElementCount + elem]! << 8) +
            (deltas[(byte + 2) * attrBlockElementCount + elem]! << 16) +
            (deltas[(byte + 3) * attrBlockElementCount + elem]! << 24);
          let temp =
            tempData[byte]! +
            (tempData[byte + 1]! << 8) +
            (tempData[byte + 2]! << 16) +
            (tempData[byte + 3]! << 24);
          const rot = chByte >>> 4;
          temp = temp ^ ((delta >>> rot) | (delta << (32 - rot)));
          const dstOffs = dstElem * byteStride + byte;
          target[dstOffs] = tempData[byte] = temp & 0xff;
          target[dstOffs + 1] = tempData[byte + 1] = (temp >>> 8) & 0xff;
          target[dstOffs + 2] = tempData[byte + 2] = (temp >>> 16) & 0xff;
          target[dstOffs + 3] = tempData[byte + 3] = (temp >>> 24) & 0xff;
        } else {
          throw new Error(`Invalid EXT_meshopt_compression channel mode: ${channelMode}`);
        }
      }
    }
  }

  // Optional post-decode filters
  if (filter === 'OCTAHEDRAL') {
    const dst = byteStride === 4
      ? new Int8Array(target.buffer, target.byteOffset, elementCount * 4)
      : new Int16Array(target.buffer, target.byteOffset, elementCount * 4);
    const maxInt = byteStride === 4 ? 127 : 32767;
    for (let i = 0; i < elementCount * 4; i += 4) {
      const one = dst[i + 2] || 1;
      let x = dst[i]! / one;
      let y = dst[i + 1]! / one;
      const z = 1.0 - Math.abs(x) - Math.abs(y);
      const t = Math.max(-z, 0.0);
      x -= x >= 0 ? t : -t;
      y -= y >= 0 ? t : -t;
      const h = maxInt / (Math.hypot(x, y, z) || 1);
      dst[i] = Math.round(x * h);
      dst[i + 1] = Math.round(y * h);
      dst[i + 2] = Math.round(z * h);
    }
  } else if (filter === 'QUATERNION') {
    const dst = new Int16Array(target.buffer, target.byteOffset, elementCount * 4);
    for (let i = 0; i < elementCount * 4; i += 4) {
      const inputW = dst[i + 3]!;
      const maxComponent = inputW & 0x03;
      const s = Math.SQRT1_2 / ((inputW | 0x03) || 1);
      const x = dst[i]! * s;
      const y = dst[i + 1]! * s;
      const z = dst[i + 2]! * s;
      const w = Math.sqrt(Math.max(0.0, 1.0 - x * x - y * y - z * z));
      dst[i + ((maxComponent + 1) & 3)] = Math.round(x * 32767);
      dst[i + ((maxComponent + 2) & 3)] = Math.round(y * 32767);
      dst[i + ((maxComponent + 3) & 3)] = Math.round(z * 32767);
      dst[i + maxComponent] = Math.round(w * 32767);
    }
  } else if (filter === 'EXPONENTIAL') {
    const count32 = (byteStride * elementCount) >>> 2;
    const src = new Int32Array(target.buffer, target.byteOffset, count32);
    const dst = new Float32Array(target.buffer, target.byteOffset, count32);
    for (let i = 0; i < count32; i += 1) {
      const v = src[i]!;
      const exp = v >> 24;
      const mantissa = (v << 8) >> 8;
      dst[i] = (2.0 ** exp) * mantissa;
    }
  } else if (filter === 'COLOR') {
    const maxInt = (1 << (byteStride * 2)) - 1;
    const data = byteStride === 4
      ? new Uint8Array(target.buffer, target.byteOffset, elementCount * 4)
      : new Uint16Array(target.buffer, target.byteOffset, elementCount * 4);
    const dataSigned = byteStride === 4
      ? new Int8Array(target.buffer, target.byteOffset, elementCount * 4)
      : new Int16Array(target.buffer, target.byteOffset, elementCount * 4);
    for (let i = 0; i < elementCount * 4; i += 4) {
      const y = data[i]!;
      const co = dataSigned[i + 1]!;
      const cg = dataSigned[i + 2]!;
      const alphaInput = data[i + 3]!;
      const alphaBit = 31 - Math.clz32(alphaInput);
      const as = ((1 << (alphaBit + 1)) - 1) || 1;
      const r = y + co - cg;
      const g = y + cg;
      const b = y - co - cg;
      let a = alphaInput & (as >> 1);
      a = (a << 1) | (a & 1);
      const ss = maxInt / as;
      data[i] = Math.round(r * ss);
      data[i + 1] = Math.round(g * ss);
      data[i + 2] = Math.round(b * ss);
      data[i + 3] = Math.round(a * ss);
    }
  }
}

function decodeMeshoptTriangles(target: Uint8Array, count: number, byteStride: number, source: Uint8Array): void {
  if (source[0] !== 0xe1) throw new Error(`Invalid EXT_meshopt_compression triangles header: 0x${(source[0] ?? 0).toString(16)}`);
  const dst = byteStride === 2
    ? new Uint16Array(target.buffer, target.byteOffset, count)
    : new Uint32Array(target.buffer, target.byteOffset, count);
  const triCount = (count / 3) | 0;
  let codeOffs = 1;
  let dataOffs = codeOffs + triCount;
  const codeauxOffs = source.length - 16;

  const readLEB128 = (): number => {
    let n = 0;
    for (let shift = 0; ; shift += 7) {
      const b = source[dataOffs++]!;
      n |= (b & 0x7f) << shift;
      if (b < 0x80) return n;
    }
  };

  let next = 0;
  let last = 0;
  const edgefifo = new Uint32Array(32);
  const vertexfifo = new Uint32Array(16);
  const decodeIndex = (v: number): number => {
    last = (last + meshoptDezig(v)) >>> 0;
    return last;
  };

  let dstOffs = 0;
  for (let i = 0; i < triCount; i += 1) {
    const code = source[codeOffs++]!;
    const b0 = code >>> 4;
    const b1 = code & 0x0f;

    if (b0 < 0x0f) {
      const a = edgefifo[(b0 << 1)]!;
      const b = edgefifo[(b0 << 1) + 1]!;
      let c = 0;
      if (b1 === 0x00) {
        c = next++;
        meshoptPushFifo(vertexfifo, c);
      } else if (b1 < 0x0d) {
        c = vertexfifo[b1]!;
      } else if (b1 === 0x0d) {
        c = (--last) >>> 0;
        meshoptPushFifo(vertexfifo, c);
      } else if (b1 === 0x0e) {
        c = (++last) >>> 0;
        meshoptPushFifo(vertexfifo, c);
      } else {
        c = decodeIndex(readLEB128());
        meshoptPushFifo(vertexfifo, c);
      }
      meshoptPushFifo(edgefifo, b);
      meshoptPushFifo(edgefifo, c);
      meshoptPushFifo(edgefifo, c);
      meshoptPushFifo(edgefifo, a);
      dst[dstOffs++] = a;
      dst[dstOffs++] = b;
      dst[dstOffs++] = c;
    } else {
      let a = 0;
      let b = 0;
      let c = 0;
      if (b1 < 0x0e) {
        const e = source[codeauxOffs + b1]!;
        const z = e >>> 4;
        const w = e & 0x0f;
        a = next++;
        b = z === 0 ? next++ : vertexfifo[z - 1]!;
        c = w === 0 ? next++ : vertexfifo[w - 1]!;
        meshoptPushFifo(vertexfifo, a);
        if (z === 0) meshoptPushFifo(vertexfifo, b);
        if (w === 0) meshoptPushFifo(vertexfifo, c);
      } else {
        const e = source[dataOffs++]!;
        if (e === 0) next = 0;
        const z = e >>> 4;
        const w = e & 0x0f;
        a = b1 === 0x0e ? next++ : decodeIndex(readLEB128());
        b = z === 0 ? next++ : (z === 0x0f ? decodeIndex(readLEB128()) : vertexfifo[z - 1]!);
        c = w === 0 ? next++ : (w === 0x0f ? decodeIndex(readLEB128()) : vertexfifo[w - 1]!);
        meshoptPushFifo(vertexfifo, a);
        if (z === 0 || z === 0x0f) meshoptPushFifo(vertexfifo, b);
        if (w === 0 || w === 0x0f) meshoptPushFifo(vertexfifo, c);
      }
      meshoptPushFifo(edgefifo, a);
      meshoptPushFifo(edgefifo, b);
      meshoptPushFifo(edgefifo, b);
      meshoptPushFifo(edgefifo, c);
      meshoptPushFifo(edgefifo, c);
      meshoptPushFifo(edgefifo, a);
      dst[dstOffs++] = a;
      dst[dstOffs++] = b;
      dst[dstOffs++] = c;
    }
  }
}

function decodeMeshoptIndices(target: Uint8Array, count: number, byteStride: number, source: Uint8Array): void {
  if (source[0] !== 0xd1) throw new Error(`Invalid EXT_meshopt_compression indices header: 0x${(source[0] ?? 0).toString(16)}`);
  const dst = byteStride === 2
    ? new Uint16Array(target.buffer, target.byteOffset, count)
    : new Uint32Array(target.buffer, target.byteOffset, count);
  let dataOffs = 1;
  const last = new Uint32Array(2);
  for (let i = 0; i < count; i += 1) {
    let v = 0;
    for (let shift = 0; ; shift += 7) {
      const b = source[dataOffs++]!;
      v |= (b & 0x7f) << shift;
      if (b < 0x80) break;
    }
    const slot = v & 1;
    last[slot] = (last[slot]! + meshoptDezig(v >>> 1)) >>> 0;
    dst[i] = last[slot]!;
  }
}

function decodeMeshoptBufferView(bin: Uint8Array, ext: MeshoptBufferViewExt): Uint8Array {
  const srcOff = ext.byteOffset ?? 0;
  const source = bin.subarray(srcOff, srcOff + ext.byteLength);
  const target = new Uint8Array(ext.count * ext.byteStride);
  if (ext.mode === 'ATTRIBUTES') {
    decodeMeshoptAttributes(target, ext.count, ext.byteStride, source, ext.filter);
  } else if (ext.mode === 'TRIANGLES') {
    decodeMeshoptTriangles(target, ext.count, ext.byteStride, source);
  } else if (ext.mode === 'INDICES') {
    decodeMeshoptIndices(target, ext.count, ext.byteStride, source);
  } else {
    throw new Error(`Unsupported EXT_meshopt_compression mode: ${String(ext.mode)}`);
  }
  return target;
}

// ---- glTF 2.0 BufferView & Accessor Materialization ----

const TYPE_COMPS: Record<string, number> = { SCALAR: 1, VEC2: 2, VEC3: 3, VEC4: 4, MAT4: 16 };

function resolveBufferViews(json: GltfJson, bin: Uint8Array): Array<Uint8Array | null> {
  return (json.bufferViews ?? []).map((bv) => {
    const mo = bv.extensions?.EXT_meshopt_compression;
    if (mo) return decodeMeshoptBufferView(bin, mo);
    if (bv.buffer === 0) {
      const off = bv.byteOffset ?? 0;
      return bin.subarray(off, off + bv.byteLength);
    }
    return null;
  });
}

function readAccessor(json: GltfJson, views: Array<Uint8Array | null>, accIdx: number): Float32Array {
  const acc = json.accessors?.[accIdx];
  if (!acc || acc.bufferView === undefined) return new Float32Array(0);
  const bv = json.bufferViews?.[acc.bufferView];
  const viewBytes = views[acc.bufferView];
  if (!bv || !viewBytes) return new Float32Array(0);
  const comps = TYPE_COMPS[acc.type] ?? 1;
  const compBytes = acc.componentType === 5126 || acc.componentType === 5125 ? 4
    : acc.componentType === 5123 || acc.componentType === 5122 ? 2 : 1;
  const stride = bv.byteStride ?? (comps * compBytes);
  const base = acc.byteOffset ?? 0;
  const dv = new DataView(viewBytes.buffer, viewBytes.byteOffset, viewBytes.byteLength);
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

async function decodeBufferImage(viewBytes: Uint8Array, mime: string): Promise<HTMLImageElement | null> {
  if (typeof Image === 'undefined' || typeof URL === 'undefined' || typeof URL.createObjectURL !== 'function') {
    return null;
  }
  try {
    const copy = new Uint8Array(viewBytes.byteLength);
    copy.set(viewBytes);
    const blob = new Blob([copy], { type: mime || 'image/png' });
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

  const views = resolveBufferViews(json, bin);

  const nodes: ParsedGlbNode[] = (json.nodes ?? []).map((n) => ({
    name: n.name ?? '',
    parent: -1,
    children: [...(n.children ?? [])],
    hasMatrix: Array.isArray(n.matrix),
    translation: n.translation ? [...n.translation] : [0, 0, 0],
    rotation: n.rotation ? [...n.rotation] : [0, 0, 0, 1],
    scale: n.scale ? [...n.scale] : [1, 1, 1],
    localMatrix: n.matrix ? new Float32Array(n.matrix) : createMat4(),
    worldMatrix: createMat4(),
    extras: n.extras,
  }));
  nodes.forEach((n, idx) => {
    for (const c of n.children) if (nodes[c]) nodes[c]!.parent = idx;
    if (!n.hasMatrix) {
      setMat4Quat(
        n.localMatrix,
        n.translation[0], n.translation[1], n.translation[2],
        n.rotation[0], n.rotation[1], n.rotation[2], n.rotation[3],
        n.scale[0], n.scale[1], n.scale[2],
      );
    }
  });
  computeGlbWorldMatrices(nodes);

  // Decode embedded images (PNG / JPEG / WebP via EXT_texture_webp)
  const images = await Promise.all((json.images ?? []).map(async (im) => {
    if (im.bufferView !== undefined && views[im.bufferView]) {
      return decodeBufferImage(views[im.bufferView]!, im.mimeType ?? 'image/png');
    }
    return null;
  }));

  const resolveTexImage = (texIdx: number | undefined): number => {
    if (texIdx === undefined) return -1;
    const tex = json!.textures?.[texIdx];
    return tex?.source ?? tex?.extensions?.EXT_texture_webp?.source ?? -1;
  };

  const materials: ParsedGlbMaterial[] = (json.materials ?? []).map((m) => {
    const pbr = m.pbrMetallicRoughness;
    const bc = pbr?.baseColorFactor ?? [1, 1, 1, 1];
    const em = m.emissiveFactor ?? [0, 0, 0];
    const uvXform = pbr?.baseColorTexture?.extensions?.KHR_texture_transform;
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
      unlit: Boolean(m.extensions?.KHR_materials_unlit),
      uvOffset: uvXform?.offset ? [uvXform.offset[0], uvXform.offset[1]] : [0, 0],
      uvScale: uvXform?.scale ? [uvXform.scale[0], uvXform.scale[1]] : [1, 1],
      textureIndex: resolveTexImage(pbr?.baseColorTexture?.index),
      normalTextureIndex: resolveTexImage(m.normalTexture?.index),
      normalScale: m.normalTexture?.scale ?? 1,
      mrTextureIndex: resolveTexImage(pbr?.metallicRoughnessTexture?.index),
      emissiveTextureIndex: resolveTexImage(m.emissiveTexture?.index),
      extras: m.extras,
    };
  });

  const skins: ParsedGlbSkin[] = (json.skins ?? []).map((s) => {
    const ibmFlat = s.inverseBindMatrices !== undefined ? readAccessor(json!, views, s.inverseBindMatrices) : new Float32Array(0);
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
      const pos = prim.attributes.POSITION !== undefined ? readAccessor(json!, views, prim.attributes.POSITION) : new Float32Array(0);
      const vertCount = Math.floor(pos.length / 3);
      if (vertCount <= 0) continue;
      let norm = prim.attributes.NORMAL !== undefined ? readAccessor(json!, views, prim.attributes.NORMAL) : null;
      const uv = prim.attributes.TEXCOORD_0 !== undefined ? readAccessor(json!, views, prim.attributes.TEXCOORD_0) : null;
      let colors: Float32Array | undefined;
      if (prim.attributes.COLOR_0 !== undefined) {
        const colAcc = json!.accessors?.[prim.attributes.COLOR_0];
        const rawCol = readAccessor(json!, views, prim.attributes.COLOR_0);
        const colComps = colAcc ? (TYPE_COMPS[colAcc.type] ?? 3) : 3;
        if (rawCol.length >= vertCount * colComps) {
          colors = new Float32Array(vertCount * 4);
          if (colComps >= 4) {
            for (let i = 0; i < vertCount; i += 1) {
              const s = i * colComps;
              const d = i * 4;
              colors[d] = rawCol[s]!;
              colors[d + 1] = rawCol[s + 1]!;
              colors[d + 2] = rawCol[s + 2]!;
              colors[d + 3] = rawCol[s + 3]!;
            }
          } else {
            for (let i = 0; i < vertCount; i += 1) {
              const s = i * colComps;
              const d = i * 4;
              colors[d] = rawCol[s]!;
              colors[d + 1] = rawCol[s + 1]!;
              colors[d + 2] = rawCol[s + 2]!;
              colors[d + 3] = 1;
            }
          }
        }
      }
      const rawIdx = prim.indices !== undefined ? readAccessor(json!, views, prim.indices) : null;
      const useU32 = vertCount > 65535;
      const indices: Uint16Array | Uint32Array = useU32
        ? (rawIdx ? Uint32Array.from(rawIdx, (x) => x >>> 0) : Uint32Array.from({ length: vertCount }, (_, i) => i))
        : (rawIdx ? Uint16Array.from(rawIdx, (x) => x & 0xffff) : Uint16Array.from({ length: vertCount }, (_, i) => i));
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
        const joints = readAccessor(json!, views, prim.attributes.JOINTS_0!);
        const weights = readAccessor(json!, views, prim.attributes.WEIGHTS_0!);
        const buf = new ArrayBuffer(vertCount * 40);
        const f32 = new Float32Array(buf);
        const u8 = new Uint8Array(buf);
        for (let i = 0; i < vertCount; i += 1) {
          const fo = i * 10;
          f32[fo] = pos[i * 3]!; f32[fo + 1] = pos[i * 3 + 1]!; f32[fo + 2] = pos[i * 3 + 2]!;
          f32[fo + 3] = norm[i * 3]!; f32[fo + 4] = norm[i * 3 + 1]!; f32[fo + 5] = norm[i * 3 + 2]!;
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
          skinnedMesh: { verts: u8, indices, vertCount, indexCount: indices.length, ...(colors ? { colors } : {}) },
          ...(colors ? { colors } : {}),
          worldMatrix: new Float32Array(nodes[nodeIndex]!.worldMatrix),
        });
      } else {
        const verts = new Float32Array(vertCount * 8);
        for (let i = 0; i < vertCount; i += 1) {
          const o = i * 8;
          verts[o] = pos[i * 3]!; verts[o + 1] = pos[i * 3 + 1]!; verts[o + 2] = pos[i * 3 + 2]!;
          verts[o + 3] = norm[i * 3]!; verts[o + 4] = norm[i * 3 + 1]!; verts[o + 5] = norm[i * 3 + 2]!;
          verts[o + 6] = uv ? uv[i * 2]! : 0; verts[o + 7] = uv ? uv[i * 2 + 1]! : 0;
        }
        primitives.push({
          nodeIndex, nodeName: n.name ?? '', materialIndex: prim.material ?? -1, skinIndex: -1, skinned: false,
          rigidMesh: { verts, indices, vertCount, indexCount: indices.length, ...(colors ? { colors } : {}) },
          ...(colors ? { colors } : {}),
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
      const times = readAccessor(json!, views, sampler.input);
      const values = readAccessor(json!, views, sampler.output);
      if (times.length > 0) duration = Math.max(duration, times[times.length - 1]!);
      tracks.push({
        nodeIndex: ch.target.node,
        path: ch.target.path,
        interpolation: sampler.interpolation ?? 'LINEAR',
        times,
        values,
      });
    }
    return { name: anim.name ?? '', duration, tracks, extras: anim.extras };
  });

  return { nodes, materials, images, primitives, skins, clips, extras: json.extras ?? json.asset?.extras };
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

function sampleTrackAt(
  tr: ParsedGlbClip['tracks'][number],
  t: number,
  out: [number, number, number, number],
): void {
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
    const q = alpha <= 0 ? qa : quatSlerp(qa, qb, alpha);
    out[0] = q[0]; out[1] = q[1]; out[2] = q[2]; out[3] = q[3];
  } else {
    out[0] = tr.values[o0]! + (tr.values[o1]! - tr.values[o0]!) * alpha;
    out[1] = tr.values[o0 + 1]! + (tr.values[o1 + 1]! - tr.values[o0 + 1]!) * alpha;
    out[2] = tr.values[o0 + 2]! + (tr.values[o1 + 2]! - tr.values[o0 + 2]!) * alpha;
    out[3] = 0;
  }
}

/** Evaluates single or blended glTF animation clips into a 16-float-per-bone palette for `ue59s_set_skin_palette`. */
export class GlbSkeletonAnimator {
  readonly asset: ParsedGlbAsset;
  readonly skinIndex: number;
  readonly nodes: ParsedGlbNode[];
  readonly paletteBuf: Float32Array;
  private readonly tmpMat = createMat4();
  private readonly tmpVal: [number, number, number, number] = [0, 0, 0, 1];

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

  resetBindPose(): void {
    for (let i = 0; i < this.nodes.length; i += 1) {
      const src = this.asset.nodes[i]!;
      const dst = this.nodes[i]!;
      dst.hasMatrix = src.hasMatrix;
      dst.translation[0] = src.translation[0]; dst.translation[1] = src.translation[1]; dst.translation[2] = src.translation[2];
      dst.rotation[0] = src.rotation[0]; dst.rotation[1] = src.rotation[1]; dst.rotation[2] = src.rotation[2]; dst.rotation[3] = src.rotation[3];
      dst.scale[0] = src.scale[0]; dst.scale[1] = src.scale[1]; dst.scale[2] = src.scale[2];
      dst.localMatrix.set(src.localMatrix);
    }
  }

  sampleClip(clipIndex: number, timeSec: number, loop = true): void {
    const clip = this.asset.clips[clipIndex];
    if (!clip || clip.duration <= 0) return;
    const t = loop ? ((timeSec % clip.duration) + clip.duration) % clip.duration : Math.max(0, Math.min(clip.duration, timeSec));
    for (const tr of clip.tracks) {
      const node = this.nodes[tr.nodeIndex];
      if (!node || tr.times.length === 0) continue;
      node.hasMatrix = false;
      sampleTrackAt(tr, t, this.tmpVal);
      if (tr.path === 'rotation') {
        node.rotation = [this.tmpVal[0], this.tmpVal[1], this.tmpVal[2], this.tmpVal[3]];
      } else if (tr.path === 'translation') {
        node.translation[0] = this.tmpVal[0]; node.translation[1] = this.tmpVal[1]; node.translation[2] = this.tmpVal[2];
      } else {
        node.scale[0] = this.tmpVal[0]; node.scale[1] = this.tmpVal[1]; node.scale[2] = this.tmpVal[2];
      }
    }
    this.bakeSkinMatrices();
  }

  /** Smoothly blends multiple weighted animation clips (e.g. Idle + Run + Jump) in bind-pose space. */
  sampleBlendedClips(entries: ReadonlyArray<ClipBlendEntry>): void {
    const nNodes = this.nodes.length;
    const tAcc = new Float32Array(nNodes * 3);
    const tW = new Float32Array(nNodes);
    const sAcc = new Float32Array(nNodes * 3);
    const sW = new Float32Array(nNodes);
    const rAcc = new Float32Array(nNodes * 4);
    const rW = new Float32Array(nNodes);

    for (const entry of entries) {
      const w = entry.weight;
      if (w <= 1e-5) continue;
      const clip = this.asset.clips[entry.clipIndex];
      if (!clip || clip.duration <= 0) continue;
      const loop = entry.loop ?? true;
      const t = loop ? ((entry.timeSec % clip.duration) + clip.duration) % clip.duration : Math.max(0, Math.min(clip.duration, entry.timeSec));
      for (const tr of clip.tracks) {
        const idx = tr.nodeIndex;
        if (idx < 0 || idx >= nNodes || tr.times.length === 0) continue;
        sampleTrackAt(tr, t, this.tmpVal);
        if (tr.path === 'translation') {
          const o = idx * 3;
          tAcc[o] = tAcc[o]! + this.tmpVal[0] * w;
          tAcc[o + 1] = tAcc[o + 1]! + this.tmpVal[1] * w;
          tAcc[o + 2] = tAcc[o + 2]! + this.tmpVal[2] * w;
          tW[idx] = tW[idx]! + w;
        } else if (tr.path === 'scale') {
          const o = idx * 3;
          sAcc[o] = sAcc[o]! + this.tmpVal[0] * w;
          sAcc[o + 1] = sAcc[o + 1]! + this.tmpVal[1] * w;
          sAcc[o + 2] = sAcc[o + 2]! + this.tmpVal[2] * w;
          sW[idx] = sW[idx]! + w;
        } else {
          const o = idx * 4;
          let qx = this.tmpVal[0], qy = this.tmpVal[1], qz = this.tmpVal[2], qw = this.tmpVal[3];
          if (rW[idx]! > 0) {
            const dot = rAcc[o]! * qx + rAcc[o + 1]! * qy + rAcc[o + 2]! * qz + rAcc[o + 3]! * qw;
            if (dot < 0) { qx = -qx; qy = -qy; qz = -qz; qw = -qw; }
          }
          rAcc[o] = rAcc[o]! + qx * w;
          rAcc[o + 1] = rAcc[o + 1]! + qy * w;
          rAcc[o + 2] = rAcc[o + 2]! + qz * w;
          rAcc[o + 3] = rAcc[o + 3]! + qw * w;
          rW[idx] = rW[idx]! + w;
        }
      }
    }

    for (let i = 0; i < nNodes; i += 1) {
      const node = this.nodes[i]!;
      const tw = tW[i]!;
      if (tw > 0) {
        node.hasMatrix = false;
        const inv = 1 / tw;
        node.translation[0] = tAcc[i * 3]! * inv;
        node.translation[1] = tAcc[i * 3 + 1]! * inv;
        node.translation[2] = tAcc[i * 3 + 2]! * inv;
      }
      const sw = sW[i]!;
      if (sw > 0) {
        node.hasMatrix = false;
        const inv = 1 / sw;
        node.scale[0] = sAcc[i * 3]! * inv;
        node.scale[1] = sAcc[i * 3 + 1]! * inv;
        node.scale[2] = sAcc[i * 3 + 2]! * inv;
      }
      if (rW[i]! > 0) {
        node.hasMatrix = false;
        const o = i * 4;
        const qx = rAcc[o]!, qy = rAcc[o + 1]!, qz = rAcc[o + 2]!, qw = rAcc[o + 3]!;
        const inv = 1 / (Math.hypot(qx, qy, qz, qw) || 1);
        node.rotation = [qx * inv, qy * inv, qz * inv, qw * inv];
      }
    }
    this.bakeSkinMatrices();
  }

  bakeSkinMatrices(): number {
    for (const n of this.nodes) {
      if (!n.hasMatrix) {
        setMat4Quat(
          n.localMatrix,
          n.translation[0], n.translation[1], n.translation[2],
          n.rotation[0], n.rotation[1], n.rotation[2], n.rotation[3],
          n.scale[0], n.scale[1], n.scale[2],
        );
      }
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
