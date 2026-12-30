#ifndef BLOOD_CLAP_A11Y_MACOS_H
#define BLOOD_CLAP_A11Y_MACOS_H

/*
 * Blood DSP — Native macOS `NSAccessibility` Hierarchy for Embedded Canvas2D Views
 *
 * Included directly by `shims/clap_entry/blood_clap_gui_macos.m` so CLAP, VST3,
 * AUv2, LV2 UI, Direct VST3, and Direct AUv2 bundles ALL automatically expose
 * full native VoiceOver / Accessibility Inspector / `agent-desktop` parameter
 * controls with zero build-script changes and zero static Objective-C classes.
 *
 * Uses dynamically-allocated, prefix-scoped `NSAccessibilityElement` subclasses
 * (`BloodClapA11yParamEl_<BLOOD_RT_PREFIX>_<pid>_<seq>_<addr>`) so multiple
 * Blood DSP plugins (and multiple formats of the same plugin) coexist inside
 * the same DAW process with zero Objective-C runtime class collisions.
 */

#ifdef __APPLE__

#include "blood_dsp_a11y_v1.h"

#ifdef BLOOD_PLUGIN_MANIFEST_HEADER
#include "blood_plugin_profile.h"
#define BLOOD_CLAP_A11Y_HAS_MANIFEST 1
#else
#define BLOOD_CLAP_A11Y_HAS_MANIFEST 0
#endif

#define BLOOD_A11Y_STR2(x) #x
#define BLOOD_A11Y_STR(x)  BLOOD_A11Y_STR2(x)

typedef struct BloodClapA11yItem {
    BloodClapGuiMac *gui;
    uint32_t         index;
    uint32_t         param_id;
    int32_t          param_slot; /* index into g->param_ids / g->last_param_vals, or -1 */
    double           min_val;
    double           max_val;
    double           def_val;
    bool             is_stepped;
    bool             is_checkbox;
    char             name[128];
    char             identifier[128];
} BloodClapA11yItem;

static pthread_mutex_t g_a11y_cls_mutex = PTHREAD_MUTEX_INITIALIZER;
static Class g_a11y_el_cls = Nil;
static atomic_uint g_a11y_cls_seq = 0u;
static const void *kA11yItemAssocKey = &kA11yItemAssocKey;

static BloodClapA11yItem *a11y_item_from_obj(id obj) {
    if (!obj) return NULL;
    NSValue *v = (NSValue *)objc_getAssociatedObject(obj, kA11yItemAssocKey);
    return v ? (BloodClapA11yItem *)[v pointerValue] : NULL;
}

#if BLOOD_CLAP_A11Y_HAS_MANIFEST
static const BloodPluginProfile *a11y_resolve_profile(const char *plugin_name) {
    if (BLOOD_PLUGIN_PROFILE_COUNT == 0u) return NULL;
    if (plugin_name && plugin_name[0] != '\0') {
        for (uint32_t i = 0u; i < BLOOD_PLUGIN_PROFILE_COUNT; ++i) {
            if (kBloodPlugins[i].name && strcmp(kBloodPlugins[i].name, plugin_name) == 0) {
                return &kBloodPlugins[i];
            }
        }
    }
    return &kBloodPlugins[0];
}

static const BloodParamMeta *a11y_find_param_meta(const BloodPluginProfile *pr, uint32_t pid) {
    if (!pr || !pr->params || pr->param_count == 0u) return NULL;
    if (pid < pr->param_count && pr->params[pid].id == pid) return &pr->params[pid];
    for (uint32_t i = 0u; i < pr->param_count; ++i) {
        if (pr->params[i].id == pid) return &pr->params[i];
    }
    return NULL;
}
#endif

static NSRect a11y_param_local_rect(NSView *view, uint32_t index, uint32_t count) {
    NSRect bounds = view ? [view bounds] : NSMakeRect(0.0, 0.0, 800.0, 600.0);
    CGFloat bw = bounds.size.width > 1.0 ? bounds.size.width : 800.0;
    CGFloat bh = bounds.size.height > 1.0 ? bounds.size.height : 600.0;
    if (count == 0u) count = 1u;
    double aspect = (double)bw / (double)bh;
    if (aspect < 0.25) aspect = 0.25;
    if (aspect > 4.0) aspect = 4.0;
    uint32_t cols = (uint32_t)ceil(sqrt((double)count * aspect));
    if (cols < 1u) cols = 1u;
    uint32_t rows = (count + cols - 1u) / cols;
    if (rows < 1u) rows = 1u;

    uint32_t col = index % cols;
    uint32_t row = index / cols;
    CGFloat cell_w = bw / (CGFloat)cols;
    CGFloat cell_h = bh / (CGFloat)rows;
    CGFloat inset_x = cell_w > 6.0 ? 2.0 : 0.0;
    CGFloat inset_y = cell_h > 6.0 ? 2.0 : 0.0;
    CGFloat rx = bounds.origin.x + (CGFloat)col * cell_w + inset_x;
    CGFloat ry = bounds.origin.y + (CGFloat)row * cell_h + inset_y;
    CGFloat rw = cell_w - 2.0 * inset_x;
    CGFloat rh = cell_h - 2.0 * inset_y;
    if (rw < 1.0) rw = 1.0;
    if (rh < 1.0) rh = 1.0;
    return NSMakeRect(rx, ry, rw, rh);
}

static double a11y_read_param_val(const BloodClapA11yItem *it) {
    if (!it || !it->gui) return 0.0;
    BloodClapGuiMac *g = it->gui;
    double val = it->def_val;
    gui_shared_lock(g);
    int32_t rc = blood_dsp_v1_param_get(g->shared_handle, it->param_id, &val);
    int32_t trap = BLOOD_RT_LAST_TRAP_CODE();
    gui_shared_unlock(g);
    if (rc != BLOOD_OK || trap != 0 || !isfinite(val)) {
        val = it->def_val;
    }
    return val;
}

static bool a11y_apply_param_val(id el, BloodClapA11yItem *it, double raw_val) {
    if (!it || !it->gui || !isfinite(raw_val)) return false;
    BloodClapGuiMac *g = it->gui;
    double next = raw_val;
    if (it->is_stepped) {
        next = floor(next + 0.5);
    }
    if (it->max_val > it->min_val) {
        if (next < it->min_val) next = it->min_val;
        if (next > it->max_val) next = it->max_val;
    }

    double applied = next;
    gui_shared_lock(g);
    int32_t rc = blood_dsp_v1_param_set(g->shared_handle, it->param_id, next);
    int32_t trap = BLOOD_RT_LAST_TRAP_CODE();
    if (rc == BLOOD_OK && trap == 0) {
        double rb = next;
        if (blood_dsp_v1_param_get(g->shared_handle, it->param_id, &rb) == BLOOD_OK
            && BLOOD_RT_LAST_TRAP_CODE() == 0 && isfinite(rb)) {
            applied = rb;
        }
    }
    gui_shared_unlock(g);

    if (rc != BLOOD_OK || trap != 0) return false;

    if (it->param_slot >= 0 && g->last_param_vals && (uint32_t)it->param_slot < g->param_count) {
        g->last_param_vals[it->param_slot] = applied;
    }
    g->has_last_touched_param = true;
    g->last_touched_param_id = it->param_id;

    /* Lock is released before invoking host param_cb (may trigger request_flush). */
    if (g->param_cb) {
        g->param_cb(g->param_user_data, BLOOD_CLAP_GUI_PARAM_GESTURE_BEGIN, it->param_id, applied);
        g->param_cb(g->param_user_data, BLOOD_CLAP_GUI_PARAM_VALUE, it->param_id, applied);
        g->param_cb(g->param_user_data, BLOOD_CLAP_GUI_PARAM_GESTURE_END, it->param_id, applied);
    }

    gui_render_frame(g);
    NSAccessibilityPostNotification(el, NSAccessibilityValueChangedNotification);
    return true;
}

static bool a11y_step_param(id el, BloodClapA11yItem *it, int dir) {
    if (!it || !it->gui) return false;
    double cur = a11y_read_param_val(it);
    double step = 1.0;
    if (it->is_stepped) {
        step = 1.0;
    } else {
        double span = it->max_val - it->min_val;
        step = (span > 0.0) ? (span * 0.05) : 0.05;
    }
    double next = it->is_stepped ? (floor(cur + 0.5) + (double)dir * step) : (cur + (double)dir * step);
    return a11y_apply_param_val(el, it, next);
}

/* --- Dynamic NSAccessibilityElement parameter IMPs --- */
static BOOL imp_a11y_el_isElement(id self, SEL _cmd) {
    (void)_cmd;
    return a11y_item_from_obj(self) != NULL;
}

static id imp_a11y_el_parent(id self, SEL _cmd) {
    (void)_cmd;
    BloodClapA11yItem *it = a11y_item_from_obj(self);
    return (it && it->gui) ? it->gui->view : nil;
}

static NSAccessibilityRole imp_a11y_el_role(id self, SEL _cmd) {
    (void)_cmd;
    BloodClapA11yItem *it = a11y_item_from_obj(self);
    if (it && it->is_checkbox) return NSAccessibilityCheckBoxRole;
    return NSAccessibilitySliderRole;
}

static NSString *imp_a11y_el_roleDescription(id self, SEL _cmd) {
    (void)_cmd;
    return NSAccessibilityRoleDescription(imp_a11y_el_role(self, _cmd), nil);
}

static NSString *imp_a11y_el_label(id self, SEL _cmd) {
    (void)_cmd;
    BloodClapA11yItem *it = a11y_item_from_obj(self);
    if (!it || it->name[0] == '\0') return @"Parameter";
    return [NSString stringWithUTF8String:it->name];
}

static NSString *imp_a11y_el_title(id self, SEL _cmd) {
    (void)_cmd;
    BloodClapA11yItem *it = a11y_item_from_obj(self);
    if (!it || !it->is_checkbox || it->name[0] == '\0') return nil;
    return [NSString stringWithUTF8String:it->name];
}

static NSString *imp_a11y_el_identifier(id self, SEL _cmd) {
    (void)_cmd;
    BloodClapA11yItem *it = a11y_item_from_obj(self);
    if (!it || it->identifier[0] == '\0') return @"param_0";
    return [NSString stringWithUTF8String:it->identifier];
}

static id imp_a11y_el_value(id self, SEL _cmd) {
    (void)_cmd;
    BloodClapA11yItem *it = a11y_item_from_obj(self);
    if (!it || !it->gui) return @(0.0);
    double val = a11y_read_param_val(it);
    if (it->is_checkbox) {
        return @((val >= 0.5) ? 1 : 0);
    }
    return @(val);
}

static NSString *imp_a11y_el_valueDescription(id self, SEL _cmd) {
    (void)_cmd;
    BloodClapA11yItem *it = a11y_item_from_obj(self);
    if (!it || !it->gui) return @"";
    BloodClapGuiMac *g = it->gui;
    double val = it->def_val;
    uint8_t buf[128];
    memset(buf, 0, sizeof(buf));
    bool formatted = false;

    gui_shared_lock(g);
    int32_t grc = blood_dsp_v1_param_get(g->shared_handle, it->param_id, &val);
    if (grc != BLOOD_OK || BLOOD_RT_LAST_TRAP_CODE() != 0 || !isfinite(val)) {
        val = it->def_val;
    }
    int32_t frc = blood_dsp_v1_param_format(g->shared_handle, it->param_id, val, buf, (uint32_t)(sizeof(buf) - 1u));
    formatted = (frc == BLOOD_OK && BLOOD_RT_LAST_TRAP_CODE() == 0 && buf[0] != '\0');
    gui_shared_unlock(g);

    if (formatted) {
        NSString *s = [NSString stringWithUTF8String:(const char *)buf];
        if (s && s.length > 0) return s;
    }
    if (it->is_checkbox) {
        return (val >= 0.5) ? @"On" : @"Off";
    }
    return [NSString stringWithFormat:@"%.2f", val];
}

static id imp_a11y_el_minValue(id self, SEL _cmd) {
    (void)_cmd;
    BloodClapA11yItem *it = a11y_item_from_obj(self);
    return it ? @(it->min_val) : @(0.0);
}

static id imp_a11y_el_maxValue(id self, SEL _cmd) {
    (void)_cmd;
    BloodClapA11yItem *it = a11y_item_from_obj(self);
    return it ? @(it->max_val) : @(1.0);
}

static NSRect imp_a11y_el_frame(id self, SEL _cmd) {
    (void)_cmd;
    BloodClapA11yItem *it = a11y_item_from_obj(self);
    if (!it || !it->gui || !it->gui->view) return NSMakeRect(0.0, 0.0, 1.0, 1.0);
    NSView *v = it->gui->view;
    NSRect localRect = a11y_param_local_rect(v, it->index, it->gui->a11y_count);
    if (v.window != nil) {
        return NSAccessibilityFrameInView(v, localRect);
    }
    return localRect;
}

static BOOL imp_a11y_el_isEnabled(id self, SEL _cmd) {
    (void)_cmd;
    return a11y_item_from_obj(self) != NULL;
}

static BOOL imp_a11y_el_isFocused(id self, SEL _cmd) {
    (void)_cmd;
    BloodClapA11yItem *it = a11y_item_from_obj(self);
    if (!it || !it->gui) return NO;
    return it->gui->a11y_focus_idx == (int32_t)it->index;
}

static void imp_a11y_el_setFocused(id self, SEL _cmd, BOOL focused) {
    (void)_cmd;
    BloodClapA11yItem *it = a11y_item_from_obj(self);
    if (!it || !it->gui) return;
    BloodClapGuiMac *g = it->gui;
    if (focused) {
        g->a11y_focus_idx = (int32_t)it->index;
        NSAccessibilityPostNotification(self, NSAccessibilityFocusedUIElementChangedNotification);
    } else if (g->a11y_focus_idx == (int32_t)it->index) {
        g->a11y_focus_idx = -1;
    }
}

static void imp_a11y_el_setValue(id self, SEL _cmd, id value) {
    (void)_cmd;
    BloodClapA11yItem *it = a11y_item_from_obj(self);
    if (!it || !it->gui || !value) return;

    double target = 0.0;
    bool parsed = false;
    if ([value isKindOfClass:[NSNumber class]]) {
        target = [(NSNumber *)value doubleValue];
        parsed = isfinite(target);
    } else if ([value isKindOfClass:[NSString class]]) {
        const char *utf8 = [(NSString *)value UTF8String];
        if (utf8 && utf8[0] != '\0') {
            BloodClapGuiMac *g = it->gui;
            double pv = 0.0;
            gui_shared_lock(g);
            int32_t rc = blood_dsp_v1_param_parse(g->shared_handle, it->param_id, utf8, &pv);
            int32_t trap = BLOOD_RT_LAST_TRAP_CODE();
            gui_shared_unlock(g);
            if (rc == BLOOD_OK && trap == 0 && isfinite(pv)) {
                target = pv;
                parsed = true;
            } else {
                char *endp = NULL;
                double d = strtod(utf8, &endp);
                if (endp != utf8 && isfinite(d)) {
                    target = d;
                    parsed = true;
                }
            }
        }
    }
    if (!parsed) return;
    (void)a11y_apply_param_val(self, it, target);
}

static BOOL imp_a11y_el_increment(id self, SEL _cmd) {
    (void)_cmd;
    BloodClapA11yItem *it = a11y_item_from_obj(self);
    return a11y_step_param(self, it, +1) ? YES : NO;
}

static BOOL imp_a11y_el_decrement(id self, SEL _cmd) {
    (void)_cmd;
    BloodClapA11yItem *it = a11y_item_from_obj(self);
    return a11y_step_param(self, it, -1) ? YES : NO;
}

static BOOL imp_a11y_el_press(id self, SEL _cmd) {
    (void)_cmd;
    BloodClapA11yItem *it = a11y_item_from_obj(self);
    if (!it || !it->gui || !it->is_checkbox) return NO;
    double cur = a11y_read_param_val(it);
    double next = (cur >= 0.5) ? it->min_val : it->max_val;
    return a11y_apply_param_val(self, it, next) ? YES : NO;
}

static BOOL imp_a11y_el_isSelectorAllowed(id self, SEL _cmd, SEL selector) {
    (void)_cmd;
    BloodClapA11yItem *it = a11y_item_from_obj(self);
    if (!it) return NO;
    if (selector == @selector(setAccessibilityValue:)
        || selector == @selector(accessibilityPerformIncrement)
        || selector == @selector(accessibilityPerformDecrement)
        || selector == @selector(setAccessibilityFocused:)) {
        return YES;
    }
    if (selector == @selector(accessibilityPerformPress)) {
        return it->is_checkbox ? YES : NO;
    }
    struct objc_super sup = { .receiver = self, .super_class = [NSAccessibilityElement class] };
    return ((BOOL (*)(struct objc_super *, SEL, SEL))objc_msgSendSuper)(&sup, _cmd, selector);
}

static void blood_a11y_ensure_class(void) {
    pthread_mutex_lock(&g_a11y_cls_mutex);
    if (g_a11y_el_cls == Nil) {
        pid_t pid = getpid();
        unsigned seq = atomic_fetch_add(&g_a11y_cls_seq, 1u);
        char ename[128];
        snprintf(
            ename,
            sizeof(ename),
            "BloodClapA11yParamEl_%s_%d_%u_%p",
            BLOOD_A11Y_STR(BLOOD_RT_PREFIX),
            (int)pid,
            seq,
            (void *)&g_a11y_cls_mutex
        );

        Class ec = objc_allocateClassPair([NSAccessibilityElement class], ename, 0);
        if (ec) {
            char sig_bool0[16];
            char sig_bool_sel[16];
            char sig_void_bool[16];
            char sig_rect0[64];
            snprintf(sig_bool0, sizeof(sig_bool0), "%s@:", @encode(BOOL));
            snprintf(sig_bool_sel, sizeof(sig_bool_sel), "%s@::", @encode(BOOL));
            snprintf(sig_void_bool, sizeof(sig_void_bool), "v@:%s", @encode(BOOL));
            snprintf(sig_rect0, sizeof(sig_rect0), "%s@:", @encode(NSRect));

            class_addMethod(ec, @selector(isAccessibilityElement), (IMP)imp_a11y_el_isElement, sig_bool0);
            class_addMethod(ec, @selector(accessibilityParent), (IMP)imp_a11y_el_parent, "@@:");
            class_addMethod(ec, @selector(accessibilityRole), (IMP)imp_a11y_el_role, "@@:");
            class_addMethod(ec, @selector(accessibilityRoleDescription), (IMP)imp_a11y_el_roleDescription, "@@:");
            class_addMethod(ec, @selector(accessibilityLabel), (IMP)imp_a11y_el_label, "@@:");
            class_addMethod(ec, @selector(accessibilityTitle), (IMP)imp_a11y_el_title, "@@:");
            class_addMethod(ec, @selector(accessibilityIdentifier), (IMP)imp_a11y_el_identifier, "@@:");
            class_addMethod(ec, @selector(accessibilityValue), (IMP)imp_a11y_el_value, "@@:");
            class_addMethod(ec, @selector(accessibilityValueDescription), (IMP)imp_a11y_el_valueDescription, "@@:");
            class_addMethod(ec, @selector(accessibilityMinValue), (IMP)imp_a11y_el_minValue, "@@:");
            class_addMethod(ec, @selector(accessibilityMaxValue), (IMP)imp_a11y_el_maxValue, "@@:");
            class_addMethod(ec, @selector(accessibilityFrame), (IMP)imp_a11y_el_frame, sig_rect0);
            class_addMethod(ec, @selector(isAccessibilityEnabled), (IMP)imp_a11y_el_isEnabled, sig_bool0);
            class_addMethod(ec, @selector(isAccessibilityFocused), (IMP)imp_a11y_el_isFocused, sig_bool0);
            class_addMethod(ec, @selector(setAccessibilityFocused:), (IMP)imp_a11y_el_setFocused, sig_void_bool);
            class_addMethod(ec, @selector(setAccessibilityValue:), (IMP)imp_a11y_el_setValue, "v@:@");
            class_addMethod(ec, @selector(accessibilityPerformIncrement), (IMP)imp_a11y_el_increment, sig_bool0);
            class_addMethod(ec, @selector(accessibilityPerformDecrement), (IMP)imp_a11y_el_decrement, sig_bool0);
            class_addMethod(ec, @selector(accessibilityPerformPress), (IMP)imp_a11y_el_press, sig_bool0);
            class_addMethod(ec, @selector(isAccessibilitySelectorAllowed:), (IMP)imp_a11y_el_isSelectorAllowed, sig_bool_sel);
            objc_registerClassPair(ec);
            g_a11y_el_cls = ec;
        }
    }
    pthread_mutex_unlock(&g_a11y_cls_mutex);
}

static NSArray *blood_a11y_ensure_children(BloodClapGuiMac *g) {
    if (!g) return @[];
    if (g->a11y_children) return g->a11y_children;

    blood_a11y_ensure_class();
    if (!g_a11y_el_cls) return @[];

#if BLOOD_CLAP_A11Y_HAS_MANIFEST
    const BloodPluginProfile *pr = a11y_resolve_profile(g->plugin_name);
#endif

    uint32_t count = 0u;
    bool use_gui_ids = (g->param_ids != NULL && g->param_count > 0u);
    if (use_gui_ids) {
        count = g->param_count;
    }
#if BLOOD_CLAP_A11Y_HAS_MANIFEST
    else if (pr && pr->params && pr->param_count > 0u) {
        count = pr->param_count;
    }
#endif
    else {
        count = blood_dsp_v1_param_count();
    }

    g->a11y_children = [[NSMutableArray alloc] initWithCapacity:count];
    if (count == 0u) {
        return g->a11y_children;
    }

    g->a11y_items = (BloodClapA11yItem *)calloc(count, sizeof(BloodClapA11yItem));
    if (!g->a11y_items) {
        return g->a11y_children;
    }
    g->a11y_count = count;

    for (uint32_t i = 0u; i < count; ++i) {
        BloodClapA11yItem *it = &g->a11y_items[i];
        it->gui = g;
        it->index = i;
        it->param_slot = use_gui_ids ? (int32_t)i : -1;

        uint32_t pid = i;
        if (use_gui_ids) {
            pid = g->param_ids[i];
        }
#if BLOOD_CLAP_A11Y_HAS_MANIFEST
        else if (pr && pr->params && i < pr->param_count) {
            pid = pr->params[i].id;
        }
#endif
        it->param_id = pid;
        it->min_val = 0.0;
        it->max_val = 1.0;
        it->def_val = 0.0;
        it->is_stepped = false;
        snprintf(it->name, sizeof(it->name), "Parameter %u", pid);
        snprintf(it->identifier, sizeof(it->identifier), "param_%u", pid);

#if BLOOD_CLAP_A11Y_HAS_MANIFEST
        const BloodParamMeta *pm = a11y_find_param_meta(pr, pid);
        if (pm) {
            it->min_val = pm->min_val;
            it->max_val = pm->max_val;
            it->def_val = pm->def_val;
            it->is_stepped = pm->is_stepped;
            if (pm->name && pm->name[0] != '\0') {
                snprintf(it->name, sizeof(it->name), "%s", pm->name);
            }
            if (pm->symbol && pm->symbol[0] != '\0') {
                snprintf(it->identifier, sizeof(it->identifier), "%s", pm->symbol);
            }
        }
#endif
        it->is_checkbox = it->is_stepped
            && (fabs(it->min_val - 0.0) < 1.0e-9)
            && (fabs(it->max_val - 1.0) < 1.0e-9);

        id el = [[g_a11y_el_cls alloc] init];
        if (el) {
            objc_setAssociatedObject(
                el,
                kA11yItemAssocKey,
                [NSValue valueWithPointer:it],
                OBJC_ASSOCIATION_RETAIN_NONATOMIC
            );
            [g->a11y_children addObject:el];
        }
    }

    return g->a11y_children;
}

static void blood_a11y_teardown(BloodClapGuiMac *g) {
    if (!g) return;
    if (g->a11y_children) {
        for (id el in g->a11y_children) {
            objc_setAssociatedObject(el, kA11yItemAssocKey, nil, OBJC_ASSOCIATION_ASSIGN);
        }
        [g->a11y_children removeAllObjects];
        g->a11y_children = nil;
    }
    free(g->a11y_items);
    g->a11y_items = NULL;
    g->a11y_count = 0u;
    g->a11y_focus_idx = -1;
}

static bool blood_a11y_handle_key_down(BloodClapGuiMac *g, NSEvent *ev) {
    if (!g || !ev) return false;
    NSEventModifierFlags flags = ev.modifierFlags;
    if ((flags & (NSEventModifierFlagCommand | NSEventModifierFlagControl | NSEventModifierFlagOption)) != 0) {
        return false;
    }

    /* Tab / Shift+Tab focus cycling across synthesized accessibilityChildren */
    if (ev.keyCode == 48) {
        NSArray *children = blood_a11y_ensure_children(g);
        NSUInteger n = [children count];
        if (n == 0u) return false;
        bool backward = (flags & NSEventModifierFlagShift) != 0;
        if (g->a11y_focus_idx < 0 || (NSUInteger)g->a11y_focus_idx >= n) {
            g->a11y_focus_idx = backward ? (int32_t)(n - 1u) : 0;
        } else if (backward) {
            g->a11y_focus_idx = (g->a11y_focus_idx == 0) ? (int32_t)(n - 1u) : (g->a11y_focus_idx - 1);
        } else {
            g->a11y_focus_idx = (int32_t)(((NSUInteger)g->a11y_focus_idx + 1u) % n);
        }
        id target = children[(NSUInteger)g->a11y_focus_idx];
        NSAccessibilityPostNotification(target, NSAccessibilityFocusedUIElementChangedNotification);
        return true;
    }

    /* Keyboard adjustment of the currently focused accessibility child */
    if (g->a11y_focus_idx >= 0 && g->a11y_children
        && (NSUInteger)g->a11y_focus_idx < [g->a11y_children count]) {
        id target = g->a11y_children[(NSUInteger)g->a11y_focus_idx];
        if (ev.keyCode == 126 || ev.keyCode == 124) { /* Up / Right */
            return imp_a11y_el_increment(target, @selector(accessibilityPerformIncrement)) ? true : false;
        }
        if (ev.keyCode == 125 || ev.keyCode == 123) { /* Down / Left */
            return imp_a11y_el_decrement(target, @selector(accessibilityPerformDecrement)) ? true : false;
        }
        if (ev.keyCode == 36 || ev.keyCode == 76) { /* Return / Enter on checkbox */
            return imp_a11y_el_press(target, @selector(accessibilityPerformPress)) ? true : false;
        }
        if (ev.keyCode == 53) { /* Escape clears child focus */
            g->a11y_focus_idx = -1;
            if (g->view) {
                NSAccessibilityPostNotification(g->view, NSAccessibilityFocusedUIElementChangedNotification);
            }
            return true;
        }
    }

    return false;
}

/* --- Dynamic BloodClapView container NSAccessibility IMPs --- */
static BOOL imp_gui_a11y_isElement(id self, SEL _cmd) {
    (void)self; (void)_cmd;
    return NO;
}

static NSAccessibilityRole imp_gui_a11y_role(id self, SEL _cmd) {
    (void)self; (void)_cmd;
    return NSAccessibilityGroupRole;
}

static NSString *imp_gui_a11y_label(id self, SEL _cmd) {
    (void)_cmd;
    BloodClapGuiMac *g = gui_from_obj(self);
    if (g && g->plugin_name[0] != '\0') {
        return [NSString stringWithUTF8String:g->plugin_name];
    }
    return @"Blood DSP Plugin";
}

static NSArray *imp_gui_a11y_children(id self, SEL _cmd) {
    (void)_cmd;
    BloodClapGuiMac *g = gui_from_obj(self);
    if (!g) return @[];
    return blood_a11y_ensure_children(g);
}

static id imp_gui_a11y_focusedElement(id self, SEL _cmd) {
    (void)_cmd;
    BloodClapGuiMac *g = gui_from_obj(self);
    if (g && g->a11y_focus_idx >= 0) {
        NSArray *children = blood_a11y_ensure_children(g);
        if ((NSUInteger)g->a11y_focus_idx < [children count]) {
            return children[(NSUInteger)g->a11y_focus_idx];
        }
    }
    return self;
}

static id imp_gui_a11y_hitTest(id self, SEL _cmd, NSPoint point) {
    (void)_cmd;
    BloodClapGuiMac *g = gui_from_obj(self);
    if (g) {
        NSArray *children = blood_a11y_ensure_children(g);
        for (id el in children) {
            NSRect r = imp_a11y_el_frame(el, @selector(accessibilityFrame));
            if (NSPointInRect(point, r)) {
                return el;
            }
        }
    }
    return self;
}

static void blood_a11y_register_view_methods(Class vc) {
    if (!vc) return;
    char sig_bool0[16];
    char sig_hit[64];
    snprintf(sig_bool0, sizeof(sig_bool0), "%s@:", @encode(BOOL));
    snprintf(sig_hit, sizeof(sig_hit), "@@:%s", @encode(NSPoint));

    class_addMethod(vc, @selector(isAccessibilityElement), (IMP)imp_gui_a11y_isElement, sig_bool0);
    class_addMethod(vc, @selector(accessibilityRole), (IMP)imp_gui_a11y_role, "@@:");
    class_addMethod(vc, @selector(accessibilityLabel), (IMP)imp_gui_a11y_label, "@@:");
    class_addMethod(vc, @selector(accessibilityChildren), (IMP)imp_gui_a11y_children, "@@:");
    class_addMethod(vc, @selector(accessibilityChildrenInNavigationOrder), (IMP)imp_gui_a11y_children, "@@:");
    class_addMethod(vc, @selector(accessibilityFocusedUIElement), (IMP)imp_gui_a11y_focusedElement, "@@:");
    class_addMethod(vc, @selector(accessibilityHitTest:), (IMP)imp_gui_a11y_hitTest, sig_hit);
}

#endif /* __APPLE__ */

#endif /* BLOOD_CLAP_A11Y_MACOS_H */
