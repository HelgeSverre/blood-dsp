/*
 * Blood DSP — Linux RawMIDI Bidirectional Hardware MIDI & XDG Persistence
 */

#if defined(__linux__)

#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include "blood_midi_hw_linux.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define LINUX_SYSEX_QUEUE_CAP 64u
#define LINUX_MIDI_QUEUE_CAP  256u

typedef struct LinuxMidiPort {
    char     dev_path[128];
    char     name[128];
    int      fd;
    bool     is_hw;
    uint8_t  running_status;
    uint8_t  msg_buf[3];
    uint8_t  msg_pos;
    uint8_t  msg_expected;
    bool     in_sysex;
    uint8_t  sysex_accum[BLOOD_MIDI_HW_LINUX_MAX_SYSEX];
    uint32_t sysex_len;
} LinuxMidiPort;

typedef struct LinuxRxSysExFrame {
    uint32_t len;
    uint8_t  data[BLOOD_MIDI_HW_LINUX_MAX_SYSEX];
} LinuxRxSysExFrame;

typedef struct LinuxRxMidiMsg {
    uint32_t port_idx;
    uint8_t  status;
    uint8_t  d1;
    uint8_t  d2;
} LinuxRxMidiMsg;

struct BloodMidiHwLinux {
    pthread_mutex_t   mu;
    pthread_t         rx_thread;
    atomic_bool       running;
    bool              thread_started;
    uint64_t          last_scan_hash;
    time_t            last_poll_sec;

    LinuxMidiPort     ports[BLOOD_MIDI_HW_LINUX_MAX_PORTS];
    uint32_t          port_count;

    LinuxRxSysExFrame sysex_q[LINUX_SYSEX_QUEUE_CAP];
    uint32_t          sysex_head;
    uint32_t          sysex_tail;
    uint32_t          sysex_count;

    LinuxRxMidiMsg    midi_q[LINUX_MIDI_QUEUE_CAP];
    uint32_t          midi_head;
    uint32_t          midi_tail;
    uint32_t          midi_count;
};

static bool linux_contains_ci(const char *hay, const char *needle) {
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

static bool linux_is_priority_synth(const char *name) {
    return linux_contains_ci(name, "JT-4000")
        || linux_contains_ci(name, "JT4000")
        || linux_contains_ci(name, "SATURN");
}

static uint8_t midi_expected_len(uint8_t status) {
    uint8_t hi = status & 0xF0u;
    if (hi == 0xC0u || hi == 0xD0u) return 2u;
    if (hi >= 0x80u && hi <= 0xE0u) return 3u;
    return 0u;
}

static void linux_push_rx_sysex_locked(BloodMidiHwLinux *hw, const uint8_t *data, uint32_t len) {
    if (len < 2u || len > BLOOD_MIDI_HW_LINUX_MAX_SYSEX) return;
    if (hw->sysex_count >= LINUX_SYSEX_QUEUE_CAP) {
        hw->sysex_head = (hw->sysex_head + 1u) % LINUX_SYSEX_QUEUE_CAP;
        hw->sysex_count--;
    }
    LinuxRxSysExFrame *slot = &hw->sysex_q[hw->sysex_tail];
    memcpy(slot->data, data, len);
    slot->len = len;
    hw->sysex_tail = (hw->sysex_tail + 1u) % LINUX_SYSEX_QUEUE_CAP;
    hw->sysex_count++;
}

static void linux_push_rx_midi_locked(BloodMidiHwLinux *hw, uint32_t port_idx, uint8_t st, uint8_t d1, uint8_t d2) {
    if (hw->midi_count >= LINUX_MIDI_QUEUE_CAP) {
        hw->midi_head = (hw->midi_head + 1u) % LINUX_MIDI_QUEUE_CAP;
        hw->midi_count--;
    }
    LinuxRxMidiMsg *slot = &hw->midi_q[hw->midi_tail];
    slot->port_idx = port_idx;
    slot->status = st;
    slot->d1 = d1;
    slot->d2 = d2;
    hw->midi_tail = (hw->midi_tail + 1u) % LINUX_MIDI_QUEUE_CAP;
    hw->midi_count++;
}

static void linux_parse_rx_bytes_locked(BloodMidiHwLinux *hw, uint32_t port_idx, const uint8_t *buf, ssize_t n) {
    LinuxMidiPort *p = &hw->ports[port_idx];
    for (ssize_t i = 0; i < n; ++i) {
        uint8_t b = buf[i];
        if (b >= 0xF8u) continue; /* System Real-Time interleaves transparently */
        if (b == 0xF0u) {
            p->in_sysex = true;
            p->sysex_len = 0u;
            p->sysex_accum[p->sysex_len++] = 0xF0u;
            p->running_status = 0u;
            p->msg_pos = 0u;
            p->msg_expected = 0u;
            continue;
        }
        if (b == 0xF7u) {
            if (p->in_sysex && p->sysex_len < BLOOD_MIDI_HW_LINUX_MAX_SYSEX) {
                p->sysex_accum[p->sysex_len++] = 0xF7u;
                linux_push_rx_sysex_locked(hw, p->sysex_accum, p->sysex_len);
            }
            p->in_sysex = false;
            p->sysex_len = 0u;
            continue;
        }
        if ((b & 0x80u) != 0u) {
            p->in_sysex = false;
            p->sysex_len = 0u;
            uint8_t exp = midi_expected_len(b);
            if (exp > 0u) {
                p->running_status = b;
                p->msg_buf[0] = b;
                p->msg_buf[1] = 0u;
                p->msg_buf[2] = 0u;
                p->msg_pos = 1u;
                p->msg_expected = exp;
            } else {
                p->running_status = 0u;
                p->msg_pos = 0u;
                p->msg_expected = 0u;
            }
            continue;
        }
        /* Data byte (0x00..0x7F) */
        if (p->in_sysex) {
            if (p->sysex_len < BLOOD_MIDI_HW_LINUX_MAX_SYSEX - 1u) {
                p->sysex_accum[p->sysex_len++] = b;
            } else {
                p->in_sysex = false;
                p->sysex_len = 0u;
            }
            continue;
        }
        if (p->msg_expected == 0u && p->running_status != 0u) {
            p->msg_buf[0] = p->running_status;
            p->msg_buf[1] = 0u;
            p->msg_buf[2] = 0u;
            p->msg_pos = 1u;
            p->msg_expected = midi_expected_len(p->running_status);
        }
        if (p->msg_expected > 0u && p->msg_pos < p->msg_expected) {
            p->msg_buf[p->msg_pos++] = b;
            if (p->msg_pos == p->msg_expected) {
                linux_push_rx_midi_locked(hw, port_idx, p->msg_buf[0], p->msg_buf[1], p->msg_buf[2]);
                p->msg_pos = 0u;
                p->msg_expected = 0u;
            }
        }
    }
}

static void *linux_rx_loop(void *arg) {
    BloodMidiHwLinux *hw = (BloodMidiHwLinux *)arg;
    while (atomic_load_explicit(&hw->running, memory_order_acquire)) {
        struct pollfd fds[BLOOD_MIDI_HW_LINUX_MAX_PORTS];
        uint32_t map_idx[BLOOD_MIDI_HW_LINUX_MAX_PORTS];
        nfds_t nfds = 0;

        pthread_mutex_lock(&hw->mu);
        for (uint32_t i = 0u; i < hw->port_count; ++i) {
            if (hw->ports[i].is_hw && hw->ports[i].fd >= 0) {
                fds[nfds].fd = hw->ports[i].fd;
                fds[nfds].events = POLLIN;
                fds[nfds].revents = 0;
                map_idx[nfds] = i;
                nfds++;
            }
        }
        pthread_mutex_unlock(&hw->mu);

        if (nfds == 0) {
            struct timespec ts = { 0, 20 * 1000 * 1000 };
            nanosleep(&ts, NULL);
            continue;
        }
        int pr = poll(fds, nfds, 20);
        if (pr <= 0) continue;

        uint8_t buf[512];
        pthread_mutex_lock(&hw->mu);
        for (nfds_t k = 0; k < nfds; ++k) {
            if ((fds[k].revents & POLLIN) == 0) continue;
            uint32_t pidx = map_idx[k];
            if (pidx >= hw->port_count || hw->ports[pidx].fd != fds[k].fd) continue;
            ssize_t n = read(fds[k].fd, buf, sizeof(buf));
            if (n > 0) {
                linux_parse_rx_bytes_locked(hw, pidx, buf, n);
            }
        }
        pthread_mutex_unlock(&hw->mu);
    }
    return NULL;
}

static uint64_t linux_hash_dev_snd_midi(void) {
    uint64_t h = 14695981039346656037ull;
    DIR *d = opendir("/dev/snd");
    if (!d) return h;
    struct dirent *ent = NULL;
    while ((ent = readdir(d)) != NULL) {
        if (strncmp(ent->d_name, "midiC", 5) != 0) continue;
        for (const char *p = ent->d_name; *p; ++p) {
            h ^= (uint64_t)(unsigned char)*p;
            h *= 1099511628211ull;
        }
    }
    closedir(d);
    return h;
}

static void linux_read_card_name(int card_num, char *out, size_t cap) {
    char sys_path[128];
    snprintf(sys_path, sizeof(sys_path), "/sys/class/sound/card%d/id", card_num);
    FILE *f = fopen(sys_path, "r");
    if (f) {
        if (fgets(out, (int)cap, f)) {
            size_t l = strlen(out);
            while (l > 0u && (out[l - 1u] == '\n' || out[l - 1u] == '\r')) out[--l] = '\0';
            fclose(f);
            if (l > 0u) return;
        } else {
            fclose(f);
        }
    }
    snprintf(out, cap, "MIDI Card %d", card_num);
}

static void linux_close_ports_locked(BloodMidiHwLinux *hw) {
    for (uint32_t i = 0u; i < hw->port_count; ++i) {
        if (hw->ports[i].fd >= 0) {
            close(hw->ports[i].fd);
            hw->ports[i].fd = -1;
        }
    }
    hw->port_count = 0u;
}

BloodMidiHwLinux *blood_midi_hw_linux_create(const char *client_name) {
    (void)client_name;
    BloodMidiHwLinux *hw = (BloodMidiHwLinux *)calloc(1, sizeof(BloodMidiHwLinux));
    if (!hw) return NULL;
    pthread_mutex_init(&hw->mu, NULL);
    for (uint32_t i = 0u; i < BLOOD_MIDI_HW_LINUX_MAX_PORTS; ++i) hw->ports[i].fd = -1;
    blood_midi_hw_linux_refresh_ports(hw);
    atomic_store_explicit(&hw->running, true, memory_order_release);
    if (pthread_create(&hw->rx_thread, NULL, linux_rx_loop, hw) == 0) {
        hw->thread_started = true;
    }
    return hw;
}

void blood_midi_hw_linux_destroy(BloodMidiHwLinux *hw) {
    if (!hw) return;
    if (hw->thread_started) {
        atomic_store_explicit(&hw->running, false, memory_order_release);
        pthread_join(hw->rx_thread, NULL);
        hw->thread_started = false;
    }
    pthread_mutex_lock(&hw->mu);
    linux_close_ports_locked(hw);
    pthread_mutex_unlock(&hw->mu);
    pthread_mutex_destroy(&hw->mu);
    free(hw);
}

bool blood_midi_hw_linux_ports_dirty(BloodMidiHwLinux *hw) {
    if (!hw) return false;
    time_t now = time(NULL);
    if (now == hw->last_poll_sec) return false;
    hw->last_poll_sec = now;
    return linux_hash_dev_snd_midi() != hw->last_scan_hash;
}

uint32_t blood_midi_hw_linux_refresh_ports(BloodMidiHwLinux *hw) {
    if (!hw) return 0u;
    LinuxMidiPort tmp[BLOOD_MIDI_HW_LINUX_MAX_PORTS];
    memset(tmp, 0, sizeof(tmp));
    for (uint32_t i = 0u; i < BLOOD_MIDI_HW_LINUX_MAX_PORTS; ++i) tmp[i].fd = -1;
    uint32_t count = 0u;

    DIR *d = opendir("/dev/snd");
    if (d) {
        struct dirent *ent = NULL;
        while ((ent = readdir(d)) != NULL && count < (BLOOD_MIDI_HW_LINUX_MAX_PORTS - 1u)) {
            int card = -1, dev = -1;
            if (sscanf(ent->d_name, "midiC%dD%d", &card, &dev) != 2) continue;
            LinuxMidiPort *p = &tmp[count];
            snprintf(p->dev_path, sizeof(p->dev_path), "/dev/snd/%s", ent->d_name);
            char cname[96];
            linux_read_card_name(card, cname, sizeof(cname));
            snprintf(p->name, sizeof(p->name), "%s (C%dD%d)", cname, card, dev);
            p->fd = open(p->dev_path, O_RDWR | O_NONBLOCK | O_CLOEXEC);
            if (p->fd < 0) p->fd = open(p->dev_path, O_WRONLY | O_NONBLOCK | O_CLOEXEC);
            p->is_hw = (p->fd >= 0);
            if (p->is_hw) count++;
        }
        closedir(d);
    }

    uint32_t pri_pos = 0u;
    for (uint32_t i = 0u; i < count; ++i) {
        if (linux_is_priority_synth(tmp[i].name)) {
            if (i != pri_pos) {
                LinuxMidiPort sw = tmp[i];
                memmove(&tmp[pri_pos + 1u], &tmp[pri_pos], (i - pri_pos) * sizeof(LinuxMidiPort));
                tmp[pri_pos] = sw;
            }
            pri_pos++;
        }
    }

    LinuxMidiPort *none_p = &tmp[count++];
    none_p->fd = -1;
    none_p->is_hw = false;
    snprintf(none_p->name, sizeof(none_p->name), "NO DEVICE");

    pthread_mutex_lock(&hw->mu);
    linux_close_ports_locked(hw);
    memcpy(hw->ports, tmp, count * sizeof(LinuxMidiPort));
    hw->port_count = count;
    hw->last_scan_hash = linux_hash_dev_snd_midi();
    pthread_mutex_unlock(&hw->mu);
    return count;
}

uint32_t blood_midi_hw_linux_port_count(const BloodMidiHwLinux *hw) {
    return hw ? hw->port_count : 0u;
}

bool blood_midi_hw_linux_port_is_valid_hw(const BloodMidiHwLinux *hw, uint32_t port_idx) {
    if (!hw || port_idx >= hw->port_count) return false;
    return hw->ports[port_idx].is_hw && hw->ports[port_idx].fd >= 0;
}

uint32_t blood_midi_hw_linux_copy_port_names_nul(
    const BloodMidiHwLinux *hw,
    uint8_t                *dst,
    uint32_t                cap,
    uint32_t               *out_len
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

static int32_t linux_write_all_fd(int fd, const uint8_t *data, uint32_t len) {
    uint32_t sent = 0u;
    int retries = 0;
    while (sent < len && retries < 200) {
        ssize_t w = write(fd, data + sent, len - sent);
        if (w > 0) {
            sent += (uint32_t)w;
        } else if (w < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) {
            struct timespec ts = { 0, 1000 * 1000 };
            nanosleep(&ts, NULL);
            retries++;
        } else {
            return -1;
        }
    }
    return (sent == len) ? 1 : -1;
}

int32_t blood_midi_hw_linux_send_midi(
    BloodMidiHwLinux *hw,
    uint32_t          port_idx,
    uint8_t           status,
    uint8_t           d1,
    uint8_t           d2
) {
    if (!hw) return 0;
    pthread_mutex_lock(&hw->mu);
    if (port_idx >= hw->port_count || !hw->ports[port_idx].is_hw || hw->ports[port_idx].fd < 0) {
        pthread_mutex_unlock(&hw->mu);
        return 0;
    }
    int fd = hw->ports[port_idx].fd;
    uint8_t msg[3] = { status, (uint8_t)(d1 & 0x7Fu), (uint8_t)(d2 & 0x7Fu) };
    uint32_t len = midi_expected_len(status);
    if (len == 0u) len = 1u;
    int32_t rc = linux_write_all_fd(fd, msg, len);
    pthread_mutex_unlock(&hw->mu);
    return rc;
}

int32_t blood_midi_hw_linux_send_sysex(
    BloodMidiHwLinux *hw,
    uint32_t          port_idx,
    const uint8_t    *data,
    uint32_t          len
) {
    if (!hw || !data || len < 2u || len > BLOOD_MIDI_HW_LINUX_MAX_SYSEX) return -1;
    pthread_mutex_lock(&hw->mu);
    if (port_idx >= hw->port_count || !hw->ports[port_idx].is_hw || hw->ports[port_idx].fd < 0) {
        pthread_mutex_unlock(&hw->mu);
        return 0;
    }
    int fd = hw->ports[port_idx].fd;
    int32_t rc = linux_write_all_fd(fd, data, len);
    pthread_mutex_unlock(&hw->mu);
    return rc;
}

int32_t blood_midi_hw_linux_pop_rx_sysex(
    BloodMidiHwLinux *hw,
    uint8_t          *dst,
    uint32_t          cap,
    uint32_t         *out_len
) {
    if (out_len) *out_len = 0u;
    if (!hw || !dst) return -1;
    pthread_mutex_lock(&hw->mu);
    if (hw->sysex_count == 0u) {
        pthread_mutex_unlock(&hw->mu);
        return 0;
    }
    LinuxRxSysExFrame *slot = &hw->sysex_q[hw->sysex_head];
    if (slot->len > cap) {
        pthread_mutex_unlock(&hw->mu);
        return -1;
    }
    memcpy(dst, slot->data, slot->len);
    if (out_len) *out_len = slot->len;
    hw->sysex_head = (hw->sysex_head + 1u) % LINUX_SYSEX_QUEUE_CAP;
    hw->sysex_count--;
    pthread_mutex_unlock(&hw->mu);
    return 1;
}

int32_t blood_midi_hw_linux_pop_rx_midi(
    BloodMidiHwLinux *hw,
    uint32_t          port_idx,
    uint8_t          *out_status,
    uint8_t          *out_d1,
    uint8_t          *out_d2
) {
    if (!hw) return 0;
    pthread_mutex_lock(&hw->mu);
    while (hw->midi_count > 0u) {
        LinuxRxMidiMsg m = hw->midi_q[hw->midi_head];
        hw->midi_head = (hw->midi_head + 1u) % LINUX_MIDI_QUEUE_CAP;
        hw->midi_count--;
        if (m.port_idx == port_idx) {
            if (out_status) *out_status = m.status;
            if (out_d1) *out_d1 = m.d1;
            if (out_d2) *out_d2 = m.d2;
            pthread_mutex_unlock(&hw->mu);
            return 1;
        }
    }
    pthread_mutex_unlock(&hw->mu);
    return 0;
}

static bool linux_run_dialog_path(const char *cmd, char *out, size_t cap) {
    FILE *p = popen(cmd, "r");
    if (!p) return false;
    bool ok = (fgets(out, (int)cap, p) != NULL);
    int st = pclose(p);
    if (!ok || st != 0) return false;
    size_t l = strlen(out);
    while (l > 0u && (out[l - 1u] == '\n' || out[l - 1u] == '\r')) out[--l] = '\0';
    return l > 0u;
}

int32_t blood_linux_open_syx_file(uint8_t *dst, uint32_t cap, uint32_t *out_len) {
    if (out_len) *out_len = 0u;
    if (!dst || cap == 0u) return -1;
    char path[1024] = {0};
    if (!linux_run_dialog_path("zenity --file-selection --file-filter='SysEx (*.syx) | *.syx' 2>/dev/null", path, sizeof(path))) {
        return 0;
    }
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    size_t n = fread(dst, 1, cap, f);
    fclose(f);
    if (out_len) *out_len = (uint32_t)n;
    return (n > 0u) ? 1 : -1;
}

int32_t blood_linux_save_syx_file(const char *default_name, const uint8_t *data, uint32_t len) {
    if (!data || len == 0u) return -1;
    char cmd[512];
    snprintf(cmd, sizeof(cmd),
        "zenity --file-selection --save --confirm-overwrite --filename='%s' --file-filter='SysEx (*.syx) | *.syx' 2>/dev/null",
        (default_name && *default_name) ? default_name : "patch.syx");
    char path[1024] = {0};
    if (!linux_run_dialog_path(cmd, path, sizeof(path))) return 0;
    FILE *f = fopen(path, "wb");
    if (!f) return -1;
    size_t w = fwrite(data, 1, len, f);
    fclose(f);
    return (w == len) ? 1 : -1;
}

static bool linux_state_path(const char *app_slug, char *out, size_t cap, bool create_dir) {
    if (!app_slug || !*app_slug) return false;
    const char *xdg = getenv("XDG_DATA_HOME");
    const char *home = getenv("HOME");
    char base[512];
    if (xdg && *xdg) {
        snprintf(base, sizeof(base), "%s/blood-dsp", xdg);
    } else if (home && *home) {
        if (create_dir) {
            char local_dir[512], share_dir[512];
            snprintf(local_dir, sizeof(local_dir), "%s/.local", home);
            snprintf(share_dir, sizeof(share_dir), "%s/.local/share", home);
            mkdir(local_dir, 0755);
            mkdir(share_dir, 0755);
        }
        snprintf(base, sizeof(base), "%s/.local/share/blood-dsp", home);
    } else {
        return false;
    }
    if (create_dir) mkdir(base, 0755);
    snprintf(out, cap, "%s/%s.bdsp", base, app_slug);
    return true;
}

int32_t blood_linux_load_app_state(const char *app_slug, uint8_t *dst, uint32_t cap, uint32_t *out_len) {
    if (out_len) *out_len = 0u;
    char path[512];
    if (!linux_state_path(app_slug, path, sizeof(path), false)) return 0;
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    size_t n = fread(dst, 1, cap, f);
    fclose(f);
    if (out_len) *out_len = (uint32_t)n;
    return (n > 0u) ? 1 : 0;
}

int32_t blood_linux_save_app_state(const char *app_slug, const uint8_t *data, uint32_t len) {
    if (!data || len == 0u) return -1;
    char path[512];
    char tmp[528];
    if (!linux_state_path(app_slug, path, sizeof(path), true)) return -1;
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    FILE *f = fopen(tmp, "wb");
    if (!f) return -1;
    size_t w = fwrite(data, 1, len, f);
    fclose(f);
    if (w != len) {
        unlink(tmp);
        return -1;
    }
    return (rename(tmp, path) == 0) ? 1 : -1;
}

#endif /* __linux__ */
