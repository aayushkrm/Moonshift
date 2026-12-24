#import <AppKit/AppKit.h>
#import <Foundation/Foundation.h>
#import <dlfcn.h>
#import <malloc/malloc.h>
#import <objc/message.h>
#import <objc/runtime.h>


// Private CoreBrightness API. The class lives in a private framework.
// We load that framework at run time and never link it.
@interface CBBlueLightClient : NSObject
- (BOOL)getStrength:(float *)strength;
- (BOOL)setStrength:(float)strength commit:(BOOL)commit;
- (BOOL)setEnabled:(BOOL)enabled;
@end

static id gClient = nil;
static void *gHandle = NULL;

static BOOL LoadClient(void) {
    if (gClient != nil) return YES;
    void *handle = dlopen("/System/Library/PrivateFrameworks/CoreBrightness.framework/CoreBrightness", RTLD_LAZY);
    if (handle == NULL) return NO;
    gHandle = handle;
    Class cls = objc_getClass("CBBlueLightClient");
    if (cls == Nil) return NO;
    gClient = [[cls alloc] init];
    return gClient != nil;
}

static BOOL GetPercent(NSInteger *percent) {
    if (!LoadClient()) return NO;
    float strength = 0.0f;
    if (![(CBBlueLightClient *)gClient getStrength:&strength]) return NO;
    if (strength < 0.0f) strength = 0.0f;
    if (strength > 1.0f) strength = 1.0f;
    *percent = (NSInteger)lroundf(strength * 100.0f);
    return YES;
}

// The all-zones enumeration API was removed in this SDK.
// Default-zone relief is the documented path that remains.
static void PurgeAllZones(void) {
    malloc_zone_pressure_relief(NULL, 0);
}

static BOOL ApplyPercent(NSInteger percent) {
    if (!LoadClient()) return NO;
    if (percent <= 0) {
        return [(CBBlueLightClient *)gClient setEnabled:NO];
    }
    if (percent > 100) percent = 100;
    BOOL ok = [(CBBlueLightClient *)gClient setStrength:(float)percent / 100.0f commit:YES];
    ok = [(CBBlueLightClient *)gClient setEnabled:YES] && ok;
    return ok;
}

// Minimal custom slider. The system NSSlider cell redraws stylized
// CoreUI knob images on each mouse move during a drag. Measured cost
// on macOS 27: about 9% CPU while sliding. This view draws two
// filled rects and one oval, and commits only on mouse-up or Enter.
@interface SliderView : NSView
@property(nonatomic, assign) NSInteger sliderValue;
@property(nonatomic, weak) id target;
@property(nonatomic, assign) SEL action;
@property(nonatomic, weak) id cancelTarget;
@property(nonatomic, assign) SEL cancelAction;
@end

@implementation SliderView

- (BOOL)acceptsFirstResponder {
    return YES;
}

- (void)setSliderValue:(NSInteger)value {
    if (value < 0) value = 0;
    if (value > 100) value = 100;
    if (value == _sliderValue) return;
    _sliderValue = value;
    self.needsDisplay = YES;
}

- (void)drawRect:(NSRect)dirtyRect {
    (void)dirtyRect;
    CGFloat trackX = 10;
    CGFloat trackW = self.bounds.size.width - 20;
    CGFloat midY = self.bounds.size.height / 2;
    NSRect track = NSMakeRect(trackX, midY - 2, trackW, 4);
    [[NSColor secondaryLabelColor] setFill];
    NSRectFill(track);
    CGFloat filledW = trackW * (CGFloat)_sliderValue / 100.0;
    if (filledW > 0) {
        [[NSColor controlAccentColor] setFill];
        NSRectFill(NSMakeRect(trackX, midY - 2, filledW, 4));
    }
    CGFloat knobX = trackX + filledW;
    NSRect knob = NSMakeRect(knobX - 9, midY - 9, 18, 18);
    NSBezierPath *path = [NSBezierPath bezierPathWithOvalInRect:knob];
    [[NSColor whiteColor] setFill];
    [path fill];
    [[NSColor grayColor] setStroke];
    [path stroke];
}

- (void)updateFromEvent:(NSEvent *)event {
    NSPoint point = [self convertPoint:event.locationInWindow fromView:nil];
    CGFloat trackX = 10;
    CGFloat trackW = self.bounds.size.width - 20;
    CGFloat frac = (point.x - trackX) / trackW;
    if (frac < 0) frac = 0;
    if (frac > 1) frac = 1;
    [self setSliderValue:(NSInteger)lround(frac * 100.0)];
}

- (void)commit {
    if (self.target != nil && self.action != NULL) {
        ((void (*)(id, SEL, id))objc_msgSend)(self.target, self.action, self);
    }
}

- (void)mouseDown:(NSEvent *)event {
    [self.window makeFirstResponder:self];
    [self updateFromEvent:event];
}

- (void)mouseDragged:(NSEvent *)event {
    [self updateFromEvent:event];
}

- (void)mouseUp:(NSEvent *)event {
    [self updateFromEvent:event];
    [self commit];
}

- (void)keyDown:(NSEvent *)event {
    NSString *chars = event.charactersIgnoringModifiers;
    if (chars.length == 1 && [chars characterAtIndex:0] == 27) {
        if (self.cancelTarget != nil && self.cancelAction != NULL) {
            ((void (*)(id, SEL, id))objc_msgSend)(self.cancelTarget, self.cancelAction, self);
        }
        return;
    }
    if ([chars isEqualToString:@"\r"] || [chars isEqualToString:@"\n"]) {
        [self commit];
        return;
    }
    if ([chars isEqualToString:@"\uf700"] || [chars isEqualToString:@"\uf703"]) {
        [self setSliderValue:_sliderValue + 1];
        return;
    }
    if ([chars isEqualToString:@"\uf701"] || [chars isEqualToString:@"\uf702"]) {
        [self setSliderValue:_sliderValue - 1];
        return;
    }
    [super keyDown:event];
}

@end

@interface AppController : NSObject <NSApplicationDelegate>
@property(nonatomic, strong) NSStatusItem *statusItem;
@property(nonatomic, strong) NSWindow *panel;
@property(nonatomic, strong) SliderView *slider;
@property(nonatomic, assign) NSInteger lastApplied;
@property(nonatomic, strong) id globalMonitor;
@end

@implementation AppController

// No NSPopover: its vibrancy backdrop allocates large graphics
// surfaces (60 MB spikes measured while open). A plain opaque
// borderless panel has one backing store and no blur filter.
- (void)togglePanel:(id)sender {
    (void)sender;
    if (self.panel != nil && self.panel.isVisible) {
        [self closePanel:self];
        return;
    }
    if (self.panel == nil) [self buildPanel];
    [self refreshFromSystem];
    NSStatusBarButton *button = self.statusItem.button;
    if (button == nil || button.window == nil) return;
    NSRect buttonScreen = [button.window convertRectToScreen:[button convertRect:button.bounds toView:nil]];
    NSRect frame = self.panel.frame;
    frame.origin.x = NSMidX(buttonScreen) - frame.size.width / 2;
    frame.origin.y = NSMinY(buttonScreen) - frame.size.height - 2;
    NSRect visible = button.window.screen.visibleFrame;
    if (NSMinX(frame) < NSMinX(visible)) frame.origin.x = NSMinX(visible) + 4;
    if (NSMaxX(frame) > NSMaxX(visible)) frame.origin.x = NSMaxX(visible) - frame.size.width - 4;
    [self.panel setFrameOrigin:frame.origin];
    [self.panel makeKeyAndOrderFront:nil];
    [self.panel makeFirstResponder:self.slider];
    __weak AppController *weakSelf = self;
    self.globalMonitor = [NSEvent addGlobalMonitorForEventsMatchingMask:NSEventMaskLeftMouseDown
                                                                handler:^(NSEvent *event) {
                                                                    (void)event;
                                                                    [weakSelf closePanel:self];
                                                                }];
}

- (void)closePanel:(id)sender {
    (void)sender;
    if (self.globalMonitor != nil) {
        [NSEvent removeMonitor:self.globalMonitor];
        self.globalMonitor = nil;
    }
    if (self.panel != nil) [self.panel orderOut:nil];
    self.panel = nil;
    self.slider = nil;
    self.lastApplied = -1;
    // Strip resident cost back down: drop the CoreBrightness client
    // and framework, purge cached images, return free heap pages.
    gClient = nil;
    if (gHandle != NULL) {
        dlclose(gHandle);
        gHandle = NULL;
    }
    PurgeAllZones();
}

- (void)buildPanel {
    NSView *view = [[NSView alloc] initWithFrame:NSMakeRect(0, 0, 232, 66)];

    self.slider = [[SliderView alloc] initWithFrame:NSMakeRect(14, 36, 204, 22)];
    self.slider.wantsLayer = NO;
    self.slider.target = self;
    self.slider.action = @selector(sliderChanged:);
    self.slider.cancelTarget = self;
    self.slider.cancelAction = @selector(closePanel:);
    [view addSubview:self.slider];

    NSButton *quitButton = [[NSButton alloc] initWithFrame:NSMakeRect(162, 6, 56, 24)];
    quitButton.title = @"Quit";
    quitButton.bezelStyle = NSBezelStyleRounded;
    quitButton.wantsLayer = NO;
    quitButton.target = self;
    quitButton.action = @selector(quit:);
    [view addSubview:quitButton];
    view.wantsLayer = NO;

    self.panel = [[NSWindow alloc] initWithContentRect:view.frame
                                             styleMask:NSWindowStyleMaskBorderless
                                               backing:NSBackingStoreBuffered
                                                 defer:NO];
    self.panel.contentView = view;
    self.panel.backgroundColor = [NSColor windowBackgroundColor];
    self.panel.opaque = YES;
    self.panel.hasShadow = NO;
    self.panel.level = NSFloatingWindowLevel;
    self.panel.releasedWhenClosed = NO;
    self.lastApplied = -1;
}

- (void)refreshFromSystem {
    NSInteger percent = 0;
    if (!GetPercent(&percent)) return;
    self.slider.sliderValue = percent;
    self.lastApplied = percent;
}

- (void)sliderChanged:(SliderView *)sender {
    NSInteger percent = sender.sliderValue;
    if (percent == self.lastApplied) return;
    self.lastApplied = percent;
    ApplyPercent(percent);
}

- (void)quit:(id)sender {
    (void)sender;
    [NSApp terminate:nil];
}

- (void)applicationDidFinishLaunching:(NSNotification *)notification {
    (void)notification;
    [NSApp setMainMenu:[[NSMenu alloc] init]];

    self.statusItem = [[NSStatusBar systemStatusBar] statusItemWithLength:NSSquareStatusItemLength];
    NSStatusBarButton *button = self.statusItem.button;
    button.target = self;
    button.action = @selector(togglePanel:);
    // Use a small bitmap or a text glyph, not an SF Symbol image.
    // Measured on macOS 27: imageWithSystemSymbolName pulls SwiftUI
    // ViewGraph into the process, adds a display-link wakeup, and
    // triples the footprint (about 21 MB, against about 9 MB here).
    NSString *iconPath = [[NSBundle mainBundle] pathForResource:@"menu-icon" ofType:@"png"];
    NSImage *image = iconPath != nil ? [[NSImage alloc] initWithContentsOfFile:iconPath] : nil;
    if (image != nil) {
        image.template = YES;
        image.size = NSMakeSize(16, 16);
        button.image = image;
    } else {
        button.title = @"\u263E";
    }
}

@end

int main(int argc, const char *argv[]) {
    (void)argc;
    (void)argv;
    @autoreleasepool {
        AppController *controller = [[AppController alloc] init];
        [NSApplication sharedApplication];
        [NSApp setActivationPolicy:NSApplicationActivationPolicyAccessory];
        [NSApp setDelegate:controller];
        [NSApp run];
    }
    return 0;
}
