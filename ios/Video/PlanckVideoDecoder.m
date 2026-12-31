// Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0.
#import "PlanckVideoDecoder.h"
#import <TargetConditionals.h>
#import <VideoToolbox/VideoToolbox.h>

@implementation PlanckVideoDecoder {
    VTDecompressionSessionRef _session;
    CMVideoFormatDescriptionRef _format;
    void (^_output)(CIImage *);
}

- (instancetype)initWithOutput:(void (^)(CIImage *))output {
    if ((self = [super init])) _output = [output copy];
    return self;
}

- (void)invalidate {
    if (_session) {
        VTDecompressionSessionInvalidate(_session);
        CFRelease(_session);
        _session = NULL;
    }
    if (_format) {
        CFRelease(_format);
        _format = NULL;
    }
}

- (void)dealloc {
    [self invalidate];
}

- (OSStatus)configure:(CMVideoCodecType)codec sets:(const uint8_t *)bytes length:(size_t)length {
    // Blood supplies one BE32 length per set. Keep multiple PPS entries.
    const uint8_t *sets[512];
    size_t sizes[512];
    size_t count = 0;
    while (length) {
        if (length < 4 || count == sizeof(sets) / sizeof(sets[0])) return kVTParameterErr;
        uint32_t n;
        memcpy(&n, bytes, 4);
        n = CFSwapInt32BigToHost(n);
        if (!n || n > length - 4) return kVTParameterErr;
        sets[count] = bytes + 4;
        sizes[count++] = n;
        bytes += 4 + (size_t)n;
        length -= 4 + (size_t)n;
    }
    CMVideoFormatDescriptionRef format = NULL;
    OSStatus status = codec == kCMVideoCodecType_HEVC
        ? CMVideoFormatDescriptionCreateFromHEVCParameterSets(NULL, count, sets, sizes, 4, NULL, &format)
        : CMVideoFormatDescriptionCreateFromH264ParameterSets(NULL, count, sets, sizes, 4, &format);
    if (status) return status;
    if (_format && CMFormatDescriptionEqual(_format, format)) {
        CFRelease(format);
        return noErr;
    }

    [self invalidate];
    _format = format;
#if TARGET_OS_SIMULATOR
    // The iOS Simulator provides software VideoToolbox decoders only.
    NSDictionary *spec = nil;
#else
    NSDictionary *spec = @{
        (__bridge NSString *)kVTVideoDecoderSpecification_RequireHardwareAcceleratedVideoDecoder: @YES,
    };
#endif
    // Preserve the decoder's native pixel format and color attachments.
    NSDictionary *attrs = @{
        (__bridge NSString *)kCVPixelBufferIOSurfacePropertiesKey: @{},
        (__bridge NSString *)kCVPixelBufferMetalCompatibilityKey: @YES,
    };
    status = VTDecompressionSessionCreate(NULL, format, (__bridge CFDictionaryRef)spec,
                                          (__bridge CFDictionaryRef)attrs, NULL, &_session);
    if (!status) VTSessionSetProperty(_session, kVTDecompressionPropertyKey_RealTime, kCFBooleanTrue);
    return status;
}

- (OSStatus)decode:(CMVideoCodecType)codec sync:(BOOL)sync
              sets:(const uint8_t *)sets length:(size_t)setLength
            sample:(const uint8_t *)bytes length:(size_t)length pts:(int64_t)pts {
    if (setLength) {
        if (!sync) return kVTVideoDecoderBadDataErr;
        OSStatus status = [self configure:codec sets:sets length:setLength];
        if (status) return status;
    }
    if (!_session || CMFormatDescriptionGetMediaSubType(_format) != codec) {
        return kVTVideoDecoderBadDataErr;
    }

    // Both async and temporal processing are off. VideoToolbox completes
    // this picture before returning, so CoreMedia can borrow Blood's sample.
    CMBlockBufferRef block = NULL;
    OSStatus status = CMBlockBufferCreateWithMemoryBlock(NULL, (void *)bytes, length,
        kCFAllocatorNull, NULL, 0, length, 0, &block);
    if (status) return status;
    CMSampleTimingInfo timing = {kCMTimeInvalid, CMTimeMake(pts, 1000000), kCMTimeInvalid};
    CMSampleBufferRef sample = NULL;
    status = CMSampleBufferCreateReady(NULL, block, _format, 1, 1, &timing, 1, &length, &sample);
    CFRelease(block);
    if (status) return status;

    __block OSStatus result = kVTVideoDecoderBadDataErr;
    status = VTDecompressionSessionDecodeFrameWithOutputHandler(_session, sample, 0, NULL,
        ^(OSStatus err, VTDecodeInfoFlags flags, CVImageBufferRef buffer, CMTime timestamp, CMTime duration) {
            (void)timestamp;
            (void)duration;
            if (err) {
                result = err;
            } else if (buffer && !(flags & kVTDecodeInfo_FrameDropped)) {
                self->_output([CIImage imageWithCVPixelBuffer:buffer]);
                result = noErr;
            }
        });
    CFRelease(sample);
    return status ?: result;
}
@end

// planck.mobile_video.Native.decode. Slices expand to pointer and size.
int32_t planck_ios_video_decode(uint64_t handle, uint32_t hevc, uint32_t sync,
                               const uint8_t *sets, size_t setLength,
                               const uint8_t *sample, size_t length, int64_t pts) {
    @autoreleasepool {
        if (!handle || !sample || !length || (setLength && !sets)) return kVTParameterErr;
        PlanckVideoDecoder *decoder = (__bridge PlanckVideoDecoder *)(void *)(uintptr_t)handle;
        CMVideoCodecType codec = hevc ? kCMVideoCodecType_HEVC : kCMVideoCodecType_H264;
        OSStatus status = [decoder decode:codec sync:sync sets:sets length:setLength
                                   sample:sample length:length pts:pts];
        // Preserve the session on transient non-sync frame drops so recovery on
        // the next IDR is instant; invalidate on fatal session/parameter failures.
        if (status && (sync || status == kVTInvalidSessionErr || status == kVTVideoDecoderMalfunctionErr
                       || status == kVTVideoDecoderNotAvailableNowErr)) {
            [decoder invalidate];
        }
        return status;
    }
}

void PlanckRenderVideo(CIContext *context, CIImage *image,
                       id<MTLTexture> texture, id<MTLCommandBuffer> commands) {
    CGRect bounds = CGRectMake(0, 0, texture.width, texture.height);
    CGRect src = image.extent;
    CGFloat scale = MIN(texture.width / src.size.width, texture.height / src.size.height);
    CGFloat x = CGRectGetMidX(bounds) - scale * CGRectGetMidX(src);
    // Core Image's Metal render target already maps bottom-left CI coordinates
    // onto top-down Metal drawables; keep +scale so the desktop renders upright.
    CGFloat y = CGRectGetMidY(bounds) - scale * CGRectGetMidY(src);
    CIImage *fit = [image imageByApplyingTransform:CGAffineTransformMake(scale, 0, 0, scale, x, y)];
    CIImage *black = [CIImage imageWithColor:CIColor.blackColor];
    static CGColorSpaceRef sRGB;
    static dispatch_once_t once;
    dispatch_once(&once, ^{ sRGB = CGColorSpaceCreateWithName(kCGColorSpaceSRGB); });
    // Keep the CVPixelBuffer out of the decoder pool until the GPU has
    // finished sampling it, even when the render queue moves to a new frame.
    [commands addCompletedHandler:^(id<MTLCommandBuffer> finished) {
        (void)finished;
        (void)image;
    }];
    [context render:[fit imageByCompositingOverImage:black] toMTLTexture:texture
        commandBuffer:commands bounds:bounds colorSpace:sRGB];
}
