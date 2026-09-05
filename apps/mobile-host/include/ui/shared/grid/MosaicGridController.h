#import <UIKit/UIKit.h>

@class MOSAICLibraryEntry;
@class MosaicGridController;

NS_ASSUME_NONNULL_BEGIN

/// Presentation-neutral launch handoff. The Library owns discovery, sorting,
/// import and app details; the enclosing desktop owns how an app is presented.
@protocol MosaicGridControllerLaunchDelegate <NSObject>
/// Return YES when the request was accepted and the Library should not invoke
/// its standalone fallback launcher.
- (BOOL)gridController:(MosaicGridController*)controller
 didRequestLaunchEntry:(MOSAICLibraryEntry*)entry;
@optional
/// Return YES when the enclosing presentation host opened its native Settings surface.
- (BOOL)gridControllerDidRequestSettings:(MosaicGridController*)controller;
@end

/// Application Library: adaptive grid of imported apps with search, sorting,
/// drag-and-drop reordering, details and import management.
@interface MosaicGridController : UIViewController

@property(nonatomic, weak, nullable) id<MosaicGridControllerLaunchDelegate> launchDelegate;

/// Imports URLs received from Files, Share Sheet or another app.
- (void)importExternalURLs:(NSArray<NSURL*>*)urls;

/// Runs a device-test request after the library is ready. `importPath` is
/// relative to Documents when it is not absolute; the imported entry is
/// launched after the import finishes.
- (void)runAutomationForBundleIdentifier:(nullable NSString*)bundleIdentifier
                              importPath:(nullable NSString*)importPath;

@end

NS_ASSUME_NONNULL_END
