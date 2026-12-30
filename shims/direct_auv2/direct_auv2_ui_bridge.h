#ifndef BLOOD_DIRECT_AUV2_UI_BRIDGE_H
#define BLOOD_DIRECT_AUV2_UI_BRIDGE_H

/*
 * Blood DSP — Direct C11 AUv2 In-Process CocoaUI Bridge Contract
 *
 * Shared between `direct_auv2_shim.c` and `direct_auv2_ui_macos.m`.
 * Scopes Objective-C factory & wrapper view class names per `BLOOD_RT_PREFIX`
 * so multiple Direct AUv2 components coexist inside a single DAW with zero
 * Objective-C class collisions.
 */

#ifdef __APPLE__

#include <AudioToolbox/AudioToolbox.h>
#include <pthread.h>
#include <stdint.h>

#include "blood_dsp_v1.h"
#include "blood_plugin_profile.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Private in-process property ID ('bDUI' = 0x62445549 >= 64000 custom AU range) */
#define kBloodDirectAuUiBridgeProp ((AudioUnitPropertyID)0x62445549u)

#define BLOOD_DAU_STR2(x) #x
#define BLOOD_DAU_STR(x)  BLOOD_DAU_STR2(x)

#define BLOOD_DAU_FACTORY_CLS      BLOOD_CAT(BloodDirectAuViewFactory_, BLOOD_RT_PREFIX)
#define BLOOD_DAU_FACTORY_CLS_NAME BLOOD_DAU_STR(BLOOD_DAU_FACTORY_CLS)
#define BLOOD_DAU_HOST_VIEW_CLS    BLOOD_CAT(BloodDirectAuHostView_, BLOOD_RT_PREFIX)

typedef void (*BloodDirectAuMidiPushFn)(void *au_ctx, uint8_t status, uint8_t d1, uint8_t d2);

typedef struct BloodDirectAuUiBridge {
    uint64_t                  shared_handle;
    pthread_mutex_t          *shared_mutex;
    uint32_t                  plugin_index;
    const BloodPluginProfile *profile;
    BloodDirectAuMidiPushFn   midi_push_fn;
    void                     *midi_push_ctx;
} BloodDirectAuUiBridge;

#ifdef __cplusplus
}
#endif

#endif /* __APPLE__ */

#endif /* BLOOD_DIRECT_AUV2_UI_BRIDGE_H */
