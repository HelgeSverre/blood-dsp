#import "BloodAuv3ViewController.h"
#include "blood_dsp_ui_v1.h"
#import <TargetConditionals.h>

#if TARGET_OS_OSX
#import "blood_ui_macos.h"
#endif

#define AUV3_GUI_MAX_CMDS 16384u
#define AUV3_GUI_MAX_SEGS 65536u
#define AUV3_GUI_MAX_TEXT 65536u

@implementation BloodAuv3ViewController {
    uint32_t _logicalW;
    uint32_t _logicalH;
#if TARGET_OS_OSX
    BloodMacCanvasCtx     *_canvasCtx;
    BloodMacRetinaSurface *_surface;
    NSTimer               *_timer;
#endif
    BloodDrawCmdV1        *_cmds;
    BloodPathSegV1        *_segs;
    uint8_t               *_text;
}

- (AUAudioUnit *)createAudioUnitWithComponentDescription:(AudioComponentDescription)desc
                                                   error:(NSError **)error {
    self.audioUnit = [[BloodAuv3AudioUnit alloc] initWithComponentDescription:desc options:0 error:error];
    return self.audioUnit;
}

- (void)dealloc {
#if TARGET_OS_OSX
    [_timer invalidate];
    _timer = nil;
    if (_surface) { blood_mac_surface_destroy(_surface); _surface = NULL; }
    if (_canvasCtx) { blood_mac_canvas_destroy(_canvasCtx); _canvasCtx = NULL; }
#endif
    free(_cmds);
    free(_segs);
    free(_text);
}

- (void)viewDidLoad {
    [super viewDidLoad];
    _logicalW = 1040u;
    _logicalH = 600u;
    if (self.audioUnit) {
        [self.audioUnit lockBloodShared];
        blood_dsp_v1_gui_size(self.audioUnit.bloodSharedHandle, &_logicalW, &_logicalH);
        [self.audioUnit unlockBloodShared];
    }
    self.preferredContentSize = CGSizeMake((CGFloat)_logicalW, (CGFloat)_logicalH);
    _cmds = (BloodDrawCmdV1 *)calloc(AUV3_GUI_MAX_CMDS, sizeof(BloodDrawCmdV1));
    _segs = (BloodPathSegV1 *)calloc(AUV3_GUI_MAX_SEGS, sizeof(BloodPathSegV1));
    _text = (uint8_t *)calloc(AUV3_GUI_MAX_TEXT, 1);

#if TARGET_OS_OSX
    _canvasCtx = blood_mac_canvas_create();
    _surface   = blood_mac_surface_create(_logicalW, _logicalH, 2.0f);
    self.view.wantsLayer = YES;
    __weak BloodAuv3ViewController *weakSelf = self;
    _timer = [NSTimer scheduledTimerWithTimeInterval:(1.0 / 60.0) repeats:YES block:^(__unused NSTimer *t) {
        [weakSelf pumpFrame];
    }];
    [self pumpFrame];
#endif
}

#if TARGET_OS_OSX
- (void)pumpFrame {
    if (!self.audioUnit || !_canvasCtx || !_surface) return;
    uint32_t cl = 0u, sl = 0u, tl = 0u, cur = 0u;
    [self.audioUnit lockBloodShared];
    int32_t rc = blood_dsp_v1_gui_build_canvas(
        self.audioUnit.bloodSharedHandle,
        _cmds, AUV3_GUI_MAX_CMDS, &cl,
        _segs, AUV3_GUI_MAX_SEGS, &sl,
        _text, AUV3_GUI_MAX_TEXT, &tl,
        &cur
    );
    [self.audioUnit unlockBloodShared];
    if (rc > 0 && cl > 0u) {
        blood_mac_surface_update(_surface, _canvasCtx, _cmds, cl, _segs, sl, _text, tl);
        CGImageRef img = blood_mac_surface_create_image(_surface);
        if (img) {
            self.view.layer.contents = (__bridge id)img;
            self.view.layer.contentsScale = 2.0;
            CGImageRelease(img);
        }
    }
}
#endif

@end
