/*
 * Mosaic — third-party software notices.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * The UI deliberately reads the bundled provenance matrix instead of keeping
 * a second hard-coded dependency list in presentation code.
 */
#import "MosaicLegalNoticesController.h"
#import "MosaicLocalization.h"
#import "MosaicVisualRole.h"

NS_ASSUME_NONNULL_BEGIN

@interface MosaicLegalNotice : NSObject
@property(nonatomic, copy) NSString* component;
@property(nonatomic, copy) NSString* origin;
@property(nonatomic, copy) NSString* licenseName;
@property(nonatomic, copy) NSString* integration;
@property(nonatomic, copy) NSString* status;
@property(nonatomic, copy, nullable) NSString* licenseFile;
@end

@implementation MosaicLegalNotice
@end

static NSString* MOSAICTrim(NSString* value) {
    return [value stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet];
}
static NSString* MOSAICPlainMarkdownCell(NSString* value) {
    NSString* plain = [MOSAICTrim(value) stringByReplacingOccurrencesOfString:@"`" withString:@""];
    return plain;
}

static NSString* _Nullable MOSAICLicenseFileFromCell(NSString* value) {
    NSRange prefix = [value rangeOfString:@"third_party/licenses/"];
    if (prefix.location == NSNotFound) return nil;
    NSUInteger start = NSMaxRange(prefix);
    NSCharacterSet* stop = [NSCharacterSet characterSetWithCharactersInString:@"`) "];
    NSRange tail = NSMakeRange(start, value.length - start);
    NSRange end = [value rangeOfCharacterFromSet:stop options:0 range:tail];
    NSUInteger length = end.location == NSNotFound ? value.length - start : end.location - start;
    return length > 0 ? [value substringWithRange:NSMakeRange(start, length)] : nil;
}

static NSString* MOSAICLicenseDisplayName(NSString* value) {
    NSRange details = [value rangeOfString:@" (see "];
    NSString* name = details.location == NSNotFound ? value : [value substringToIndex:details.location];
    return MOSAICPlainMarkdownCell(name);
}

@interface MosaicLegalNoticeDetailController : UIViewController
- (instancetype)initWithNotice:(MosaicLegalNotice*)notice;
@end
@interface MosaicLegalNoticeDetailController ()
@property(nonatomic, strong) MosaicLegalNotice* notice;
@end

@implementation MosaicLegalNoticeDetailController

- (instancetype)initWithNotice:(MosaicLegalNotice*)notice {
    self = [super initWithNibName:nil bundle:nil];
    if (self) _notice = notice;
    return self;
}

- (void)viewDidLoad {
    [super viewDidLoad];
    self.title = self.notice.component;
    self.view.backgroundColor = UIColor.systemBackgroundColor;
    self.view.mosaicVisualRole = MosaicVisualRoleSettingsDetail;
    if ([self.notice.origin hasPrefix:@"https://"] || [self.notice.origin hasPrefix:@"http://"]) {
        self.navigationItem.rightBarButtonItem = [[UIBarButtonItem alloc]
            initWithImage:[UIImage systemImageNamed:@"arrow.up.right.square"]
                    style:UIBarButtonItemStylePlain
                   target:self action:@selector(openOrigin)];
    }

    UITextView* textView = [[UITextView alloc] initWithFrame:CGRectZero];
    textView.translatesAutoresizingMaskIntoConstraints = NO;
    textView.editable = NO;
    textView.selectable = YES;
    textView.dataDetectorTypes = UIDataDetectorTypeLink;
    textView.font = [UIFont preferredFontForTextStyle:UIFontTextStyleBody];
    textView.adjustsFontForContentSizeCategory = YES;
    textView.backgroundColor = UIColor.clearColor;
    textView.mosaicVisualRole = MosaicVisualRoleEditorialText;
    textView.textContainerInset = UIEdgeInsetsMake(20, 18, 32, 18);
    [self.view addSubview:textView];
    [NSLayoutConstraint activateConstraints:@[
        [textView.leadingAnchor constraintEqualToAnchor:self.view.leadingAnchor],
        [textView.trailingAnchor constraintEqualToAnchor:self.view.trailingAnchor],
        [textView.topAnchor constraintEqualToAnchor:self.view.topAnchor],
        [textView.bottomAnchor constraintEqualToAnchor:self.view.bottomAnchor],
    ]];

    NSMutableString* body = [NSMutableString string];
    [body appendFormat:@"%@: %@\n", MOSAICL(@"settings.legal.license"), self.notice.licenseName];
    [body appendFormat:@"%@: %@\n", MOSAICL(@"settings.legal.origin"), self.notice.origin];
    [body appendFormat:@"%@: %@\n", MOSAICL(@"settings.legal.integration"), self.notice.integration];
    [body appendFormat:@"%@: %@\n", MOSAICL(@"settings.legal.status"), self.notice.status];
    NSString* licenseText = [self bundledLicenseText];
    if (licenseText.length > 0) {
        [body appendFormat:@"\n— %@ —\n\n%@", MOSAICL(@"settings.legal.license_text"), licenseText];
    } else {
        [body appendFormat:@"\n%@\n", MOSAICL(@"settings.legal.full_license_not_bundled")];
    }
    textView.text = body;
}
- (nullable NSString*)bundledLicenseText {
    if (self.notice.licenseFile.length == 0) return nil;
    NSURL* url = [NSBundle.mainBundle URLForResource:self.notice.licenseFile
                                        withExtension:nil
                                         subdirectory:@"Legal/licenses"];
    if (url == nil) return nil;
    return [NSString stringWithContentsOfURL:url encoding:NSUTF8StringEncoding error:nil];
}

- (void)openOrigin {
    NSURL* url = [NSURL URLWithString:self.notice.origin];
    if (url == nil) return;
    [UIApplication.sharedApplication openURL:url options:@{} completionHandler:nil];
}

@end

@interface MosaicLegalNoticesController ()
@property(nonatomic, copy) NSArray<MosaicLegalNotice*>* notices;
@property(nonatomic, copy, nullable) NSString* loadError;
@end

@implementation MosaicLegalNoticesController

- (void)viewDidLoad {
    [super viewDidLoad];
    self.title = MOSAICL(@"settings.legal.title");
    self.tableView.backgroundColor = UIColor.clearColor;
    self.view.mosaicVisualRole = MosaicVisualRoleSettingsDetail;
    self.tableView.separatorColor = [UIColor.separatorColor colorWithAlphaComponent:0.42];
    self.tableView.rowHeight = UITableViewAutomaticDimension;
    self.tableView.estimatedRowHeight = 64.0;
    [self loadBundledNotices];
}

- (void)loadBundledNotices {
    NSURL* url = [NSBundle.mainBundle URLForResource:@"LICENSING"
                                        withExtension:@"md"
                                         subdirectory:@"Legal"];
    if (url == nil) {
        self.loadError = MOSAICL(@"settings.legal.registry_not_found");
        self.notices = @[];
        return;
    }
    NSError* error = nil;
    NSString* markdown = [NSString stringWithContentsOfURL:url
                                                  encoding:NSUTF8StringEncoding
                                                     error:&error];
    if (markdown.length == 0) {
        self.loadError = error.localizedDescription ?: MOSAICL(@"settings.legal.registry_unreadable");
        self.notices = @[];
        return;
    }
    self.notices = [self parseLicensingMatrix:markdown];
}

- (NSArray<MosaicLegalNotice*>*)parseLicensingMatrix:(NSString*)markdown {
    NSMutableArray<MosaicLegalNotice*>* result = [NSMutableArray array];
    [markdown enumerateLinesUsingBlock:^(NSString* line, BOOL* stop) {
        (void)stop;
        NSString* trimmed = MOSAICTrim(line);
        if (![trimmed hasPrefix:@"|"]) return;
        NSArray<NSString*>* cells = [trimmed componentsSeparatedByString:@"|"];
        if (cells.count < 7) return;
        NSString* component = MOSAICPlainMarkdownCell(cells[1]);
        if ([component isEqualToString:@"Component"] || [component hasPrefix:@"---"]) return;

        MosaicLegalNotice* notice = [[MosaicLegalNotice alloc] init];
        notice.component = component;
        notice.origin = MOSAICPlainMarkdownCell(cells[2]);
        NSString* licenseCell = MOSAICTrim(cells[3]);
        notice.licenseName = MOSAICLicenseDisplayName(licenseCell);
        notice.licenseFile = MOSAICLicenseFileFromCell(licenseCell);
        notice.integration = MOSAICPlainMarkdownCell(cells[4]);
        notice.status = MOSAICPlainMarkdownCell(cells[5]);
        [result addObject:notice];
    }];
    return result;
}

- (NSInteger)numberOfSectionsInTableView:(UITableView*)tableView {
    (void)tableView;
    return 1;
}

- (NSInteger)tableView:(UITableView*)tableView numberOfRowsInSection:(NSInteger)section {
    (void)tableView;
    (void)section;
    return self.loadError != nil ? 1 : (NSInteger)self.notices.count;
}

- (nullable NSString*)tableView:(UITableView*)tableView titleForHeaderInSection:(NSInteger)section {
    (void)tableView;
    (void)section;
    return MOSAICL(@"settings.legal.section_header");
}

- (nullable NSString*)tableView:(UITableView*)tableView titleForFooterInSection:(NSInteger)section {
    (void)tableView;
    (void)section;
    return MOSAICL(@"settings.legal.section_footer");
}

- (UITableViewCell*)tableView:(UITableView*)tableView
        cellForRowAtIndexPath:(NSIndexPath*)indexPath {
    UITableViewCell* cell = [tableView dequeueReusableCellWithIdentifier:@"LegalNotice"];
    if (cell == nil) {
        cell = [[UITableViewCell alloc] initWithStyle:UITableViewCellStyleSubtitle
                                      reuseIdentifier:@"LegalNotice"];
        cell.detailTextLabel.numberOfLines = 2;
        cell.textLabel.font = [UIFont systemFontOfSize:14.5 weight:UIFontWeightMedium];
        cell.detailTextLabel.font = [UIFont systemFontOfSize:12.0 weight:UIFontWeightRegular];
        cell.detailTextLabel.textColor = UIColor.secondaryLabelColor;
    }
    cell.mosaicVisualRole = MosaicVisualRoleSettingsRow;
    if (self.loadError != nil) {
        cell.textLabel.text = MOSAICL(@"settings.legal.unable_to_load");
        cell.detailTextLabel.text = self.loadError;
        cell.selectionStyle = UITableViewCellSelectionStyleNone;
        cell.accessoryType = UITableViewCellAccessoryNone;
        return cell;
    }

    MosaicLegalNotice* notice = self.notices[indexPath.row];
    cell.textLabel.text = notice.component;
    cell.detailTextLabel.text = [NSString stringWithFormat:@"%@ · %@",
                                 notice.licenseName, notice.origin];
    cell.selectionStyle = UITableViewCellSelectionStyleDefault;
    cell.accessoryType = UITableViewCellAccessoryDisclosureIndicator;
    return cell;
}

- (void)tableView:(UITableView*)tableView didSelectRowAtIndexPath:(NSIndexPath*)indexPath {
    [tableView deselectRowAtIndexPath:indexPath animated:YES];
    if (self.loadError != nil || indexPath.row >= self.notices.count) return;
    MosaicLegalNoticeDetailController* detail =
        [[MosaicLegalNoticeDetailController alloc] initWithNotice:self.notices[indexPath.row]];
    [self.navigationController pushViewController:detail animated:YES];
}

@end

NS_ASSUME_NONNULL_END
