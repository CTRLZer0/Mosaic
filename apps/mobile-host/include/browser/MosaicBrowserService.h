#pragma once

#import <Foundation/Foundation.h>
#import <UIKit/UIKit.h>

NS_ASSUME_NONNULL_BEGIN

FOUNDATION_EXPORT NSNotificationName const MosaicBrowserDidDismissNotification;

typedef NS_ENUM(NSInteger, MosaicBrowserBackend) {
    MosaicBrowserBackendNative = 0,
    MosaicBrowserBackendSystemDefault = 1,
};

typedef void (^MosaicBrowserAuthenticationCompletion)(NSURL* _Nullable callbackURL,
                                                       NSError* _Nullable error);

@interface MosaicBrowserService : NSObject
@property(class, nonatomic, readonly) MosaicBrowserService* sharedService;
@property(nonatomic, assign) MosaicBrowserBackend preferredBackend;

- (BOOL)openURL:(NSURL*)url;
- (BOOL)openURL:(NSURL*)url fromPresenter:(nullable UIViewController*)presenter;
- (BOOL)openStartPageFromPresenter:(nullable UIViewController*)presenter;

- (BOOL)authenticateURL:(NSURL*)url
      callbackURLScheme:(nullable NSString*)callbackURLScheme
          fromPresenter:(nullable UIViewController*)presenter
             completion:(MosaicBrowserAuthenticationCompletion)completion;
@end

NS_ASSUME_NONNULL_END
