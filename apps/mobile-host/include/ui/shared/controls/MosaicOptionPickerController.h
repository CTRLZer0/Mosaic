#import <UIKit/UIKit.h>

NS_ASSUME_NONNULL_BEGIN

/// A native Settings-style picker: a list of options with a checkmark on the
/// currently selected one. Pushed onto a navigation stack; taps update the
/// selection and pop back.
@interface MosaicOptionPickerController : UITableViewController

/// options: array of NSString titles; selectedIndex: current selection (-1 for none).
- (instancetype)initWithTitle:(NSString*)title
                      options:(NSArray<NSString*>*)options
                selectedIndex:(NSInteger)selectedIndex
                     onSelect:(void (^)(NSInteger index))onSelect;

@end

NS_ASSUME_NONNULL_END
