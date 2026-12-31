/*
 * abi_thru — checks MIDI thru through the C ABI of a plugin core built with `MIDI_THRU`
 * (examples/bloodwork): every note, MIDI and SysEx event that goes into `blood_dsp_v1_process`
 * comes out unchanged, in the same order, at the same sample offset.
 *
 * It links the core's static library, so it tests the generated entry itself with no format
 * adapter in between:
 *
 *   cc -std=c11 -O2 -Wall -Wextra -Werror -DBLOOD_RT_PREFIX=bloodblwk -I shims/include \
 *      scripts/verify/midi/abi_thru.c libbloodwork_core.a -o abi_thru -lpthread -lm
 *
 * Exit code 0 when every expectation held.
 */
#include "blood_dsp_v1.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

static int g_fail = 0;
static void check(int ok, const char *what) {
    printf("%s  %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) g_fail++;
}

static BloodEventV1 note(uint32_t kind, uint32_t off, int ch, int key, double vel, int32_t id) {
    BloodEventV1 e;
    memset(&e, 0, sizeof(e));
    e.kind = kind; e.sample_offset = off; e.channel = (int16_t)ch; e.key = (int16_t)key;
    e.value = vel; e.note_id = id;
    return e;
}
static BloodEventV1 midi(uint32_t off, uint8_t st, uint8_t d1, uint8_t d2) {
    BloodEventV1 e;
    memset(&e, 0, sizeof(e));
    e.kind = BLOOD_EVT_MIDI1; e.sample_offset = off; e.channel = (int16_t)(st & 0x0Fu); e.key = -1;
    e.note_id = -1; e.midi_bytes[0] = st; e.midi_bytes[1] = d1; e.midi_bytes[2] = d2;
    return e;
}
static BloodEventV1 sysex(uint32_t off, const uint8_t *bytes, uint32_t len) {
    BloodEventV1 e;
    memset(&e, 0, sizeof(e));
    e.kind = BLOOD_EVT_MIDI_SYSEX; e.sample_offset = off; e.channel = -1; e.key = -1; e.note_id = -1;
    e.sysex_ptr = bytes; e.sysex_size = len;
    return e;
}

/* The fields a host reads back. SysEx is compared by content: the output lives in the arena. */
static int same_event(const BloodEventV1 *a, const BloodEventV1 *b) {
    if (a->kind != b->kind || a->sample_offset != b->sample_offset) return 0;
    if (a->kind == BLOOD_EVT_MIDI_SYSEX) {
        return a->sysex_size == b->sysex_size && a->sysex_ptr && b->sysex_ptr
            && memcmp(a->sysex_ptr, b->sysex_ptr, a->sysex_size) == 0;
    }
    if (a->kind == BLOOD_EVT_MIDI1) return memcmp(a->midi_bytes, b->midi_bytes, 3) == 0;
    return a->channel == b->channel && a->key == b->key && a->note_id == b->note_id && a->value == b->value;
}

#define OUT_CAP 512u
static BloodEventV1 g_out[OUT_CAP];
static uint8_t g_arena[1024];

static int32_t run_block(uint64_t audio, const BloodEventV1 *in, uint32_t n_in, uint32_t frames,
                         uint32_t out_cap, uint32_t arena_cap, uint32_t *n_out, uint32_t *dropped) {
    uint32_t used = 0u;
    BloodProcessV1 p;
    memset(&p, 0, sizeof(p));
    p.steady_time = -1;
    p.frames_count = frames;
    p.in_events = in;
    p.in_event_count = n_in;
    p.out_event_cap = out_cap;
    p.out_events = g_out;
    p.out_event_count = n_out;
    p.out_sysex_arena = g_arena;
    p.out_sysex_cap = arena_cap;
    p.out_sysex_used = &used;
    p.out_dropped_events = dropped;
    *n_out = 0u;
    return blood_dsp_v1_process(audio, &p);
}

int main(void) {
    BloodInstanceHandlesV1 h;
    BloodChannelPairConfigV1 layout = { 0u, 0u };
    memset(&h, 0, sizeof(h));
    check(blood_dsp_v1_module_init() == BLOOD_OK, "module init");
    check(blood_dsp_v1_create(0u, &h) == BLOOD_OK, "create");
    check(blood_dsp_v1_activate(&h, 48000.0, 1u, 512u, &layout) == BLOOD_OK, "activate with no audio buses");

    /* 1. One block of everything, on several channels, some at the same offset. */
    static const uint8_t sx[14] = { 0xF0, 0x41, 0x10, 0x42, 0x12, 0x40, 0x00, 0x7F, 0x00, 0x41, 0x01, 0x02, 0x03, 0xF7 };
    BloodEventV1 in[16];
    uint32_t n = 0u;
    in[n++] = note(BLOOD_EVT_NOTE_ON, 0u, 0, 60, 0.7559055118110236, 17);
    in[n++] = note(BLOOD_EVT_NOTE_ON, 0u, 9, 36, 1.0, -1);
    in[n++] = midi(5u, 0xB2u, 0x4Au, 0x5Bu);
    in[n++] = midi(5u, 0xE3u, 0x6Cu, 0x53u);
    in[n++] = midi(17u, 0xD4u, 0x4Du, 0x00u);
    in[n++] = midi(17u, 0xC5u, 0x0Bu, 0x00u);
    in[n++] = midi(40u, 0xA6u, 0x3Cu, 0x21u);
    in[n++] = sysex(64u, sx, (uint32_t)sizeof(sx));
    in[n++] = midi(100u, 0xF8u, 0u, 0u);
    in[n++] = midi(101u, 0xFAu, 0u, 0u);
    in[n++] = midi(102u, 0xFCu, 0u, 0u);
    in[n++] = midi(103u, 0xFBu, 0u, 0u);
    in[n++] = midi(104u, 0xF2u, 0x10u, 0x00u);
    in[n++] = midi(110u, 0x91u, 0x40u, 0x58u);
    in[n++] = midi(111u, 0x81u, 0x40u, 0x40u);
    in[n++] = note(BLOOD_EVT_NOTE_OFF, 127u, 0, 60, 0.5, 17);
    uint32_t n_out = 0u, dropped = 0u;
    int32_t rc = run_block(h.audio_handle, in, n, 128u, OUT_CAP, sizeof(g_arena), &n_out, &dropped);
    check(rc == BLOOD_PROC_CONTINUE, "process returns CONTINUE");
    check(n_out == n && dropped == 0u, "as many events out as in, none dropped");
    int same = (n_out == n);
    for (uint32_t i = 0u; same && i < n; ++i) same = same_event(&in[i], &g_out[i]);
    check(same, "every event is unchanged, in order, at its sample offset (note id and float velocity kept)");
    check(n_out > 7u && g_out[7].sysex_ptr >= g_arena && g_out[7].sysex_ptr < g_arena + sizeof(g_arena),
          "the SysEx bytes were copied into the host's arena");

    /* 2. A dense stream: 256 events a block for 2000 blocks. */
    static BloodEventV1 dense[256];
    uint64_t total_in = 0u, total_out = 0u;
    int dense_same = 1;
    for (uint32_t b = 0u; b < 2000u; ++b) {
        for (uint32_t i = 0u; i < 256u; ++i) {
            uint32_t k = b * 256u + i;
            dense[i] = midi(i / 2u, (uint8_t)(0xB0u | (k % 16u)), (uint8_t)(k % 120u), (uint8_t)((k * 7u) % 128u));
        }
        uint32_t got = 0u, drop = 0u;
        rc = run_block(h.audio_handle, dense, 256u, 128u, OUT_CAP, sizeof(g_arena), &got, &drop);
        total_in += 256u;
        total_out += got;
        if (rc != BLOOD_PROC_CONTINUE || got != 256u || drop != 0u) { dense_same = 0; break; }
        for (uint32_t i = 0u; i < 256u; ++i) {
            if (!same_event(&dense[i], &g_out[i])) { dense_same = 0; break; }
        }
    }
    check(dense_same && total_in == total_out && total_in == 512000u,
          "512,000 controller messages in 2000 blocks pass unchanged with no editor draining the log");

    /* 3. A host output list that is too small: the first events pass in order, the rest are counted. */
    for (uint32_t i = 0u; i < 20u; ++i) dense[i] = midi(i, 0x90u, (uint8_t)(40u + i), 100u);
    rc = run_block(h.audio_handle, dense, 20u, 64u, 8u, sizeof(g_arena), &n_out, &dropped);
    same = (n_out == 8u);
    for (uint32_t i = 0u; same && i < 8u; ++i) same = same_event(&dense[i], &g_out[i]);
    check(rc == BLOOD_PROC_CONTINUE && same && dropped == 12u,
          "an output list of 8 takes the first 8 of 20 in order and reports 12 dropped");

    /* 4. A SysEx message larger than the arena is not forwarded; the events around it still are. */
    static uint8_t big[300];
    big[0] = 0xF0u;
    for (uint32_t i = 1u; i < 299u; ++i) big[i] = (uint8_t)(i % 100u);
    big[299] = 0xF7u;
    in[0] = midi(0u, 0x90u, 60u, 100u);
    in[1] = sysex(1u, big, (uint32_t)sizeof(big));
    in[2] = midi(2u, 0x80u, 60u, 0u);
    dropped = 0u;
    rc = run_block(h.audio_handle, in, 3u, 64u, OUT_CAP, 256u, &n_out, &dropped);
    check(rc == BLOOD_PROC_CONTINUE && n_out == 2u && dropped == 1u
          && same_event(&in[0], &g_out[0]) && same_event(&in[2], &g_out[1]),
          "a SysEx larger than the host's arena is dropped and counted; its neighbours pass");

    /* 5. An empty block and a block of zero frames are fine. */
    rc = run_block(h.audio_handle, NULL, 0u, 128u, OUT_CAP, sizeof(g_arena), &n_out, &dropped);
    check(rc == BLOOD_PROC_CONTINUE && n_out == 0u, "an empty block sends nothing");
    in[0] = midi(0u, 0xB0u, 7u, 100u);
    rc = run_block(h.audio_handle, in, 1u, 0u, OUT_CAP, sizeof(g_arena), &n_out, &dropped);
    check(rc == BLOOD_PROC_CONTINUE && n_out == 1u && same_event(&in[0], &g_out[0]),
          "events in a block of zero frames still pass");

    check(BLOOD_RT_LAST_TRAP_CODE() == 0, "no trap was raised");
    blood_dsp_v1_deactivate(&h);
    blood_dsp_v1_destroy(&h);
    blood_dsp_v1_module_deinit();
    printf("%s\n", g_fail == 0 ? "abi_thru: all checks passed" : "abi_thru: FAILED");
    return g_fail == 0 ? 0 : 1;
}
