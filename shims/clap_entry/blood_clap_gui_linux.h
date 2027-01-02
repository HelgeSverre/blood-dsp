#ifndef BLOOD_CLAP_GUI_LINUX_H
#define BLOOD_CLAP_GUI_LINUX_H

/*
 * Blood DSP — Linux X11 + Cairo/Pango Embedded Child-Window GUI for CLAP / VST3
 *
 * Uses per-instance `Display*` (zero shared global X11 state), `_XEMBED_INFO`,
 * double-buffered Cairo rendering, AT-SPI2 / keyboard accessibility, and
 * per-instance `pthread_mutex_t` locking.
 */

#if defined(__linux__)

#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct BloodClapGuiLinux BloodClapGuiLinux;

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

BloodClapGuiLinux *blood_clap_gui_linux_create(
    uint64_t            shared_handle,
    pthread_mutex_t    *shared_mutex,
    const char         *plugin_name,
    BloodClapGuiMidiFn  midi_cb,
    void               *midi_user_data
);

BloodClapGuiLinux *blood_clap_gui_linux_create_ex(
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

void blood_clap_gui_linux_set_context_menu_cb(
    BloodClapGuiLinux        *gui,
    BloodClapGuiContextMenuFn cb,
    void                     *user_data
);

void blood_clap_gui_linux_destroy(BloodClapGuiLinux *gui);
bool blood_clap_gui_linux_get_size(BloodClapGuiLinux *gui, uint32_t *out_w, uint32_t *out_h);
bool blood_clap_gui_linux_get_logical_size(BloodClapGuiLinux *gui, uint32_t *out_w, uint32_t *out_h);
bool blood_clap_gui_linux_set_size(BloodClapGuiLinux *gui, uint32_t w, uint32_t h);
bool blood_clap_gui_linux_set_parent(BloodClapGuiLinux *gui, unsigned long parent_x11_win);
unsigned long blood_clap_gui_linux_get_xwindow(BloodClapGuiLinux *gui);
bool blood_clap_gui_linux_show(BloodClapGuiLinux *gui);
bool blood_clap_gui_linux_hide(BloodClapGuiLinux *gui);
void blood_clap_gui_linux_drop_frame_cache(uint64_t shared_handle);

/* Returns the number of exposed AT-SPI2 / keyboard accessibility parameter controls. */
uint32_t blood_clap_gui_linux_get_a11y_count(BloodClapGuiLinux *gui);

#ifdef __cplusplus
}
#endif

#endif /* __linux__ */
#endif /* BLOOD_CLAP_GUI_LINUX_H */
