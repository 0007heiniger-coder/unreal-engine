// Copyright Call Me Sensei / Unreal Engine Fork Contributors.
// Unreal Engine components governed by LICENSE.txt.
//
// Drop-in Unreal-as-a-Library (UEAL) iOS Objective-C++ Host for Tier 1 Tree-Grown
// UnrealNano (`libue59_core.a` [pbr] or `libue59_scene_core.a` [scene]).
//
// Implements the EXACT public Objective-C / Swift API of UnrealEngineHost.h + UnrealEmbedView.h
// (Engine/Source/Runtime/UnrealEmbed/Public/IOS/) so native Swift/UIKit/SwiftUI and Expo
// (`expo-unreal-embed`) apps can swap a 122 MiB Tier 2 UnrealEngine.xcframework for a
// < 250 KB Tier 1 Tree-Grown UnrealEngine.xcframework with ZERO host app code changes!

#import <Foundation/Foundation.h>
#import <UIKit/UIKit.h>
#import <QuartzCore/QuartzCore.h>
#import <CoreGraphics/CoreGraphics.h>
#import <OpenGLES/EAGL.h>
#import <OpenGLES/ES3/gl.h>
#import <OpenGLES/ES3/glext.h>
#import <mach/mach.h>

#import "UnrealEngineHost.h"
#import "UnrealEmbedView.h"
#include "ue59_grown_manifest.h"

#if defined(UE59_NANO_RUNTIME_SCENE) && UE59_NANO_RUNTIME_SCENE
#include "ue59_scene_abi.h"
#else
#include "ue59_pbr_abi.h"
extern "C" {
int  ue59_init(const char* sel, int w, int h);
void ue59_set_default_fbo(uint32_t fbo);
void ue59_on_context_lost(void);
void ue59_shutdown(void);
int  ue59_load_mesh(int slot, const uint8_t* data, int len);
void ue59_upload_tex_rgba(int slot, int w, int h, const uint8_t* rgba);
void ue59_resize(int w, int h);
void ue59_pointer_drag(float dx, float dy, int lightMode);
void ue59_set_zoom(float delta);
void ue59_set_preset(int p);
void ue59_set_wetness(float w);
void ue59_frame(float dt);
#if UE59_FEAT_SKINNING
int  ue59_load_anim(int slot, const uint8_t* data, int len);
void ue59_set_anims(int qAnim, int mAnim);
#endif
#if UE59_FEAT_LOD
int  ue59_load_mesh_lod(int slot, int lod, const uint8_t* data, int len);
void ue59_set_lod_bias(int bias);
#endif
#if UE59_FEAT_MOTES
void ue59_set_motes(const void* data, int count);
#endif
#if UE59_FEAT_EMBED_BRIDGE
void ue59_set_host_callback(UE59HostEmitFn fn, void* userData);
void ue59_emit_metrics(void);
#endif
}
#endif

// Optional grown zero-dependency side-module hooks (linked only when compiled into the framework)
#if defined(UE59_NANO_HAS_SIDE_PARTICLES) && UE59_NANO_HAS_SIDE_PARTICLES
extern "C" {
void vfx_init(void);
int  vfx_step(float dt);
const void* vfx_get_buffer(void);
}
#endif
#if defined(UE59_NANO_HAS_SIDE_PHYSICS) && UE59_NANO_HAS_SIDE_PHYSICS
extern "C" {
void phys_init(void);
int  phys_step(float dt);
}
#endif
#if defined(UE59_NANO_HAS_SIDE_NET) && UE59_NANO_HAS_SIDE_NET
extern "C" {
void net_init(void);
}
#endif

static double UE59NanoGetResidentMemoryMB(void) {
    struct mach_task_basic_info info;
    mach_msg_type_number_t count = MACH_TASK_BASIC_INFO_COUNT;
    if (task_info(mach_task_self(), MACH_TASK_BASIC_INFO, (task_info_t)&info, &count) == KERN_SUCCESS) {
        return (double)info.resident_size / (1024.0 * 1024.0);
    }
    return 0.0;
}

static NSString *UE59NanoEscapeJson(NSString *input) {
    if (!input) return @"";
    NSMutableString *out = [NSMutableString stringWithCapacity:input.length + 8];
    for (NSUInteger i = 0; i < input.length; ++i) {
        unichar c = [input characterAtIndex:i];
        switch (c) {
            case '"':  [out appendString:@"\\\""]; break;
            case '\\': [out appendString:@"\\\\"]; break;
            case '\n': [out appendString:@"\\n"]; break;
            case '\r': [out appendString:@"\\r"]; break;
            case '\t': [out appendString:@"\\t"]; break;
            default:   [out appendFormat:@"%C", c]; break;
        }
    }
    return out;
}

static NSNumber *UE59NanoParseStrictBool(NSString *payload) {
    if (!payload) return nil;
    NSString *t = [payload stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceAndNewlineCharacterSet]];
    if ([t caseInsensitiveCompare:@"true"] == NSOrderedSame || [t isEqualToString:@"1"]) return @YES;
    if ([t caseInsensitiveCompare:@"false"] == NSOrderedSame || [t isEqualToString:@"0"]) return @NO;
    if ([t hasPrefix:@"{"] && [t hasSuffix:@"}"]) {
        NSString *compact = [[t componentsSeparatedByCharactersInSet:[NSCharacterSet whitespaceAndNewlineCharacterSet]] componentsJoinedByString:@""];
        if ([compact isEqualToString:@"{\"paused\":true}"]) return @YES;
        if ([compact isEqualToString:@"{\"paused\":false}"]) return @NO;
    }
    return nil;
}

@class UE59NanoGLView;

@interface UnrealEngineHost ()
@property (nonatomic, strong) NSMutableDictionary<NSUUID *, UnrealEmbedMessageCallback> *messageListeners;
@property (nonatomic, strong) NSMutableDictionary<NSUUID *, UnrealEmbedReadyCallback> *readyListeners;
@property (nonatomic, strong) NSMutableArray<NSArray<NSString *> *> *pendingMessages;
@property (nonatomic, strong) NSLock *listenerLock;
@property (nonatomic, strong, nullable) NSBundle *assetBundle;
@property (nonatomic, copy) NSString *commandLine;
@property (nonatomic, strong, nullable) UE59NanoGLView *persistentGLView;
@property (nonatomic, weak, nullable) UnrealEmbedView *activeHostView;
@property (nonatomic, assign) BOOL startedFlag;
@property (nonatomic, assign) BOOL readyFlag;
@property (nonatomic, assign) BOOL dispatchReady;
@property (nonatomic, assign) BOOL explicitPaused;
@property (nonatomic, assign) BOOL appInBackground;
@property (nonatomic, assign) BOOL observersRegistered;
@property (nonatomic, assign) double lastFps;
@property (nonatomic, assign) double lastFrameMs;
@property (nonatomic, assign) int currentAnimIndex;
- (void)attachEmbedView:(UnrealEmbedView *)embedView;
- (void)detachEmbedView:(UnrealEmbedView *)embedView autoTrim:(BOOL)autoTrim;
- (void)emitMessageToListenersTarget:(NSString *)target method:(NSString *)method payload:(NSString *)payload;
- (void)dispatchRuntimeMessageOnGLContextTarget:(NSString *)target method:(NSString *)method payload:(NSString *)payload;
- (void)flushPendingMessagesOnGLContext;
- (void)markRuntimeReady;
- (void)updateFrameStatsFps:(double)fps frameMs:(double)frameMs;
@end

// Internal persistent CAEAGLLayer + EAGLContext GLES 3.0 view (reparents seamlessly across UnrealEmbedView mounts!)
@interface UE59NanoGLView : UIView
@property (nonatomic, strong, nullable) EAGLContext *glContext;
@property (nonatomic, strong, nullable) CADisplayLink *displayLink;
@property (nonatomic, assign) GLuint framebuffer;
@property (nonatomic, assign) GLuint colorRenderbuffer;
@property (nonatomic, assign) GLuint depthRenderbuffer;
@property (nonatomic, assign) GLint backingWidth;
@property (nonatomic, assign) GLint backingHeight;
@property (nonatomic, assign) BOOL engineInitialized;
@property (nonatomic, assign) BOOL renderPaused;
@property (nonatomic, assign) CFTimeInterval lastTickTime;
@property (nonatomic, assign) CFTimeInterval lastStatsTime;
@property (nonatomic, assign) int frameCounter;
@property (nonatomic, assign) CGPoint lastTouchPoint;
@property (nonatomic, assign) BOOL trackingTouch;
- (void)ensureGLReadyWithBundle:(nullable NSBundle *)bundle;
- (void)updateDisplayLinkState;
- (void)performTrimMemory;
- (void)performBackgroundFinish;
- (void)performOnGLContext:(dispatch_block_t)block;
@end

#if UE59_FEAT_EMBED_BRIDGE
static void UE59NanoCoreHostEmitThunk(const char *target, const char *method, const char *payload, void *user) {
    (void)user;
    NSString *nsT = target ? [NSString stringWithUTF8String:target] : @"";
    NSString *nsM = method ? [NSString stringWithUTF8String:method] : @"";
    NSString *nsP = payload ? [NSString stringWithUTF8String:payload] : @"";
    [[UnrealEngineHost shared] emitMessageToListenersTarget:nsT method:nsM payload:nsP];
}
#endif

@implementation UE59NanoGLView

+ (Class)layerClass {
    return [CAEAGLLayer class];
}

- (instancetype)initWithFrame:(CGRect)frame {
    self = [super initWithFrame:frame];
    if (self) {
        self.opaque = YES;
        self.backgroundColor = [UIColor colorWithRed:0.03 green:0.04 blue:0.07 alpha:1.0];
        self.multipleTouchEnabled = YES;
        self.contentScaleFactor = [UIScreen mainScreen].scale;

        CAEAGLLayer *eaglLayer = (CAEAGLLayer *)self.layer;
        eaglLayer.opaque = YES;
        eaglLayer.contentsScale = self.contentScaleFactor;
        eaglLayer.drawableProperties = @{
            kEAGLDrawablePropertyRetainedBacking: @NO,
            kEAGLDrawablePropertyColorFormat: kEAGLColorFormatRGBA8,
        };
    }
    return self;
}

- (void)dealloc {
    [self.displayLink invalidate];
    self.displayLink = nil;
    if (self.glContext) {
        [EAGLContext setCurrentContext:self.glContext];
        if (self.engineInitialized) {
#if defined(UE59_NANO_RUNTIME_SCENE) && UE59_NANO_RUNTIME_SCENE
            ue59s_dispose();
#else
            ue59_shutdown();
#endif
            self.engineInitialized = NO;
        }
        [self destroyFramebuffer];
        if ([EAGLContext currentContext] == self.glContext) {
            [EAGLContext setCurrentContext:nil];
        }
    }
}

- (void)destroyFramebuffer {
    if (_depthRenderbuffer) {
        glDeleteRenderbuffers(1, &_depthRenderbuffer);
        _depthRenderbuffer = 0;
    }
    if (_colorRenderbuffer) {
        glDeleteRenderbuffers(1, &_colorRenderbuffer);
        _colorRenderbuffer = 0;
    }
    if (_framebuffer) {
        glDeleteFramebuffers(1, &_framebuffer);
        _framebuffer = 0;
    }
    _backingWidth = 0;
    _backingHeight = 0;
}

- (BOOL)createOrResizeFramebuffer {
    if (!self.glContext) return NO;
    if ([UIApplication sharedApplication].applicationState == UIApplicationStateBackground) {
        return NO;
    }

    GLint expectedW = (GLint)lround(CGRectGetWidth(self.bounds) * self.contentScaleFactor);
    GLint expectedH = (GLint)lround(CGRectGetHeight(self.bounds) * self.contentScaleFactor);
    if (expectedW <= 0 || expectedH <= 0) {
        return NO;
    }
    if (_framebuffer != 0 && _colorRenderbuffer != 0 && _depthRenderbuffer != 0
        && _backingWidth == expectedW && _backingHeight == expectedH) {
        [EAGLContext setCurrentContext:self.glContext];
        return YES;
    }

    [EAGLContext setCurrentContext:self.glContext];

    if (!_framebuffer) {
        glGenFramebuffers(1, &_framebuffer);
    }
    glBindFramebuffer(GL_FRAMEBUFFER, _framebuffer);

    if (!_colorRenderbuffer) {
        glGenRenderbuffers(1, &_colorRenderbuffer);
    }
    glBindRenderbuffer(GL_RENDERBUFFER, _colorRenderbuffer);
    CAEAGLLayer *eaglLayer = (CAEAGLLayer *)self.layer;
    eaglLayer.contentsScale = self.contentScaleFactor;
    if (![self.glContext renderbufferStorage:GL_RENDERBUFFER fromDrawable:eaglLayer]) {
        return NO;
    }

    GLint w = 0, h = 0;
    glGetRenderbufferParameteriv(GL_RENDERBUFFER, GL_RENDERBUFFER_WIDTH, &w);
    glGetRenderbufferParameteriv(GL_RENDERBUFFER, GL_RENDERBUFFER_HEIGHT, &h);
    if (w <= 0 || h <= 0) {
        return NO;
    }

    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, _colorRenderbuffer);

    if (!_depthRenderbuffer) {
        glGenRenderbuffers(1, &_depthRenderbuffer);
    }
    glBindRenderbuffer(GL_RENDERBUFFER, _depthRenderbuffer);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, w, h);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, _depthRenderbuffer);

    GLenum status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
    if (status != GL_FRAMEBUFFER_COMPLETE) {
        return NO;
    }

    _backingWidth = w;
    _backingHeight = h;
    return YES;
}

#if !defined(UE59_NANO_RUNTIME_SCENE) || !UE59_NANO_RUNTIME_SCENE
- (void)uploadBundledTextureFromBundle:(NSBundle *)bundle slot:(int)slot relPath:(NSString *)relPath {
    NSString *fullPath = [bundle.resourcePath stringByAppendingPathComponent:relPath];
    UIImage *img = [UIImage imageWithContentsOfFile:fullPath];
    if (!img || !img.CGImage) return;
    CGImageRef cgImg = img.CGImage;
    size_t w = CGImageGetWidth(cgImg);
    size_t h = CGImageGetHeight(cgImg);
    if (w == 0 || h == 0 || w > 4096 || h > 4096) return;
    NSMutableData *rgba = [NSMutableData dataWithLength:w * h * 4];
    CGColorSpaceRef cs = CGColorSpaceCreateDeviceRGB();
    CGContextRef ctx = CGBitmapContextCreate(
        rgba.mutableBytes, w, h, 8, w * 4, cs,
        (uint32_t)kCGImageAlphaPremultipliedLast | (uint32_t)kCGBitmapByteOrder32Big);
    CGColorSpaceRelease(cs);
    if (!ctx) return;
    CGContextDrawImage(ctx, CGRectMake(0, 0, (CGFloat)w, (CGFloat)h), cgImg);
    CGContextRelease(ctx);
    ue59_upload_tex_rgba(slot, (int)w, (int)h, (const uint8_t *)rgba.bytes);
}

- (void)loadBundledPBRAssetsFromBundle:(NSBundle *)bundle {
    if (!bundle) return;
    NSString *resRoot = bundle.resourcePath;
    if (!resRoot) return;

    auto loadMeshLod = [&](int slot, int lod, NSString *relPath) {
        NSData *d = [NSData dataWithContentsOfFile:[resRoot stringByAppendingPathComponent:relPath]];
        if (!d || d.length == 0) return;
#if UE59_FEAT_LOD
        ue59_load_mesh_lod(slot, lod, (const uint8_t *)d.bytes, (int)d.length);
#else
        if (lod == 0) ue59_load_mesh(slot, (const uint8_t *)d.bytes, (int)d.length);
#endif
    };
    loadMeshLod(0, 0, @"assets/quinn.ue59mesh");
    loadMeshLod(0, 1, @"assets/quinn_lod1.ue59mesh");
    loadMeshLod(0, 2, @"assets/quinn_lod2.ue59mesh");
    loadMeshLod(1, 0, @"assets/manny.ue59mesh");
    loadMeshLod(1, 1, @"assets/manny_lod1.ue59mesh");
    loadMeshLod(1, 2, @"assets/manny_lod2.ue59mesh");

#if UE59_FEAT_SKINNING
    NSArray<NSString *> *anims = @[@"assets/idle.ue59anim", @"assets/attack.ue59anim", @"assets/jog.ue59anim"];
    for (int i = 0; i < (int)anims.count; ++i) {
        NSData *d = [NSData dataWithContentsOfFile:[resRoot stringByAppendingPathComponent:anims[i]]];
        if (d && d.length > 0) {
            ue59_load_anim(i, (const uint8_t *)d.bytes, (int)d.length);
        }
    }
#endif

    NSArray<NSString *> *texNames = @[
        @"assets/quinn_01_d.webp", @"assets/quinn_01_n.webp", @"assets/quinn_01_mra.webp",
        @"assets/quinn_02_d.webp", @"assets/quinn_02_n.webp", @"assets/quinn_02_mra.webp",
        @"assets/manny_01_d.webp", @"assets/manny_01_n.webp", @"assets/manny_01_mra.webp",
        @"assets/manny_02_d.webp", @"assets/manny_02_n.webp", @"assets/manny_02_mra.webp",
    ];
    for (int i = 0; i < (int)texNames.count; ++i) {
        [self uploadBundledTextureFromBundle:bundle slot:i relPath:texNames[i]];
    }
}
#endif

- (void)ensureGLReadyWithBundle:(nullable NSBundle *)bundle {
    if (CGRectGetWidth(self.bounds) < 1.0 || CGRectGetHeight(self.bounds) < 1.0) {
        return;
    }
    if ([UIApplication sharedApplication].applicationState == UIApplicationStateBackground) {
        return;
    }
    if (!self.glContext) {
        self.glContext = [[EAGLContext alloc] initWithAPI:kEAGLRenderingAPIOpenGLES3];
        if (!self.glContext) {
            return;
        }
    }
    if (![self createOrResizeFramebuffer]) {
        return;
    }

    if (!self.engineInitialized) {
#if defined(UE59_NANO_HAS_SIDE_PARTICLES) && UE59_NANO_HAS_SIDE_PARTICLES
        vfx_init();
#endif
#if defined(UE59_NANO_HAS_SIDE_PHYSICS) && UE59_NANO_HAS_SIDE_PHYSICS
        phys_init();
#endif
#if defined(UE59_NANO_HAS_SIDE_NET) && UE59_NANO_HAS_SIDE_NET
        net_init();
#endif

#if defined(UE59_NANO_RUNTIME_SCENE) && UE59_NANO_RUNTIME_SCENE
        ue59s_set_default_fbo(_framebuffer);
#if UE59_FEAT_EMBED_BRIDGE
        ue59s_set_host_callback(UE59NanoCoreHostEmitThunk, nullptr);
#endif
        int rc = ue59s_init(nullptr, _backingWidth, _backingHeight, 512);
        if (rc >= 0) {
            self.engineInitialized = YES;
            [[UnrealEngineHost shared] flushPendingMessagesOnGLContext];
            [[UnrealEngineHost shared] markRuntimeReady];
        }
#else
        ue59_set_default_fbo(_framebuffer);
#if UE59_FEAT_EMBED_BRIDGE
        ue59_set_host_callback(UE59NanoCoreHostEmitThunk, nullptr);
#endif
        int rc = ue59_init(nullptr, _backingWidth, _backingHeight);
        if (rc >= 0) {
            self.engineInitialized = YES;
            NSBundle *resolvedBundle = bundle ?: [NSBundle bundleForClass:[UnrealEngineHost class]];
            [self loadBundledPBRAssetsFromBundle:resolvedBundle];
            [[UnrealEngineHost shared] flushPendingMessagesOnGLContext];
            [[UnrealEngineHost shared] markRuntimeReady];
        }
#endif
    } else {
#if defined(UE59_NANO_RUNTIME_SCENE) && UE59_NANO_RUNTIME_SCENE
        ue59s_set_default_fbo(_framebuffer);
        ue59s_resize(_backingWidth, _backingHeight);
#else
        ue59_set_default_fbo(_framebuffer);
        ue59_resize(_backingWidth, _backingHeight);
#endif
    }

    [self updateDisplayLinkState];
}

- (void)layoutSubviews {
    [super layoutSubviews];
    if (self.window != nil && CGRectGetWidth(self.bounds) >= 1.0 && CGRectGetHeight(self.bounds) >= 1.0) {
        [self ensureGLReadyWithBundle:[UnrealEngineHost shared].assetBundle];
    }
}

- (void)updateDisplayLinkState {
    BOOL shouldRun = self.engineInitialized
        && self.window != nil
        && !self.renderPaused
        && ![UnrealEngineHost shared].explicitPaused
        && ![UnrealEngineHost shared].appInBackground
        && ([UIApplication sharedApplication].applicationState != UIApplicationStateBackground);

    if (shouldRun) {
        if (!self.displayLink) {
            self.displayLink = [CADisplayLink displayLinkWithTarget:self selector:@selector(onDisplayLink:)];
            [self.displayLink addToRunLoop:[NSRunLoop mainRunLoop] forMode:NSRunLoopCommonModes];
            self.lastTickTime = CACurrentMediaTime();
            self.lastStatsTime = self.lastTickTime;
            self.frameCounter = 0;
        }
        self.displayLink.paused = NO;
    } else if (self.displayLink) {
        self.displayLink.paused = YES;
    }
}

- (void)onDisplayLink:(CADisplayLink *)link {
    if (!self.engineInitialized || !self.glContext || !_framebuffer || self.window == nil) {
        return;
    }
    if ([UnrealEngineHost shared].explicitPaused
        || [UnrealEngineHost shared].appInBackground
        || [UIApplication sharedApplication].applicationState == UIApplicationStateBackground) {
        link.paused = YES;
        return;
    }

    CFTimeInterval now = link.timestamp > 0 ? link.timestamp : CACurrentMediaTime();
    float dt = (self.lastTickTime > 0) ? (float)(now - self.lastTickTime) : 0.01667f;
    if (dt < 0.001f) dt = 0.001f;
    if (dt > 0.05f) dt = 0.05f;
    self.lastTickTime = now;

    [EAGLContext setCurrentContext:self.glContext];
    glBindFramebuffer(GL_FRAMEBUFFER, _framebuffer);

#if defined(UE59_NANO_HAS_SIDE_PHYSICS) && UE59_NANO_HAS_SIDE_PHYSICS
    phys_step(dt);
#endif
#if defined(UE59_NANO_HAS_SIDE_PARTICLES) && UE59_NANO_HAS_SIDE_PARTICLES && (!defined(UE59_NANO_RUNTIME_SCENE) || !UE59_NANO_RUNTIME_SCENE) && UE59_FEAT_MOTES
    int nMotes = vfx_step(dt);
    if (nMotes > 0) {
        ue59_set_motes(vfx_get_buffer(), nMotes);
    }
#endif

#if defined(UE59_NANO_RUNTIME_SCENE) && UE59_NANO_RUNTIME_SCENE
    ue59s_render(dt);
#else
    ue59_frame(dt);
#endif

    glBindRenderbuffer(GL_RENDERBUFFER, _colorRenderbuffer);
    [self.glContext presentRenderbuffer:GL_RENDERBUFFER];

    self.frameCounter++;
    CFTimeInterval elapsed = now - self.lastStatsTime;
    if (elapsed >= 1.0) {
        double ms = (elapsed * 1000.0) / (double)MAX(1, self.frameCounter);
        double fps = ms > 0.0 ? (1000.0 / ms) : 0.0;
        [[UnrealEngineHost shared] updateFrameStatsFps:fps frameMs:ms];
        self.frameCounter = 0;
        self.lastStatsTime = now;
    }
}

- (void)performOnGLContext:(dispatch_block_t)block {
    if (!block) return;
    dispatch_block_t run = ^{
        if (self.glContext && self.engineInitialized) {
            [EAGLContext setCurrentContext:self.glContext];
            block();
        }
    };
    if ([NSThread isMainThread]) {
        run();
    } else {
        dispatch_async(dispatch_get_main_queue(), run);
    }
}

- (void)performTrimMemory {
    [self performOnGLContext:^{
        glFlush();
    }];
}

- (void)performBackgroundFinish {
    if (self.glContext && self.engineInitialized) {
        [EAGLContext setCurrentContext:self.glContext];
        glFinish();
    }
}

- (void)touchesBegan:(NSSet<UITouch *> *)touches withEvent:(UIEvent *)event {
    [super touchesBegan:touches withEvent:event];
    UITouch *t = [touches anyObject];
    if (t) {
        self.lastTouchPoint = [t locationInView:self];
        self.trackingTouch = YES;
    }
}

- (void)touchesMoved:(NSSet<UITouch *> *)touches withEvent:(UIEvent *)event {
    [super touchesMoved:touches withEvent:event];
    if (!self.trackingTouch) return;
    UITouch *t = [touches anyObject];
    if (!t) return;
    CGPoint pt = [t locationInView:self];
    CGFloat scale = self.contentScaleFactor;
    float dx = (float)((pt.x - self.lastTouchPoint.x) * scale);
    float dy = (float)((pt.y - self.lastTouchPoint.y) * scale);
    self.lastTouchPoint = pt;
#if !defined(UE59_NANO_RUNTIME_SCENE) || !UE59_NANO_RUNTIME_SCENE
    [self performOnGLContext:^{
        ue59_pointer_drag(dx, dy, 0);
    }];
#else
    (void)dx;
    (void)dy;
#endif
}

- (void)touchesEnded:(NSSet<UITouch *> *)touches withEvent:(UIEvent *)event {
    [super touchesEnded:touches withEvent:event];
    self.trackingTouch = NO;
}

- (void)touchesCancelled:(NSSet<UITouch *> *)touches withEvent:(UIEvent *)event {
    [super touchesCancelled:touches withEvent:event];
    self.trackingTouch = NO;
}

@end

@implementation UnrealEngineHost

+ (instancetype)shared {
    static UnrealEngineHost *instance = nil;
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{
        instance = [[UnrealEngineHost alloc] initPrivate];
    });
    return instance;
}

- (instancetype)initPrivate {
    self = [super init];
    if (self) {
        _messageListeners = [[NSMutableDictionary alloc] init];
        _readyListeners = [[NSMutableDictionary alloc] init];
        _pendingMessages = [[NSMutableArray alloc] init];
        _listenerLock = [[NSLock alloc] init];
        _commandLine = @"";
        _startedFlag = NO;
        _readyFlag = NO;
        _dispatchReady = NO;
        _explicitPaused = NO;
        _appInBackground = NO;
        _observersRegistered = NO;
        _lastFps = 0.0;
        _lastFrameMs = 0.0;
        _currentAnimIndex = 0;
    }
    return self;
}

- (void)dealloc {
    [[NSNotificationCenter defaultCenter] removeObserver:self];
}

- (void)registerObserversIfNeeded {
    if (self.observersRegistered) return;
    self.observersRegistered = YES;
    NSNotificationCenter *nc = [NSNotificationCenter defaultCenter];
    [nc addObserver:self selector:@selector(onWillResignActive) name:UIApplicationWillResignActiveNotification object:nil];
    [nc addObserver:self selector:@selector(onDidEnterBackground) name:UIApplicationDidEnterBackgroundNotification object:nil];
    [nc addObserver:self selector:@selector(onWillEnterForeground) name:UIApplicationWillEnterForegroundNotification object:nil];
    [nc addObserver:self selector:@selector(onDidBecomeActive) name:UIApplicationDidBecomeActiveNotification object:nil];
    [nc addObserver:self selector:@selector(onDidReceiveMemoryWarning) name:UIApplicationDidReceiveMemoryWarningNotification object:nil];
}

- (void)startIfNeededWithCommandLine:(nullable NSString *)commandLine bundle:(nullable NSBundle *)assetBundle {
    dispatch_block_t work = ^{
        [self registerObserversIfNeeded];
        self.appInBackground = ([UIApplication sharedApplication].applicationState == UIApplicationStateBackground);
        if (commandLine.length > 0) {
            self.commandLine = commandLine;
        }
        if (assetBundle) {
            self.assetBundle = assetBundle;
        } else if (!self.assetBundle) {
            self.assetBundle = [NSBundle bundleForClass:[UnrealEngineHost class]];
        }
        if (!self.persistentGLView) {
            self.persistentGLView = [[UE59NanoGLView alloc] initWithFrame:CGRectZero];
            self.persistentGLView.autoresizingMask = UIViewAutoresizingFlexibleWidth | UIViewAutoresizingFlexibleHeight;
        }
        self.startedFlag = YES;
    };
    if ([NSThread isMainThread]) {
        work();
    } else {
        dispatch_async(dispatch_get_main_queue(), work);
    }
}

- (BOOL)isStarted {
    return self.startedFlag;
}

- (BOOL)isReady {
    return self.readyFlag;
}

- (NSString *)buildRuntimeMetricsJson {
    double usedMB = UE59NanoGetResidentMemoryMB();
#if defined(UE59_NANO_RUNTIME_SCENE) && UE59_NANO_RUNTIME_SCENE
    const char *rtName = "scene";
    uint32_t featMask = ue59s_get_feature_mask();
#else
    const char *rtName = "pbr";
    uint32_t featMask =
        (UE59_FEAT_SHADOWS ? (1u << 0) : 0u) |
        (UE59_FEAT_BLOOM ? (1u << 1) : 0u) |
        (UE59_FEAT_MOTES ? (1u << 2) : 0u) |
        (UE59_FEAT_EMBED_BRIDGE ? (1u << 3) : 0u) |
        (UE59_FEAT_SKINNING ? (1u << 4) : 0u) |
        (UE59_FEAT_PLANAR_REFL ? (1u << 5) : 0u) |
        (UE59_FEAT_LOD ? (1u << 6) : 0u);
#endif
    uint32_t sideMask = 0u;
#if (defined(UE59_NANO_HAS_SIDE_PARTICLES) && UE59_NANO_HAS_SIDE_PARTICLES) || (defined(UE59_NANO_HAS_SIDE_VFX_BILLBOARDS) && UE59_NANO_HAS_SIDE_VFX_BILLBOARDS)
    sideMask |= (1u << 0);
#endif
#if defined(UE59_NANO_HAS_SIDE_PHYSICS) && UE59_NANO_HAS_SIDE_PHYSICS
    sideMask |= (1u << 1);
#endif
#if defined(UE59_NANO_HAS_SIDE_NET) && UE59_NANO_HAS_SIDE_NET
    sideMask |= (1u << 2);
#endif
#if defined(UE59_NANO_HAS_SIDE_AUDIO) && UE59_NANO_HAS_SIDE_AUDIO
    sideMask |= (1u << 3);
#endif
#if (defined(UE59_NANO_HAS_SIDE_SPRING) && UE59_NANO_HAS_SIDE_SPRING) || (defined(UE59_NANO_HAS_SIDE_CLOTH) && UE59_NANO_HAS_SIDE_CLOTH)
    sideMask |= (1u << 4);
#endif
    return [NSString stringWithFormat:
        @"{\"platform\":\"ios\",\"tier\":\"TIER_1_NANO_GROWN\",\"runtime\":\"%s\",\"rhi\":\"GLES3\","
         "\"fps\":%.1f,\"frameMs\":%.2f,\"usedMB\":%.1f,\"paused\":%s,\"featureMask\":%u,\"sideModulesMask\":%u}",
        rtName,
        self.lastFps,
        self.lastFrameMs,
        usedMB,
        self.explicitPaused ? "true" : "false",
        featMask,
        sideMask];
}

- (void)dispatchRuntimeMessageOnGLContextTarget:(NSString *)safeTarget method:(NSString *)safeMethod payload:(NSString *)safePayload {
    (void)safeTarget;
#if defined(UE59_NANO_RUNTIME_SCENE) && UE59_NANO_RUNTIME_SCENE
    if ([safeMethod caseInsensitiveCompare:@"setBloom"] == NSOrderedSame) {
#if UE59_FEAT_BLOOM
        NSArray<NSString *> *parts = [safePayload componentsSeparatedByString:@","];
        float thr = parts.count > 0 ? parts[0].floatValue : 0.85f;
        float inten = parts.count > 1 ? parts[1].floatValue : 0.25f;
        ue59s_set_bloom(thr, inten);
#endif
    } else if ([safeMethod caseInsensitiveCompare:@"setLodBias"] == NSOrderedSame) {
#if UE59_FEAT_LOD
        NSArray<NSString *> *parts = [safePayload componentsSeparatedByString:@","];
        float scale = parts.count > 0 ? parts[0].floatValue : 1.0f;
        int forced = parts.count > 1 ? parts[1].intValue : -1;
        ue59s_set_lod_bias(scale, forced);
#endif
    } else if ([safeMethod caseInsensitiveCompare:@"emitMetrics"] == NSOrderedSame) {
#if UE59_FEAT_EMBED_BRIDGE
        ue59s_emit_metrics();
#endif
    }
#else
    if ([safeMethod caseInsensitiveCompare:@"setPreset"] == NSOrderedSame) {
        ue59_set_preset(safePayload.intValue);
    } else if ([safeMethod caseInsensitiveCompare:@"setWetness"] == NSOrderedSame) {
        ue59_set_wetness(safePayload.floatValue);
    } else if ([safeMethod caseInsensitiveCompare:@"setZoom"] == NSOrderedSame) {
        ue59_set_zoom(safePayload.floatValue);
    } else if ([safeMethod caseInsensitiveCompare:@"setLodBias"] == NSOrderedSame) {
#if UE59_FEAT_LOD
        ue59_set_lod_bias(safePayload.intValue);
#endif
    } else if ([safeMethod caseInsensitiveCompare:@"setAnim"] == NSOrderedSame || [safeMethod caseInsensitiveCompare:@"setAnims"] == NSOrderedSame) {
#if UE59_FEAT_SKINNING
        NSString *low = safePayload.lowercaseString;
        int idx = self.currentAnimIndex;
        if ([low containsString:@"idle"]) idx = 0;
        else if ([low containsString:@"attack"] || [low containsString:@"wave"] || [low containsString:@"jump"]) idx = 1;
        else if ([low containsString:@"jog"] || [low containsString:@"run"] || [low containsString:@"walk"]) idx = 2;
        else idx = safePayload.intValue;
        if (idx < 0) idx = 0;
        if (idx > 2) idx = 2;
        self.currentAnimIndex = idx;
        ue59_set_anims(idx, idx);
#endif
    } else if ([safeMethod caseInsensitiveCompare:@"emitMetrics"] == NSOrderedSame) {
#if UE59_FEAT_EMBED_BRIDGE
        ue59_emit_metrics();
#endif
    }
#endif
}

- (void)flushPendingMessagesOnGLContext {
    NSArray<NSArray<NSString *> *> *queued = nil;
    [self.listenerLock lock];
    self.dispatchReady = YES;
    if (self.pendingMessages.count > 0) {
        queued = [self.pendingMessages copy];
        [self.pendingMessages removeAllObjects];
    }
    [self.listenerLock unlock];
    for (NSArray<NSString *> *entry in queued) {
        if (entry.count == 3) {
            [self dispatchRuntimeMessageOnGLContextTarget:entry[0] method:entry[1] payload:entry[2]];
        }
    }
}

- (void)sendMessageToUnreal:(NSString *)target method:(NSString *)method payload:(NSString *)payload {
    NSString *safeTarget = target ?: @"";
    NSString *safeMethod = method ?: @"";
    NSString *safePayload = payload ?: @"";

    if ([safeTarget caseInsensitiveCompare:@"__embed"] == NSOrderedSame) {
        if ([safeMethod caseInsensitiveCompare:@"ping"] == NSOrderedSame) {
            [self emitMessageToListenersTarget:@"__embed" method:@"pong" payload:[self buildRuntimeMetricsJson]];
            return;
        }
        if ([safeMethod caseInsensitiveCompare:@"getMetrics"] == NSOrderedSame) {
            [self emitMessageToListenersTarget:@"__embed" method:@"metrics" payload:[self buildRuntimeMetricsJson]];
#if UE59_FEAT_EMBED_BRIDGE
            [self.persistentGLView performOnGLContext:^{
#if defined(UE59_NANO_RUNTIME_SCENE) && UE59_NANO_RUNTIME_SCENE
                ue59s_emit_metrics();
#else
                ue59_emit_metrics();
#endif
            }];
#endif
            return;
        }
        if ([safeMethod caseInsensitiveCompare:@"trimMemory"] == NSOrderedSame) {
            [self trimMemory];
            [self emitMessageToListenersTarget:@"__embed" method:@"memoryTrimmed" payload:[self buildRuntimeMetricsJson]];
            return;
        }
        if ([safeMethod caseInsensitiveCompare:@"setPause"] == NSOrderedSame) {
            NSNumber *parsed = UE59NanoParseStrictBool(safePayload);
            if (!parsed) {
                NSString *err = [NSString stringWithFormat:@"{\"method\":\"setPause\",\"error\":\"invalid_boolean_payload\",\"payload\":\"%@\"}", UE59NanoEscapeJson(safePayload)];
                [self emitMessageToListenersTarget:@"__embed" method:@"error" payload:err];
                return;
            }
            [self setRenderingPaused:parsed.boolValue];
            [self emitMessageToListenersTarget:@"__embed" method:@"pauseChanged" payload:self.explicitPaused ? @"{\"paused\":true}" : @"{\"paused\":false}"];
            return;
        }
    }

    // Queue startup messages (bounded FIFO cap 128) atomically until GL context + Nano runtime initialize!
    BOOL readyNow = NO;
    [self.listenerLock lock];
    readyNow = self.dispatchReady;
    if (!readyNow) {
        if (self.pendingMessages.count >= 128) {
            [self.pendingMessages removeObjectAtIndex:0];
        }
        [self.pendingMessages addObject:@[safeTarget, safeMethod, safePayload]];
    }
    [self.listenerLock unlock];
    if (!readyNow) {
        return;
    }

    [self.persistentGLView performOnGLContext:^{
        [self dispatchRuntimeMessageOnGLContextTarget:safeTarget method:safeMethod payload:safePayload];
    }];
}

- (void)setRenderingPaused:(BOOL)paused {
    dispatch_block_t work = ^{
        self.explicitPaused = paused;
        self.persistentGLView.renderPaused = paused;
        [self.persistentGLView updateDisplayLinkState];
    };
    if ([NSThread isMainThread]) {
        work();
    } else {
        dispatch_async(dispatch_get_main_queue(), work);
    }
}

- (void)trimMemory {
    [self.persistentGLView performTrimMemory];
}

- (id)addMessageListener:(UnrealEmbedMessageCallback)callback {
    NSUUID *token = [NSUUID UUID];
    if (callback) {
        [self.listenerLock lock];
        self.messageListeners[token] = [callback copy];
        [self.listenerLock unlock];
    }
    return token;
}

- (void)removeMessageListener:(id)token {
    if ([token isKindOfClass:[NSUUID class]]) {
        [self.listenerLock lock];
        [self.messageListeners removeObjectForKey:(NSUUID *)token];
        [self.listenerLock unlock];
    }
}

- (id)addReadyListener:(UnrealEmbedReadyCallback)callback {
    NSUUID *token = [NSUUID UUID];
    if (!callback) return token;
    UnrealEmbedReadyCallback copied = [callback copy];
    BOOL fireNow = NO;
    [self.listenerLock lock];
    self.readyListeners[token] = copied;
    fireNow = self.readyFlag;
    [self.listenerLock unlock];
    if (fireNow) {
        dispatch_async(dispatch_get_main_queue(), ^{
            [self.listenerLock lock];
            BOOL stillPresent = (self.readyListeners[token] != nil);
            [self.listenerLock unlock];
            if (stillPresent) {
                copied();
            }
        });
    }
    return token;
}

- (void)removeReadyListener:(id)token {
    if ([token isKindOfClass:[NSUUID class]]) {
        [self.listenerLock lock];
        [self.readyListeners removeObjectForKey:(NSUUID *)token];
        [self.listenerLock unlock];
    }
}

- (void)emitMessageToListenersTarget:(NSString *)target method:(NSString *)method payload:(NSString *)payload {
    [self.listenerLock lock];
    NSArray<UnrealEmbedMessageCallback> *snapshot = [self.messageListeners.allValues copy];
    [self.listenerLock unlock];
    if (snapshot.count == 0) return;
    dispatch_async(dispatch_get_main_queue(), ^{
        for (UnrealEmbedMessageCallback cb in snapshot) {
            cb(target, method, payload);
        }
    });
}

- (void)markRuntimeReady {
    NSArray<UnrealEmbedReadyCallback> *snapshot = nil;
    BOOL first = NO;
    [self.listenerLock lock];
    if (!self.readyFlag) {
        self.readyFlag = YES;
        first = YES;
        snapshot = [self.readyListeners.allValues copy];
    }
    [self.listenerLock unlock];
    if (first) {
        dispatch_async(dispatch_get_main_queue(), ^{
            for (UnrealEmbedReadyCallback cb in snapshot) {
                cb();
            }
        });
        [self emitMessageToListenersTarget:@"__embed" method:@"ready" payload:[self buildRuntimeMetricsJson]];
    }
}

- (void)updateFrameStatsFps:(double)fps frameMs:(double)frameMs {
    self.lastFps = fps;
    self.lastFrameMs = frameMs;
}

- (void)attachEmbedView:(UnrealEmbedView *)embedView {
    [self startIfNeededWithCommandLine:embedView.extraCommandLine bundle:nil];
    self.activeHostView = embedView;
    if (self.persistentGLView.superview != embedView) {
        [self.persistentGLView removeFromSuperview];
        self.persistentGLView.frame = embedView.bounds;
        [embedView insertSubview:self.persistentGLView atIndex:0];
    }
    self.persistentGLView.renderPaused = embedView.isRenderingPaused || self.explicitPaused;
    [self.persistentGLView ensureGLReadyWithBundle:self.assetBundle];
}

- (void)detachEmbedView:(UnrealEmbedView *)embedView autoTrim:(BOOL)autoTrim {
    if (self.activeHostView == embedView) {
        self.persistentGLView.renderPaused = YES;
        [self.persistentGLView updateDisplayLinkState];
        if (autoTrim) {
            [self.persistentGLView performTrimMemory];
        }
        [self.persistentGLView removeFromSuperview];
        self.activeHostView = nil;
    }
}

- (void)onWillResignActive {
    self.appInBackground = YES;
    [self.persistentGLView updateDisplayLinkState];
}

- (void)onDidEnterBackground {
    self.appInBackground = YES;
    [self.persistentGLView updateDisplayLinkState];
    [self.persistentGLView performBackgroundFinish];
}

- (void)onWillEnterForeground {
    self.appInBackground = NO;
    [self.persistentGLView updateDisplayLinkState];
}

- (void)onDidBecomeActive {
    self.appInBackground = NO;
    [self.persistentGLView updateDisplayLinkState];
}

- (void)onDidReceiveMemoryWarning {
    [self.persistentGLView performTrimMemory];
}

@end

@interface UnrealEmbedView ()
@property (nonatomic, strong, nullable) id hostMessageToken;
@property (nonatomic, strong, nullable) id hostReadyToken;
@end

@implementation UnrealEmbedView

- (instancetype)initWithFrame:(CGRect)frame {
    self = [super initWithFrame:frame];
    if (self) {
        _extraCommandLine = @"";
        _renderingPaused = NO;
        _autoTrimOnDetach = YES;
        self.backgroundColor = [UIColor colorWithRed:0.03 green:0.04 blue:0.07 alpha:1.0];
    }
    return self;
}

- (instancetype)initWithCoder:(NSCoder *)coder {
    self = [super initWithCoder:coder];
    if (self) {
        _extraCommandLine = @"";
        _renderingPaused = NO;
        _autoTrimOnDetach = YES;
    }
    return self;
}

- (void)dealloc {
    [self detachListeners];
}

- (void)attachListeners {
    UnrealEngineHost *host = [UnrealEngineHost shared];
    if (!self.hostMessageToken && self.onMessage) {
        __weak UnrealEmbedView *weakSelf = self;
        self.hostMessageToken = [host addMessageListener:^(NSString *t, NSString *m, NSString *p) {
            UnrealEmbedMessageCallback cb = weakSelf.onMessage;
            if (cb) cb(t, m, p);
        }];
    }
    if (!self.hostReadyToken && self.onReady) {
        __weak UnrealEmbedView *weakSelf = self;
        self.hostReadyToken = [host addReadyListener:^{
            UnrealEmbedReadyCallback cb = weakSelf.onReady;
            if (cb) cb();
        }];
    }
}

- (void)detachListeners {
    UnrealEngineHost *host = [UnrealEngineHost shared];
    if (self.hostMessageToken) {
        [host removeMessageListener:self.hostMessageToken];
        self.hostMessageToken = nil;
    }
    if (self.hostReadyToken) {
        [host removeReadyListener:self.hostReadyToken];
        self.hostReadyToken = nil;
    }
}

- (void)setOnMessage:(UnrealEmbedMessageCallback)onMessage {
    _onMessage = [onMessage copy];
    if (self.hostMessageToken) {
        [[UnrealEngineHost shared] removeMessageListener:self.hostMessageToken];
        self.hostMessageToken = nil;
    }
    if (self.window != nil && _onMessage) {
        [self attachListeners];
    }
}

- (void)setOnReady:(UnrealEmbedReadyCallback)onReady {
    _onReady = [onReady copy];
    if (self.hostReadyToken) {
        [[UnrealEngineHost shared] removeReadyListener:self.hostReadyToken];
        self.hostReadyToken = nil;
    }
    if (self.window != nil && _onReady) {
        [self attachListeners];
    }
}

- (void)setRenderingPaused:(BOOL)renderingPaused {
    _renderingPaused = renderingPaused;
    [[UnrealEngineHost shared] setRenderingPaused:renderingPaused];
}

- (void)postMessage:(NSString *)target method:(NSString *)method payload:(NSString *)payload {
    [[UnrealEngineHost shared] sendMessageToUnreal:target method:method payload:payload];
}

- (void)didMoveToWindow {
    [super didMoveToWindow];
    if (self.window != nil) {
        [self attachListeners];
        [[UnrealEngineHost shared] attachEmbedView:self];
    } else {
        [self detachListeners];
        [[UnrealEngineHost shared] detachEmbedView:self autoTrim:self.autoTrimOnDetach];
    }
}

- (void)layoutSubviews {
    [super layoutSubviews];
    if (self.window != nil && CGRectGetWidth(self.bounds) >= 1.0 && CGRectGetHeight(self.bounds) >= 1.0) {
        [[UnrealEngineHost shared] attachEmbedView:self];
    }
}

@end
