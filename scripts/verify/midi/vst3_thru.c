/*
 * vst3_thru — a minimal VST3 host that checks MIDI thru of a note effect (examples/bloodwork)
 * built with the direct VST3 adapter.
 *
 *   vst3_thru <plugin binary>
 *
 * VST3 has no raw MIDI, so the host sends what a DAW would:
 *   - note on / note off / poly pressure / SysEx as events;
 *   - controllers, channel pressure, pitch bend and program change as changes of the parameters
 *     the plugin names through `IMidiMapping::getMidiControllerAssignment`.
 * and expects the same messages back on the event output: notes and poly pressure as events,
 * SysEx as a data event, the rest as legacy MIDI CC out events, each at its sample offset.
 * It also checks that the plugin is listed as an instrument with one silent stereo output.
 *
 * Build: cc -std=c11 -O2 -Wall -Wextra -Werror -I shims/direct_vst3 scripts/verify/midi/vst3_thru.c \
 *          -o vst3_thru  (-framework CoreFoundation on macOS, -ldl -lpthread on Linux)
 */
#include "../vst3_host.h"
#include <math.h>

static const blood_tuid kIMidiMappingIID = UID(0xDF0FF9F7u, 0x49B74669u, 0xB63AB732u, 0x7ADBF5E5u);
typedef struct IMidiMappingVtbl {
    BloodFUnknownVtbl base;
    blood_tresult (BLOOD_VST3_API *getMidiControllerAssignment)(void *self, int32_t bus, int16_t channel, int16_t ctl, uint32_t *id);
} IMidiMappingVtbl;
typedef struct { const IMidiMappingVtbl *v; } IMidiMapping;

/* IUnitInfo (ivstunits.h), as far as a host needs it to send a program change. */
static const blood_tuid kIUnitInfoIID = UID(0x3D4BD6B5u, 0x913A4FD2u, 0xA886E768u, 0xA5EB92C1u);
typedef struct { int32_t id; int32_t parentUnitId; blood_char16 name[128]; int32_t programListId; } UnitInfo;
typedef struct { int32_t id; blood_char16 name[128]; int32_t programCount; } ProgramListInfo;
typedef struct IUnitInfoVtbl {
    BloodFUnknownVtbl base;
    int32_t       (BLOOD_VST3_API *getUnitCount)(void *self);
    blood_tresult (BLOOD_VST3_API *getUnitInfo)(void *self, int32_t idx, UnitInfo *info);
    int32_t       (BLOOD_VST3_API *getProgramListCount)(void *self);
    blood_tresult (BLOOD_VST3_API *getProgramListInfo)(void *self, int32_t idx, ProgramListInfo *info);
    blood_tresult (BLOOD_VST3_API *getProgramName)(void *self, int32_t list, int32_t program, blood_char16 *name);
    blood_tresult (BLOOD_VST3_API *getProgramInfo)(void *self, int32_t list, int32_t program, const char *attr, blood_char16 *value);
    blood_tresult (BLOOD_VST3_API *hasProgramPitchNames)(void *self, int32_t list, int32_t program);
    blood_tresult (BLOOD_VST3_API *getProgramPitchName)(void *self, int32_t list, int32_t program, int16_t pitch, blood_char16 *name);
    int32_t       (BLOOD_VST3_API *getSelectedUnit)(void *self);
    blood_tresult (BLOOD_VST3_API *selectUnit)(void *self, int32_t unit);
    blood_tresult (BLOOD_VST3_API *getUnitByBus)(void *self, int32_t type, int32_t dir, int32_t bus, int32_t channel, int32_t *unit);
    blood_tresult (BLOOD_VST3_API *setUnitProgramData)(void *self, int32_t id, int32_t program, void *data);
} IUnitInfoVtbl;
typedef struct { const IUnitInfoVtbl *v; } IUnitInfo;

static int g_fail = 0;
static void check(bool ok, const char *what) {
    printf("%s  %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) g_fail++;
}

/* --- Host side of one process call: parameter queues, events in, events out --- */
enum { MAX_Q = 8, MAX_EV = 32 };
typedef struct Queue {
    BloodIParamValueQueue iface;
    uint32_t id;
    int32_t  offset;
    double   value;
} Queue;
static Queue g_queues[MAX_Q];
static int g_n_queues = 0;
static BloodVst3Event g_in[MAX_EV];
static int g_n_in = 0;
static BloodVst3Event g_out[MAX_EV];
static uint8_t g_out_bytes[MAX_EV][64];
static int g_n_out = 0;

static uint32_t BLOOD_VST3_API q_id(void *s) { return ((Queue *)s)->id; }
static int32_t BLOOD_VST3_API q_count(void *s) { (void)s; return 1; }
static blood_tresult BLOOD_VST3_API q_point(void *s, int32_t i, int32_t *offset, double *value) {
    Queue *q = (Queue *)s;
    if (i != 0) return BLOOD_K_INVALID_ARG;
    *offset = q->offset;
    *value = q->value;
    return BLOOD_K_OK;
}
static int32_t BLOOD_VST3_API changes_count(void *s) { (void)s; return g_n_queues; }
static BloodIParamValueQueue *BLOOD_VST3_API changes_at(void *s, int32_t i) {
    (void)s;
    return (i >= 0 && i < g_n_queues) ? &g_queues[i].iface : NULL;
}
static int32_t BLOOD_VST3_API in_count(void *s) { (void)s; return g_n_in; }
static blood_tresult BLOOD_VST3_API in_at(void *s, int32_t i, BloodVst3Event *e) {
    (void)s;
    if (i < 0 || i >= g_n_in) return BLOOD_K_INVALID_ARG;
    *e = g_in[i];
    return BLOOD_K_OK;
}
static int32_t BLOOD_VST3_API out_count(void *s) { (void)s; return g_n_out; }
static blood_tresult BLOOD_VST3_API out_add(void *s, BloodVst3Event *e) {
    (void)s;
    if (!e || g_n_out >= MAX_EV) return BLOOD_K_INVALID_ARG;
    g_out[g_n_out] = *e;
    /* SysEx bytes belong to the plugin for the length of the call: keep a copy. */
    if (e->type == BLOOD_VST3_EVT_DATA && e->data.bytes && e->data.size <= sizeof(g_out_bytes[0])) {
        memcpy(g_out_bytes[g_n_out], e->data.bytes, e->data.size);
        g_out[g_n_out].data.bytes = g_out_bytes[g_n_out];
    }
    g_n_out++;
    return BLOOD_K_OK;
}
static const BloodIParamValueQueueVtbl k_queue_vtbl = { .getParameterId = q_id, .getPointCount = q_count, .getPoint = q_point };
static const BloodIParameterChangesVtbl k_changes_vtbl = { .getParameterCount = changes_count, .getParameterData = changes_at };
static const BloodIEventListVtbl k_in_vtbl = { .getEventCount = in_count, .getEvent = in_at };
static const BloodIEventListVtbl k_out_vtbl = { .getEventCount = out_count, .addEvent = out_add };

static void queue_cc(IMidiMapping *map, int ch, int ctl, int32_t offset, double norm) {
    uint32_t id = 0u;
    if (!map || map->v->getMidiControllerAssignment(map, 0, (int16_t)ch, (int16_t)ctl, &id) != BLOOD_K_OK || g_n_queues >= MAX_Q) {
        g_fail++;
        printf("FAIL  no parameter for channel %d controller %d\n", ch + 1, ctl);
        return;
    }
    Queue *q = &g_queues[g_n_queues++];
    q->iface.vtbl = &k_queue_vtbl;
    q->id = id;
    q->offset = offset;
    q->value = norm;
}

/* True when the output holds a legacy CC event with these fields. */
static bool out_has_cc(int offset, int ctl, int ch, int v1, int v2) {
    for (int i = 0; i < g_n_out; ++i) {
        const BloodVst3Event *e = &g_out[i];
        if (e->type == BLOOD_VST3_EVT_LEGACY_MIDI_CC_OUT && e->sampleOffset == offset
            && e->midiCCOut.controlNumber == (uint8_t)ctl && e->midiCCOut.channel == (int8_t)ch
            && e->midiCCOut.value == (int8_t)v1 && e->midiCCOut.value2 == (int8_t)v2) return true;
    }
    return false;
}

int main(int argc, char **argv) {
    if (argc < 2) { fprintf(stderr, "usage: vst3_thru <plugin binary> [--wrapper]\n"); return 2; }
    /* --wrapper: the bundle was built through clap-wrapper, whose VST3 has no IMidiMapping entry
     * for program change (it offers a program list instead) and answers for any channel. */
    bool wrapper = argc > 2 && strcmp(argv[2], "--wrapper") == 0;
    (void)on_main_thread;
    IPluginFactory *fac = open_factory(argv[1]);
    if (!fac) { fprintf(stderr, "no plugin factory in %s\n", argv[1]); return 2; }
    BloodPClassInfo info;
    memset(&info, 0, sizeof(info));
    check(fac->v->getClassInfo(fac, 0, &info) == BLOOD_K_OK, "class info");
    IComponent *comp = NULL;
    check(fac->v->createInstance(fac, (const char *)info.cid, (const char *)kIComponentIID, (void **)&comp) == BLOOD_K_OK && comp,
          "create instance");
    if (!comp) return 1;
    check(comp->v->initialize(comp, &g_host_context) == BLOOD_K_OK, "initialize");
    IAudioProcessor *proc = NULL;
    IEditController *ctrl = NULL;
    IMidiMapping *map = NULL;
    comp->v->base.queryInterface(comp, kIAudioProcessorIID, (void **)&proc);
    comp->v->base.queryInterface(comp, kIEditControllerIID, (void **)&ctrl);
    comp->v->base.queryInterface(comp, kIMidiMappingIID, (void **)&map);
    check(proc && ctrl, "audio processor and edit controller");
    check(map != NULL, "IMidiMapping is offered");
    if (!proc || !ctrl) return 1;

    /* Buses: no audio in, one silent stereo out (so every host loads it), event in and out. */
    check(comp->v->getBusCount(comp, 0, 0) == 0 && comp->v->getBusCount(comp, 0, 1) == 1,
          "no audio input, one audio output");
    check(comp->v->getBusCount(comp, 1, 0) == 1 && comp->v->getBusCount(comp, 1, 1) == 1,
          "one event input and one event output");
    /* 16 channels x (128 controllers + pressure + bend + program change). */
    check(ctrl->v->getParameterCount(ctrl) == 16 * 131, "2096 MIDI controller parameters and no others");
    uint32_t id_a = 0u, id_b = 0u;
    check(map && map->v->getMidiControllerAssignment(map, 0, 2, 74, &id_a) == BLOOD_K_OK
          && map->v->getMidiControllerAssignment(map, 0, 3, 74, &id_b) == BLOOD_K_OK && id_a != id_b,
          "each channel has its own parameter for a controller");
    if (!wrapper) {
        check(map && map->v->getMidiControllerAssignment(map, 0, 16, 74, &id_b) != BLOOD_K_OK
              && map->v->getMidiControllerAssignment(map, 0, 0, 131, &id_b) != BLOOD_K_OK
              && map->v->getMidiControllerAssignment(map, 1, 0, 1, &id_b) != BLOOD_K_OK,
              "channels, controllers and buses out of range have no parameter");
    }

    comp->v->activateBus(comp, 0, 1, 0, 1);
    comp->v->activateBus(comp, 1, 0, 0, 1);
    comp->v->activateBus(comp, 1, 1, 0, 1);
    BloodProcessSetup setup = { 0, 0, 512, 48000.0 };
    check(proc->v->setupProcessing(proc, &setup) == BLOOD_K_OK, "setup processing");
    check(comp->v->setActive(comp, 1) == BLOOD_K_OK, "set active");
    proc->v->setProcessing(proc, 1);

    /* One block: events and controller parameter changes. */
    static const uint8_t sx[8] = { 0xF0, 0x41, 0x10, 0x42, 0x12, 0x40, 0x00, 0xF7 };
    BloodVst3Event *e = &g_in[g_n_in++];
    memset(e, 0, sizeof(*e));
    e->type = BLOOD_VST3_EVT_NOTE_ON; e->sampleOffset = 0;
    e->noteOn.channel = 1; e->noteOn.pitch = 60; e->noteOn.velocity = 0.75f; e->noteOn.noteId = 7;
    e = &g_in[g_n_in++];
    memset(e, 0, sizeof(*e));
    e->type = BLOOD_VST3_EVT_POLY_PRESSURE; e->sampleOffset = 40;
    e->polyPressure.channel = 1; e->polyPressure.pitch = 60; e->polyPressure.pressure = 33.0f / 127.0f; e->polyPressure.noteId = 7;
    e = &g_in[g_n_in++];
    memset(e, 0, sizeof(*e));
    e->type = BLOOD_VST3_EVT_DATA; e->sampleOffset = 64;
    e->data.type = 0u; e->data.size = (uint32_t)sizeof(sx); e->data.bytes = sx;
    e = &g_in[g_n_in++];
    memset(e, 0, sizeof(*e));
    e->type = BLOOD_VST3_EVT_NOTE_OFF; e->sampleOffset = 127;
    e->noteOff.channel = 1; e->noteOff.pitch = 60; e->noteOff.velocity = 0.5f; e->noteOff.noteId = 7;
    queue_cc(map, 2, 74, 5, 91.0 / 127.0);          /* B2 4A 5B */
    queue_cc(map, 3, 129, 5, 10732.0 / 16383.0);    /* E3 6C 53 */
    queue_cc(map, 4, 128, 17, 77.0 / 127.0);        /* D4 4D    */
    queue_cc(map, 6, 129, 21, 0.5);                 /* E6 00 40: the centred wheel */
    if (!wrapper) queue_cc(map, 5, 130, 17, 11.0 / 127.0); /* C5 0B */

    /* The format's own route for a program change: the unit of the event bus and channel, then
     * that unit's program selector parameter. */
    uint32_t unit_program_id = 0u;
    if (!wrapper) {
        IUnitInfo *units = NULL;
        comp->v->base.queryInterface(comp, kIUnitInfoIID, (void **)&units);
        check(units != NULL, "IUnitInfo is offered");
        if (units) {
            UnitInfo root, ch9;
            ProgramListInfo list;
            int32_t unit = -1;
            check(units->v->getUnitCount(units) == 17, "17 units: the root and one per MIDI channel");
            check(units->v->getUnitInfo(units, 0, &root) == BLOOD_K_OK && root.id == 0 && root.programListId == -1,
                  "the root unit has id 0 and no program list");
            check(units->v->getUnitByBus(units, 1, 0, 0, 8, &unit) == BLOOD_K_OK && unit == 9,
                  "the event input's channel 9 belongs to unit 9");
            check(units->v->getUnitInfo(units, 9, &ch9) == BLOOD_K_OK && ch9.id == 9 && ch9.parentUnitId == 0
                  && units->v->getProgramListCount(units) == 1
                  && units->v->getProgramListInfo(units, 0, &list) == BLOOD_K_OK
                  && list.id == ch9.programListId && list.programCount == 128,
                  "that unit uses the one program list, with 128 programs");
            int selectors = 0;
            int32_t n_params = ctrl->v->getParameterCount(ctrl);
            for (int32_t i = 0; i < n_params; ++i) {
                BloodParameterInfo pi;
                if (ctrl->v->getParameterInfo(ctrl, i, &pi) != BLOOD_K_OK) continue;
                if ((pi.flags & (1 << 15)) == 0) continue; /* kIsProgramChange */
                selectors++;
                if (pi.unitId == unit) unit_program_id = pi.id;
            }
            uint32_t mapped = 0u;
            check(selectors == 16, "16 program selector parameters, one per channel unit");
            check(unit_program_id != 0u && map->v->getMidiControllerAssignment(map, 0, 8, 130, &mapped) == BLOOD_K_OK
                  && mapped == unit_program_id, "the selector of unit 9 is the parameter controller 130 of channel 9 maps to");
            units->v->base.release(units);
        }
        if (unit_program_id != 0u && g_n_queues < MAX_Q) {
            Queue *q = &g_queues[g_n_queues++];
            q->iface.vtbl = &k_queue_vtbl;
            q->id = unit_program_id;
            q->offset = 23;
            q->value = 42.0 / 127.0; /* C8 2A */
        }
    }

    float out_l[512], out_r[512];
    for (int i = 0; i < 512; ++i) { out_l[i] = 1.0f; out_r[i] = -1.0f; }
    float *out_ch[2] = { out_l, out_r };
    BloodAudioBusBuffers dst;
    memset(&dst, 0, sizeof(dst));
    dst.numChannels = 2;
    dst.channelBuffers32 = out_ch;
    BloodIParameterChanges changes = { &k_changes_vtbl };
    BloodIEventList ev_in = { &k_in_vtbl };
    BloodIEventList ev_out = { &k_out_vtbl };
    BloodProcessData data;
    memset(&data, 0, sizeof(data));
    data.numSamples = 128;
    data.numOutputs = 1;
    data.outputs = &dst;
    data.inputParameterChanges = &changes;
    data.inputEvents = &ev_in;
    data.outputEvents = &ev_out;
    check(proc->v->process(proc, &data) == BLOOD_K_OK, "process");

    bool silent = true;
    for (int i = 0; i < 128; ++i) silent = silent && out_l[i] == 0.0f && out_r[i] == 0.0f;
    check(silent, "the audio output is silent");
    printf("      %d parameters; %d events out:", (int)ctrl->v->getParameterCount(ctrl), g_n_out);
    for (int i = 0; i < g_n_out; ++i) {
        const BloodVst3Event *o = &g_out[i];
        if (o->type == BLOOD_VST3_EVT_LEGACY_MIDI_CC_OUT) {
            printf("  @%d cc(ch %d, %u, %d, %d)", (int)o->sampleOffset, (int)o->midiCCOut.channel,
                   (unsigned)o->midiCCOut.controlNumber, (int)o->midiCCOut.value, (int)o->midiCCOut.value2);
        } else {
            printf("  @%d type %u", (int)o->sampleOffset, (unsigned)o->type);
        }
    }
    printf("\n");
    if (wrapper) check(g_n_out == 8, "eight messages in, eight out");
    else check(g_n_out == 10, "ten messages in, ten out");
    bool sorted = true;
    for (int i = 1; i < g_n_out; ++i) sorted = sorted && g_out[i - 1].sampleOffset <= g_out[i].sampleOffset;
    check(sorted, "output events are in time order");
    bool on = false, off = false, poly = false, data_ok = false;
    for (int i = 0; i < g_n_out; ++i) {
        const BloodVst3Event *o = &g_out[i];
        if (o->type == BLOOD_VST3_EVT_NOTE_ON && o->sampleOffset == 0 && o->noteOn.channel == 1 && o->noteOn.pitch == 60
            && o->noteOn.velocity == 0.75f && o->noteOn.noteId == 7) on = true;
        if (o->type == BLOOD_VST3_EVT_NOTE_OFF && o->sampleOffset == 127 && o->noteOff.channel == 1 && o->noteOff.pitch == 60
            && o->noteOff.velocity == 0.5f && o->noteOff.noteId == 7) off = true;
        if (o->type == BLOOD_VST3_EVT_POLY_PRESSURE && o->sampleOffset == 40 && o->polyPressure.channel == 1
            && o->polyPressure.pitch == 60 && fabsf(o->polyPressure.pressure - 33.0f / 127.0f) < 1.0e-6f) poly = true;
        if (o->type == BLOOD_VST3_EVT_DATA && o->sampleOffset == 64 && o->data.size == sizeof(sx)
            && memcmp(o->data.bytes, sx, sizeof(sx)) == 0) data_ok = true;
    }
    check(on && off, "note on and note off keep channel, pitch, velocity, note id and offset");
    /* Either form is the same message: a poly pressure event, or legacy controller 131. */
    check(poly || out_has_cc(40, 131, 1, 60, 33), "poly pressure for the held note passes (A1 3C 21)");
    check(data_ok, "SysEx passes byte for byte");
    check(out_has_cc(5, 74, 2, 91, 0), "controller 74 on channel 3 comes back as B2 4A 5B at offset 5");
    check(out_has_cc(5, 129, 3, 0x6C, 0x53), "pitch bend on channel 4 comes back as E3 6C 53 at offset 5");
    check(out_has_cc(17, 128, 4, 77, 0), "channel pressure on channel 5 comes back as D4 4D at offset 17");
    check(out_has_cc(21, 129, 6, 0x00, 0x40), "a centred pitch wheel (0.5) on channel 7 comes back as E6 00 40, not 8191");
    if (wrapper) {
        printf("SKIP  program change: the wrapper's VST3 has no IMidiMapping entry for it\n");
    } else {
        check(out_has_cc(17, 130, 5, 11, 0), "program change on channel 6 comes back as C5 0B at offset 17");
        check(out_has_cc(23, 130, 8, 42, 0), "a program change sent to unit 9's selector comes back as C8 2A at offset 23");
        check(fabs(ctrl->v->getParamNormalized(ctrl, id_a) - 91.0 / 127.0) < 1.0e-6,
              "the controller parameter reads back the last value");
    }

    proc->v->setProcessing(proc, 0);
    comp->v->setActive(comp, 0);
    if (map) map->v->base.release(map);
    ctrl->v->base.release(ctrl);
    proc->v->base.release(proc);
    comp->v->terminate(comp);
    comp->v->base.release(comp);
    printf("%s\n", g_fail == 0 ? "vst3_thru: all checks passed" : "vst3_thru: FAILED");
    return g_fail == 0 ? 0 : 1;
}
