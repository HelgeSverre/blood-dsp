/*
 * Blood DSP — Windows WinMM Bidirectional Hardware MIDI & Native .syx Dialogs
 */

#ifdef _WIN32

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef _CRT_SECURE_NO_WARNINGS
#define _CRT_SECURE_NO_WARNINGS
#endif

#include "blood_midi_hw_win32.h"

#include <windows.h>
#include <mmsystem.h>
#include <commdlg.h>
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define WIN_SYSEX_QUEUE_CAP 64u
#define WIN_MIDI_QUEUE_CAP  256u
#define WIN_SYSEX_IN_BUFS   4u

typedef struct WinMidiPort {
    UINT      out_dev_id;
    bool      has_out;
    UINT      in_dev_id;
    bool      has_in;
    HMIDIOUT  h_out;
    HMIDIIN   h_in;
    MIDIHDR   in_hdrs[WIN_SYSEX_IN_BUFS];
    uint8_t  *in_bufs[WIN_SYSEX_IN_BUFS];
    char      name[128];
    bool      is_hw;
} WinMidiPort;

typedef struct WinRxSysExFrame {
    uint32_t len;
    uint8_t  data[BLOOD_MIDI_HW_WIN_MAX_SYSEX];
} WinRxSysExFrame;

typedef struct WinRxMidiMsg {
    uint32_t port_idx;
    uint8_t  status;
    uint8_t  d1;
    uint8_t  d2;
} WinRxMidiMsg;

typedef struct WinInCbCtx {
    BloodMidiHwWin *hw;
    uint32_t        port_idx;
} WinInCbCtx;

struct BloodMidiHwWin {
    CRITICAL_SECTION cs;
    bool             shutting_down;
    UINT             last_out_count;
    UINT             last_in_count;

    WinMidiPort      ports[BLOOD_MIDI_HW_WIN_MAX_PORTS];
    WinInCbCtx       cb_ctxs[BLOOD_MIDI_HW_WIN_MAX_PORTS];
    uint32_t         port_count;

    uint8_t          rx_accum[BLOOD_MIDI_HW_WIN_MAX_SYSEX];
    uint32_t         rx_accum_len;
    bool             rx_in_sysex;

    WinRxSysExFrame  sysex_q[WIN_SYSEX_QUEUE_CAP];
    uint32_t         sysex_head;
    uint32_t         sysex_tail;
    uint32_t         sysex_count;

    WinRxMidiMsg     midi_q[WIN_MIDI_QUEUE_CAP];
    uint32_t         midi_head;
    uint32_t         midi_tail;
    uint32_t         midi_count;
};

static bool win_contains_ci(const char *hay, const char *needle) {
    if (!hay || !needle || !*needle) return false;
    size_t nlen = strlen(needle);
    for (const char *p = hay; *p; ++p) {
        size_t i = 0u;
        while (i < nlen && p[i] && tolower((unsigned char)p[i]) == tolower((unsigned char)needle[i])) {
            ++i;
        }
        if (i == nlen) return true;
    }
    return false;
}

static bool win_is_priority_synth_name(const char *name) {
    return win_contains_ci(name, "JT-4000")
        || win_contains_ci(name, "JT4000")
        || win_contains_ci(name, "SATURN");
}

static void win_push_rx_sysex_locked(BloodMidiHwWin *hw, const uint8_t *data, uint32_t len) {
    if (!hw || !data || len < 2u || len > BLOOD_MIDI_HW_WIN_MAX_SYSEX) return;
    if (hw->sysex_count >= WIN_SYSEX_QUEUE_CAP) {
        hw->sysex_head = (hw->sysex_head + 1u) % WIN_SYSEX_QUEUE_CAP;
        hw->sysex_count--;
    }
    WinRxSysExFrame *slot = &hw->sysex_q[hw->sysex_tail];
    memcpy(slot->data, data, len);
    slot->len = len;
    hw->sysex_tail = (hw->sysex_tail + 1u) % WIN_SYSEX_QUEUE_CAP;
    hw->sysex_count++;
}

static void win_push_rx_midi_locked(BloodMidiHwWin *hw, uint32_t port_idx, uint8_t st, uint8_t d1, uint8_t d2) {
    if (!hw || (st & 0x80u) == 0u || st >= 0xF0u) return;
    if (hw->midi_count >= WIN_MIDI_QUEUE_CAP) {
        hw->midi_head = (hw->midi_head + 1u) % WIN_MIDI_QUEUE_CAP;
        hw->midi_count--;
    }
    WinRxMidiMsg *slot = &hw->midi_q[hw->midi_tail];
    slot->port_idx = port_idx;
    slot->status = st;
    slot->d1 = d1;
    slot->d2 = d2;
    hw->midi_tail = (hw->midi_tail + 1u) % WIN_MIDI_QUEUE_CAP;
    hw->midi_count++;
}

static void win_feed_sysex_bytes_locked(BloodMidiHwWin *hw, const uint8_t *bytes, uint32_t len) {
    for (uint32_t i = 0u; i < len; ++i) {
        uint8_t b = bytes[i];
        if (b >= 0xF8u) continue; /* real-time messages may interleave */
        if (b == 0xF0u) {
            hw->rx_in_sysex = true;
            hw->rx_accum_len = 0u;
            hw->rx_accum[hw->rx_accum_len++] = 0xF0u;
        } else if (b == 0xF7u) {
            if (hw->rx_in_sysex && hw->rx_accum_len < BLOOD_MIDI_HW_WIN_MAX_SYSEX) {
                hw->rx_accum[hw->rx_accum_len++] = 0xF7u;
                win_push_rx_sysex_locked(hw, hw->rx_accum, hw->rx_accum_len);
            }
            hw->rx_in_sysex = false;
            hw->rx_accum_len = 0u;
        } else if ((b & 0x80u) != 0u) {
            hw->rx_in_sysex = false;
            hw->rx_accum_len = 0u;
        } else if (hw->rx_in_sysex) {
            if (hw->rx_accum_len < BLOOD_MIDI_HW_WIN_MAX_SYSEX - 1u) {
                hw->rx_accum[hw->rx_accum_len++] = b;
            } else {
                hw->rx_in_sysex = false;
                hw->rx_accum_len = 0u;
            }
        }
    }
}

static void CALLBACK win_midi_in_proc(
    HMIDIIN   hMidiIn,
    UINT      wMsg,
    DWORD_PTR dwInstance,
    DWORD_PTR dwParam1,
    DWORD_PTR dwParam2
) {
    (void)dwParam2;
    WinInCbCtx *ctx = (WinInCbCtx *)dwInstance;
    if (!ctx || !ctx->hw) return;
    BloodMidiHwWin *hw = ctx->hw;

    if (wMsg == MIM_DATA) {
        DWORD msg = (DWORD)dwParam1;
        uint8_t st = (uint8_t)(msg & 0xFFu);
        uint8_t d1 = (uint8_t)((msg >> 8u) & 0x7Fu);
        uint8_t d2 = (uint8_t)((msg >> 16u) & 0x7Fu);
        EnterCriticalSection(&hw->cs);
        if (!hw->shutting_down) {
            win_push_rx_midi_locked(hw, ctx->port_idx, st, d1, d2);
        }
        LeaveCriticalSection(&hw->cs);
    } else if (wMsg == MIM_LONGDATA) {
        MIDIHDR *hdr = (MIDIHDR *)dwParam1;
        if (!hdr) return;
        EnterCriticalSection(&hw->cs);
        bool closing = hw->shutting_down;
        if (!closing && hdr->dwBytesRecorded > 0u && hdr->lpData) {
            win_feed_sysex_bytes_locked(hw, (const uint8_t *)hdr->lpData, (uint32_t)hdr->dwBytesRecorded);
        }
        LeaveCriticalSection(&hw->cs);
        if (!closing) {
            hdr->dwBytesRecorded = 0u;
            midiInAddBuffer(hMidiIn, hdr, sizeof(MIDIHDR));
        }
    }
}

static void win_close_all_ports(BloodMidiHwWin *hw) {
    if (!hw) return;
    EnterCriticalSection(&hw->cs);
    hw->shutting_down = true;
    LeaveCriticalSection(&hw->cs);

    for (uint32_t i = 0u; i < hw->port_count; ++i) {
        WinMidiPort *p = &hw->ports[i];
        if (p->h_in) {
            midiInStop(p->h_in);
            midiInReset(p->h_in);
            for (uint32_t b = 0u; b < WIN_SYSEX_IN_BUFS; ++b) {
                if (p->in_bufs[b]) {
                    midiInUnprepareHeader(p->h_in, &p->in_hdrs[b], sizeof(MIDIHDR));
                    free(p->in_bufs[b]);
                    p->in_bufs[b] = NULL;
                }
            }
            midiInClose(p->h_in);
            p->h_in = NULL;
        }
        if (p->h_out) {
            midiOutReset(p->h_out);
            midiOutClose(p->h_out);
            p->h_out = NULL;
        }
    }

    EnterCriticalSection(&hw->cs);
    hw->port_count = 0u;
    hw->rx_in_sysex = false;
    hw->rx_accum_len = 0u;
    hw->shutting_down = false;
    LeaveCriticalSection(&hw->cs);
}

BloodMidiHwWin *blood_midi_hw_win_create(const char *client_name) {
    (void)client_name;
    BloodMidiHwWin *hw = (BloodMidiHwWin *)calloc(1, sizeof(BloodMidiHwWin));
    if (!hw) return NULL;
    InitializeCriticalSection(&hw->cs);
    blood_midi_hw_win_refresh_ports(hw);
    return hw;
}

void blood_midi_hw_win_destroy(BloodMidiHwWin *hw) {
    if (!hw) return;
    win_close_all_ports(hw);
    DeleteCriticalSection(&hw->cs);
    free(hw);
}

bool blood_midi_hw_win_ports_dirty(BloodMidiHwWin *hw) {
    if (!hw) return false;
    UINT n_out = midiOutGetNumDevs();
    UINT n_in  = midiInGetNumDevs();
    return (n_out != hw->last_out_count) || (n_in != hw->last_in_count);
}

uint32_t blood_midi_hw_win_refresh_ports(BloodMidiHwWin *hw) {
    if (!hw) return 0u;
    win_close_all_ports(hw);

    UINT n_out = midiOutGetNumDevs();
    UINT n_in  = midiInGetNumDevs();
    hw->last_out_count = n_out;
    hw->last_in_count  = n_in;

    /* Collect all MIDI outputs, skipping Microsoft GS Wavetable Synth unless nothing else exists. */
    WinMidiPort tmp[BLOOD_MIDI_HW_WIN_MAX_PORTS];
    memset(tmp, 0, sizeof(tmp));
    uint32_t count = 0u;

    for (UINT i = 0u; i < n_out && count < (BLOOD_MIDI_HW_WIN_MAX_PORTS - 1u); ++i) {
        MIDIOUTCAPSA caps;
        memset(&caps, 0, sizeof(caps));
        if (midiOutGetDevCapsA(i, &caps, sizeof(caps)) != MMSYSERR_NOERROR) continue;
        if (win_contains_ci(caps.szPname, "Microsoft GS Wavetable")) continue;

        WinMidiPort *p = &tmp[count++];
        p->out_dev_id = i;
        p->has_out = true;
        p->is_hw = true;
        snprintf(p->name, sizeof(p->name), "%s", caps.szPname);

        /* Match paired MIDI input by exact or case-insensitive substring name. */
        for (UINT j = 0u; j < n_in; ++j) {
            MIDIINCAPSA icaps;
            memset(&icaps, 0, sizeof(icaps));
            if (midiInGetDevCapsA(j, &icaps, sizeof(icaps)) != MMSYSERR_NOERROR) continue;
            if (_stricmp(icaps.szPname, caps.szPname) == 0
                || (win_is_priority_synth_name(caps.szPname) && win_is_priority_synth_name(icaps.szPname))) {
                p->in_dev_id = j;
                p->has_in = true;
                break;
            }
        }
    }

    /* Stable priority sort: move JT-4000 / SATURN ports to the front. */
    uint32_t pri_pos = 0u;
    for (uint32_t i = 0u; i < count; ++i) {
        if (win_is_priority_synth_name(tmp[i].name)) {
            if (i != pri_pos) {
                WinMidiPort sw = tmp[i];
                memmove(&tmp[pri_pos + 1u], &tmp[pri_pos], (i - pri_pos) * sizeof(WinMidiPort));
                tmp[pri_pos] = sw;
            }
            pri_pos++;
        }
    }

    /* Append NO DEVICE sentinel at the end. */
    WinMidiPort *none_p = &tmp[count++];
    none_p->is_hw = false;
    snprintf(none_p->name, sizeof(none_p->name), "NO DEVICE");

    EnterCriticalSection(&hw->cs);
    memcpy(hw->ports, tmp, count * sizeof(WinMidiPort));
    hw->port_count = count;
    LeaveCriticalSection(&hw->cs);

    /* Open paired MIDI inputs for live RX (CC / Note / SysEx). */
    for (uint32_t i = 0u; i < count; ++i) {
        WinMidiPort *p = &hw->ports[i];
        if (!p->is_hw) continue;
        if (p->has_out) {
            if (midiOutOpen(&p->h_out, p->out_dev_id, 0, 0, CALLBACK_NULL) != MMSYSERR_NOERROR) {
                p->h_out = NULL;
            }
        }
        if (p->has_in) {
            hw->cb_ctxs[i].hw = hw;
            hw->cb_ctxs[i].port_idx = i;
            if (midiInOpen(&p->h_in, p->in_dev_id, (DWORD_PTR)win_midi_in_proc, (DWORD_PTR)&hw->cb_ctxs[i], CALLBACK_FUNCTION) == MMSYSERR_NOERROR) {
                for (uint32_t b = 0u; b < WIN_SYSEX_IN_BUFS; ++b) {
                    p->in_bufs[b] = (uint8_t *)calloc(1, BLOOD_MIDI_HW_WIN_MAX_SYSEX);
                    if (!p->in_bufs[b]) continue;
                    memset(&p->in_hdrs[b], 0, sizeof(MIDIHDR));
                    p->in_hdrs[b].lpData = (LPSTR)p->in_bufs[b];
                    p->in_hdrs[b].dwBufferLength = BLOOD_MIDI_HW_WIN_MAX_SYSEX;
                    if (midiInPrepareHeader(p->h_in, &p->in_hdrs[b], sizeof(MIDIHDR)) == MMSYSERR_NOERROR) {
                        midiInAddBuffer(p->h_in, &p->in_hdrs[b], sizeof(MIDIHDR));
                    }
                }
                midiInStart(p->h_in);
            } else {
                p->h_in = NULL;
            }
        }
    }

    return count;
}

uint32_t blood_midi_hw_win_port_count(const BloodMidiHwWin *hw) {
    return hw ? hw->port_count : 0u;
}

bool blood_midi_hw_win_port_is_valid_hw(const BloodMidiHwWin *hw, uint32_t port_idx) {
    if (!hw || port_idx >= hw->port_count) return false;
    return hw->ports[port_idx].is_hw && hw->ports[port_idx].h_out != NULL;
}

uint32_t blood_midi_hw_win_copy_port_names_nul(
    const BloodMidiHwWin *hw,
    uint8_t              *dst,
    uint32_t              cap,
    uint32_t             *out_len
) {
    if (out_len) *out_len = 0u;
    if (!hw || !dst || cap == 0u) return 0u;
    uint32_t pos = 0u;
    uint32_t written = 0u;
    for (uint32_t i = 0u; i < hw->port_count; ++i) {
        size_t slen = strlen(hw->ports[i].name);
        if (pos + slen + 1u > cap) break;
        memcpy(dst + pos, hw->ports[i].name, slen);
        pos += (uint32_t)slen;
        dst[pos++] = 0u;
        written++;
    }
    if (out_len) *out_len = pos;
    return written;
}

int32_t blood_midi_hw_win_send_midi(
    BloodMidiHwWin *hw,
    uint32_t        port_idx,
    uint8_t         status,
    uint8_t         d1,
    uint8_t         d2
) {
    if (!hw || port_idx >= hw->port_count) return 0;
    WinMidiPort *p = &hw->ports[port_idx];
    if (!p->is_hw || !p->h_out) return 0;
    DWORD msg = (DWORD)status | ((DWORD)(d1 & 0x7Fu) << 8u) | ((DWORD)(d2 & 0x7Fu) << 16u);
    MMRESULT r = midiOutShortMsg(p->h_out, msg);
    return (r == MMSYSERR_NOERROR) ? 1 : -1;
}

int32_t blood_midi_hw_win_send_sysex(
    BloodMidiHwWin *hw,
    uint32_t        port_idx,
    const uint8_t  *data,
    uint32_t        len
) {
    if (!hw || !data || len < 2u || len > BLOOD_MIDI_HW_WIN_MAX_SYSEX) return -1;
    if (port_idx >= hw->port_count) return 0;
    WinMidiPort *p = &hw->ports[port_idx];
    if (!p->is_hw || !p->h_out) return 0;

    uint8_t *buf = (uint8_t *)malloc(len);
    if (!buf) return -1;
    memcpy(buf, data, len);

    MIDIHDR hdr;
    memset(&hdr, 0, sizeof(hdr));
    hdr.lpData = (LPSTR)buf;
    hdr.dwBufferLength = (DWORD)len;

    if (midiOutPrepareHeader(p->h_out, &hdr, sizeof(hdr)) != MMSYSERR_NOERROR) {
        free(buf);
        return -1;
    }
    MMRESULT r = midiOutLongMsg(p->h_out, &hdr, sizeof(hdr));
    if (r == MMSYSERR_NOERROR) {
        /* Wait briefly for driver to finish sending buffer before unpreparing. */
        for (int tries = 0; tries < 200 && (hdr.dwFlags & MHDR_DONE) == 0u; ++tries) {
            Sleep(1);
        }
    }
    midiOutUnprepareHeader(p->h_out, &hdr, sizeof(hdr));
    free(buf);
    return (r == MMSYSERR_NOERROR) ? 1 : -1;
}

int32_t blood_midi_hw_win_pop_rx_sysex(
    BloodMidiHwWin *hw,
    uint8_t        *dst,
    uint32_t        cap,
    uint32_t       *out_len
) {
    if (out_len) *out_len = 0u;
    if (!hw || !dst) return -1;
    EnterCriticalSection(&hw->cs);
    if (hw->sysex_count == 0u) {
        LeaveCriticalSection(&hw->cs);
        return 0;
    }
    WinRxSysExFrame *slot = &hw->sysex_q[hw->sysex_head];
    if (slot->len > cap) {
        LeaveCriticalSection(&hw->cs);
        return -1;
    }
    memcpy(dst, slot->data, slot->len);
    if (out_len) *out_len = slot->len;
    hw->sysex_head = (hw->sysex_head + 1u) % WIN_SYSEX_QUEUE_CAP;
    hw->sysex_count--;
    LeaveCriticalSection(&hw->cs);
    return 1;
}

int32_t blood_midi_hw_win_pop_rx_midi(
    BloodMidiHwWin *hw,
    uint32_t        port_idx,
    uint8_t        *out_status,
    uint8_t        *out_d1,
    uint8_t        *out_d2
) {
    if (!hw) return 0;
    EnterCriticalSection(&hw->cs);
    while (hw->midi_count > 0u) {
        WinRxMidiMsg m = hw->midi_q[hw->midi_head];
        hw->midi_head = (hw->midi_head + 1u) % WIN_MIDI_QUEUE_CAP;
        hw->midi_count--;
        if (m.port_idx == port_idx) {
            if (out_status) *out_status = m.status;
            if (out_d1) *out_d1 = m.d1;
            if (out_d2) *out_d2 = m.d2;
            LeaveCriticalSection(&hw->cs);
            return 1;
        }
    }
    LeaveCriticalSection(&hw->cs);
    return 0;
}

int32_t blood_win_open_syx_file(uint8_t *dst, uint32_t cap, uint32_t *out_len) {
    if (out_len) *out_len = 0u;
    if (!dst || cap == 0u) return -1;
    char path[MAX_PATH] = {0};
    OPENFILENAMEA ofn;
    memset(&ofn, 0, sizeof(ofn));
    ofn.lStructSize = sizeof(ofn);
    ofn.lpstrFilter = "SysEx Files (*.syx)\0*.syx\0All Files (*.*)\0*.*\0";
    ofn.lpstrFile = path;
    ofn.nMaxFile = sizeof(path);
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetOpenFileNameA(&ofn)) return 0;

    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    size_t n = fread(dst, 1, cap, f);
    fclose(f);
    if (out_len) *out_len = (uint32_t)n;
    return (n > 0u) ? 1 : -1;
}

int32_t blood_win_save_syx_file(const char *default_name, const uint8_t *data, uint32_t len) {
    if (!data || len == 0u) return -1;
    char path[MAX_PATH] = {0};
    if (default_name && *default_name) {
        snprintf(path, sizeof(path), "%s", default_name);
    } else {
        snprintf(path, sizeof(path), "patch.syx");
    }
    OPENFILENAMEA ofn;
    memset(&ofn, 0, sizeof(ofn));
    ofn.lStructSize = sizeof(ofn);
    ofn.lpstrFilter = "SysEx Files (*.syx)\0*.syx\0All Files (*.*)\0*.*\0";
    ofn.lpstrDefExt = "syx";
    ofn.lpstrFile = path;
    ofn.nMaxFile = sizeof(path);
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_NOCHANGEDIR;
    if (!GetSaveFileNameA(&ofn)) return 0;

    FILE *f = fopen(path, "wb");
    if (!f) return -1;
    size_t w = fwrite(data, 1, len, f);
    fclose(f);
    return (w == len) ? 1 : -1;
}

static bool win_state_path(const char *app_slug, char *out, size_t cap, bool create_dir) {
    const char *appdata = getenv("APPDATA");
    if (!appdata || !*appdata) appdata = getenv("LOCALAPPDATA");
    if (!appdata || !*appdata || !app_slug || !*app_slug) return false;
    char dir[MAX_PATH];
    snprintf(dir, sizeof(dir), "%s\\Blood DSP", appdata);
    if (create_dir) CreateDirectoryA(dir, NULL);
    snprintf(out, cap, "%s\\%s.bdsp", dir, app_slug);
    return true;
}

int32_t blood_win_load_app_state(const char *app_slug, uint8_t *dst, uint32_t cap, uint32_t *out_len) {
    if (out_len) *out_len = 0u;
    char path[MAX_PATH];
    if (!win_state_path(app_slug, path, sizeof(path), false)) return 0;
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    size_t n = fread(dst, 1, cap, f);
    fclose(f);
    if (out_len) *out_len = (uint32_t)n;
    return (n > 0u) ? 1 : 0;
}

int32_t blood_win_save_app_state(const char *app_slug, const uint8_t *data, uint32_t len) {
    if (!data || len == 0u) return -1;
    char path[MAX_PATH];
    char tmp[MAX_PATH];
    if (!win_state_path(app_slug, path, sizeof(path), true)) return -1;
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    FILE *f = fopen(tmp, "wb");
    if (!f) return -1;
    size_t w = fwrite(data, 1, len, f);
    fclose(f);
    if (w != len) {
        DeleteFileA(tmp);
        return -1;
    }
    return MoveFileExA(tmp, path, MOVEFILE_REPLACE_EXISTING) ? 1 : -1;
}

#endif /* _WIN32 */
