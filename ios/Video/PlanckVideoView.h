// Copyright 2026 Planck contributors. Licensed under the Apache License, Version 2.0.
#import <UIKit/UIKit.h>

NS_ASSUME_NONNULL_BEGIN

/// Aspect-fit Metal playback. Create and reset on the main thread.
@interface PlanckVideoView : UIView
/// Borrowed by planck.mobile_video.submit. Keep this view alive and stop the
/// decode worker before reset or release. Read the new handle after reset.
@property(nonatomic, readonly) uint64_t handle;
/// Drawables presented since reset. On Simulator only, counts completed
/// Metal command buffers since that SDK omits display timestamps.
@property(nonatomic, readonly) uint64_t presentedFrames;
- (void)reset;
@end

NS_ASSUME_NONNULL_END
