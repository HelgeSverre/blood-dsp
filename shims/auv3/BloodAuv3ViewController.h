#ifndef BLOOD_AUV3_VIEW_CONTROLLER_H
#define BLOOD_AUV3_VIEW_CONTROLLER_H

/*
 * Blood DSP — AUv3 View Controller (AppKit on macOS / UIKit on iOS & iPadOS)
 *
 * Hosts Blood's Tier-2 `BloodDrawCmdV1` Retina vector renderer directly inside
 * Logic Pro, GarageBand, MainStage, Logic Pro for iPad, AUM, and Cubasis.
 */

#import <TargetConditionals.h>
#import <CoreAudioKit/CoreAudioKit.h>
#import "BloodAuv3AudioUnit.h"

NS_ASSUME_NONNULL_BEGIN

@interface BloodAuv3ViewController : AUViewController <AUAudioUnitFactory>
@property (nonatomic, strong, nullable) BloodAuv3AudioUnit *audioUnit;
@end

NS_ASSUME_NONNULL_END

#endif /* BLOOD_AUV3_VIEW_CONTROLLER_H */
