#import <UIKit/UIKit.h>

NS_ASSUME_NONNULL_BEGIN

/// Logs for a single app: newest first, with filters on the calendar day and
/// the Mosaic host version that produced the run. Tapping a session pushes
/// the full journal (MosaicLogDetailController).
@interface MosaicAppLogsController : UITableViewController

- (instancetype)initWithAppName:(NSString*)appName;

@end

NS_ASSUME_NONNULL_END
