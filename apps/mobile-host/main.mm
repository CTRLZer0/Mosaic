#import <UIKit/UIKit.h>

#import "MosaicGridController.h"
#import "MosaicLogManager.h"

@interface MosaicMobileSceneDelegate : UIResponder <UIWindowSceneDelegate>
@property(nonatomic, strong) UIWindow* mainWindow;
@end

@implementation MosaicMobileSceneDelegate

- (void)scene:(UIScene*)scene
    willConnectToSession:(UISceneSession*)session
                 options:(UISceneConnectionOptions*)options {
    (void)session;
    (void)options;
    if (![scene isKindOfClass:[UIWindowScene class]]) {
        return;
    }
    UIWindowScene* windowScene = (UIWindowScene*)scene;

    self.mainWindow = [[UIWindow alloc] initWithWindowScene:windowScene];
    self.mainWindow.rootViewController =
        [[UINavigationController alloc]
            initWithRootViewController:[[MosaicGridController alloc] init]];
    [self.mainWindow makeKeyAndVisible];
}

@end

int main(int argc, char* argv[]) {
    @autoreleasepool {
        // Flag any guest session that was in progress when the host last ran:
        // the guest runs in-process, so a guest crash kills the host before the
        // session end is recorded — this is how crashes are detected.
        [MOSAICLogManager.sharedManager reconcileIncompleteSessions];

        NSString* delegateClassName = NSStringFromClass([MosaicMobileSceneDelegate class]);
        return UIApplicationMain(argc, argv, nil, delegateClassName);
    }
}
