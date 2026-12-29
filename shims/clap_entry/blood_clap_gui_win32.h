#ifndef BLOOD_CLAP_GUI_WIN32_H
#define BLOOD_CLAP_GUI_WIN32_H

/*
 * Blood DSP — Windows Direct2D Embedded Child-HWND GUI for CLAP / VST3
 *
 * Uses per-module uniquely named `WNDCLASSW` (`WS_CHILD`), Per-Monitor V2 DPI
 * scaling, and per-instance mutex locking around `blood_dsp_v1_gui_*`.
 */

#ifdef _WIN32

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct BloodClapGuiWin BloodClapGuiWin;

typedef void (*BloodClapGuiMidiFn)(void *user_data, uint8_t status, uint8_t d1, uint8_t d2);

BloodClapGuiWin *blood_clap_gui_win_create(
    uint64_t            shared_handle,
    void               *shared_mutex,
    const char         *plugin_name,
    BloodClapGuiMidiFn  midi_cb,
    void               *midi_user_data
);

void blood_clap_gui_win_destroy(BloodClapGuiWin *gui);
bool blood_clap_gui_win_get_size(BloodClapGuiWin *gui, uint32_t *out_w, uint32_t *out_h);
bool blood_clap_gui_win_set_parent(BloodClapGuiWin *gui, void *parent_hwnd);
bool blood_clap_gui_win_show(BloodClapGuiWin *gui);
bool blood_clap_gui_win_hide(BloodClapGuiWin *gui);

#ifdef __cplusplus
}
#endif

#endif /* _WIN32 */
#endif /* BLOOD_CLAP_GUI_WIN32_H */
