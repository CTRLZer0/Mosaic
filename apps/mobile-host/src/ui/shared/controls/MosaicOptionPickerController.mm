#import "MosaicOptionPickerController.h"

NS_ASSUME_NONNULL_BEGIN

@interface MosaicOptionPickerController ()
@property(nonatomic, copy) NSArray<NSString*>* options;
@property(nonatomic, assign) NSInteger selectedIndex;
@property(nonatomic, copy) void (^onSelect)(NSInteger);
@end

@implementation MosaicOptionPickerController

- (instancetype)initWithTitle:(NSString*)title
                      options:(NSArray<NSString*>*)options
                selectedIndex:(NSInteger)selectedIndex
                     onSelect:(void (^)(NSInteger))onSelect {
    self = [super initWithStyle:UITableViewStyleInsetGrouped];
    if (self) {
        self.title = title;
        _options = [options copy];
        _selectedIndex = selectedIndex;
        _onSelect = onSelect;
    }
    return self;
}

#pragma mark - Table view

- (NSInteger)numberOfSectionsInTableView:(UITableView*)tableView {
    (void)tableView;
    return 1;
}

- (NSInteger)tableView:(UITableView*)tableView numberOfRowsInSection:(NSInteger)section {
    (void)tableView;
    (void)section;
    return (NSInteger)self.options.count;
}

- (UITableViewCell*)tableView:(UITableView*)tableView
        cellForRowAtIndexPath:(NSIndexPath*)indexPath {
    static NSString* cellID = @"OptionCell";
    UITableViewCell* cell = [tableView dequeueReusableCellWithIdentifier:cellID];
    if (!cell) {
        cell = [[UITableViewCell alloc] initWithStyle:UITableViewCellStyleDefault
                                      reuseIdentifier:cellID];
    }
    cell.textLabel.text = self.options[indexPath.row];
    cell.accessoryType = (indexPath.row == self.selectedIndex)
        ? UITableViewCellAccessoryCheckmark : UITableViewCellAccessoryNone;
    cell.selectionStyle = UITableViewCellSelectionStyleDefault;
    cell.textLabel.textColor = UIColor.labelColor;
    return cell;
}

- (void)tableView:(UITableView*)tableView didSelectRowAtIndexPath:(NSIndexPath*)indexPath {
    [tableView deselectRowAtIndexPath:indexPath animated:YES];
    self.selectedIndex = indexPath.row;
    [tableView reloadData];
    if (self.onSelect) {
        self.onSelect(indexPath.row);
    }
    [self.navigationController popViewControllerAnimated:YES];
}

@end

NS_ASSUME_NONNULL_END
