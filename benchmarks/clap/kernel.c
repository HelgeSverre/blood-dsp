#include "filter.h"

// Compile once, with FP contraction disabled. All adapters link the same object.
void filter(Filter *s, const float *il, const float *ir, float *ol, float *oright, uint32_t n) {
    for (int c = 0; c < 2; c++) {
        const float *in = c ? ir : il;
        float *out = c ? oright : ol;
        for (uint32_t i = 0; i < n; i++) {
            float sample = in[i];
            for (int j = 0; j < 4; j++) {
                float *z = &s->stage[c][j];
                *z += 0.125f * (sample - *z);
                sample = *z;
            }
            out[i] = sample;
        }
    }
}
