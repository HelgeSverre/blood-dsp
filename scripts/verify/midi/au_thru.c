/*
 * au_thru — a minimal Audio Unit v2 host (macOS) that checks MIDI thru of a MIDI effect: what goes
 * in through MusicDeviceMIDIEvent and MusicDeviceSysEx must come out of the unit's MIDI output
 * callback (kAudioUnitProperty_MIDIOutputCallback) unchanged, in order, at the same sample offsets.
 *
 *   au_thru <component binary> --subtype Blwk --manufacturer BlDs [--type aumi] [--factory NAME] [--midi2]
 *
 * --midi2 (direct adapter only) makes the unit declare the MIDI 2.0 protocol, as units that are
 * not note effects do, and checks that MIDI 2.0 packets come out as the MIDI 1.0 they stand for.
 *
 * The component binary is the file inside the bundle (X.component/Contents/MacOS/X). It is loaded
 * and registered for this process only (AudioComponentRegister), so nothing is installed.
 *
 * Build: clang -std=c11 -O2 -Wall -Wextra -Werror scripts/verify/midi/au_thru.c \
 *          -o au_thru -framework AudioToolbox -framework CoreMIDI -framework CoreFoundation
 */

#include <AudioToolbox/AudioToolbox.h>
#include <CoreFoundation/CoreFoundation.h>
#include <CoreMIDI/CoreMIDI.h>
#include <dlfcn.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define BLOCK 256u
#define MAX_MSGS 4096u
#define MAX_BYTES 64u

typedef struct {
    uint32_t offset;
    uint32_t len;
    uint8_t  bytes[MAX_BYTES];
} Msg;

static int g_fail = 0;
static Msg g_got[MAX_MSGS];
static uint32_t g_got_n = 0u;
static uint32_t g_callbacks = 0u;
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

/* Bytes of the MIDI 1.0 message that starts with this status byte. */
static uint32_t msg_len(const uint8_t *p, uint32_t left) {
    uint8_t st = p[0];
    if (st == 0xF0u) {
        uint32_t n = 1u;
        while (n < left && p[n] != 0xF7u) n++;
        return n < left ? n + 1u : left;
    }
    if (st >= 0xF8u || st == 0xF6u) return 1u;
    if (st == 0xF1u || st == 0xF3u) return 2u;
    if (st == 0xF2u) return 3u;
    if ((st & 0xF0u) == 0xC0u || (st & 0xF0u) == 0xD0u) return 2u;
    return 3u;
}

/* A packet may hold several messages with the same time stamp: take them apart. */
static OSStatus midi_out(void *ref, const AudioTimeStamp *ts, UInt32 index, const struct MIDIPacketList *list) {
    (void)ref;
    (void)ts;
    (void)index;
    g_callbacks++;
    const MIDIPacket *pk = &list->packet[0];
    for (UInt32 i = 0u; i < list->numPackets; ++i) {
        uint32_t at = 0u;
        while (at < pk->length) {
            uint32_t len = msg_len(pk->data + at, pk->length - at);
            if (len > pk->length - at) len = pk->length - at;
            if (g_got_n < MAX_MSGS) {
                Msg *m = &g_got[g_got_n++];
                m->offset = (uint32_t)pk->timeStamp;
                m->len = len;
                memcpy(m->bytes, pk->data + at, len < MAX_BYTES ? len : MAX_BYTES);
            }
            at += len;
        }
        pk = MIDIPacketNext(pk);
    }
    return noErr;
}

static OSStatus render_block(AudioUnit au, UInt32 channels) {
    struct { AudioBufferList list; AudioBuffer second; } abl;
    abl.list.mNumberBuffers = channels > 2u ? 2u : channels;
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

static bool same(const Msg *sent, uint32_t n) {
    if (g_got_n != n) {
        printf("      %u sent, %u received:", (unsigned)n, (unsigned)g_got_n);
        for (uint32_t i = 0u; i < g_got_n && i < 12u; ++i) {
            printf("  @%u", (unsigned)g_got[i].offset);
            for (uint32_t k = 0u; k < g_got[i].len && k < 4u; ++k) printf(" %02X", g_got[i].bytes[k]);
        }
        printf("\n");
        return false;
    }
    for (uint32_t i = 0u; i < n; ++i) {
        if (g_got[i].offset != sent[i].offset || g_got[i].len != sent[i].len
            || memcmp(g_got[i].bytes, sent[i].bytes, sent[i].len) != 0) {
            printf("      differs at %u: sent @%u", (unsigned)i, (unsigned)sent[i].offset);
            for (uint32_t k = 0u; k < sent[i].len; ++k) printf(" %02X", sent[i].bytes[k]);
            printf("  got @%u", (unsigned)g_got[i].offset);
            for (uint32_t k = 0u; k < g_got[i].len && k < MAX_BYTES; ++k) printf(" %02X", g_got[i].bytes[k]);
            printf("\n");
            return false;
        }
    }
    return true;
}

int main(int argc, char **argv) {
    const char *path = NULL, *type = "aumi", *subtype = NULL, *manu = NULL, *factory = "BloodDirectAuv2Factory";
    bool midi2 = false;
    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--midi2") == 0) midi2 = true;
        else if (strcmp(argv[i], "--type") == 0 && i + 1 < argc) type = argv[++i];
        else if (strcmp(argv[i], "--subtype") == 0 && i + 1 < argc) subtype = argv[++i];
        else if (strcmp(argv[i], "--manufacturer") == 0 && i + 1 < argc) manu = argv[++i];
        else if (strcmp(argv[i], "--factory") == 0 && i + 1 < argc) factory = argv[++i];
        else path = argv[i];
    }
    if (!path || !subtype || !manu || strlen(type) != 4u || strlen(subtype) != 4u || strlen(manu) != 4u) {
        fprintf(stderr, "usage: au_thru <component binary> --subtype XXXX --manufacturer XXXX [--type aumi] [--factory NAME]\n");
        return 1;
    }
    if (midi2) setenv("BLOOD_AU_MIDI_PROTOCOL", "2", 1);
    void *lib = dlopen(path, RTLD_NOW | RTLD_LOCAL);
    if (!lib) { fprintf(stderr, "dlopen failed: %s\n", dlerror()); return 1; }
    AudioComponentFactoryFunction fn = (AudioComponentFactoryFunction)dlsym(lib, factory);
    if (!fn) { fprintf(stderr, "factory function %s not found\n", factory); return 1; }

    AudioComponentDescription desc;
    memset(&desc, 0, sizeof(desc));
    desc.componentType = fourcc(type);
    desc.componentSubType = fourcc(subtype);
    desc.componentManufacturer = fourcc(manu);
    AudioComponent comp = AudioComponentRegister(&desc, CFSTR("Blood DSP: MIDI thru check"), 0x00010000u, fn);
    check(comp != NULL, "component registered for this process");
    AudioUnit au = NULL;
    check(comp && AudioComponentInstanceNew(comp, &au) == noErr && au, "instance created");
    if (!au) return 1;

    /* The MIDI output: one named output, and a callback the host sets. */
    CFArrayRef names = NULL;
    UInt32 size = sizeof(names);
    OSStatus st = AudioUnitGetProperty(au, kAudioUnitProperty_MIDIOutputCallbackInfo, kAudioUnitScope_Global, 0u, &names, &size);
    check(st == noErr && names && CFArrayGetCount(names) == 1, "one MIDI output is announced (MIDIOutputCallbackInfo)");
    if (names) CFRelease(names);
    AUMIDIOutputCallbackStruct cb = { midi_out, NULL };
    st = AudioUnitSetProperty(au, kAudioUnitProperty_MIDIOutputCallback, kAudioUnitScope_Global, 0u, &cb, sizeof(cb));
    check(st == noErr, "the MIDI output callback is accepted");

    UInt32 out_elems = 0u;
    size = sizeof(out_elems);
    (void)AudioUnitGetProperty(au, kAudioUnitProperty_ElementCount, kAudioUnitScope_Output, 0u, &out_elems, &size);
    UInt32 channels = 0u;
    if (out_elems > 0u) {
        AudioStreamBasicDescription fmt;
        size = sizeof(fmt);
        if (AudioUnitGetProperty(au, kAudioUnitProperty_StreamFormat, kAudioUnitScope_Output, 0u, &fmt, &size) == noErr) {
            channels = fmt.mChannelsPerFrame;
        }
    }
    printf("      output elements %u, channels %u\n", (unsigned)out_elems, (unsigned)channels);
    UInt32 max_frames = BLOCK;
    (void)AudioUnitSetProperty(au, kAudioUnitProperty_MaximumFramesPerSlice, kAudioUnitScope_Global, 0u, &max_frames, sizeof(max_frames));
    check(AudioUnitInitialize(au) == noErr, "initialize");
    check(render_block(au, channels) == noErr, "render an empty block");
    check(g_got_n == 0u, "an empty block sends nothing");

    Msg sent[16];
    uint32_t n = 0u;
    if (!midi2) {
    /* One block of mixed traffic. */
    static const uint8_t sysex[] = { 0xF0, 0x41, 0x10, 0x42, 0x12, 0x40, 0x00, 0x7F, 0x00, 0x41, 0xF7 };
#define SHORT(off, a, b, c, l) do { sent[n].offset = (off); sent[n].len = (l); sent[n].bytes[0] = (a); sent[n].bytes[1] = (b); sent[n].bytes[2] = (c); n++; } while (0)
    SHORT(0u, 0xB0, 0x65, 0x00, 3u);
    SHORT(0u, 0xB0, 0x64, 0x00, 3u);
    SHORT(0u, 0xB0, 0x06, 0x0C, 3u);
    SHORT(3u, 0x90, 0x3C, 0x60, 3u);
    SHORT(7u, 0xB2, 0x4A, 0x5B, 3u);
    SHORT(7u, 0xE3, 0x6C, 0x53, 3u);
    SHORT(20u, 0xD4, 0x4D, 0x00, 2u);
    SHORT(31u, 0xC5, 0x0B, 0x00, 2u);
    SHORT(64u, 0xA0, 0x3C, 0x22, 3u);
    SHORT(90u, 0xF8, 0x00, 0x00, 1u);
    SHORT(91u, 0xFA, 0x00, 0x00, 1u);
    SHORT(92u, 0xF2, 0x10, 0x02, 3u);
    SHORT(200u, 0x80, 0x3C, 0x40, 3u);
    uint32_t short_n = n;
    for (uint32_t i = 0u; i < short_n; ++i) {
        st = MusicDeviceMIDIEvent(au, sent[i].bytes[0], sent[i].bytes[1], sent[i].bytes[2], sent[i].offset);
        if (st != noErr) { printf("      MusicDeviceMIDIEvent %02X failed: %d\n", sent[i].bytes[0], (int)st); g_fail++; }
    }
    g_got_n = 0u;
    check(render_block(au, channels) == noErr, "render the block");
    check(g_got_n == short_n, "thirteen short messages in, thirteen out");
    check(same(sent, short_n), "controllers, bend, pressure, program, poly pressure, clock, start, song position and notes come back unchanged, in order, at the same offsets");

    /* SysEx has no offset in this API: it lands at the start of the next block. */
    st = MusicDeviceSysEx(au, sysex, (UInt32)sizeof(sysex));
    check(st == noErr, "MusicDeviceSysEx accepted");
    g_got_n = 0u;
    check(render_block(au, channels) == noErr, "render the SysEx block");
    check(g_got_n == 1u && g_got[0].len == sizeof(sysex) && memcmp(g_got[0].bytes, sysex, sizeof(sysex)) == 0,
          "SysEx passes byte for byte");

    /* A dense block. */
    static Msg dense[200];
    for (uint32_t i = 0u; i < 200u; ++i) {
        dense[i].offset = i * BLOCK / 200u;
        dense[i].len = 3u;
        dense[i].bytes[0] = (uint8_t)(0xB0u | (i & 15u));
        dense[i].bytes[1] = (uint8_t)(1u + i % 100u);
        dense[i].bytes[2] = (uint8_t)(i & 127u);
        (void)MusicDeviceMIDIEvent(au, dense[i].bytes[0], dense[i].bytes[1], dense[i].bytes[2], dense[i].offset);
    }
    g_got_n = 0u;
    check(render_block(au, channels) == noErr, "render a dense block");
    check(same(dense, 200u), "200 controller messages in one block come back unchanged and in order");
    }

    /* MIDI 2.0 packets (what a host sends a unit that declares the 2.0 protocol): the direct
     * adapter turns everything MIDI 1.0 can say into MIDI 1.0. Two messages share one packet. */
    if (midi2) {
        Byte storage[512];
        MIDIEventList *list = (MIDIEventList *)(void *)storage;
        MIDIEventPacket *pk = MIDIEventListInit(list, kMIDIProtocol_2_0);
        const UInt32 pair[4] = { 0x40B24A00u, 0xB6000000u, 0x40E30000u, 0xA7B00000u }; /* B2 4A 5B, E3 6C 53 */
        const UInt32 press[2] = { 0x40D40000u, 0x9A000000u };  /* D4 4D */
        const UInt32 prog[2] = { 0x40C50001u, 0x0B000102u };   /* bank 1/2, program 11 */
        const UInt32 poly[2] = { 0x40A03C00u, 0x44000000u };   /* A0 3C 22 */
        const UInt32 rpn[2] = { 0x40200006u, 0x02000000u };    /* RPN 0/6 = 1/0 */
        const UInt32 note[2] = { 0x40903C00u, 0xC0000000u };   /* note on, velocity 0.75 */
        pk = MIDIEventListAdd(list, sizeof(storage), pk, 0u, 4u, pair);
        pk = MIDIEventListAdd(list, sizeof(storage), pk, 0u, 2u, press);
        pk = MIDIEventListAdd(list, sizeof(storage), pk, 0u, 2u, prog);
        pk = MIDIEventListAdd(list, sizeof(storage), pk, 0u, 2u, poly);
        pk = MIDIEventListAdd(list, sizeof(storage), pk, 0u, 2u, rpn);
        pk = MIDIEventListAdd(list, sizeof(storage), pk, 0u, 2u, note);
        check(pk != NULL && MusicDeviceMIDIEventList(au, 9u, list) == noErr, "a MIDI 2.0 event list is accepted");
        Msg want[16];
        n = 0u;
#define WANT(a, b, c, l) do { want[n].offset = 9u; want[n].len = (l); want[n].bytes[0] = (a); want[n].bytes[1] = (b); want[n].bytes[2] = (c); n++; } while (0)
        WANT(0xB2, 0x4A, 0x5B, 3u);
        WANT(0xE3, 0x6C, 0x53, 3u);
        WANT(0xD4, 0x4D, 0x00, 2u);
        WANT(0xB5, 0x00, 0x01, 3u);
        WANT(0xB5, 0x20, 0x02, 3u);
        WANT(0xC5, 0x0B, 0x00, 2u);
        WANT(0xA0, 0x3C, 0x22, 3u);
        WANT(0xB0, 0x65, 0x00, 3u);
        WANT(0xB0, 0x64, 0x06, 3u);
        WANT(0xB0, 0x06, 0x01, 3u);
        WANT(0xB0, 0x26, 0x00, 3u);
        WANT(0x90, 0x3C, 0x5F, 3u);
        (void)sent;
        g_got_n = 0u;
        check(render_block(au, channels) == noErr, "render the MIDI 2.0 block");
        check(same(want, n), "MIDI 2.0 controller, bend, pressure, program with bank, poly pressure, RPN and note arrive as MIDI 1.0");
    }

    g_got_n = 0u;
    check(render_block(au, channels) == noErr && g_got_n == 0u, "nothing is repeated in the next block");
    printf("      MIDI output callbacks: %u\n", (unsigned)g_callbacks);

    AudioUnitUninitialize(au);
    AudioComponentInstanceDispose(au);
    printf(g_fail == 0 ? "au_thru: all checks passed\n" : "au_thru: FAILED\n");
    return g_fail == 0 ? 0 : 1;
}
