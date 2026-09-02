#import <UIKit/UIKit.h>

NS_ASSUME_NONNULL_BEGIN

/// Categories of settings, shown one at a time. The sidebar
/// (MosaicSettingsSidebarController) picks which one is visible.
typedef NS_ENUM(NSInteger, MOSAICSettingsCategory) {
    MOSAICSettingsCategoryInteraction = 0,
    MOSAICSettingsCategoryExecution,
    MOSAICSettingsCategoryCertificate,
    MOSAICSettingsCategoryInfo,
    MOSAICSettingsCategoryLibrary,
    MOSAICSettingsCategoryLogs,
    MOSAICSettingsCategoryCredits,
    MOSAICSettingsCategoryAppearance,
    MOSAICSettingsCategoryCompatibility,
    MOSAICSettingsCategoryStorage,
};

/// Settings screen: shows a single category of settings, chosen through the
/// sidebar of the enclosing UISplitViewController.
@interface MosaicSettingsController : UITableViewController

- (instancetype)initWithCategory:(MOSAICSettingsCategory)category;

@end

NS_ASSUME_NONNULL_END
