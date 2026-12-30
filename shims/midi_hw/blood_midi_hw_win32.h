#ifndef BLOOD_MIDI_HW_WIN32_H
#define BLOOD_MIDI_HW_WIN32_H

/*
 * Blood DSP — Real Windows WinMM Bidirectional Hardware MIDI & Native .syx Dialogs
 *
 * Strictly called off the real-time audio thread (standalone/CLAP GUI thread + WinMM RX callback).
 *   - Enumerates Windows WinMM MIDI outputs & inputs, prioritizing JT-4000M / JT-4000 / SATURN
 *     to index 0, and always appending a "NO DEVICE" sentinel at the end.
 *   - Sends 1/2/3-byte channel MIDI (CC, Note On/Off, Program Change) via `midiOutShortMsg`.
 *   - Sends arbitrary-length SysEx (`F0 ... F7`) via `midiOutLongMsg`.
 *   - Receives multi-buffer USB-MIDI SysEx (`MIM_LONGDATA`) & channel MIDI (`MIM_DATA`)
 *     into CRITICAL_SECTION-protected RX ring buffers.
 *   - Provides native Win32 `.syx` Open/Save dialogs and `%APPDATA%\Blood DSP\<slug>.bdsp` state.
 */

#ifdef _WIN32

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define BLOOD_MIDI_HW_WIN_MAX_PORTS 32u
#define BLOOD_MIDI_HW_WIN_MAX_SYSEX 4096u

typedef struct BloodMidiHwWin BloodMidiHwWin;

BloodMidiHwWin *blood_midi_hw_win_create(const char *client_name);
void blood_midi_hw_win_destroy(BloodMidiHwWin *hw);

/* Returns true if the WinMM MIDI device count changed since the last refresh. */
bool blood_midi_hw_win_ports_dirty(BloodMidiHwWin *hw);

/* Re-enumerates WinMM MIDI outputs/inputs, prioritizes JT-4000M/JT-4000 to index 0,
 * appends "NO DEVICE", reconnects MIDI inputs, and returns total port count (>= 1). */
uint32_t blood_midi_hw_win_refresh_ports(BloodMidiHwWin *hw);

uint32_t blood_midi_hw_win_port_count(const BloodMidiHwWin *hw);
bool blood_midi_hw_win_port_is_valid_hw(const BloodMidiHwWin *hw, uint32_t port_idx);

/* Writes NUL-separated UTF-8 port names into `dst`. Sets `*out_len` to bytes written. */
uint32_t blood_midi_hw_win_copy_port_names_nul(
    const BloodMidiHwWin *hw,
    uint8_t              *dst,
    uint32_t              cap,
    uint32_t             *out_len
);

/* Sends a MIDI 1.0 channel message via midiOutShortMsg. Returns 1=ok, 0=NO DEVICE, -1=error. */
int32_t blood_midi_hw_win_send_midi(
    BloodMidiHwWin *hw,
    uint32_t        port_idx,
    uint8_t         status,
    uint8_t         d1,
    uint8_t         d2
);

/* Sends a complete SysEx message (`F0 ... F7`) via midiOutLongMsg. */
int32_t blood_midi_hw_win_send_sysex(
    BloodMidiHwWin *hw,
    uint32_t        port_idx,
    const uint8_t  *data,
    uint32_t        len
);

/* Pops the oldest complete `F0..F7` SysEx message assembled from WinMM RX. */
int32_t blood_midi_hw_win_pop_rx_sysex(
    BloodMidiHwWin *hw,
    uint8_t        *dst,
    uint32_t        cap,
    uint32_t       *out_len
);

/* Pops the oldest incoming MIDI 1.0 channel message from the input paired with `port_idx`. */
int32_t blood_midi_hw_win_pop_rx_midi(
    BloodMidiHwWin *hw,
    uint32_t        port_idx,
    uint8_t        *out_status,
    uint8_t        *out_d1,
    uint8_t        *out_d2
);

/* Native Win32 Open/Save dialogs restricted to `.syx`. Returns 1=ok, 0=cancelled, -1=error. */
int32_t blood_win_open_syx_file(uint8_t *dst, uint32_t cap, uint32_t *out_len);
int32_t blood_win_save_syx_file(const char *default_name, const uint8_t *data, uint32_t len);

/* Atomic state persistence under %APPDATA%\Blood DSP\<app_slug>.bdsp. */
int32_t blood_win_load_app_state(const char *app_slug, uint8_t *dst, uint32_t cap, uint32_t *out_len);
int32_t blood_win_save_app_state(const char *app_slug, const uint8_t *data, uint32_t len);

#ifdef __cplusplus
}
#endif

#endif /* _WIN32 */
#endif /* BLOOD_MIDI_HW_WIN32_H */
