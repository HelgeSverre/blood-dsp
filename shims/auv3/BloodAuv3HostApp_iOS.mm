/*
 * Blood DSP — Real Interactive iOS / iPadOS AUv3 Container Host App
 *
 * Hosts the embedded `PlugIns/<Name>.appex` Audio Unit v3 extension via
 * `AVAudioEngine` + `AVAudioUnit` + `requestViewControllerWithCompletionHandler:`,
 * giving live audio output, aspect-fitted full-screen touch UI (portrait &
 * landscape), and a one-tap chord audition button in the iOS Simulator or on device.
 */

#import <AVFoundation/AVFoundation.h>
#import <AudioToolbox/AudioToolbox.h>
#import <CoreAudioKit/CoreAudioKit.h>
#import <UIKit/UIKit.h>

#include <stdint.h>
#include <string.h>

#ifndef BLOOD_AUV3_HOST_NAME
#define BLOOD_AUV3_HOST_NAME "Blood DSP"
#endif
#ifndef BLOOD_AUV3_HOST_TYPE_STR
#define BLOOD_AUV3_HOST_TYPE_STR "aumu"
#endif
#ifndef BLOOD_AUV3_HOST_SUBT_STR
#define BLOOD_AUV3_HOST_SUBT_STR "Bldy"
#endif
#ifndef BLOOD_AUV3_HOST_MANU_STR
#define BLOOD_AUV3_HOST_MANU_STR "BlDs"
#endif

static FourCharCode blood_fourcc_from_str(const char *s) {
    if (!s || strlen(s) < 4u) return 0u;
    return ((FourCharCode)(uint8_t)s[0] << 24)
         | ((FourCharCode)(uint8_t)s[1] << 16)
         | ((FourCharCode)(uint8_t)s[2] << 8)
         | ((FourCharCode)(uint8_t)s[3]);
}

@interface BloodAuv3HostViewController : UIViewController
@end

@implementation BloodAuv3HostViewController {
    AVAudioEngine         *_engine;
    AVAudioUnit           *_avUnit;
    UIViewController      *_pluginVC;
    UIView                *_stageContainer;
    UILabel               *_statusLabel;
    UIButton              *_auditionBtn;
    NSLayoutConstraint    *_aspectConstraint;
    int                    _retryCount;
    BOOL                   _chordHeld;
}

- (void)viewDidLoad {
    [super viewDidLoad];
    self.view.backgroundColor = [UIColor colorWithRed:0.055 green:0.055 blue:0.068 alpha:1.0];

    /* Compact top bar */
    UIView *bar = [[UIView alloc] init];
    bar.translatesAutoresizingMaskIntoConstraints = NO;
    bar.backgroundColor = [UIColor colorWithRed:0.09 green:0.095 blue:0.115 alpha:1.0];
    [self.view addSubview:bar];

    UILabel *titleLbl = [[UILabel alloc] init];
    titleLbl.translatesAutoresizingMaskIntoConstraints = NO;
    titleLbl.text = [NSString stringWithFormat:@"%s · iOS AUv3", BLOOD_AUV3_HOST_NAME];
    titleLbl.font = [UIFont systemFontOfSize:14.0 weight:UIFontWeightBold];
    titleLbl.textColor = [UIColor colorWithRed:0.95 green:0.95 blue:0.97 alpha:1.0];
    [titleLbl setContentCompressionResistancePriority:UILayoutPriorityRequired forAxis:UILayoutConstraintAxisHorizontal];
    [titleLbl setContentHuggingPriority:UILayoutPriorityRequired forAxis:UILayoutConstraintAxisHorizontal];
    [bar addSubview:titleLbl];

    _statusLabel = [[UILabel alloc] init];
    _statusLabel.translatesAutoresizingMaskIntoConstraints = NO;
    _statusLabel.text = @"Loading AUv3…";
    _statusLabel.font = [UIFont monospacedSystemFontOfSize:11.5 weight:UIFontWeightMedium];
    _statusLabel.textColor = [UIColor colorWithRed:0.65 green:0.68 blue:0.75 alpha:1.0];
    [_statusLabel setContentCompressionResistancePriority:UILayoutPriorityDefaultLow forAxis:UILayoutConstraintAxisHorizontal];
    [_statusLabel setContentHuggingPriority:UILayoutPriorityDefaultLow forAxis:UILayoutConstraintAxisHorizontal];
    [bar addSubview:_statusLabel];

    UIButtonConfiguration *btnCfg = [UIButtonConfiguration filledButtonConfiguration];
    btnCfg.title = @"Hold Chord";
    btnCfg.baseBackgroundColor = [UIColor colorWithRed:0.86 green:0.12 blue:0.23 alpha:1.0];
    btnCfg.baseForegroundColor = [UIColor whiteColor];
    btnCfg.cornerStyle = UIButtonConfigurationCornerStyleSmall;
    btnCfg.contentInsets = NSDirectionalEdgeInsetsMake(5.0, 10.0, 5.0, 10.0);
    _auditionBtn = [UIButton buttonWithConfiguration:btnCfg primaryAction:nil];
    _auditionBtn.translatesAutoresizingMaskIntoConstraints = NO;
    [_auditionBtn setContentCompressionResistancePriority:UILayoutPriorityRequired forAxis:UILayoutConstraintAxisHorizontal];
    [_auditionBtn setContentHuggingPriority:UILayoutPriorityRequired forAxis:UILayoutConstraintAxisHorizontal];
    [_auditionBtn addTarget:self action:@selector(onChordDown:) forControlEvents:UIControlEventTouchDown];
    [_auditionBtn addTarget:self action:@selector(onChordUp:) forControlEvents:UIControlEventTouchUpInside | UIControlEventTouchUpOutside | UIControlEventTouchCancel];
    _auditionBtn.enabled = NO;
    [bar addSubview:_auditionBtn];

    _stageContainer = [[UIView alloc] init];
    _stageContainer.translatesAutoresizingMaskIntoConstraints = NO;
    _stageContainer.backgroundColor = [UIColor blackColor];
    _stageContainer.layer.cornerRadius = 8.0;
    _stageContainer.clipsToBounds = YES;
    [self.view addSubview:_stageContainer];

    UILayoutGuide *safe = self.view.safeAreaLayoutGuide;
    [NSLayoutConstraint activateConstraints:@[
        [bar.topAnchor constraintEqualToAnchor:safe.topAnchor],
        [bar.leadingAnchor constraintEqualToAnchor:self.view.leadingAnchor],
        [bar.trailingAnchor constraintEqualToAnchor:self.view.trailingAnchor],
        [bar.heightAnchor constraintEqualToConstant:40.0],

        [titleLbl.leadingAnchor constraintEqualToAnchor:safe.leadingAnchor constant:14.0],
        [titleLbl.centerYAnchor constraintEqualToAnchor:bar.centerYAnchor],

        [_statusLabel.leadingAnchor constraintEqualToAnchor:titleLbl.trailingAnchor constant:14.0],
        [_statusLabel.centerYAnchor constraintEqualToAnchor:bar.centerYAnchor],
        [_statusLabel.trailingAnchor constraintLessThanOrEqualToAnchor:_auditionBtn.leadingAnchor constant:-12.0],

        [_auditionBtn.trailingAnchor constraintEqualToAnchor:safe.trailingAnchor constant:-14.0],
        [_auditionBtn.centerYAnchor constraintEqualToAnchor:bar.centerYAnchor],

        [_stageContainer.centerXAnchor constraintEqualToAnchor:safe.centerXAnchor],
        [_stageContainer.centerYAnchor constraintEqualToAnchor:safe.centerYAnchor constant:20.0],
        [_stageContainer.leadingAnchor constraintGreaterThanOrEqualToAnchor:safe.leadingAnchor constant:6.0],
        [_stageContainer.trailingAnchor constraintLessThanOrEqualToAnchor:safe.trailingAnchor constant:-6.0],
        [_stageContainer.topAnchor constraintGreaterThanOrEqualToAnchor:bar.bottomAnchor constant:6.0],
        [_stageContainer.bottomAnchor constraintLessThanOrEqualToAnchor:safe.bottomAnchor constant:-6.0],
    ]];

    /* Soft-priority fill so aspect ratio fits maximally without clipping */
    NSLayoutConstraint *prefW = [_stageContainer.widthAnchor constraintEqualToAnchor:safe.widthAnchor constant:-12.0];
    prefW.priority = UILayoutPriorityDefaultHigh;
    NSLayoutConstraint *prefH = [_stageContainer.heightAnchor constraintEqualToAnchor:safe.heightAnchor constant:-52.0];
    prefH.priority = UILayoutPriorityDefaultHigh;
    prefW.active = YES;
    prefH.active = YES;

    [self loadEmbeddedAudioUnit];
}

- (void)loadEmbeddedAudioUnit {
    NSError *sessErr = nil;
    AVAudioSession *sess = [AVAudioSession sharedInstance];
    [sess setCategory:AVAudioSessionCategoryPlayback
          withOptions:AVAudioSessionCategoryOptionMixWithOthers
                error:&sessErr];
    [sess setActive:YES error:&sessErr];

    AudioComponentDescription desc;
    memset(&desc, 0, sizeof(desc));
    desc.componentType         = blood_fourcc_from_str(BLOOD_AUV3_HOST_TYPE_STR);
    desc.componentSubType      = blood_fourcc_from_str(BLOOD_AUV3_HOST_SUBT_STR);
    desc.componentManufacturer = blood_fourcc_from_str(BLOOD_AUV3_HOST_MANU_STR);

    __weak BloodAuv3HostViewController *weakSelf = self;
    [AVAudioUnit instantiateWithComponentDescription:desc
                                             options:0
                                   completionHandler:^(AVAudioUnit * _Nullable audioUnit, NSError * _Nullable error) {
        dispatch_async(dispatch_get_main_queue(), ^{
            BloodAuv3HostViewController *strongSelf = weakSelf;
            if (!strongSelf) return;
            if (!audioUnit || error) {
                if (strongSelf->_retryCount < 6) {
                    strongSelf->_retryCount++;
                    strongSelf->_statusLabel.text = [NSString stringWithFormat:@"Waiting for PlugInKit (%d)…", strongSelf->_retryCount];
                    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(0.5 * NSEC_PER_SEC)), dispatch_get_main_queue(), ^{
                        [strongSelf loadEmbeddedAudioUnit];
                    });
                    return;
                }
                strongSelf->_statusLabel.text = [NSString stringWithFormat:@"AUv3 load failed: %@", error.localizedDescription ?: @"not found"];
                return;
            }
            [strongSelf attachAudioUnit:audioUnit];
        });
    }];
}

- (void)attachAudioUnit:(AVAudioUnit *)audioUnit {
    _avUnit = audioUnit;
    _engine = [[AVAudioEngine alloc] init];
    [_engine attachNode:_avUnit];
    AVAudioFormat *stereo = [[AVAudioFormat alloc] initStandardFormatWithSampleRate:48000.0 channels:2];
    [_engine connect:_avUnit to:_engine.mainMixerNode format:stereo];
    [_engine connect:_engine.mainMixerNode to:_engine.outputNode format:stereo];

    NSError *startErr = nil;
    BOOL started = [_engine startAndReturnError:&startErr];
    NSUInteger pcount = _avUnit.AUAudioUnit.parameterTree.allParameters.count;
    if (started) {
        _statusLabel.text = [NSString stringWithFormat:@"Live · 48 kHz · %lu params", (unsigned long)pcount];
        _auditionBtn.enabled = YES;
    } else {
        _statusLabel.text = [NSString stringWithFormat:@"Audio start err: %@", startErr.localizedDescription ?: @"unknown"];
    }

    __weak BloodAuv3HostViewController *weakSelf = self;
    [_avUnit.AUAudioUnit requestViewControllerWithCompletionHandler:^(UIViewController * _Nullable vc) {
        dispatch_async(dispatch_get_main_queue(), ^{
            BloodAuv3HostViewController *strongSelf = weakSelf;
            if (!strongSelf) return;
            if (!vc) {
                strongSelf->_statusLabel.text = [strongSelf->_statusLabel.text stringByAppendingString:@" (no UI)"];
                return;
            }
            strongSelf->_pluginVC = vc;
            [strongSelf addChildViewController:vc];
            UIView *pv = vc.view;
            pv.translatesAutoresizingMaskIntoConstraints = NO;
            [strongSelf->_stageContainer addSubview:pv];
            [NSLayoutConstraint activateConstraints:@[
                [pv.topAnchor constraintEqualToAnchor:strongSelf->_stageContainer.topAnchor],
                [pv.bottomAnchor constraintEqualToAnchor:strongSelf->_stageContainer.bottomAnchor],
                [pv.leadingAnchor constraintEqualToAnchor:strongSelf->_stageContainer.leadingAnchor],
                [pv.trailingAnchor constraintEqualToAnchor:strongSelf->_stageContainer.trailingAnchor],
            ]];
            [vc didMoveToParentViewController:strongSelf];

            CGSize pref = vc.preferredContentSize;
            CGFloat aspect = (pref.width > 10.0 && pref.height > 10.0) ? (pref.width / pref.height) : (1280.0 / 760.0);
            if (strongSelf->_aspectConstraint) {
                strongSelf->_aspectConstraint.active = NO;
            }
            strongSelf->_aspectConstraint = [strongSelf->_stageContainer.widthAnchor
                constraintEqualToAnchor:strongSelf->_stageContainer.heightAnchor
                             multiplier:aspect];
            strongSelf->_aspectConstraint.active = YES;
            [strongSelf.view setNeedsLayout];
        });
    }];
}

- (void)sendMidiNote:(uint8_t)note velocity:(uint8_t)vel isOn:(BOOL)isOn {
    if (!_avUnit) return;
    AUScheduleMIDIEventBlock midiBlock = _avUnit.AUAudioUnit.scheduleMIDIEventBlock;
    if (!midiBlock) return;
    uint8_t bytes[3] = { (uint8_t)(isOn ? 0x90 : 0x80), note, vel };
    midiBlock(AUEventSampleTimeImmediate, 0, 3, bytes);
}

- (void)onChordDown:(id)sender {
    (void)sender;
    if (_chordHeld) return;
    _chordHeld = YES;
    [self sendMidiNote:60 velocity:105 isOn:YES];
    [self sendMidiNote:64 velocity:96  isOn:YES];
    [self sendMidiNote:67 velocity:96  isOn:YES];
    [self sendMidiNote:71 velocity:90  isOn:YES];
}

- (void)onChordUp:(id)sender {
    (void)sender;
    if (!_chordHeld) return;
    _chordHeld = NO;
    [self sendMidiNote:60 velocity:0 isOn:NO];
    [self sendMidiNote:64 velocity:0 isOn:NO];
    [self sendMidiNote:67 velocity:0 isOn:NO];
    [self sendMidiNote:71 velocity:0 isOn:NO];
}

- (BOOL)prefersStatusBarHidden {
    return YES;
}

@end

@interface BloodAuv3HostAppDelegate : UIResponder <UIApplicationDelegate>
@property (nonatomic, strong) UIWindow *window;
@end

@implementation BloodAuv3HostAppDelegate

- (BOOL)application:(UIApplication *)application didFinishLaunchingWithOptions:(NSDictionary *)launchOptions {
    (void)application;
    (void)launchOptions;
    CGRect bounds = [UIScreen mainScreen].bounds;
    self.window = [[UIWindow alloc] initWithFrame:bounds];
    self.window.rootViewController = [[BloodAuv3HostViewController alloc] init];
    [self.window makeKeyAndVisible];
    return YES;
}

@end

int main(int argc, char *argv[]) {
    @autoreleasepool {
        return UIApplicationMain(argc, argv, nil, NSStringFromClass([BloodAuv3HostAppDelegate class]));
    }
}
