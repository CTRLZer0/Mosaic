#import <Foundation/Foundation.h>

NS_ASSUME_NONNULL_BEGIN

/// Outcome of launching a guest bundle, ready for presentation.
@interface MOSAICGuestLaunchResult : NSObject
@property(nonatomic, assign) BOOL ran;
@property(nonatomic, copy) NSString* title;
@property(nonatomic, copy) NSString* message;
@property(nonatomic, assign) NSTimeInterval duration;
@end

/// Launches a guest bundle without any debugger: extracts the Mach-O from the
/// AOT image, converts it to a signed dylib (with the host's certificate) and
/// dlopens it, jumping to its LC_MAIN entry point. The prepared dylib is
/// cached at Contents/Resources/Mosaic/main.dylib. Executes synchronously.
/// `outputHandler` (optional) is invoked on an arbitrary queue with lines the
/// guest writes to stdout/stderr.
FOUNDATION_EXPORT MOSAICGuestLaunchResult* MOSAICLaunchGuest(
    NSString* bundlePath, NSArray<NSString*>* arguments,
    void (^_Nullable outputHandler)(NSString* line));

NS_ASSUME_NONNULL_END
