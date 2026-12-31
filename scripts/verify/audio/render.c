#include "scene.h"
#include <clap/clap.h>
#include <lv2/core/lv2.h>
#include <lv2/urid/urid.h>
#include <lv2/atom/atom.h>
#include <lv2/midi/midi.h>
Block block;
static FILE *scene, *input, *output;

int next_block(void) {
    block.time += block.frames;
    int n = fscanf(scene, "%d%d", &block.frames, &block.count);
    if (n == EOF)
        return 0;
    assert(n == 2 && block.frames > 0 && block.frames <= CAP && block.count >= 0 && block.count <= CAP);
    for (int i = 0; i < block.count; i++) {
        int off, kind, id;
        double value;
        assert(fscanf(scene, "%d%d%d%lf", &off, &kind, &id, &value) == 4);
        assert(off >= 0 && off < block.frames);
        block.events[i] = (BloodEventV1){.kind = kind,
                                         .sample_offset = off,
                                         .target_id = id,
                                         .key = kind == BLOOD_EVT_PARAM_VALUE ? -1 : id,
                                         .note_id = -1,
                                         .value = value};
    }
    for (int c = 0; c < 2; c++) {
        assert(fread(block.in[c], sizeof(float), block.frames, input) == (size_t)block.frames);
        for (int i = 0; i < block.frames; i++)
            block.out[c][i] = NAN;
    }
    return 1;
}
void save_block(void) {
    for (int c = 0; c < 2; c++)
        assert(fwrite(block.out[c], sizeof(float), block.frames, output) == (size_t)block.frames);
}

void render_vst3(const char *path, int reverse);
#ifdef __APPLE__
void render_au(void *lib);
#endif

static void native(void *lib) {
#define LOAD(fn)                                                                                             \
    __typeof__(&blood_dsp_v1_##fn) fn = (__typeof__(&blood_dsp_v1_##fn))symbol(lib, "blood_dsp_v1_" #fn);    \
    assert(fn)
    LOAD(module_init);
    LOAD(create);
    LOAD(activate);
    LOAD(process);
    LOAD(deactivate);
    LOAD(destroy);
    LOAD(module_deinit);
    BloodInstanceHandlesV1 h = {0};
    BloodChannelPairConfigV1 layout = {block.inputs * 2, 2};
    assert(module_init() == 1 && create(0, &h) == 1 && activate(&h, 48000, 1, CAP, &layout) == 1);
    BloodInF32ChanV1 in[] = {{block.in[0]}, {block.in[1]}};
    BloodOutF32ChanV1 out[] = {{block.out[0]}, {block.out[1]}};
    BloodAudioBusPtrsV1 src = {.in_f32 = in, .channel_count = 2, .sample_bits = 32};
    BloodAudioBusPtrsV1 dst = {.out_f32 = out, .channel_count = 2, .sample_bits = 32};
    while (next_block()) {
        BloodProcessV1 p = {.steady_time = block.time,
                            .frames_count = block.frames,
                            .audio_input_count = block.inputs,
                            .audio_output_count = 1,
                            .audio_inputs = block.inputs ? &src : NULL,
                            .audio_outputs = &dst,
                            .in_events = block.events,
                            .in_event_count = block.count};
        assert(process(h.audio_handle, &p) > 0);
        save_block();
    }
    deactivate(&h);
    assert(destroy(&h) == 1);
    module_deinit();
}

typedef union {
    clap_event_header_t header;
    clap_event_param_value_t param;
    clap_event_note_t note;
} ClapEvent;
static ClapEvent incoming[CAP];
static uint32_t size(const clap_input_events_t *e) { return block.count; }
static const clap_event_header_t *get(const clap_input_events_t *e, uint32_t i) {
    return &incoming[i].header;
}
static bool push(const clap_output_events_t *e, const clap_event_header_t *h) { return true; }
static const void *ext(const clap_host_t *h, const char *id) { return NULL; }
static void noop(const clap_host_t *h) {}
static void render_clap(void *lib, const char *path) {
    const clap_plugin_entry_t *entry = (const clap_plugin_entry_t *)symbol(lib, "clap_entry");
    assert(entry && entry->init(path));
    const clap_plugin_factory_t *fac = entry->get_factory(CLAP_PLUGIN_FACTORY_ID);
    const clap_host_t host = {CLAP_VERSION,
                              NULL,
                              "Audio verification",
                              "Blood DSP",
                              "https://github.com/HelgeSverre/blood-dsp",
                              "1",
                              ext,
                              noop,
                              noop,
                              noop};
    const clap_plugin_t *p = fac->create_plugin(fac, &host, fac->get_plugin_descriptor(fac, 0)->id);
    assert(p && p->init(p) && p->activate(p, 48000, 1, CAP) && p->start_processing(p));
    float *in[] = {block.in[0], block.in[1]}, *out[] = {block.out[0], block.out[1]};
    clap_audio_buffer_t src = {.data32 = in, .channel_count = 2}, dst = {.data32 = out, .channel_count = 2};
    clap_input_events_t evs = {NULL, size, get};
    clap_output_events_t oe = {NULL, push};
    while (next_block()) {
        for (int i = 0; i < block.count; i++) {
            BloodEventV1 e = block.events[i];
            if (e.kind == BLOOD_EVT_PARAM_VALUE)
                incoming[i].param = (clap_event_param_value_t){
                    .header = {sizeof(clap_event_param_value_t), e.sample_offset, CLAP_CORE_EVENT_SPACE_ID,
                               CLAP_EVENT_PARAM_VALUE, 0},
                    .param_id = e.target_id,
                    .note_id = -1,
                    .port_index = -1,
                    .channel = -1,
                    .key = -1,
                    .value = e.value};
            else
                incoming[i].note = (clap_event_note_t){
                    .header = {sizeof(clap_event_note_t), e.sample_offset, CLAP_CORE_EVENT_SPACE_ID,
                               e.kind == BLOOD_EVT_NOTE_ON ? CLAP_EVENT_NOTE_ON : CLAP_EVENT_NOTE_OFF, 0},
                    .note_id = -1,
                    .key = e.key,
                    .velocity = e.value};
        }
        clap_process_t proc = {.steady_time = block.time,
                               .frames_count = block.frames,
                               .audio_inputs = block.inputs ? &src : NULL,
                               .audio_outputs = &dst,
                               .audio_inputs_count = block.inputs,
                               .audio_outputs_count = 1,
                               .in_events = &evs,
                               .out_events = &oe};
        assert(p->process(p, &proc) > 0);
        save_block();
    }
    p->stop_processing(p);
    p->deactivate(p);
    p->destroy(p);
    entry->deinit();
}

static LV2_URID map_uri(void *context, const char *uri) {
    static char names[128][512];
    static unsigned n;
    for (unsigned i = 0; i < n; i++)
        if (!strcmp(names[i], uri))
            return i + 1;
    assert(n < 128 && strlen(uri) < 512);
    strcpy(names[n], uri);
    return ++n;
}

// Gain's control ports have block resolution. Split at each event so the
// automation timeline is exact, including LV2's inverted "enabled" port.
static void render_lv2(void *lib, int params, char **defaults) {
    LV2_Descriptor_Function descriptor = (LV2_Descriptor_Function)symbol(lib, "lv2_descriptor");
    assert(descriptor);
    const LV2_Descriptor *d = descriptor(0);
    LV2_URID_Map map = {NULL, map_uri};
    LV2_Feature mapping = {LV2_URID__map, &map};
    const LV2_Feature *features[] = {&mapping, NULL};
    LV2_Handle h = d->instantiate(d, 48000, "", features);
    assert(h);
    assert(params > 0 && params < CAP);
    float controls[CAP + 2] = {0};
    for (int i = 0; i < params; i++)
        controls[i + 1] = strtof(defaults[i], NULL);
    // Events have a 3-byte body, padded to LV2's 64-bit alignment.
    struct Note {
        LV2_Atom_Event event;
        uint8_t bytes[8];
    };
    struct {
        LV2_Atom_Sequence seq;
        struct Note notes[CAP];
    } in = {0};
    in.seq.atom.type = map_uri(NULL, LV2_ATOM__Sequence);
    in.seq.atom.size = sizeof(in.seq.body);
    const LV2_URID midi = map_uri(NULL, LV2_MIDI__MidiEvent);
    uint64_t out[1024] = {0};
    int base = block.inputs ? 4 : 2;
    d->connect_port(h, base, &in.seq);
    d->connect_port(h, base + 1, out);
    for (int i = 0; i < params + 2; i++)
        d->connect_port(h, base + 2 + i, controls + i);
    if (d->activate)
        d->activate(h);
    while (next_block()) {
        if (!block.inputs) {
            in.seq.atom.size = sizeof(in.seq.body) + block.count * sizeof(struct Note);
            for (int i = 0; i < block.count; i++) {
                struct Note *note = &in.notes[i];
                note->event.time.frames = block.events[i].sample_offset;
                note->event.body = (LV2_Atom){3, midi};
                encode_note(block.events[i], note->bytes);
            }
            for (int c = 0; c < 2; c++)
                d->connect_port(h, c, block.out[c]);
            ((LV2_Atom *)out)->size = sizeof(out) - sizeof(LV2_Atom);
            d->run(h, block.frames);
            save_block();
            continue;
        }
        int start = 0;
        for (int i = 0; i <= block.count; i++) {
            int end = i < block.count ? (int)block.events[i].sample_offset : block.frames;
            if (end > start) {
                for (int c = 0; c < 2; c++) {
                    d->connect_port(h, c, block.in[c] + start);
                    d->connect_port(h, c + 2, block.out[c] + start);
                }
                ((LV2_Atom *)out)->size = sizeof(out) - sizeof(LV2_Atom);
                d->run(h, end - start);
            }
            if (i < block.count) {
                BloodEventV1 e = block.events[i];
                assert(e.kind == BLOOD_EVT_PARAM_VALUE && e.target_id < 2);
                controls[1 + e.target_id] = e.target_id ? 1 - e.value : e.value;
            }
            start = end;
        }
        save_block();
    }
    if (d->deactivate)
        d->deactivate(h);
    d->cleanup(h);
}

int main(int argc, char **argv) {
    assert(argc >= 7);
    const char *kind = argv[1], *path = argv[2];
    block.inputs = atoi(argv[3]);
    scene = fopen(argv[4], "r");
    input = fopen(argv[5], "rb");
    output = fopen(argv[6], "wb");
    assert(scene && input && output);
    if (!strncmp(kind, "vst3", 4))
        render_vst3(path, !strcmp(kind, "vst3-reversed"));
    else {
        void *lib = open_binary(path);
        assert(lib);
        if (!strcmp(kind, "native"))
            native(lib);
        else if (!strcmp(kind, "clap"))
            render_clap(lib, path);
        else if (!strcmp(kind, "lv2"))
            render_lv2(lib, argc - 7, argv + 7);
#ifdef __APPLE__
        else if (!strcmp(kind, "au"))
            render_au(lib);
#endif
        else
            return 2;
    }
    return fclose(output) != 0;
}
