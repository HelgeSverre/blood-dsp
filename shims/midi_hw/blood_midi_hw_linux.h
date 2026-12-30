#ifndef BLOOD_MIDI_HW_LINUX_H
#define BLOOD_MIDI_HW_LINUX_H

/*
 * Blood DSP — Real Linux RawMIDI Bidirectional Hardware MIDI & XDG Persistence
 *
 * Zero extra build dependencies (uses kernel `/dev/snd/midiC*D*` + `/sys/class/sound/card*`
 * directly with POSIX `poll()`). Strictly called off the real-time audio thread.
 */

#if defined(__linux__)

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define BLOOD_MIDI_HW_LINUX_MAX_PORTS 32u
#define BLOOD_MIDI_HW_LINUX_MAX_SYSEX 4096u

typedef struct BloodMidiHwLinux BloodMidiHwLinux;

BloodMidiHwLinux *blood_midi_hw_linux_create(const char *client_name);
void blood_midi_hw_linux_destroy(BloodMidiHwLinux *hw);

bool blood_midi_hw_linux_ports_dirty(BloodMidiHwLinux *hw);
uint32_t blood_midi_hw_linux_refresh_ports(BloodMidiHwLinux *hw);

uint32_t blood_midi_hw_linux_port_count(const BloodMidiHwLinux *hw);
bool blood_midi_hw_linux_port_is_valid_hw(const BloodMidiHwLinux *hw, uint32_t port_idx);

uint32_t blood_midi_hw_linux_copy_port_names_nul(
    const BloodMidiHwLinux *hw,
    uint8_t                *dst,
    uint32_t                cap,
    uint32_t               *out_len
);

int32_t blood_midi_hw_linux_send_midi(
    BloodMidiHwLinux *hw,
    uint32_t          port_idx,
    uint8_t           status,
    uint8_t           d1,
    uint8_t           d2
);

int32_t blood_midi_hw_linux_send_sysex(
    BloodMidiHwLinux *hw,
    uint32_t          port_idx,
    const uint8_t    *data,
    uint32_t          len
);

int32_t blood_midi_hw_linux_pop_rx_sysex(
    BloodMidiHwLinux *hw,
    uint8_t          *dst,
    uint32_t          cap,
    uint32_t         *out_len
);

int32_t blood_midi_hw_linux_pop_rx_midi(
    BloodMidiHwLinux *hw,
    uint32_t          port_idx,
    uint8_t          *out_status,
    uint8_t          *out_d1,
    uint8_t          *out_d2
);

int32_t blood_linux_open_syx_file(uint8_t *dst, uint32_t cap, uint32_t *out_len);
int32_t blood_linux_save_syx_file(const char *default_name, const uint8_t *data, uint32_t len);
int32_t blood_linux_load_app_state(const char *app_slug, uint8_t *dst, uint32_t cap, uint32_t *out_len);
int32_t blood_linux_save_app_state(const char *app_slug, const uint8_t *data, uint32_t len);

#ifdef __cplusplus
}
#endif

#endif /* __linux__ */
#endif /* BLOOD_MIDI_HW_LINUX_H */
