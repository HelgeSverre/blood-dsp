/* Checks shims/clap_entry/blood_gui_frame_cache.h: a closing editor's frame reaches the next editor
 * of the same plugin, once, and never another plugin's editor. Builds as C or C++ with no other
 * source file:
 *   cc -std=c11 -Wall -Wextra -Werror -I shims/include -I shims/clap_entry scripts/verify/gui_frame_cache_test.c -o t && ./t
 *   cl /W3 /WX /TP /I shims\include /I shims\clap_entry scripts\verify\gui_frame_cache_test.c && gui_frame_cache_test.exe
 */
#include <stdio.h>
#include "blood_dsp_ui_v1.h"
#include "blood_gui_frame_cache.h"

static int g_failed;
#define CHECK(name, cond) do { if (cond) printf("PASS  %s\n", name); else { printf("FAIL  %s\n", name); g_failed++; } } while (0)

#define CAP 64u

int main(void) {
    static BloodDrawCmdV1 cmds[CAP], out_cmds[CAP];
    static BloodPathSegV1 segs[CAP], out_segs[CAP];
    static uint8_t text[CAP], out_text[CAP];
    uint32_t cl = 0u, sl = 0u, tl = 0u;
    memset(cmds, 0x5A, sizeof(cmds));
    memset(segs, 0x3C, sizeof(segs));
    memcpy(text, "bloodwork", 9);

    CHECK("nothing cached: take reports nothing",
          !blood_gui_frame_cache_take(7u, out_cmds, CAP, &cl, out_segs, CAP, &sl, out_text, CAP, &tl) && cl == 0u);

    blood_gui_frame_cache_put(7u, cmds, 5u, segs, 3u, text, 9u);
    CHECK("another plugin's editor gets nothing",
          !blood_gui_frame_cache_take(8u, out_cmds, CAP, &cl, out_segs, CAP, &sl, out_text, CAP, &tl));
    bool got = blood_gui_frame_cache_take(7u, out_cmds, CAP, &cl, out_segs, CAP, &sl, out_text, CAP, &tl);
    CHECK("the next editor of the same plugin gets the frame", got && cl == 5u && sl == 3u && tl == 9u);
    CHECK("the frame is byte for byte the one left",
          memcmp(out_cmds, cmds, 5u * sizeof(BloodDrawCmdV1)) == 0
          && memcmp(out_segs, segs, 3u * sizeof(BloodPathSegV1)) == 0 && memcmp(out_text, text, 9u) == 0);
    CHECK("it is handed out once",
          !blood_gui_frame_cache_take(7u, out_cmds, CAP, &cl, out_segs, CAP, &sl, out_text, CAP, &tl));

    blood_gui_frame_cache_put(7u, cmds, 0u, segs, 0u, text, 0u);
    CHECK("an editor that never drew leaves nothing",
          !blood_gui_frame_cache_take(7u, out_cmds, CAP, &cl, out_segs, CAP, &sl, out_text, CAP, &tl));

    blood_gui_frame_cache_put(9u, cmds, 40u, segs, 3u, text, 9u);
    cl = 0u;
    CHECK("a frame larger than the new editor's buffers is dropped, not truncated",
          !blood_gui_frame_cache_take(9u, out_cmds, 8u, &cl, out_segs, CAP, &sl, out_text, CAP, &tl) && cl == 0u);

    /* More plugins than slots: the oldest frame goes, the newest stay. */
    for (uint64_t h = 100u; h < 100u + BLOOD_GUI_FRAME_CACHE_SLOTS + 2u; ++h) {
        blood_gui_frame_cache_put(h, cmds, (uint32_t)(h - 99u), segs, 1u, text, 1u);
    }
    CHECK("the oldest frame is evicted when the table is full",
          !blood_gui_frame_cache_take(100u, out_cmds, CAP, &cl, out_segs, CAP, &sl, out_text, CAP, &tl));
    uint64_t last = 100u + BLOOD_GUI_FRAME_CACHE_SLOTS + 1u;
    CHECK("the newest frame is kept",
          blood_gui_frame_cache_take(last, out_cmds, CAP, &cl, out_segs, CAP, &sl, out_text, CAP, &tl)
          && cl == (uint32_t)(last - 99u));

    blood_gui_frame_cache_put(7u, cmds, 5u, segs, 3u, text, 9u);
    blood_gui_frame_cache_put(7u, cmds, 6u, segs, 3u, text, 9u);
    CHECK("a second close replaces the first frame",
          blood_gui_frame_cache_take(7u, out_cmds, CAP, &cl, out_segs, CAP, &sl, out_text, CAP, &tl) && cl == 6u);

    blood_gui_frame_cache_put(11u, cmds, 4u, segs, 2u, text, 5u);
    blood_gui_frame_cache_put(12u, cmds, 7u, segs, 2u, text, 5u);
    blood_gui_frame_cache_drop(0u);
    blood_gui_frame_cache_drop(999u);
    blood_gui_frame_cache_drop(11u);
    CHECK("drop removes the matching handle's cached frame",
          !blood_gui_frame_cache_take(11u, out_cmds, CAP, &cl, out_segs, CAP, &sl, out_text, CAP, &tl));
    CHECK("drop leaves other handles' cached frames untouched",
          blood_gui_frame_cache_take(12u, out_cmds, CAP, &cl, out_segs, CAP, &sl, out_text, CAP, &tl) && cl == 7u);

    printf("== Result: %d check(s) failed\n", g_failed);
    return g_failed == 0 ? 0 : 1;
}
