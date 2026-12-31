/*
 * lv2_thru — a minimal LV2 host that checks MIDI thru of a plugin with an atom event input and
 * an atom event output (Bloodwork).
 *
 *   lv2_thru <plugin binary> <plugin .ttl>
 *
 * The port list is read from the generated Turtle file (one property per line, as
 * `blood-dsp gen-meta` writes it). Each block puts an atom:Sequence of midi:MidiEvent atoms on
 * the input port and expects the output port to hold the same messages: same bytes, same length,
 * same order, same frame.
 *
 * Build: cc -std=c11 -O2 -Wall -Wextra -Werror -I shims/vendor/lv2/include \
 *          scripts/verify/midi/lv2_thru.c -o lv2_thru -ldl
 */

#include <lv2/atom/atom.h>
#include <lv2/atom/util.h>
#include <lv2/core/lv2.h>
#include <lv2/midi/midi.h>
#include <lv2/urid/urid.h>

#include <dlfcn.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define BLOCK 512u
#define MAX_PORTS 256
#define ATOM_CAP 65536u
#define MAX_MSGS 2048

typedef enum { PORT_NONE, PORT_AUDIO, PORT_ATOM, PORT_CONTROL } PortKind;
typedef struct Port {
    PortKind kind;
    bool     is_input;
    int      index;
    float    value;
    float   *audio;
    void    *atom;
} Port;

typedef struct Msg {
    int64_t  frame;
    uint32_t size;
    uint8_t  bytes[32];
} Msg;

static Port g_ports[MAX_PORTS];
static int g_port_count = 0;
static int g_fail = 0;
static Msg g_in[MAX_MSGS];
static int g_n_in = 0;
static Msg g_out[MAX_MSGS];
static int g_n_out = 0;
static bool g_out_overflow = false;
static LV2_URID g_urid_sequence = 0u, g_urid_midi = 0u;

static void check(bool ok, const char *what) {
    printf("%s  %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) g_fail++;
}

/* A URID map that hands out consecutive numbers. */
static char g_uris[256][160];
static uint32_t g_uri_count = 0u;
static LV2_URID map_uri(LV2_URID_Map_Handle handle, const char *uri) {
    (void)handle;
    for (uint32_t i = 0u; i < g_uri_count; ++i) if (strcmp(g_uris[i], uri) == 0) return i + 1u;
    if (g_uri_count >= 256u) return 0u;
    snprintf(g_uris[g_uri_count], sizeof(g_uris[0]), "%s", uri);
    return ++g_uri_count;
}

static bool read_ports(const char *ttl_path) {
    FILE *f = fopen(ttl_path, "r");
    if (!f) return false;
    char line[512];
    Port *cur = NULL;
    while (fgets(line, sizeof(line), f)) {
        PortKind kind = PORT_NONE;
        if (strstr(line, "a lv2:AudioPort")) kind = PORT_AUDIO;
        else if (strstr(line, "a atom:AtomPort")) kind = PORT_ATOM;
        else if (strstr(line, "a lv2:ControlPort")) kind = PORT_CONTROL;
        if (kind != PORT_NONE && g_port_count < MAX_PORTS) {
            cur = &g_ports[g_port_count++];
            memset(cur, 0, sizeof(*cur));
            cur->kind = kind;
            cur->index = -1;
        }
        if (!cur) continue;
        if (strstr(line, "lv2:InputPort")) cur->is_input = true;
        const char *p;
        if ((p = strstr(line, "lv2:index ")) != NULL) cur->index = atoi(p + 10);
        if ((p = strstr(line, "lv2:default ")) != NULL) cur->value = (float)atof(p + 12);
    }
    fclose(f);
    return g_port_count > 0;
}

static void queue(int64_t frame, const uint8_t *bytes, uint32_t size) {
    if (g_n_in >= MAX_MSGS || size > sizeof(g_in[0].bytes)) { g_fail++; return; }
    Msg *m = &g_in[g_n_in++];
    m->frame = frame;
    m->size = size;
    memcpy(m->bytes, bytes, size);
}
static void q3(int64_t frame, uint8_t a, uint8_t b, uint8_t c) { uint8_t m[3] = { a, b, c }; queue(frame, m, 3u); }
static void q2(int64_t frame, uint8_t a, uint8_t b) { uint8_t m[2] = { a, b }; queue(frame, m, 2u); }
static void q1(int64_t frame, uint8_t a) { queue(frame, &a, 1u); }

/* Writes the queued messages to every atom input and states the capacity of every atom output. */
static void prepare_atoms(void) {
    for (int i = 0; i < g_port_count; ++i) {
        Port *p = &g_ports[i];
        if (p->kind != PORT_ATOM) continue;
        LV2_Atom_Sequence *seq = (LV2_Atom_Sequence *)p->atom;
        memset(seq, 0, ATOM_CAP);
        seq->atom.type = g_urid_sequence;
        if (!p->is_input) {
            seq->atom.size = ATOM_CAP - (uint32_t)sizeof(LV2_Atom);
            continue;
        }
        seq->atom.size = (uint32_t)sizeof(LV2_Atom_Sequence_Body);
        for (int k = 0; k < g_n_in; ++k) {
            struct { LV2_Atom_Event ev; uint8_t bytes[32]; } e;
            memset(&e, 0, sizeof(e));
            e.ev.time.frames = g_in[k].frame;
            e.ev.body.type = g_urid_midi;
            e.ev.body.size = g_in[k].size;
            memcpy(e.bytes, g_in[k].bytes, g_in[k].size);
            if (!lv2_atom_sequence_append_event(seq, ATOM_CAP - (uint32_t)sizeof(LV2_Atom), &e.ev)) g_fail++;
        }
    }
}

static void collect_out(void) {
    g_n_out = 0;
    g_out_overflow = false;
    for (int i = 0; i < g_port_count; ++i) {
        Port *p = &g_ports[i];
        if (p->kind != PORT_ATOM || p->is_input) continue;
        const LV2_Atom_Sequence *seq = (const LV2_Atom_Sequence *)p->atom;
        if (seq->atom.type != g_urid_sequence) continue;
        LV2_ATOM_SEQUENCE_FOREACH(seq, ev) {
            if (ev->body.type != g_urid_midi) continue;
            if (g_n_out >= MAX_MSGS || ev->body.size > sizeof(g_out[0].bytes)) { g_out_overflow = true; continue; }
            Msg *m = &g_out[g_n_out++];
            m->frame = ev->time.frames;
            m->size = ev->body.size;
            memcpy(m->bytes, ev + 1, ev->body.size);
        }
    }
}

static void print_msg(const char *tag, const Msg *m) {
    printf("      %s @%lld:", tag, (long long)m->frame);
    for (uint32_t i = 0u; i < m->size; ++i) printf(" %02X", m->bytes[i]);
    printf("\n");
}

/* Runs one block and compares the output with the input, message by message. */
static void run_and_compare(const LV2_Descriptor *desc, LV2_Handle inst, const char *label) {
    char msg[200];
    prepare_atoms();
    desc->run(inst, BLOCK);
    collect_out();
    snprintf(msg, sizeof(msg), "%s: %d messages in, %d out", label, g_n_in, g_n_out);
    check(g_n_out == g_n_in && !g_out_overflow, msg);
    int n = g_n_in < g_n_out ? g_n_in : g_n_out;
    int bad_bytes = 0, bad_frame = 0, shown = 0;
    for (int i = 0; i < n; ++i) {
        const Msg *a = &g_in[i], *b = &g_out[i];
        bool same = a->size == b->size && memcmp(a->bytes, b->bytes, a->size) == 0;
        if (!same) bad_bytes++;
        if (a->frame != b->frame) bad_frame++;
        if ((!same || a->frame != b->frame) && shown < 6) {
            print_msg("in ", a);
            print_msg("out", b);
            shown++;
        }
    }
    snprintf(msg, sizeof(msg), "%s: every message has the same bytes and length, in order", label);
    check(bad_bytes == 0 && n == g_n_in, msg);
    snprintf(msg, sizeof(msg), "%s: every message keeps its frame", label);
    check(bad_frame == 0 && n == g_n_in, msg);
    g_n_in = 0;
}

int main(int argc, char **argv) {
    if (argc < 3) {
        fprintf(stderr, "usage: lv2_thru <plugin binary> <plugin .ttl>\n");
        return 1;
    }
    const char *bin = argv[1], *ttl = argv[2];
    if (!read_ports(ttl)) { fprintf(stderr, "no ports found in %s\n", ttl); return 1; }

    void *lib = dlopen(bin, RTLD_NOW | RTLD_LOCAL);
    if (!lib) { fprintf(stderr, "dlopen failed: %s\n", dlerror()); return 1; }
    LV2_Descriptor_Function get = (LV2_Descriptor_Function)dlsym(lib, "lv2_descriptor");
    const LV2_Descriptor *desc = get ? get(0u) : NULL;
    if (!desc) { fprintf(stderr, "no lv2_descriptor\n"); return 1; }

    LV2_URID_Map map = { NULL, map_uri };
    LV2_Feature map_feature = { LV2_URID__map, &map };
    const LV2_Feature *features[] = { &map_feature, NULL };
    g_urid_sequence = map_uri(NULL, LV2_ATOM__Sequence);
    g_urid_midi = map_uri(NULL, LV2_MIDI__MidiEvent);
    LV2_Handle inst = desc->instantiate(desc, 48000.0, "", features);
    check(inst != NULL, "plugin instantiates");
    if (!inst) return 1;

    int atom_in = 0, atom_out = 0, audio = 0;
    for (int i = 0; i < g_port_count; ++i) {
        Port *p = &g_ports[i];
        if (p->index < 0) continue;
        if (p->kind == PORT_AUDIO) {
            audio++;
            p->audio = (float *)calloc(BLOCK, sizeof(float));
            desc->connect_port(inst, (uint32_t)p->index, p->audio);
        } else if (p->kind == PORT_ATOM) {
            if (p->is_input) atom_in++; else atom_out++;
            p->atom = calloc(1, ATOM_CAP);
            desc->connect_port(inst, (uint32_t)p->index, p->atom);
        } else {
            desc->connect_port(inst, (uint32_t)p->index, &p->value);
        }
    }
    printf("plugin: %s, %d ports\n", desc->URI, g_port_count);
    check(atom_in == 1 && atom_out == 1, "one atom event input and one atom event output");
    check(audio == 0, "no audio ports");
    if (atom_in != 1 || atom_out != 1) return 1;

    if (desc->activate) desc->activate(inst);

    /* An empty block gives an empty, well-formed sequence. */
    run_and_compare(desc, inst, "empty block");

    /* One of each kind, with its own frame. */
    static const uint8_t sysex[] = { 0xF0, 0x41, 0x10, 0x42, 0x12, 0x40, 0x00, 0x7F, 0x00, 0x41, 0xF7 };
    q3(0, 0x90, 60, 100);          /* note on, channel 1 */
    q3(3, 0x99, 36, 127);          /* note on, channel 10 */
    q3(5, 0xB2, 74, 91);           /* controller */
    q3(5, 0xE3, 0x6C, 0x53);       /* pitch bend */
    q2(17, 0xD4, 77);              /* channel pressure: two bytes */
    q2(17, 0xC5, 11);              /* program change: two bytes */
    q3(40, 0xA1, 60, 33);          /* poly pressure */
    queue(64, sysex, (uint32_t)sizeof(sysex));
    q1(96, 0xF8);                  /* clock: one byte */
    q1(97, 0xFA);                  /* start */
    q3(98, 0xF2, 0x10, 0x02);      /* song position */
    q1(99, 0xFC);                  /* stop */
    q3(127, 0x80, 60, 64);         /* note off with a release velocity */
    q3(300, 0x8F, 127, 0);         /* note off, channel 16 */
    q3((int64_t)BLOCK - 1, 0xBF, 123, 0); /* the last frame of the block */
    run_and_compare(desc, inst, "mixed block");

    /* The block after it carries nothing over. */
    run_and_compare(desc, inst, "empty block after traffic");

    /* A dense block: 400 controllers, several per frame. */
    for (int i = 0; i < 400; ++i) {
        q3((int64_t)(i / 4), (uint8_t)(0xB0 | (i & 0x0F)), (uint8_t)(i % 120), (uint8_t)(i & 0x7F));
    }
    run_and_compare(desc, inst, "dense block of 400 controllers");

    if (desc->deactivate) desc->deactivate(inst);
    desc->cleanup(inst);
    printf("%s\n", g_fail == 0 ? "lv2_thru: all checks passed" : "lv2_thru: FAILED");
    return g_fail == 0 ? 0 : 1;
}
