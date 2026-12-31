#pragma once
#include "blood_dsp_v1.h"
#include <string.h>

/* Merge independent host queues into a chronological stream. Preserve the
 * producer order at equal offsets, using the otherwise idle output buffer
 * as scratch until process() starts. No allocations or recursion. */
static inline void blood_order_events(BloodEventV1 *events, BloodEventV1 *scratch, uint32_t count) {
    uint32_t i = 1;
    while (i < count && events[i - 1].sample_offset <= events[i].sample_offset) ++i;
    if (i >= count) return;

    BloodEventV1 *src = events, *dst = scratch;
    for (uint32_t width = 1; width < count; width *= 2) {
        for (uint32_t start = 0; start < count; start += 2 * width) {
            const uint32_t mid = start + width < count ? start + width : count;
            const uint32_t end = mid + width < count ? mid + width : count;
            uint32_t left = start, right = mid;
            for (uint32_t k = start; k < end; ++k) {
                if (right == end || (left < mid && src[left].sample_offset <= src[right].sample_offset))
                    dst[k] = src[left++];
                else
                    dst[k] = src[right++];
            }
        }
        BloodEventV1 *swap = src;
        src = dst;
        dst = swap;
    }
    if (src != events) memcpy(events, src, count * sizeof(*src));
}
