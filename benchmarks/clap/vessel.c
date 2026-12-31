#include <kernel.h>
#include <gui.h>
#include "filter.h"
uint32_t vx_abi(void) { return VX_ABI; }
uint32_t vx_param_count(void) { return 0; }
uint64_t vx_state_size(void) { return sizeof(Filter); }
uint64_t vx_voice_size(void) { return 0; }
uint64_t vx_max_voices(void) { return 0; }
uint64_t vx_shared_len(void) { return 0; }
uint64_t vx_scratch_len(void) { return 0; }
uint64_t vx_work_len(double sr) { return 0; }
uint32_t vx_process(void *s, size_t one, void *voices, size_t nv, const float *shared, size_t ns, float *work,
                    size_t nw, float *l, size_t n, float *r, size_t nr) {
    filter(s, l, r, l, r, n);
    return 1;
}
uint32_t vx_init(void *s, size_t n) { return 1; }
uint32_t vx_activate(void *s, size_t n, void *v, size_t nv, float *w, size_t nw, double sr) { return 1; }
uint32_t vx_build_shared(float *s, size_t n, double *w, size_t nw) { return 1; }
uint32_t vx_set_param(void *s, size_t n, uint32_t i, float v) { return 1; }
uint32_t vx_note_on(void *s, size_t n, void *v, size_t nv, int32_t k, float f, int32_t id, int32_t c) {
    return 1;
}
uint32_t vx_note_off(void *s, size_t n, void *v, size_t nv, int32_t k, int32_t id, int32_t c) { return 1; }
uint32_t vx_note_expr(void *s, size_t n, void *v, size_t nv, uint32_t i, int32_t k, int32_t id, int32_t c,
                      float f) {
    return 1;
}
uint32_t vx_midi(void *s, size_t n, void *v, size_t nv, uint32_t a, uint32_t b, uint32_t c) { return 1; }
uint32_t vx_all_off(void *s, size_t n, void *v, size_t nv) { return 1; }
uint32_t vx_voice_note(const void *v, size_t n, uint64_t i, int32_t *a, size_t z) { return 0; }
uint32_t vx_telemetry(const void *s, size_t n, float *o, size_t cap) { return 0; }
uint32_t vx_view(const float *s, size_t n, uint32_t i, float a, float b, float *o, size_t cap) { return 0; }
void blood_thread_enter(void) {}
bool vx_gui_supported(const char *api) { return false; }
vx_gui *vx_gui_create(const vx_gui_host *h, uint32_t w, uint32_t y) { return NULL; }
bool vx_gui_set_parent(vx_gui *g, const char *api, void *p) { return false; }
void vx_gui_set_size(vx_gui *g, uint32_t w, uint32_t h) {}
void vx_gui_set_visible(vx_gui *g, bool v) {}
void vx_gui_idle(vx_gui *g) {}
void vx_gui_destroy(vx_gui *g) {}
