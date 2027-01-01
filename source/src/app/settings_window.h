#pragma once

#include "settings.h"

class Playback;

#ifdef __OBJC__
#import <AppKit/AppKit.h>
NSString* SF2HDANSIKeyName(std::uint16_t code);
// AppKit lives only on the main thread.  The settings data object is owned by
// the window code and is not retained by this controller.
@interface SF2HDSettingsController : NSObject
- (instancetype)initWithSettings:(settings::Settings*)value
                    settingsPath:(NSString*)path
                        readOnly:(BOOL)readOnly
                      trainingUI:(BOOL)trainingUI
                        playback:(Playback*)playback
                       pauseGame:(void (^)(void))pauseGame
                  mappingsChanged:(void (^)(void))mappingsChanged
                   lightChanged:(void (^)(BOOL))lightChanged
                    musicChanged:(void (^)(void))musicChanged
                   volumeChanged:(void (^)(NSInteger))volumeChanged;
- (void)installMenuWithQuit:(void (^)(void))quit;
- (void)show;
- (void)close;
- (void)refresh;
- (void)refreshTraining;
@property(nonatomic, readonly, getter=isVisible) BOOL visible;
@end
#endif
