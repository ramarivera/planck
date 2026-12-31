// Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0.
#import <CoreImage/CoreImage.h>
#import <Metal/Metal.h>

/// The Blood worker owns the order of submissions. The output block must
/// return without waiting on the display.
@interface PlanckVideoDecoder : NSObject
- (instancetype)initWithOutput:(void (^)(CIImage *image))output;
@end

/// Encode the conversion and aspect fit into the caller's command buffer.
/// The same path works with a drawable or an offscreen texture.
void PlanckRenderVideo(CIContext *context, CIImage *image,
                       id<MTLTexture> texture, id<MTLCommandBuffer> commands);
