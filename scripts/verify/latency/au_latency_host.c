/*
 * au_latency_host — a minimal Audio Unit v2 host (macOS) that checks the property-changed
 * notification for kAudioUnitProperty_Latency or kAudioUnitProperty_TailTime.
 *
 *   au_latency_host <component binary> --type aufx --subtype Trnq --manufacturer BlDs \
 *       --param ID --value V [--back V0] [--expect latency|tail] [--factory NAME]
 *
 * The component binary is the file inside the bundle (X.component/Contents/MacOS/X). It is loaded
 * and registered for this process only (AudioComponentRegister), so nothing is installed.
 *
 * Steps: open and initialize the unit, add property listeners, render silence for a while (no
 * notification may arrive), set the parameter, keep rendering with the main run loop running, and
 * expect exactly one notification, on the main thread, after which the property reads a new value.
 *
 * Build: clang -std=c11 -O2 -Wall -Wextra -Werror scripts/verify/latency/au_latency_host.c \
 *          -o au_latency_host -framework AudioToolbox -framework CoreFoundation
 */

#include <AudioToolbox/AudioToolbox.h>
#include <CoreFoundation/CoreFoundation.h>
#include <dlfcn.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define BLOCK 256u

static int g_fail = 0;
static int g_latency_notes = 0, g_tail_notes = 0, g_off_main = 0;
static float g_silence[2][BLOCK];
static float g_outbuf[2][BLOCK];
static Float64 g_sample_time = 0.0;

static void check(bool ok, const char *what) {
    printf("%s  %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) g_fail++;
}

static UInt32 fourcc(const char *s) {
    return ((UInt32)(unsigned char)s[0] << 24) | ((UInt32)(unsigned char)s[1] << 16)
         | ((UInt32)(unsigned char)s[2] << 8) | (UInt32)(unsigned char)s[3];
}

static void on_property(void *ref, AudioUnit unit, AudioUnitPropertyID id, AudioUnitScope scope, AudioUnitElement elem) {
    (void)ref;
    (void)unit;
    (void)scope;
    (void)elem;
    if (id == kAudioUnitProperty_Latency) g_latency_notes++;
    if (id == kAudioUnitProperty_TailTime) g_tail_notes++;
    if (!pthread_main_np()) g_off_main++;
}

static OSStatus input_cb(void *ref, AudioUnitRenderActionFlags *flags, const AudioTimeStamp *ts, UInt32 bus,
                         UInt32 frames, AudioBufferList *io) {
    (void)ref;
    (void)flags;
    (void)ts;
    (void)bus;
    for (UInt32 b = 0u; b < io->mNumberBuffers; ++b) {
        if (!io->mBuffers[b].mData) io->mBuffers[b].mData = g_silence[b < 2u ? b : 1u];
        else memset(io->mBuffers[b].mData, 0, frames * sizeof(float));
        io->mBuffers[b].mDataByteSize = frames * (UInt32)sizeof(float);
    }
    return noErr;
}

static OSStatus render_block(AudioUnit au) {
    struct { AudioBufferList list; AudioBuffer second; } abl;
    abl.list.mNumberBuffers = 2u;
    for (UInt32 c = 0u; c < 2u; ++c) {
        abl.list.mBuffers[c].mNumberChannels = 1u;
        abl.list.mBuffers[c].mDataByteSize = BLOCK * (UInt32)sizeof(float);
        abl.list.mBuffers[c].mData = g_outbuf[c];
    }
    AudioTimeStamp ts;
    memset(&ts, 0, sizeof(ts));
    ts.mFlags = kAudioTimeStampSampleTimeValid;
    ts.mSampleTime = g_sample_time;
    AudioUnitRenderActionFlags flags = 0;
    OSStatus st = AudioUnitRender(au, &flags, &ts, 0u, BLOCK, &abl.list);
    g_sample_time += BLOCK;
    return st;
}

/* Renders `blocks` blocks while the main run loop runs for about `seconds`. */
static OSStatus render_and_pump(AudioUnit au, unsigned blocks, double seconds) {
    OSStatus st = noErr;
    unsigned slices = 20u;
    for (unsigned s = 0u; s < slices; ++s) {
        for (unsigned i = 0u; i < blocks / slices + 1u; ++i) {
            OSStatus r = render_block(au);
            if (r != noErr) st = r;
        }
        CFRunLoopRunInMode(kCFRunLoopDefaultMode, seconds / slices, false);
    }
    return st;
}

static double read_seconds(AudioUnit au, AudioUnitPropertyID id) {
    Float64 v = -1.0;
    UInt32 size = sizeof(v);
    if (AudioUnitGetProperty(au, id, kAudioUnitScope_Global, 0u, &v, &size) != noErr) return -1.0;
    return v;
}

int main(int argc, char **argv) {
    const char *path = NULL, *type = "aufx", *subtype = NULL, *manu = NULL;
    const char *factory = "BloodDirectAuv2Factory", *expect = "latency";
    AudioUnitParameterID param = 0u;
    double value = 0.0, back = 0.0;
    bool have_param = false, have_back = false;
    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--type") == 0 && i + 1 < argc) type = argv[++i];
        else if (strcmp(argv[i], "--subtype") == 0 && i + 1 < argc) subtype = argv[++i];
        else if (strcmp(argv[i], "--manufacturer") == 0 && i + 1 < argc) manu = argv[++i];
        else if (strcmp(argv[i], "--factory") == 0 && i + 1 < argc) factory = argv[++i];
        else if (strcmp(argv[i], "--expect") == 0 && i + 1 < argc) expect = argv[++i];
        else if (strcmp(argv[i], "--param") == 0 && i + 1 < argc) { param = (AudioUnitParameterID)strtoul(argv[++i], NULL, 0); have_param = true; }
        else if (strcmp(argv[i], "--value") == 0 && i + 1 < argc) value = atof(argv[++i]);
        else if (strcmp(argv[i], "--back") == 0 && i + 1 < argc) { back = atof(argv[++i]); have_back = true; }
        else path = argv[i];
    }
    if (!path || !subtype || !manu || !have_param || strlen(type) != 4u || strlen(subtype) != 4u || strlen(manu) != 4u) {
        fprintf(stderr, "usage: au_latency_host <component binary> --type aufx --subtype XXXX --manufacturer XXXX "
                        "--param ID --value V [--back V0] [--expect latency|tail] [--factory NAME]\n");
        return 1;
    }
    bool want_tail = strcmp(expect, "tail") == 0;
    AudioUnitPropertyID prop = want_tail ? kAudioUnitProperty_TailTime : kAudioUnitProperty_Latency;
    int *notes = want_tail ? &g_tail_notes : &g_latency_notes;

    void *lib = dlopen(path, RTLD_NOW | RTLD_LOCAL);
    if (!lib) { fprintf(stderr, "dlopen failed: %s\n", dlerror()); return 1; }
    AudioComponentFactoryFunction fn = (AudioComponentFactoryFunction)dlsym(lib, factory);
    if (!fn) { fprintf(stderr, "factory function %s not found\n", factory); return 1; }

    AudioComponentDescription desc;
    memset(&desc, 0, sizeof(desc));
    desc.componentType = fourcc(type);
    desc.componentSubType = fourcc(subtype);
    desc.componentManufacturer = fourcc(manu);
    AudioComponent comp = AudioComponentRegister(&desc, CFSTR("Blood DSP: latency check"), 0x10000u, fn);
    AudioUnit au = NULL;
    if (!comp || AudioComponentInstanceNew(comp, &au) != noErr || !au) { fprintf(stderr, "could not open the unit\n"); return 1; }

    AURenderCallbackStruct cb = { input_cb, NULL };
    AudioUnitSetProperty(au, kAudioUnitProperty_SetRenderCallback, kAudioUnitScope_Input, 0u, &cb, sizeof(cb));
    UInt32 max_frames = BLOCK;
    AudioUnitSetProperty(au, kAudioUnitProperty_MaximumFramesPerSlice, kAudioUnitScope_Global, 0u, &max_frames, sizeof(max_frames));
    check(AudioUnitInitialize(au) == noErr, "unit initializes");
    check(AudioUnitAddPropertyListener(au, kAudioUnitProperty_Latency, on_property, NULL) == noErr
          && AudioUnitAddPropertyListener(au, kAudioUnitProperty_TailTime, on_property, NULL) == noErr,
          "property listeners added");

    AudioStreamBasicDescription fmt;
    UInt32 fsz = sizeof(fmt);
    double sr = 44100.0;
    if (AudioUnitGetProperty(au, kAudioUnitProperty_StreamFormat, kAudioUnitScope_Output, 0u, &fmt, &fsz) == noErr) sr = fmt.mSampleRate;

    check(render_and_pump(au, 200u, 0.6) == noErr, "renders silence");
    double before = read_seconds(au, prop);
    /* The first read tells the unit what the host knows; from here on only changes count. */
    g_latency_notes = 0;
    g_tail_notes = 0;
    render_and_pump(au, 200u, 0.6);
    check(g_latency_notes == 0 && g_tail_notes == 0, "idle: no property notification");

    double targets[2] = { value, back };
    int rounds = have_back ? 2 : 1;
    for (int r = 0; r < rounds; ++r) {
        char msg[160];
        int had = *notes;
        double was = read_seconds(au, prop);
        check(AudioUnitSetParameter(au, param, kAudioUnitScope_Global, 0u, (AudioUnitParameterValue)targets[r], 0u) == noErr,
              "parameter set");
        render_and_pump(au, 200u, 0.8);
        double now = read_seconds(au, prop);
        printf("      param %u = %g: %s %.0f -> %.0f samples (%.6f s), notifications x%d\n", (unsigned)param, targets[r],
               want_tail ? "tail" : "latency", was * sr, now * sr, now, *notes - had);
        check(now != was, "the property value changed");
        snprintf(msg, sizeof(msg), "exactly one %s notification", want_tail ? "TailTime" : "Latency");
        check(*notes - had == 1, msg);
        render_and_pump(au, 200u, 0.6);
        check(*notes - had == 1, "no repeated notification for the same value");
    }
    (void)before;
    check(g_off_main == 0, "every notification arrived on the main thread");
    if (!want_tail) check(g_tail_notes == 0, "no TailTime notification for a latency change");

    AudioUnitUninitialize(au);
    AudioComponentInstanceDispose(au);
    CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.3, false); /* lets the unit free its timer */
    printf("%s\n", g_fail == 0 ? "OK" : "FAILED");
    return g_fail == 0 ? 0 : 1;
}
