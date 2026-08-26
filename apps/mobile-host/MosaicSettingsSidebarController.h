#import <UIKit/UIKit.h>

NS_ASSUME_NONNULL_BEGIN

/// Sidebar listing the settings categories with the native iOS look (tinted
/// icon tiles, automatic selection highlight). Tapping a row replaces the
/// detail column of the enclosing UISplitViewController with that category's
/// screen; detail controllers are cached per category so state is kept.
@interface MosaicSettingsSidebarController : UICollectionViewController
@end

NS_ASSUME_NONNULL_END
