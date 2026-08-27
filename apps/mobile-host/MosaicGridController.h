#import <UIKit/UIKit.h>

NS_ASSUME_NONNULL_BEGIN

/// Home screen: adaptive grid of imported apps with search, sorting,
/// drag-and-drop reordering, jiggle mode and detail sheets.
@interface MosaicGridController : UIViewController

/// Imports URLs received from Files, Share Sheet or another app.
- (void)importExternalURLs:(NSArray<NSURL*>*)urls;

@end

NS_ASSUME_NONNULL_END
