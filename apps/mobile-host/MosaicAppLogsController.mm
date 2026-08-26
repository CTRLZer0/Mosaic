#import "MosaicAppLogsController.h"

#import "MosaicLibrary.h"
#import "MosaicLogDetailController.h"
#import "MosaicLogManager.h"

NS_ASSUME_NONNULL_BEGIN

@interface MosaicAppLogsController ()
@property(nonatomic, copy) NSString* appName;
@property(nonatomic, strong) NSArray<MOSAICLogSession*>* allSessions;
@property(nonatomic, strong, nullable) NSDate* selectedDay;
@property(nonatomic, copy, nullable) NSString* selectedMosaicVersion;
@property(nonatomic, assign) BOOL showDatePicker;
@property(nonatomic, strong) NSDateFormatter* shortFormatter;
@property(nonatomic, strong) NSDateFormatter* dayFormatter;
@end

@implementation MosaicAppLogsController

- (instancetype)initWithAppName:(NSString*)appName {
    self = [super initWithStyle:UITableViewStyleInsetGrouped];
    if (self) {
        _appName = [appName copy];
        _allSessions = @[];
        _shortFormatter = [[NSDateFormatter alloc] init];
        _shortFormatter.dateStyle = NSDateFormatterShortStyle;
        _shortFormatter.timeStyle = NSDateFormatterShortStyle;
        _dayFormatter = [[NSDateFormatter alloc] init];
        _dayFormatter.dateStyle = NSDateFormatterMediumStyle;
        _dayFormatter.timeStyle = NSDateFormatterNoStyle;
    }
    return self;
}

- (void)viewDidLoad {
    [super viewDidLoad];
    self.title = [NSString stringWithFormat:@"Log — %@", self.appName];
    [self reloadSessions];
}

- (void)reloadSessions {
    self.allSessions = [MOSAICLogManager.sharedManager sessionsForApp:self.appName];
    [self.tableView reloadData];
}

#pragma mark - Filtering

- (NSArray<MOSAICLogSession*>*)filteredSessions {
    NSMutableArray* result = [NSMutableArray array];
    for (MOSAICLogSession* session in self.allSessions) {
        if (self.selectedDay != nil) {
            if (![NSCalendar.currentCalendar isDate:session.startedAt
                                          inSameDayAsDate:self.selectedDay]) {
                continue;
            }
        }
        if (self.selectedMosaicVersion.length > 0 &&
            ![session.mosaicVersion isEqualToString:self.selectedMosaicVersion]) {
            continue;
        }
        [result addObject:session];
    }
    return result;
}

- (void)toggleDatePicker {
    self.showDatePicker = !self.showDatePicker;
    [self.tableView reloadData];
}

- (void)dateChanged:(UIDatePicker*)picker {
    self.selectedDay = picker.date;
    [self.tableView reloadData];
}

- (void)clearDateFilter {
    self.selectedDay = nil;
    self.showDatePicker = NO;
    [self.tableView reloadData];
}

- (void)promptVersionFilter {
    NSArray<NSString*>* versions = [MOSAICLogManager.sharedManager mosaicVersionsForApp:self.appName];
    UIAlertController* alert = [UIAlertController
        alertControllerWithTitle:@"Versione Mosaic"
                         message:@"Mostra solo i log generati da questa versione dell'host."
                  preferredStyle:UIAlertControllerStyleActionSheet];
    [alert addAction:[UIAlertAction actionWithTitle:@"Tutte le versioni"
                                              style:UIAlertActionStyleDefault
                                            handler:^(UIAlertAction* action) {
        (void)action;
        self.selectedMosaicVersion = nil;
        [self.tableView reloadData];
    }]];
    for (NSString* version in versions) {
        [alert addAction:[UIAlertAction actionWithTitle:version
                                                  style:UIAlertActionStyleDefault
                                                handler:^(UIAlertAction* action) {
            (void)action;
            self.selectedMosaicVersion = version;
            [self.tableView reloadData];
        }]];
    }
    [alert addAction:[UIAlertAction actionWithTitle:@"Annulla"
                                              style:UIAlertActionStyleCancel handler:nil]];
    if (alert.popoverPresentationController) {
        alert.popoverPresentationController.sourceView = self.view;
        alert.popoverPresentationController.sourceRect = CGRectMake(
            self.view.bounds.size.width / 2, 8, 1, 1);
    }
    [self presentViewController:alert animated:YES completion:nil];
}

#pragma mark - Table view

- (NSInteger)numberOfSectionsInTableView:(UITableView*)tableView {
    (void)tableView;
    return 2;  // 0 = filters, 1 = sessions
}

- (nullable NSString*)tableView:(UITableView*)tableView titleForHeaderInSection:(NSInteger)section {
    (void)tableView;
    if (section == 1) {
        NSInteger count = (NSInteger)self.filteredSessions.count;
        return [NSString stringWithFormat:@"%ld session%@",
                (long)count, count == 1 ? @"" : @"i"];
    }
    return nil;
}

- (NSInteger)tableView:(UITableView*)tableView numberOfRowsInSection:(NSInteger)section {
    (void)tableView;
    if (section == 0) {
        NSInteger rows = 2;  // date row + version row
        if (self.showDatePicker) {
            rows += 2;  // inline picker + clear row
        }
        return rows;
    }
    return (NSInteger)self.filteredSessions.count;
}

- (CGFloat)tableView:(UITableView*)tableView heightForRowAtIndexPath:(NSIndexPath*)indexPath {
    (void)tableView;
    if (indexPath.section == 0 && self.showDatePicker && indexPath.row == 1) {
        return 320;
    }
    return UITableViewAutomaticDimension;
}

- (UITableViewCell*)tableView:(UITableView*)tableView
        cellForRowAtIndexPath:(NSIndexPath*)indexPath {
    if (indexPath.section == 1) {
        static NSString* sessionCellID = @"SessionCell";
        UITableViewCell* cell = [tableView dequeueReusableCellWithIdentifier:sessionCellID];
        if (!cell) {
            cell = [[UITableViewCell alloc] initWithStyle:UITableViewCellStyleSubtitle
                                          reuseIdentifier:sessionCellID];
            cell.accessoryType = UITableViewCellAccessoryDisclosureIndicator;
        }
        MOSAICLogSession* session = self.filteredSessions[indexPath.row];
        cell.textLabel.text = [self.shortFormatter stringFromDate:session.startedAt];
        NSString* outcome = session.outcome ?: (session.crashed ? @"Crash" : @"Completato");
        NSString* mosaic = session.mosaicVersion ?: @"?";
        cell.detailTextLabel.text =
            [NSString stringWithFormat:@"%@ · Mosaic %@", outcome, mosaic];
        cell.imageView.image = [UIImage systemImageNamed:
            session.crashed ? @"exclamationmark.triangle.fill" : @"doc.text.fill"];
        cell.imageView.tintColor = session.crashed ? UIColor.systemRedColor
                                                   : UIColor.secondaryLabelColor;
        return cell;
    }

    if (indexPath.section == 0 && self.showDatePicker && indexPath.row == 1) {
        static NSString* pickerCellID = @"PickerCell";
        UITableViewCell* cell = [tableView dequeueReusableCellWithIdentifier:pickerCellID];
        if (!cell) {
            cell = [[UITableViewCell alloc] initWithStyle:UITableViewCellStyleDefault
                                          reuseIdentifier:pickerCellID];
            cell.selectionStyle = UITableViewCellSelectionStyleNone;
            UIDatePicker* picker = [[UIDatePicker alloc] initWithFrame:CGRectZero];
            picker.translatesAutoresizingMaskIntoConstraints = NO;
            picker.datePickerMode = UIDatePickerModeDate;
            picker.preferredDatePickerStyle = UIDatePickerStyleInline;
            picker.tag = 77;
            [cell.contentView addSubview:picker];
            [NSLayoutConstraint activateConstraints:@[
                [picker.topAnchor constraintEqualToAnchor:cell.contentView.topAnchor constant:8],
                [picker.bottomAnchor constraintEqualToAnchor:cell.contentView.bottomAnchor constant:-8],
                [picker.leadingAnchor constraintEqualToAnchor:cell.contentView.leadingAnchor constant:8],
                [picker.trailingAnchor constraintEqualToAnchor:cell.contentView.trailingAnchor constant:-8],
            ]];
        }
        UIDatePicker* picker = [cell.contentView viewWithTag:77];
        picker.date = self.selectedDay ?: [NSDate date];
        [picker removeTarget:nil action:NULL forControlEvents:UIControlEventValueChanged];
        [picker addTarget:self action:@selector(dateChanged:)
        forControlEvents:UIControlEventValueChanged];
        return cell;
    }

    static NSString* filterCellID = @"FilterCell";
    UITableViewCell* cell = [tableView dequeueReusableCellWithIdentifier:filterCellID];
    if (!cell) {
        cell = [[UITableViewCell alloc] initWithStyle:UITableViewCellStyleValue1
                                      reuseIdentifier:filterCellID];
        cell.accessoryType = UITableViewCellAccessoryDisclosureIndicator;
        cell.selectionStyle = UITableViewCellSelectionStyleDefault;
    }
    NSInteger row = indexPath.row;
    if (self.showDatePicker) {
        row = (row == 0) ? 0 : row - 2;  // keep alignment: date, [picker, clear], version
    }
    if (row == 0) {
        cell.textLabel.text = @"Data";
        cell.detailTextLabel.text = self.selectedDay
            ? [self.dayFormatter stringFromDate:self.selectedDay]
            : @"Tutte";
        cell.imageView.image = [UIImage systemImageNamed:@"calendar"];
    } else {
        cell.textLabel.text = @"Versione Mosaic";
        cell.detailTextLabel.text = self.selectedMosaicVersion.length > 0
            ? self.selectedMosaicVersion : @"Tutte";
        cell.imageView.image = [UIImage systemImageNamed:@"cube"];
    }
    cell.textLabel.textColor = UIColor.labelColor;
    return cell;
}

- (void)tableView:(UITableView*)tableView didSelectRowAtIndexPath:(NSIndexPath*)indexPath {
    [tableView deselectRowAtIndexPath:indexPath animated:YES];
    if (indexPath.section == 1) {
        MOSAICLogSession* session = self.filteredSessions[indexPath.row];
        MosaicLogDetailController* detail =
            [[MosaicLogDetailController alloc] initWithSession:session];
        [self.navigationController pushViewController:detail animated:YES];
        return;
    }
    NSInteger row = indexPath.row;
    if (self.showDatePicker) {
        row = (row == 0) ? 0 : row - 2;
    }
    if (row == 0) {
        if (self.showDatePicker && indexPath.row == 2) {
            [self clearDateFilter];
        } else {
            [self toggleDatePicker];
        }
    } else {
        [self promptVersionFilter];
    }
}

@end

NS_ASSUME_NONNULL_END
