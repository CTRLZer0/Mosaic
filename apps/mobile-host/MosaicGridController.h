#import <UIKit/UIKit.h>

NS_ASSUME_NONNULL_BEGIN

/// Home screen: adaptive grid of imported apps with search, sorting,
/// drag-and-drop reordering, jiggle mode and detail sheets.
@interface MosaicGridController : UIViewController

/// Imports URLs received from Files, Share Sheet or another app.
- (void)importExternalURLs:(NSArray<NSURL*>*)urls;

/// Runs a device-test request after the library is ready. `importPath` is
/// relative to Documents when it is not absolute; the imported entry is
/// launched after the import finishes.
- (void)runAutomationForBundleIdentifier:(nullable NSString*)bundleIdentifier
                              importPath:(nullable NSString*)importPath;

@end

NS_ASSUME_NONNULL_END
