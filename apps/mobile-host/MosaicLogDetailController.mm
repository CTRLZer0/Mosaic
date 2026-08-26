#import "MosaicLogDetailController.h"

NS_ASSUME_NONNULL_BEGIN

@interface MosaicLogDetailController ()
@property(nonatomic, strong) MOSAICLogSession* session;
@property(nonatomic, strong) NSDateFormatter* formatter;
@property(nonatomic, copy) NSString* consoleText;
@end

@implementation MosaicLogDetailController

- (instancetype)initWithSession:(MOSAICLogSession*)session {
    self = [super initWithStyle:UITableViewStyleInsetGrouped];
    if (self) {
        _session = session;
        _formatter = [[NSDateFormatter alloc] init];
        _formatter.dateStyle = NSDateFormatterMediumStyle;
        _formatter.timeStyle = NSDateFormatterMediumStyle;
    }
    return self;
}

- (void)viewDidLoad {
    [super viewDidLoad];
    self.title = [NSString stringWithFormat:@"%@ — %@",
                  self.session.appName, self.session.logID];
    self.consoleText = [MOSAICLogManager.sharedManager contentsForSession:self.session];
    self.navigationItem.rightBarButtonItem = [[UIBarButtonItem alloc]
        initWithBarButtonSystemItem:UIBarButtonSystemItemAction
                             target:self
                             action:@selector(exportTapped)];
}

#pragma mark - Table view

- (NSInteger)numberOfSectionsInTableView:(UITableView*)tableView {
    (void)tableView;
    return 4;  // app, device, session, console
}

- (nullable NSString*)tableView:(UITableView*)tableView titleForHeaderInSection:(NSInteger)section {
    (void)tableView;
    switch (section) {
        case 0: return @"App";
        case 1: return @"Dispositivo";
        case 2: return @"Sessione";
        case 3: return @"Registrazione console";
    }
    return nil;
}

- (NSInteger)tableView:(UITableView*)tableView numberOfRowsInSection:(NSInteger)section {
    (void)tableView;
    switch (section) {
        case 0: return 4;
        case 1: return 3;
        case 2: return 4;
        case 3: return 1;
    }
    return 0;
}

- (UITableViewCell*)tableView:(UITableView*)tableView
        cellForRowAtIndexPath:(NSIndexPath*)indexPath {
    if (indexPath.section == 3) {
        static NSString* consoleCellID = @"ConsoleCell";
        UITableViewCell* cell = [tableView dequeueReusableCellWithIdentifier:consoleCellID];
        if (!cell) {
            cell = [[UITableViewCell alloc] initWithStyle:UITableViewCellStyleDefault
                                          reuseIdentifier:consoleCellID];
            cell.selectionStyle = UITableViewCellSelectionStyleNone;
            UITextView* textView = [[UITextView alloc] initWithFrame:CGRectZero];
            textView.translatesAutoresizingMaskIntoConstraints = NO;
            textView.editable = NO;
            textView.selectable = YES;
            textView.scrollEnabled = NO;
            textView.backgroundColor = UIColor.secondarySystemBackgroundColor;
            textView.textColor = UIColor.labelColor;
            textView.font = [UIFont monospacedSystemFontOfSize:12
                                                        weight:UIFontWeightRegular];
            textView.textContainerInset = UIEdgeInsetsMake(12, 12, 12, 12);
            textView.tag = 99;
            [cell.contentView addSubview:textView];
            [NSLayoutConstraint activateConstraints:@[
                [textView.topAnchor constraintEqualToAnchor:cell.contentView.topAnchor],
                [textView.bottomAnchor constraintEqualToAnchor:cell.contentView.bottomAnchor],
                [textView.leadingAnchor constraintEqualToAnchor:cell.contentView.leadingAnchor],
                [textView.trailingAnchor constraintEqualToAnchor:cell.contentView.trailingAnchor],
            ]];
        }
        UITextView* textView = [cell.contentView viewWithTag:99];
        textView.text = self.consoleText;
        return cell;
    }

    static NSString* valueCellID = @"ValueCell";
    UITableViewCell* cell = [tableView dequeueReusableCellWithIdentifier:valueCellID];
    if (!cell) {
        cell = [[UITableViewCell alloc] initWithStyle:UITableViewCellStyleValue1
                                      reuseIdentifier:valueCellID];
        cell.selectionStyle = UITableViewCellSelectionStyleNone;
    }
    NSString* title = @"";
    NSString* value = @"";
    switch (indexPath.section) {
        case 0:
            switch (indexPath.row) {
                case 0: title = @"Nome"; value = self.session.appName ?: @"—"; break;
                case 1: title = @"Versione"; value = self.session.appVersion ?: @"—"; break;
                case 2: title = @"Bundle ID"; value = self.session.bundleIdentifier ?: @"—"; break;
                case 3: title = @"Architettura"; value = self.session.architecture ?: @"—"; break;
            }
            break;
        case 1:
            switch (indexPath.row) {
                case 0: title = @"Modello"; value = self.session.deviceModel ?: @"—"; break;
                case 1: title = @"iOS"; value = self.session.systemVersion ?: @"—"; break;
                case 2: title = @"Versione Mosaic"; value = self.session.mosaicVersion ?: @"—"; break;
            }
            break;
        case 2:
            switch (indexPath.row) {
                case 0:
                    title = @"Avvio";
                    value = [self.formatter stringFromDate:self.session.startedAt];
                    break;
                case 1:
                    title = @"Fine";
                    value = self.session.endedAt
                        ? [self.formatter stringFromDate:self.session.endedAt]
                        : @"—";
                    break;
                case 2:
                    title = @"Esito";
                    value = self.session.outcome ?: @"—";
                    break;
                case 3:
                    title = @"Stato";
                    value = self.session.crashed ? @"Crash" : @"Completata";
                    cell.textLabel.textColor = self.session.crashed
                        ? UIColor.systemRedColor : UIColor.labelColor;
                    break;
            }
            break;
    }
    cell.textLabel.text = title;
    cell.detailTextLabel.text = value;
    cell.detailTextLabel.adjustsFontSizeToFitWidth = YES;
    cell.textLabel.textColor = UIColor.labelColor;
    return cell;
}

- (CGFloat)tableView:(UITableView*)tableView heightForRowAtIndexPath:(NSIndexPath*)indexPath {
    (void)tableView;
    if (indexPath.section != 3) {
        return UITableViewAutomaticDimension;
    }
    // Estimate the console height so the whole log is visible.
    UIFont* font = [UIFont monospacedSystemFontOfSize:12 weight:UIFontWeightRegular];
    NSDictionary* attributes = @{ NSFontAttributeName : font };
    CGFloat usableWidth = self.view.bounds.size.width - 32 - 24;
    CGRect bounds = [self.consoleText boundingRectWithSize:CGSizeMake(usableWidth, CGFLOAT_MAX)
                                                   options:NSStringDrawingUsesLineFragmentOrigin
                                                attributes:attributes
                                                   context:nil];
    return MAX(200, ceil(bounds.size.height) + 24);
}

#pragma mark - Export

- (void)exportTapped {
    NSURL* url = [MOSAICLogManager.sharedManager exportURLForSession:self.session];
    if (url == nil) {
        return;
    }
    UIActivityViewController* share =
        [[UIActivityViewController alloc] initWithActivityItems:@[ url ]
                                          applicationActivities:nil];
    share.popoverPresentationController.sourceView = self.view;
    share.popoverPresentationController.sourceRect = CGRectMake(
        self.view.bounds.size.width / 2, self.view.bounds.size.height / 2, 1, 1);
    [self presentViewController:share animated:YES completion:nil];
}

@end

NS_ASSUME_NONNULL_END
