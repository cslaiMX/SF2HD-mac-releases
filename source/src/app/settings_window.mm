#import <AppKit/AppKit.h>
#import <GameController/GameController.h>
#include "settings_window.h"
#include "playback.h"

#include <cmath>
#include <string>
#include <utility>
#include <vector>

#ifndef SF2HD_VERSION
#define SF2HD_VERSION "unknown"
#endif

namespace {

constexpr CGFloat bindingLabelWidth = 112;
constexpr CGFloat bindingButtonWidth = 132;

NSTextField* MakeLabel(NSString* text, BOOL bold = NO) {
    NSTextField* label = [NSTextField labelWithString:text];
    label.font = bold ? [NSFont boldSystemFontOfSize:13] : [NSFont systemFontOfSize:13];
    label.textColor = NSColor.labelColor;
    label.lineBreakMode = NSLineBreakByWordWrapping;
    label.usesSingleLineMode = NO;
    label.maximumNumberOfLines = 0;
    label.preferredMaxLayoutWidth = 240;
    label.translatesAutoresizingMaskIntoConstraints = NO;
    [label setContentCompressionResistancePriority:NSLayoutPriorityRequired
                              forOrientation:NSLayoutConstraintOrientationHorizontal];
    return label;
}

NSStackView* VerticalStack() {
    NSStackView* stack = [[NSStackView alloc] initWithFrame:NSZeroRect];
    stack.orientation = NSUserInterfaceLayoutOrientationVertical;
    stack.alignment = NSLayoutAttributeLeading;
    stack.spacing = 10;
    stack.translatesAutoresizingMaskIntoConstraints = NO;
    return stack;
}

NSStackView* HorizontalStack(NSArray<NSView*>* views) {
    NSStackView* stack = [NSStackView stackViewWithViews:views];
    stack.orientation = NSUserInterfaceLayoutOrientationHorizontal;
    stack.alignment = NSLayoutAttributeCenterY;
    stack.spacing = 12;
    stack.translatesAutoresizingMaskIntoConstraints = NO;
    return stack;
}

void SetEnabledRecursively(NSView* view, BOOL enabled) {
    if ([view isKindOfClass:NSControl.class]) ((NSControl*)view).enabled = enabled;
    for (NSView* child in view.subviews) SetEnabledRecursively(child, enabled);
}

NSInteger LifeIndex(game::TrainingSettings::Life life) {
    using Life = game::TrainingSettings::Life;
    if (life == Life::Keep) return 1;
    if (life == Life::Refill) return 2;
    return 0;
}

NSInteger DummyIndex(game::TrainingSettings::Dummy dummy) {
    using Dummy = game::TrainingSettings::Dummy;
    switch (dummy) {
        case Dummy::Human: return 0;
        case Dummy::Stand: return 1;
        case Dummy::Crouch: return 2;
        case Dummy::Jump: return 3;
        case Dummy::Block: return 4;
        case Dummy::BlockAfterHit: return 5;
    }
    return 0;
}

void PinEdges(NSView* view, NSView* superview, CGFloat margin) {
    view.translatesAutoresizingMaskIntoConstraints = NO;
    [NSLayoutConstraint activateConstraints:@[
        [view.leadingAnchor constraintEqualToAnchor:superview.leadingAnchor constant:margin],
        [view.trailingAnchor constraintEqualToAnchor:superview.trailingAnchor constant:-margin],
        [view.topAnchor constraintEqualToAnchor:superview.topAnchor constant:margin],
        [view.bottomAnchor constraintEqualToAnchor:superview.bottomAnchor constant:-margin]
    ]];
}

NSButton* MakeButton(NSString* title, id target, SEL action, NSInteger tag) {
    NSButton* button = [[NSButton alloc] initWithFrame:NSZeroRect];
    button.title = title;
    button.target = target;
    button.action = action;
    button.bezelStyle = NSBezelStyleRounded;
    button.font = [NSFont systemFontOfSize:13];
    button.tag = tag;
    button.translatesAutoresizingMaskIntoConstraints = NO;
    [button setContentCompressionResistancePriority:NSLayoutPriorityRequired
                               forOrientation:NSLayoutConstraintOrientationHorizontal];
    [button.widthAnchor constraintEqualToConstant:bindingButtonWidth].active = YES;
    return button;
}

NSStackView* BindingRow(NSString* title, NSButton* button) {
    NSTextField* label = MakeLabel(title);
    label.alignment = NSTextAlignmentRight;
    label.preferredMaxLayoutWidth = bindingLabelWidth;
    [label.widthAnchor constraintEqualToConstant:bindingLabelWidth].active = YES;
    [label setContentHuggingPriority:NSLayoutPriorityRequired
                        forOrientation:NSLayoutConstraintOrientationHorizontal];
    return HorizontalStack(@[label, button]);
}

NSString* KeyboardLabel(settings::KeyboardAction action) {
    static NSArray<NSString*>* labels = nil;
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        labels = @[@"投幣", @"開始", @"上", @"下", @"左", @"右",
                   @"輕拳", @"中拳", @"重拳", @"輕腳", @"中腳", @"重腳",
                   @"投幣", @"開始", @"上", @"下", @"左", @"右",
                   @"輕拳", @"中拳", @"重拳", @"輕腳", @"中腳", @"重腳",
                   @"暫停", @"截圖", @"光影", @"重設位置", @"切換訓練模式"];
    });
    const auto index = static_cast<std::size_t>(action);
    return index < labels.count ? labels[index] : @"未知";
}

NSString* GamepadLabel(settings::GamepadAction action) {
    static NSArray<NSString*>* labels = nil;
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        labels = @[@"投幣", @"開始", @"輕拳", @"中拳", @"重拳", @"輕腳", @"中腳", @"重腳",
                   @"暫停", @"光影", @"截圖"];
    });
    const auto index = static_cast<std::size_t>(action);
    return index < labels.count ? labels[index] : @"未知";
}

struct PadButton {
    settings::GamepadButton code;
    GCControllerButtonInput* input;
};

std::vector<PadButton> PadButtons(GCController* controller) {
    std::vector<PadButton> result;
    GCExtendedGamepad* pad = controller.extendedGamepad;
    if (!pad) return result;
    auto add = [&](settings::GamepadButton code, GCControllerButtonInput* input) {
        if (input) result.push_back({code, input});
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
    return result;
}

} // namespace

NSString* SF2HDANSIKeyName(std::uint16_t code) {
    const std::string name = settings::ansiKeyName(code);
    return [NSString stringWithUTF8String:name.c_str()];
}

@interface SF2HDTabView : NSTabView
@property(nonatomic, copy) void (^selectionChanged)(NSTabView*);
@end

@implementation SF2HDTabView
- (void)selectTabViewItem:(NSTabViewItem*)item {
    [super selectTabViewItem:item];
    if (self.selectionChanged) self.selectionChanged(self);
}
- (void)selectTabViewItemAtIndex:(NSInteger)index {
    [super selectTabViewItemAtIndex:index];
    if (self.selectionChanged) self.selectionChanged(self);
}
@end

@interface SF2HDSettingsController () <NSWindowDelegate>
@property(nonatomic, strong) NSWindow* window;
@property(nonatomic, strong) NSTabView* tabs;
@property(nonatomic, strong) NSButton* lightButton;
@property(nonatomic, strong) NSPopUpButton* qualityPopup;
@property(nonatomic, strong) NSPopUpButton* musicPopup;
@property(nonatomic, strong) NSSlider* volumeSlider;
@property(nonatomic, strong) NSTextField* volumeValue;
@property(nonatomic, strong) NSTextField* statusLabel;
@property(nonatomic, strong) NSButton* trainingEnabledButton;
@property(nonatomic, strong) NSPopUpButton* p1LifePopup;
@property(nonatomic, strong) NSPopUpButton* p2LifePopup;
@property(nonatomic, strong) NSPopUpButton* dummyPopup;
@property(nonatomic, strong) NSButton* timerButton;
@property(nonatomic, strong) NSButton* dizzyButton;
@property(nonatomic, strong) NSStackView* trainingBody;
@property(nonatomic, strong) NSTextField* trainingStatus;
@property(nonatomic, strong) NSMutableArray<NSButton*>* keyboardButtons;
@property(nonatomic, strong) NSMutableArray<NSButton*>* gamepadButtons;
@property(nonatomic, copy) NSString* path;
@property(nonatomic) BOOL readOnly;
@property(nonatomic, copy) void (^pauseGame)(void);
@property(nonatomic, copy) void (^mappingsChanged)(void);
@property(nonatomic, copy) void (^lightChanged)(BOOL);
@property(nonatomic, copy) void (^musicChanged)(void);
@property(nonatomic, copy) void (^volumeChanged)(NSInteger);
@property(nonatomic, copy) void (^quit)(void);
@property(nonatomic) BOOL capturingKeyboard;
@property(nonatomic) NSUInteger capturingAction;
@property(nonatomic, strong) NSButton* capturingButton;
@property(nonatomic) BOOL capturingGamepad;
@property(nonatomic) BOOL waitingForRelease;
@property(nonatomic, strong) NSTimer* padTimer;
@property(nonatomic, strong) id keyMonitor;
@property(nonatomic, strong) id mouseMonitor;
@end

@implementation SF2HDSettingsController {
    settings::Settings* _settings;
    Playback* _playback;
    BOOL _trainingUI;
    BOOL _trainingControlsEnabled;
}

- (instancetype)initWithSettings:(settings::Settings*)value
                    settingsPath:(NSString*)path
                        readOnly:(BOOL)readOnly
                      trainingUI:(BOOL)trainingUI
                        playback:(Playback*)playback
                       pauseGame:(void (^)(void))pauseGame
                  mappingsChanged:(void (^)(void))mappingsChanged
                   lightChanged:(void (^)(BOOL))lightChanged
                    musicChanged:(void (^)(void))musicChanged
                   volumeChanged:(void (^)(NSInteger))volumeChanged {
    self = [super init];
    if (self) {
        _settings = value;
        _path = [path copy];
        _readOnly = readOnly;
        _trainingUI = trainingUI;
        _playback = playback;
        _pauseGame = [pauseGame copy];
        _mappingsChanged = [mappingsChanged copy];
        _lightChanged = [lightChanged copy];
        _musicChanged = [musicChanged copy];
        _volumeChanged = [volumeChanged copy];
        _keyboardButtons = [NSMutableArray arrayWithCapacity:29];
        _gamepadButtons = [NSMutableArray arrayWithCapacity:11];
    }
    return self;
}

- (void)dealloc {
    [self removeEventMonitors];
    [_padTimer invalidate];
}

- (BOOL)isVisible {
    return self.window.visible;
}

- (void)show {
    if (!self.window) [self createWindow];
    if (!self.window.visible && self.pauseGame) self.pauseGame();
    [self installEventMonitors];
    [self refresh];
    [self.window makeKeyAndOrderFront:nil];
    [NSApp activate];
}

- (void)close {
    [self cancelCapture];
    [self.window close];
    [self removeEventMonitors];
}

- (void)installMenuWithQuit:(void (^)(void))quit {
    _quit = [quit copy];
    NSMenu* mainMenu = [[NSMenu alloc] initWithTitle:@""];
    NSMenuItem* appItem = [[NSMenuItem alloc] initWithTitle:@"SF2HD" action:NULL keyEquivalent:@""];
    NSMenu* appMenu = [[NSMenu alloc] initWithTitle:@"SF2HD"];
    NSMenuItem* about = [[NSMenuItem alloc] initWithTitle:@"關於 SF2HD" action:@selector(showAbout:) keyEquivalent:@""];
    about.target = self;
    NSMenuItem* preferences = [[NSMenuItem alloc] initWithTitle:@"設定…" action:@selector(show:) keyEquivalent:@","];
    preferences.target = self;
    preferences.keyEquivalentModifierMask = NSEventModifierFlagCommand;
    NSMenuItem* quitItem = [[NSMenuItem alloc] initWithTitle:@"結束" action:@selector(quit:) keyEquivalent:@"q"];
    quitItem.target = self;
    quitItem.keyEquivalentModifierMask = NSEventModifierFlagCommand;
    [appMenu addItem:about];
    [appMenu addItem:[NSMenuItem separatorItem]];
    [appMenu addItem:preferences];
    [appMenu addItem:[NSMenuItem separatorItem]];
    [appMenu addItem:quitItem];
    appItem.submenu = appMenu;
    [mainMenu addItem:appItem];
    [NSApp setMainMenu:mainMenu];
}

- (void)showAbout:(id)sender {
    (void)sender;
    NSAlert* alert = [[NSAlert alloc] init];
    alert.messageText = @"SF2HD · Champion Edition";
    alert.informativeText = [NSString stringWithFormat:@"版本 %s\n設定視窗", SF2HD_VERSION];
    [alert addButtonWithTitle:@"確定"];
    [alert runModal];
}

- (void)show:(id)sender {
    (void)sender;
    [self show];
}

- (void)quit:(id)sender {
    (void)sender;
    if (self.quit) self.quit();
}

- (void)createWindow {
    NSWindow* window = [[NSWindow alloc] initWithContentRect:NSMakeRect(0, 0, 720, 600)
        styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                   NSWindowStyleMaskMiniaturizable | NSWindowStyleMaskResizable
        backing:NSBackingStoreBuffered defer:NO];
    window.releasedWhenClosed = NO;
    window.title = @"SF2HD 設定";
    window.backgroundColor = NSColor.windowBackgroundColor;
    window.minSize = NSMakeSize(640, 360);
    window.delegate = self;
    self.window = window;

    NSView* content = [[NSView alloc] initWithFrame:window.contentView.bounds];
    window.contentView = content;
    SF2HDTabView* tabs = [[SF2HDTabView alloc] initWithFrame:NSZeroRect];
    tabs.tabViewType = NSTopTabsBezelBorder;
    tabs.translatesAutoresizingMaskIntoConstraints = NO;
    self.tabs = tabs;
    [content addSubview:tabs];

    NSTabViewItem* general = [[NSTabViewItem alloc] initWithIdentifier:@"一般"];
    general.label = @"一般";
    general.view = [self pageWithStack:[self makeGeneralPage]];
    NSTabViewItem* keyboard = [[NSTabViewItem alloc] initWithIdentifier:@"鍵盤"];
    keyboard.label = @"鍵盤";
    keyboard.view = [self scrollPageWithStack:[self makeKeyboardPage]];
    NSTabViewItem* gamepad = [[NSTabViewItem alloc] initWithIdentifier:@"手把"];
    gamepad.label = @"手把";
    gamepad.view = [self scrollPageWithStack:[self makeGamepadPage]];
    [tabs addTabViewItem:general];
    [tabs addTabViewItem:keyboard];
    [tabs addTabViewItem:gamepad];
    if (_trainingUI && _playback) {
        NSTabViewItem* training = [[NSTabViewItem alloc] initWithIdentifier:@"訓練"];
        training.label = @"訓練";
        training.view = [self scrollPageWithStack:[self makeTrainingPage]];
        [tabs addTabViewItem:training];
    }

    NSTextField* status = MakeLabel(@"");
    status.textColor = NSColor.secondaryLabelColor;
    self.statusLabel = status;
    [content addSubview:status];
    [NSLayoutConstraint activateConstraints:@[
        [tabs.leadingAnchor constraintEqualToAnchor:content.leadingAnchor constant:20],
        [tabs.trailingAnchor constraintEqualToAnchor:content.trailingAnchor constant:-20],
        [tabs.topAnchor constraintEqualToAnchor:content.topAnchor constant:20],
        [status.leadingAnchor constraintEqualToAnchor:content.leadingAnchor constant:20],
        [status.trailingAnchor constraintEqualToAnchor:content.trailingAnchor constant:-20],
        [tabs.bottomAnchor constraintEqualToAnchor:status.topAnchor constant:-12]
    ]];
    if (self.readOnly) {
        NSTextField* notice = MakeLabel(@"這次用啟動參數開啟，改動不會存檔");
        notice.textColor = NSColor.secondaryLabelColor;
        notice.maximumNumberOfLines = 1;
        notice.usesSingleLineMode = YES;
        [content addSubview:notice];
        [NSLayoutConstraint activateConstraints:@[
            [notice.leadingAnchor constraintEqualToAnchor:content.leadingAnchor constant:20],
            [notice.trailingAnchor constraintEqualToAnchor:content.trailingAnchor constant:-20],
            [notice.bottomAnchor constraintEqualToAnchor:content.bottomAnchor constant:-20],
            [status.bottomAnchor constraintEqualToAnchor:notice.topAnchor constant:-6]
        ]];
    } else {
        [status.bottomAnchor constraintEqualToAnchor:content.bottomAnchor constant:-20].active = YES;
    }
    __weak typeof(self) weakSelf = self;
    tabs.selectionChanged = ^(NSTabView* view) {
        [weakSelf resizeToFitTab:view];
    };
    [tabs selectTabViewItem:general];
    [self resizeToFitTab:tabs];
    [window center];
}

- (void)resizeToFitTab:(NSTabView*)tabView {
    if (!self.window || !tabView.selectedTabViewItem || !self.statusLabel) return;
    NSView* page = tabView.selectedTabViewItem.view;
    [tabView layoutSubtreeIfNeeded];
    [page layoutSubtreeIfNeeded];
    const CGFloat itemHeight = page.fittingSize.height;
    CGFloat pageHeight = itemHeight;
    for (NSView* subview in page.subviews) {
        if (![subview isKindOfClass:NSScrollView.class]) continue;
        NSView* document = ((NSScrollView*)subview).documentView;
        [document layoutSubtreeIfNeeded];
        // The scroll page has the same 20-point margin as the general page.
        pageHeight = document.fittingSize.height + 40;
    }
    CGFloat tabBarHeight = tabView.fittingSize.height - itemHeight;
    if (tabBarHeight < 20) tabBarHeight = 28;
    const CGFloat statusHeight = MAX(self.statusLabel.fittingSize.height, 17);
    const CGFloat noticeHeight = self.readOnly ? 23 : 0;
    const CGFloat desired = pageHeight + tabBarHeight + 20 + 12 + statusHeight + noticeHeight + 20;
    const CGFloat height = MAX(240, MIN(760, ceil(desired)));
    [self.window setContentSize:NSMakeSize(self.window.contentView.frame.size.width, height)];
}

- (NSView*)pageWithStack:(NSStackView*)stack {
    NSView* page = [[NSView alloc] initWithFrame:NSZeroRect];
    [page addSubview:stack];
    PinEdges(stack, page, 20);
    return page;
}

- (NSView*)scrollPageWithStack:(NSStackView*)stack {
    NSView* page = [[NSView alloc] initWithFrame:NSZeroRect];
    NSScrollView* scroll = [[NSScrollView alloc] initWithFrame:NSZeroRect];
    scroll.translatesAutoresizingMaskIntoConstraints = NO;
    scroll.hasVerticalScroller = YES;
    scroll.autohidesScrollers = YES;
    scroll.documentView = stack;
    [page addSubview:scroll];
    PinEdges(scroll, page, 20);
    [NSLayoutConstraint activateConstraints:@[
        [stack.leadingAnchor constraintEqualToAnchor:scroll.contentView.leadingAnchor],
        [stack.trailingAnchor constraintEqualToAnchor:scroll.contentView.trailingAnchor],
        [stack.topAnchor constraintEqualToAnchor:scroll.contentView.topAnchor],
        [stack.heightAnchor constraintGreaterThanOrEqualToAnchor:scroll.contentView.heightAnchor]
    ]];
    return page;
}

- (NSStackView*)makeGeneralPage {
    NSStackView* page = VerticalStack();
    page.spacing = 16;
    NSButton* light = [[NSButton alloc] initWithFrame:NSZeroRect];
    light.title = @"光影開啟";
    light.buttonType = NSButtonTypeSwitch;
    light.target = self;
    light.action = @selector(lightChanged:);
    light.translatesAutoresizingMaskIntoConstraints = NO;
    self.lightButton = light;
    [page addArrangedSubview:light];

    NSPopUpButton* quality = [[NSPopUpButton alloc] initWithFrame:NSZeroRect pullsDown:NO];
    [quality addItemsWithTitles:@[@"高", @"中"]];
    quality.target = self;
    quality.action = @selector(qualityChanged:);
    quality.translatesAutoresizingMaskIntoConstraints = NO;
    self.qualityPopup = quality;
    [page addArrangedSubview:[self rowWithLabel:@"光影品質（下次啟動生效）" control:quality]];

    NSPopUpButton* music = [[NSPopUpButton alloc] initWithFrame:NSZeroRect pullsDown:NO];
    [music addItemsWithTitles:@[@"新曲", @"原曲"]];
    music.target = self;
    music.action = @selector(musicChanged:);
    music.translatesAutoresizingMaskIntoConstraints = NO;
    self.musicPopup = music;
    [page addArrangedSubview:[self rowWithLabel:@"配樂" control:music]];

    NSSlider* volume = [[NSSlider alloc] initWithFrame:NSZeroRect];
    volume.minValue = 0;
    volume.maxValue = 100;
    volume.continuous = YES;
    volume.target = self;
    volume.action = @selector(volumeChanged:);
    volume.translatesAutoresizingMaskIntoConstraints = NO;
    self.volumeSlider = volume;
    NSTextField* volumeValue = MakeLabel(@"100");
    volumeValue.preferredMaxLayoutWidth = 40;
    self.volumeValue = volumeValue;
    NSStackView* volumeRow = HorizontalStack(@[volume, volumeValue]);
    [page addArrangedSubview:[self rowWithLabel:@"音量" control:volumeRow]];

    NSTextField* version = MakeLabel([NSString stringWithFormat:@"版本 %s", SF2HD_VERSION]);
    [page addArrangedSubview:version];
    NSButton* restore = MakeButton(@"恢復預設值", self, @selector(restoreGeneral:), 0);
    [page addArrangedSubview:restore];
    return page;
}

- (NSStackView*)makeKeyboardPage {
    NSStackView* page = VerticalStack();
    [page addArrangedSubview:MakeLabel(@"鍵盤對應（Esc 保留）")];
    NSStackView* players = HorizontalStack(@[[self playerStack:0], [self playerStack:1]]);
    players.alignment = NSLayoutAttributeTop;
    players.spacing = 24;
    [page addArrangedSubview:players];
    NSStackView* functions = VerticalStack();
    functions.spacing = 8;
    [functions addArrangedSubview:MakeLabel(@"功能鍵", YES)];
    for (std::size_t i = static_cast<std::size_t>(settings::KeyboardAction::Pause);
         i < static_cast<std::size_t>(settings::KeyboardAction::Count); ++i) {
        const auto action = static_cast<settings::KeyboardAction>(i);
        NSButton* button = [self keyboardButtonForAction:action];
        [functions addArrangedSubview:BindingRow(KeyboardLabel(action), button)];
    }
    [page addArrangedSubview:functions];
    [page addArrangedSubview:MakeButton(@"恢復預設值", self, @selector(restoreKeyboard:), 0)];
    return page;
}

- (NSStackView*)playerStack:(int)player {
    NSStackView* page = VerticalStack();
    [page addArrangedSubview:MakeLabel(player == 0 ? @"1P" : @"2P", YES)];
    for (int i = 0; i < 12; ++i) {
        const auto action = static_cast<settings::KeyboardAction>(player * 12 + i);
        NSButton* button = [self keyboardButtonForAction:action];
        [page addArrangedSubview:BindingRow(KeyboardLabel(action), button)];
    }
    return page;
}

- (NSButton*)keyboardButtonForAction:(settings::KeyboardAction)action {
    const auto index = static_cast<std::size_t>(action);
    NSButton* button = MakeButton(@"", self, @selector(keyboardButton:), static_cast<NSInteger>(index));
    [_keyboardButtons addObject:button];
    return button;
}

- (NSStackView*)makeGamepadPage {
    NSStackView* page = VerticalStack();
    [page addArrangedSubview:MakeLabel(@"方向固定使用十字鍵與左搖桿；兩位玩家共用。")];
    for (std::size_t i = 0; i < static_cast<std::size_t>(settings::GamepadAction::Count); ++i) {
        const auto action = static_cast<settings::GamepadAction>(i);
        NSButton* button = MakeButton(@"", self, @selector(gamepadButton:), static_cast<NSInteger>(i));
        [_gamepadButtons addObject:button];
        [page addArrangedSubview:BindingRow(GamepadLabel(action), button)];
    }
    [page addArrangedSubview:MakeLabel(@"按下按鈕後請先放開，再按新的按鈕。")];
    [page addArrangedSubview:MakeButton(@"恢復預設值", self, @selector(restoreGamepad:), 0)];
    return page;
}

- (NSStackView*)rowWithLabel:(NSString*)title control:(NSView*)control {
    NSTextField* label = MakeLabel(title);
    label.alignment = NSTextAlignmentRight;
    label.preferredMaxLayoutWidth = 220;
    [label.widthAnchor constraintEqualToConstant:220].active = YES;
    [label setContentHuggingPriority:NSLayoutPriorityRequired
                        forOrientation:NSLayoutConstraintOrientationHorizontal];
    return HorizontalStack(@[label, control]);
}

- (NSStackView*)makeTrainingPage {
    NSStackView* page = VerticalStack();
    page.spacing = 12;
    NSButton* enabled = [[NSButton alloc] initWithFrame:NSZeroRect];
    enabled.title = @"開啟訓練模式";
    enabled.buttonType = NSButtonTypeSwitch;
    enabled.target = self;
    enabled.action = @selector(trainingEnabledChanged:);
    enabled.translatesAutoresizingMaskIntoConstraints = NO;
    self.trainingEnabledButton = enabled;
    [page addArrangedSubview:enabled];

    NSStackView* body = VerticalStack();
    body.spacing = 8;
    self.trainingBody = body;
    _trainingControlsEnabled = YES;
    [page addArrangedSubview:body];

    auto lifePopup = ^NSPopUpButton*(int player) {
        NSPopUpButton* popup = [[NSPopUpButton alloc] initWithFrame:NSZeroRect pullsDown:NO];
        [popup addItemsWithTitles:@[@"正常", @"不減", @"連段後補滿"]];
        popup.tag = player;
        popup.target = self;
        popup.action = @selector(trainingLifeChanged:);
        popup.translatesAutoresizingMaskIntoConstraints = NO;
        return popup;
    };
    self.p1LifePopup = lifePopup(0);
    self.p2LifePopup = lifePopup(1);
    [body addArrangedSubview:[self rowWithLabel:@"1P 體力" control:self.p1LifePopup]];
    [body addArrangedSubview:[self rowWithLabel:@"2P 體力" control:self.p2LifePopup]];

    NSButton* timer = [[NSButton alloc] initWithFrame:NSZeroRect];
    timer.title = @"時間停止";
    timer.buttonType = NSButtonTypeSwitch;
    timer.target = self;
    timer.action = @selector(trainingTimerChanged:);
    timer.translatesAutoresizingMaskIntoConstraints = NO;
    self.timerButton = timer;
    [body addArrangedSubview:timer];
    NSButton* dizzy = [[NSButton alloc] initWithFrame:NSZeroRect];
    dizzy.title = @"不會暈眩";
    dizzy.buttonType = NSButtonTypeSwitch;
    dizzy.target = self;
    dizzy.action = @selector(trainingDizzyChanged:);
    dizzy.translatesAutoresizingMaskIntoConstraints = NO;
    self.dizzyButton = dizzy;
    [body addArrangedSubview:dizzy];

    NSPopUpButton* dummy = [[NSPopUpButton alloc] initWithFrame:NSZeroRect pullsDown:NO];
    [dummy addItemsWithTitles:@[@"玩家操作", @"站立", @"蹲下", @"一直跳", @"自動防禦", @"第一下之後防禦"]];
    dummy.target = self;
    dummy.action = @selector(trainingDummyChanged:);
    dummy.translatesAutoresizingMaskIntoConstraints = NO;
    self.dummyPopup = dummy;
    [body addArrangedSubview:[self rowWithLabel:@"對手（2P）動作" control:dummy]];

    [body addArrangedSubview:MakeLabel(@"重設位置", YES)];
    NSStackView* resets = HorizontalStack(@[
        MakeButton(@"開局", self, @selector(trainingReset:), 0),
        MakeButton(@"左邊角", self, @selector(trainingReset:), 1),
        MakeButton(@"右邊角", self, @selector(trainingReset:), 2)
    ]);
    [body addArrangedSubview:resets];
    [body addArrangedSubview:MakeButton(@"讓 2P 加入", self, @selector(trainingJoin:), 0)];
    [body addArrangedSubview:MakeButton(@"恢復預設值", self, @selector(trainingRestore:), 0)];
    NSTextField* status = MakeLabel(@"");
    status.textColor = NSColor.secondaryLabelColor;
    self.trainingStatus = status;
    [body addArrangedSubview:status];
    return page;
}

- (void)trainingEnabledChanged:(NSButton*)sender {
    if (!_playback) return;
    _playback->setTrainingEnabled(sender.state == NSControlStateValueOn);
    [self refreshTraining];
}

- (void)trainingLifeChanged:(NSPopUpButton*)sender {
    if (!_playback) return;
    const game::TrainingSettings::Life values[] = {
        game::TrainingSettings::Life::Normal,
        game::TrainingSettings::Life::Keep,
        game::TrainingSettings::Life::Refill
    };
    const NSInteger index = sender.indexOfSelectedItem;
    if (index < 0 || index >= 3) return;
    auto value = _playback->training().settings();
    const int player = sender.tag == 0 ? 0 : 1;
    value.life[player] = values[index];
    _playback->training().setSettings(value);
    [self refreshTraining];
}

- (void)trainingDummyChanged:(NSPopUpButton*)sender {
    if (!_playback) return;
    const game::TrainingSettings::Dummy values[] = {
        game::TrainingSettings::Dummy::Human,
        game::TrainingSettings::Dummy::Stand,
        game::TrainingSettings::Dummy::Crouch,
        game::TrainingSettings::Dummy::Jump,
        game::TrainingSettings::Dummy::Block,
        game::TrainingSettings::Dummy::BlockAfterHit
    };
    const NSInteger index = sender.indexOfSelectedItem;
    if (index < 0 || index >= 6) return;
    auto value = _playback->training().settings();
    value.dummy = values[index];
    _playback->training().setSettings(value);
    [self refreshTraining];
}

- (void)trainingTimerChanged:(NSButton*)sender {
    if (!_playback) return;
    auto value = _playback->training().settings();
    value.stopTimer = sender.state == NSControlStateValueOn;
    _playback->training().setSettings(value);
    [self refreshTraining];
}

- (void)trainingDizzyChanged:(NSButton*)sender {
    if (!_playback) return;
    auto value = _playback->training().settings();
    value.noDizzy = sender.state == NSControlStateValueOn;
    _playback->training().setSettings(value);
    [self refreshTraining];
}

- (void)trainingReset:(NSButton*)sender {
    if (!_playback) return;
    const game::TrainingReset values[] = {
        game::TrainingReset::Start,
        game::TrainingReset::Left,
        game::TrainingReset::Right
    };
    if (sender.tag < 0 || sender.tag >= 3) return;
    _playback->requestTrainingReset(values[sender.tag]);
    [self refreshTraining];
}

- (void)trainingJoin:(id)sender {
    (void)sender;
    if (_playback) _playback->request2PJoin();
}

- (void)trainingRestore:(id)sender {
    (void)sender;
    if (_playback) _playback->restoreTraining();
    [self refreshTraining];
}

- (void)refreshTraining {
    if (!_trainingUI || !_playback || !self.trainingEnabledButton) return;
    const auto value = _playback->training().settings();
    const auto view = _playback->training().view();
    const BOOL enabled = value.enabled ? YES : NO;
    self.trainingEnabledButton.state = enabled ? NSControlStateValueOn : NSControlStateValueOff;
    const NSInteger p1 = LifeIndex(value.life[0]), p2 = LifeIndex(value.life[1]);
    if (self.p1LifePopup.indexOfSelectedItem != p1) [self.p1LifePopup selectItemAtIndex:p1];
    if (self.p2LifePopup.indexOfSelectedItem != p2) [self.p2LifePopup selectItemAtIndex:p2];
    const NSInteger dummy = DummyIndex(value.dummy);
    if (self.dummyPopup.indexOfSelectedItem != dummy) [self.dummyPopup selectItemAtIndex:dummy];
    self.timerButton.state = value.stopTimer ? NSControlStateValueOn : NSControlStateValueOff;
    self.dizzyButton.state = value.noDizzy ? NSControlStateValueOn : NSControlStateValueOff;
    if (_trainingControlsEnabled != enabled) {
        _trainingControlsEnabled = enabled;
        self.trainingBody.alphaValue = enabled ? 1.0 : 0.45;
        SetEnabledRecursively(self.trainingBody, enabled);
    }

    NSMutableArray<NSString*>* messages = [NSMutableArray array];
    if (!view.players[1].human) [messages addObject:@"對手是電腦，請讓 2P 加入"];
    if (view.resetPending) [messages addObject:@"重設中…"];
    if (_playback->joinInProgress()) [messages addObject:@"正在讓 2P 加入…"];
    if (messages.count == 0)
        [messages addObject:enabled ? @"訓練模式開啟；設定只在這次執行有效，不存檔" : @"訓練模式關閉；設定只在這次執行有效，不存檔"];
    NSString* text = [messages componentsJoinedByString:@"\n"];
    if (![self.trainingStatus.stringValue isEqualToString:text]) self.trainingStatus.stringValue = text;
}

- (void)refresh {
    if (!_settings) return;
    self.lightButton.state = _settings->light ? NSControlStateValueOn : NSControlStateValueOff;
    [self.qualityPopup selectItemAtIndex:_settings->quality == settings::Quality::Medium ? 1 : 0];
    [self.musicPopup selectItemAtIndex:_settings->music == settings::Music::Arcade ? 1 : 0];
    self.volumeSlider.intValue = _settings->volume;
    self.volumeValue.stringValue = [NSString stringWithFormat:@"%d", _settings->volume];
    for (std::size_t i = 0; i < _keyboardButtons.count; ++i) {
        NSButton* button = _keyboardButtons[i];
        if (button != self.capturingButton)
            button.title = SF2HDANSIKeyName(_settings->keyboard[i]);
    }
    for (std::size_t i = 0; i < _gamepadButtons.count; ++i) {
        NSButton* button = _gamepadButtons[i];
        if (button != self.capturingButton)
            button.title = [NSString stringWithUTF8String:settings::gamepadButtonDisplayName(_settings->gamepad[i])];
    }
    [self refreshTraining];
}

- (BOOL)save {
    if (self.readOnly) {
        self.statusLabel.stringValue = @"啟動參數優先，本次不寫設定檔";
        return YES;
    }
    const bool ok = _settings->save(std::filesystem::path(self.path.UTF8String));
    self.statusLabel.stringValue = ok ? @"已儲存" : @"存檔失敗：舊檔未更動";
    return ok;
}

- (void)lightChanged:(NSButton*)sender {
    _settings->light = sender.state == NSControlStateValueOn;
    if (self.lightChanged) self.lightChanged(_settings->light);
    [self save];
}

- (void)qualityChanged:(NSPopUpButton*)sender {
    _settings->quality = sender.indexOfSelectedItem == 1 ? settings::Quality::Medium : settings::Quality::High;
    [self save];
}

- (void)musicChanged:(NSPopUpButton*)sender {
    _settings->music = sender.indexOfSelectedItem == 1 ? settings::Music::Arcade : settings::Music::New;
    if (self.musicChanged) self.musicChanged();
    [self save];
}

- (void)volumeChanged:(NSSlider*)sender {
    _settings->volume = static_cast<int>(std::lround(sender.intValue));
    self.volumeValue.stringValue = [NSString stringWithFormat:@"%d", _settings->volume];
    if (self.volumeChanged) self.volumeChanged(_settings->volume);
    [self save];
}

- (void)restoreGeneral:(id)sender {
    (void)sender;
    [self cancelCapture];
    _settings->resetGeneral();
    if (self.lightChanged) self.lightChanged(_settings->light);
    if (self.musicChanged) self.musicChanged();
    if (self.volumeChanged) self.volumeChanged(_settings->volume);
    [self save];
    [self refresh];
}

- (void)restoreKeyboard:(id)sender {
    (void)sender;
    [self cancelCapture];
    _settings->resetKeyboard();
    [self save];
    [self refresh];
    if (self.mappingsChanged) self.mappingsChanged();
}

- (void)restoreGamepad:(id)sender {
    (void)sender;
    [self cancelCapture];
    _settings->resetGamepad();
    [self save];
    [self refresh];
    if (self.mappingsChanged) self.mappingsChanged();
}

- (void)keyboardButton:(NSButton*)sender {
    [self cancelCapture];
    self.capturingKeyboard = YES;
    self.capturingAction = static_cast<NSUInteger>(sender.tag);
    self.capturingButton = sender;
    sender.title = @"請按新的按鍵…";
    self.statusLabel.stringValue = @"按下一般按鍵；修飾鍵不能指定，Esc 或點別處取消";
}

- (void)gamepadButton:(NSButton*)sender {
    [self cancelCapture];
    self.capturingGamepad = YES;
    self.waitingForRelease = YES;
    self.capturingAction = static_cast<NSUInteger>(sender.tag);
    self.capturingButton = sender;
    sender.title = @"請按手把按鈕…";
    self.statusLabel.stringValue = @"請先放開目前按鈕";
    __weak typeof(self) weakSelf = self;
    self.padTimer = [NSTimer timerWithTimeInterval:0.05 repeats:YES block:^(NSTimer*) {
        [weakSelf pollGamepad];
    }];
    [[NSRunLoop mainRunLoop] addTimer:self.padTimer forMode:NSRunLoopCommonModes];
}

- (void)completeKeyboard:(std::uint16_t)code {
    if (!self.capturingKeyboard) return;
    if (settings::isModifierKey(code)) {
        self.statusLabel.stringValue = @"修飾鍵不能指定，請按一般按鍵";
        return;
    }
    const auto action = static_cast<settings::KeyboardAction>(self.capturingAction);
    self.capturingKeyboard = NO;
    self.capturingButton = nil;
    if (_settings->assignKeyboard(action, code)) {
        [self refresh];
        [self save];
        if (self.mappingsChanged) self.mappingsChanged();
    } else {
        [self refresh];
        self.statusLabel.stringValue = @"此鍵不能指定";
    }
}

- (void)completeGamepad:(settings::GamepadButton)code {
    if (!self.capturingGamepad || self.waitingForRelease) return;
    const auto action = static_cast<settings::GamepadAction>(self.capturingAction);
    self.capturingGamepad = NO;
    self.capturingButton = nil;
    [self.padTimer invalidate];
    self.padTimer = nil;
    if (_settings->assignGamepad(action, code)) {
        [self refresh];
        [self save];
        if (self.mappingsChanged) self.mappingsChanged();
    } else {
        [self refresh];
        self.statusLabel.stringValue = @"無法指定此手把按鈕";
    }
}

- (void)pollGamepad {
    if (!self.capturingGamepad) return;
    bool anyPressed = false, found = false;
    settings::GamepadButton pressed = settings::GamepadButton::Options;
    for (GCController* controller in GCController.controllers) {
        for (const auto& entry : PadButtons(controller)) {
            if (!entry.input.isPressed) continue;
            anyPressed = true;
            if (!found) {
                found = true;
                pressed = entry.code;
            }
        }
    }
    if (self.waitingForRelease) {
        if (!anyPressed) {
            self.waitingForRelease = NO;
            self.statusLabel.stringValue = @"請按新的手把按鈕；Esc 取消";
        }
        return;
    }
    if (found) [self completeGamepad:pressed];
}

- (void)cancelCapture {
    self.capturingKeyboard = NO;
    self.capturingGamepad = NO;
    self.waitingForRelease = NO;
    self.capturingButton = nil;
    [self.padTimer invalidate];
    self.padTimer = nil;
    [self refresh];
    self.statusLabel.stringValue = @"已取消";
}

- (void)installEventMonitors {
    if (self.keyMonitor || self.mouseMonitor) return;
    __weak typeof(self) weakSelf = self;
    self.keyMonitor = [NSEvent addLocalMonitorForEventsMatchingMask:NSEventMaskKeyDown
        handler:^NSEvent*(NSEvent* event) {
            __strong typeof(weakSelf) self = weakSelf;
            if (!self) return event;
            if (event.keyCode == 53 && (self.capturingKeyboard || self.capturingGamepad)) {
                [self cancelCapture];
                self.statusLabel.stringValue = @"已取消";
                return nil;
            }
            if (self.capturingKeyboard) {
                if (event.window != self.window) {
                    [self cancelCapture];
                    return event;
                }
                [self completeKeyboard:event.keyCode];
                return nil;
            }
            return event;
        }];
    self.mouseMonitor = [NSEvent addLocalMonitorForEventsMatchingMask:NSEventMaskLeftMouseDown
        handler:^NSEvent*(NSEvent* event) {
            __strong typeof(weakSelf) self = weakSelf;
            if (!self || (!self.capturingKeyboard && !self.capturingGamepad)) return event;
            if (event.window != self.window) {
                [self cancelCapture];
                return event;
            }
            NSView* content = self.window.contentView;
            NSPoint point = [content convertPoint:event.locationInWindow fromView:nil];
            NSView* hit = [content hitTest:point];
            if (hit != self.capturingButton) [self cancelCapture];
            return event;
        }];
}

- (void)removeEventMonitors {
    if (self.keyMonitor) [NSEvent removeMonitor:self.keyMonitor];
    if (self.mouseMonitor) [NSEvent removeMonitor:self.mouseMonitor];
    self.keyMonitor = nil;
    self.mouseMonitor = nil;
}

- (void)windowWillClose:(NSNotification*)note {
    (void)note;
    [self cancelCapture];
    [self removeEventMonitors];
}

@end
