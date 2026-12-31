#ifndef BLOOD_DSP_V1_H
#define BLOOD_DSP_V1_H

/*
 * Blood DSP C-ABI v1.
 * Every shared struct is verified against `blood build --emit-header` on BOTH
 * 64-bit native (arm64/x86_64) AND 32-bit wasm32 via `_Static_assert`.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define BLOOD_DSP_ABI_VERSION 0x00010000u

/* Non-zero success contract: 0 is reserved strictly for caught @export traps! */
typedef enum BloodStatusV1 {
    BLOOD_TRAP_OR_FAULT   =  0,
    BLOOD_OK              =  1,
    BLOOD_OK_DECLINED     =  2,
    BLOOD_ERR_FAILED      = -1,
    BLOOD_ERR_INVALID_ARG = -2,
    BLOOD_ERR_CORRUPT     = -3,
    BLOOD_ERR_OVERFLOW    = -4,
    BLOOD_ERR_BUSY        = -5,
    BLOOD_ERR_OVERLAP_OUT = -6,
} BloodStatusV1;

typedef enum BloodProcessStatusV1 {
    BLOOD_PROC_CONTINUE              = 1,
    BLOOD_PROC_CONTINUE_IF_NOT_QUIET = 2,
    BLOOD_PROC_TAIL                  = 3,
    BLOOD_PROC_SLEEP                 = 4,
} BloodProcessStatusV1;

typedef enum BloodEventKindV1 {
    BLOOD_EVT_NOTE_ON             = 0,
    BLOOD_EVT_NOTE_OFF            = 1,
    BLOOD_EVT_NOTE_CHOKE          = 2,
    BLOOD_EVT_NOTE_END            = 3,
    BLOOD_EVT_NOTE_EXPR           = 4,
    BLOOD_EVT_PARAM_VALUE         = 5,
    BLOOD_EVT_PARAM_MOD           = 6,
    BLOOD_EVT_PARAM_RAMP          = 7,
    BLOOD_EVT_PARAM_GESTURE_BEGIN = 8,
    BLOOD_EVT_PARAM_GESTURE_END   = 9,
    BLOOD_EVT_MIDI1               = 10,
    BLOOD_EVT_MIDI_SYSEX          = 11,
    BLOOD_EVT_MIDI2_UMP           = 12,
    BLOOD_EVT_TRANSPORT           = 13,
} BloodEventKindV1;

enum {
    BLOOD_PROCESS_OFFLINE = 1u << 0,
    BLOOD_RENDER_REALTIME = 0u,
    BLOOD_RENDER_OFFLINE  = 1u,
};

/* Maximum byte length of the optional variable-length RT -> GUI telemetry blob (2048 f32 slots). */
#define BLOOD_RT_BLOB_MAX_BYTES 8192u

typedef struct BloodInstanceHandlesV1 {
    uint64_t shared_handle;
    uint64_t audio_handle;
} BloodInstanceHandlesV1;

typedef struct BloodChannelPairConfigV1 {
    uint32_t input_channels;
    uint32_t output_channels;
} BloodChannelPairConfigV1;

/* Target-width channel pointer wrappers: 8 B on 64-bit native, 4 B on wasm32. */
typedef struct BloodInF32ChanV1  { const float  *ptr; } BloodInF32ChanV1;
typedef struct BloodOutF32ChanV1 { float        *ptr; } BloodOutF32ChanV1;
typedef struct BloodInF64ChanV1  { const double *ptr; } BloodInF64ChanV1;
typedef struct BloodOutF64ChanV1 { double       *ptr; } BloodOutF64ChanV1;

typedef struct BloodAudioBusPtrsV1 {
    const BloodInF32ChanV1  *in_f32;
    const BloodOutF32ChanV1 *out_f32;
    const BloodInF64ChanV1  *in_f64;
    const BloodOutF64ChanV1 *out_f64;
    uint32_t                 channel_count;
    uint8_t                  sample_bits;
    uint8_t                  _pad0;
    uint16_t                 _pad1;
    uint64_t                 constant_mask;
} BloodAudioBusPtrsV1;

typedef struct BloodTransportV1 {
    uint32_t flags;
    uint32_t _pad0;
    double   tempo_bpm;
    double   tempo_inc_per_sample;
    double   song_pos_beats;
    double   song_pos_seconds;
    double   bar_start_beats;
    double   loop_start_beats;
    double   loop_end_beats;
    int32_t  bar_number;
    uint16_t tsig_num;
    uint16_t tsig_denom;
} BloodTransportV1;

typedef struct BloodEventV1 {
    uint32_t       kind;
    uint32_t       sample_offset;
    uint32_t       flags;
    uint32_t       target_id;
    int32_t        note_id;
    int16_t        port_index;
    int16_t        channel;
    int16_t        key;
    uint16_t       ump_word_count;
    uint32_t       sysex_size;
    uint32_t       ramp_frames;
    double         value;
    double         value2;
    uint8_t        midi_bytes[4];
    uint32_t       ump_words[4];
    const uint8_t *sysex_ptr;
} BloodEventV1;

typedef struct BloodProcessV1 {
    int64_t                    steady_time;
    uint32_t                   frames_count;
    uint32_t                   process_flags;
    const BloodTransportV1    *transport;
    const BloodTransportV1    *event_transports;
    uint32_t                   event_transport_count;
    uint32_t                   audio_input_count;
    uint32_t                   audio_output_count;
    uint32_t                   _pad0;
    const BloodAudioBusPtrsV1 *audio_inputs;
    BloodAudioBusPtrsV1       *audio_outputs;
    const BloodEventV1        *in_events;
    uint32_t                   in_event_count;
    uint32_t                   out_event_cap;
    BloodEventV1              *out_events;
    uint32_t                  *out_event_count;
    uint8_t                   *out_sysex_arena;
    uint32_t                   out_sysex_cap;
    uint32_t                   _pad1;
    uint32_t                  *out_sysex_used;
    uint32_t                  *out_dropped_events;
} BloodProcessV1;

typedef int64_t (*BloodStreamReadFn)(void *ctx, uint8_t *buf, uint64_t cap);
typedef int64_t (*BloodStreamWriteFn)(void *ctx, const uint8_t *buf, uint64_t len);

typedef struct BloodStreamV1 {
    void               *ctx;
    BloodStreamReadFn   read_fn;
    BloodStreamWriteFn  write_fn;
} BloodStreamV1;

/* Target-width layout assertions (64-bit native vs 32-bit wasm32). */
#if defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L
#if defined(__wasm32__)
_Static_assert(sizeof(BloodAudioBusPtrsV1) == 32, "wasm32 BloodAudioBusPtrsV1 must be 32 B");
_Static_assert(offsetof(BloodAudioBusPtrsV1, channel_count) == 16, "wasm32 channel_count offset 16");
_Static_assert(offsetof(BloodAudioBusPtrsV1, constant_mask) == 24, "wasm32 constant_mask offset 24");
_Static_assert(sizeof(BloodEventV1) == 80, "wasm32 BloodEventV1 must be 80 B");
_Static_assert(offsetof(BloodEventV1, sysex_ptr) == 76, "wasm32 BloodEventV1.sysex_ptr offset 76");
_Static_assert(sizeof(BloodStreamV1) == 12, "wasm32 BloodStreamV1 must be 12 B");
#else
_Static_assert(sizeof(BloodAudioBusPtrsV1) == 48, "64-bit BloodAudioBusPtrsV1 must be 48 B");
_Static_assert(offsetof(BloodAudioBusPtrsV1, channel_count) == 32, "64-bit channel_count offset 32");
_Static_assert(offsetof(BloodAudioBusPtrsV1, constant_mask) == 40, "64-bit constant_mask offset 40");
_Static_assert(sizeof(BloodStreamV1) == 24, "64-bit BloodStreamV1 must be 24 B");
#endif
#endif

/* Prefix-configurable Blood runtime trap/thread hooks (`--rt-prefix <slug>`). */
#ifndef BLOOD_RT_PREFIX
#define BLOOD_RT_PREFIX blood
#endif

#define BLOOD_CAT2(a, b) a##b
#define BLOOD_CAT(a, b)  BLOOD_CAT2(a, b)

#ifndef BLOOD_DSP_V1_TYPES_ONLY

#define BLOOD_RT_THREAD_ENTER_SYM   BLOOD_CAT(BLOOD_RT_PREFIX, _thread_enter)
#define BLOOD_RT_THREAD_LEAVE_SYM   BLOOD_CAT(BLOOD_RT_PREFIX, _thread_leave)
#define BLOOD_RT_LAST_TRAP_CODE_SYM BLOOD_CAT(BLOOD_RT_PREFIX, _last_trap_code)
#define BLOOD_RT_LAST_TRAP_MSG_SYM  BLOOD_CAT(BLOOD_RT_PREFIX, _last_trap_msg)

extern int32_t     BLOOD_RT_THREAD_ENTER_SYM(void);
extern void        BLOOD_RT_THREAD_LEAVE_SYM(void);
extern int32_t     BLOOD_RT_LAST_TRAP_CODE_SYM(void);
extern const char *BLOOD_RT_LAST_TRAP_MSG_SYM(void);

#define BLOOD_RT_THREAD_ENTER()   BLOOD_RT_THREAD_ENTER_SYM()
#define BLOOD_RT_THREAD_LEAVE()   BLOOD_RT_THREAD_LEAVE_SYM()
#define BLOOD_RT_LAST_TRAP_CODE() BLOOD_RT_LAST_TRAP_CODE_SYM()
#define BLOOD_RT_LAST_TRAP_MSG()  BLOOD_RT_LAST_TRAP_MSG_SYM()

/* Core blood_dsp_v1 exports */
extern int32_t  blood_dsp_v1_module_init(void);
extern void     blood_dsp_v1_module_deinit(void);
extern uint32_t blood_dsp_v1_plugin_count(void);
extern int32_t  blood_dsp_v1_create(uint32_t index, BloodInstanceHandlesV1 *out_handles);
extern int32_t  blood_dsp_v1_destroy(const BloodInstanceHandlesV1 *handles);
extern int32_t  blood_dsp_v1_activate(
    const BloodInstanceHandlesV1 *handles,
    double sample_rate,
    uint32_t min_frames,
    uint32_t max_frames,
    const BloodChannelPairConfigV1 *layout
);
extern void     blood_dsp_v1_deactivate(const BloodInstanceHandlesV1 *handles);
extern int32_t  blood_dsp_v1_set_render_mode(const BloodInstanceHandlesV1 *handles, uint32_t mode);
extern int32_t  blood_dsp_v1_reset(uint64_t audio_handle);
extern int32_t  blood_dsp_v1_process(uint64_t audio_handle, const BloodProcessV1 *proc);
extern int32_t  blood_dsp_v1_unstrand_after_trap(uint64_t audio_handle);
extern int32_t  blood_dsp_v1_flush(
    const BloodInstanceHandlesV1 *handles,
    uint8_t is_active,
    const BloodEventV1 *in_events,
    uint32_t in_count
);
extern int32_t  blood_dsp_v1_param_get(uint64_t shared_handle, uint32_t param_id, double *out_val);
extern int32_t  blood_dsp_v1_param_set(uint64_t shared_handle, uint32_t param_id, double plain);
extern uint32_t blood_dsp_v1_param_count(void);
extern int32_t  blood_dsp_v1_param_format(uint64_t shared_handle, uint32_t param_id, double value, uint8_t *buf, uint32_t cap);
extern int32_t  blood_dsp_v1_param_parse(uint64_t shared_handle, uint32_t param_id, const char *text, double *out_val);
extern uint32_t blood_dsp_v1_latency_samples(uint64_t shared_handle);
extern uint32_t blood_dsp_v1_tail_samples(uint64_t shared_handle);

/*
 * State serial (every entry exports it).
 *
 * A counter that changes whenever state outside the parameters changes: a loaded sample, an
 * edited pattern, a patch. Parameters never move it; they are reported on their own.
 *
 *   - 0, always: the plugin's state is its parameters and nothing else.
 *   - BLOOD_STATE_SERIAL_UNKNOWN: the plugin has other state but does not count its changes.
 *   - anything else: compare with the value read before. A different value means the state changed.
 *
 * Hosts use it twice. Split-memory hosts (web) copy the editor instance's state to the audio
 * instance only when it moved; for "unknown" they save and compare the state instead. CLAP and
 * VST3 adapters tell the host the project has unsaved changes (`clap_host_state.mark_dirty`,
 * `IComponentHandler2::setDirty`); a serial read right after a state load is the new baseline,
 * so opening a project does not mark it modified. Read on the main thread only.
 *
 * In Blood: a `state_rev: blood_dsp_params.state.StateRev` field and `StateCell<T>` fields on
 * the Shared struct, summed by `blood-dsp gen-entry`.
 */
#define BLOOD_STATE_SERIAL_UNKNOWN 0xFFFFFFFFu
extern uint32_t blood_dsp_v1_state_serial(uint64_t shared_handle);
extern int32_t  blood_dsp_v1_state_save(uint64_t shared_handle, const BloodStreamV1 *stream, uint32_t context);
extern int32_t  blood_dsp_v1_state_load(const BloodInstanceHandlesV1 *handles, const BloodStreamV1 *stream, uint32_t context);

/*
 * Optional RT -> GUI telemetry exports (used by split-memory hosts such as Web AudioWorklet).
 *
 * 1. Fixed 64-bit status + 32-bit hit-mask channel (legacy / lightweight plugins):
 *      - blood_dsp_v1_gui_get_rt_status writes packed status/hits; returns > 0 on success.
 *      - blood_dsp_v1_gui_set_rt_status injects status/hits into the GUI-side shared handle.
 *
 * 2. Variable-length RT telemetry blob channel (up to BLOOD_RT_BLOB_MAX_BYTES = 8192 bytes,
 *    i.e. 2048 f32 slots covering 256+ display slots, meters, scopes, and transport):
 *      - blood_dsp_v1_gui_get_rt_blob copies up to `cap` bytes into `out_buf`, writes the
 *        byte length into `*out_len`, and returns > 0 when valid (0 if unavailable, < 0 error).
 *      - blood_dsp_v1_gui_set_rt_blob injects `len` bytes from `in_buf` into the GUI-side
 *        shared handle and returns > 0 on success.
 */
extern int32_t  blood_dsp_v1_gui_get_rt_status(uint64_t shared_handle, uint64_t *out_status, uint32_t *out_hits);
extern int32_t  blood_dsp_v1_gui_set_rt_status(uint64_t shared_handle, uint64_t status, uint32_t hits);
extern int32_t  blood_dsp_v1_gui_get_rt_blob(uint64_t shared_handle, uint8_t *out_buf, uint32_t cap, uint32_t *out_len);
extern int32_t  blood_dsp_v1_gui_set_rt_blob(uint64_t shared_handle, const uint8_t *in_buf, uint32_t len);

#endif /* !BLOOD_DSP_V1_TYPES_ONLY */

#ifdef __cplusplus
}
#endif

#endif /* BLOOD_DSP_V1_H */
