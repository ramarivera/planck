/* Copyright 2026 Planck Contributors. Licensed under Apache-2.0. */
/* macOS Objective-C ARC Metal PyroWave 4-stage compute shader decoder
 * (`pkg/pyrowave/shaders/msl/decode.metal`, `pkg/pyrowave/decoder_darwin.go`). */

#import "darwin_io_shim.h"

#ifdef __APPLE__

#import <Foundation/Foundation.h>
#import <IOSurface/IOSurface.h>
#import <Metal/Metal.h>
#import <stdlib.h>
#import <string.h>

_Static_assert(sizeof(planck_darwin_pyro_params_t) == 80, "MetalPyroParams must match decode.metal struct Params (80 bytes)");
_Static_assert(sizeof(planck_darwin_pyro_rec_t) == 16, "CPyroRec must be 16 bytes (uint4)");

// Two pictures may wait for their refresh and one for a drawable, while one is decoded.
// The fifth is the one on screen, drawn again when the window changes.
#define PLANCK_PYRO_POOL 5u

static void pyro_set_err(uint8_t *err_ptr, size_t err_len, const char *msg) {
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

@interface PlanckPyroSlot : NSObject
@property (nonatomic, strong) id<MTLBuffer> upBuf;
@property (nonatomic, strong) id<MTLBuffer> recsBuf;
@property (nonatomic, strong) id<MTLTexture> tex;
@property (nonatomic, strong) id<MTLCommandBuffer> cb;
@property (nonatomic, assign) IOSurfaceRef surface;
@end

@implementation PlanckPyroSlot
- (void)dealloc {
    if (_surface) {
        CFRelease(_surface);
        _surface = NULL;
    }
}
@end

@interface PlanckPyroCtx : NSObject
@property (nonatomic, strong) id<MTLDevice> device;
@property (nonatomic, strong) id<MTLCommandQueue> queue;
@property (nonatomic, strong) NSArray<id<MTLComputePipelineState>> *pipes;
@property (nonatomic, strong) id<MTLBuffer> coefBuf;
@property (nonatomic, strong) id<MTLBuffer> bandsBuf;
@property (nonatomic, strong) NSArray<PlanckPyroSlot *> *slots;
@property (nonatomic, assign) uint32_t nextSlot;
@property (nonatomic, assign) uint32_t maxFrameBytes;
@property (nonatomic, assign) uint32_t maxRecs;
@end

@implementation PlanckPyroCtx
@end

static NSUInteger pyro_align16(size_t n) {
    return (NSUInteger)((n + 15u) & ~15u);
}

void *planck_darwin_pyro_open(
    uint64_t mtl_device, uint64_t mtl_queue,
    const uint8_t *msl_src_ptr, size_t msl_src_len,
    uint32_t width, uint32_t height, uint32_t total_coef_words,
    const uint32_t *band_table_ptr, size_t band_table_len,
    uint32_t max_frame_bytes, uint32_t max_recs,
    int32_t *err_code_out, uint8_t *err_ptr, size_t err_len) {
    @autoreleasepool {
        if (!msl_src_ptr || msl_src_len == 0 || width == 0 || height == 0 || total_coef_words == 0) {
            if (err_code_out) *err_code_out = PLANCK_DARWIN_ERR_INVALID;
            pyro_set_err(err_ptr, err_len, "invalid pyrowave open arguments");
            return NULL;
        }
        id<MTLDevice> dev = mtl_device
            ? (__bridge id<MTLDevice>)(void *)(uintptr_t)mtl_device
            : MTLCreateSystemDefaultDevice();
        if (!dev) {
            if (err_code_out) *err_code_out = PLANCK_DARWIN_ERR_BACKEND;
            pyro_set_err(err_ptr, err_len, "no Metal device");
            return NULL;
        }
        id<MTLCommandQueue> queue = mtl_queue
            ? (__bridge id<MTLCommandQueue>)(void *)(uintptr_t)mtl_queue
            : [dev newCommandQueue];
        if (!queue) {
            if (err_code_out) *err_code_out = PLANCK_DARWIN_ERR_BACKEND;
            pyro_set_err(err_ptr, err_len, "Metal newCommandQueue failed");
            return NULL;
        }

        NSString *src = [[NSString alloc] initWithBytes:msl_src_ptr length:msl_src_len encoding:NSUTF8StringEncoding];
        NSError *err = nil;
        id<MTLLibrary> lib = [dev newLibraryWithSource:src options:nil error:&err];
        if (!lib) {
            if (err_code_out) *err_code_out = PLANCK_DARWIN_ERR_BACKEND;
            pyro_set_err(err_ptr, err_len, err ? err.localizedDescription.UTF8String : "pyrowave MSL compile failed");
            return NULL;
        }
        NSArray<NSString *> *names = @[@"clear", @"dequant", @"idwt", @"yuv2rgb"];
        NSMutableArray<id<MTLComputePipelineState>> *pipes = [NSMutableArray arrayWithCapacity:4];
        for (NSString *name in names) {
            id<MTLFunction> fn = [lib newFunctionWithName:name];
            if (!fn) {
                if (err_code_out) *err_code_out = PLANCK_DARWIN_ERR_BACKEND;
                pyro_set_err(err_ptr, err_len, "missing pyrowave Metal kernel function");
                return NULL;
            }
            id<MTLComputePipelineState> pso = [dev newComputePipelineStateWithFunction:fn error:&err];
            if (!pso) {
                if (err_code_out) *err_code_out = PLANCK_DARWIN_ERR_BACKEND;
                pyro_set_err(err_ptr, err_len, err ? err.localizedDescription.UTF8String : "compute pipeline compile failed");
                return NULL;
            }
            [pipes addObject:pso];
        }

        id<MTLBuffer> coefBuf = [dev newBufferWithLength:pyro_align16((size_t)total_coef_words * 4u)
                                                 options:MTLResourceStorageModePrivate];
        size_t bandBytes = band_table_len * sizeof(uint32_t);
        id<MTLBuffer> bandsBuf = [dev newBufferWithLength:pyro_align16(bandBytes > 0 ? bandBytes : 16u)
                                                  options:MTLResourceStorageModeShared];
        if (!coefBuf || !bandsBuf) {
            if (err_code_out) *err_code_out = PLANCK_DARWIN_ERR_NOMEM;
            pyro_set_err(err_ptr, err_len, "pyrowave coefficient/band buffer allocation failed");
            return NULL;
        }
        if (band_table_ptr && bandBytes > 0) {
            memcpy(bandsBuf.contents, band_table_ptr, bandBytes);
        }

        NSMutableArray<PlanckPyroSlot *> *slots = [NSMutableArray arrayWithCapacity:PLANCK_PYRO_POOL];
        size_t bpr = ((size_t)width * 4u + 63u) & ~63u;
        NSDictionary *surfProps = @{
            (id)kIOSurfaceWidth: @(width),
            (id)kIOSurfaceHeight: @(height),
            (id)kIOSurfaceBytesPerElement: @(4),
            (id)kIOSurfaceBytesPerRow: @(bpr),
            (id)kIOSurfacePixelFormat: @(0x42475241u),
        };
        for (uint32_t i = 0; i < PLANCK_PYRO_POOL; i++) {
            PlanckPyroSlot *s = [[PlanckPyroSlot alloc] init];
            s.upBuf = [dev newBufferWithLength:pyro_align16(max_frame_bytes)
                                       options:MTLResourceStorageModeShared];
            s.recsBuf = [dev newBufferWithLength:pyro_align16((size_t)max_recs * sizeof(planck_darwin_pyro_rec_t))
                                         options:MTLResourceStorageModeShared];
            s.surface = IOSurfaceCreate((__bridge CFDictionaryRef)surfProps);
            if (!s.upBuf || !s.recsBuf || !s.surface) {
                if (err_code_out) *err_code_out = PLANCK_DARWIN_ERR_NOMEM;
                pyro_set_err(err_ptr, err_len, "pyrowave slot buffer or IOSurface creation failed");
                return NULL;
            }
            MTLTextureDescriptor *td = [MTLTextureDescriptor
                texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm
                                             width:width
                                            height:height
                                         mipmapped:NO];
            td.usage = MTLTextureUsageShaderRead | MTLTextureUsageShaderWrite;
            s.tex = [dev newTextureWithDescriptor:td iosurface:s.surface plane:0];
            if (!s.tex) {
                if (err_code_out) *err_code_out = PLANCK_DARWIN_ERR_BACKEND;
                pyro_set_err(err_ptr, err_len, "pyrowave IOSurface Metal texture creation failed");
                return NULL;
            }
            [slots addObject:s];
        }

        PlanckPyroCtx *ctx = [[PlanckPyroCtx alloc] init];
        ctx.device = dev;
        ctx.queue = queue;
        ctx.pipes = pipes;
        ctx.coefBuf = coefBuf;
        ctx.bandsBuf = bandsBuf;
        ctx.slots = slots;
        ctx.nextSlot = 0;
        ctx.maxFrameBytes = max_frame_bytes;
        ctx.maxRecs = max_recs;
        return (__bridge_retained void *)ctx;
    }
}

int32_t planck_darwin_pyro_aim(void *raw_ctx, uint64_t mtl_queue, uint32_t busy, uint64_t *texture_out) {
    @autoreleasepool {
        if (!raw_ctx || !mtl_queue || !texture_out) return PLANCK_DARWIN_ERR_INVALID;
        PlanckPyroCtx *ctx = (__bridge PlanckPyroCtx *)raw_ctx;
        id<MTLCommandQueue> queue = (__bridge id<MTLCommandQueue>)(void *)(uintptr_t)mtl_queue;
        if (queue.device != ctx.device) return PLANCK_DARWIN_ERR_INVALID;
        if (queue != ctx.queue) {
            // The slots share buffers, and only one queue keeps their order.
            for (PlanckPyroSlot *s in ctx.slots) [s.cb waitUntilCompleted];
            ctx.queue = queue;
        }
        for (uint32_t i = 0; i < PLANCK_PYRO_POOL && (busy >> ctx.nextSlot & 1u); i++)
            ctx.nextSlot = (ctx.nextSlot + 1u) % PLANCK_PYRO_POOL;
        *texture_out = (uint64_t)(uintptr_t)(__bridge void *)ctx.slots[ctx.nextSlot].tex;
        return PLANCK_DARWIN_OK;
    }
}

int32_t planck_darwin_pyro_decode(
    void *raw_ctx, const uint8_t *up_ptr, size_t up_len,
    const planck_darwin_pyro_rec_t *recs_ptr, size_t recs_len,
    const planck_darwin_pyro_dispatch_t *steps_ptr, size_t steps_len,
    uint64_t *iosurface_out, uint32_t *slot_out,
    uint8_t *err_ptr, size_t err_len) {
    @autoreleasepool {
        if (!raw_ctx) {
            pyro_set_err(err_ptr, err_len, "pyrowave decoder closed");
            return PLANCK_DARWIN_ERR_CLOSED;
        }
        PlanckPyroCtx *ctx = (__bridge PlanckPyroCtx *)raw_ctx;
        if (up_len > ctx.maxFrameBytes || recs_len > ctx.maxRecs) {
            pyro_set_err(err_ptr, err_len, "pyrowave frame exceeds slot buffer capacity");
            return PLANCK_DARWIN_ERR_TOO_LARGE;
        }
        uint32_t slotIdx = ctx.nextSlot;
        ctx.nextSlot = (slotIdx + 1u) % PLANCK_PYRO_POOL;
        PlanckPyroSlot *s = ctx.slots[slotIdx];
        if (s.cb) {
            [s.cb waitUntilCompleted];
            s.cb = nil;
        }
        if (up_ptr && up_len > 0) {
            memcpy(s.upBuf.contents, up_ptr, up_len);
        }
        if (recs_ptr && recs_len > 0) {
            memcpy(s.recsBuf.contents, recs_ptr, recs_len * sizeof(planck_darwin_pyro_rec_t));
        }
        id<MTLCommandBuffer> cb = [ctx.queue commandBuffer];
        id<MTLComputeCommandEncoder> enc = [cb computeCommandEncoder];
        [enc setBuffer:ctx.coefBuf offset:0 atIndex:0];
        [enc setBuffer:ctx.bandsBuf offset:0 atIndex:1];
        [enc setBuffer:s.recsBuf offset:0 atIndex:2];
        [enc setBuffer:s.upBuf offset:0 atIndex:3];
        [enc setTexture:s.tex atIndex:0];

        for (size_t i = 0; i < steps_len; i++) {
            const planck_darwin_pyro_dispatch_t *st = &steps_ptr[i];
            if (st->pipe >= 4u) continue;
            [enc setComputePipelineState:ctx.pipes[st->pipe]];
            [enc setBytes:&st->params length:sizeof(planck_darwin_pyro_params_t) atIndex:4];
            MTLSize groups = MTLSizeMake(st->groups_x > 0 ? st->groups_x : 1u,
                                         st->groups_y > 0 ? st->groups_y : 1u, 1u);
            MTLSize threads = MTLSizeMake(st->threads_x > 0 ? st->threads_x : 1u,
                                          st->threads_y > 0 ? st->threads_y : 1u, 1u);
            [enc dispatchThreadgroups:groups threadsPerThreadgroup:threads];
        }
        [enc endEncoding];
        s.cb = cb;
        [cb commit];

        if (iosurface_out) *iosurface_out = (uint64_t)(uintptr_t)s.surface;
        if (slot_out) *slot_out = slotIdx;
        return PLANCK_DARWIN_OK;
    }
}

int32_t planck_darwin_pyro_wait(
    void *raw_ctx, uint32_t slot, double *gpu_secs_out,
    uint8_t *err_ptr, size_t err_len) {
    @autoreleasepool {
        if (!raw_ctx) {
            pyro_set_err(err_ptr, err_len, "pyrowave decoder closed");
            return PLANCK_DARWIN_ERR_CLOSED;
        }
        PlanckPyroCtx *ctx = (__bridge PlanckPyroCtx *)raw_ctx;
        if (slot >= PLANCK_PYRO_POOL) {
            pyro_set_err(err_ptr, err_len, "invalid pyrowave slot index");
            return PLANCK_DARWIN_ERR_INVALID;
        }
        PlanckPyroSlot *s = ctx.slots[slot];
        double secs = 0.0;
        if (s.cb) {
            [s.cb waitUntilCompleted];
            secs = (double)(s.cb.GPUEndTime - s.cb.GPUStartTime);
        }
        if (gpu_secs_out) *gpu_secs_out = secs;
        return PLANCK_DARWIN_OK;
    }
}

int32_t planck_darwin_pyro_read(void *raw_ctx, uint32_t slot, uint8_t *out, size_t cap) {
    @autoreleasepool {
        if (!raw_ctx) return PLANCK_DARWIN_ERR_CLOSED;
        PlanckPyroCtx *ctx = (__bridge PlanckPyroCtx *)raw_ctx;
        if (slot >= PLANCK_PYRO_POOL || !out) return PLANCK_DARWIN_ERR_INVALID;
        PlanckPyroSlot *s = ctx.slots[slot];
        if (!s.cb) return PLANCK_DARWIN_ERR_INVALID;
        [s.cb waitUntilCompleted];
        if (s.cb.status != MTLCommandBufferStatusCompleted) return PLANCK_DARWIN_ERR_BACKEND;
        size_t w = IOSurfaceGetWidth(s.surface), h = IOSurfaceGetHeight(s.surface);
        if (cap / 4u / h < w) return PLANCK_DARWIN_ERR_TOO_LARGE;
        if (IOSurfaceLock(s.surface, kIOSurfaceLockReadOnly, NULL) != kIOReturnSuccess) return PLANCK_DARWIN_ERR_BACKEND;
        const uint8_t *base = IOSurfaceGetBaseAddress(s.surface);
        size_t stride = IOSurfaceGetBytesPerRow(s.surface);
        for (size_t y = 0; y < h; y++) {
            const uint8_t *px = base + stride * y;
            for (size_t x = 0; x < w; x++, px += 4, out += 4) {
                out[0] = px[2];
                out[1] = px[1];
                out[2] = px[0];
                out[3] = 255;
            }
        }
        IOSurfaceUnlock(s.surface, kIOSurfaceLockReadOnly, NULL);
        return PLANCK_DARWIN_OK;
    }
}

void planck_darwin_pyro_close(void *raw_ctx) {
    @autoreleasepool {
        if (!raw_ctx) return;
        PlanckPyroCtx *ctx = (__bridge_transfer PlanckPyroCtx *)raw_ctx;
        for (PlanckPyroSlot *s in ctx.slots) {
            if (s.cb) {
                [s.cb waitUntilCompleted];
                s.cb = nil;
            }
        }
    }
}

#endif /* __APPLE__ */
