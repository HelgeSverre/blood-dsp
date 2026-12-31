#pragma once
#include <stdint.h>
typedef struct {
    float stage[2][4];
} Filter;
#ifdef __cplusplus
extern "C"
#endif
    void filter(Filter *, const float *, const float *, float *, float *, uint32_t);
