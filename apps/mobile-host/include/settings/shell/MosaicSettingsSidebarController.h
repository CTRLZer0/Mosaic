#import <UIKit/UIKit.h>

NS_ASSUME_NONNULL_BEGIN

/// Category list used both by the compact phone Settings flow and by the
/// fixed primary column of the desktop Settings window.
@interface MosaicSettingsSidebarController : UICollectionViewController
@end

/// Desktop Settings shell. Owns a fixed-width sidebar and an independent
/// detail column. The divider is presentation-only: the sidebar cannot slide,
/// collapse or be resized away from the macOS System Settings geometry.
@interface MosaicSettingsWindowController : UIViewController
/// Back/forward control hosted by the desktop window title bar, matching the
/// placement used by macOS System Settings rather than adding a second toolbar.
@property(nonatomic, readonly) UIView* titleBarAccessoryView;
@end

NS_ASSUME_NONNULL_END
