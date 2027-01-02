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
void blood_clap_gui_win_drop_frame_cache(uint64_t shared_handle);

/* Returns the number of exposed UIA accessibility parameter controls (for diagnostics/tests). */
uint32_t blood_clap_gui_win_get_a11y_count(BloodClapGuiWin *gui);

/*
 * Test actions, used by the standalone's --click / --drop / --ole-drop flags. Each one goes through
 * the code a real user action reaches:
 *   CLICK         WM_LBUTTONDOWN + WM_LBUTTONUP at (x, y) in logical pixels
 *   WM_DROPFILES  posts an HDROP for `utf8_path` to the editor window (plugins with file_types)
 *   OLE_DROP      calls the registered IDropTarget with the shell's IDataObject for `utf8_path`
 * Returns false when the action could not be carried out or, for OLE_DROP, the drop was refused.
 */
#define BLOOD_CLAP_GUI_TEST_CLICK        1
#define BLOOD_CLAP_GUI_TEST_WM_DROPFILES 2
#define BLOOD_CLAP_GUI_TEST_OLE_DROP     3
bool blood_clap_gui_win_test_action(BloodClapGuiWin *gui, int kind, const char *utf8_path, float x, float y);

#ifdef __cplusplus
}
#endif

#endif /* _WIN32 */
#endif /* BLOOD_CLAP_GUI_WIN32_H */
