#ifndef BLOOD_CLAP_GUI_MACOS_H
#define BLOOD_CLAP_GUI_MACOS_H

/*
 * Blood DSP — macOS Dynamic-Class Embedded Retina Canvas2D GUI for CLAP / VST3 / AUv2
 *
 * Uses `objc_allocateClassPair` (zero static Obj-C classes) so multiple Blood DSP
 * plugins can coexist inside the same DAW process without Objective-C class collisions.
 * Renders Blood's Tier-2 `BloodDrawCmdV1` vector stream via CoreGraphics + CoreText
 * (`shims/ui_native/blood_ui_macos.m`) with embedded SIL OFL TrueType fonts.
 */

#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct BloodClapGuiMac BloodClapGuiMac;

typedef enum BloodClapGuiParamEventKind {
    BLOOD_CLAP_GUI_PARAM_GESTURE_BEGIN = 0u,
    BLOOD_CLAP_GUI_PARAM_VALUE         = 1u,
    BLOOD_CLAP_GUI_PARAM_GESTURE_END   = 2u,
} BloodClapGuiParamEventKind;

typedef void (*BloodClapGuiMidiFn)(void *user_data, uint8_t status, uint8_t d1, uint8_t d2);
typedef void (*BloodClapGuiParamFn)(void *user_data, uint32_t kind, uint32_t param_id, double value);
typedef bool (*BloodClapGuiContextMenuFn)(
    void    *user_data,
    bool     has_param,
    uint32_t param_id,
    int32_t  x,
    int32_t  y
);

BloodClapGuiMac *blood_clap_gui_mac_create(
    uint64_t            shared_handle,
    pthread_mutex_t    *shared_mutex,
    const char         *plugin_name,
    BloodClapGuiMidiFn  midi_cb,
    void               *midi_user_data
);

BloodClapGuiMac *blood_clap_gui_mac_create_ex(
    uint64_t             shared_handle,
    pthread_mutex_t     *shared_mutex,
    const char          *plugin_name,
    BloodClapGuiMidiFn   midi_cb,
    void                *midi_user_data,
    const uint32_t      *param_ids,
    uint32_t             param_count,
    BloodClapGuiParamFn  param_cb,
    void                *param_user_data
);

void blood_clap_gui_mac_set_context_menu_cb(
    BloodClapGuiMac          *gui,
    BloodClapGuiContextMenuFn cb,
    void                     *user_data
);

void blood_clap_gui_mac_destroy(BloodClapGuiMac *gui);

bool blood_clap_gui_mac_get_size(BloodClapGuiMac *gui, uint32_t *out_w, uint32_t *out_h);
bool blood_clap_gui_mac_get_logical_size(BloodClapGuiMac *gui, uint32_t *out_w, uint32_t *out_h);
bool blood_clap_gui_mac_set_size(BloodClapGuiMac *gui, uint32_t w, uint32_t h);
bool blood_clap_gui_mac_set_parent(BloodClapGuiMac *gui, void *parent_nsview);
bool blood_clap_gui_mac_show(BloodClapGuiMac *gui);
bool blood_clap_gui_mac_hide(BloodClapGuiMac *gui);
void *blood_clap_gui_mac_get_view(BloodClapGuiMac *gui);
void blood_clap_gui_mac_idle(BloodClapGuiMac *gui);
void blood_clap_gui_mac_drop_frame_cache(uint64_t shared_handle);

#ifdef __cplusplus
}
#endif

#endif /* BLOOD_CLAP_GUI_MACOS_H */
