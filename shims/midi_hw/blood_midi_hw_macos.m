/*
 * Blood DSP — Real macOS CoreMIDI Bidirectional Hardware I/O & Native .syx Dialogs
 *
 * Compiles cleanly under `-fobjc-arc -O2 -Wall -Wextra -Werror`.
 */

#import "blood_midi_hw_macos.h"

#import <Cocoa/Cocoa.h>
#import <CoreFoundation/CoreFoundation.h>
#import <CoreMIDI/CoreMIDI.h>

#include <ctype.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define BLOOD_MIDI_HW_RX_RING_CAP      16u
#define BLOOD_MIDI_HW_RX_RING_MASK     (BLOOD_MIDI_HW_RX_RING_CAP - 1u)
#define BLOOD_MIDI_HW_RX_MIDI_CAP      256u
#define BLOOD_MIDI_HW_RX_MIDI_MASK     (BLOOD_MIDI_HW_RX_MIDI_CAP - 1u)
#define BLOOD_MIDI_HW_NAME_CAP         128u

typedef struct BloodMidiMacPort {
    MIDIEndpointRef dst;
    MIDIEndpointRef src;
    char            name[BLOOD_MIDI_HW_NAME_CAP];
    int             priority;
    bool            is_no_device;
} BloodMidiMacPort;

typedef struct BloodSysexRxMsg {
    uint32_t len;
    uint8_t  data[BLOOD_MIDI_HW_MAC_MAX_SYSEX];
} BloodSysexRxMsg;

typedef struct BloodMidiRxMsg {
    MIDIEndpointRef src;
    uint8_t         status;
    uint8_t         d1;
    uint8_t         d2;
} BloodMidiRxMsg;

typedef struct BloodSysexTxReq {
    MIDISysexSendRequest req;
    uint8_t             *buf;
} BloodSysexTxReq;

struct BloodMidiHwMac {
    MIDIClientRef   client;
    MIDIPortRef     out_port;
    MIDIPortRef     in_port;
    bool            midi_ok;

    atomic_bool     ports_dirty;
    BloodMidiMacPort ports[BLOOD_MIDI_HW_MAC_MAX_PORTS];
    uint32_t        port_count;

    MIDIEndpointRef connected_srcs[BLOOD_MIDI_HW_MAC_MAX_PORTS];
    uint32_t        connected_src_count;

    /* Mutex-protected multi-packet SysEx reassembler + RX ring buffer */
    pthread_mutex_t rx_lock;
    bool            asm_active;
    bool            asm_overflow;
    uint32_t        asm_len;
    uint8_t         asm_buf[BLOOD_MIDI_HW_MAC_MAX_SYSEX];

    uint32_t        rx_head;
    uint32_t        rx_tail;
    BloodSysexRxMsg rx_ring[BLOOD_MIDI_HW_RX_RING_CAP];

    /* Mutex-protected incoming channel MIDI 1.0 ring (Note On/Off, CC, PC, etc.) */
    uint32_t        rx_midi_head;
    uint32_t        rx_midi_tail;
    BloodMidiRxMsg  rx_midi_ring[BLOOD_MIDI_HW_RX_MIDI_CAP];
};

static bool str_contains_ci(const char *haystack, const char *needle) {
    if (!haystack || !needle || !needle[0]) return false;
    size_t nlen = strlen(needle);
    for (const char *p = haystack; *p; ++p) {
        size_t i = 0;
        while (i < nlen && p[i]
               && tolower((unsigned char)p[i]) == tolower((unsigned char)needle[i])) {
            ++i;
        }
        if (i == nlen) return true;
    }
    return false;
}

static int port_priority_for_name(const char *name) {
    if (str_contains_ci(name, "JT-4000M")) return 0;
    if (str_contains_ci(name, "JT-4000"))  return 1;
    if (str_contains_ci(name, "JT4000"))   return 2;
    return 10;
}

static void copy_endpoint_name(MIDIEndpointRef ep, char *dst, size_t cap) {
    if (!dst || cap == 0) return;
    dst[0] = '\0';
    CFStringRef s = NULL;
    if (MIDIObjectGetStringProperty(ep, kMIDIPropertyDisplayName, &s) == noErr && s) {
        CFStringGetCString(s, dst, (CFIndex)cap, kCFStringEncodingUTF8);
        CFRelease(s);
        if (dst[0] != '\0') return;
    }
    if (MIDIObjectGetStringProperty(ep, kMIDIPropertyName, &s) == noErr && s) {
        CFStringGetCString(s, dst, (CFIndex)cap, kCFStringEncodingUTF8);
        CFRelease(s);
        if (dst[0] != '\0') return;
    }
    snprintf(dst, cap, "MIDI PORT");
}

static MIDIEndpointRef find_matching_source(MIDIEndpointRef dst, const char *dst_name) {
    MIDIEntityRef dst_ent = 0;
    OSStatus ent_st = MIDIEndpointGetEntity(dst, &dst_ent);

    ItemCount n_src = MIDIGetNumberOfSources();
    /* First pass: exact same MIDIEntityRef */
    if (ent_st == noErr && dst_ent != 0) {
        for (ItemCount i = 0; i < n_src; ++i) {
            MIDIEndpointRef src = MIDIGetSource(i);
            if (!src) continue;
            MIDIEntityRef src_ent = 0;
            if (MIDIEndpointGetEntity(src, &src_ent) == noErr && src_ent == dst_ent) {
                return src;
            }
        }
    }
    /* Second pass: exact display name match */
    for (ItemCount i = 0; i < n_src; ++i) {
        MIDIEndpointRef src = MIDIGetSource(i);
        if (!src) continue;
        char sname[BLOOD_MIDI_HW_NAME_CAP];
        copy_endpoint_name(src, sname, sizeof(sname));
        if (strcmp(sname, dst_name) == 0) {
            return src;
        }
    }
    return 0;
}

static void blood_midi_notify_proc(const MIDINotification *msg, void *refCon) {
    BloodMidiHwMac *hw = (BloodMidiHwMac *)refCon;
    if (!hw || !msg) return;
    if (msg->messageID == kMIDIMsgSetupChanged
        || msg->messageID == kMIDIMsgObjectAdded
        || msg->messageID == kMIDIMsgObjectRemoved
        || msg->messageID == kMIDIMsgPropertyChanged) {
        atomic_store_explicit(&hw->ports_dirty, true, memory_order_release);
    }
}

static void rx_ring_push_locked(BloodMidiHwMac *hw, const uint8_t *data, uint32_t len) {
    if (!hw || !data || len == 0u || len > BLOOD_MIDI_HW_MAC_MAX_SYSEX) return;
    uint32_t next = (hw->rx_head + 1u) & BLOOD_MIDI_HW_RX_RING_MASK;
    if (next == hw->rx_tail) {
        /* Ring full: drop oldest frame so fresh hardware responses are never starved. */
        hw->rx_tail = (hw->rx_tail + 1u) & BLOOD_MIDI_HW_RX_RING_MASK;
    }
    BloodSysexRxMsg *slot = &hw->rx_ring[hw->rx_head];
    memcpy(slot->data, data, (size_t)len);
    slot->len = len;
    hw->rx_head = next;
}

static void rx_midi_ring_push_locked(
    BloodMidiHwMac *hw,
    MIDIEndpointRef src,
    uint8_t         status,
    uint8_t         d1,
    uint8_t         d2
) {
    if (!hw) return;
    uint32_t next = (hw->rx_midi_head + 1u) & BLOOD_MIDI_HW_RX_MIDI_MASK;
    if (next == hw->rx_midi_tail) {
        hw->rx_midi_tail = (hw->rx_midi_tail + 1u) & BLOOD_MIDI_HW_RX_MIDI_MASK;
    }
    BloodMidiRxMsg *slot = &hw->rx_midi_ring[hw->rx_midi_head];
    slot->src    = src;
    slot->status = status;
    slot->d1     = d1;
    slot->d2     = d2;
    hw->rx_midi_head = next;
}

static uint32_t midi1_channel_data_bytes(uint8_t status) {
    uint8_t hi = status & 0xF0u;
    if (hi == 0xC0u || hi == 0xD0u) return 1u;
    if (hi >= 0x80u && hi <= 0xE0u) return 2u;
    return 0u;
}

static void blood_midi_read_proc(
    const MIDIPacketList *pktlist,
    void                 *readProcRefCon,
    void                 *srcConnRefCon
) {
    BloodMidiHwMac *hw = (BloodMidiHwMac *)readProcRefCon;
    if (!hw || !pktlist) return;
    MIDIEndpointRef src_ep = (MIDIEndpointRef)(uintptr_t)srcConnRefCon;

    pthread_mutex_lock(&hw->rx_lock);
    const MIDIPacket *pkt = &pktlist->packet[0];
    for (UInt32 p = 0; p < pktlist->numPackets; ++p) {
        uint8_t  ch_status = 0u;
        uint32_t ch_need   = 0u;
        uint32_t ch_have   = 0u;
        uint8_t  ch_data[2] = { 0u, 0u };

        for (UInt16 i = 0; i < pkt->length; ++i) {
            uint8_t b = pkt->data[i];
            /* Single-byte System Real-Time messages (0xF8..0xFF) may interleave anywhere. */
            if (b >= 0xF8u) {
                continue;
            }
            if (b == 0xF0u) {
                hw->asm_active   = true;
                hw->asm_overflow = false;
                hw->asm_len      = 1u;
                hw->asm_buf[0]   = 0xF0u;
                ch_status = 0u;
                ch_need   = 0u;
                ch_have   = 0u;
            } else if (b == 0xF7u) {
                if (hw->asm_active && !hw->asm_overflow && hw->asm_len < BLOOD_MIDI_HW_MAC_MAX_SYSEX) {
                    hw->asm_buf[hw->asm_len++] = 0xF7u;
                    rx_ring_push_locked(hw, hw->asm_buf, hw->asm_len);
                }
                hw->asm_active   = false;
                hw->asm_overflow = false;
                hw->asm_len      = 0u;
                ch_status = 0u;
                ch_need   = 0u;
                ch_have   = 0u;
            } else if ((b & 0x80u) != 0u) {
                /* Any other status byte aborts an incomplete SysEx stream. */
                hw->asm_active   = false;
                hw->asm_overflow = false;
                hw->asm_len      = 0u;
                uint32_t need = midi1_channel_data_bytes(b);
                if (need > 0u) {
                    ch_status = b;
                    ch_need   = need;
                    ch_have   = 0u;
                } else {
                    ch_status = 0u;
                    ch_need   = 0u;
                    ch_have   = 0u;
                }
            } else if (hw->asm_active) {
                if (!hw->asm_overflow) {
                    if (hw->asm_len + 1u < BLOOD_MIDI_HW_MAC_MAX_SYSEX) {
                        hw->asm_buf[hw->asm_len++] = b;
                    } else {
                        hw->asm_overflow = true;
                    }
                }
            } else if (ch_status != 0u && ch_need > 0u) {
                ch_data[ch_have++] = b;
                if (ch_have >= ch_need) {
                    uint8_t d1 = ch_data[0];
                    uint8_t d2 = (ch_need >= 2u) ? ch_data[1] : 0u;
                    rx_midi_ring_push_locked(hw, src_ep, ch_status, d1, d2);
                    /* Preserve running status within the same packet. */
                    ch_have = 0u;
                }
            }
        }
        pkt = MIDIPacketNext(pkt);
    }
    pthread_mutex_unlock(&hw->rx_lock);
}

static void blood_sysex_tx_complete(MIDISysexSendRequest *req) {
    if (!req) return;
    BloodSysexTxReq *tx = (BloodSysexTxReq *)req->completionRefCon;
    if (tx) {
        free(tx->buf);
        free(tx);
    }
}

static void disconnect_all_sources(BloodMidiHwMac *hw) {
    if (!hw || !hw->midi_ok || !hw->in_port) return;
    for (uint32_t i = 0; i < hw->connected_src_count; ++i) {
        if (hw->connected_srcs[i]) {
            MIDIPortDisconnectSource(hw->in_port, hw->connected_srcs[i]);
        }
    }
    hw->connected_src_count = 0u;
}

BloodMidiHwMac *blood_midi_hw_mac_create(const char *client_name) {
    BloodMidiHwMac *hw = (BloodMidiHwMac *)calloc(1, sizeof(BloodMidiHwMac));
    if (!hw) return NULL;

    pthread_mutex_init(&hw->rx_lock, NULL);
    atomic_init(&hw->ports_dirty, true);

    CFStringRef cname = CFStringCreateWithCString(
        kCFAllocatorDefault,
        (client_name && client_name[0]) ? client_name : "BloodDSP-HW",
        kCFStringEncodingUTF8
    );
    OSStatus st = MIDIClientCreate(cname, blood_midi_notify_proc, hw, &hw->client);
    if (cname) CFRelease(cname);

    if (st == noErr) {
        OSStatus st_out = MIDIOutputPortCreate(hw->client, CFSTR("BloodDSP-HW-Out"), &hw->out_port);
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
        OSStatus st_in = MIDIInputPortCreate(
            hw->client,
            CFSTR("BloodDSP-HW-In"),
            blood_midi_read_proc,
            hw,
            &hw->in_port
        );
#pragma clang diagnostic pop
        if (st_out == noErr && st_in == noErr) {
            hw->midi_ok = true;
        } else {
            if (hw->in_port)  { MIDIPortDispose(hw->in_port);  hw->in_port  = 0; }
            if (hw->out_port) { MIDIPortDispose(hw->out_port); hw->out_port = 0; }
            MIDIClientDispose(hw->client);
            hw->client = 0;
        }
    }

    blood_midi_hw_mac_refresh_ports(hw);
    return hw;
}

void blood_midi_hw_mac_destroy(BloodMidiHwMac *hw) {
    if (!hw) return;
    disconnect_all_sources(hw);
    if (hw->in_port)  MIDIPortDispose(hw->in_port);
    if (hw->out_port) MIDIPortDispose(hw->out_port);
    if (hw->client)   MIDIClientDispose(hw->client);
    pthread_mutex_destroy(&hw->rx_lock);
    free(hw);
}

bool blood_midi_hw_mac_ports_dirty(BloodMidiHwMac *hw) {
    if (!hw) return false;
    return atomic_load_explicit(&hw->ports_dirty, memory_order_acquire);
}

uint32_t blood_midi_hw_mac_refresh_ports(BloodMidiHwMac *hw) {
    if (!hw) return 0u;
    atomic_store_explicit(&hw->ports_dirty, false, memory_order_release);

    disconnect_all_sources(hw);

    uint32_t max_hw = BLOOD_MIDI_HW_MAC_MAX_PORTS - 1u; /* reserve final slot for NO DEVICE */
    uint32_t n = 0u;

    if (hw->midi_ok) {
        ItemCount n_dst = MIDIGetNumberOfDestinations();
        for (ItemCount i = 0; i < n_dst && n < max_hw; ++i) {
            MIDIEndpointRef dst = MIDIGetDestination(i);
            if (!dst) continue;
            BloodMidiMacPort *p = &hw->ports[n];
            memset(p, 0, sizeof(*p));
            p->dst = dst;
            copy_endpoint_name(dst, p->name, sizeof(p->name));
            p->src = find_matching_source(dst, p->name);
            p->priority = port_priority_for_name(p->name);
            p->is_no_device = false;
            n++;
        }

        /* Stable insertion sort by priority so JT-4000M / JT-4000 lands at index 0. */
        for (uint32_t i = 1u; i < n; ++i) {
            BloodMidiMacPort key = hw->ports[i];
            uint32_t j = i;
            while (j > 0u && hw->ports[j - 1u].priority > key.priority) {
                hw->ports[j] = hw->ports[j - 1u];
                j--;
            }
            hw->ports[j] = key;
        }

        /* Connect all available CoreMIDI sources so incoming SysEx replies are always captured. */
        ItemCount n_src = MIDIGetNumberOfSources();
        for (ItemCount i = 0; i < n_src && hw->connected_src_count < BLOOD_MIDI_HW_MAC_MAX_PORTS; ++i) {
            MIDIEndpointRef src = MIDIGetSource(i);
            if (!src) continue;
            if (MIDIPortConnectSource(hw->in_port, src, (void *)(uintptr_t)src) == noErr) {
                hw->connected_srcs[hw->connected_src_count++] = src;
            }
        }
    }

    /* Always append "NO DEVICE" sentinel at the end. */
    BloodMidiMacPort *sentinel = &hw->ports[n];
    memset(sentinel, 0, sizeof(*sentinel));
    snprintf(sentinel->name, sizeof(sentinel->name), "NO DEVICE");
    sentinel->priority = 999;
    sentinel->is_no_device = true;
    n++;

    hw->port_count = n;
    return n;
}

uint32_t blood_midi_hw_mac_port_count(const BloodMidiHwMac *hw) {
    return hw ? hw->port_count : 0u;
}

bool blood_midi_hw_mac_port_is_valid_hw(const BloodMidiHwMac *hw, uint32_t port_idx) {
    if (!hw || !hw->midi_ok || port_idx >= hw->port_count) return false;
    const BloodMidiMacPort *p = &hw->ports[port_idx];
    return !p->is_no_device && p->dst != 0;
}

uint32_t blood_midi_hw_mac_copy_port_names_nul(
    const BloodMidiHwMac *hw,
    uint8_t              *dst,
    uint32_t              cap,
    uint32_t             *out_len
) {
    if (out_len) *out_len = 0u;
    if (!hw || !dst || cap == 0u) return 0u;

    uint32_t pos = 0u;
    uint32_t written_ports = 0u;
    for (uint32_t i = 0u; i < hw->port_count; ++i) {
        size_t slen = strlen(hw->ports[i].name);
        if (pos + (uint32_t)slen + 1u > cap) break;
        memcpy(dst + pos, hw->ports[i].name, slen);
        pos += (uint32_t)slen;
        dst[pos++] = 0u;
        written_ports++;
    }
    if (out_len) *out_len = pos;
    return written_ports;
}

static uint32_t midi1_msg_len(uint8_t status) {
    if (status >= 0xF8u || status == 0xF6u) return 1u;
    if (status == 0xF1u || status == 0xF3u) return 2u;
    uint8_t hi = status & 0xF0u;
    if (hi == 0xC0u || hi == 0xD0u) return 2u;
    return 3u;
}

int32_t blood_midi_hw_mac_send_midi(
    BloodMidiHwMac *hw,
    uint32_t        port_idx,
    uint8_t         status,
    uint8_t         d1,
    uint8_t         d2
) {
    if (!blood_midi_hw_mac_port_is_valid_hw(hw, port_idx)) return 0;
    MIDIEndpointRef dst = hw->ports[port_idx].dst;

    uint8_t msg[3] = { status, d1, d2 };
    uint32_t msg_len = midi1_msg_len(status);

    uint8_t pkt_buf[128];
    MIDIPacketList *pktlist = (MIDIPacketList *)pkt_buf;
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
    MIDIPacket *pkt = MIDIPacketListInit(pktlist);
    pkt = MIDIPacketListAdd(pktlist, sizeof(pkt_buf), pkt, 0, (ByteCount)msg_len, msg);
    if (!pkt) return -1;
    OSStatus st = MIDISend(hw->out_port, dst, pktlist);
#pragma clang diagnostic pop
    return (st == noErr) ? 1 : -1;
}

int32_t blood_midi_hw_mac_send_sysex(
    BloodMidiHwMac *hw,
    uint32_t        port_idx,
    const uint8_t  *data,
    uint32_t        len
) {
    if (!data || len < 2u || data[0] != 0xF0u || data[len - 1u] != 0xF7u) return -1;
    if (!blood_midi_hw_mac_port_is_valid_hw(hw, port_idx)) return 0;

    BloodSysexTxReq *tx = (BloodSysexTxReq *)calloc(1, sizeof(BloodSysexTxReq));
    if (!tx) return -1;
    tx->buf = (uint8_t *)malloc((size_t)len);
    if (!tx->buf) {
        free(tx);
        return -1;
    }
    memcpy(tx->buf, data, (size_t)len);

    tx->req.destination      = hw->ports[port_idx].dst;
    tx->req.data             = tx->buf;
    tx->req.bytesToSend      = (UInt32)len;
    tx->req.complete         = false;
    tx->req.completionProc   = blood_sysex_tx_complete;
    tx->req.completionRefCon = tx;

    OSStatus st = MIDISendSysex(&tx->req);
    if (st != noErr) {
        free(tx->buf);
        free(tx);
        return -1;
    }
    return 1;
}

int32_t blood_midi_hw_mac_pop_rx_sysex(
    BloodMidiHwMac *hw,
    uint8_t        *dst,
    uint32_t        cap,
    uint32_t       *out_len
) {
    if (out_len) *out_len = 0u;
    if (!hw || !dst || cap == 0u) return -1;

    pthread_mutex_lock(&hw->rx_lock);
    if (hw->rx_tail == hw->rx_head) {
        pthread_mutex_unlock(&hw->rx_lock);
        return 0;
    }
    BloodSysexRxMsg *slot = &hw->rx_ring[hw->rx_tail];
    uint32_t n = slot->len;
    int32_t rc = 1;
    if (n > cap) {
        if (out_len) *out_len = n;
        rc = -1;
    } else {
        memcpy(dst, slot->data, (size_t)n);
        if (out_len) *out_len = n;
    }
    hw->rx_tail = (hw->rx_tail + 1u) & BLOOD_MIDI_HW_RX_RING_MASK;
    pthread_mutex_unlock(&hw->rx_lock);
    return rc;
}

int32_t blood_midi_hw_mac_pop_rx_midi(
    BloodMidiHwMac *hw,
    uint32_t        port_idx,
    uint8_t        *out_status,
    uint8_t        *out_d1,
    uint8_t        *out_d2
) {
    if (out_status) *out_status = 0u;
    if (out_d1)     *out_d1     = 0u;
    if (out_d2)     *out_d2     = 0u;
    if (!hw) return 0;

    MIDIEndpointRef want_src = 0;
    bool valid_hw = blood_midi_hw_mac_port_is_valid_hw(hw, port_idx);
    if (valid_hw) {
        want_src = hw->ports[port_idx].src;
    }

    pthread_mutex_lock(&hw->rx_lock);
    int32_t found = 0;
    while (hw->rx_midi_tail != hw->rx_midi_head) {
        BloodMidiRxMsg m = hw->rx_midi_ring[hw->rx_midi_tail];
        hw->rx_midi_tail = (hw->rx_midi_tail + 1u) & BLOOD_MIDI_HW_RX_MIDI_MASK;
        if (!valid_hw) {
            /* Drain stale events while NO DEVICE is selected. */
            continue;
        }
        if (want_src != 0 && m.src != 0 && m.src != want_src) {
            /* Ignore unrelated MIDI sources (e.g., other synths on multi-port interfaces). */
            continue;
        }
        if (out_status) *out_status = m.status;
        if (out_d1)     *out_d1     = m.d1;
        if (out_d2)     *out_d2     = m.d2;
        found = 1;
        break;
    }
    pthread_mutex_unlock(&hw->rx_lock);
    return found;
}

static void restrict_panel_to_syx(NSSavePanel *panel) {
    if (!panel) return;
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
    panel.allowedFileTypes = @[@"syx"];
#pragma clang diagnostic pop
    panel.allowsOtherFileTypes = NO;
}

int32_t blood_macos_open_syx_file(uint8_t *dst, uint32_t cap, uint32_t *out_len) {
    if (out_len) *out_len = 0u;
    if (!dst || cap == 0u) return -1;

    @autoreleasepool {
        NSOpenPanel *panel = [NSOpenPanel openPanel];
        panel.title = @"Import SysEx (.syx)";
        panel.canChooseFiles = YES;
        panel.canChooseDirectories = NO;
        panel.allowsMultipleSelection = NO;
        restrict_panel_to_syx(panel);

        if ([panel runModal] != NSModalResponseOK) {
            return 0;
        }
        NSURL *url = panel.URL;
        if (!url) return -1;

        NSData *data = [NSData dataWithContentsOfURL:url];
        if (!data || data.length == 0 || data.length > (NSUInteger)cap) {
            return -1;
        }
        memcpy(dst, data.bytes, (size_t)data.length);
        if (out_len) *out_len = (uint32_t)data.length;
        return 1;
    }
}

int32_t blood_macos_save_syx_file(const char *default_name, const uint8_t *data, uint32_t len) {
    if (!data || len == 0u) return -1;

    @autoreleasepool {
        NSSavePanel *panel = [NSSavePanel savePanel];
        panel.title = @"Export SysEx (.syx)";
        panel.canCreateDirectories = YES;
        panel.nameFieldStringValue = (default_name && default_name[0])
            ? [NSString stringWithUTF8String:default_name]
            : @"patch.syx";
        restrict_panel_to_syx(panel);

        if ([panel runModal] != NSModalResponseOK) {
            return 0;
        }
        NSURL *url = panel.URL;
        if (!url) return -1;

        NSData *nsData = [NSData dataWithBytes:data length:(NSUInteger)len];
        BOOL ok = [nsData writeToURL:url atomically:YES];
        return ok ? 1 : -1;
    }
}

static NSURL *app_state_url(const char *app_slug, BOOL create_dir) {
    if (!app_slug || !app_slug[0]) return nil;
    NSArray<NSURL *> *urls = [[NSFileManager defaultManager]
        URLsForDirectory:NSApplicationSupportDirectory
               inDomains:NSUserDomainMask];
    if (!urls || urls.count == 0) return nil;
    NSURL *dir = [urls[0] URLByAppendingPathComponent:@"Blood DSP" isDirectory:YES];
    if (create_dir) {
        [[NSFileManager defaultManager] createDirectoryAtURL:dir
                                 withIntermediateDirectories:YES
                                                  attributes:nil
                                                       error:nil];
    }
    NSString *fname = [NSString stringWithFormat:@"%s.bdsp", app_slug];
    return [dir URLByAppendingPathComponent:fname isDirectory:NO];
}

int32_t blood_macos_load_app_state(const char *app_slug, uint8_t *dst, uint32_t cap, uint32_t *out_len) {
    if (out_len) *out_len = 0u;
    if (!dst || cap == 0u) return -1;
    @autoreleasepool {
        NSURL *url = app_state_url(app_slug, NO);
        if (!url || ![[NSFileManager defaultManager] fileExistsAtPath:url.path]) {
            return 0;
        }
        NSData *data = [NSData dataWithContentsOfURL:url];
        if (!data || data.length == 0 || data.length > (NSUInteger)cap) {
            return -1;
        }
        memcpy(dst, data.bytes, (size_t)data.length);
        if (out_len) *out_len = (uint32_t)data.length;
        return 1;
    }
}

int32_t blood_macos_save_app_state(const char *app_slug, const uint8_t *data, uint32_t len) {
    if (!data || len == 0u) return -1;
    @autoreleasepool {
        NSURL *url = app_state_url(app_slug, YES);
        if (!url) return -1;
        NSData *nsData = [NSData dataWithBytes:data length:(NSUInteger)len];
        BOOL ok = [nsData writeToURL:url atomically:YES];
        return ok ? 1 : -1;
    }
}
