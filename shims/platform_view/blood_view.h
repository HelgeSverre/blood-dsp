#ifndef BLOOD_VIEW_H
#define BLOOD_VIEW_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define BLOOD_PLATFORM_COCOA   1u
#define BLOOD_PLATFORM_WIN32   2u
#define BLOOD_PLATFORM_X11     3u
#define BLOOD_PLATFORM_WAYLAND 4u

#define BLOOD_EVT_MOUSE_DOWN 1u
#define BLOOD_EVT_MOUSE_MOVE 2u
#define BLOOD_EVT_MOUSE_UP   3u
#define BLOOD_EVT_WHEEL      4u
#define BLOOD_EVT_KEY_DOWN   5u
#define BLOOD_EVT_KEY_UP     6u

#define BLOOD_MOD_SHIFT (1u << 0)
#define BLOOD_MOD_CTRL  (1u << 1)
#define BLOOD_MOD_ALT   (1u << 2)
#define BLOOD_MOD_CMD   (1u << 3)

#define BLOOD_A11Y_SLIDER    1u
#define BLOOD_A11Y_BUTTON    2u
#define BLOOD_A11Y_TOGGLE    3u
#define BLOOD_A11Y_COMBOBOX  4u
#define BLOOD_A11Y_TEXTFIELD 5u
#define BLOOD_A11Y_GROUP     6u

typedef struct BloodDirtyRect {
    uint32_t x;
    uint32_t y;
    uint32_t w;
    uint32_t h;
} BloodDirtyRect;

typedef struct BloodA11yNode {
    uint64_t    id;
    uint32_t    role;
    uint32_t    flags;
    float       x, y, w, h;
    float       norm_value;
    const char *label_utf8;
    const char *value_utf8;
} BloodA11yNode;

typedef struct BloodHostEvent {
    uint32_t kind;
    uint32_t mods;
    int32_t  a;
    int32_t  b;
    uint64_t t_ns;
} BloodHostEvent;

typedef struct BloodViewCallbacks {
    void *user_data;
    int  (*on_event)(void *user_data, const BloodHostEvent *ev);
    void (*on_frame)(void *user_data, uint64_t now_ns, uint64_t target_ns);
    void (*on_scale_changed)(void *user_data, float new_scale);
    void (*on_size_changed)(void *user_data, uint32_t logical_w, uint32_t logical_h);
    void (*on_a11y_action)(void *user_data, uint64_t node_id, uint32_t action, float arg);
} BloodViewCallbacks;

typedef struct BloodPlatformView BloodPlatformView;

BloodPlatformView *blood_view_create(
    uint32_t platform_api,
    void *parent_handle,
    uint32_t logical_w,
    uint32_t logical_h,
    float initial_scale,
    const BloodViewCallbacks *cbs
);

void blood_view_destroy(BloodPlatformView *view);
void blood_view_set_size(BloodPlatformView *view, uint32_t logical_w, uint32_t logical_h);
void blood_view_set_scale(BloodPlatformView *view, float scale);
void blood_view_set_visible(BloodPlatformView *view, int visible);
void blood_view_wake(BloodPlatformView *view);
void blood_view_sync_a11y(BloodPlatformView *view, const BloodA11yNode *nodes, uint32_t count);
void blood_view_present_bgra(
    BloodPlatformView *view,
    const uint8_t *pixels,
    uint32_t phys_w,
    uint32_t phys_h,
    uint32_t stride_bytes,
    const BloodDirtyRect *dirty_rects,
    uint32_t dirty_count
);

/* Diagnostics / testing introspection */
const char *blood_view_class_name(const BloodPlatformView *view);
uint32_t    blood_view_a11y_count(const BloodPlatformView *view);

/* Linux host reactor hooks (no-ops on macOS/Windows) */
int  blood_view_get_x11_fd(BloodPlatformView *view);
void blood_view_pump_x11_events(BloodPlatformView *view);
void blood_view_on_host_timer(BloodPlatformView *view, uint64_t now_ns);

#ifdef __cplusplus
}
#endif

#endif /* BLOOD_VIEW_H */
