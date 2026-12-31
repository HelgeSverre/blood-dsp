/*
 * blood_gui_frame_cache.h: the last frame of a closed editor, kept for the next one.
 *
 * `blood_dsp_v1_gui_build_canvas` returns 0 when nothing changed since the frame the plugin built
 * last, whichever editor asked for it. A host that closes the editor and opens a new one for the
 * same plugin (FL Studio does it when its wrapper settings page is left) gives the new editor no
 * commands until something changes, and an idle plugin stays blank. So a closing editor leaves its
 * command list here, and the next editor of the same plugin starts from it.
 *
 * Main thread only: editors are created and destroyed there. Each plugin binary has its own table.
 * Include after `blood_dsp_ui_v1.h`.
 */
#ifndef BLOOD_GUI_FRAME_CACHE_H
#define BLOOD_GUI_FRAME_CACHE_H

#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define BLOOD_GUI_FRAME_CACHE_SLOTS 8u

typedef struct {
    uint64_t        shared_handle;
    BloodDrawCmdV1 *cmds;
    BloodPathSegV1 *segs;
    uint8_t        *text;
    uint32_t        cmds_len, segs_len, text_len;
    uint64_t        stamp;
} BloodGuiFrameCacheSlot;

static BloodGuiFrameCacheSlot g_blood_gui_frame_cache[BLOOD_GUI_FRAME_CACHE_SLOTS];
static uint64_t               g_blood_gui_frame_cache_stamp;

static inline void blood_gui_frame_cache_clear(BloodGuiFrameCacheSlot *sl) {
    free(sl->cmds);
    free(sl->segs);
    free(sl->text);
    memset(sl, 0, sizeof(*sl));
}

static inline void *blood_gui_frame_cache_copy(const void *src, size_t n) {
    void *d = malloc(n > 0u ? n : 1u);
    if (d && n > 0u) memcpy(d, src, n);
    return d;
}

/* A closing editor that has a frame calls this before it frees its buffers. */
static inline void blood_gui_frame_cache_put(
    uint64_t shared_handle,
    const BloodDrawCmdV1 *cmds, uint32_t cmds_len,
    const BloodPathSegV1 *segs, uint32_t segs_len,
    const uint8_t *text, uint32_t text_len
) {
    if (shared_handle == 0u || cmds_len == 0u || !cmds || !segs || !text) return;
    BloodGuiFrameCacheSlot *sl = &g_blood_gui_frame_cache[0];
    for (uint32_t i = 0u; i < BLOOD_GUI_FRAME_CACHE_SLOTS; ++i) {
        if (g_blood_gui_frame_cache[i].shared_handle == shared_handle) { sl = &g_blood_gui_frame_cache[i]; break; }
        if (g_blood_gui_frame_cache[i].stamp < sl->stamp) sl = &g_blood_gui_frame_cache[i]; /* else the oldest */
    }
    blood_gui_frame_cache_clear(sl);
    sl->cmds = (BloodDrawCmdV1 *)blood_gui_frame_cache_copy(cmds, (size_t)cmds_len * sizeof(BloodDrawCmdV1));
    sl->segs = (BloodPathSegV1 *)blood_gui_frame_cache_copy(segs, (size_t)segs_len * sizeof(BloodPathSegV1));
    sl->text = (uint8_t *)blood_gui_frame_cache_copy(text, (size_t)text_len);
    if (!sl->cmds || !sl->segs || !sl->text) {
        blood_gui_frame_cache_clear(sl);
        return;
    }
    sl->shared_handle = shared_handle;
    sl->cmds_len = cmds_len;
    sl->segs_len = segs_len;
    sl->text_len = text_len;
    sl->stamp = ++g_blood_gui_frame_cache_stamp;
}

/* A new editor calls this once its buffers exist. Returns true when it filled them; the entry is
 * used once. */
static inline bool blood_gui_frame_cache_take(
    uint64_t shared_handle,
    BloodDrawCmdV1 *cmds, uint32_t cmds_cap, uint32_t *cmds_len,
    BloodPathSegV1 *segs, uint32_t segs_cap, uint32_t *segs_len,
    uint8_t *text, uint32_t text_cap, uint32_t *text_len
) {
    if (shared_handle == 0u || !cmds || !segs || !text || !cmds_len || !segs_len || !text_len) return false;
    for (uint32_t i = 0u; i < BLOOD_GUI_FRAME_CACHE_SLOTS; ++i) {
        BloodGuiFrameCacheSlot *sl = &g_blood_gui_frame_cache[i];
        if (sl->shared_handle != shared_handle) continue;
        bool fits = sl->cmds_len <= cmds_cap && sl->segs_len <= segs_cap && sl->text_len <= text_cap;
        if (fits) {
            memcpy(cmds, sl->cmds, (size_t)sl->cmds_len * sizeof(BloodDrawCmdV1));
            memcpy(segs, sl->segs, (size_t)sl->segs_len * sizeof(BloodPathSegV1));
            memcpy(text, sl->text, (size_t)sl->text_len);
            *cmds_len = sl->cmds_len;
            *segs_len = sl->segs_len;
            *text_len = sl->text_len;
        }
        blood_gui_frame_cache_clear(sl);
        return fits;
    }
    return false;
}

/* A destroyed plugin instance calls this so its cached frame is freed and never inherited by a
 * recycled handle. */
static inline void blood_gui_frame_cache_drop(uint64_t shared_handle) {
    if (shared_handle == 0u) return;
    for (uint32_t i = 0u; i < BLOOD_GUI_FRAME_CACHE_SLOTS; ++i) {
        if (g_blood_gui_frame_cache[i].shared_handle == shared_handle) {
            blood_gui_frame_cache_clear(&g_blood_gui_frame_cache[i]);
        }
    }
}

#endif /* BLOOD_GUI_FRAME_CACHE_H */
