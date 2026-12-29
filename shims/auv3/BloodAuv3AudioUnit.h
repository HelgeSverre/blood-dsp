#ifndef BLOOD_AUV3_AUDIO_UNIT_H
#define BLOOD_AUV3_AUDIO_UNIT_H

/*
 * Blood DSP — Reusable AUv3 (`AUAudioUnit`) Adapter for macOS & iOS (`ios-arm64`)
 *
 * Driven purely by `BLOOD_PLUGIN_MANIFEST_HEADER` (`tools/gen_plugin_meta.py`)
 * and Blood's `blood_dsp_v1_*` C-ABI. Supports MIDI 1.0, SysEx, and native
 * Apple MIDI 2.0 UMP (`AURenderEventMIDIEventList`).
 */

#import <AudioToolbox/AudioToolbox.h>

NS_ASSUME_NONNULL_BEGIN

@interface BloodAuv3AudioUnit : AUAudioUnit
@property (nonatomic, readonly) uint64_t bloodSharedHandle;
- (void)lockBloodShared;
- (void)unlockBloodShared;
@end

NS_ASSUME_NONNULL_END

#endif /* BLOOD_AUV3_AUDIO_UNIT_H */
