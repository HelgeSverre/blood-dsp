#ifndef BLOOD_CLAP_GUI_WIN32_H
#define BLOOD_CLAP_GUI_WIN32_H

/*
 * Blood DSP — Windows Direct2D Embedded Child-HWND GUI for CLAP / VST3
 *
 * Uses per-module uniquely named `WNDCLASSW` (`WS_CHILD`), Per-Monitor V2 DPI
 * scaling, Windows UI Automation (UIA) accessibility (`WM_GETOBJECT`), and
 * per-instance mutex locking around `blood_dsp_v1_gui_*`.
 */

#ifdef _WIN32

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct BloodClapGuiWin BloodClapGuiWin;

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

BloodClapGuiWin *blood_clap_gui_win_create(
    uint64_t            shared_handle,
    void               *shared_mutex,
    const char         *plugin_name,
    BloodClapGuiMidiFn  midi_cb,
    void               *midi_user_data
);

BloodClapGuiWin *blood_clap_gui_win_create_ex(
    uint64_t             shared_handle,
    void                *shared_mutex,
    const char          *plugin_name,
    BloodClapGuiMidiFn   midi_cb,
    void                *midi_user_data,
    const uint32_t      *param_ids,
    uint32_t             param_count,
    BloodClapGuiParamFn  param_cb,
    void                *param_user_data
);

void blood_clap_gui_win_set_context_menu_cb(
    BloodClapGuiWin          *gui,
    BloodClapGuiContextMenuFn cb,
    void                     *user_data
);

void blood_clap_gui_win_destroy(BloodClapGuiWin *gui);
bool blood_clap_gui_win_get_size(BloodClapGuiWin *gui, uint32_t *out_w, uint32_t *out_h);
bool blood_clap_gui_win_get_logical_size(BloodClapGuiWin *gui, uint32_t *out_w, uint32_t *out_h);
bool blood_clap_gui_win_set_size(BloodClapGuiWin *gui, uint32_t w, uint32_t h);
bool blood_clap_gui_win_set_parent(BloodClapGuiWin *gui, void *parent_hwnd);
void *blood_clap_gui_win_get_hwnd(BloodClapGuiWin *gui);
bool blood_clap_gui_win_show(BloodClapGuiWin *gui);
bool blood_clap_gui_win_hide(BloodClapGuiWin *gui);

/* Returns the number of exposed UIA accessibility parameter controls (for diagnostics/tests). */
uint32_t blood_clap_gui_win_get_a11y_count(BloodClapGuiWin *gui);

#ifdef __cplusplus
}
#endif

#endif /* _WIN32 */
#endif /* BLOOD_CLAP_GUI_WIN32_H */
