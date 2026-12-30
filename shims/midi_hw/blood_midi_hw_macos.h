#ifndef BLOOD_MIDI_HW_MACOS_H
#define BLOOD_MIDI_HW_MACOS_H

/*
 * Blood DSP — Real macOS CoreMIDI Bidirectional Hardware I/O & Native .syx Dialogs
 *
 * Strictly called off the real-time audio thread (standalone GUI main thread + CoreMIDI RX thread).
 *   - Enumerates macOS CoreMIDI destinations & sources, prioritizing JT-4000M / JT-4000 to index 0,
 *     and always appending a "NO DEVICE" sentinel at the end.
 *   - Sends 1/2/3-byte MIDI messages (CC, Note On/Off, Program Change) via CoreMIDI `MIDISend`.
 *   - Sends arbitrary-length SysEx (`F0 ... F7`) asynchronously via `MIDISendSysex`.
 *   - Assembles multi-packet USB-MIDI SysEx in `MIDIReadProc` into a mutex-protected RX ring buffer.
 *   - Provides native macOS `NSOpenPanel` / `NSSavePanel` helpers restricted to `.syx`.
 */

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define BLOOD_MIDI_HW_MAC_MAX_PORTS 32u
#define BLOOD_MIDI_HW_MAC_MAX_SYSEX 4096u

typedef struct BloodMidiHwMac BloodMidiHwMac;

BloodMidiHwMac *blood_midi_hw_mac_create(const char *client_name);
void blood_midi_hw_mac_destroy(BloodMidiHwMac *hw);

/* Returns true if CoreMIDI signaled a hardware topology change since the last refresh. */
bool blood_midi_hw_mac_ports_dirty(BloodMidiHwMac *hw);

/* Re-enumerates CoreMIDI destinations/sources, prioritizes JT-4000M/JT-4000 to index 0,
 * appends "NO DEVICE", reconnects MIDI sources, and returns total port count (>= 1). */
uint32_t blood_midi_hw_mac_refresh_ports(BloodMidiHwMac *hw);

uint32_t blood_midi_hw_mac_port_count(const BloodMidiHwMac *hw);
bool blood_midi_hw_mac_port_is_valid_hw(const BloodMidiHwMac *hw, uint32_t port_idx);

/* Writes NUL-separated UTF-8 port names into `dst` (each terminated by '\0').
 * Sets `*out_len` to total bytes written and returns number of ports written. */
uint32_t blood_midi_hw_mac_copy_port_names_nul(
    const BloodMidiHwMac *hw,
    uint8_t              *dst,
    uint32_t              cap,
    uint32_t             *out_len
);

/* Sends a MIDI 1.0 channel message (CC, Note On/Off, Program Change, etc.) via MIDISend.
 * Returns 1 on success, 0 if port is NO DEVICE / disconnected, -1 on error. */
int32_t blood_midi_hw_mac_send_midi(
    BloodMidiHwMac *hw,
    uint32_t        port_idx,
    uint8_t         status,
    uint8_t         d1,
    uint8_t         d2
);

/* Sends a complete SysEx message (F0 ... F7) asynchronously via MIDISendSysex.
 * Returns 1 on success, 0 if port is NO DEVICE / disconnected, -1 on error. */
int32_t blood_midi_hw_mac_send_sysex(
    BloodMidiHwMac *hw,
    uint32_t        port_idx,
    const uint8_t  *data,
    uint32_t        len
);

/* Pops the oldest complete F0..F7 SysEx message assembled from CoreMIDI RX.
 * Returns 1 if a frame was popped, 0 if queue is empty, -1 if `cap` was too small. */
int32_t blood_midi_hw_mac_pop_rx_sysex(
    BloodMidiHwMac *hw,
    uint8_t        *dst,
    uint32_t        cap,
    uint32_t       *out_len
);

/* Pops the oldest incoming MIDI 1.0 channel message (Note On/Off, CC, Program Change, etc.)
 * received from the CoreMIDI source paired with `port_idx` (filtering out unrelated ports).
 * Returns 1 if a message was popped, 0 if empty. */
int32_t blood_midi_hw_mac_pop_rx_midi(
    BloodMidiHwMac *hw,
    uint32_t        port_idx,
    uint8_t        *out_status,
    uint8_t        *out_d1,
    uint8_t        *out_d2
);

/* Native macOS NSOpenPanel restricted to `.syx`. Returns 1=opened, 0=cancelled, -1=error. */
int32_t blood_macos_open_syx_file(uint8_t *dst, uint32_t cap, uint32_t *out_len);

/* Native macOS NSSavePanel restricted to `.syx`. Returns 1=saved, 0=cancelled, -1=error. */
int32_t blood_macos_save_syx_file(const char *default_name, const uint8_t *data, uint32_t len);

/* Atomic state persistence under ~/Library/Application Support/Blood DSP/<app_slug>.bdsp.
 * Returns 1 on success, 0 if no file exists yet (load), -1 on error. */
int32_t blood_macos_load_app_state(const char *app_slug, uint8_t *dst, uint32_t cap, uint32_t *out_len);
int32_t blood_macos_save_app_state(const char *app_slug, const uint8_t *data, uint32_t len);

#ifdef __cplusplus
}
#endif

#endif /* BLOOD_MIDI_HW_MACOS_H */
