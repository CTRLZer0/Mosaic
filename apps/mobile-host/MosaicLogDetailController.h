#import <UIKit/UIKit.h>

#import "MosaicLogManager.h"

NS_ASSUME_NONNULL_BEGIN

/// Full journal for a single session: device data, app info, session timing
/// and the complete console output, with export.
@interface MosaicLogDetailController : UITableViewController

- (instancetype)initWithSession:(MOSAICLogSession*)session;

@end

NS_ASSUME_NONNULL_END
