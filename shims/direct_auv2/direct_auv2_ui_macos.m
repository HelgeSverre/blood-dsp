/*
 * Blood DSP — Phase-2 Direct C11 AUv2 Native macOS CocoaUI (`<AUCocoaUIBase>`)
 *
 * Implements Apple's `AUCocoaUIBase` protocol with prefix-unique Objective-C
 * factory and wrapper `NSView` class names (`BloodDirectAuViewFactory_<PREFIX>`
 * and `BloodDirectAuHostView_<PREFIX>`), attaches directly to the live AUv2
 * instance via `kBloodDirectAuUiBridgeProp`, hosts Blood's 2x Retina Canvas2D
 * UI (`blood_clap_gui_mac_create_ex`), resizes cleanly via `setFrameSize:`,
 * and forwards `UI -> DAW` parameter gestures via `AudioUnitSetParameter` +
 * `AUEventListenerNotify`.
 */

#ifdef __APPLE__

#define BLOOD_PLUGIN_PROFILE_TYPES_ONLY 1
#define BLOOD_DSP_V1_TYPES_ONLY         1

#import <AudioToolbox/AudioToolbox.h>
#import <AudioUnit/AUCocoaUIView.h>
#import <AudioUnit/AudioUnit.h>
#import <Cocoa/Cocoa.h>

#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "blood_clap_gui_macos.h"
#include "direct_auv2_ui_bridge.h"

static const BloodParamMeta *dau_ui_find_param(const BloodPluginProfile *pr, uint32_t id) {
    if (!pr || !pr->params || pr->param_count == 0u) return NULL;
    if (id < pr->param_count && pr->params[id].id == id) return &pr->params[id];
    for (uint32_t i = 0u; i < pr->param_count; ++i) {
        if (pr->params[i].id == id) return &pr->params[i];
    }
    return NULL;
}

@interface BLOOD_DAU_HOST_VIEW_CLS : NSView {
@private
    AudioUnit                 _audioUnit;
    const BloodPluginProfile *_profile;
    BloodClapGuiMac          *_gui;
    uint32_t                 *_paramIds;
    uint32_t                  _paramCount;
    uint32_t                  _logicalW;
    uint32_t                  _logicalH;
    BOOL                      _destroyed;
}
- (instancetype _Nullable)initWithAudioUnit:(AudioUnit)audioUnit bridge:(const BloodDirectAuUiBridge *)bridge;
- (void)handleGuiParamEvent:(uint32_t)kind paramId:(uint32_t)paramId value:(double)value;
- (void)cleanupGui;
@end

static void dau_ui_param_cb(void *user_data, uint32_t kind, uint32_t param_id, double value) {
    BLOOD_DAU_HOST_VIEW_CLS *hostView = (__bridge BLOOD_DAU_HOST_VIEW_CLS *)user_data;
    if (!hostView) return;
    [hostView handleGuiParamEvent:kind paramId:param_id value:value];
}

@implementation BLOOD_DAU_HOST_VIEW_CLS

- (instancetype _Nullable)initWithAudioUnit:(AudioUnit)audioUnit bridge:(const BloodDirectAuUiBridge *)bridge {
    if (!audioUnit || !bridge || bridge->shared_handle == 0u) return nil;
    self = [super initWithFrame:NSZeroRect];
    if (!self) return nil;

    _audioUnit = audioUnit;
    _profile   = bridge->profile;
    _destroyed = NO;

    if (_profile && _profile->param_count > 0u && _profile->params) {
        _paramCount = _profile->param_count;
        _paramIds = (uint32_t *)calloc(_paramCount, sizeof(uint32_t));
        if (!_paramIds) {
            [self cleanupGui];
            return nil;
        }
        for (uint32_t i = 0u; i < _paramCount; ++i) {
            _paramIds[i] = _profile->params[i].id;
        }
    }

    const char *pluginName = (_profile && _profile->name) ? _profile->name : "Blood DSP";
    _gui = blood_clap_gui_mac_create_ex(
        bridge->shared_handle,
        bridge->shared_mutex,
        pluginName,
        bridge->midi_push_fn,
        bridge->midi_push_ctx,
        _paramIds,
        _paramCount,
        dau_ui_param_cb,
        (__bridge void *)self
    );
    if (!_gui) {
        [self cleanupGui];
        return nil;
    }

    uint32_t lw = 800u, lh = 600u;
    if (!blood_clap_gui_mac_get_logical_size(_gui, &lw, &lh) || lw == 0u || lh == 0u) {
        (void)blood_clap_gui_mac_get_size(_gui, &lw, &lh);
    }
    if (lw == 0u) lw = 800u;
    if (lh == 0u) lh = 600u;
    _logicalW = lw;
    _logicalH = lh;

    [self setFrame:NSMakeRect(0.0, 0.0, (CGFloat)lw, (CGFloat)lh)];
    [self setAutoresizingMask:(NSViewWidthSizable | NSViewHeightSizable)];

    void *childPtr = blood_clap_gui_mac_get_view(_gui);
    if (!childPtr) {
        [self cleanupGui];
        return nil;
    }
    NSView *childView = (__bridge NSView *)childPtr;
    [childView setFrame:NSMakeRect(0.0, 0.0, (CGFloat)lw, (CGFloat)lh)];
    [childView setAutoresizingMask:NSViewNotSizable];
    [self addSubview:childView];

    return self;
}

- (BOOL)isFlipped {
    return YES;
}

- (void)setFrameSize:(NSSize)newSize {
    [super setFrameSize:newSize];
    if (_gui && !_destroyed && newSize.width >= 1.0 && newSize.height >= 1.0) {
        uint32_t w = (uint32_t)llround((double)newSize.width);
        uint32_t h = (uint32_t)llround((double)newSize.height);
        if (w < 1u) w = 1u;
        if (h < 1u) h = 1u;
        (void)blood_clap_gui_mac_set_size(_gui, w, h);
    }
}

- (void)viewWillMoveToSuperview:(NSView *)newSuperview {
    [super viewWillMoveToSuperview:newSuperview];
    if (newSuperview == nil) {
        [self cleanupGui];
    }
}

- (void)cleanupGui {
    if (_destroyed) return;
    _destroyed = YES;
    if (_gui) {
        blood_clap_gui_mac_destroy(_gui);
        _gui = NULL;
    }
    if (_paramIds) {
        free(_paramIds);
        _paramIds = NULL;
    }
    _paramCount = 0u;
    _audioUnit = NULL;
    _profile = NULL;
}

- (void)dealloc {
    [self cleanupGui];
}

- (void)handleGuiParamEvent:(uint32_t)kind paramId:(uint32_t)paramId value:(double)value {
    if (_destroyed || !_audioUnit) return;
    const BloodParamMeta *pm = dau_ui_find_param(_profile, paramId);
    double plain = value;
    if (pm) {
        if (!isfinite(plain)) plain = pm->def_val;
        if (plain < pm->min_val) plain = pm->min_val;
        if (plain > pm->max_val) plain = pm->max_val;
    } else if (!isfinite(plain)) {
        return;
    }

    AudioUnitEvent ev;
    memset(&ev, 0, sizeof(ev));
    ev.mArgument.mParameter.mAudioUnit   = _audioUnit;
    ev.mArgument.mParameter.mParameterID = (AudioUnitParameterID)paramId;
    ev.mArgument.mParameter.mScope       = kAudioUnitScope_Global;
    ev.mArgument.mParameter.mElement     = 0u;

    if (kind == BLOOD_CLAP_GUI_PARAM_GESTURE_BEGIN) {
        ev.mEventType = kAudioUnitEvent_BeginParameterChangeGesture;
        (void)AUEventListenerNotify(NULL, NULL, &ev);
    } else if (kind == BLOOD_CLAP_GUI_PARAM_VALUE) {
        (void)AudioUnitSetParameter(
            _audioUnit,
            (AudioUnitParameterID)paramId,
            kAudioUnitScope_Global,
            0u,
            (AudioUnitParameterValue)plain,
            0u
        );
        ev.mEventType = kAudioUnitEvent_ParameterValueChange;
        (void)AUEventListenerNotify(NULL, NULL, &ev);
    } else if (kind == BLOOD_CLAP_GUI_PARAM_GESTURE_END) {
        ev.mEventType = kAudioUnitEvent_EndParameterChangeGesture;
        (void)AUEventListenerNotify(NULL, NULL, &ev);
    }
}

@end

@interface BLOOD_DAU_FACTORY_CLS : NSObject <AUCocoaUIBase>
@end

@implementation BLOOD_DAU_FACTORY_CLS

- (unsigned)interfaceVersion {
    return 0u;
}

- (NSString *)description {
    return [NSString stringWithFormat:@"%s CocoaUI", BLOOD_DAU_FACTORY_CLS_NAME];
}

- (NSView * _Nullable)uiViewForAudioUnit:(AudioUnit)inAudioUnit withSize:(NSSize)inPreferredSize {
    (void)inPreferredSize;
    if (!inAudioUnit) return nil;

    BloodDirectAuUiBridge bridge;
    memset(&bridge, 0, sizeof(bridge));
    UInt32 sz = (UInt32)sizeof(bridge);
    OSStatus st = AudioUnitGetProperty(
        inAudioUnit,
        kBloodDirectAuUiBridgeProp,
        kAudioUnitScope_Global,
        0u,
        &bridge,
        &sz
    );
    if (st != noErr || sz < sizeof(bridge) || bridge.shared_handle == 0u) {
        return nil;
    }

    return [[BLOOD_DAU_HOST_VIEW_CLS alloc] initWithAudioUnit:inAudioUnit bridge:&bridge];
}

@end

#endif /* __APPLE__ */
