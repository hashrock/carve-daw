// Carve Core Probe: the smallest iPad host for carve-core's player. It
// answers one question -- does the Rust engine play in real time on the
// iPad, and how hard does it work -- so the UI is buttons and numbers.
//
// Everything audio is in the Rust static library (include/carve_core.h);
// this file only sets up the audio session and draws status.

#import <UIKit/UIKit.h>
#import <AVFoundation/AVFoundation.h>

#include "carve_core.h"

static NSArray<NSString*>* songNames (void)
{
    return @[ @"all-demo", @"wavetable-demo", @"drums-demo", @"test-tone" ];
}

static NSString* songText (NSString* name)
{
    NSString* path = [[NSBundle mainBundle] pathForResource: name ofType: @"json"];
    return [NSString stringWithContentsOfFile: path encoding: NSUTF8StringEncoding error: nil];
}

@interface ProbeViewController : UIViewController
@end

@implementation ProbeViewController
{
    CarvePlayer* player;
    UILabel* statusLabel;
    UILabel* logLabel;
    UISegmentedControl* songPicker;
    UISegmentedControl* bufferPicker;
    UISwitch* loopSwitch;
    UISwitch* stressSwitch;
    UIButton* playButton;
    NSTimer* timer;
    double worstLoad;
    int swaps;
    CFTimeInterval lastSwap;

    // Scripted runs (launch arguments), so a measurement needs no tapping:
    //   --autoplay <song> [--buffer N] [--stress] [--seconds S]
    // Status goes to stdout, which `devicectl ... launch --console` shows.
    BOOL scripted;
    double scriptSeconds;
    CFTimeInterval scriptStart, lastPrint;
}

- (void) viewDidLoad
{
    [super viewDidLoad];
    self.view.backgroundColor = UIColor.systemBackgroundColor;

    UILabel* title = [UILabel new];
    title.text = @"carve-core (Rust) on iPad";
    title.font = [UIFont boldSystemFontOfSize: 28];

    playButton = [UIButton buttonWithType: UIButtonTypeSystem];
    playButton.titleLabel.font = [UIFont systemFontOfSize: 28];
    [playButton setTitle: @"▶︎ Play" forState: UIControlStateNormal];
    [playButton addTarget: self action: @selector (togglePlay) forControlEvents: UIControlEventTouchUpInside];

    UIButton* rewind = [UIButton buttonWithType: UIButtonTypeSystem];
    rewind.titleLabel.font = [UIFont systemFontOfSize: 28];
    [rewind setTitle: @"⏮ Start" forState: UIControlStateNormal];
    [rewind addTarget: self action: @selector (rewind) forControlEvents: UIControlEventTouchUpInside];

    songPicker = [[UISegmentedControl alloc] initWithItems: songNames()];
    songPicker.selectedSegmentIndex = 0;
    [songPicker addTarget: self action: @selector (songChanged) forControlEvents: UIControlEventValueChanged];

    // Reopening the device is the only way to change its buffer.
    bufferPicker = [[UISegmentedControl alloc] initWithItems: @[ @"default", @"64", @"128", @"256", @"512" ]];
    bufferPicker.selectedSegmentIndex = 0;
    [bufferPicker addTarget: self action: @selector (reopen) forControlEvents: UIControlEventValueChanged];

    loopSwitch = [UISwitch new];
    [loopSwitch addTarget: self action: @selector (loopChanged) forControlEvents: UIControlEventValueChanged];
    stressSwitch = [UISwitch new];

    statusLabel = [UILabel new];
    statusLabel.font = [UIFont monospacedDigitSystemFontOfSize: 20 weight: UIFontWeightRegular];
    statusLabel.numberOfLines = 0;

    logLabel = [UILabel new];
    logLabel.font = [UIFont systemFontOfSize: 15];
    logLabel.textColor = UIColor.secondaryLabelColor;
    logLabel.numberOfLines = 0;

    UIStackView* transport = [[UIStackView alloc] initWithArrangedSubviews: @[ playButton, rewind ]];
    transport.spacing = 32;

    UIStackView* (^row) (NSString*, UIView*) = ^(NSString* label, UIView* control) {
        UILabel* l = [UILabel new];
        l.text = label;
        UIStackView* s = [[UIStackView alloc] initWithArrangedSubviews: @[ l, control ]];
        s.spacing = 12;
        s.alignment = UIStackViewAlignmentCenter;
        return s;
    };

    UIStackView* stack = [[UIStackView alloc] initWithArrangedSubviews: @[
        title, transport, row (@"Song", songPicker), row (@"Buffer", bufferPicker),
        row (@"Loop first 2 s", loopSwitch), row (@"Swap song every 0.5 s (stress)", stressSwitch),
        statusLabel, logLabel ]];
    stack.axis = UILayoutConstraintAxisVertical;
    stack.spacing = 20;
    stack.alignment = UIStackViewAlignmentLeading;
    stack.translatesAutoresizingMaskIntoConstraints = NO;
    [self.view addSubview: stack];
    [NSLayoutConstraint activateConstraints: @[
        [stack.leadingAnchor constraintEqualToAnchor: self.view.safeAreaLayoutGuide.leadingAnchor constant: 40],
        [stack.trailingAnchor constraintLessThanOrEqualToAnchor: self.view.safeAreaLayoutGuide.trailingAnchor constant: -40],
        [stack.topAnchor constraintEqualToAnchor: self.view.safeAreaLayoutGuide.topAnchor constant: 40] ]];

    // Playback: sound with the silent switch on, and in the background.
    NSError* error = nil;
    [[AVAudioSession sharedInstance] setCategory: AVAudioSessionCategoryPlayback error: &error];
    [[AVAudioSession sharedInstance] setActive: YES error: &error];

    NSArray<NSString*>* args = NSProcessInfo.processInfo.arguments;
    NSUInteger i = [args indexOfObject: @"--autoplay"];
    if (i != NSNotFound && i + 1 < args.count)
    {
        scripted = YES;
        NSUInteger song = [songNames() indexOfObject: args[i + 1]];
        songPicker.selectedSegmentIndex = song == NSNotFound ? 0 : (NSInteger) song;
        NSUInteger b = [args indexOfObject: @"--buffer"];
        if (b != NSNotFound && b + 1 < args.count)
        {
            NSUInteger seg = [@[ @"0", @"64", @"128", @"256", @"512" ] indexOfObject: args[b + 1]];
            bufferPicker.selectedSegmentIndex = seg == NSNotFound ? 0 : (NSInteger) seg;
        }
        stressSwitch.on = [args containsObject: @"--stress"];
        NSUInteger t = [args indexOfObject: @"--seconds"];
        scriptSeconds = (t != NSNotFound && t + 1 < args.count) ? args[t + 1].doubleValue : 20.0;
    }

    [self reopen];
    if (scripted && player != NULL)
    {
        carve_player_play (player);
        scriptStart = CACurrentMediaTime();
    }
    timer = [NSTimer scheduledTimerWithTimeInterval: 0.25 target: self selector: @selector (tick) userInfo: nil repeats: YES];
}

- (NSString*) currentSong
{
    return songText (songNames()[(NSUInteger) songPicker.selectedSegmentIndex]);
}

- (void) log: (NSString*) text
{
    logLabel.text = text;
    if (scripted)
    {
        printf ("%s\n", text.UTF8String);
        fflush (stdout);
    }
}

- (void) reopen
{
    BOOL wasPlaying = NO;
    if (player != NULL)
    {
        CarveStatus st;
        carve_player_status (player, &st);
        wasPlaying = st.playing != 0;
        carve_player_close (player);
        player = NULL;
    }

    static const uint32_t sizes[] = { 0, 64, 128, 256, 512 };
    char err[512] = { 0 };
    CFTimeInterval t0 = CACurrentMediaTime();
    player = carve_player_open (self.currentSong.UTF8String, sizes[bufferPicker.selectedSegmentIndex], err, sizeof (err));

    if (player == NULL)
    {
        [self log: [NSString stringWithFormat: @"open failed: %s", err]];
        return;
    }

    [self log: [NSString stringWithFormat: @"device opened and song prepared in %.0f ms", (CACurrentMediaTime() - t0) * 1000.0]];
    worstLoad = 0;
    [self loopChanged];
    if (wasPlaying)
        carve_player_play (player);
}

- (void) togglePlay
{
    CarveStatus st;
    if (carve_player_status (player, &st) != 0)
        return;
    st.playing ? carve_player_stop (player) : carve_player_play (player);
}

- (void) rewind
{
    carve_player_seek (player, 0);
}

- (void) loopChanged
{
    carve_player_set_loop (player, 0, loopSwitch.on ? 2.0 : 0.0);
}

- (void) swapSong
{
    char err[512] = { 0 };
    CFTimeInterval t0 = CACurrentMediaTime();
    if (carve_player_load (player, self.currentSong.UTF8String, err, sizeof (err)) != 0)
        [self log: [NSString stringWithFormat: @"load failed: %s", err]];
    else
        [self log: [NSString stringWithFormat: @"song swapped while playing, prepared in %.0f ms (%d swaps)", (CACurrentMediaTime() - t0) * 1000.0, ++swaps]];
}

- (void) songChanged
{
    [self swapSong];
}

- (void) tick
{
    if (player == NULL)
        return;

    if (stressSwitch.on && CACurrentMediaTime() - lastSwap > 0.5)
    {
        lastSwap = CACurrentMediaTime();
        [self swapSong];
    }

    CarveStatus st;
    if (carve_player_status (player, &st) != 0)
        return;

    worstLoad = MAX (worstLoad, st.peak_load);
    [playButton setTitle: st.playing ? @"■ Stop" : @"▶︎ Play" forState: UIControlStateNormal];
    AVAudioSession* session = [AVAudioSession sharedInstance];
    statusLabel.text = [NSString stringWithFormat:
        @"%@  %6.2f s / %.2f s\n"
         "rate %.0f Hz   buffer %u frames (%.1f ms)   session IO %.1f ms\n"
         "peak load %5.1f %%   worst %5.1f %%\n"
         "callbacks %llu   overruns %llu   device errors %llu",
        st.playing ? @"▶︎" : @"■", st.position_seconds, st.end_seconds,
        st.sample_rate, st.buffer_frames, st.buffer_frames / st.sample_rate * 1000.0, session.IOBufferDuration * 1000.0,
        st.peak_load * 100.0, worstLoad * 100.0,
        st.callbacks, st.overruns, st.device_errors];

    if (scripted && CACurrentMediaTime() - lastPrint >= 1.0)
    {
        lastPrint = CACurrentMediaTime();
        printf ("%6.2f s  rate %.0f  buffer %u  peak %5.1f%%  worst %5.1f%%  callbacks %llu  overruns %llu  errors %llu\n",
                st.position_seconds, st.sample_rate, st.buffer_frames, st.peak_load * 100.0, worstLoad * 100.0,
                st.callbacks, st.overruns, st.device_errors);
        fflush (stdout);
    }
    if (scripted && CACurrentMediaTime() - scriptStart >= scriptSeconds)
    {
        printf ("done: worst peak load %.1f%%, overruns %llu, device errors %llu, swaps %d\n", worstLoad * 100.0, st.overruns, st.device_errors, swaps);
        fflush (stdout);
        carve_player_close (player);
        player = NULL;
        exit (0);
    }
}

@end

//==============================================================================
@interface ProbeAppDelegate : UIResponder <UIApplicationDelegate>
@property (strong, nonatomic) UIWindow* window;
@end

@implementation ProbeAppDelegate

- (BOOL) application: (UIApplication*) app didFinishLaunchingWithOptions: (NSDictionary*) options
{
    self.window = [[UIWindow alloc] initWithFrame: UIScreen.mainScreen.bounds];
    self.window.rootViewController = [ProbeViewController new];
    [self.window makeKeyAndVisible];
    return YES;
}

@end

int main (int argc, char* argv[])
{
    @autoreleasepool
    {
        return UIApplicationMain (argc, argv, nil, NSStringFromClass ([ProbeAppDelegate class]));
    }
}
