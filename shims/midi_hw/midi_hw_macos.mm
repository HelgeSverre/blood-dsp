/*
 * Blood DSP — macOS CoreMIDI 1.0 / UMP Hardware Transport Shim (`shims/midi_hw/midi_hw_macos.mm`)
 *
 * Deployment floor: macOS 14.4+ (guarantees CoreMIDI UMP `MIDIInputPortCreateWithProtocol`
 * and `MIDISendEventList` availability). Called strictly off the real-time audio thread!
 */

#include "blood_midi_hw.h"

#include <CoreFoundation/CoreFoundation.h>
#include <CoreMIDI/CoreMIDI.h>
#include <mach/mach_time.h>
#include <stdlib.h>
#include <string.h>

struct BloodMidiHwHandle {
    MIDIClientRef client;
    MIDIPortRef out_port;
    MIDIPortRef in_port;
    BloodMidiHwRxCallback rx_cb;
    void *rx_ctx;
    mach_timebase_info_data_t tb;
};

static uint64_t host_time_to_ns(uint64_t host_t, mach_timebase_info_data_t tb) {
    if (tb.denom == 0) return host_t;
    return (host_t / tb.denom) * tb.numer + ((host_t % tb.denom) * tb.numer) / tb.denom;
}

static uint64_t ns_to_host_time(uint64_t ns, mach_timebase_info_data_t tb) {
    if (tb.numer == 0) return ns;
    return (ns / tb.numer) * tb.denom + ((ns % tb.numer) * tb.denom) / tb.numer;
}

uint64_t blood_midi_hw_now_ns(void) {
    mach_timebase_info_data_t tb = {0, 0};
    mach_timebase_info(&tb);
    return host_time_to_ns(mach_absolute_time(), tb);
}

static uint64_t endpoint_uid(MIDIEndpointRef ep) {
    SInt32 uid = 0;
    if (MIDIObjectGetIntegerProperty(ep, kMIDIPropertyUniqueID, &uid) == noErr) {
        return (uint64_t)(uint32_t)uid;
    }
    return (uint64_t)(uintptr_t)ep;
}

static void copy_cf_name(MIDIObjectRef obj, char *dst, size_t cap) {
    CFStringRef s = NULL;
    if (MIDIObjectGetStringProperty(obj, kMIDIPropertyDisplayName, &s) == noErr && s) {
        CFStringGetCString(s, dst, (CFIndex)cap, kCFStringEncodingUTF8);
        CFRelease(s);
    } else if (cap > 0) {
        dst[0] = '\0';
    }
}

BloodMidiHwHandle *blood_midi_hw_open(const char *client_name, BloodMidiHwRxCallback rx_cb, void *rx_ctx) {
    BloodMidiHwHandle *h = (BloodMidiHwHandle *)calloc(1, sizeof(BloodMidiHwHandle));
    if (!h) return NULL;
    mach_timebase_info(&h->tb);
    h->rx_cb = rx_cb;
    h->rx_ctx = rx_ctx;

    CFStringRef cname = CFStringCreateWithCString(
        kCFAllocatorDefault, client_name ? client_name : "BloodDSP", kCFStringEncodingUTF8);
    OSStatus st = MIDIClientCreateWithBlock(cname, &h->client, ^(const MIDINotification * /*n*/) {});
    CFRelease(cname);
    if (st != noErr) {
        free(h);
        return NULL;
    }

    CFStringRef out_name = CFSTR("BloodDSP Out");
    if (MIDIOutputPortCreate(h->client, out_name, &h->out_port) != noErr) {
        MIDIClientDispose(h->client);
        free(h);
        return NULL;
    }

    CFStringRef in_name = CFSTR("BloodDSP In");
    MIDIInputPortCreateWithProtocol(
        h->client,
        in_name,
        kMIDIProtocol_1_0,
        &h->in_port,
        ^(const MIDIEventList *evtlist, void *srcConnRefCon) {
            if (!h->rx_cb || !evtlist) return;
            uint64_t src_id = (uint64_t)(uintptr_t)srcConnRefCon;
            const MIDIEventPacket *pkt = &evtlist->packet[0];
            for (UInt32 i = 0; i < evtlist->numPackets; ++i) {
                uint64_t ts_ns = host_time_to_ns(pkt->timeStamp, h->tb);
                /* Forward raw UMP 32-bit words as bytes to Blood's UmpDecoder / SysEx7 framer */
                if (pkt->wordCount > 0) {
                    h->rx_cb(h->rx_ctx, src_id, (const uint8_t *)pkt->words, pkt->wordCount * 4u, ts_ns);
                }
                pkt = MIDIEventPacketNext(pkt);
            }
        });
    return h;
}

void blood_midi_hw_close(BloodMidiHwHandle *h) {
    if (!h) return;
    if (h->in_port) MIDIPortDispose(h->in_port);
    if (h->out_port) MIDIPortDispose(h->out_port);
    if (h->client) MIDIClientDispose(h->client);
    free(h);
}

uint32_t blood_midi_hw_list_ports(BloodMidiHwHandle *h, BloodMidiHwPortInfo *out_ports, uint32_t max_ports) {
    (void)h;
    uint32_t count = 0;
    ItemCount n_dst = MIDIGetNumberOfDestinations();
    for (ItemCount i = 0; i < n_dst && count < max_ports; ++i) {
        MIDIEndpointRef ep = MIDIGetDestination(i);
        if (!ep) continue;
        memset(&out_ports[count], 0, sizeof(BloodMidiHwPortInfo));
        out_ports[count].endpoint_id = endpoint_uid(ep);
        copy_cf_name(ep, out_ports[count].name, sizeof(out_ports[count].name));
        out_ports[count].is_input = 0;
        out_ports[count].supports_ump = 1;
        count++;
    }
    ItemCount n_src = MIDIGetNumberOfSources();
    for (ItemCount i = 0; i < n_src && count < max_ports; ++i) {
        MIDIEndpointRef ep = MIDIGetSource(i);
        if (!ep) continue;
        memset(&out_ports[count], 0, sizeof(BloodMidiHwPortInfo));
        out_ports[count].endpoint_id = endpoint_uid(ep);
        copy_cf_name(ep, out_ports[count].name, sizeof(out_ports[count].name));
        out_ports[count].is_input = 1;
        out_ports[count].supports_ump = 1;
        count++;
    }
    return count;
}

int32_t blood_midi_hw_connect_input(BloodMidiHwHandle *h, uint64_t endpoint_id) {
    if (!h || !h->in_port) return -1;
    ItemCount n_src = MIDIGetNumberOfSources();
    for (ItemCount i = 0; i < n_src; ++i) {
        MIDIEndpointRef ep = MIDIGetSource(i);
        if (endpoint_uid(ep) == endpoint_id) {
            return MIDIPortConnectSource(h->in_port, ep, (void *)(uintptr_t)endpoint_id) == noErr ? 1 : -1;
        }
    }
    return -1;
}

static MIDIEndpointRef find_destination(uint64_t endpoint_id) {
    ItemCount n_dst = MIDIGetNumberOfDestinations();
    for (ItemCount i = 0; i < n_dst; ++i) {
        MIDIEndpointRef ep = MIDIGetDestination(i);
        if (endpoint_uid(ep) == endpoint_id) return ep;
    }
    return 0;
}

int32_t blood_midi_hw_send_bytes(
    BloodMidiHwHandle *h,
    uint64_t endpoint_id,
    const uint8_t *bytes,
    uint32_t len,
    uint64_t deadline_ns
) {
    if (!h || !h->out_port || !bytes || len == 0) return -1;
    MIDIEndpointRef dst = find_destination(endpoint_id);
    if (!dst) return -1;

    MIDITimeStamp ts = (deadline_ns > 0) ? ns_to_host_time(deadline_ns, h->tb) : 0;

    /* Encode short MIDI 1.0 channel/RT messages as UMP MT=0x2 / 0x1; SysEx as UMP MT=0x3 SysEx7 */
    uint8_t buf[2048];
    MIDIEventList *list = (MIDIEventList *)buf;
    MIDIEventPacket *pkt = MIDIEventListInit(list, kMIDIProtocol_1_0);
    if (!pkt) return -1;

    if (bytes[0] == 0xF0u && len >= 2u && bytes[len - 1u] == 0xF7u) {
        /* Strip F0/F7 and pack into 64-bit UMP SysEx7 packets (0..6 payload bytes each) */
        const uint8_t *pay = bytes + 1;
        uint32_t pay_len = len - 2u;
        uint32_t pos = 0;
        do {
            uint32_t chunk = (pay_len - pos > 6u) ? 6u : (pay_len - pos);
            uint8_t st = 0;
            if (pos == 0 && pos + chunk >= pay_len) st = 0;
            else if (pos == 0) st = 1;
            else if (pos + chunk >= pay_len) st = 3;
            else st = 2;
            uint8_t b[6] = {0, 0, 0, 0, 0, 0};
            for (uint32_t k = 0; k < chunk; ++k) b[k] = pay[pos + k] & 0x7Fu;
            UInt32 words[2];
            words[0] = (0x3u << 28) | ((uint32_t)st << 20) | (chunk << 16) | ((uint32_t)b[0] << 8) | b[1];
            words[1] = ((uint32_t)b[2] << 24) | ((uint32_t)b[3] << 16) | ((uint32_t)b[4] << 8) | b[5];
            pkt = MIDIEventListAdd(list, sizeof(buf), pkt, ts, 2, words);
            if (!pkt) return -1;
            pos += chunk;
        } while (pos < pay_len);
    } else if (len <= 3u) {
        uint8_t b0 = bytes[0];
        uint8_t b1 = (len > 1u) ? bytes[1] : 0u;
        uint8_t b2 = (len > 2u) ? bytes[2] : 0u;
        uint32_t mt = (b0 >= 0xF0u) ? 0x1u : 0x2u;
        UInt32 w = (mt << 28) | ((uint32_t)b0 << 16) | ((uint32_t)b1 << 8) | b2;
        pkt = MIDIEventListAdd(list, sizeof(buf), pkt, ts, 1, &w);
        if (!pkt) return -1;
    } else {
        return -1;
    }

    return MIDISendEventList(h->out_port, dst, list) == noErr ? 1 : -1;
}
