/* Copyright 2026 Planck Contributors. Licensed under Apache-2.0. */
/* macOS Objective-C ARC Metal/QuartzCore/IOSurface shim:
 * - mach_absolute_time nanosecond clock
 * - MTLCopyAllDevices GPU enumeration
 * - CAMetalLayer / IOSurface zero-copy direct-to-display & HDR10 EDR presenter
 * - Metal PyroWave 4-stage compute shader decoder (`pkg/pyrowave/shaders/msl/decode.metal`) */

#import "darwin_io_shim.h"

#ifdef __APPLE__

#import <AppKit/AppKit.h>
#import <CoreGraphics/CoreGraphics.h>
#import <Foundation/Foundation.h>
#import <IOSurface/IOSurface.h>
#import <Metal/Metal.h>
#import <QuartzCore/QuartzCore.h>
#import <mach/mach_time.h>
#import <pthread.h>
#import <stdatomic.h>
#import <stdlib.h>
#import <string.h>

#import "darwin_drawable.h"
#import "darwin_present_msl.h"

_Static_assert(sizeof(planck_darwin_pyro_params_t) == 80, "MetalPyroParams must match decode.metal struct Params (80 bytes)");
_Static_assert(sizeof(planck_darwin_pyro_rec_t) == 16, "CPyroRec must be 16 bytes (uint4)");
_Static_assert(sizeof(planck_darwin_overlay_rect_t) == 52, "COverlayRect must be 52 bytes");

static void set_err(uint8_t *err_ptr, size_t err_len, const char *msg) {
    if (!err_ptr || err_len == 0) return;
    if (!msg) {
        err_ptr[0] = 0;
        return;
    }
    size_t n = strlen(msg);
    if (n >= err_len) n = err_len - 1;
    memcpy(err_ptr, msg, n);
    err_ptr[n] = 0;
}

static int64_t mach_now_ns_internal(void) {
    static mach_timebase_info_data_t tb = {0, 0};
    if (tb.denom == 0) {
        mach_timebase_info(&tb);
    }
    uint64_t t = mach_absolute_time();
    __uint128_t ns = ((__uint128_t)t * (__uint128_t)tb.numer) / (__uint128_t)tb.denom;
    return (int64_t)ns;
}

int32_t planck_darwin_mach_now_ns(int64_t *ns_out) {
    if (ns_out) *ns_out = mach_now_ns_internal();
    return PLANCK_DARWIN_OK;
}

/* ---------- Metal GPU Enumeration ---------- */

int32_t planck_darwin_metal_list_gpus(
    planck_darwin_gpu_info_t *out_ptr, size_t out_len, size_t *count_out,
    uint8_t *err_ptr, size_t err_len) {
    @autoreleasepool {
        (void)err_ptr; (void)err_len;
        NSArray<id<MTLDevice>> *devs = MTLCopyAllDevices();
        size_t n = devs ? (size_t)devs.count : 0;
        if (count_out) *count_out = n;
        if (out_ptr && out_len > 0 && n > 0) {
            size_t lim = n < out_len ? n : out_len;
            for (size_t i = 0; i < lim; i++) {
                id<MTLDevice> d = devs[i];
                memset(&out_ptr[i], 0, sizeof(planck_darwin_gpu_info_t));
                out_ptr[i].registry_id = (uint64_t)d.registryID;
                out_ptr[i].vram_bytes = (uint64_t)d.recommendedMaxWorkingSetSize;
                uint32_t flags = 0;
                if (d.hasUnifiedMemory) flags |= (1u << 0);
                if (d.isLowPower) flags |= (1u << 1);
                if (d.isRemovable) flags |= (1u << 2);
                if (d.isHeadless) flags |= (1u << 3);
                out_ptr[i].flags = flags;
                NSString *name = d.name ?: @"";
                NSData *utf8 = [name dataUsingEncoding:NSUTF8StringEncoding];
                size_t nl = utf8 ? utf8.length : 0;
                if (nl > sizeof(out_ptr[i].name)) nl = sizeof(out_ptr[i].name);
                if (nl > 0) memcpy(out_ptr[i].name, utf8.bytes, nl);
                out_ptr[i].name_len = (uint32_t)nl;
            }
        }
        return PLANCK_DARWIN_OK;
    }
}

/* ---------- CAMetalLayer / IOSurface Direct-to-Display & HDR10 Presenter ---------- */

#define PLANCK_EVENT_RING_CAP 128u
// A decoder's pool is smaller.
#define PLANCK_WRAP_CACHE 16

// The textures of a buffer the decoder uses again and again. Making them takes
// longer than the rest of a present.
typedef struct {
    IOSurfaceRef surface;
    __strong id<MTLTexture> a, b;
    BOOL ten;
} PlanckWrapped;

@interface PlanckPresentCtx : NSObject {
@public
    pthread_mutex_t lock;
    planck_darwin_present_event_t ring[PLANCK_EVENT_RING_CAP];
    size_t ring_head;
    size_t ring_count;
    // Drawables handed over and not yet shown or dropped, of those since `since`.
    atomic_int flying;
    atomic_uint since;
    unsigned presents;
    int64_t lastPresent;
    IOSurfaceRef lastSurface;
    PlanckWrapped wrapped[PLANCK_WRAP_CACHE];
    unsigned nextWrap;
    // Guards all that follows. A session draws on its own thread, and the window's thread follows
    // the window, hides its layers and closes.
    pthread_mutex_t work;
    // The window's display as last seen by the window's thread.
    uint32_t screenW, screenH;
    int64_t refreshNs;
}
@property (nonatomic, strong) id<MTLDevice> device;
@property (nonatomic, strong) id<MTLCommandQueue> queue;
@property (nonatomic, strong) CAMetalLayer *layer;
@property (nonatomic, strong) PlanckDrawables *drawables;
@property (nonatomic, weak) NSWindow *window;
@property (nonatomic, strong) id<MTLRenderPipelineState> rgbaPipe;
@property (nonatomic, strong) id<MTLRenderPipelineState> ycbcrPipe;
@property (nonatomic, strong) id<MTLRenderPipelineState> overlayPipe;
// Draws the same shapes among HDR10's colours. Only 10-bit drawables have it.
@property (nonatomic, strong) id<MTLRenderPipelineState> overlayPqPipe;
@property (nonatomic, strong) id<MTLTexture> atlasTex;
@property (nonatomic, strong) id<MTLBuffer> overlayBuf;
@property (nonatomic, assign) NSUInteger overlayCount;
@property (nonatomic, assign) BOOL drawable10Bit;
@property (nonatomic, assign) BOOL hdr10;
@property (nonatomic, assign) BOOL direct;
@property (nonatomic, assign) uint32_t width;
@property (nonatomic, assign) uint32_t height;
// The view that hosts the layer, at the back of the window's content.
@property (nonatomic, strong) NSView *host;
// Layers direct mode hid, and whether each was hidden before.
@property (nonatomic, strong) NSMutableArray<NSArray *> *hidden;
// The picture on screen, drawn again when the window changes size.
@property (nonatomic, strong) id<MTLTexture> lastA;
@property (nonatomic, strong) id<MTLTexture> lastB;
@property (nonatomic, assign) BOOL lastTen;
// It has yet to be drawn at the layer's new size.
@property (nonatomic, assign) BOOL redraw;
// It has its place in the window, or needs none.
@property (nonatomic, assign) BOOL placed;
@property (nonatomic, assign) BOOL closed;
@property (nonatomic, strong) NSArray *watching;
@end

@implementation PlanckPresentCtx
- (instancetype)init {
    self = [super init];
    if (self) {
        pthread_mutex_init(&lock, NULL);
        pthread_mutexattr_t again;
        pthread_mutexattr_init(&again);
        pthread_mutexattr_settype(&again, PTHREAD_MUTEX_RECURSIVE);
        pthread_mutex_init(&work, &again);
        pthread_mutexattr_destroy(&again);
        refreshNs = 1000000000LL / 60;
        ring_head = 0;
        ring_count = 0;
    }
    return self;
}
- (void)dealloc {
    if (lastSurface) { IOSurfaceDecrementUseCount(lastSurface); CFRelease(lastSurface); }
    for (int i = 0; i < PLANCK_WRAP_CACHE; i++) if (wrapped[i].surface) CFRelease(wrapped[i].surface);
    pthread_mutex_destroy(&lock);
    pthread_mutex_destroy(&work);
}
- (void)pushEvent:(planck_darwin_present_event_t)ev {
    pthread_mutex_lock(&lock);
    size_t idx = (ring_head + ring_count) % PLANCK_EVENT_RING_CAP;
    ring[idx] = ev;
    if (ring_count < PLANCK_EVENT_RING_CAP) {
        ring_count++;
    } else {
        ring_head = (ring_head + 1) % PLANCK_EVENT_RING_CAP;
    }
    pthread_mutex_unlock(&lock);
}
@end

#include "darwin_present_window.h"

static id<MTLRenderPipelineState> build_present_pipe(
    id<MTLDevice> dev, id<MTLLibrary> lib, NSString *vsName, NSString *fsName,
    MTLPixelFormat fmt, BOOL blend, NSError **errOut) {
    id<MTLFunction> vs = [lib newFunctionWithName:vsName];
    id<MTLFunction> fs = [lib newFunctionWithName:fsName];
    if (!vs || !fs) return nil;
    MTLRenderPipelineDescriptor *desc = [[MTLRenderPipelineDescriptor alloc] init];
    desc.vertexFunction = vs;
    desc.fragmentFunction = fs;
    desc.colorAttachments[0].pixelFormat = fmt;
    if (blend) {
        desc.colorAttachments[0].blendingEnabled = YES;
        desc.colorAttachments[0].rgbBlendOperation = MTLBlendOperationAdd;
        desc.colorAttachments[0].alphaBlendOperation = MTLBlendOperationAdd;
        desc.colorAttachments[0].sourceRGBBlendFactor = MTLBlendFactorSourceAlpha;
        desc.colorAttachments[0].destinationRGBBlendFactor = MTLBlendFactorOneMinusSourceAlpha;
        desc.colorAttachments[0].sourceAlphaBlendFactor = MTLBlendFactorOne;
        desc.colorAttachments[0].destinationAlphaBlendFactor = MTLBlendFactorOneMinusSourceAlpha;
    }
    return [dev newRenderPipelineStateWithDescriptor:desc error:errOut];
}

static void apply_layer_hdr_config(
    CAMetalLayer *layer, BOOL hdr10, float min_nits, float max_nits,
    float max_cll, float max_fall) {
    if (hdr10) {
        layer.wantsExtendedDynamicRangeContent = YES;
        CGColorSpaceRef cs = CGColorSpaceCreateWithName(kCGColorSpaceITUR_2100_PQ);
        if (cs) {
            layer.colorspace = cs;
            CGColorSpaceRelease(cs);
        }
        // macOS maps the picture to the display by itself unless told of the
        // mastering display, which no stream says.
        layer.EDRMetadata = max_nits > 0.0f
            ? [CAEDRMetadata HDR10MetadataWithMinLuminance:min_nits maxLuminance:max_nits opticalOutputScale:10000.0f]
            : nil;
        (void)max_cll;
        (void)max_fall;
    } else {
        layer.wantsExtendedDynamicRangeContent = NO;
        if (@available(macOS 10.15, *)) {
            layer.EDRMetadata = nil;
        }
        CGColorSpaceRef cs = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
        if (cs) {
            layer.colorspace = cs;
            CGColorSpaceRelease(cs);
        }
    }
}

void *planck_darwin_present_open(
    uint64_t ns_window, uint32_t composite, uint32_t drawable_10bit, uint32_t hdr10,
    int32_t *err_code_out, uint8_t *err_ptr, size_t err_len) {
    @autoreleasepool {
        if (hdr10 && !drawable_10bit) {
            if (err_code_out) *err_code_out = PLANCK_DARWIN_ERR_HDR_10BIT;
            set_err(err_ptr, err_len, "HDR10 requires a 10-bit drawable");
            return NULL;
        }
        id<MTLDevice> dev = MTLCreateSystemDefaultDevice();
        if (!dev) {
            if (err_code_out) *err_code_out = PLANCK_DARWIN_ERR_BACKEND;
            set_err(err_ptr, err_len, "MTLCreateSystemDefaultDevice failed");
            return NULL;
        }
        id<MTLCommandQueue> queue = [dev newCommandQueue];
        if (!queue) {
            if (err_code_out) *err_code_out = PLANCK_DARWIN_ERR_BACKEND;
            set_err(err_ptr, err_len, "Metal newCommandQueue failed");
            return NULL;
        }
        NSError *err = nil;
        id<MTLLibrary> lib = [dev newLibraryWithSource:kPlanckPresentMsl options:nil error:&err];
        if (!lib) {
            if (err_code_out) *err_code_out = PLANCK_DARWIN_ERR_BACKEND;
            set_err(err_ptr, err_len, err ? err.localizedDescription.UTF8String : "present shader compile failed");
            return NULL;
        }
        MTLPixelFormat fmt = drawable_10bit ? MTLPixelFormatBGR10A2Unorm : MTLPixelFormatBGRA8Unorm;
        id<MTLRenderPipelineState> rgbaPipe = build_present_pipe(dev, lib, @"planck_quad_vs", @"planck_rgba_fs", fmt, NO, &err);
        id<MTLRenderPipelineState> ycbcrPipe = build_present_pipe(dev, lib, @"planck_quad_vs", @"planck_ycbcr_fs", fmt, NO, &err);
        id<MTLRenderPipelineState> overlayPipe = build_present_pipe(dev, lib, @"planck_overlay_vs", @"planck_overlay_fs", fmt, YES, &err);
        id<MTLRenderPipelineState> overlayPqPipe = drawable_10bit
            ? build_present_pipe(dev, lib, @"planck_overlay_vs", @"planck_overlay_pq_fs", fmt, YES, &err) : nil;
        if (!rgbaPipe || !ycbcrPipe || !overlayPipe || (drawable_10bit && !overlayPqPipe)) {
            if (err_code_out) *err_code_out = PLANCK_DARWIN_ERR_BACKEND;
            set_err(err_ptr, err_len, err ? err.localizedDescription.UTF8String : "present pipeline build failed");
            return NULL;
        }

        CAMetalLayer *layer = [CAMetalLayer layer];
        layer.device = dev;
        layer.pixelFormat = fmt;
        layer.framebufferOnly = YES;
        layer.displaySyncEnabled = NO;
        // One on screen, one drawn. A third only queues a frame behind it.
        layer.maximumDrawableCount = 2;
        layer.presentsWithTransaction = NO;
        layer.opaque = YES;
        apply_layer_hdr_config(layer, hdr10 != 0, 0, 0, 0, 0);

        NSWindow *win = ns_window ? (__bridge NSWindow *)(void *)(uintptr_t)ns_window : nil;
        PlanckPresentCtx *ctx = [[PlanckPresentCtx alloc] init];
        ctx.device = dev;
        ctx.queue = queue;
        ctx.layer = layer;
        ctx.drawables = [PlanckDrawables new];
        ctx.window = win;
        ctx.rgbaPipe = rgbaPipe;
        ctx.ycbcrPipe = ycbcrPipe;
        ctx.overlayPipe = overlayPipe;
        ctx.overlayPqPipe = overlayPqPipe;
        ctx.drawable10Bit = drawable_10bit != 0;
        ctx.hdr10 = hdr10 != 0;
        ctx.direct = NO;
        ctx.hidden = [NSMutableArray array];
        (void)composite;
        if (win) {
            // The stream worker has no AppKit run loop to commit the layer's
            // initial transaction. Flushing on the window thread only commits
            // that thread's changes, leaving every drawable unpresented.
            if (!NSThread.isMainThread) [CATransaction flush];
            on_window_thread(^{ place(ctx); });
        } else {
            ctx.width = 1920;
            ctx.height = 1080;
            layer.drawableSize = CGSizeMake(ctx.width, ctx.height);
            ctx.placed = YES;
        }
        return (__bridge_retained void *)ctx;
    }
}

int32_t planck_darwin_present_device_handles(
    void *raw_ctx, uint64_t *device_out, uint64_t *queue_out) {
    if (!raw_ctx) return PLANCK_DARWIN_ERR_CLOSED;
    PlanckPresentCtx *ctx = (__bridge PlanckPresentCtx *)raw_ctx;
    if (device_out) *device_out = (uint64_t)(uintptr_t)(__bridge void *)ctx.device;
    if (queue_out) *queue_out = (uint64_t)(uintptr_t)(__bridge void *)ctx.queue;
    return PLANCK_DARWIN_OK;
}

int32_t planck_darwin_present_resize(
    void *raw_ctx, uint32_t width, uint32_t height, uint8_t *err_ptr, size_t err_len) {
    @autoreleasepool {
        if (!raw_ctx) {
            set_err(err_ptr, err_len, "presenter closed");
            return PLANCK_DARWIN_ERR_CLOSED;
        }
        PlanckPresentCtx *ctx = (__bridge PlanckPresentCtx *)raw_ctx;
        WORK(ctx);
        ctx.width = width;
        ctx.height = height;
        if (!ctx.direct) ctx.layer.drawableSize = CGSizeMake((CGFloat)width, (CGFloat)height);
        return PLANCK_DARWIN_OK;
    }
}

int32_t planck_darwin_present_set_hdr10(
    void *raw_ctx, uint32_t hdr10, float min_nits, float max_nits,
    float max_cll, float max_fall, uint8_t *err_ptr, size_t err_len) {
    @autoreleasepool {
        if (!raw_ctx) {
            set_err(err_ptr, err_len, "presenter closed");
            return PLANCK_DARWIN_ERR_CLOSED;
        }
        PlanckPresentCtx *ctx = (__bridge PlanckPresentCtx *)raw_ctx;
        WORK(ctx);
        if (hdr10 && !ctx.drawable10Bit) {
            set_err(err_ptr, err_len, "HDR10 requires a 10-bit drawable");
            return PLANCK_DARWIN_ERR_HDR_10BIT;
        }
        apply_layer_hdr_config(ctx.layer, hdr10 != 0, min_nits, max_nits, max_cll, max_fall);
        ctx.hdr10 = hdr10 != 0;
        return PLANCK_DARWIN_OK;
    }
}

int32_t planck_darwin_present_set_overlay_atlas(
    void *raw_ctx, const uint8_t *pix_ptr, size_t pix_len, uint32_t w, uint32_t h,
    uint8_t *err_ptr, size_t err_len) {
    @autoreleasepool {
        if (!raw_ctx) {
            set_err(err_ptr, err_len, "presenter closed");
            return PLANCK_DARWIN_ERR_CLOSED;
        }
        PlanckPresentCtx *ctx = (__bridge PlanckPresentCtx *)raw_ctx;
        WORK(ctx);
        if (w == 0 || h == 0 || !pix_ptr || pix_len == 0) {
            ctx.atlasTex = nil;
            return PLANCK_DARWIN_OK;
        }
        MTLTextureDescriptor *desc = [MTLTextureDescriptor
            texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm
                                         width:w
                                        height:h
                                     mipmapped:NO];
        desc.usage = MTLTextureUsageShaderRead;
        id<MTLTexture> tex = [ctx.device newTextureWithDescriptor:desc];
        if (!tex) {
            set_err(err_ptr, err_len, "overlay atlas texture allocation failed");
            return PLANCK_DARWIN_ERR_NOMEM;
        }
        [tex replaceRegion:MTLRegionMake2D(0, 0, w, h)
               mipmapLevel:0
                 withBytes:pix_ptr
               bytesPerRow:(NSUInteger)w * 4u];
        ctx.atlasTex = tex;
        return PLANCK_DARWIN_OK;
    }
}

int32_t planck_darwin_present_set_overlay(
    void *raw_ctx, const planck_darwin_overlay_rect_t *rects_ptr, size_t rects_len,
    uint8_t *err_ptr, size_t err_len) {
    @autoreleasepool {
        if (!raw_ctx) {
            set_err(err_ptr, err_len, "presenter closed");
            return PLANCK_DARWIN_ERR_CLOSED;
        }
        PlanckPresentCtx *ctx = (__bridge PlanckPresentCtx *)raw_ctx;
        WORK(ctx);
        if (!rects_ptr || rects_len == 0) {
            ctx.overlayBuf = nil;
            ctx.overlayCount = 0;
            return PLANCK_DARWIN_OK;
        }
        size_t bytes = rects_len * sizeof(planck_darwin_overlay_rect_t);
        id<MTLBuffer> buf = [ctx.device newBufferWithBytes:rects_ptr
                                                    length:bytes
                                                   options:MTLResourceStorageModeShared];
        if (!buf) {
            set_err(err_ptr, err_len, "overlay buffer allocation failed");
            return PLANCK_DARWIN_ERR_NOMEM;
        }
        ctx.overlayBuf = buf;
        ctx.overlayCount = (NSUInteger)rects_len;
        return PLANCK_DARWIN_OK;
    }
}

// Draws a picture into the next drawable and presents it at once. b is NULL for
// RGB. surf, if any, stays in use until the GPU has read it.
static int32_t present_textures(
    PlanckPresentCtx *ctx, id<MTLTexture> a, id<MTLTexture> b, BOOL ten, IOSurfaceRef surf, int64_t tag,
    int64_t *submitted_ns_out, int64_t *encoded_ns_out, uint8_t *err_ptr, size_t err_len) {
    int64_t submitted = mach_now_ns_internal();
    if (!ctx.placed) {
        set_err(err_ptr, err_len, "the window has yet to take the layer in");
        return PLANCK_DARWIN_ERR_BUSY;
    }
    // With both drawables out there is none to be had, for up to a second.
    // The caller tries again, with a newer picture.
    if (atomic_load(&ctx->flying) >= 2 && submitted - ctx->lastPresent < 1000000000) {
        set_err(err_ptr, err_len, "both drawables are on their way");
        return PLANCK_DARWIN_ERR_BUSY;
    }
    id<CAMetalDrawable> drawable = [ctx.drawables next:ctx.layer];
    if (!drawable) {
        set_err(err_ptr, err_len, "the layer has no drawable yet");
        return PLANCK_DARWIN_ERR_BUSY;
    }
    id<MTLCommandBuffer> cb = [ctx.queue commandBuffer];
    MTLRenderPassDescriptor *rpd = [MTLRenderPassDescriptor renderPassDescriptor];
    rpd.colorAttachments[0].texture = drawable.texture;
    // A picture of another shape shows whole between black bars.
    double fw = (double)a.width, fh = (double)a.height;
    double dw = (double)drawable.texture.width, dh = (double)drawable.texture.height;
    float fit[4] = { 1, 1, 0, 0 };
    if (fw * dh > fh * dw) fit[1] = (float)(round(dw * fh / fw) / dh);
    else if (fw * dh < fh * dw) fit[0] = (float)(round(dh * fw / fh) / dw);
    rpd.colorAttachments[0].clearColor = MTLClearColorMake(0, 0, 0, 1);
    rpd.colorAttachments[0].loadAction = fit[0] < 1 || fit[1] < 1 ? MTLLoadActionClear : MTLLoadActionDontCare;
    rpd.colorAttachments[0].storeAction = MTLStoreActionStore;
    id<MTLRenderCommandEncoder> enc = [cb renderCommandEncoderWithDescriptor:rpd];
    [enc setVertexBytes:fit length:sizeof(fit) atIndex:0];
    [enc setRenderPipelineState:b ? ctx.ycbcrPipe : ctx.rgbaPipe];
    [enc setFragmentTexture:a atIndex:0];
    if (b) {
        const float range8[4] = { 16.0f / 255, 255.0f / 219, 128.0f / 255, 255.0f / 224 };
        const float range10[4] = { 64.0f * 64 / 65535, 65535.0f / (876 * 64), 512.0f * 64 / 65535, 65535.0f / (896 * 64) };
        uint32_t bt2020 = ctx.hdr10 ? 1u : 0u;
        [enc setFragmentTexture:b atIndex:1];
        [enc setFragmentBytes:&bt2020 length:sizeof(bt2020) atIndex:0];
        [enc setFragmentBytes:ten ? range10 : range8 length:sizeof(range8) atIndex:1];
    }
    [enc drawPrimitives:MTLPrimitiveTypeTriangleStrip vertexStart:0 vertexCount:4];
    if (ctx.overlayBuf && ctx.overlayCount > 0) {
        float viewport[2] = { (float)dw, (float)dh };
        [enc setRenderPipelineState:ctx.hdr10 ? ctx.overlayPqPipe : ctx.overlayPipe];
        [enc setVertexBuffer:ctx.overlayBuf offset:0 atIndex:0];
        [enc setVertexBytes:viewport length:sizeof(viewport) atIndex:1];
        if (ctx.atlasTex) [enc setFragmentTexture:ctx.atlasTex atIndex:0];
        [enc drawPrimitives:MTLPrimitiveTypeTriangleStrip vertexStart:0 vertexCount:4 instanceCount:ctx.overlayCount];
    }
    [enc endEncoding];
    if (surf) {
        // The decoder may reuse a surface nobody counts as in use.
        IOSurfaceIncrementUseCount(surf);
        CFRetain(surf);
        [cb addCompletedHandler:^(id<MTLCommandBuffer> done) {
            (void)done;
            IOSurfaceDecrementUseCount(surf);
            CFRelease(surf);
        }];
    }
    unsigned nth = ++ctx->presents;
    ctx->lastPresent = submitted;
    if (atomic_load(&ctx->flying) >= 2) {
        // Nobody told of the last ones for a second, yet the layer had a drawable.
        atomic_store(&ctx->since, nth);
        atomic_store(&ctx->flying, 0);
    }
    atomic_fetch_add(&ctx->flying, 1);
    [drawable addPresentedHandler:^(id<MTLDrawable> d) {
        // Holds ctx, so the count and the ring outlive a closed presenter.
        if (nth >= atomic_load(&ctx->since)) atomic_fetch_sub(&ctx->flying, 1);
        planck_darwin_present_event_t ev = {
            .tag = tag, .submitted_ns = submitted,
            .gpu_done_ns = cb.status == MTLCommandBufferStatusCompleted ? (int64_t)(cb.GPUEndTime * 1e9) : 0,
            .presented_ns = (int64_t)(d.presentedTime * 1e9),
        };
        if (tag) [ctx pushEvent:ev];
    }];
    [cb presentDrawable:drawable];
    [cb commit];
    if (submitted_ns_out) *submitted_ns_out = submitted;
    if (encoded_ns_out) *encoded_ns_out = mach_now_ns_internal();
    return PLANCK_DARWIN_OK;
}

static void keep_last(PlanckPresentCtx *ctx, id<MTLTexture> a, id<MTLTexture> b, BOOL ten, IOSurfaceRef surf) {
    if (surf) { IOSurfaceIncrementUseCount(surf); CFRetain(surf); }
    if (ctx->lastSurface) { IOSurfaceDecrementUseCount(ctx->lastSurface); CFRelease(ctx->lastSurface); }
    ctx->lastSurface = surf;
    ctx.lastA = a;
    ctx.lastB = b;
    ctx.lastTen = ten;
    ctx.redraw = NO;
}

static id<MTLTexture> plane_texture(PlanckPresentCtx *ctx, IOSurfaceRef surf, size_t plane, BOOL planar, MTLPixelFormat fmt) {
    MTLTextureDescriptor *d = [MTLTextureDescriptor
        texture2DDescriptorWithPixelFormat:fmt
                                     width:planar ? IOSurfaceGetWidthOfPlane(surf, plane) : IOSurfaceGetWidth(surf)
                                    height:planar ? IOSurfaceGetHeightOfPlane(surf, plane) : IOSurfaceGetHeight(surf)
                                 mipmapped:NO];
    d.usage = MTLTextureUsageShaderRead;
    return [ctx.device newTextureWithDescriptor:d iosurface:surf plane:plane];
}

static PlanckWrapped *wrap(PlanckPresentCtx *ctx, IOSurfaceRef surf) {
    PlanckWrapped *old = &ctx->wrapped[(ctx->nextWrap + PLANCK_WRAP_CACHE - 1) % PLANCK_WRAP_CACHE];
    if (old->surface && (IOSurfaceGetWidth(old->surface) != IOSurfaceGetWidth(surf) ||
        IOSurfaceGetHeight(old->surface) != IOSurfaceGetHeight(surf))) {
        // Another stream. Its decoder has a new pool, and this one's can go.
        for (int i = 0; i < PLANCK_WRAP_CACHE; i++) {
            if (ctx->wrapped[i].surface) CFRelease(ctx->wrapped[i].surface);
            ctx->wrapped[i] = (PlanckWrapped){0};
        }
    }
    for (int i = 0; i < PLANCK_WRAP_CACHE; i++) if (ctx->wrapped[i].surface == surf) return &ctx->wrapped[i];
    OSType pf = IOSurfaceGetPixelFormat(surf);
    PlanckWrapped w = { .surface = surf, .ten = pf == 'x420' || pf == 'xf20' };
    if (pf == '420v' || w.ten) {
        w.a = plane_texture(ctx, surf, 0, YES, w.ten ? MTLPixelFormatR16Unorm : MTLPixelFormatR8Unorm);
        w.b = plane_texture(ctx, surf, 1, YES, w.ten ? MTLPixelFormatRG16Unorm : MTLPixelFormatRG8Unorm);
        if (!w.b) return NULL;
    } else if (pf == 'BGRA' || pf == 'l10r') {
        w.a = plane_texture(ctx, surf, 0, NO, pf == 'l10r' ? MTLPixelFormatBGR10A2Unorm : MTLPixelFormatBGRA8Unorm);
    }
    if (!w.a) return NULL;
    CFRetain(surf);
    PlanckWrapped *slot = &ctx->wrapped[ctx->nextWrap];
    ctx->nextWrap = (ctx->nextWrap + 1) % PLANCK_WRAP_CACHE;
    if (slot->surface) CFRelease(slot->surface);
    *slot = w;
    return slot;
}

int32_t planck_darwin_present_iosurface(
    void *raw_ctx, uint64_t iosurface_handle, int64_t tag,
    int64_t *submitted_ns_out, int64_t *encoded_ns_out,
    uint8_t *err_ptr, size_t err_len) {
    @autoreleasepool {
        if (!raw_ctx || !iosurface_handle) {
            set_err(err_ptr, err_len, raw_ctx ? "null IOSurface" : "presenter closed");
            return raw_ctx ? PLANCK_DARWIN_ERR_INVALID : PLANCK_DARWIN_ERR_CLOSED;
        }
        PlanckPresentCtx *ctx = (__bridge PlanckPresentCtx *)raw_ctx;
        WORK(ctx);
        IOSurfaceRef surf = (IOSurfaceRef)(uintptr_t)iosurface_handle;
        PlanckWrapped *w = wrap(ctx, surf);
        if (!w) {
            set_err(err_ptr, err_len, "Metal can't read this picture's layout");
            return PLANCK_DARWIN_ERR_INVALID;
        }
        int32_t rc = present_textures(ctx, w->a, w->b, w->ten, surf, tag, submitted_ns_out, encoded_ns_out, err_ptr, err_len);
        if (rc == PLANCK_DARWIN_OK) keep_last(ctx, w->a, w->b, w->ten, surf);
        return rc;
    }
}

// An RGB id<MTLTexture> of the presenter's own device. Work that draws it goes
// on the presenter's queue first, so the picture is complete when it is read.
int32_t planck_darwin_present_texture(
    void *raw_ctx, uint64_t texture, int64_t tag,
    int64_t *submitted_ns_out, int64_t *encoded_ns_out,
    uint8_t *err_ptr, size_t err_len) {
    @autoreleasepool {
        if (!raw_ctx || !texture) {
            set_err(err_ptr, err_len, raw_ctx ? "null texture" : "presenter closed");
            return raw_ctx ? PLANCK_DARWIN_ERR_INVALID : PLANCK_DARWIN_ERR_CLOSED;
        }
        PlanckPresentCtx *ctx = (__bridge PlanckPresentCtx *)raw_ctx;
        WORK(ctx);
        id<MTLTexture> t = (__bridge id<MTLTexture>)(void *)(uintptr_t)texture;
        if (t.device != ctx.device) {
            set_err(err_ptr, err_len, "the texture is on another device");
            return PLANCK_DARWIN_ERR_INVALID;
        }
        int32_t rc = present_textures(ctx, t, nil, NO, NULL, tag, submitted_ns_out, encoded_ns_out, err_ptr, err_len);
        if (rc == PLANCK_DARWIN_OK) keep_last(ctx, t, nil, NO, NULL);
        return rc;
    }
}

int32_t planck_darwin_present_drain_events(
    void *raw_ctx, planck_darwin_present_event_t *events_ptr,
    size_t events_len, size_t *count_out) {
    if (!raw_ctx) return PLANCK_DARWIN_ERR_CLOSED;
    PlanckPresentCtx *ctx = (__bridge PlanckPresentCtx *)raw_ctx;
    pthread_mutex_lock(&ctx->lock);
    size_t n = ctx->ring_count;
    if (n > events_len) n = events_len;
    for (size_t i = 0; i < n; i++) {
        events_ptr[i] = ctx->ring[ctx->ring_head];
        ctx->ring_head = (ctx->ring_head + 1) % PLANCK_EVENT_RING_CAP;
        ctx->ring_count--;
    }
    pthread_mutex_unlock(&ctx->lock);
    if (count_out) *count_out = n;
    return PLANCK_DARWIN_OK;
}

int32_t planck_darwin_present_info(
    void *raw_ctx, uint32_t *screen_w_out, uint32_t *screen_h_out,
    int64_t *refresh_ns_out, uint32_t *is_direct_out, uint32_t *is_hdr10_out) {
    @autoreleasepool {
        if (!raw_ctx) return PLANCK_DARWIN_ERR_CLOSED;
        PlanckPresentCtx *ctx = (__bridge PlanckPresentCtx *)raw_ctx;
        WORK(ctx);
        // Without a window it stands for the main display.
        NSScreen *scr = ctx.window || !NSThread.isMainThread ? nil : NSScreen.mainScreen;
        uint32_t sw = ctx->screenW ? ctx->screenW : ctx.width, sh = ctx->screenH ? ctx->screenH : ctx.height;
        int64_t refresh_ns = ctx->refreshNs;
        if (scr) {
            CGSize size = screen_pixels(scr);
            sw = (uint32_t)size.width;
            sh = (uint32_t)size.height;
            if (scr.minimumRefreshInterval > 0) refresh_ns = (int64_t)(scr.minimumRefreshInterval * 1e9);
        }
        if (screen_w_out) *screen_w_out = sw;
        if (screen_h_out) *screen_h_out = sh;
        if (refresh_ns_out) *refresh_ns_out = refresh_ns;
        if (is_direct_out) *is_direct_out = ctx.direct ? 1u : 0u;
        if (is_hdr10_out) *is_hdr10_out = ctx.hdr10 ? 1u : 0u;
        return PLANCK_DARWIN_OK;
    }
}

void planck_darwin_present_close(void *raw_ctx) {
    @autoreleasepool {
        if (!raw_ctx) return;
        PlanckPresentCtx *ctx = (__bridge_transfer PlanckPresentCtx *)raw_ctx;
        pthread_mutex_lock(&ctx->work);
        ctx.closed = YES;
        ctx.overlayBuf = nil;
        ctx.atlasTex = nil;
        pthread_mutex_unlock(&ctx->work);
        on_window_thread(^{
            for (id seen in ctx.watching) [NSNotificationCenter.defaultCenter removeObserver:seen];
            ctx.watching = nil;
            for (NSArray *was in ctx.hidden) ((CALayer *)was[0]).hidden = [was[1] boolValue];
            [ctx.layer removeFromSuperlayer];
            [ctx.host removeFromSuperview];
            // Another one may show in the window already.
            NSWindow *w = ctx.window;
            if (w && [shown_in() objectForKey:w] == ctx) [shown_in() removeObjectForKey:w];
        });
    }
}

#endif /* __APPLE__ */
