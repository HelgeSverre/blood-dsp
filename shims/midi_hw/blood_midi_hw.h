#ifndef BLOOD_MIDI_HW_H
#define BLOOD_MIDI_HW_H

/*
 * Blood DSP — Direct OS MIDI Hardware Transport Shim (`shims/midi_hw/`)
 *
 * Strictly called OFF the real-time audio thread (behind Blood's `service MidiHardware`).
 * Supports CoreMIDI UMP (`MIDISendEventList` / macOS 14+ `MIDISendUMPSysex`) on macOS
 * with an explicit monotonic `deadline_ns` timebase to keep OS TX jitter measurable.
 */

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct BloodMidiHwHandle BloodMidiHwHandle;

typedef struct BloodMidiHwPortInfo {
    uint64_t endpoint_id;
    char name[128];
    uint8_t is_input;
    uint8_t supports_ump;
} BloodMidiHwPortInfo;

typedef void (*BloodMidiHwRxCallback)(void *ctx, uint64_t endpoint_id, const uint8_t *bytes, uint32_t len, uint64_t timestamp_ns);

BloodMidiHwHandle *blood_midi_hw_open(const char *client_name, BloodMidiHwRxCallback rx_cb, void *rx_ctx);
void blood_midi_hw_close(BloodMidiHwHandle *h);

uint32_t blood_midi_hw_list_ports(BloodMidiHwHandle *h, BloodMidiHwPortInfo *out_ports, uint32_t max_ports);
int32_t blood_midi_hw_connect_input(BloodMidiHwHandle *h, uint64_t endpoint_id);
int32_t blood_midi_hw_send_bytes(BloodMidiHwHandle *h, uint64_t endpoint_id, const uint8_t *bytes, uint32_t len, uint64_t deadline_ns);
uint64_t blood_midi_hw_now_ns(void);

#ifdef __cplusplus
}
#endif

#endif /* BLOOD_MIDI_HW_H */
