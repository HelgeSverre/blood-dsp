/*
 * clap_thru — a minimal CLAP host that checks MIDI thru of a note effect (examples/bloodwork).
 *
 *   clap_thru <plugin binary>
 *
 * The plugin binary is the file inside the bundle on macOS (X.clap/Contents/MacOS/X) and the
 * .clap file itself on Linux and Windows.
 *
 * It sends one block of CLAP note events, MIDI events and a SysEx event on several channels and
 * expects exactly those events back from `process`, in order, at the same times; then a dense
 * block of 1500 controller messages. It also checks how the plugin describes itself: a note
 * effect with a note input and a note output, no audio ports and no parameters.
 *
 * Build: cc -std=c11 -O2 -Wall -Wextra -Werror -I shims/vendor/clap/include \
 *          scripts/verify/midi/clap_thru.c -o clap_thru -ldl
 */
#if defined(_WIN32)
#ifndef _CRT_SECURE_NO_WARNINGS
#define _CRT_SECURE_NO_WARNINGS
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#endif
#include <clap/clap.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_fail = 0;
static void check(bool ok, const char *what) {
    printf("%s  %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) g_fail++;
}

static const void *host_get_extension(const clap_host_t *h, const char *id) { (void)h; (void)id; return NULL; }
static void host_noop(const clap_host_t *h) { (void)h; }
static const clap_host_t k_host = {
    CLAP_VERSION_INIT, NULL, "midi-thru-host", "Blood DSP", "", "1.0",
    host_get_extension, host_noop, host_noop, host_noop
};

/* Events in: pointers to headers. Events out: copies, SysEx bytes included. */
enum { MAX_IN = 2048, MAX_OUT = 2048 };
typedef union AnyEvent {
    clap_event_header_t     header;
    clap_event_note_t       note;
    clap_event_midi_t       midi;
    clap_event_midi_sysex_t sysex;
    clap_event_note_expression_t expr;
    clap_event_midi2_t      midi2;
} AnyEvent;
static AnyEvent g_in[MAX_IN];
static uint32_t g_n_in = 0u;
static AnyEvent g_out[MAX_OUT];
static uint8_t g_out_sysex[64];
static uint32_t g_n_out = 0u;
static uint32_t g_refused = 0u;

static uint32_t in_size(const clap_input_events_t *l) { (void)l; return g_n_in; }
static const clap_event_header_t *in_get(const clap_input_events_t *l, uint32_t i) {
    (void)l;
    return (i < g_n_in) ? &g_in[i].header : NULL;
}
static bool out_push(const clap_output_events_t *l, const clap_event_header_t *e) {
    (void)l;
    if (!e || g_n_out >= MAX_OUT || e->size > sizeof(AnyEvent)) { g_refused++; return false; }
    memset(&g_out[g_n_out], 0, sizeof(AnyEvent));
    memcpy(&g_out[g_n_out], e, e->size);
    if (e->type == CLAP_EVENT_MIDI_SYSEX) {
        const clap_event_midi_sysex_t *sx = (const clap_event_midi_sysex_t *)e;
        if (sx->size <= sizeof(g_out_sysex)) {
            memcpy(g_out_sysex, sx->buffer, sx->size);
            g_out[g_n_out].sysex.buffer = g_out_sysex;
        }
    }
    g_n_out++;
    return true;
}

static void add_note(uint16_t type, uint32_t time, int ch, int key, double vel, int32_t id) {
    clap_event_note_t *n = &g_in[g_n_in++].note;
    memset(n, 0, sizeof(AnyEvent));
    n->header.size = sizeof(*n); n->header.time = time; n->header.space_id = CLAP_CORE_EVENT_SPACE_ID; n->header.type = type;
    n->note_id = id; n->port_index = 0; n->channel = (int16_t)ch; n->key = (int16_t)key; n->velocity = vel;
}
static void add_midi(uint32_t time, uint8_t st, uint8_t d1, uint8_t d2) {
    clap_event_midi_t *m = &g_in[g_n_in++].midi;
    memset(m, 0, sizeof(AnyEvent));
    m->header.size = sizeof(*m); m->header.time = time; m->header.space_id = CLAP_CORE_EVENT_SPACE_ID; m->header.type = CLAP_EVENT_MIDI;
    m->port_index = 0; m->data[0] = st; m->data[1] = d1; m->data[2] = d2;
}
static void add_sysex(uint32_t time, const uint8_t *bytes, uint32_t len) {
    clap_event_midi_sysex_t *s = &g_in[g_n_in++].sysex;
    memset(s, 0, sizeof(AnyEvent));
    s->header.size = sizeof(*s); s->header.time = time; s->header.space_id = CLAP_CORE_EVENT_SPACE_ID; s->header.type = CLAP_EVENT_MIDI_SYSEX;
    s->port_index = 0; s->buffer = bytes; s->size = len;
}

static void add_expr(uint32_t time, clap_note_expression what, int ch, int key, double value, int32_t id) {
    clap_event_note_expression_t *x = &g_in[g_n_in++].expr;
    memset(x, 0, sizeof(AnyEvent));
    x->header.size = sizeof(*x); x->header.time = time; x->header.space_id = CLAP_CORE_EVENT_SPACE_ID; x->header.type = CLAP_EVENT_NOTE_EXPRESSION;
    x->expression_id = what; x->note_id = id; x->port_index = 0; x->channel = (int16_t)ch; x->key = (int16_t)key; x->value = value;
}
static void add_midi2(uint32_t time, uint32_t w0, uint32_t w1) {
    clap_event_midi2_t *m = &g_in[g_n_in++].midi2;
    memset(m, 0, sizeof(AnyEvent));
    m->header.size = sizeof(*m); m->header.time = time; m->header.space_id = CLAP_CORE_EVENT_SPACE_ID; m->header.type = CLAP_EVENT_MIDI2;
    m->port_index = 0; m->data[0] = w0; m->data[1] = w1;
}

static bool same(const AnyEvent *a, const AnyEvent *b) {
    if (a->header.type != b->header.type || a->header.time != b->header.time) return false;
    if (a->header.type == CLAP_EVENT_MIDI) return memcmp(a->midi.data, b->midi.data, 3) == 0 && a->midi.port_index == b->midi.port_index;
    if (a->header.type == CLAP_EVENT_MIDI_SYSEX) {
        return a->sysex.size == b->sysex.size && memcmp(a->sysex.buffer, b->sysex.buffer, a->sysex.size) == 0;
    }
    if (a->header.type == CLAP_EVENT_NOTE_EXPRESSION) {
        return a->expr.expression_id == b->expr.expression_id && a->expr.note_id == b->expr.note_id
            && a->expr.channel == b->expr.channel && a->expr.key == b->expr.key && a->expr.value == b->expr.value
            && a->expr.port_index == b->expr.port_index;
    }
    if (a->header.type == CLAP_EVENT_MIDI2) return memcmp(a->midi2.data, b->midi2.data, sizeof(a->midi2.data)) == 0;
    return a->note.note_id == b->note.note_id && a->note.channel == b->note.channel && a->note.key == b->note.key
        && a->note.velocity == b->note.velocity && a->note.port_index == b->note.port_index;
}

static bool run_block(const clap_plugin_t *pl, uint32_t frames) {
    clap_input_events_t in = { NULL, in_size, in_get };
    clap_output_events_t out = { NULL, out_push };
    clap_process_t p;
    memset(&p, 0, sizeof(p));
    p.steady_time = -1;
    p.frames_count = frames;
    p.in_events = &in;
    p.out_events = &out;
    g_n_out = 0u;
    g_refused = 0u;
    return pl->process(pl, &p) != CLAP_PROCESS_ERROR;
}

int main(int argc, char **argv) {
    if (argc < 2) { fprintf(stderr, "usage: clap_thru <plugin binary>\n"); return 2; }
#if defined(_WIN32)
    HMODULE lib = LoadLibraryA(argv[1]);
    const clap_plugin_entry_t *entry = lib ? (const clap_plugin_entry_t *)(void *)GetProcAddress(lib, "clap_entry") : NULL;
#else
    void *lib = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
    const clap_plugin_entry_t *entry = lib ? (const clap_plugin_entry_t *)dlsym(lib, "clap_entry") : NULL;
#endif
    if (!entry) { fprintf(stderr, "no clap_entry in %s\n", argv[1]); return 2; }
    check(entry->init(argv[1]), "entry init");
    const clap_plugin_factory_t *fac = (const clap_plugin_factory_t *)entry->get_factory(CLAP_PLUGIN_FACTORY_ID);
    const clap_plugin_descriptor_t *desc = fac ? fac->get_plugin_descriptor(fac, 0u) : NULL;
    check(desc != NULL, "plugin descriptor");
    if (!desc) return 1;
    bool note_effect = false;
    for (const char *const *f = desc->features; f && *f; ++f) {
        if (strcmp(*f, CLAP_PLUGIN_FEATURE_NOTE_EFFECT) == 0) note_effect = true;
    }
    check(note_effect, "the plugin is a note effect");
    const clap_plugin_t *pl = fac->create_plugin(fac, &k_host, desc->id);
    check(pl && pl->init(pl), "create and init");
    if (!pl) return 1;

    const clap_plugin_audio_ports_t *ap = (const clap_plugin_audio_ports_t *)pl->get_extension(pl, CLAP_EXT_AUDIO_PORTS);
    check(!ap || (ap->count(pl, true) == 0u && ap->count(pl, false) == 0u), "no audio ports in a CLAP host");
    const clap_plugin_note_ports_t *np = (const clap_plugin_note_ports_t *)pl->get_extension(pl, CLAP_EXT_NOTE_PORTS);
    clap_note_port_info_t ni;
    memset(&ni, 0, sizeof(ni));
    check(np && np->count(pl, true) == 1u && np->count(pl, false) == 1u, "one note input and one note output");
    check(np && np->get(pl, 0u, true, &ni) && (ni.supported_dialects & CLAP_NOTE_DIALECT_MIDI) != 0u,
          "the note input takes the MIDI dialect");
    check(np && (ni.supported_dialects & CLAP_NOTE_DIALECT_CLAP) != 0u && ni.preferred_dialect == CLAP_NOTE_DIALECT_MIDI,
          "it prefers MIDI and still takes CLAP note events");
    check(pl->get_extension(pl, CLAP_EXT_PARAMS) == NULL, "no parameter extension: the plugin has no parameters");
    check(pl->get_extension(pl, CLAP_EXT_STATE) != NULL, "state extension (the settings are saved)");

    check(pl->activate(pl, 48000.0, 1u, 512u) && pl->start_processing(pl), "activate and start processing");

    /* 1. One block of everything. */
    static const uint8_t sx[11] = { 0xF0, 0x41, 0x10, 0x42, 0x12, 0x40, 0x00, 0x7F, 0x00, 0x41, 0xF7 };
    add_note(CLAP_EVENT_NOTE_ON, 0u, 0, 60, 0.7559055118110236, 17);
    add_note(CLAP_EVENT_NOTE_ON, 0u, 9, 36, 1.0, -1);
    add_midi(5u, 0xB2u, 0x4Au, 0x5Bu);
    add_midi(5u, 0xE3u, 0x6Cu, 0x53u);
    add_midi(17u, 0xD4u, 0x4Du, 0x00u);
    add_midi(17u, 0xC5u, 0x0Bu, 0x00u);
    add_midi(40u, 0xA6u, 0x3Cu, 0x21u);
    add_sysex(64u, sx, (uint32_t)sizeof(sx));
    add_midi(100u, 0xF8u, 0u, 0u);
    add_midi(101u, 0xFAu, 0u, 0u);
    add_midi(102u, 0xFCu, 0u, 0u);
    add_midi(103u, 0xF2u, 0x10u, 0x00u);
    /* Per-note events of the CLAP dialect and a MIDI 2.0 packet: no MIDI 1.0 form, passed all the same. */
    add_expr(104u, CLAP_NOTE_EXPRESSION_TUNING, 0, 60, 0.37, 17);
    add_expr(104u, CLAP_NOTE_EXPRESSION_PRESSURE, 0, 60, 0.81, 17);
    add_midi2(105u, 0x40B04A00u, 0xB6DB6DB6u);
    add_note(CLAP_EVENT_NOTE_CHOKE, 106u, 9, 36, 0.0, -1);
    add_midi(110u, 0x91u, 0x40u, 0x58u);
    add_midi(111u, 0x81u, 0x40u, 0x40u);
    add_note(CLAP_EVENT_NOTE_OFF, 127u, 0, 60, 0.5, 17);
    check(run_block(pl, 128u), "process");
    check(g_n_out == g_n_in && g_refused == 0u, "as many events out as in");
    printf("      %u events in, %u out\n", (unsigned)g_n_in, (unsigned)g_n_out);
    bool ok = (g_n_out == g_n_in);
    for (uint32_t i = 0u; ok && i < g_n_in; ++i) ok = same(&g_in[i], &g_out[i]);
    check(ok, "notes, note expressions, a choke, MIDI, MIDI 2.0 and SysEx come back unchanged, in order, at the same times");

    /* 2. A dense block: 1500 controller messages over 16 channels. */
    g_n_in = 0u;
    for (uint32_t i = 0u; i < 1500u; ++i) add_midi(i / 12u, (uint8_t)(0xB0u | (i % 16u)), (uint8_t)(i % 120u), (uint8_t)((i * 7u) % 128u));
    check(run_block(pl, 128u), "process a dense block");
    ok = (g_n_out == 1500u);
    for (uint32_t i = 0u; ok && i < 1500u; ++i) ok = same(&g_in[i], &g_out[i]);
    check(ok, "1500 controller messages in one block come back unchanged and in order");

    /* 3. Silence in, silence out. */
    g_n_in = 0u;
    check(run_block(pl, 128u) && g_n_out == 0u, "an empty block sends nothing");

    pl->stop_processing(pl);
    pl->deactivate(pl);
    pl->destroy(pl);
    entry->deinit();
    printf("%s\n", g_fail == 0 ? "clap_thru: all checks passed" : "clap_thru: FAILED");
    return g_fail == 0 ? 0 : 1;
}
