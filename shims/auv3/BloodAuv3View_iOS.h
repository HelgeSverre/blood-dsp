#ifndef BLOOD_AUV3_VIEW_IOS_H
#define BLOOD_AUV3_VIEW_IOS_H

/*
 * Blood DSP — iOS / iPadOS UIKit Native Retina Canvas2D View for AUv3
 *
 * Self-contained UIKit + CoreGraphics + CoreText renderer executing Blood's
 * Tier-2 `BloodDrawCmdV1` (opcodes 0..19) at native `UIScreen.mainScreen.scale`
 * Retina sharpness with touch input, double-tap detection, proportional bounds
 * scaling, and live `AUParameterTree` touch/value/release automation forwarding.
 */

#import <TargetConditionals.h>

#if TARGET_OS_IPHONE

#import <UIKit/UIKit.h>
#import "BloodAuv3AudioUnit.h"

NS_ASSUME_NONNULL_BEGIN

@interface BloodAuv3View_iOS : UIView

@property (nonatomic, weak, readonly, nullable) BloodAuv3AudioUnit *audioUnit;
@property (nonatomic, readonly) uint32_t logicalWidth;
@property (nonatomic, readonly) uint32_t logicalHeight;

- (instancetype)initWithFrame:(CGRect)frame
                 logicalWidth:(uint32_t)logicalW
                logicalHeight:(uint32_t)logicalH;

- (void)configureLogicalWidth:(uint32_t)logicalW logicalHeight:(uint32_t)logicalH;
- (void)attachAudioUnit:(nullable BloodAuv3AudioUnit *)audioUnit;
- (void)pumpFrame;
- (void)endAllParameterGestures;

@end

NS_ASSUME_NONNULL_END

#endif /* TARGET_OS_IPHONE */

#endif /* BLOOD_AUV3_VIEW_IOS_H */
