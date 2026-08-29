#import <UIKit/UIKit.h>

#import "MosaicLogManager.h"

NS_ASSUME_NONNULL_BEGIN

/// Journal for a single run: device/app metadata, bounded live console preview,
/// non-destructive verbosity filtering and full-file export.
@interface MosaicLogDetailController : UITableViewController

- (instancetype)initWithSession:(MOSAICLogSession*)session;

@end

NS_ASSUME_NONNULL_END
