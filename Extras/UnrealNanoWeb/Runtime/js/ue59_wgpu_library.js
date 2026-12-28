// Copyright Call Me Sensei / Unreal Engine Fork Contributors.
// Unreal Engine components governed by LICENSE.txt.
//
// Minimal Closure-safe Emscripten JS WebGPU Driver for UE 5.9 Tier 1 Scene Core (`ue59_scene_core.wasm`).
// - Async adapter/device negotiation runs automatically inside Module preRun (via addRunDependency),
//   so `await CreateUE59Scene(...)` resolves with WebGPU ready (or cleanly declined for WebGL2 fallback).
// - Zero `emdawnwebgpu` dependency, zero `eval` / `new Function` (100% strict CSP compliant).
// - Cached GPURenderPipelines, cached GPUBindGroups (zero steady-state per-frame GC),
//   4x MSAA color/depth, GPU mipmap blit generator, zero-copy DOM/video uploads, and single-batch frame uploads.

mergeInto(LibraryManager.library, {
  $UE59W__deps: ['$addOnPreRun', '$addRunDependency', '$removeRunDependency', '$UTF8ToString'],
  $UE59W__postset: 'UE59W.hookPreRun();',
  $UE59W: {
    pref: 'auto',
    adapter: null,
    device: null,
    format: 'bgra8unorm',
    minAlign: 256,
    maxTexDim: 8192,
    mainSamples: 4,
    lost: false,
    disposing: false,
    shadersValidated: false,
    canvas: null,
    ctx: null,
    w: 1,
    h: 1,
    shadowRes: 1024,
    featMask: 0,
    samplers: null,
    shadowSampler: null,
    dummyTex: null,
    dummyView: null,
    dummyVColorBuf: null,
    vfxQuadBuf: null,
    bgls: null,
    pls: null,
    mods: null,
    mipMod: null,
    mipPipe: null,
    pipes: null,
    bgFrame: null,
    bgFrameRefl: null,
    bgSky: null,
    bgVfx: null,
    bgSkin: null,
    bgMatCache: null,
    bgShadowCache: null,
    bgBdCache: null,
    bgPostCache: null,
    msaaColorTex: null,
    msaaColorView: null,
    msaaDepthTex: null,
    msaaDepthView: null,
    sceneColorTex: null,
    sceneColorView: null,
    bloomTex: null,
    bloomView: null,
    shadowTex: null,
    shadowView: null,
    reflColorTex: null,
    reflColorView: null,
    reflDepthTex: null,
    reflDepthView: null,
    uniformBuf: null,
    uniformCap: 0,
    uniformGen: 0,
    instMatBuf: null,
    instMatCap: 0,
    instColBuf: null,
    instColCap: 0,
    vfxInstBuf: null,
    vfxInstCap: 0,
    bufs: null,
    nextBufId: 1,
    texs: null,
    nextTexId: 1,
    scratchCanvas: null,
    scratchCtx: null,
    encoder: null,
    pass: null,
    swapView: null,

    destroyDevice: function () {
      var W = UE59W;
      W.disposing = true;
      var dev = W.device;
      W.device = null;
      W.adapter = null;
      W.lost = true;
      W.mods = null;
      W.shadersValidated = false;
      if (dev) {
        try { dev['destroy'](); } catch (_) {}
      }
    },

    validateAsync: async function () {
      var W = UE59W;
      if (!W.device || W.lost) return false;
      if (W.shadersValidated) return true;
      var dev = W.device;
      var ok = false;
      var scopes = 0;
      var withTimeout = function (p, ms) {
        return new Promise(function (resolve, reject) {
          var settled = false;
          var timer = setTimeout(function () {
            if (!settled) { settled = true; reject(new Error('WebGPU validation timeout')); }
          }, ms);
          Promise.resolve(p).then(function (v) {
            if (!settled) { settled = true; clearTimeout(timer); resolve(v); }
          }, function (e) {
            if (!settled) { settled = true; clearTimeout(timer); reject(e); }
          });
        });
      };
      try {
        if (typeof dev['pushErrorScope'] === 'function') {
          dev['pushErrorScope']('validation'); scopes++;
          dev['pushErrorScope']('internal'); scopes++;
          dev['pushErrorScope']('out-of-memory'); scopes++;
        }
        if (typeof Module['_ue59s_wgpu_prepare_shaders'] === 'function') {
          if (!Module['_ue59s_wgpu_prepare_shaders']()) {
            throw new Error('WGSL shader upload failed');
          }
        }
        var fm = (typeof Module['_ue59s_get_feature_mask'] === 'function') ? (Module['_ue59s_get_feature_mask']() | 0) : 0;
        var mFmt = (fm & 2) ? 'rgba16float' : W.format;
        // Probe 1x1 core render attachments inside validation/internal/OOM scopes before touching the user's canvas
        var probeDepth = dev['createTexture']({
          'size': [1, 1, 1],
          'sampleCount': 4,
          'format': 'depth24plus',
          'usage': 0x10
        });
        try { probeDepth['destroy'](); } catch (_) {}
        if (fm & 2) {
          var probeHdr = dev['createTexture']({
            'size': [1, 1, 1],
            'sampleCount': 4,
            'format': 'rgba16float',
            'usage': 0x10
          });
          try { probeHdr['destroy'](); } catch (_) {}
        }
        var mipMod = W.mipMod || dev['createShaderModule']({ 'code': W.mipWgsl() });
        W.mipMod = mipMod;
        var mods = W.mods ? [
          W.mods.sky, W.mods.backdrop, W.mods.scene, W.mods.sceneSkin,
          W.mods.shadow, W.mods.shadowSkin, W.mods.vfx,
          W.mods.bloomDown, W.mods.bloomUp, W.mods.comp, mipMod
        ] : [mipMod];
        await withTimeout((async function () {
          for (var i = 0; i < mods.length; ++i) {
            var m = mods[i];
            if (!m || typeof m['getCompilationInfo'] !== 'function') continue;
            var info = await m['getCompilationInfo']();
            var msgs = info && info['messages'];
            if (msgs) {
              for (var j = 0; j < msgs.length; ++j) {
                if (msgs[j] && msgs[j]['type'] === 'error') {
                  throw new Error(msgs[j]['message'] || 'WGSL compile error');
                }
              }
            }
          }
          // Pre-validate real pipeline compilation (catches backend MSL/SPIR-V/DXIL GPUInternalError before locking <canvas>)
          var mkPipe = function (desc) {
            return (typeof dev['createRenderPipelineAsync'] === 'function')
              ? dev['createRenderPipelineAsync'](desc)
              : Promise.resolve(dev['createRenderPipeline'](desc));
          };
          var pipes = [];
          var dsMain = { 'format': 'depth24plus', 'depthWriteEnabled': true, 'depthCompare': 'less-equal' };
          var dsNoW = { 'format': 'depth24plus', 'depthWriteEnabled': false, 'depthCompare': 'always' };
          var ms4 = { 'count': 4 };
          pipes.push(mkPipe({
            'layout': 'auto',
            'vertex': { 'module': mipMod, 'entryPoint': 'vs_main' },
            'fragment': { 'module': mipMod, 'entryPoint': 'fs_main', 'targets': [{ 'format': 'rgba8unorm' }] },
            'primitive': { 'topology': 'triangle-list', 'cullMode': 'none' }
          }));
          if (W.mods && W.mods.sky) {
            pipes.push(mkPipe({
              'layout': 'auto',
              'vertex': { 'module': W.mods.sky, 'entryPoint': 'vs_main' },
              'fragment': { 'module': W.mods.sky, 'entryPoint': 'fs_main', 'targets': [{ 'format': mFmt }] },
              'primitive': { 'topology': 'triangle-list', 'cullMode': 'none' },
              'depthStencil': dsNoW,
              'multisample': ms4
            }));
          }
          if (W.mods && W.mods.backdrop) {
            pipes.push(mkPipe({
              'layout': 'auto',
              'vertex': {
                'module': W.mods.backdrop,
                'entryPoint': 'vs_main',
                'buffers': [{
                  'arrayStride': 32, 'stepMode': 'vertex',
                  'attributes': [
                    { 'shaderLocation': 0, 'offset': 0, 'format': 'float32x3' },
                    { 'shaderLocation': 2, 'offset': 24, 'format': 'float32x2' }
                  ]
                }]
              },
              'fragment': { 'module': W.mods.backdrop, 'entryPoint': 'fs_main', 'targets': [{ 'format': mFmt }] },
              'primitive': { 'topology': 'triangle-list', 'cullMode': 'none' },
              'depthStencil': dsNoW,
              'multisample': ms4
            }));
          }
          if (W.mods && W.mods.scene) {
            pipes.push(mkPipe({
              'layout': 'auto',
              'vertex': { 'module': W.mods.scene, 'entryPoint': 'vs_main', 'buffers': W.sceneVBufs(false, false, false) },
              'fragment': { 'module': W.mods.scene, 'entryPoint': 'fs_main', 'targets': [{ 'format': mFmt }] },
              'primitive': { 'topology': 'triangle-list', 'cullMode': 'back' },
              'depthStencil': dsMain,
              'multisample': ms4
            }));
          }
          if (W.mods && W.mods.sceneSkin) {
            pipes.push(mkPipe({
              'layout': 'auto',
              'vertex': { 'module': W.mods.sceneSkin, 'entryPoint': 'vs_main', 'buffers': W.sceneVBufs(true, true, false) },
              'fragment': { 'module': W.mods.sceneSkin, 'entryPoint': 'fs_main', 'targets': [{ 'format': mFmt }] },
              'primitive': { 'topology': 'triangle-list', 'cullMode': 'back' },
              'depthStencil': dsMain,
              'multisample': ms4
            }));
          }
          if (W.mods && W.mods.shadow) {
            pipes.push(mkPipe({
              'layout': 'auto',
              'vertex': { 'module': W.mods.shadow, 'entryPoint': 'vs_main', 'buffers': W.shadowVBufs(false, false) },
              'fragment': { 'module': W.mods.shadow, 'entryPoint': 'fs_main', 'targets': [] },
              'primitive': { 'topology': 'triangle-list', 'cullMode': 'back' },
              'depthStencil': { 'format': 'depth32float', 'depthWriteEnabled': true, 'depthCompare': 'less-equal' }
            }));
          }
          if (W.mods && W.mods.shadowSkin) {
            pipes.push(mkPipe({
              'layout': 'auto',
              'vertex': { 'module': W.mods.shadowSkin, 'entryPoint': 'vs_main', 'buffers': W.shadowVBufs(true, true) },
              'fragment': { 'module': W.mods.shadowSkin, 'entryPoint': 'fs_main', 'targets': [] },
              'primitive': { 'topology': 'triangle-list', 'cullMode': 'back' },
              'depthStencil': { 'format': 'depth32float', 'depthWriteEnabled': true, 'depthCompare': 'less-equal' }
            }));
          }
          if (W.mods && W.mods.vfx) {
            pipes.push(mkPipe({
              'layout': 'auto',
              'vertex': {
                'module': W.mods.vfx,
                'entryPoint': 'vs_main',
                'buffers': [
                  { 'arrayStride': 8, 'stepMode': 'vertex', 'attributes': [{ 'shaderLocation': 0, 'offset': 0, 'format': 'float32x2' }] },
                  {
                    'arrayStride': 40, 'stepMode': 'instance',
                    'attributes': [
                      { 'shaderLocation': 1, 'offset': 0,  'format': 'float32x3' },
                      { 'shaderLocation': 2, 'offset': 12, 'format': 'float32x3' },
                      { 'shaderLocation': 3, 'offset': 24, 'format': 'float32x4' }
                    ]
                  }
                ]
              },
              'fragment': { 'module': W.mods.vfx, 'entryPoint': 'fs_main', 'targets': [{ 'format': mFmt }] },
              'primitive': { 'topology': 'triangle-strip', 'cullMode': 'none' },
              'depthStencil': { 'format': 'depth24plus', 'depthWriteEnabled': false, 'depthCompare': 'less-equal' },
              'multisample': ms4
            }));
          }
          if (W.mods && W.mods.bloomDown) {
            pipes.push(mkPipe({
              'layout': 'auto',
              'vertex': { 'module': W.mods.bloomDown, 'entryPoint': 'vs_main' },
              'fragment': { 'module': W.mods.bloomDown, 'entryPoint': 'fs_main', 'targets': [{ 'format': 'rgba16float' }] },
              'primitive': { 'topology': 'triangle-list', 'cullMode': 'none' }
            }));
          }
          if (W.mods && W.mods.bloomUp) {
            pipes.push(mkPipe({
              'layout': 'auto',
              'vertex': { 'module': W.mods.bloomUp, 'entryPoint': 'vs_main' },
              'fragment': { 'module': W.mods.bloomUp, 'entryPoint': 'fs_main', 'targets': [{ 'format': 'rgba16float' }] },
              'primitive': { 'topology': 'triangle-list', 'cullMode': 'none' }
            }));
          }
          if (W.mods && W.mods.comp) {
            pipes.push(mkPipe({
              'layout': 'auto',
              'vertex': { 'module': W.mods.comp, 'entryPoint': 'vs_main' },
              'fragment': { 'module': W.mods.comp, 'entryPoint': 'fs_main', 'targets': [{ 'format': W.format }] },
              'primitive': { 'topology': 'triangle-list', 'cullMode': 'none' }
            }));
          }
          await Promise.all(pipes);
        })(), 6000);
        var firstErr = null;
        while (scopes > 0) {
          scopes--;
          var err = await withTimeout(dev['popErrorScope'](), 2000);
          if (err && !firstErr) firstErr = err;
        }
        if (firstErr) throw new Error(firstErr['message'] || String(firstErr));
        if (!W.lost && W.device === dev) {
          W.shadersValidated = true;
          ok = true;
        }
      } catch (e) {
        while (scopes > 0) {
          scopes--;
          try { dev['popErrorScope']().then(null, function () {}); } catch (_) {}
        }
        console.error('[UE59Scene WebGPU] Validation failed; falling back to WebGL2:', (e && e['message']) || e);
        W.destroyDevice();
      }
      return ok;
    },

    mipWgsl: function () {
      return (
        'struct VOut { @builtin(position) pos: vec4f, @location(0) uv: vec2f };\n' +
        '@vertex fn vs_main(@builtin(vertex_index) vi: u32) -> VOut {\n' +
        '  var p = vec2f(-1.0, -1.0);\n' +
        '  if (vi == 1u) { p = vec2f(3.0, -1.0); }\n' +
        '  else if (vi == 2u) { p = vec2f(-1.0, 3.0); }\n' +
        '  var o: VOut;\n' +
        '  o.pos = vec4f(p, 0.0, 1.0);\n' +
        '  o.uv = vec2f(p.x * 0.5 + 0.5, 0.5 - p.y * 0.5);\n' +
        '  return o;\n' +
        '}\n' +
        '@group(0) @binding(0) var u_tex: texture_2d<f32>;\n' +
        '@group(0) @binding(1) var u_samp: sampler;\n' +
        '@fragment fn fs_main(i: VOut) -> @location(0) vec4f {\n' +
        '  return textureSample(u_tex, u_samp, i.uv);\n' +
        '}\n'
      );
    },

    sceneVBufs: function (skinned, stride40, hasVColor) {
      var vAttrs = [
        { 'shaderLocation': 0, 'offset': 0,  'format': 'float32x3' },
        { 'shaderLocation': 1, 'offset': 12, 'format': 'float32x3' },
        { 'shaderLocation': 2, 'offset': 24, 'format': 'float32x2' }
      ];
      if (skinned) {
        vAttrs.push({ 'shaderLocation': 8, 'offset': 32, 'format': 'uint8x4' });
        vAttrs.push({ 'shaderLocation': 9, 'offset': 36, 'format': 'unorm8x4' });
      }
      return [
        { 'arrayStride': (skinned || stride40) ? 40 : 32, 'stepMode': 'vertex', 'attributes': vAttrs },
        {
          'arrayStride': 64,
          'stepMode': 'instance',
          'attributes': [
            { 'shaderLocation': 3, 'offset': 0,  'format': 'float32x4' },
            { 'shaderLocation': 4, 'offset': 16, 'format': 'float32x4' },
            { 'shaderLocation': 5, 'offset': 32, 'format': 'float32x4' },
            { 'shaderLocation': 6, 'offset': 48, 'format': 'float32x4' }
          ]
        },
        {
          'arrayStride': 16,
          'stepMode': 'instance',
          'attributes': [{ 'shaderLocation': 7, 'offset': 0, 'format': 'float32x4' }]
        },
        {
          'arrayStride': hasVColor ? 16 : 0,
          'stepMode': hasVColor ? 'vertex' : 'instance',
          'attributes': [{ 'shaderLocation': 10, 'offset': 0, 'format': 'float32x4' }]
        }
      ];
    },

    shadowVBufs: function (skinned, stride40) {
      var vAttrs = [
        { 'shaderLocation': 0, 'offset': 0,  'format': 'float32x3' },
        { 'shaderLocation': 2, 'offset': 24, 'format': 'float32x2' }
      ];
      if (skinned) {
        vAttrs.push({ 'shaderLocation': 8, 'offset': 32, 'format': 'uint8x4' });
        vAttrs.push({ 'shaderLocation': 9, 'offset': 36, 'format': 'unorm8x4' });
      }
      return [
        { 'arrayStride': (skinned || stride40) ? 40 : 32, 'stepMode': 'vertex', 'attributes': vAttrs },
        {
          'arrayStride': 64,
          'stepMode': 'instance',
          'attributes': [
            { 'shaderLocation': 3, 'offset': 0,  'format': 'float32x4' },
            { 'shaderLocation': 4, 'offset': 16, 'format': 'float32x4' },
            { 'shaderLocation': 5, 'offset': 32, 'format': 'float32x4' },
            { 'shaderLocation': 6, 'offset': 48, 'format': 'float32x4' }
          ]
        }
      ];
    },

    hookPreRun: function () {
      var W = UE59W;
      Module['_ue59ValidateWgpu'] = function () { return W.validateAsync(); };
      Module['_ue59DestroyDevice'] = function () { W.destroyDevice(); };
      addOnPreRun(function () {
        var rawPref = Module['renderer'];
        var pref = (rawPref && String(rawPref).toLowerCase() !== 'auto') ? rawPref : (globalThis['__ue59ForceRenderer'] || '');
        if (!pref && typeof location !== 'undefined' && location['search']) {
          var m = /[?&](?:ue59_renderer|renderer)=(webgpu|webgl2|auto)\b/i.exec(location['search']);
          if (m) pref = m[1];
        }
        pref = String(pref || 'auto').toLowerCase();
        W.pref = pref;
        if (pref === 'webgl2') return;
        var gpu = (typeof navigator !== 'undefined') ? navigator['gpu'] : null;
        if (!gpu || typeof gpu['requestAdapter'] !== 'function') return;

        var withTimeout = function (p, ms, onLate) {
          return new Promise(function (resolve, reject) {
            var settled = false;
            var timer = setTimeout(function () {
              if (!settled) { settled = true; reject(new Error('WebGPU init timeout')); }
            }, ms);
            Promise.resolve(p).then(function (v) {
              if (!settled) { settled = true; clearTimeout(timer); resolve(v); }
              else if (onLate && v) { onLate(v); }
            }, function (e) {
              if (!settled) { settled = true; clearTimeout(timer); reject(e); }
            });
          });
        };

        addRunDependency('ue59_wgpu');
        (async function () {
          try {
            var adapter = await withTimeout(gpu['requestAdapter']({ 'powerPreference': 'high-performance' }), 4000);
            if (!adapter) adapter = await withTimeout(gpu['requestAdapter'](), 4000);
            if (!adapter) return;
            var isFallback = !!(adapter['isFallbackAdapter'] || (adapter['info'] && adapter['info']['isFallbackAdapter']));
            if (pref === 'auto' && isFallback) return;
            var aLim = adapter['limits'];
            var devDesc = undefined;
            if (aLim && aLim['maxTextureDimension2D'] > 8192) {
              devDesc = { 'requiredLimits': { 'maxTextureDimension2D': Math.min(16384, aLim['maxTextureDimension2D']) } };
            }
            var device = await withTimeout(
              devDesc ? adapter['requestDevice'](devDesc) : adapter['requestDevice'](),
              4000,
              function (lateDev) { try { lateDev['destroy'](); } catch (_) {} }
            );
            if (!device) return;
            var fmt = (typeof gpu['getPreferredCanvasFormat'] === 'function')
              ? gpu['getPreferredCanvasFormat']() : 'bgra8unorm';
            if (typeof document !== 'undefined' && typeof document.createElement === 'function') {
              var tc = document.createElement('canvas');
              tc.width = 1;
              tc.height = 1;
              var tctx = tc.getContext('webgpu');
              if (!tctx) {
                try { device['destroy'](); } catch (_) {}
                return;
              }
              try {
                tctx['configure']({
                  'device': device,
                  'format': fmt,
                  'alphaMode': 'premultiplied',
                  'usage': 0x10 /* RENDER_ATTACHMENT */
                });
                if (typeof tctx['unconfigure'] === 'function') tctx['unconfigure']();
              } catch (_) {
                try { device['destroy'](); } catch (__) {}
                return;
              }
            }
            var lim = device['limits'];
            W.adapter = adapter;
            W.device = device;
            W.format = fmt;
            W.lost = false;
            W.disposing = false;
            W.shadersValidated = false;
            W.minAlign = Math.max(256, (lim && lim['minUniformBufferOffsetAlignment']) || 256);
            W.maxTexDim = (lim && lim['maxTextureDimension2D']) || 8192;
            if (typeof device['addEventListener'] === 'function') {
              device['addEventListener']('uncapturederror', function (ev) {
                var err = ev && ev['error'];
                console.error('[UE59Scene WebGPU]', (err && err['message']) || err || ev);
              });
            }
            if (device['lost'] && typeof device['lost'].then === 'function') {
              device['lost'].then(function (info) {
                W.lost = true;
                if (W.disposing) return;
                var detail = {
                  'reason': (info && info['reason']) || 'unknown',
                  'message': (info && info['message']) || '',
                  'backend': 'webgpu'
                };
                if (typeof CustomEvent === 'function') {
                  try {
                    if (W.canvas && typeof W.canvas.dispatchEvent === 'function') {
                      W.canvas.dispatchEvent(new CustomEvent('ue59contextlost', { 'detail': detail }));
                    }
                  } catch (_) {}
                  try {
                    if (typeof window !== 'undefined' && typeof window.dispatchEvent === 'function') {
                      window.dispatchEvent(new CustomEvent('ue59contextlost', { 'detail': detail }));
                    }
                  } catch (_) {}
                }
              });
            }
          } catch (_) {
            W.device = null;
            W.adapter = null;
          } finally {
            removeRunDependency('ue59_wgpu');
          }
        })();
      });
    },

    mainFormat: function () {
      return (UE59W.featMask & 2) ? 'rgba16float' : UE59W.format;
    },

    disposeResources: function (contextLost) {
      var W = UE59W;
      var kill = function (o) { if (o) { try { o['destroy'](); } catch (_) {} } };
      W.destroyTargets();
      kill(W.shadowTex); W.shadowTex = null; W.shadowView = null;
      kill(W.dummyTex); W.dummyTex = null; W.dummyView = null;
      kill(W.dummyVColorBuf); W.dummyVColorBuf = null;
      kill(W.vfxQuadBuf); W.vfxQuadBuf = null;
      kill(W.uniformBuf); W.uniformBuf = null; W.uniformCap = 0;
      kill(W.instMatBuf); W.instMatBuf = null; W.instMatCap = 0;
      kill(W.instColBuf); W.instColBuf = null; W.instColCap = 0;
      kill(W.vfxInstBuf); W.vfxInstBuf = null; W.vfxInstCap = 0;
      if (W.bufs) { W.bufs.forEach(function (b) { kill(b); }); W.bufs.clear(); }
      if (W.texs) { W.texs.forEach(function (t) { kill(t.tex); }); W.texs.clear(); }
      if (W.pipes) W.pipes.clear();
      W.invalidateUniformBgs();
      W.samplers = null;
      W.shadowSampler = null;
      W.bgls = null;
      W.pls = null;
      W.mipMod = null;
      W.mipPipe = null;
      W.mods = null;
      W.shadersValidated = false;
      W.scratchCanvas = null;
      W.scratchCtx = null;
      W.encoder = null; W.pass = null; W.swapView = null;
      if (!contextLost && W.ctx && typeof W.ctx['unconfigure'] === 'function') {
        try { W.ctx['unconfigure'](); } catch (_) {}
      }
      W.ctx = null;
      W.canvas = null;
    },

    destroyTargets: function () {
      var W = UE59W;
      var kill = function (t) {
        if (t) { try { t['destroy'](); } catch (_) {} }
      };
      kill(W.msaaColorTex); W.msaaColorTex = null; W.msaaColorView = null;
      kill(W.msaaDepthTex); W.msaaDepthTex = null; W.msaaDepthView = null;
      kill(W.sceneColorTex); W.sceneColorTex = null; W.sceneColorView = null;
      if (W.bloomTex) {
        for (var i = 0; i < W.bloomTex.length; ++i) kill(W.bloomTex[i]);
      }
      W.bloomTex = null; W.bloomView = null;
      kill(W.reflColorTex); W.reflColorTex = null; W.reflColorView = null;
      kill(W.reflDepthTex); W.reflDepthTex = null; W.reflDepthView = null;
      W.bgFrame = null;
      W.bgFrameRefl = null;
      if (W.bgPostCache) W.bgPostCache.clear();
    },

    createTargets: function (w, h) {
      var W = UE59W;
      var dev = W.device;
      W.destroyTargets();
      w = Math.max(1, w | 0);
      h = Math.max(1, h | 0);
      W.w = w;
      W.h = h;
      var hasBloom = !!(W.featMask & 2);
      var hasRefl = !!(W.featMask & 32);
      var mFmt = W.mainFormat();
      var px = w * h;
      // Guard VRAM on large mobile/4K viewports: 4x MSAA HDR drops to 1x above 1.2M px; SDR keeps 4x through 1440p (4.0M px)
      var samples = (hasBloom ? (px > 1200000) : (px > 4000000)) ? 1 : 4;
      W.mainSamples = samples;

      if (samples > 1) {
        W.msaaColorTex = dev['createTexture']({
          'size': [w, h, 1],
          'sampleCount': samples,
          'format': mFmt,
          'usage': 0x10 /* RENDER_ATTACHMENT */
        });
        W.msaaColorView = W.msaaColorTex['createView']();
      }

      W.msaaDepthTex = dev['createTexture']({
        'size': [w, h, 1],
        'sampleCount': samples,
        'format': 'depth24plus',
        'usage': 0x10 /* RENDER_ATTACHMENT */
      });
      W.msaaDepthView = W.msaaDepthTex['createView']();

      if (hasBloom) {
        W.sceneColorTex = dev['createTexture']({
          'size': [w, h, 1],
          'format': 'rgba16float',
          'usage': 0x10 | 0x04 /* RENDER_ATTACHMENT | TEXTURE_BINDING */
        });
        W.sceneColorView = W.sceneColorTex['createView']();
        W.bloomTex = [];
        W.bloomView = [];
        var bw = w, bh = h;
        for (var i = 0; i < 4; ++i) {
          bw = bw > 2 ? (bw >> 1) : 1;
          bh = bh > 2 ? (bh >> 1) : 1;
          var bt = dev['createTexture']({
            'size': [bw, bh, 1],
            'format': 'rgba16float',
            'usage': 0x10 | 0x04
          });
          W.bloomTex.push(bt);
          W.bloomView.push(bt['createView']());
        }
      }

      if (hasRefl) {
        var rw = w > 2 ? (w >> 1) : 1;
        var rh = h > 2 ? (h >> 1) : 1;
        W.reflColorTex = dev['createTexture']({
          'size': [rw, rh, 1],
          'format': mFmt,
          'usage': 0x10 | 0x04
        });
        W.reflColorView = W.reflColorTex['createView']();
        W.reflDepthTex = dev['createTexture']({
          'size': [rw, rh, 1],
          'format': 'depth24plus',
          'usage': 0x10
        });
        W.reflDepthView = W.reflDepthTex['createView']();
      }
    },

    invalidateUniformBgs: function () {
      var W = UE59W;
      W.bgFrame = null;
      W.bgFrameRefl = null;
      W.bgSky = null;
      W.bgVfx = null;
      W.bgSkin = null;
      if (W.bgMatCache) W.bgMatCache.clear();
      if (W.bgShadowCache) W.bgShadowCache.clear();
      if (W.bgBdCache) W.bgBdCache.clear();
      if (W.bgPostCache) W.bgPostCache.clear();
    },

    ensureBuf: function (curBuf, curCap, needBytes, usage) {
      var aligned = Math.max(256, (needBytes + 255) & ~255);
      if (curBuf && curCap >= aligned) return { buf: curBuf, cap: curCap, grew: false };
      var next = Math.max(aligned, curCap ? (curCap * 2) : 4096);
      if (curBuf) { try { curBuf['destroy'](); } catch (_) {} }
      var nb = UE59W.device['createBuffer']({ 'size': next, 'usage': usage });
      return { buf: nb, cap: next, grew: true };
    },

    writeHeapToBuf: function (buf, dstOff, ptr, byteLen) {
      if (!ptr || byteLen <= 0) return;
      var q = UE59W.device['queue'];
      var rem = byteLen & 3;
      if (rem === 0) {
        q['writeBuffer'](buf, dstOff, HEAPU8, ptr, byteLen);
      } else {
        var padded = new Uint8Array(byteLen + (4 - rem));
        padded.set(HEAPU8.subarray(ptr, ptr + byteLen));
        q['writeBuffer'](buf, dstOff, padded, 0, padded.byteLength);
      }
    },

    getTexEntry: function (handle) {
      var W = UE59W;
      if (handle > 0 && W.texs) {
        var e = W.texs.get(handle);
        if (e && e.view) return e;
      }
      return { id: 0, gen: 0, view: W.dummyView, samplerIdx: 0 };
    },

    samplerForFlags: function (flags) {
      var rep = (flags & 2) ? 3 : 0;
      var filt = (flags & 16) ? 0 : ((flags & 4) ? 2 : 1);
      return rep + filt;
    },

    genMipmaps: function (tex, mipCount) {
      var W = UE59W;
      if (mipCount <= 1 || !W.mipPipe) return;
      var dev = W.device;
      var enc = dev['createCommandEncoder']();
      var samp = W.samplers[1];
      for (var level = 1; level < mipCount; ++level) {
        var srcView = tex['createView']({ 'baseMipLevel': level - 1, 'mipLevelCount': 1 });
        var dstView = tex['createView']({ 'baseMipLevel': level, 'mipLevelCount': 1 });
        var bg = dev['createBindGroup']({
          'layout': W.bgls.mip,
          'entries': [
            { 'binding': 0, 'resource': srcView },
            { 'binding': 1, 'resource': samp }
          ]
        });
        var rp = enc['beginRenderPass']({
          'colorAttachments': [{
            'view': dstView,
            'loadOp': 'clear',
            'storeOp': 'store',
            'clearValue': { 'r': 0, 'g': 0, 'b': 0, 'a': 1 }
          }]
        });
        rp['setPipeline'](W.mipPipe);
        rp['setBindGroup'](0, bg);
        rp['draw'](3);
        rp['end']();
      }
      dev['queue']['submit']([enc['finish']()]);
    },

    getFrameBg: function (isRefl) {
      var W = UE59W;
      if (isRefl && (W.featMask & 32)) {
        if (W.bgFrameRefl) return W.bgFrameRefl;
        var re = [{
          'binding': 0,
          'resource': { 'buffer': W.uniformBuf, 'offset': 0, 'size': 752 }
        }];
        if (W.featMask & 1) {
          re.push({ 'binding': 1, 'resource': W.shadowView });
          re.push({ 'binding': 2, 'resource': W.shadowSampler });
        }
        re.push({ 'binding': 3, 'resource': W.dummyView });
        re.push({ 'binding': 4, 'resource': W.samplers[1] });
        W.bgFrameRefl = W.device['createBindGroup']({ 'layout': W.bgls.frame, 'entries': re });
        return W.bgFrameRefl;
      }
      if (W.bgFrame) return W.bgFrame;
      var entries = [{
        'binding': 0,
        'resource': { 'buffer': W.uniformBuf, 'offset': 0, 'size': 752 }
      }];
      if (W.featMask & 1) {
        entries.push({ 'binding': 1, 'resource': W.shadowView });
        entries.push({ 'binding': 2, 'resource': W.shadowSampler });
      }
      if (W.featMask & 32) {
        entries.push({ 'binding': 3, 'resource': W.reflColorView || W.dummyView });
        entries.push({ 'binding': 4, 'resource': W.samplers[1] });
      }
      W.bgFrame = W.device['createBindGroup']({ 'layout': W.bgls.frame, 'entries': entries });
      return W.bgFrame;
    },

    getMatBg: function (tAlb, tNorm, tMr, tEm) {
      var W = UE59W;
      var a = W.getTexEntry(tAlb);
      var n = W.getTexEntry(tNorm);
      var m = W.getTexEntry(tMr);
      var e = W.getTexEntry(tEm);
      var key = W.uniformGen + '|' + a.id + ':' + a.gen + ':' + a.samplerIdx +
                '|' + n.id + ':' + n.gen + ':' + n.samplerIdx +
                '|' + m.id + ':' + m.gen + ':' + m.samplerIdx +
                '|' + e.id + ':' + e.gen + ':' + e.samplerIdx;
      var bg = W.bgMatCache.get(key);
      if (bg) return bg;
      if (W.bgMatCache.size > 1024) W.bgMatCache.clear();
      bg = W.device['createBindGroup']({
        'layout': W.bgls.mat,
        'entries': [
          { 'binding': 0, 'resource': { 'buffer': W.uniformBuf, 'offset': 0, 'size': 96 } },
          { 'binding': 1, 'resource': a.view },
          { 'binding': 2, 'resource': W.samplers[a.samplerIdx] },
          { 'binding': 3, 'resource': n.view },
          { 'binding': 4, 'resource': W.samplers[n.samplerIdx] },
          { 'binding': 5, 'resource': m.view },
          { 'binding': 6, 'resource': W.samplers[m.samplerIdx] },
          { 'binding': 7, 'resource': e.view },
          { 'binding': 8, 'resource': W.samplers[e.samplerIdx] }
        ]
      });
      W.bgMatCache.set(key, bg);
      return bg;
    },

    getSkinBg: function () {
      var W = UE59W;
      if (W.bgSkin) return W.bgSkin;
      W.bgSkin = W.device['createBindGroup']({
        'layout': W.bgls.skin,
        'entries': [{ 'binding': 0, 'resource': { 'buffer': W.uniformBuf, 'offset': 0, 'size': 3840 } }]
      });
      return W.bgSkin;
    },

    getScenePipe: function (pipeKey) {
      var W = UE59W;
      var isRefl     = !!(pipeKey & 256);
      var sc         = isRefl ? 1 : W.mainSamples;
      var cacheKey   = pipeKey | ((sc === 1) ? 1024 : 0);
      var p = W.pipes.get(cacheKey);
      if (p) return p;
      var skinned    = !!(pipeKey & 1);
      var cullIdx    = (pipeKey >> 1) & 3;
      var frontCW    = !!(pipeKey & 8);
      var blendIdx   = (pipeKey >> 4) & 3;
      var depthWrite = !!(pipeKey & 64);
      var hasVColor  = !!(pipeKey & 128);
      var stride40   = !!(pipeKey & 512);

      var mod = skinned ? W.mods.sceneSkin : W.mods.scene;
      var layout = skinned ? W.pls.sceneSkin : W.pls.scene;
      var vBufs = W.sceneVBufs(skinned, stride40, hasVColor);

      var target = { 'format': W.mainFormat() };
      if (blendIdx === 1) {
        target['blend'] = {
          'color': { 'srcFactor': 'src-alpha', 'dstFactor': 'one-minus-src-alpha', 'operation': 'add' },
          'alpha': { 'srcFactor': 'one', 'dstFactor': 'one-minus-src-alpha', 'operation': 'add' }
        };
      } else if (blendIdx === 2) {
        target['blend'] = {
          'color': { 'srcFactor': 'src-alpha', 'dstFactor': 'one', 'operation': 'add' },
          'alpha': { 'srcFactor': 'zero', 'dstFactor': 'one', 'operation': 'add' }
        };
      }

      var ds = {
        'format': 'depth24plus',
        'depthWriteEnabled': depthWrite,
        'depthCompare': 'less-equal'
      };
      if (cullIdx === 2) {
        ds['depthBias'] = 12;
        ds['depthBiasSlopeScale'] = 4.0;
      }

      var cullStr = (cullIdx === 1) ? 'back' : ((cullIdx === 2) ? 'front' : 'none');
      p = W.device['createRenderPipeline']({
        'layout': layout,
        'vertex': { 'module': mod, 'entryPoint': 'vs_main', 'buffers': vBufs },
        'fragment': { 'module': mod, 'entryPoint': 'fs_main', 'targets': [target] },
        'primitive': {
          'topology': 'triangle-list',
          'frontFace': frontCW ? 'cw' : 'ccw',
          'cullMode': cullStr
        },
        'depthStencil': ds,
        'multisample': { 'count': sc }
      });
      W.pipes.set(cacheKey, p);
      return p;
    },

    getShadowPipe: function (pf) {
      var W = UE59W;
      var key = 0x10000 | pf;
      var p = W.pipes.get(key);
      if (p) return p;
      var skinned  = !!(pf & 1);
      var cullBack = !!(pf & 2);
      var frontCW  = !!(pf & 4);
      var cutout   = !!(pf & 8);
      var stride40 = !!(pf & 16);
      var mod = skinned ? W.mods.shadowSkin : W.mods.shadow;
      var desc = {
        'layout': skinned ? W.pls.shadowSkin : W.pls.shadow,
        'vertex': {
          'module': mod,
          'entryPoint': 'vs_main',
          'buffers': W.shadowVBufs(skinned, stride40)
        },
        'primitive': {
          'topology': 'triangle-list',
          'frontFace': frontCW ? 'cw' : 'ccw',
          'cullMode': cullBack ? 'back' : 'none'
        },
        'depthStencil': {
          'format': 'depth32float',
          'depthWriteEnabled': true,
          'depthCompare': 'less-equal',
          'depthBias': 4,
          'depthBiasSlopeScale': 2.2
        }
      };
      if (cutout) {
        desc['fragment'] = { 'module': mod, 'entryPoint': 'fs_main', 'targets': [] };
      }
      p = W.device['createRenderPipeline'](desc);
      W.pipes.set(key, p);
      return p;
    },

    getSkyPipe: function (isRefl) {
      var W = UE59W;
      var sc = isRefl ? 1 : W.mainSamples;
      var key = 0x20000 | (isRefl ? 1 : 0) | ((sc === 1) ? 2 : 0);
      var p = W.pipes.get(key);
      if (p) return p;
      p = W.device['createRenderPipeline']({
        'layout': W.pls.sky,
        'vertex': { 'module': W.mods.sky, 'entryPoint': 'vs_main' },
        'fragment': { 'module': W.mods.sky, 'entryPoint': 'fs_main', 'targets': [{ 'format': W.mainFormat() }] },
        'primitive': { 'topology': 'triangle-list', 'cullMode': 'none' },
        'depthStencil': { 'format': 'depth24plus', 'depthWriteEnabled': false, 'depthCompare': 'always' },
        'multisample': { 'count': sc }
      });
      W.pipes.set(key, p);
      return p;
    },

    getBackdropPipe: function (isRefl) {
      var W = UE59W;
      var sc = isRefl ? 1 : W.mainSamples;
      var key = 0x30000 | (isRefl ? 1 : 0) | ((sc === 1) ? 2 : 0);
      var p = W.pipes.get(key);
      if (p) return p;
      p = W.device['createRenderPipeline']({
        'layout': W.pls.backdrop,
        'vertex': {
          'module': W.mods.backdrop,
          'entryPoint': 'vs_main',
          'buffers': [{
            'arrayStride': 32,
            'stepMode': 'vertex',
            'attributes': [
              { 'shaderLocation': 0, 'offset': 0,  'format': 'float32x3' },
              { 'shaderLocation': 2, 'offset': 24, 'format': 'float32x2' }
            ]
          }]
        },
        'fragment': {
          'module': W.mods.backdrop,
          'entryPoint': 'fs_main',
          'targets': [{
            'format': W.mainFormat(),
            'blend': {
              'color': { 'srcFactor': 'src-alpha', 'dstFactor': 'one-minus-src-alpha', 'operation': 'add' },
              'alpha': { 'srcFactor': 'one', 'dstFactor': 'one-minus-src-alpha', 'operation': 'add' }
            }
          }]
        },
        'primitive': { 'topology': 'triangle-list', 'cullMode': 'none' },
        'depthStencil': { 'format': 'depth24plus', 'depthWriteEnabled': false, 'depthCompare': 'always' },
        'multisample': { 'count': sc }
      });
      W.pipes.set(key, p);
      return p;
    },

    getVfxPipe: function (additive) {
      var W = UE59W;
      var sc = W.mainSamples;
      var key = 0x40000 | (additive ? 1 : 0) | ((sc === 1) ? 2 : 0);
      var p = W.pipes.get(key);
      if (p) return p;
      var blend = additive ? {
        'color': { 'srcFactor': 'one', 'dstFactor': 'one', 'operation': 'add' },
        'alpha': { 'srcFactor': 'zero', 'dstFactor': 'one', 'operation': 'add' }
      } : {
        'color': { 'srcFactor': 'src-alpha', 'dstFactor': 'one-minus-src-alpha', 'operation': 'add' },
        'alpha': { 'srcFactor': 'one', 'dstFactor': 'one-minus-src-alpha', 'operation': 'add' }
      };
      p = W.device['createRenderPipeline']({
        'layout': W.pls.vfx,
        'vertex': {
          'module': W.mods.vfx,
          'entryPoint': 'vs_main',
          'buffers': [
            { 'arrayStride': 8, 'stepMode': 'vertex', 'attributes': [{ 'shaderLocation': 0, 'offset': 0, 'format': 'float32x2' }] },
            {
              'arrayStride': 40,
              'stepMode': 'instance',
              'attributes': [
                { 'shaderLocation': 1, 'offset': 0,  'format': 'float32x3' },
                { 'shaderLocation': 2, 'offset': 12, 'format': 'float32x3' },
                { 'shaderLocation': 3, 'offset': 24, 'format': 'float32x4' }
              ]
            }
          ]
        },
        'fragment': {
          'module': W.mods.vfx,
          'entryPoint': 'fs_main',
          'targets': [{ 'format': W.mainFormat(), 'blend': blend }]
        },
        'primitive': { 'topology': 'triangle-strip', 'cullMode': 'none' },
        'depthStencil': { 'format': 'depth24plus', 'depthWriteEnabled': false, 'depthCompare': 'less-equal' },
        'multisample': { 'count': sc }
      });
      W.pipes.set(key, p);
      return p;
    },

    getPostPipe: function (kind) {
      var W = UE59W;
      var key = 0x50000 | kind;
      var p = W.pipes.get(key);
      if (p) return p;
      var mod = (kind === 0) ? W.mods.bloomDown : ((kind === 1) ? W.mods.bloomUp : W.mods.comp);
      var target = { 'format': (kind === 2) ? W.format : 'rgba16float' };
      if (kind === 1) {
        target['blend'] = {
          'color': { 'srcFactor': 'one', 'dstFactor': 'one', 'operation': 'add' },
          'alpha': { 'srcFactor': 'one', 'dstFactor': 'one', 'operation': 'add' }
        };
      }
      p = W.device['createRenderPipeline']({
        'layout': W.pls.post,
        'vertex': { 'module': mod, 'entryPoint': 'vs_main' },
        'fragment': { 'module': mod, 'entryPoint': 'fs_main', 'targets': [target] },
        'primitive': { 'topology': 'triangle-list', 'cullMode': 'none' }
      });
      W.pipes.set(key, p);
      return p;
    }
  },

  ue59w_init__deps: ['$UE59W'],
  ue59w_init: function (w, h, shadowRes, featMask) {
    var W = UE59W;
    if (!W.device || W.lost) return 0;
    var dev = W.device;
    try {
      W.featMask = featMask | 0;
      W.shadowRes = Math.min(2048, Math.max(256, shadowRes || 1024));
      W.bufs = new Map();
      W.nextBufId = 1;
      W.texs = new Map();
      W.nextTexId = 1;
      W.pipes = new Map();
      W.bgMatCache = new Map();
      W.bgShadowCache = new Map();
      W.bgBdCache = new Map();
      W.bgPostCache = new Map();
      if (!W.shadersValidated || !W.mods) W.mods = {};

      var hasShadows = !!(featMask & 1);
      var hasBloom = !!(featMask & 2);
      var hasMotes = !!(featMask & 4);
      var hasSkin = !!(featMask & 16);
      var hasRefl = !!(featMask & 32);

      // 6 immutable samplers: [clamp|repeat] x [nearest|linear|mipmap+aniso8]
      W.samplers = [];
      for (var rep = 0; rep < 2; ++rep) {
        var addr = rep ? 'repeat' : 'clamp-to-edge';
        W.samplers.push(dev['createSampler']({ 'addressModeU': addr, 'addressModeV': addr, 'magFilter': 'nearest', 'minFilter': 'nearest' }));
        W.samplers.push(dev['createSampler']({ 'addressModeU': addr, 'addressModeV': addr, 'magFilter': 'linear',  'minFilter': 'linear', 'mipmapFilter': 'nearest' }));
        W.samplers.push(dev['createSampler']({ 'addressModeU': addr, 'addressModeV': addr, 'magFilter': 'linear',  'minFilter': 'linear', 'mipmapFilter': 'linear', 'maxAnisotropy': 8 }));
      }
      W.shadowSampler = hasShadows ? dev['createSampler']({
        'addressModeU': 'clamp-to-edge', 'addressModeV': 'clamp-to-edge',
        'magFilter': 'linear', 'minFilter': 'linear', 'compare': 'less-equal'
      }) : null;

      // 1x1 white dummy texture
      W.dummyTex = dev['createTexture']({
        'size': [1, 1, 1],
        'format': 'rgba8unorm',
        'usage': 0x04 | 0x02 /* TEXTURE_BINDING | COPY_DST */
      });
      dev['queue']['writeTexture'](
        { 'texture': W.dummyTex },
        new Uint8Array([255, 255, 255, 255]),
        { 'bytesPerRow': 4, 'rowsPerImage': 1 },
        [1, 1, 1]
      );
      W.dummyView = W.dummyTex['createView']();

      // 16-byte white default vertex color buffer
      W.dummyVColorBuf = dev['createBuffer']({ 'size': 16, 'usage': 0x20 | 0x08 /* VERTEX | COPY_DST */ });
      dev['queue']['writeBuffer'](W.dummyVColorBuf, 0, new Float32Array([1, 1, 1, 1]));

      // Static VFX quad buffer
      if (hasMotes) {
        W.vfxQuadBuf = dev['createBuffer']({ 'size': 32, 'usage': 0x20 | 0x08 });
        dev['queue']['writeBuffer'](W.vfxQuadBuf, 0, new Float32Array([-0.5, -0.5, 0.5, -0.5, -0.5, 0.5, 0.5, 0.5]));
      }

      // Bind Group Layouts
      var frameEntries = [{ 'binding': 0, 'visibility': 1 | 2 /* V|F */, 'buffer': { 'type': 'uniform', 'hasDynamicOffset': true } }];
      if (hasShadows) {
        frameEntries.push({ 'binding': 1, 'visibility': 2, 'texture': { 'sampleType': 'depth' } });
        frameEntries.push({ 'binding': 2, 'visibility': 2, 'sampler': { 'type': 'comparison' } });
      }
      if (hasRefl) {
        frameEntries.push({ 'binding': 3, 'visibility': 2, 'texture': { 'sampleType': 'float' } });
        frameEntries.push({ 'binding': 4, 'visibility': 2, 'sampler': { 'type': 'filtering' } });
      }

      W.bgls = {
        sky: dev['createBindGroupLayout']({ 'entries': [{ 'binding': 0, 'visibility': 2, 'buffer': { 'type': 'uniform', 'hasDynamicOffset': true } }] }),
        backdrop: dev['createBindGroupLayout']({
          'entries': [
            { 'binding': 0, 'visibility': 1 | 2, 'buffer': { 'type': 'uniform', 'hasDynamicOffset': true } },
            { 'binding': 1, 'visibility': 2, 'texture': { 'sampleType': 'float' } },
            { 'binding': 2, 'visibility': 2, 'sampler': { 'type': 'filtering' } },
            { 'binding': 3, 'visibility': 2, 'texture': { 'sampleType': 'float' } },
            { 'binding': 4, 'visibility': 2, 'sampler': { 'type': 'filtering' } }
          ]
        }),
        frame: dev['createBindGroupLayout']({ 'entries': frameEntries }),
        mat: dev['createBindGroupLayout']({
          'entries': [
            { 'binding': 0, 'visibility': 2, 'buffer': { 'type': 'uniform', 'hasDynamicOffset': true } },
            { 'binding': 1, 'visibility': 2, 'texture': { 'sampleType': 'float' } },
            { 'binding': 2, 'visibility': 2, 'sampler': { 'type': 'filtering' } },
            { 'binding': 3, 'visibility': 2, 'texture': { 'sampleType': 'float' } },
            { 'binding': 4, 'visibility': 2, 'sampler': { 'type': 'filtering' } },
            { 'binding': 5, 'visibility': 2, 'texture': { 'sampleType': 'float' } },
            { 'binding': 6, 'visibility': 2, 'sampler': { 'type': 'filtering' } },
            { 'binding': 7, 'visibility': 2, 'texture': { 'sampleType': 'float' } },
            { 'binding': 8, 'visibility': 2, 'sampler': { 'type': 'filtering' } }
          ]
        }),
        mip: dev['createBindGroupLayout']({
          'entries': [
            { 'binding': 0, 'visibility': 2, 'texture': { 'sampleType': 'float' } },
            { 'binding': 1, 'visibility': 2, 'sampler': { 'type': 'filtering' } }
          ]
        })
      };
      if (hasSkin) {
        W.bgls.skin = dev['createBindGroupLayout']({ 'entries': [{ 'binding': 0, 'visibility': 1, 'buffer': { 'type': 'uniform', 'hasDynamicOffset': true } }] });
      }
      if (hasShadows) {
        W.bgls.shadow = dev['createBindGroupLayout']({
          'entries': [
            { 'binding': 0, 'visibility': 1 | 2, 'buffer': { 'type': 'uniform', 'hasDynamicOffset': true } },
            { 'binding': 1, 'visibility': 2, 'texture': { 'sampleType': 'float' } },
            { 'binding': 2, 'visibility': 2, 'sampler': { 'type': 'filtering' } }
          ]
        });
      }
      if (hasMotes) {
        W.bgls.vfx = dev['createBindGroupLayout']({ 'entries': [{ 'binding': 0, 'visibility': 1 | 2, 'buffer': { 'type': 'uniform', 'hasDynamicOffset': true } }] });
      }
      if (hasBloom) {
        W.bgls.post = dev['createBindGroupLayout']({
          'entries': [
            { 'binding': 0, 'visibility': 2, 'buffer': { 'type': 'uniform', 'hasDynamicOffset': true } },
            { 'binding': 1, 'visibility': 2, 'texture': { 'sampleType': 'float' } },
            { 'binding': 2, 'visibility': 2, 'sampler': { 'type': 'filtering' } },
            { 'binding': 3, 'visibility': 2, 'texture': { 'sampleType': 'float' } }
          ]
        });
      }

      // Pipeline Layouts
      W.pls = {
        sky: dev['createPipelineLayout']({ 'bindGroupLayouts': [W.bgls.sky] }),
        backdrop: dev['createPipelineLayout']({ 'bindGroupLayouts': [W.bgls.backdrop] }),
        scene: dev['createPipelineLayout']({ 'bindGroupLayouts': [W.bgls.frame, W.bgls.mat] }),
        mip: dev['createPipelineLayout']({ 'bindGroupLayouts': [W.bgls.mip] })
      };
      if (hasSkin) W.pls.sceneSkin = dev['createPipelineLayout']({ 'bindGroupLayouts': [W.bgls.frame, W.bgls.mat, W.bgls.skin] });
      if (hasShadows) {
        W.pls.shadow = dev['createPipelineLayout']({ 'bindGroupLayouts': [W.bgls.shadow] });
        if (hasSkin) W.pls.shadowSkin = dev['createPipelineLayout']({ 'bindGroupLayouts': [W.bgls.shadow, W.bgls.skin] });
      }
      if (hasMotes) W.pls.vfx = dev['createPipelineLayout']({ 'bindGroupLayouts': [W.bgls.vfx] });
      if (hasBloom) W.pls.post = dev['createPipelineLayout']({ 'bindGroupLayouts': [W.bgls.post] });

      // Built-in 2D mipmap blit pipeline (reuse pre-validated shader module when available)
      if (!W.mipMod) W.mipMod = dev['createShaderModule']({ 'code': W.mipWgsl() });
      W.mipPipe = dev['createRenderPipeline']({
        'layout': W.pls.mip,
        'vertex': { 'module': W.mipMod, 'entryPoint': 'vs_main' },
        'fragment': { 'module': W.mipMod, 'entryPoint': 'fs_main', 'targets': [{ 'format': 'rgba8unorm' }] },
        'primitive': { 'topology': 'triangle-list', 'cullMode': 'none' }
      });

      // Shadow depth texture
      if (hasShadows) {
        W.shadowTex = dev['createTexture']({
          'size': [W.shadowRes, W.shadowRes, 1],
          'format': 'depth32float',
          'usage': 0x10 | 0x04 /* RENDER_ATTACHMENT | TEXTURE_BINDING */
        });
        W.shadowView = W.shadowTex['createView']();
      }

      W.createTargets(w, h);
      return W.minAlign;
    } catch (_) {
      W.disposeResources(false);
      return 0;
    }
  },

  ue59w_attach_canvas__deps: ['$UE59W', '$UTF8ToString'],
  ue59w_attach_canvas: function (selPtr) {
    var W = UE59W;
    if (!W.device || W.lost) return 0;
    var sel = selPtr ? UTF8ToString(selPtr) : '#canvas';
    var canvas = null;
    if (typeof document !== 'undefined') {
      if (sel.charAt(0) === '#') canvas = document.getElementById(sel.slice(1));
      else canvas = document.getElementById(sel);
      if (!canvas && typeof document.querySelector === 'function') {
        try { canvas = document.querySelector(sel); } catch (_) {}
      }
    }
    if (!canvas) canvas = Module['canvas'];
    if (!canvas) return 0;
    var ctx = null;
    try { ctx = canvas.getContext('webgpu'); } catch (_) { return 0; }
    if (!ctx) return 0;
    try {
      ctx['configure']({
        'device': W.device,
        'format': W.format,
        'alphaMode': 'premultiplied',
        'usage': 0x10 /* RENDER_ATTACHMENT */
      });
    } catch (_) {
      return 0;
    }
    W.canvas = canvas;
    W.ctx = ctx;
    return 1;
  },

  ue59w_is_lost__deps: ['$UE59W'],
  ue59w_is_lost: function () {
    return (!UE59W.device || UE59W.lost) ? 1 : 0;
  },

  ue59w_set_shaders__deps: ['$UE59W', '$UTF8ToString'],
  ue59w_set_shaders: function (skyPtr, bdPtr, scPtr, scSkinPtr, shPtr, shSkinPtr, vfxPtr, bdDownPtr, bdUpPtr, compPtr) {
    var W = UE59W;
    if (!W.device || W.lost) return 0;
    if (W.shadersValidated && W.mods && W.mods.scene) return 1;
    if (!W.mods) W.mods = {};
    var mk = function (ptr) {
      return ptr ? W.device['createShaderModule']({ 'code': UTF8ToString(ptr) }) : null;
    };
    try {
      W.mods.sky = mk(skyPtr);
      W.mods.backdrop = mk(bdPtr);
      W.mods.scene = mk(scPtr);
      W.mods.sceneSkin = mk(scSkinPtr);
      W.mods.shadow = mk(shPtr);
      W.mods.shadowSkin = mk(shSkinPtr);
      W.mods.vfx = mk(vfxPtr);
      W.mods.bloomDown = mk(bdDownPtr);
      W.mods.bloomUp = mk(bdUpPtr);
      W.mods.comp = mk(compPtr);
      return 1;
    } catch (_) {
      return 0;
    }
  },

  ue59w_resize__deps: ['$UE59W'],
  ue59w_resize: function (w, h) {
    var W = UE59W;
    w = Math.max(1, w | 0);
    h = Math.max(1, h | 0);
    if (!W.device || W.lost || (w === W.w && h === W.h && W.msaaDepthTex)) return;
    W.createTargets(w, h);
  },

  ue59w_dispose__deps: ['$UE59W'],
  ue59w_dispose: function (contextLost) {
    UE59W.disposeResources(!!contextLost);
  },

  ue59w_create_buffer__deps: ['$UE59W'],
  ue59w_create_buffer: function (usageBits, dataPtr, byteLen) {
    var W = UE59W;
    if (!W.device || W.lost) return 0;
    var usage = 0x08; /* COPY_DST */
    if (usageBits & 1) usage |= 0x20; /* VERTEX */
    if (usageBits & 2) usage |= 0x10; /* INDEX */
    if (usageBits & 4) usage |= 0x40; /* UNIFORM */
    var size = Math.max(16, (byteLen + 3) & ~3);
    var buf = W.device['createBuffer']({ 'size': size, 'usage': usage });
    if (dataPtr && byteLen > 0) W.writeHeapToBuf(buf, 0, dataPtr, byteLen);
    var id = W.nextBufId++;
    W.bufs.set(id, buf);
    return id;
  },

  ue59w_update_buffer__deps: ['$UE59W'],
  ue59w_update_buffer: function (handle, dstOff, dataPtr, byteLen) {
    var W = UE59W;
    if (!W.device || W.lost || !handle || !W.bufs) return;
    var buf = W.bufs.get(handle);
    if (!buf) return;
    var need = dstOff + ((byteLen + 3) & ~3);
    if (need > buf['size']) {
      var nb = W.device['createBuffer']({ 'size': Math.max(16, need), 'usage': buf['usage'] });
      try { buf['destroy'](); } catch (_) {}
      buf = nb;
      W.bufs.set(handle, buf);
    }
    W.writeHeapToBuf(buf, dstOff, dataPtr, byteLen);
  },

  ue59w_destroy_buffer__deps: ['$UE59W'],
  ue59w_destroy_buffer: function (handle) {
    var W = UE59W;
    if (!handle || !W.bufs) return;
    var buf = W.bufs.get(handle);
    if (buf) {
      if (!W.lost) { try { buf['destroy'](); } catch (_) {} }
      W.bufs.delete(handle);
    }
  },

  ue59w_upload_tex__deps: ['$UE59W'],
  ue59w_upload_tex: function (handle, w, h, rgbaPtr, flags) {
    var W = UE59W;
    if (!W.device || W.lost || w <= 0 || h <= 0 || w > W.maxTexDim || h > W.maxTexDim || !rgbaPtr) return 0;
    var dev = W.device;
    var wantMip = !!(flags & 4) && !(flags & 16);
    var mipCount = wantMip ? (32 - Math.clz32(Math.max(w, h) | 0)) : 1;
    var oldEntry = (handle > 0) ? W.texs.get(handle) : null;
    var needNew = !oldEntry || oldEntry.w !== w || oldEntry.h !== h || oldEntry.mipCount !== mipCount;
    var newTex = null;
    try {
      var targetTex = oldEntry ? oldEntry.tex : null;
      if (needNew) {
        newTex = dev['createTexture']({
          'size': [w, h, 1],
          'mipLevelCount': mipCount,
          'format': 'rgba8unorm',
          'usage': 0x04 | 0x02 | 0x10 /* TEXTURE_BINDING | COPY_DST | RENDER_ATTACHMENT */
        });
        targetTex = newTex;
      }
      dev['queue']['writeTexture'](
        { 'texture': targetTex, 'mipLevel': 0 },
        HEAPU8.subarray(rgbaPtr, rgbaPtr + w * h * 4),
        { 'bytesPerRow': w * 4, 'rowsPerImage': h },
        [w, h, 1]
      );
      if (mipCount > 1) W.genMipmaps(targetTex, mipCount);
      var sampIdx = W.samplerForFlags(flags);
      if (needNew) {
        var id = oldEntry ? oldEntry.id : (W.nextTexId++);
        var gen = oldEntry ? (oldEntry.gen + 1) : 1;
        var entry = { id: id, gen: gen, tex: newTex, view: newTex['createView'](), w: w, h: h, mipCount: mipCount, samplerIdx: sampIdx };
        if (oldEntry && oldEntry.tex) { try { oldEntry.tex['destroy'](); } catch (_) {} }
        W.texs.set(id, entry);
        return id;
      }
      oldEntry.samplerIdx = sampIdx;
      return oldEntry.id;
    } catch (_) {
      if (newTex) { try { newTex['destroy'](); } catch (__) {} }
      return 0;
    }
  },

  ue59w_upload_tex_dom__deps: ['$UE59W'],
  ue59w_upload_tex_dom: function (handle, w, h, flags) {
    var W = UE59W;
    var src = globalThis['__ue59TexSource'];
    if (!src || !W.device || W.lost || w <= 0 || h <= 0 || w > W.maxTexDim || h > W.maxTexDim) {
      globalThis['__ue59TexSource'] = null;
      return 0;
    }
    var newTex = null;
    try {
      var isImg = (typeof HTMLImageElement !== 'undefined' && src instanceof HTMLImageElement);
      if (isImg && (!src.complete || src.naturalWidth === 0)) return 0;

      var dev = W.device;
      var wantMip = !!(flags & 4) && !(flags & 16);
      var mipCount = wantMip ? (32 - Math.clz32(Math.max(w, h) | 0)) : 1;
      var oldEntry = (handle > 0) ? W.texs.get(handle) : null;
      var needNew = !oldEntry || oldEntry.w !== w || oldEntry.h !== h || oldEntry.mipCount !== mipCount;
      var targetTex = oldEntry ? oldEntry.tex : null;
      if (needNew) {
        newTex = dev['createTexture']({
          'size': [w, h, 1],
          'mipLevelCount': mipCount,
          'format': 'rgba8unorm',
          'usage': 0x04 | 0x02 | 0x10 /* TEXTURE_BINDING | COPY_DST | RENDER_ATTACHMENT */
        });
        targetTex = newTex;
      }

      var flipY = !!(flags & 8);
      // Prefer direct copyExternalImageToTexture (zero-copy AND preserves straight-alpha RGB for cutout PNGs!).
      // Fall back to a reusable 2D scratch canvas only on older browsers that reject HTMLImageElement directly.
      try {
        dev['queue']['copyExternalImageToTexture'](
          { 'source': src, 'flipY': flipY },
          { 'texture': targetTex, 'mipLevel': 0 },
          [w, h]
        );
      } catch (eDirect) {
        if (!isImg) throw eDirect;
        if (!W.scratchCanvas) {
          W.scratchCanvas = document.createElement('canvas');
          W.scratchCtx = W.scratchCanvas.getContext('2d');
        }
        if (!W.scratchCtx) throw eDirect;
        if (W.scratchCanvas.width !== w || W.scratchCanvas.height !== h) {
          W.scratchCanvas.width = w;
          W.scratchCanvas.height = h;
        } else {
          W.scratchCtx.clearRect(0, 0, w, h);
        }
        W.scratchCtx.drawImage(src, 0, 0, w, h);
        dev['queue']['copyExternalImageToTexture'](
          { 'source': W.scratchCanvas, 'flipY': flipY },
          { 'texture': targetTex, 'mipLevel': 0 },
          [w, h]
        );
      }

      if (mipCount > 1) W.genMipmaps(targetTex, mipCount);
      var sampIdx = W.samplerForFlags(flags);
      if (needNew) {
        var id = oldEntry ? oldEntry.id : (W.nextTexId++);
        var gen = oldEntry ? (oldEntry.gen + 1) : 1;
        var entry = { id: id, gen: gen, tex: newTex, view: newTex['createView'](), w: w, h: h, mipCount: mipCount, samplerIdx: sampIdx };
        if (oldEntry && oldEntry.tex) { try { oldEntry.tex['destroy'](); } catch (_) {} }
        W.texs.set(id, entry);
        return id;
      }
      oldEntry.samplerIdx = sampIdx;
      return oldEntry.id;
    } catch (_) {
      if (newTex) { try { newTex['destroy'](); } catch (__) {} }
      return 0;
    } finally {
      globalThis['__ue59TexSource'] = null;
    }
  },

  ue59w_begin_frame__deps: ['$UE59W'],
  ue59w_begin_frame: function (maxUniformBytes, maxInstMatBytes, maxInstColBytes, maxVfxBytes, outWPtr, outHPtr) {
    var W = UE59W;
    if (!W.device || W.lost || !W.ctx) return 0;
    var curTex = null;
    try { curTex = W.ctx['getCurrentTexture'](); } catch (_) { return 0; }
    if (!curTex) return 0;
    var cw = curTex['width'] | 0, ch = curTex['height'] | 0;
    if (cw <= 0 || ch <= 0) return 0;
    try { W.swapView = curTex['createView'](); } catch (_) { return 0; }
    if (cw !== W.w || ch !== W.h) W.createTargets(cw, ch);
    if (outWPtr) HEAP32[outWPtr >> 2] = W.w;
    if (outHPtr) HEAP32[outHPtr >> 2] = W.h;

    // Ensure dynamic uniform, instance, and VFX buffers BEFORE recording pass commands
    var uRes = W.ensureBuf(W.uniformBuf, W.uniformCap, maxUniformBytes + 4096, 0x40 | 0x08 /* UNIFORM | COPY_DST */);
    W.uniformBuf = uRes.buf; W.uniformCap = uRes.cap;
    if (uRes.grew) {
      W.uniformGen++;
      W.invalidateUniformBgs();
    }

    var mRes = W.ensureBuf(W.instMatBuf, W.instMatCap, Math.max(64 * 32, maxInstMatBytes), 0x20 | 0x08);
    W.instMatBuf = mRes.buf; W.instMatCap = mRes.cap;

    var cRes = W.ensureBuf(W.instColBuf, W.instColCap, Math.max(16 * 32, maxInstColBytes), 0x20 | 0x08);
    W.instColBuf = cRes.buf; W.instColCap = cRes.cap;

    if (maxVfxBytes > 0) {
      var vRes = W.ensureBuf(W.vfxInstBuf, W.vfxInstCap, maxVfxBytes, 0x20 | 0x08);
      W.vfxInstBuf = vRes.buf; W.vfxInstCap = vRes.cap;
    }

    W.encoder = W.device['createCommandEncoder']();
    W.pass = null;
    return 1;
  },

  ue59w_begin_pass__deps: ['$UE59W'],
  ue59w_begin_pass: function (passKind, subIdx, cr, cg, cb, ca) {
    var W = UE59W;
    if (!W.encoder) return;
    if (passKind === 0) {
      // Shadow depth-only pass
      W.pass = W.encoder['beginRenderPass']({
        'colorAttachments': [],
        'depthStencilAttachment': {
          'view': W.shadowView,
          'depthClearValue': 1.0,
          'depthLoadOp': 'clear',
          'depthStoreOp': 'store'
        }
      });
    } else if (passKind === 1) {
      // Planar reflection pass (half-res 1x)
      W.pass = W.encoder['beginRenderPass']({
        'colorAttachments': [{
          'view': W.reflColorView,
          'clearValue': { 'r': cr, 'g': cg, 'b': cb, 'a': ca },
          'loadOp': 'clear',
          'storeOp': 'store'
        }],
        'depthStencilAttachment': {
          'view': W.reflDepthView,
          'depthClearValue': 1.0,
          'depthLoadOp': 'clear',
          'depthStoreOp': 'discard'
        }
      });
    } else if (passKind === 2) {
      // Main forward scene pass (4x MSAA -> resolve, or 1x direct on high-res mobile/4K viewports)
      var resolveV = (W.featMask & 2) ? W.sceneColorView : W.swapView;
      var colorAtt = (W.mainSamples > 1) ? {
        'view': W.msaaColorView,
        'resolveTarget': resolveV,
        'clearValue': { 'r': cr, 'g': cg, 'b': cb, 'a': ca },
        'loadOp': 'clear',
        'storeOp': 'discard'
      } : {
        'view': resolveV,
        'clearValue': { 'r': cr, 'g': cg, 'b': cb, 'a': ca },
        'loadOp': 'clear',
        'storeOp': 'store'
      };
      W.pass = W.encoder['beginRenderPass']({
        'colorAttachments': [colorAtt],
        'depthStencilAttachment': {
          'view': W.msaaDepthView,
          'depthClearValue': 1.0,
          'depthLoadOp': 'clear',
          'depthStoreOp': 'discard'
        }
      });
    } else if (passKind === 3) {
      // Bloom downsample
      W.pass = W.encoder['beginRenderPass']({
        'colorAttachments': [{
          'view': W.bloomView[subIdx],
          'clearValue': { 'r': 0, 'g': 0, 'b': 0, 'a': 1 },
          'loadOp': 'clear',
          'storeOp': 'store'
        }]
      });
    } else if (passKind === 4) {
      // Bloom upsample (additive load)
      W.pass = W.encoder['beginRenderPass']({
        'colorAttachments': [{
          'view': W.bloomView[subIdx],
          'loadOp': 'load',
          'storeOp': 'store'
        }]
      });
    } else if (passKind === 5) {
      // Final composite to swapchain
      W.pass = W.encoder['beginRenderPass']({
        'colorAttachments': [{
          'view': W.swapView,
          'clearValue': { 'r': 0, 'g': 0, 'b': 0, 'a': 0 },
          'loadOp': 'clear',
          'storeOp': 'store'
        }]
      });
    }
  },

  ue59w_end_pass__deps: ['$UE59W'],
  ue59w_end_pass: function () {
    var W = UE59W;
    if (W.pass) {
      W.pass['end']();
      W.pass = null;
    }
  },

  ue59w_draw_sky__deps: ['$UE59W'],
  ue59w_draw_sky: function (uOff, isRefl) {
    var W = UE59W;
    if (!W.pass) return;
    if (!W.bgSky) {
      W.bgSky = W.device['createBindGroup']({
        'layout': W.bgls.sky,
        'entries': [{ 'binding': 0, 'resource': { 'buffer': W.uniformBuf, 'offset': 0, 'size': 80 } }]
      });
    }
    W.pass['setPipeline'](W.getSkyPipe(!!isRefl));
    W.pass['setBindGroup'](0, W.bgSky, [uOff]);
    W.pass['draw'](3);
  },

  ue59w_draw_backdrop__deps: ['$UE59W'],
  ue59w_draw_backdrop: function (uOff, vboId, iboId, indexCount, texAId, texBId, isRefl) {
    var W = UE59W;
    if (!W.pass) return;
    var vbo = W.bufs.get(vboId), ibo = W.bufs.get(iboId);
    if (!vbo || !ibo) return;
    var a = W.getTexEntry(texAId), b = W.getTexEntry(texBId);
    var key = W.uniformGen + '|' + a.id + ':' + a.gen + ':' + a.samplerIdx + '|' + b.id + ':' + b.gen + ':' + b.samplerIdx;
    var bg = W.bgBdCache.get(key);
    if (!bg) {
      if (W.bgBdCache.size > 64) W.bgBdCache.clear();
      bg = W.device['createBindGroup']({
        'layout': W.bgls.backdrop,
        'entries': [
          { 'binding': 0, 'resource': { 'buffer': W.uniformBuf, 'offset': 0, 'size': 96 } },
          { 'binding': 1, 'resource': a.view },
          { 'binding': 2, 'resource': W.samplers[a.samplerIdx] },
          { 'binding': 3, 'resource': b.view },
          { 'binding': 4, 'resource': W.samplers[b.samplerIdx] }
        ]
      });
      W.bgBdCache.set(key, bg);
    }
    W.pass['setPipeline'](W.getBackdropPipe(!!isRefl));
    W.pass['setBindGroup'](0, bg, [uOff]);
    W.pass['setVertexBuffer'](0, vbo);
    W.pass['setIndexBuffer'](ibo, 'uint16');
    W.pass['drawIndexed'](indexCount);
  },

  ue59w_draw_shadow_batch__deps: ['$UE59W'],
  ue59w_draw_shadow_batch: function (uOff, skinOff, vboId, iboId, indexCount, isU32, instBaseByte, instCount, texId, pipeFlags) {
    var W = UE59W;
    if (!W.pass || instCount <= 0) return;
    var vbo = W.bufs.get(vboId), ibo = W.bufs.get(iboId);
    if (!vbo || !ibo) return;
    var a = W.getTexEntry(texId);
    var key = W.uniformGen + '|' + a.id + ':' + a.gen + ':' + a.samplerIdx;
    var bg = W.bgShadowCache.get(key);
    if (!bg) {
      if (W.bgShadowCache.size > 256) W.bgShadowCache.clear();
      bg = W.device['createBindGroup']({
        'layout': W.bgls.shadow,
        'entries': [
          { 'binding': 0, 'resource': { 'buffer': W.uniformBuf, 'offset': 0, 'size': 80 } },
          { 'binding': 1, 'resource': a.view },
          { 'binding': 2, 'resource': W.samplers[a.samplerIdx] }
        ]
      });
      W.bgShadowCache.set(key, bg);
    }
    W.pass['setPipeline'](W.getShadowPipe(pipeFlags));
    W.pass['setBindGroup'](0, bg, [uOff]);
    if (pipeFlags & 1) W.pass['setBindGroup'](1, W.getSkinBg(), [skinOff]);
    W.pass['setVertexBuffer'](0, vbo);
    W.pass['setVertexBuffer'](1, W.instMatBuf, instBaseByte);
    W.pass['setIndexBuffer'](ibo, isU32 ? 'uint32' : 'uint16');
    W.pass['drawIndexed'](indexCount, instCount);
  },

  ue59w_draw_scene_batch__deps: ['$UE59W'],
  ue59w_draw_scene_batch: function (
    frameOff, matOff, skinOff, vboId, colorVboId, iboId, indexCount, isU32,
    instMatBaseByte, instColBaseByte, instCount,
    texAlb, texNorm, texMr, texEm, pipeKey
  ) {
    var W = UE59W;
    if (!W.pass || instCount <= 0) return;
    var vbo = W.bufs.get(vboId), ibo = W.bufs.get(iboId);
    if (!vbo || !ibo) return;
    var hasVCol = !!(pipeKey & 128);
    var cBuf = hasVCol ? W.bufs.get(colorVboId) : W.dummyVColorBuf;
    if (!cBuf) {
      cBuf = W.dummyVColorBuf;
      pipeKey &= ~128;
    }
    W.pass['setPipeline'](W.getScenePipe(pipeKey));
    W.pass['setBindGroup'](0, W.getFrameBg(!!(pipeKey & 256)), [frameOff]);
    W.pass['setBindGroup'](1, W.getMatBg(texAlb, texNorm, texMr, texEm), [matOff]);
    if (pipeKey & 1) W.pass['setBindGroup'](2, W.getSkinBg(), [skinOff]);
    W.pass['setVertexBuffer'](0, vbo);
    W.pass['setVertexBuffer'](1, W.instMatBuf, instMatBaseByte);
    W.pass['setVertexBuffer'](2, W.instColBuf, instColBaseByte);
    W.pass['setVertexBuffer'](3, cBuf);
    W.pass['setIndexBuffer'](ibo, isU32 ? 'uint32' : 'uint16');
    W.pass['drawIndexed'](indexCount, instCount);
  },

  ue59w_draw_vfx__deps: ['$UE59W'],
  ue59w_draw_vfx: function (uOff, instByteOff, instCount, additive) {
    var W = UE59W;
    if (!W.pass || instCount <= 0 || !W.vfxQuadBuf || !W.vfxInstBuf) return;
    if (!W.bgVfx) {
      W.bgVfx = W.device['createBindGroup']({
        'layout': W.bgls.vfx,
        'entries': [{ 'binding': 0, 'resource': { 'buffer': W.uniformBuf, 'offset': 0, 'size': 96 } }]
      });
    }
    W.pass['setPipeline'](W.getVfxPipe(!!additive));
    W.pass['setBindGroup'](0, W.bgVfx, [uOff]);
    W.pass['setVertexBuffer'](0, W.vfxQuadBuf);
    W.pass['setVertexBuffer'](1, W.vfxInstBuf, instByteOff);
    W.pass['draw'](4, instCount);
  },

  ue59w_draw_post__deps: ['$UE59W'],
  ue59w_draw_post: function (kind, uOff, srcKind, srcIdx, bloomIdx) {
    var W = UE59W;
    if (!W.pass) return;
    var key = W.uniformGen + '|' + kind + '|' + srcKind + ':' + srcIdx + ':' + bloomIdx;
    var bg = W.bgPostCache.get(key);
    if (!bg) {
      var v0 = (srcKind === 0) ? W.sceneColorView : W.bloomView[srcIdx];
      var v1 = (kind === 2) ? W.bloomView[bloomIdx] : W.dummyView;
      bg = W.device['createBindGroup']({
        'layout': W.bgls.post,
        'entries': [
          { 'binding': 0, 'resource': { 'buffer': W.uniformBuf, 'offset': 0, 'size': 16 } },
          { 'binding': 1, 'resource': v0 },
          { 'binding': 2, 'resource': W.samplers[1] },
          { 'binding': 3, 'resource': v1 }
        ]
      });
      W.bgPostCache.set(key, bg);
    }
    W.pass['setPipeline'](W.getPostPipe(kind));
    W.pass['setBindGroup'](0, bg, [uOff]);
    W.pass['draw'](3);
  },

  ue59w_end_frame__deps: ['$UE59W'],
  ue59w_end_frame: function (uPtr, uBytes, mPtr, mBytes, cPtr, cBytes, vPtr, vBytes) {
    var W = UE59W;
    if (!W.encoder || !W.device || W.lost) {
      W.encoder = null;
      W.pass = null;
      W.swapView = null;
      return;
    }
    if (W.pass) { W.pass['end'](); W.pass = null; }
    if (uPtr && uBytes > 0) W.writeHeapToBuf(W.uniformBuf, 0, uPtr, uBytes);
    if (mPtr && mBytes > 0) W.writeHeapToBuf(W.instMatBuf, 0, mPtr, mBytes);
    if (cPtr && cBytes > 0) W.writeHeapToBuf(W.instColBuf, 0, cPtr, cBytes);
    if (vPtr && vBytes > 0 && W.vfxInstBuf) W.writeHeapToBuf(W.vfxInstBuf, 0, vPtr, vBytes);
    var cmd = W.encoder['finish']();
    W.encoder = null;
    W.swapView = null;
    W.device['queue']['submit']([cmd]);
  }
});
