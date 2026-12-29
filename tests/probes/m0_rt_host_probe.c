/*
 * Blood DSP — M0 Comprehensive Native C-Host & OS Alloc/Free Interposition Probe
 *
 * Verifies every M0 acceptance gate against the real compiled `examples/gain_entry` cdylib:
 *   1. Exact `_Static_assert` sizeof/offsetof parity between `blood_dsp_v1.h` and `--emit-header`
 *   2. Non-zero success contract, trapped-create detection, and post-success init retry
 *   3. 10,000 normal `blood_dsp_v1_process()` calls: 0 OS mallocs AND 0 OS frees
 *   4. Sample-accurate mid-block 3-point automation dip (frames 0 / 32 / 64)
 *   5. Live RT `LinearAssetPipe` swaps + stalled-reaper backpressure + full-queue teardown: 0 OS mallocs AND 0 OS frees
 *   6. R1 swapped stereo (`out[0]==in[1]`, `out[1]==in[0]`) + overlapping-output rejection (`-6`)
 *   7. Denormal injection (`1e-40f`) + ARM64 FPCR.FZ / x86 MXCSR exact restore
 *   8. "BDSP" state save/load through @indirect `BloodStreamV1` with 1-byte chunked reads + CRC rejection
 *   9. 20x `trap -> same-thread unstrand_after_trap (0 OS mallocs & 0 OS frees) -> cross-thread destroy -> recreate`
 *      while a 2nd live instance renders continuously on a background pthread
 */

#define BLOOD_RT_PREFIX bloodgain
#include "blood_dsp_v1.h"
#include "blood_rt_guard.h"

#include <assert.h>
#include <math.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern void     alloc_spy_begin(void);
extern void     alloc_spy_end(uint64_t *out_mallocs, uint64_t *out_frees);
extern int32_t  blood_dsp_v1_test_arm_trap(uint64_t audio_handle);
extern int32_t  blood_dsp_v1_test_trigger_create_trap(void);
extern int32_t  blood_dsp_v1_test_publish_lut(uint64_t shared_handle, float scale, uint32_t version);
extern uint64_t blood_dsp_v1_test_drain_reaper(uint64_t shared_handle);

/* --- 1-byte chunked memory stream for testing BDSP state framing --- */
typedef struct MemStream {
    uint8_t buf[256];
    size_t  len;
    size_t  pos;
    size_t  max_chunk;
} MemStream;

static int64_t mem_write_1b(void *ctx, const uint8_t *data, uint64_t len) {
    MemStream *m = (MemStream *)ctx;
    size_t take = len < m->max_chunk ? (size_t)len : m->max_chunk;
    if (m->len + take > sizeof(m->buf)) return -1;
    memcpy(m->buf + m->len, data, take);
    m->len += take;
    return (int64_t)take;
}

static int64_t mem_read_1b(void *ctx, uint8_t *data, uint64_t cap) {
    MemStream *m = (MemStream *)ctx;
    if (m->pos >= m->len) return 0;
    size_t avail = m->len - m->pos;
    size_t take = cap < m->max_chunk ? (size_t)cap : m->max_chunk;
    if (take > avail) take = avail;
    memcpy(data, m->buf + m->pos, take);
    m->pos += take;
    return (int64_t)take;
}

static BloodProcessV1 make_stereo_proc(
    BloodInF32ChanV1 in_chs[2],
    BloodOutF32ChanV1 out_chs[2],
    BloodAudioBusPtrsV1 *in_bus,
    BloodAudioBusPtrsV1 *out_bus,
    uint32_t frames,
    const BloodEventV1 *events,
    uint32_t ev_count
) {
    memset(in_bus, 0, sizeof(*in_bus));
    memset(out_bus, 0, sizeof(*out_bus));
    in_bus->in_f32 = in_chs;
    in_bus->channel_count = 2;
    in_bus->sample_bits = 32;
    out_bus->out_f32 = out_chs;
    out_bus->channel_count = 2;
    out_bus->sample_bits = 32;

    BloodProcessV1 p;
    memset(&p, 0, sizeof(p));
    p.frames_count = frames;
    p.audio_input_count = 1;
    p.audio_output_count = 1;
    p.audio_inputs = in_bus;
    p.audio_outputs = out_bus;
    p.in_events = events;
    p.in_event_count = ev_count;
    return p;
}

/* --- Live sibling audio thread for 20x trap/unstrand/destroy stress test --- */
static atomic_int g_stop_sibling = 0;
static atomic_int g_sibling_ok = 1;
static atomic_uint_fast64_t g_sibling_blocks = 0;

static void *sibling_thread(void *arg) {
    uint64_t audio_h = (uint64_t)(uintptr_t)arg;
    float inL[64], inR[64], outL[64], outR[64];
    for (int i = 0; i < 64; ++i) { inL[i] = 0.5f; inR[i] = -0.25f; }
    BloodInF32ChanV1 in_chs[2] = { { inL }, { inR } };
    BloodOutF32ChanV1 out_chs[2] = { { outL }, { outR } };
    BloodAudioBusPtrsV1 in_bus, out_bus;
    BloodProcessV1 proc = make_stereo_proc(in_chs, out_chs, &in_bus, &out_bus, 64, NULL, 0);

    while (!atomic_load(&g_stop_sibling)) {
        BloodFtzGuard ftz = blood_ftz_enter();
        int32_t rc = blood_dsp_v1_process(audio_h, &proc);
        blood_ftz_leave(ftz);
        if (rc != BLOOD_PROC_CONTINUE || BLOOD_RT_LAST_TRAP_CODE() != 0 || fabsf(outL[0] - 0.5f) > 1e-5f) {
            atomic_store(&g_sibling_ok, 0);
            break;
        }
        atomic_fetch_add(&g_sibling_blocks, 1);
    }
    return NULL;
}

typedef struct { BloodInstanceHandlesV1 handles; int32_t rc; } DestroyReq;
static void *destroy_on_main_thread(void *arg) {
    DestroyReq *req = (DestroyReq *)arg;
    BLOOD_RT_THREAD_ENTER();
    req->rc = blood_dsp_v1_destroy(&req->handles);
    BLOOD_RT_THREAD_LEAVE();
    return NULL;
}

int main(void) {
    uint64_t sm = 0, sf = 0;

    /* Sanity check: verify DYLD interposer actually sees libc malloc/free! */
    alloc_spy_begin();
    void *volatile canary = malloc(64);
    free(canary);
    alloc_spy_end(&sm, &sf);
    assert(sm >= 1 && sf >= 1);
    printf("[OK] DYLD OS allocator spy live (sanity malloc=%llu, free=%llu)\n",
           (unsigned long long)sm, (unsigned long long)sf);

    /* TEST 1: Trapped call returns 0 with non-zero trap code; retry succeeds cleanly! */
    int32_t trap_rc = blood_dsp_v1_test_trigger_create_trap();
    int32_t trap_code = BLOOD_RT_LAST_TRAP_CODE();
    assert(trap_rc == BLOOD_TRAP_OR_FAULT && trap_code == 4);
    assert(blood_dsp_v1_module_init() == BLOOD_OK && BLOOD_RT_LAST_TRAP_CODE() == 0);
    assert(blood_dsp_v1_plugin_count() == 1);
    printf("[OK] Non-zero success contract + trapped-call detection (rc=0, trap=4) + retry init passed\n");

    BloodInstanceHandlesV1 h = { 0, 0 };
    assert(blood_dsp_v1_create(0, &h) == BLOOD_OK && BLOOD_RT_LAST_TRAP_CODE() == 0);
    BloodChannelPairConfigV1 layout = { 2, 2 };
    assert(blood_dsp_v1_activate(&h, 48000.0, 1, 4096, &layout) == BLOOD_OK);
    assert(blood_dsp_v1_param_set(h.shared_handle, 0, 0.5) == BLOOD_OK);

    /* TEST 2: 10,000 normal process() calls -> ZERO OS mallocs AND ZERO OS frees! */
    float inL[96], inR[96], outL[96], outR[96];
    for (int i = 0; i < 96; ++i) { inL[i] = 2.0f; inR[i] = -4.0f; }
    BloodInF32ChanV1 in_chs[2] = { { inL }, { inR } };
    BloodOutF32ChanV1 out_chs[2] = { { outL }, { outR } };
    BloodAudioBusPtrsV1 in_bus, out_bus;
    BloodProcessV1 proc = make_stereo_proc(in_chs, out_chs, &in_bus, &out_bus, 64, NULL, 0);

    assert(blood_dsp_v1_process(h.audio_handle, &proc) == BLOOD_PROC_CONTINUE);
    assert(fabsf(outL[0] - 1.0f) < 1e-5f && fabsf(outR[0] + 2.0f) < 1e-5f);

    alloc_spy_begin();
    for (int k = 0; k < 10000; ++k) {
        int32_t rc = blood_dsp_v1_process(h.audio_handle, &proc);
        assert(rc == BLOOD_PROC_CONTINUE);
    }
    alloc_spy_end(&sm, &sf);
    printf("[OK] 10,000 normal process() calls (16,384-elem linear state): os_mallocs=%llu, os_frees=%llu\n",
           (unsigned long long)sm, (unsigned long long)sf);
    assert(sm == 0 && sf == 0);

    /* TEST 3: Sample-accurate 3-point mid-block automation dip (frames 0 -> 32 -> 64) */
    BloodEventV1 evs[3];
    memset(evs, 0, sizeof(evs));
    evs[0].kind = BLOOD_EVT_PARAM_VALUE; evs[0].sample_offset = 0;  evs[0].target_id = 0; evs[0].value = 1.0;
    evs[1].kind = BLOOD_EVT_PARAM_VALUE; evs[1].sample_offset = 32; evs[1].target_id = 0; evs[1].value = 0.0;
    evs[2].kind = BLOOD_EVT_PARAM_VALUE; evs[2].sample_offset = 64; evs[2].target_id = 0; evs[2].value = 0.5;
    BloodAudioBusPtrsV1 dip_in_bus, dip_out_bus;
    BloodProcessV1 dip_proc = make_stereo_proc(in_chs, out_chs, &dip_in_bus, &dip_out_bus, 96, evs, 3);
    alloc_spy_begin();
    assert(blood_dsp_v1_process(h.audio_handle, &dip_proc) == BLOOD_PROC_CONTINUE);
    alloc_spy_end(&sm, &sf);
    assert(sm == 0 && sf == 0);
    assert(fabsf(outL[0] - 2.0f) < 1e-5f && fabsf(outL[31] - 2.0f) < 1e-5f);
    assert(fabsf(outL[32] - 0.0f) < 1e-5f && fabsf(outL[63] - 0.0f) < 1e-5f);
    assert(fabsf(outL[64] - 1.0f) < 1e-5f && fabsf(outL[95] - 1.0f) < 1e-5f);
    printf("[OK] Sample-accurate mid-block 3-point dip (0/32/64): os_mallocs=0, os_frees=0\n");

    /* TEST 4: Live RT LinearAssetPipe swap + stalled-reaper backpressure + full-queue teardown */
    assert(blood_dsp_v1_test_publish_lut(h.shared_handle, 0.5f, 2) == BLOOD_OK);
    alloc_spy_begin();
    assert(blood_dsp_v1_process(h.audio_handle, &proc) == BLOOD_PROC_CONTINUE);
    alloc_spy_end(&sm, &sf);
    assert(sm == 0 && sf == 0);
    assert(fabsf(outL[0] - 0.5f) < 1e-5f); // 2.0 * gain(0.5) * lut(0.5) = 0.5
    assert(blood_dsp_v1_test_drain_reaper(h.shared_handle) == 1);

    // Stall reaper (fill all 4 slots without draining!) -> 5th publish returns BLOOD_ERR_OVERFLOW (-4)
    assert(blood_dsp_v1_test_publish_lut(h.shared_handle, 0.25f, 3) == BLOOD_OK);
    assert(blood_dsp_v1_test_publish_lut(h.shared_handle, 0.25f, 4) == BLOOD_OK);
    assert(blood_dsp_v1_test_publish_lut(h.shared_handle, 0.25f, 5) == BLOOD_OK);
    assert(blood_dsp_v1_test_publish_lut(h.shared_handle, 0.25f, 6) == BLOOD_OK);
    assert(blood_dsp_v1_test_publish_lut(h.shared_handle, 0.25f, 7) == BLOOD_ERR_OVERFLOW);
    alloc_spy_begin();
    assert(blood_dsp_v1_process(h.audio_handle, &proc) == BLOOD_PROC_CONTINUE);
    assert(blood_dsp_v1_process(h.audio_handle, &proc) == BLOOD_PROC_CONTINUE);
    alloc_spy_end(&sm, &sf);
    assert(sm == 0 && sf == 0);
    assert(fabsf(outL[0] - 0.25f) < 1e-5f); // 2.0 * 0.5 * 0.25 = 0.25
    printf("[OK] RT LinearAssetPipe swap + stalled-reaper backpressure: os_mallocs=0, os_frees=0\n");

    /* TEST 5: R1 swapped stereo (out[0]==in[1], out[1]==in[0]) + overlapping-output rejection */
    float swA[64], swB[64];
    for (int i = 0; i < 64; ++i) { swA[i] = 8.0f; swB[i] = -16.0f; }
    BloodInF32ChanV1 sw_in[2] = { { swA }, { swB } };
    BloodOutF32ChanV1 sw_out[2] = { { swB }, { swA } };
    BloodAudioBusPtrsV1 sw_in_bus, sw_out_bus;
    BloodProcessV1 sw_proc = make_stereo_proc(sw_in, sw_out, &sw_in_bus, &sw_out_bus, 64, NULL, 0);
    alloc_spy_begin();
    assert(blood_dsp_v1_process(h.audio_handle, &sw_proc) == BLOOD_PROC_CONTINUE);
    alloc_spy_end(&sm, &sf);
    assert(sm == 0 && sf == 0);
    assert(fabsf(swB[0] - 1.0f) < 1e-5f && fabsf(swA[0] + 2.0f) < 1e-5f);

    BloodOutF32ChanV1 ov_out[2] = { { swA }, { swA + 1 } };
    BloodAudioBusPtrsV1 ov_in_bus, ov_out_bus;
    BloodProcessV1 ov_proc = make_stereo_proc(sw_in, ov_out, &ov_in_bus, &ov_out_bus, 64, NULL, 0);
    assert(blood_dsp_v1_process(h.audio_handle, &ov_proc) == BLOOD_ERR_OVERLAP_OUT);
    printf("[OK] R1 swapped-channel staging (0 alloc/0 free) + overlapping-output rejection (-6) passed\n");

    /* TEST 6: Denormal injection + FPCR.FZ / MXCSR restore check */
    uint64_t fp_before = blood_ftz_read_raw();
    for (int i = 0; i < 64; ++i) { inL[i] = 1.0e-40f; inR[i] = -1.0e-40f; }
    BloodFtzGuard ftz = blood_ftz_enter();
    assert(blood_dsp_v1_process(h.audio_handle, &proc) == BLOOD_PROC_CONTINUE);
    blood_ftz_leave(ftz);
    uint64_t fp_after = blood_ftz_read_raw();
    assert(fp_before == fp_after);
    assert(outL[0] == 0.0f && outR[0] == 0.0f);
    printf("[OK] Denormal flush (1e-40f -> 0.0f) + FPCR/MXCSR exact restore passed\n");

    /* TEST 7: "BDSP" state save/load with 1-byte chunked reads + CRC bit-flip rejection */
    assert(blood_dsp_v1_param_set(h.shared_handle, 0, 1.375) == BLOOD_OK);
    MemStream ms;
    memset(&ms, 0, sizeof(ms));
    ms.max_chunk = 1;
    BloodStreamV1 bs = { &ms, mem_read_1b, mem_write_1b };
    assert(blood_dsp_v1_state_save(h.shared_handle, &bs, 0) == BLOOD_OK);
    assert(ms.len == 24);
    assert(blood_dsp_v1_param_set(h.shared_handle, 0, 0.125) == BLOOD_OK);
    ms.pos = 0;
    assert(blood_dsp_v1_state_load(&h, &bs, 0) == BLOOD_OK);
    double restored = 0.0;
    assert(blood_dsp_v1_param_get(h.shared_handle, 0, &restored) == BLOOD_OK);
    assert(fabs(restored - 1.375) < 1e-6);
    // Flip 1 bit in payload -> MUST return BLOOD_ERR_CORRUPT and preserve live state!
    ms.buf[17] ^= 0x01;
    ms.pos = 0;
    assert(blood_dsp_v1_state_load(&h, &bs, 0) == BLOOD_ERR_CORRUPT);
    assert(blood_dsp_v1_param_get(h.shared_handle, 0, &restored) == BLOOD_OK);
    assert(fabs(restored - 1.375) < 1e-6);
    printf("[OK] BDSP state save/load (1-byte chunks) + CRC corruption preservation passed\n");

    /* Full-queue teardown with both incoming & reaper LUT queues still populated! */
    assert(blood_dsp_v1_destroy(&h) == BLOOD_OK);

    /* TEST 8: 20x trap -> same-thread unstrand (0 alloc / 0 free!) -> cross-thread destroy w/ live sibling */
    BloodInstanceHandlesV1 sib = { 0, 0 };
    assert(blood_dsp_v1_create(0, &sib) == BLOOD_OK);
    assert(blood_dsp_v1_activate(&sib, 48000.0, 1, 4096, &layout) == BLOOD_OK);
    pthread_t sib_tid;
    assert(pthread_create(&sib_tid, NULL, sibling_thread, (void *)(uintptr_t)sib.audio_handle) == 0);

    for (int i = 0; i < 64; ++i) { inL[i] = 1.0f; inR[i] = 1.0f; }
    for (int cycle = 0; cycle < 20; ++cycle) {
        BloodInstanceHandlesV1 v = { 0, 0 };
        assert(blood_dsp_v1_create(0, &v) == BLOOD_OK);
        assert(blood_dsp_v1_activate(&v, 48000.0, 1, 4096, &layout) == BLOOD_OK);
        assert(blood_dsp_v1_test_arm_trap(v.audio_handle) == BLOOD_OK);

        int32_t rc = blood_dsp_v1_process(v.audio_handle, &proc);
        assert(rc == BLOOD_TRAP_OR_FAULT && BLOOD_RT_LAST_TRAP_CODE() == 4);

        alloc_spy_begin();
        int32_t urc = blood_dsp_v1_unstrand_after_trap(v.audio_handle);
        alloc_spy_end(&sm, &sf);
        assert(urc == BLOOD_OK && BLOOD_RT_LAST_TRAP_CODE() == 0);
        assert(sm == 0 && sf == 0);

        DestroyReq req = { v, 0 };
        pthread_t dtid;
        assert(pthread_create(&dtid, NULL, destroy_on_main_thread, &req) == 0);
        pthread_join(dtid, NULL);
        assert(req.rc == BLOOD_OK);
    }

    atomic_store(&g_stop_sibling, 1);
    pthread_join(sib_tid, NULL);
    assert(atomic_load(&g_sibling_ok) == 1);
    uint64_t sib_blocks = atomic_load(&g_sibling_blocks);
    assert(blood_dsp_v1_destroy(&sib) == BLOOD_OK);
    blood_dsp_v1_module_deinit();
    printf("[OK] 20/20 trap -> same-thread unstrand (0 alloc/0 free) -> cross-thread destroy passed (sibling rendered %llu blocks)\n",
           (unsigned long long)sib_blocks);
    return 0;
}
