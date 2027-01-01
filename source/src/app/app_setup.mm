#import <AppKit/AppKit.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>
#include "app_setup.h"
#include "library.h"

#include <string>
#include <vector>

@class SF2HDSetupController;

void SF2HDSetupDropFiles(SF2HDSetupController* controller, NSArray<NSString*>* files);

@interface SF2HDSetupView : NSView
@property(nonatomic, weak) SF2HDSetupController* controller;
@end

@implementation SF2HDSetupView
- (instancetype)initWithFrame:(NSRect)frame {
    self = [super initWithFrame:frame];
    if (self) [self registerForDraggedTypes:@[NSPasteboardTypeFileURL]];
    return self;
}
- (NSDragOperation)draggingEntered:(id<NSDraggingInfo>)sender {
    (void)sender;
    return NSDragOperationCopy;
}
- (BOOL)performDragOperation:(id<NSDraggingInfo>)sender {
    NSArray<NSURL*>* urls = [[sender draggingPasteboard]
        readObjectsForClasses:@[NSURL.class]
        options:@{NSPasteboardURLReadingFileURLsOnlyKey: @YES}];
    NSMutableArray<NSString*>* files = [NSMutableArray array];
    for (NSURL* url in urls) if (url.isFileURL) [files addObject:url.path];
    SF2HDSetupDropFiles(self.controller, files);
    return files.count != 0;
}
@end

@interface SF2HDSetupController : NSObject <NSWindowDelegate>
@property(nonatomic, strong) NSWindow* window;
@property(nonatomic, strong) SF2HDSetupView* setupView;
@property(nonatomic, strong) NSTextField* romField;
@property(nonatomic, strong) NSTextField* assetsField;
@property(nonatomic, strong) NSTextField* romStatus;
@property(nonatomic, strong) NSTextField* assetsStatus;
@property(nonatomic, strong) NSTextField* message;
@property(nonatomic, strong) NSButton* startButton;
@property(nonatomic, copy) NSString* rom;
@property(nonatomic, copy) NSString* assets;
@property(nonatomic) BOOL romOK;
@property(nonatomic) BOOL assetsOK;
@property(nonatomic) BOOL started;
- (instancetype)initWithROM:(NSString*)rom assets:(NSString*)assets;
- (BOOL)run;
- (void)dropFiles:(NSArray<NSString*>*)files;
@end

namespace {
NSString* Text(const std::string& value) {
    NSString* result = [NSString stringWithUTF8String:value.c_str()];
    return result ? result : @"";
}

NSTextField* Label(NSString* value, NSRect frame, BOOL bold = NO) {
    NSTextField* label = [NSTextField labelWithString:value];
    label.frame = frame;
    label.font = bold ? [NSFont boldSystemFontOfSize:14] : [NSFont systemFontOfSize:13];
    label.textColor = NSColor.labelColor;
    label.lineBreakMode = NSLineBreakByWordWrapping;
    label.usesSingleLineMode = NO;
    return label;
}

NSTextField* Field(NSRect frame) {
    NSTextField* field = [[NSTextField alloc] initWithFrame:frame];
    field.bezelStyle = NSTextFieldRoundedBezel;
    field.selectable = YES;
    field.editable = YES;
    field.font = [NSFont systemFontOfSize:13];
    field.target = nil;
    return field;
}

NSButton* Button(NSString* title, NSRect frame, id target, SEL action) {
    NSButton* button = [[NSButton alloc] initWithFrame:frame];
    button.title = title;
    button.bezelStyle = NSBezelStyleRounded;
    button.target = target;
    button.action = action;
    return button;
}
} // namespace

@implementation SF2HDSetupController
- (instancetype)initWithROM:(NSString*)rom assets:(NSString*)assets {
    self = [super init];
    if (self) {
        _rom = [rom copy];
        _assets = [assets copy];
    }
    return self;
}

- (void)createWindow {
    NSWindow* window = [[NSWindow alloc] initWithContentRect:NSMakeRect(0, 0, 760, 430)
        styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskMiniaturizable
        backing:NSBackingStoreBuffered defer:NO];
    window.releasedWhenClosed = NO;
    window.title = @"SF2HD 設定";
    window.delegate = self;
    self.window = window;

    SF2HDSetupView* view = [[SF2HDSetupView alloc] initWithFrame:window.contentView.bounds];
    view.controller = self;
    self.setupView = view;
    window.contentView = view;

    [view addSubview:Label(@"請選擇 World 920513 的 ROM 與 SF2HD 素材資料夾；也可直接把檔案或資料夾拖到視窗。",
                           NSMakeRect(20, 370, 720, 42), YES)];

    [view addSubview:Label(@"ROM 檔", NSMakeRect(20, 315, 80, 24))];
    NSTextField* rom = Field(NSMakeRect(110, 312, 420, 26));
    rom.target = self;
    rom.action = @selector(pathEdited:);
    self.romField = rom;
    [view addSubview:rom];
    [view addSubview:Button(@"選擇…", NSMakeRect(545, 311, 190, 28), self, @selector(chooseROM:))];
    NSTextField* romStatus = Label(@"", NSMakeRect(110, 270, 625, 38));
    self.romStatus = romStatus;
    [view addSubview:romStatus];

    [view addSubview:Label(@"素材資料夾", NSMakeRect(20, 220, 80, 24))];
    NSTextField* assets = Field(NSMakeRect(110, 217, 420, 26));
    assets.target = self;
    assets.action = @selector(pathEdited:);
    self.assetsField = assets;
    [view addSubview:assets];
    [view addSubview:Button(@"選擇…", NSMakeRect(545, 216, 190, 28), self, @selector(chooseAssets:))];
    NSTextField* assetsStatus = Label(@"", NSMakeRect(110, 175, 625, 38));
    self.assetsStatus = assetsStatus;
    [view addSubview:assetsStatus];

    self.message = Label(@"", NSMakeRect(20, 90, 720, 55));
    self.message.textColor = NSColor.secondaryLabelColor;
    [view addSubview:self.message];
    self.startButton = Button(@"開始", NSMakeRect(420, 30, 150, 32), self, @selector(start:));
    [view addSubview:self.startButton];
    [view addSubview:Button(@"取消", NSMakeRect(585, 30, 150, 32), self, @selector(cancel:))];
}

- (BOOL)run {
    [self createWindow];
    self.romField.stringValue = self.rom ?: @"";
    self.assetsField.stringValue = self.assets ?: @"";
    [self validate];
    [self.window center];
    [self.window makeKeyAndOrderFront:nil];
    [NSApp activateIgnoringOtherApps:YES];
    [NSApp runModalForWindow:self.window];
    return self.started;
}

- (void)setStatus:(NSTextField*)label result:(const library::CheckResult&)result {
    label.stringValue = Text(result.message);
    label.textColor = result.ok ? [NSColor systemGreenColor] : [NSColor systemRedColor];
}

- (void)validate {
    self.rom = self.romField.stringValue ?: @"";
    self.assets = self.assetsField.stringValue ?: @"";
    if (self.rom.length == 0) {
        self.romOK = NO;
        self.romStatus.stringValue = @"請選擇 ROM ZIP 檔。";
        self.romStatus.textColor = NSColor.systemRedColor;
    } else {
        const auto result = library::checkRom(self.rom.UTF8String);
        self.romOK = result.ok;
        [self setStatus:self.romStatus result:result];
    }
    if (self.assets.length == 0) {
        self.assetsOK = NO;
        self.assetsStatus.stringValue = @"請選擇 SF2HD 素材資料夾。";
        self.assetsStatus.textColor = NSColor.systemRedColor;
    } else {
        const auto result = library::checkAssets(self.assets.UTF8String);
        self.assetsOK = result.ok;
        [self setStatus:self.assetsStatus result:result];
    }
    self.startButton.enabled = self.romOK && self.assetsOK;
}

- (void)pathEdited:(NSTextField*)sender {
    (void)sender;
    [self validate];
}

- (void)chooseROM:(id)sender {
    (void)sender;
    NSOpenPanel* panel = [NSOpenPanel openPanel];
    panel.canChooseFiles = YES;
    panel.canChooseDirectories = NO;
    panel.allowedContentTypes = @[[UTType typeWithFilenameExtension:@"zip"]];
    panel.message = @"請選擇 World 920513 的 ROM ZIP 檔";
    [panel beginSheetModalForWindow:self.window completionHandler:^(NSInteger result) {
        if (result == NSModalResponseOK && panel.URL) {
            self.rom = panel.URL.path;
            self.romField.stringValue = self.rom;
            [self validate];
        }
    }];
}

- (void)chooseAssets:(id)sender {
    (void)sender;
    NSOpenPanel* panel = [NSOpenPanel openPanel];
    panel.canChooseFiles = NO;
    panel.canChooseDirectories = YES;
    panel.canCreateDirectories = YES;
    panel.message = @"請選擇 SF2HD 素材資料夾";
    [panel beginSheetModalForWindow:self.window completionHandler:^(NSInteger result) {
        if (result == NSModalResponseOK && panel.URL) {
            self.assets = panel.URL.path;
            self.assetsField.stringValue = self.assets;
            [self validate];
        }
    }];
}

- (void)dropFiles:(NSArray<NSString*>*)files {
    BOOL foundROM = NO, foundAssets = NO;
    for (NSString* path in files) {
        BOOL directory = NO;
        if (![[NSFileManager defaultManager] fileExistsAtPath:path isDirectory:&directory]) continue;
        if (directory && !foundAssets) {
            self.assets = path;
            self.assetsField.stringValue = path;
            foundAssets = YES;
        } else if (!directory && !foundROM) {
            self.rom = path;
            self.romField.stringValue = path;
            foundROM = YES;
        }
    }
    [self validate];
    self.message.stringValue = (foundROM || foundAssets) ? @"已更新拖放的路徑，請查看檢查結果。" : @"拖放沒有識別到可讀取的檔案。";
}

- (void)start:(id)sender {
    (void)sender;
    [self validate];
    if (!self.romOK || !self.assetsOK) {
        self.message.stringValue = @"兩項檢查都通過後才能開始。";
        return;
    }
    const library::PathSettings value{self.rom.UTF8String, self.assets.UTF8String};
    if (!library::writePaths(library::pathsFile(), value)) {
        self.message.stringValue = @"無法儲存 paths.txt，請檢查資料夾權限後再試一次。";
        return;
    }
    self.started = YES;
    [self.window close];
}

- (void)cancel:(id)sender {
    (void)sender;
    self.started = NO;
    [self.window close];
}

- (void)windowWillClose:(NSNotification*)note {
    (void)note;
    [NSApp stopModal];
}
@end

void SF2HDSetupDropFiles(SF2HDSetupController* controller, NSArray<NSString*>* files) {
    [controller dropFiles:files];
}

bool SF2HDConfigureAppPaths(Options& options, std::string& error) {
    // Explicit paths are authoritative.  Do not even look at paths.txt.
    if (!options.rom.empty() || !options.assets.empty()) return true;
    // These modes are also excluded by SF2HDProgramMain; keep this guard here
    // so the setup code cannot accidentally touch the file in the future.
    if (options.headless || options.gpuCheck || options.frames) return true;

    @try {
        library::PathSettings saved;
        if (library::readPaths(library::pathsFile(), saved)) {
            const auto rom = library::checkRom(saved.rom);
            const auto assets = library::checkAssets(saved.assets);
            if (rom.ok && assets.ok) {
                options.rom = saved.rom;
                options.assets = saved.assets;
                return true;
            }
        }
        SF2HDSetupController* controller = [[SF2HDSetupController alloc]
            initWithROM:saved.rom.empty() ? @"" : [NSString stringWithUTF8String:saved.rom.c_str()]
                 assets:saved.assets.empty() ? @"" : [NSString stringWithUTF8String:saved.assets.c_str()]];
        if (![controller run]) return false;
        options.rom = controller.rom.UTF8String ?: "";
        options.assets = controller.assets.UTF8String ?: "";
        return true;
    } @catch (NSException* exception) {
        error = [exception.reason UTF8String] ?: "設定視窗發生錯誤";
        return false;
    }
}
