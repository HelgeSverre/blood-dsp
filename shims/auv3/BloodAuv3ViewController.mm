#import "BloodAuv3ViewController.h"
#import <TargetConditionals.h>

#if TARGET_OS_OSX
#include "blood_dsp_ui_v1.h"
#import "blood_ui_macos.h"

#define AUV3_GUI_MAX_CMDS 16384u
#define AUV3_GUI_MAX_SEGS 65536u
#define AUV3_GUI_MAX_TEXT 65536u
#elif TARGET_OS_IPHONE
#import <UIKit/UIKit.h>
#ifndef BLOOD_AUV3_NO_CANVAS
#import <QuartzCore/QuartzCore.h>
#include "blood_dsp_ui_v1.h"
#import "BloodAuv3View_iOS.h"

@interface BloodAuv3DisplayLinkProxy : NSObject
- (instancetype)initWithTarget:(id)target action:(SEL)action;
- (void)onDisplayLink:(CADisplayLink *)link;
@end

@implementation BloodAuv3DisplayLinkProxy {
    __weak id _target;
    SEL       _action;
}

- (instancetype)initWithTarget:(id)target action:(SEL)action {
    self = [super init];
    if (self) {
        _target = target;
        _action = action;
    }
    return self;
}

- (void)onDisplayLink:(CADisplayLink *)link {
    id t = _target;
    if (!t) {
        [link invalidate];
        return;
    }
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Warc-performSelector-leaks"
    [t performSelector:_action withObject:link];
#pragma clang diagnostic pop
}

@end
#endif
#endif

@implementation BloodAuv3ViewController {
    BloodAuv3AudioUnit *_audioUnit;
#if TARGET_OS_OSX
    uint32_t               _logicalW;
    uint32_t               _logicalH;
    BloodMacCanvasCtx     *_canvasCtx;
    BloodMacRetinaSurface *_surface;
    NSTimer               *_timer;
    BloodDrawCmdV1        *_cmds;
    BloodPathSegV1        *_segs;
    uint8_t               *_text;
#elif TARGET_OS_IPHONE && !defined(BLOOD_AUV3_NO_CANVAS)
    uint32_t               _logicalW;
    uint32_t               _logicalH;
    BloodAuv3View_iOS     *_canvasView;
    CADisplayLink         *_displayLink;
#endif
}

@synthesize audioUnit = _audioUnit;

- (AUAudioUnit *)createAudioUnitWithComponentDescription:(AudioComponentDescription)desc
                                                   error:(NSError **)error {
    self.audioUnit = [[BloodAuv3AudioUnit alloc] initWithComponentDescription:desc options:0 error:error];
    return self.audioUnit;
}

#if TARGET_OS_IPHONE && !defined(BLOOD_AUV3_NO_CANVAS)
- (void)setAudioUnit:(BloodAuv3AudioUnit *)audioUnit {
    _audioUnit = audioUnit;
    __weak BloodAuv3ViewController *weakSelf = self;
    dispatch_block_t bindBlock = ^{
        BloodAuv3ViewController *strongSelf = weakSelf;
        if (strongSelf && strongSelf.isViewLoaded) {
            [strongSelf bindAudioUnitToCanvasView];
        }
    };
    if ([NSThread isMainThread]) {
        bindBlock();
    } else {
        dispatch_async(dispatch_get_main_queue(), bindBlock);
    }
}

- (void)bindAudioUnitToCanvasView {
    if (!_canvasView) return;
    BloodAuv3AudioUnit *au = self.audioUnit;
    if (!au) {
        [_canvasView attachAudioUnit:nil];
        return;
    }
    uint32_t w = _logicalW > 0u ? _logicalW : 1040u;
    uint32_t h = _logicalH > 0u ? _logicalH : 600u;
    [au lockBloodShared];
    blood_dsp_v1_gui_size(au.bloodSharedHandle, &w, &h);
    [au unlockBloodShared];
    if (w > 0u && h > 0u) {
        _logicalW = w;
        _logicalH = h;
        self.preferredContentSize = CGSizeMake(static_cast<CGFloat>(w), static_cast<CGFloat>(h));
        [_canvasView configureLogicalWidth:w logicalHeight:h];
    }
    [_canvasView attachAudioUnit:au];
}

- (void)onDisplayLink:(CADisplayLink *)link {
    (void)link;
    [_canvasView pumpFrame];
}
#endif

- (void)dealloc {
#if TARGET_OS_OSX
    [_timer invalidate];
    _timer = nil;
    if (_surface) { blood_mac_surface_destroy(_surface); _surface = NULL; }
    if (_canvasCtx) { blood_mac_canvas_destroy(_canvasCtx); _canvasCtx = NULL; }
    free(_cmds);
    free(_segs);
    free(_text);
#elif TARGET_OS_IPHONE && !defined(BLOOD_AUV3_NO_CANVAS)
    [_displayLink invalidate];
    _displayLink = nil;
    [_canvasView attachAudioUnit:nil];
    _canvasView = nil;
#endif
}

- (void)viewDidLoad {
    [super viewDidLoad];
#if TARGET_OS_OSX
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

    _canvasCtx = blood_mac_canvas_create();
    _surface   = blood_mac_surface_create(_logicalW, _logicalH, 2.0f);
    self.view.wantsLayer = YES;
    __weak BloodAuv3ViewController *weakSelf = self;
    _timer = [NSTimer scheduledTimerWithTimeInterval:(1.0 / 60.0) repeats:YES block:^(__unused NSTimer *t) {
        [weakSelf pumpFrame];
    }];
    [self pumpFrame];
#elif TARGET_OS_IPHONE
    self.view.backgroundColor = [UIColor blackColor];
#ifndef BLOOD_AUV3_NO_CANVAS
    _logicalW = 1040u;
    _logicalH = 600u;
    if (self.audioUnit) {
        [self.audioUnit lockBloodShared];
        blood_dsp_v1_gui_size(self.audioUnit.bloodSharedHandle, &_logicalW, &_logicalH);
        [self.audioUnit unlockBloodShared];
    }
    self.preferredContentSize = CGSizeMake(static_cast<CGFloat>(_logicalW), static_cast<CGFloat>(_logicalH));

    CGRect initialFrame = CGRectIsEmpty(self.view.bounds)
        ? CGRectMake(0.0, 0.0, static_cast<CGFloat>(_logicalW), static_cast<CGFloat>(_logicalH))
        : self.view.bounds;
    _canvasView = [[BloodAuv3View_iOS alloc] initWithFrame:initialFrame
                                              logicalWidth:_logicalW
                                             logicalHeight:_logicalH];
    _canvasView.autoresizingMask = UIViewAutoresizingFlexibleWidth | UIViewAutoresizingFlexibleHeight;
    [self.view addSubview:_canvasView];

    BloodAuv3DisplayLinkProxy *proxy = [[BloodAuv3DisplayLinkProxy alloc] initWithTarget:self
                                                                                  action:@selector(onDisplayLink:)];
    _displayLink = [CADisplayLink displayLinkWithTarget:proxy selector:@selector(onDisplayLink:)];
    if (@available(iOS 15.0, *)) {
        _displayLink.preferredFrameRateRange = CAFrameRateRangeMake(60.0f, 120.0f, 120.0f);
    }
    [_displayLink addToRunLoop:[NSRunLoop mainRunLoop] forMode:NSRunLoopCommonModes];

    [self bindAudioUnitToCanvasView];
#else
    self.preferredContentSize = CGSizeMake(320.0, 120.0);
#endif
#endif
}

#if TARGET_OS_IPHONE && !defined(BLOOD_AUV3_NO_CANVAS)
- (void)viewDidLayoutSubviews {
    [super viewDidLayoutSubviews];
    if (_canvasView) {
        _canvasView.frame = self.view.bounds;
    }
}

- (void)viewWillAppear:(BOOL)animated {
    [super viewWillAppear:animated];
    _displayLink.paused = NO;
    [_canvasView pumpFrame];
}

- (void)viewWillDisappear:(BOOL)animated {
    [super viewWillDisappear:animated];
    _displayLink.paused = YES;
    [_canvasView endAllParameterGestures];
}
#endif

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
