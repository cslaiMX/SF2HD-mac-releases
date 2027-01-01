#import <AppKit/AppKit.h>
#import <AudioToolbox/AudioToolbox.h>
#import <GameController/GameController.h>
#import <Metal/Metal.h>
#import <QuartzCore/CAMetalLayer.h>
#include "playback.h"
#include "training_text.h"
#include "settings_window.h"
#include "screenshots.h"
#include <algorithm>
#include <cstring>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <utility>
#include <vector>

namespace {
constexpr unsigned audioFrames = 512;

void audioCallback(void* user, AudioQueueRef queue, AudioQueueBufferRef buffer) {
    auto& playback = *static_cast<Playback*>(user);
    playback.audio.read(static_cast<int16_t*>(buffer->mAudioData), audioFrames);
    buffer->mAudioDataByteSize = audioFrames * 4;
    AudioQueueEnqueueBuffer(queue, buffer, 0, nullptr);
}

class Sound {
    AudioQueueRef queue = nullptr;
public:
    ~Sound() { stop(); }
    void setVolume(int volume) {
        if (!queue) return;
        const float value = std::max(0, std::min(100, volume)) / 100.0f;
        AudioQueueSetParameter(queue, kAudioQueueParam_Volume, value);
    }
    void stop() {
        if (queue) AudioQueueDispose(queue, true);
        queue = nullptr;
    }
    void start(Playback& playback, int volume = 100) {
        AudioStreamBasicDescription format{};
        format.mSampleRate = PcmBuffer::outputRate;
        format.mFormatID = kAudioFormatLinearPCM;
        format.mFormatFlags = kLinearPCMFormatFlagIsSignedInteger | kAudioFormatFlagIsPacked;
        format.mBytesPerPacket = format.mBytesPerFrame = 4;
        format.mFramesPerPacket = 1;
        format.mChannelsPerFrame = 2;
        format.mBitsPerChannel = 16;
        if (AudioQueueNewOutput(&format, audioCallback, &playback, nullptr, nullptr, 0, &queue))
            throw std::runtime_error("Cannot create audio output");
        for (int i = 0; i < 3; ++i) {
            AudioQueueBufferRef buffer;
            if (AudioQueueAllocateBuffer(queue, audioFrames * 4, &buffer))
                throw std::runtime_error("Cannot allocate audio buffer");
            buffer->mAudioDataByteSize = audioFrames * 4;
            std::memset(buffer->mAudioData, 0, buffer->mAudioDataByteSize);
            if (AudioQueueEnqueueBuffer(queue, buffer, 0, nullptr))
                throw std::runtime_error("Cannot queue audio buffer");
        }
        OSStatus status = AudioQueueStart(queue, nullptr);
        if (status != noErr) {
            stop();
            playback.audioEnabled = false;
            fprintf(stderr, "AudioQueueStart failed (%d), running without audio output\n", int(status));
        } else {
            setVolume(volume);
        }
    }
};

bool padButtonPressed(GCExtendedGamepad* pad, settings::GamepadButton button) {
    switch (button) {
        case settings::GamepadButton::Options: return pad.buttonOptions.isPressed;
        case settings::GamepadButton::Menu: return pad.buttonMenu.isPressed;
        case settings::GamepadButton::X: return pad.buttonX.isPressed;
        case settings::GamepadButton::Y: return pad.buttonY.isPressed;
        case settings::GamepadButton::A: return pad.buttonA.isPressed;
        case settings::GamepadButton::B: return pad.buttonB.isPressed;
        case settings::GamepadButton::LeftShoulder: return pad.leftShoulder.isPressed;
        case settings::GamepadButton::RightShoulder: return pad.rightShoulder.isPressed;
        case settings::GamepadButton::LeftTrigger: return pad.leftTrigger.isPressed;
        case settings::GamepadButton::RightTrigger: return pad.rightTrigger.isPressed;
        case settings::GamepadButton::LeftThumbstick: return pad.leftThumbstickButton.isPressed;
        case settings::GamepadButton::RightThumbstick: return pad.rightThumbstickButton.isPressed;
        case settings::GamepadButton::Share:
            return [pad isKindOfClass:GCXboxGamepad.class] &&
                ((GCXboxGamepad*)pad).buttonShare.isPressed;
        default: return false;
    }
}

uint32_t controller(GCExtendedGamepad* pad, const settings::Settings& settings) {
    auto stick = pad.leftThumbstick;
    auto dpad = pad.dpad;
    uint32_t keys = 0;
    if (dpad.up.isPressed || stick.yAxis.value > 0.5f) keys |= 1u << game::Up;
    if (dpad.down.isPressed || stick.yAxis.value < -0.5f) keys |= 1u << game::Down;
    if (dpad.left.isPressed || stick.xAxis.value < -0.5f) keys |= 1u << game::Left;
    if (dpad.right.isPressed || stick.xAxis.value > 0.5f) keys |= 1u << game::Right;
    const settings::GamepadAction actions[] = {
        settings::GamepadAction::Coin, settings::GamepadAction::Start,
        settings::GamepadAction::LP, settings::GamepadAction::MP,
        settings::GamepadAction::HP, settings::GamepadAction::LK,
        settings::GamepadAction::MK, settings::GamepadAction::HK
    };
    const game::Button buttons[] = {
        game::Coin, game::Start, game::LP, game::MP,
        game::HP, game::LK, game::MK, game::HK
    };
    for (std::size_t i = 0; i < std::size(actions); ++i) {
        const auto action = static_cast<std::size_t>(actions[i]);
        if (padButtonPressed(pad, settings.gamepad[action])) keys |= 1u << buttons[i];
    }
    return keys;
}

uint32_t keyMask(unsigned short code, const settings::Settings& settings) {
    // Physical ANSI key positions, independent of the active input method.
    // Function keys are handled as actions, never as game-button bits.
    for (std::size_t i = 0; i < static_cast<std::size_t>(settings::KeyboardAction::Pause); ++i)
        if (settings.keyboard[i] == code) return 1u << i;
    return 0;
}

NSString* pauseHint(const settings::Settings& settings) {
    NSString* key = SF2HDANSIKeyName(settings.keyboard[static_cast<std::size_t>(settings::KeyboardAction::Pause)]);
    NSString* pad = [NSString stringWithUTF8String:settings::gamepadButtonDisplayName(
        settings.gamepad[static_cast<std::size_t>(settings::GamepadAction::Pause)])];
    return [NSString stringWithFormat:@"%@ 或 %@ 繼續", key, pad];
}

NSString* const shaders = @R"(
#include <metal_stdlib>
using namespace metal;
struct Vertex { float4 position [[position]]; float2 uv; };
vertex Vertex quadVertex(uint i [[vertex_id]]) {
    float2 uv = float2(i & 1, i >> 1);
    return {float4(uv.x * 2 - 1, 1 - uv.y * 2, 0, 1), uv};
}
fragment float4 display(Vertex v [[stage_in]], texture2d<float> source [[texture(0)]]) {
    constexpr sampler nativeSampler(filter::nearest, address::clamp_to_edge);
    constexpr sampler hdSampler(filter::linear, address::clamp_to_edge);
    float3 rgb = source.get_width() == 384 ? source.sample(nativeSampler, v.uv).rgb
                                          : source.sample(hdSampler, v.uv).rgb;
    return float4(rgb, 1);
}
)";
}

static NSArray<NSString*>* TrainingLabels(const std::vector<std::string>& lines) {
    NSMutableArray<NSString*>* result = [NSMutableArray arrayWithCapacity:lines.size()];
    for (const auto& line : lines) {
        NSString* text = [NSString stringWithUTF8String:line.c_str()];
        if (text) [result addObject:text];
    }
    return result;
}

static std::vector<double> TrainingTextWidths(NSArray<NSString*>* lines) {
    // The pure layout function uses this reference size to scale widths when
    // the small-window 9-point minimum is in effect.
    NSDictionary* attributes = @{NSFontAttributeName: [NSFont systemFontOfSize:5.4]};
    std::vector<double> result;
    result.reserve(lines.count);
    for (NSString* text in lines) result.push_back([text sizeWithAttributes:attributes].width);
    return result;
}

@interface SF2HDTrainingOverlay : NSView {
    NSArray<NSString*>* leftLines, *rightLines;
    game::TrainingView leftView, rightView;
    training_text::OverlayLayout layout;
    BOOL haveLeft, haveRight, layoutValid;
}
- (void)updateWithSettings:(const game::TrainingSettings&)settings
                      view:(const game::TrainingView&)view;
- (void)relayout;
@end

@implementation SF2HDTrainingOverlay
- (instancetype)initWithFrame:(NSRect)frame {
    self = [super initWithFrame:frame];
    if (self) {
        self.hidden = YES;
        self.wantsLayer = YES;
        self.layer.backgroundColor = NSColor.clearColor.CGColor;
        haveLeft = haveRight = layoutValid = NO;
    }
    return self;
}
- (BOOL)acceptsFirstResponder { return NO; }
- (NSView*)hitTest:(NSPoint)point { (void)point; return nil; }
- (void)setFrameSize:(NSSize)size {
    [super setFrameSize:size];
    [self relayout];
    [self setNeedsDisplay:YES];
}
- (void)relayout {
    if (!self.hidden && (leftLines || rightLines)) {
        layout = training_text::layoutOverlay(NSWidth(self.bounds), NSHeight(self.bounds),
            TrainingTextWidths(leftLines), TrainingTextWidths(rightLines));
    } else {
        layout = training_text::OverlayLayout();
    }
    layoutValid = YES;
}
- (void)updateWithSettings:(const game::TrainingSettings&)settings
                      view:(const game::TrainingView&)view {
    if (!training_text::shouldShow(settings, view)) {
        self.hidden = YES;
        haveLeft = haveRight = NO;
        leftLines = rightLines = nil;
        [self relayout];
        return;
    }
    self.hidden = NO;
    const BOOL leftChanged = !haveLeft || !training_text::sameInputDisplay(leftView, view);
    const BOOL rightChanged = !haveRight || !training_text::sameStatusDisplay(rightView, view);
    if (!leftChanged && !rightChanged) {
        if (!layoutValid) [self relayout];
        return;
    }
    if (leftChanged) {
        leftLines = TrainingLabels(training_text::inputLines(view));
        leftView = view;
        haveLeft = YES;
    }
    if (rightChanged) {
        rightLines = TrainingLabels(training_text::statusLines(view));
        rightView = view;
        haveRight = YES;
    }
    [self relayout];
    [self setNeedsDisplay:YES];
}
- (void)drawRect:(NSRect)dirtyRect {
    [super drawRect:dirtyRect];
    if (self.hidden || !layoutValid) return;
    auto drawPanel = [&](const training_text::PanelLayout& panel,
                         NSArray<NSString*>* lines, BOOL rightAligned) {
        if (panel.rowCount == 0 || lines.count == 0) return;
        const NSRect panelRect = NSMakeRect(panel.frame.x, panel.frame.y,
            panel.frame.width, panel.frame.height);
        [[NSColor colorWithWhite:0 alpha:0.45] setFill];
        [[NSBezierPath bezierPathWithRoundedRect:panelRect xRadius:4 yRadius:4] fill];
        NSMutableParagraphStyle* paragraph = [[NSMutableParagraphStyle alloc] init];
        paragraph.lineBreakMode = NSLineBreakByTruncatingTail;
        paragraph.alignment = rightAligned ? NSTextAlignmentRight : NSTextAlignmentLeft;
        NSShadow* shadow = [[NSShadow alloc] init];
        shadow.shadowColor = NSColor.blackColor;
        shadow.shadowBlurRadius = 1;
        shadow.shadowOffset = NSZeroSize;
        NSDictionary* attributes = @{
            NSFontAttributeName: [NSFont systemFontOfSize:panel.fontSize],
            NSForegroundColorAttributeName: NSColor.whiteColor,
            NSParagraphStyleAttributeName: paragraph,
            NSShadowAttributeName: shadow
        };
        const NSUInteger count = MIN(static_cast<NSUInteger>(panel.rowCount), lines.count);
        for (NSUInteger i = 0; i < count; ++i) {
            const training_text::Rect& line = panel.lines[i];
            const NSRect lineRect = NSMakeRect(line.x, line.y, line.width, line.height);
            [lines[i] drawInRect:lineRect withAttributes:attributes];
        }
    };
    drawPanel(layout.left, leftLines, NO);
    drawPanel(layout.right, rightLines, YES);
}
@end

@interface GameView : NSView
@property(nonatomic) uint32_t keys;
@property(nonatomic) settings::Settings* settings;
@property(nonatomic, copy) void (^shoot)(void);
@property(nonatomic, copy) void (^togglePause)(void);
@property(nonatomic, copy) void (^toggleLight)(void);
@property(nonatomic, copy) void (^resetTraining)(void);
@property(nonatomic, copy) void (^toggleTraining)(void);
@property(nonatomic) BOOL trainingUI;
@property(nonatomic, strong) SF2HDTrainingOverlay* trainingOverlay;
@property(nonatomic, strong) NSView* pauseOverlay;
@property(nonatomic, copy) NSString* shotStatus;
@property(nonatomic, copy) NSString* lightStatus;
@property(nonatomic, strong) NSTimer* titleTimer;
@property(nonatomic, strong) NSTimer* lightTimer;
@property(nonatomic, strong) NSTextField* pauseHintLabel;
@property(nonatomic, copy) NSString* pauseHint;
- (uint32_t)liveKeys;
- (void)setPauseHint:(NSString*)hint;
- (void)showPaused:(BOOL)paused;
- (void)showShotStatus:(BOOL)ok;
- (void)showLightStatus:(BOOL)on;
- (void)installTrainingOverlay;
@end

@implementation GameView
- (void)installTrainingOverlay {
    auto overlay = [[SF2HDTrainingOverlay alloc] initWithFrame:self.bounds];
    overlay.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
    [self addSubview:overlay];
    self.trainingOverlay = overlay;
}
- (void)installPauseOverlay {
    auto overlay = [[NSView alloc] initWithFrame:self.bounds];
    overlay.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
    overlay.wantsLayer = YES;
    overlay.layer.backgroundColor = [NSColor colorWithWhite:0 alpha:0.55].CGColor;
    overlay.hidden = YES;
    auto title = [NSTextField labelWithString:@"暫停"];
    title.font = [NSFont boldSystemFontOfSize:42];
    auto hint = [NSTextField labelWithString:@"空白鍵或 LB 繼續"];
    hint.font = [NSFont systemFontOfSize:20];
    title.textColor = hint.textColor = NSColor.whiteColor;
    self.pauseHintLabel = hint;
    self.pauseHint = @"空白鍵 或 LB 繼續";
    hint.stringValue = @"空白鍵 或 LB 繼續";
    auto labels = [NSStackView stackViewWithViews:@[title, hint]];
    labels.orientation = NSUserInterfaceLayoutOrientationVertical;
    labels.alignment = NSLayoutAttributeCenterX;
    labels.spacing = 12;
    labels.translatesAutoresizingMaskIntoConstraints = NO;
    [overlay addSubview:labels];
    [NSLayoutConstraint activateConstraints:@[
        [labels.centerXAnchor constraintEqualToAnchor:overlay.centerXAnchor],
        [labels.centerYAnchor constraintEqualToAnchor:overlay.centerYAnchor]
    ]];
    self.pauseOverlay = overlay;
    [self addSubview:overlay];
}
- (BOOL)acceptsFirstResponder { return YES; }
- (uint32_t)liveKeys {
    uint32_t mask = self.keys;
    if (!self.settings) return mask;
    int player = 0;
    for (GCController* pad in GCController.controllers) {
        if (!pad.extendedGamepad) continue;
        mask |= controller(pad.extendedGamepad, *self.settings) << (player++ * game::buttons);
        if (player == 2) break;
    }
    return mask;
}
- (void)keyDown:(NSEvent*)event {
    if (event.keyCode == 53 || (event.keyCode == 13 && (event.modifierFlags & NSEventModifierFlagCommand))) {
        [self.window close];
        return;
    }
    if (event.isARepeat || !self.settings) return;
    if (settings::isModifierKey(event.keyCode)) return;
    const auto& keys = self.settings->keyboard;
    if (event.keyCode == keys[static_cast<std::size_t>(settings::KeyboardAction::Pause)]) {
        if (self.togglePause) self.togglePause();
        return;
    }
    if (event.keyCode == keys[static_cast<std::size_t>(settings::KeyboardAction::Screenshot)]) {
        if (self.shoot) self.shoot();
        return;
    }
    if (event.keyCode == keys[static_cast<std::size_t>(settings::KeyboardAction::Light)]) {
        if (self.toggleLight) self.toggleLight();
        return;
    }
    if (self.trainingUI && event.keyCode == keys[static_cast<std::size_t>(settings::KeyboardAction::TrainingReset)]) {
        if (self.resetTraining) self.resetTraining();
        return;
    }
    if (self.trainingUI && event.keyCode == keys[static_cast<std::size_t>(settings::KeyboardAction::TrainingToggle)]) {
        if (self.toggleTraining) self.toggleTraining();
        return;
    }
    self.keys |= keyMask(event.keyCode, *self.settings);
}
- (void)keyUp:(NSEvent*)event {
    if (!self.settings) return;
    const auto& keys = self.settings->keyboard;
    for (std::size_t i = static_cast<std::size_t>(settings::KeyboardAction::Pause);
         i < static_cast<std::size_t>(settings::KeyboardAction::Count); ++i)
        if (event.keyCode == keys[i]) return;
    self.keys &= ~keyMask(event.keyCode, *self.settings);
}
- (void)setPauseHint:(NSString*)hint {
    _pauseHint = [hint copy];
    self.pauseHintLabel.stringValue = hint;
    [self updateTitle];
}
- (void)updateTitle {
    NSString* title = @"SF2HD · Champion Edition";
    if (self.pauseOverlay && !self.pauseOverlay.hidden) {
        title = [title stringByAppendingString:@" · 已暫停"];
        if (self.pauseHint) title = [title stringByAppendingFormat:@" · %@", self.pauseHint];
    }
    if (self.shotStatus) title = [title stringByAppendingString:self.shotStatus];
    if (self.lightStatus) title = [title stringByAppendingString:self.lightStatus];
    self.window.title = title;
}
- (void)showPaused:(BOOL)paused {
    if (self.pauseOverlay.hidden == !paused) return;
    self.pauseOverlay.hidden = !paused;
    [self updateTitle];
}
- (void)showShotStatus:(BOOL)ok {
    [self.titleTimer invalidate];
    self.shotStatus = ok ? @" · 截圖已儲存" : @" · 截圖失敗";
    [self updateTitle];
    __weak GameView* weakView = self;
    self.titleTimer = [NSTimer timerWithTimeInterval:2 repeats:NO block:^(NSTimer*) {
        weakView.shotStatus = nil;
        [weakView updateTitle];
    }];
    [[NSRunLoop mainRunLoop] addTimer:self.titleTimer forMode:NSRunLoopCommonModes];
}
- (void)showLightStatus:(BOOL)on {
    [self.lightTimer invalidate];
    self.lightStatus = on ? @" · 光影：開" : @" · 光影：關";
    [self updateTitle];
    __weak GameView* weakView = self;
    self.lightTimer = [NSTimer timerWithTimeInterval:2 repeats:NO block:^(NSTimer*) {
        weakView.lightStatus = nil;
        [weakView updateTitle];
    }];
    [[NSRunLoop mainRunLoop] addTimer:self.lightTimer forMode:NSRunLoopCommonModes];
}
@end

void installControllerHandlers(GCController* controller, GameView* view) {
    GCExtendedGamepad* pad = controller.extendedGamepad;
    if (!pad) return;
    std::vector<std::pair<settings::GamepadButton, GCControllerButtonInput*>> inputs;
    auto add = [&](settings::GamepadButton code, GCControllerButtonInput* input) {
        if (input) inputs.push_back({code, input});
    };
    add(settings::GamepadButton::Options, pad.buttonOptions);
    add(settings::GamepadButton::Menu, pad.buttonMenu);
    add(settings::GamepadButton::X, pad.buttonX);
    add(settings::GamepadButton::Y, pad.buttonY);
    add(settings::GamepadButton::A, pad.buttonA);
    add(settings::GamepadButton::B, pad.buttonB);
    add(settings::GamepadButton::LeftShoulder, pad.leftShoulder);
    add(settings::GamepadButton::RightShoulder, pad.rightShoulder);
    add(settings::GamepadButton::LeftTrigger, pad.leftTrigger);
    add(settings::GamepadButton::RightTrigger, pad.rightTrigger);
    add(settings::GamepadButton::LeftThumbstick, pad.leftThumbstickButton);
    add(settings::GamepadButton::RightThumbstick, pad.rightThumbstickButton);
    if ([pad isKindOfClass:GCXboxGamepad.class])
        add(settings::GamepadButton::Share, ((GCXboxGamepad*)pad).buttonShare);
    for (auto& entry : inputs) {
        if (entry.second.pressedChangedHandler) continue;
        const auto code = entry.first;
        if (code == settings::GamepadButton::Share)
            entry.second.preferredSystemGestureState = GCSystemGestureStateDisabled;
        __weak GameView* weakView = view;
        entry.second.pressedChangedHandler = ^(GCControllerButtonInput*, float, BOOL pressed) {
            if (!pressed) return;
            GameView* target = weakView;
            if (!target.settings) return;
            const auto& mappings = target.settings->gamepad;
            if (mappings[static_cast<std::size_t>(settings::GamepadAction::Pause)] == code) {
                auto toggle = target.togglePause;
                if (toggle) toggle();
            }
            if (mappings[static_cast<std::size_t>(settings::GamepadAction::Light)] == code) {
                auto toggle = target.toggleLight;
                if (toggle) toggle();
            }
            if (mappings[static_cast<std::size_t>(settings::GamepadAction::Screenshot)] == code) {
                auto shoot = target.shoot;
                if (shoot) shoot();
            }
        };
    }
}

@interface WindowDelegate : NSObject <NSWindowDelegate>
@property(nonatomic) BOOL closed;
@property(nonatomic) BOOL wasKey;
@property(nonatomic, copy) void (^pauseGame)(void);
@property(nonatomic, copy) void (^closeGame)(void);
@end

@implementation WindowDelegate
- (void)windowDidBecomeKey:(NSNotification*)note { self.wasKey = YES; }
- (void)windowDidResignKey:(NSNotification*)note {
    if (self.wasKey && !self.closed) self.pauseGame();
}
- (void)windowDidMiniaturize:(NSNotification*)note {
    if (self.wasKey && !self.closed) self.pauseGame();
}
- (void)windowWillClose:(NSNotification*)note {
    self.closed = YES;
    self.closeGame();
}
@end

namespace {
class Display {
    id<MTLDevice> device;
    CAMetalLayer* layer;
    struct Slot {
        id<MTLTexture> texture;
        dispatch_semaphore_t available = dispatch_semaphore_create(1);
    };
    Slot slots[3];
    unsigned nextSlot = 0;
    MTLStorageMode storage;
    std::shared_ptr<const game::Picture> next;
    NSSize drawnSize{};
public:
    id<MTLCommandQueue> commands;
    id<MTLRenderPipelineState> pipeline;
    std::shared_ptr<const game::Picture> current;
    int shown = 0;
    bool checkedSize = false;
    Display(GameView* view, const std::shared_ptr<render::MetalDevice>& sharedGpu) {
        device = sharedGpu ? render::metalNativeDevice(sharedGpu) : MTLCreateSystemDefaultDevice();
        if (!device) {
            fprintf(stderr, "Metal is unavailable, using AppKit image display\n");
            view.wantsLayer = YES;
            view.layer.contentsGravity = kCAGravityResizeAspect;
            view.layer.backgroundColor = NSColor.blackColor.CGColor;
            return;
        }
        commands = sharedGpu ? render::metalCommandQueue(sharedGpu) : [device newCommandQueue];
        storage = [device supportsFamily:MTLGPUFamilyApple1] ? MTLStorageModeShared : MTLStorageModeManaged;
        NSError* error = nil;
        id<MTLLibrary> library = [device newLibraryWithSource:shaders options:nil error:&error];
        if (!library) throw std::runtime_error(error.localizedDescription.UTF8String);
        auto desc = [MTLRenderPipelineDescriptor new];
        desc.vertexFunction = [library newFunctionWithName:@"quadVertex"];
        desc.fragmentFunction = [library newFunctionWithName:@"display"];
        desc.colorAttachments[0].pixelFormat = MTLPixelFormatBGRA8Unorm;
        pipeline = [device newRenderPipelineStateWithDescriptor:desc error:&error];
        if (!pipeline || !commands) throw std::runtime_error("Cannot create Metal render pipeline");
        layer = [CAMetalLayer layer];
        layer.device = device;
        layer.pixelFormat = MTLPixelFormatBGRA8Unorm;
        view.wantsLayer = YES;
        view.layer = layer;
    }
    ~Display() {
        for (auto& slot : slots) {
            dispatch_semaphore_wait(slot.available, DISPATCH_TIME_FOREVER);
            dispatch_semaphore_signal(slot.available);
        }
    }

    void draw(GameView* view, Playback& playback) {
        if (view.window.isMiniaturized) return;
        if (auto picture = playback.takePicture()) next = std::move(picture);
        if (!next) return;
        auto size = [view convertRectToBacking:view.bounds].size;
        if (!checkedSize) {
            fprintf(stderr, "view bounds=%s backing=%.0fx%.0f\n",
                NSStringFromRect(view.bounds).UTF8String, size.width, size.height);
            checkedSize = true;
        }
        if (size.width < 1 || size.height < 1) return;
        if (next == current && NSEqualSizes(size, drawnSize)) return;
        const auto& image = *next;
        if (!device) {
            auto filter = image.width == game::width ? kCAFilterNearest : kCAFilterLinear;
            view.layer.magnificationFilter = filter;
            view.layer.minificationFilter = filter;
            auto data = CFDataCreate(nullptr, reinterpret_cast<const UInt8*>(image.pixels.data()), image.pixels.size() * 4);
            auto provider = CGDataProviderCreateWithCFData(data);
            auto space = CGColorSpaceCreateDeviceRGB();
            auto frame = CGImageCreate(image.width, image.height, 8, 32, image.width * 4, space,
                kCGBitmapByteOrder32Little | kCGImageAlphaNoneSkipFirst, provider, nullptr, false, kCGRenderingIntentDefault);
            view.layer.contents = (__bridge id)frame;
            CGImageRelease(frame);
            CGColorSpaceRelease(space);
            CGDataProviderRelease(provider);
            CFRelease(data);
            current = next;
            drawnSize = size;
            ++shown;
            return;
        }
        auto& slot = slots[nextSlot];
        auto available = slot.available;
        if (dispatch_semaphore_wait(available, DISPATCH_TIME_NOW)) return;
        auto texture = render::metalTexture(image.texture);
        if (!texture && (slot.texture.width != image.width || slot.texture.height != image.height)) {
            auto desc = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm
                width:image.width height:image.height mipmapped:NO];
            desc.storageMode = storage;
            desc.usage = MTLTextureUsageShaderRead;
            slot.texture = [device newTextureWithDescriptor:desc];
        }
        if (!texture) texture = slot.texture;
        layer.drawableSize = size;
        auto drawable = [layer nextDrawable];
        auto command = [commands commandBuffer];
        if (!texture || !drawable || !command) {
            dispatch_semaphore_signal(available);
            return;
        }
        if (!image.texture)
            [texture replaceRegion:MTLRegionMake2D(0, 0, image.width, image.height) mipmapLevel:0
                withBytes:image.pixels.data() bytesPerRow:image.width * 4];
        double ratio = std::min(size.width / image.width, size.height / image.height);
        double w = image.width * ratio, h = image.height * ratio;
        MTLViewport viewport{(size.width - w) / 2, (size.height - h) / 2, w, h, 0, 1};
        if (!drawGame(command, pipeline, texture, drawable.texture, viewport)) {
            dispatch_semaphore_signal(available);
            return;
        }
        [command presentDrawable:drawable];
        auto retained = image.texture;
        [command addCompletedHandler:^(id<MTLCommandBuffer>) {
            (void)retained;
            dispatch_semaphore_signal(available);
        }];
        [command commit];
        current = next;
        drawnSize = size;
        nextSlot = (nextSlot + 1) % 3;
        ++shown;
    }
};
}

void runWindow(Options& options) {
    @autoreleasepool {
        auto app = [NSApplication sharedApplication];
        [app setActivationPolicy:NSApplicationActivationPolicyRegular];
        auto window = [[NSWindow alloc] initWithContentRect:NSMakeRect(0, 0, 1152, 672)
            styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskResizable |
                NSWindowStyleMaskMiniaturizable backing:NSBackingStoreBuffered defer:NO];
        window.releasedWhenClosed = NO;
        window.title = @"SF2HD · Champion Edition";
        auto delegate = [WindowDelegate new];
        window.delegate = delegate;
        auto view = [[GameView alloc] initWithFrame:window.contentView.bounds];
        view.settings = &options.settings;
        window.contentView = view;
        [window makeFirstResponder:view];
        const bool trainingUI = !options.headless && !options.gpuCheck && !options.frames;
        view.trainingUI = trainingUI;
        const bool needsLight = options.settingsLoaded || options.light != render::Level::Off;
        auto sharedGpu = options.hd && needsLight
            ? render::metalDevice(false, render::Timing::Frame) : nullptr;
        Display display(view, sharedGpu);
        if (trainingUI) [view installTrainingOverlay];
        [view installPauseOverlay];
        __weak GameView* weakView = view;
        auto path = options.shots.empty() ? @"~/Pictures/SF2HD" :
            [NSFileManager.defaultManager stringWithFileSystemRepresentation:options.shots.c_str()
                length:options.shots.size()];
        Screenshots shots(display.pipeline, display.commands, path.stringByExpandingTildeInPath, ^(bool ok) {
            if (!delegate.closed) [weakView showShotStatus:ok];
        });
        Playback playback(options, [&](auto picture, int frame) { shots.save(std::move(picture), frame); }, sharedGpu);
        Sound sound;
        auto* audioOutput = &sound;
        auto* game = &playback;
        auto* video = &display;
        auto* captures = &shots;
        auto* settingsData = &options.settings;
        const bool settingsDisabled = options.headless || options.gpuCheck || options.frames != 0;
        const bool readOnly = options.settingsReadOnly || settingsDisabled;
        const std::string settingsFile = options.settingsPath.empty()
            ? settings::Settings::defaultPath().string() : options.settingsPath;
        NSString* settingsPath = [NSString stringWithUTF8String:settingsFile.c_str()];
        [view setPauseHint:pauseHint(*settingsData)];
        void (^pauseForSettings)(void) = ^{
            weakView.keys = 0;
            game->pause();
            [weakView showPaused:YES];
        };
        void (^mappingsForSettings)(void) = ^{
            weakView.keys = 0;
            game->inputs = 0;
            [weakView setPauseHint:pauseHint(*settingsData)];
            [weakView showPaused:game->paused()];
        };
        void (^lightForSettings)(BOOL) = ^(BOOL on) {
            game->setLight(on);
            [weakView showLightStatus:on];
        };
        void (^musicForSettings)(void) = ^{
            game::Engine::setMusic(settingsData->music == settings::Music::New
                ? game::music::Mode::New : game::music::Mode::Arcade);
        };
        void (^volumeForSettings)(NSInteger) = ^(NSInteger volume) {
            audioOutput->setVolume(static_cast<int>(volume));
        };
        SF2HDSettingsController* settingsWindow __attribute__((objc_precise_lifetime)) = [[SF2HDSettingsController alloc]
            initWithSettings:settingsData settingsPath:settingsPath readOnly:readOnly
            trainingUI:!settingsDisabled playback:game
            pauseGame:pauseForSettings mappingsChanged:mappingsForSettings
            lightChanged:lightForSettings musicChanged:musicForSettings volumeChanged:volumeForSettings];
        __weak SF2HDSettingsController* weakSettings = settingsWindow;
        view.shoot = ^{ game->shoot(video->current); };
        view.toggleLight = ^{
            GameView* target = weakView;
            if (target.window.isMiniaturized || (!target.window.isKeyWindow && delegate.wasKey)) return;
            if (!game->lightAvailable()) return;
            bool on = game->toggleLight();
            settingsData->light = on;
            if (!readOnly) settingsData->save(std::filesystem::path(settingsPath.UTF8String));
            [weakSettings refresh];
            [target showLightStatus:on];
        };
        view.togglePause = ^{
            GameView* target = weakView;
            if (target.window.isMiniaturized || (!target.window.isKeyWindow && delegate.wasKey)) return;
            game->togglePause([target liveKeys]);
            [target showPaused:game->paused()];
        };
        if (trainingUI) {
            view.resetTraining = ^{
                GameView* target = weakView;
                if (target.window.isMiniaturized || (!target.window.isKeyWindow && delegate.wasKey)) return;
                game->requestTrainingReset(game->lastTrainingReset());
                [weakSettings refreshTraining];
            };
            view.toggleTraining = ^{
                GameView* target = weakView;
                if (target.window.isMiniaturized || (!target.window.isKeyWindow && delegate.wasKey)) return;
                game->toggleTraining();
                [weakSettings refreshTraining];
            };
        }
        delegate.pauseGame = pauseForSettings;
        delegate.closeGame = ^{
            [weakSettings close];
            weakView.shoot = nil;
            weakView.togglePause = nil;
            weakView.toggleLight = nil;
            weakView.resetTraining = nil;
            weakView.toggleTraining = nil;
            dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
                game->stop();
                audioOutput->stop();
                captures->finish();
                dispatch_async(dispatch_get_main_queue(), ^{
                    [NSApp stop:nil];
                    [NSApp postEvent:[NSEvent otherEventWithType:NSEventTypeApplicationDefined location:NSZeroPoint
                        modifierFlags:0 timestamp:0 windowNumber:0 context:nil subtype:0 data1:0 data2:0] atStart:NO];
                });
            });
        };
        [settingsWindow installMenuWithQuit:^{ [window close]; }];
        [window center];
        [window makeKeyAndOrderFront:nil];
        [app activate];
        fprintf(stderr, "window visible=%d key=%d\n", window.visible, window.keyWindow);
        playback.start();
        sound.start(playback, options.settingsLoaded ? options.settings.volume : 100);
        __block int previousPads = -1;
        auto timer = [NSTimer timerWithTimeInterval:1.0 / 120 repeats:YES block:^(NSTimer*) {
            @autoreleasepool {
                if (delegate.closed) return;
                if (!window.isKeyWindow) view.keys = 0;
                int player = 0;
                for (GCController* pad in GCController.controllers) {
                    if (!pad.extendedGamepad) continue;
                    installControllerHandlers(pad, view);
                    ++player;
                }
                if (player != previousPads) {
                    fprintf(stderr, "GameController extended gamepads=%d\n", player);
                    previousPads = player;
                }
                game->inputs = [view liveKeys];
                [view showPaused:game->paused()];
                if (trainingUI) {
                    const auto trainingSettings = game->training().settings();
                    const auto trainingView = game->training().view();
                    [view.trainingOverlay updateWithSettings:trainingSettings view:trainingView];
                    [weakSettings refreshTraining];
                }
                video->draw(view, *game);
                if (options.frames && game->simulationDone) [window close];
            }
        }];
        [[NSRunLoop mainRunLoop] addTimer:timer forMode:NSRunLoopCommonModes];
        [app run];
        [timer invalidate];
        try {
            playback.gpuStats(std::cerr);
        } catch (const std::exception& error) {
            fprintf(stderr, "GPU: %s\n", error.what());
        }
        playback.dropStats(std::cerr);
        const auto& audio = playback.audio;
        fprintf(stderr, "closed=%d frames=%d shown=%d hd=%d dropped=%d "
            "audio_buffer_avg_ms=%.2f audio_buffer_max_ms=%.2f "
            "audio_startup_underflows=%llu audio_startup_overflows=%llu "
            "audio_steady_underflows=%llu audio_steady_overflows=%llu\n",
            delegate.closed, playback.completed.load(), display.shown, playback.composed.load(),
            playback.dropped.load(), audio.averageMs(), audio.peakMs(),
            audio.underflows(true), audio.overflows(true), audio.underflows(false), audio.overflows(false));
    }
}
