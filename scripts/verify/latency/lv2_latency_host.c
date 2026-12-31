/*
 * lv2_latency_host — a minimal LV2 host that checks the lv2:reportsLatency output port.
 *
 *   lv2_latency_host <plugin binary> <plugin .ttl> --symbol lookahead --value V [--back V0]
 *
 * LV2 has no "latency changed" call: the plugin writes its latency to a control output port on
 * every run and the host reads it. This host reads the port list from the generated Turtle file
 * (one property per line, as `blood-dsp gen-meta` writes it), connects every port, runs silence,
 * changes one control input and expects the latency port to follow within a few runs, without ever
 * showing a value other than the old and the new one.
 *
 * Build: cc -std=c11 -O2 -Wall -Wextra -Werror -I shims/vendor/lv2/include \
 *          scripts/verify/latency/lv2_latency_host.c -o lv2_latency_host -ldl
 */

#include <lv2/atom/atom.h>
#include <lv2/core/lv2.h>
#include <lv2/urid/urid.h>

#include <dlfcn.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define BLOCK 256u
#define MAX_PORTS 256
#define ATOM_CAP 8192u

typedef enum { PORT_NONE, PORT_AUDIO, PORT_ATOM, PORT_CONTROL } PortKind;
typedef struct Port {
    PortKind kind;
    bool     is_input;
    bool     reports_latency;
    int      index;
    char     symbol[64];
    float    value;     /* control ports */
    float   *audio;
    void    *atom;
} Port;

static Port g_ports[MAX_PORTS];
static int g_port_count = 0;
static int g_fail = 0;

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
        if (strstr(line, "lv2:reportsLatency")) cur->reports_latency = true;
        const char *p;
        if ((p = strstr(line, "lv2:index ")) != NULL) cur->index = atoi(p + 10);
        if ((p = strstr(line, "lv2:symbol \"")) != NULL) {
            p += 12;
            size_t n = strcspn(p, "\"");
            if (n >= sizeof(cur->symbol)) n = sizeof(cur->symbol) - 1u;
            memcpy(cur->symbol, p, n);
            cur->symbol[n] = '\0';
        }
        if ((p = strstr(line, "lv2:default ")) != NULL) cur->value = (float)atof(p + 12);
    }
    fclose(f);
    return g_port_count > 0;
}

static void prepare_atoms(void) {
    for (int i = 0; i < g_port_count; ++i) {
        Port *p = &g_ports[i];
        if (p->kind != PORT_ATOM) continue;
        LV2_Atom_Sequence *seq = (LV2_Atom_Sequence *)p->atom;
        memset(seq, 0, sizeof(*seq));
        seq->atom.type = map_uri(NULL, LV2_ATOM__Sequence);
        /* Input: an empty sequence. Output: the host states the capacity in atom.size. */
        seq->atom.size = p->is_input ? (uint32_t)sizeof(LV2_Atom_Sequence_Body) : ATOM_CAP - (uint32_t)sizeof(LV2_Atom);
    }
}

int main(int argc, char **argv) {
    const char *bin = NULL, *ttl = NULL, *symbol = NULL;
    double value = 0.0, back = 0.0;
    bool have_back = false;
    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--symbol") == 0 && i + 1 < argc) symbol = argv[++i];
        else if (strcmp(argv[i], "--value") == 0 && i + 1 < argc) value = atof(argv[++i]);
        else if (strcmp(argv[i], "--back") == 0 && i + 1 < argc) { back = atof(argv[++i]); have_back = true; }
        else if (!bin) bin = argv[i];
        else ttl = argv[i];
    }
    if (!bin || !ttl || !symbol) {
        fprintf(stderr, "usage: lv2_latency_host <plugin binary> <plugin .ttl> --symbol NAME --value V [--back V0]\n");
        return 1;
    }
    if (!read_ports(ttl)) { fprintf(stderr, "no ports found in %s\n", ttl); return 1; }

    void *lib = dlopen(bin, RTLD_NOW | RTLD_LOCAL);
    if (!lib) { fprintf(stderr, "dlopen failed: %s\n", dlerror()); return 1; }
    LV2_Descriptor_Function get = (LV2_Descriptor_Function)dlsym(lib, "lv2_descriptor");
    const LV2_Descriptor *desc = get ? get(0u) : NULL;
    if (!desc) { fprintf(stderr, "no lv2_descriptor\n"); return 1; }

    LV2_URID_Map map = { NULL, map_uri };
    LV2_Feature map_feature = { LV2_URID__map, &map };
    const LV2_Feature *features[] = { &map_feature, NULL };
    LV2_Handle inst = desc->instantiate(desc, 48000.0, "", features);
    check(inst != NULL, "plugin instantiates");
    if (!inst) return 1;
    printf("plugin: %s, %d ports\n", desc->URI, g_port_count);

    Port *latency = NULL, *param = NULL;
    for (int i = 0; i < g_port_count; ++i) {
        Port *p = &g_ports[i];
        if (p->index < 0) continue;
        if (p->kind == PORT_AUDIO) {
            p->audio = (float *)calloc(BLOCK, sizeof(float));
            desc->connect_port(inst, (uint32_t)p->index, p->audio);
        } else if (p->kind == PORT_ATOM) {
            p->atom = calloc(1, ATOM_CAP);
            desc->connect_port(inst, (uint32_t)p->index, p->atom);
        } else {
            desc->connect_port(inst, (uint32_t)p->index, &p->value);
            if (!p->is_input && p->reports_latency) latency = p;
            if (p->is_input && strcmp(p->symbol, symbol) == 0) param = p;
        }
    }
    check(latency != NULL, "an output control port is marked lv2:reportsLatency");
    check(param != NULL, "the control input exists");
    if (!latency || !param) return 1;

    if (desc->activate) desc->activate(inst);
    float seen[16];
    int seen_count = 0;
    for (int i = 0; i < 100; ++i) {
        prepare_atoms();
        desc->run(inst, BLOCK);
    }
    seen[seen_count++] = latency->value;
    printf("      idle: latency port = %.0f\n", (double)latency->value);

    double targets[2] = { value, back };
    int rounds = have_back ? 2 : 1;
    for (int r = 0; r < rounds; ++r) {
        char msg[160];
        float before = latency->value;
        param->value = (float)targets[r];
        int runs_until_change = -1;
        for (int i = 0; i < 200; ++i) {
            prepare_atoms();
            desc->run(inst, BLOCK);
            if (latency->value != seen[seen_count - 1] && seen_count < 16) {
                seen[seen_count++] = latency->value;
                if (runs_until_change < 0) runs_until_change = i + 1;
            }
        }
        printf("      %s = %g: latency port %.0f -> %.0f after %d run(s)\n", symbol, targets[r],
               (double)before, (double)latency->value, runs_until_change);
        check(latency->value != before, "the latency port changed");
        snprintf(msg, sizeof(msg), "the port followed within 4 runs (took %d)", runs_until_change);
        check(runs_until_change > 0 && runs_until_change <= 4, msg);
    }
    check(seen_count == rounds + 1, "the port only ever showed the old and the new values");

    if (desc->deactivate) desc->deactivate(inst);
    desc->cleanup(inst);
    printf("%s\n", g_fail == 0 ? "OK" : "FAILED");
    return g_fail == 0 ? 0 : 1;
}
