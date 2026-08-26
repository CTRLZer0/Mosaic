#import <UIKit/UIKit.h>

#import "MosaicLaunch.h"

NS_ASSUME_NONNULL_BEGIN

/// Full-screen console that runs a guest bundle and streams its stdout/stderr
/// live, UTM-style. Present modally; the guest is executed on a background
/// queue while this controller stays on screen until the user dismisses it.
@interface MosaicGuestConsoleController : UIViewController

/// Creates the console for a guest bundle (the .app directory path).
- (instancetype)initWithBundlePath:(NSString*)bundlePath
                          appName:(NSString*)appName
                       appVersion:(nullable NSString*)appVersion
                 bundleIdentifier:(nullable NSString*)bundleIdentifier;

/// Called on the main queue with each line the guest writes to stdout/stderr.
@property(nonatomic, copy, nullable) void (^outputHandler)(NSString* line);

/// Called on the main queue when the guest finishes (exit or error), with the
/// launch outcome so callers can record the last launch.
@property(nonatomic, copy, nullable) void (^completionHandler)(MOSAICGuestLaunchResult*);

@end

NS_ASSUME_NONNULL_END
