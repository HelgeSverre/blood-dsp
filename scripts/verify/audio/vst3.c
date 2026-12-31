#include "../vst3_host.h"
#include "scene.h"

// Every parameter has its own queue. Present them in both orders.
typedef struct {
    BloodIParamValueQueue iface;
    uint32_t id;
    int count, offsets[CAP];
    double values[CAP];
} Queue;

static Queue queues[2];
static BloodVst3Event notes[CAP];
static int reversed, n_notes, n_queues;
static uint32_t BLOOD_VST3_API q_id(void *s) { return ((Queue *)s)->id; }
static int32_t BLOOD_VST3_API q_count(void *s) { return ((Queue *)s)->count; }
static blood_tresult BLOOD_VST3_API q_point(void *s, int32_t i, int32_t *offset, double *value) {
    Queue *q = s;
    assert(i >= 0 && i < q->count);
    *offset = q->offsets[i];
    *value = q->values[i];
    return BLOOD_K_OK;
}
static int32_t BLOOD_VST3_API queue_count(void *s) { (void)s; return n_queues; }
static BloodIParamValueQueue *BLOOD_VST3_API queue_at(void *s, int32_t i) {
    (void)s;
    assert(i >= 0 && i < n_queues);
    return &queues[reversed ? n_queues - 1 - i : i].iface;
}
static int32_t BLOOD_VST3_API note_count(void *s) { (void)s; return n_notes; }
static blood_tresult BLOOD_VST3_API note_at(void *s, int32_t i, BloodVst3Event *e) {
    (void)s;
    assert(i >= 0 && i < n_notes);
    *e = notes[i];
    return BLOOD_K_OK;
}
static const BloodIParamValueQueueVtbl queue_vtbl = {
    .getParameterId = q_id, .getPointCount = q_count, .getPoint = q_point};
static const BloodIParameterChangesVtbl changes_vtbl = {.getParameterCount = queue_count,
                                                        .getParameterData = queue_at};
static const BloodIEventListVtbl notes_vtbl = {.getEventCount = note_count, .getEvent = note_at};

static void translate(IEditController *ctrl) {
    n_notes = n_queues = 0;
    for (int i = 0; i < block.count; i++) {
        BloodEventV1 ev = block.events[i];
        if (ev.kind == BLOOD_EVT_PARAM_VALUE) {
            int k = 0;
            while (k < n_queues && queues[k].id != ev.target_id)
                k++;
            assert(k < 2);
            if (k == n_queues) {
                queues[k].iface.vtbl = &queue_vtbl;
                queues[k].id = ev.target_id;
                queues[k].count = 0;
                n_queues++;
            }
            Queue *q = &queues[k];
            int idx = q->count++;
            q->offsets[idx] = ev.sample_offset;
            q->values[idx] = ctrl->v->plainParamToNormalized(ctrl, q->id, ev.value);
        } else {
            BloodVst3Event *e = &notes[n_notes++];
            *e = (BloodVst3Event){.sampleOffset = ev.sample_offset};
            if (ev.kind == BLOOD_EVT_NOTE_ON) {
                e->type = BLOOD_VST3_EVT_NOTE_ON;
                e->noteOn.pitch = ev.key;
                e->noteOn.velocity = ev.value;
                e->noteOn.noteId = -1;
            } else {
                e->type = BLOOD_VST3_EVT_NOTE_OFF;
                e->noteOff.pitch = ev.key;
                e->noteOff.velocity = ev.value;
                e->noteOff.noteId = -1;
            }
        }
    }
}

void render_vst3(const char *path, int reverse) {
    reversed = reverse;
    IPluginFactory *fac = open_factory(path);
    BloodPClassInfo info = {0};
    assert(fac && fac->v->getClassInfo(fac, 0, &info) == BLOOD_K_OK);
    IComponent *comp = NULL;
    assert(fac->v->createInstance(fac, (const char *)info.cid, (const char *)kIComponentIID,
                                  (void **)&comp) == BLOOD_K_OK &&
           comp);
    assert(comp->v->initialize(comp, &g_host_context) == BLOOD_K_OK);
    IAudioProcessor *proc = NULL;
    IEditController *ctrl = NULL;
    assert(comp->v->base.queryInterface(comp, kIAudioProcessorIID, (void **)&proc) == BLOOD_K_OK && proc);
    assert(comp->v->base.queryInterface(comp, kIEditControllerIID, (void **)&ctrl) == BLOOD_K_OK && ctrl);
    if (block.inputs)
        comp->v->activateBus(comp, 0, 0, 0, 1);
    comp->v->activateBus(comp, 0, 1, 0, 1);
    if (!block.inputs)
        comp->v->activateBus(comp, 1, 0, 0, 1);
    BloodProcessSetup setup = {0, 0, CAP, 48000.0};
    assert(proc->v->setupProcessing(proc, &setup) == BLOOD_K_OK);
    assert(comp->v->setActive(comp, 1) == BLOOD_K_OK);
    proc->v->setProcessing(proc, 1);
    float *in[] = {block.in[0], block.in[1]}, *out[] = {block.out[0], block.out[1]};
    BloodAudioBusBuffers src = {.numChannels = 2, .channelBuffers32 = in},
                         dst = {.numChannels = 2, .channelBuffers32 = out};
    BloodIParameterChanges changes = {&changes_vtbl};
    BloodIEventList eventList = {&notes_vtbl};
    while (next_block()) {
        translate(ctrl);
        BloodProcessData data = {.numSamples = block.frames,
                                 .numInputs = block.inputs,
                                 .numOutputs = 1,
                                 .inputs = block.inputs ? &src : NULL,
                                 .outputs = &dst,
                                 .inputParameterChanges = &changes,
                                 .inputEvents = &eventList};
        assert(proc->v->process(proc, &data) == BLOOD_K_OK);
        save_block();
    }
    proc->v->setProcessing(proc, 0);
    comp->v->setActive(comp, 0);
    ctrl->v->base.release(ctrl);
    proc->v->base.release(proc);
    comp->v->terminate(comp);
    comp->v->base.release(comp);
    fac->v->base.release(fac);
}
