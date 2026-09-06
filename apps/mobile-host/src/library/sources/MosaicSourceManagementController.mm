/*
 * Mosaic — catalog source management implementation.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: Shared source list, source editor, scheduling controls and health feedback.
 * Changelog:
 * - 2026-08-29: harden the source editor layout for compact and split-view widths.
 * - 2026-08-29: replace alert-driven source editing with a reusable grouped management UI.
 */
#import "MosaicSourceManagementController.h"

#import "MosaicRuntimeUpdateService.h"
#import "MosaicLocalization.h"

NS_ASSUME_NONNULL_BEGIN

static NSString* MOSAICSourceIntervalText(NSTimeInterval interval) {
    NSInteger hours = MAX(1, (NSInteger)llround(interval / 3600.0));
    if (hours >= 168) return MOSAICL(@"library.sources.interval.weekly");
    if (hours >= 24 && hours % 24 == 0) {
        NSInteger days = hours / 24;
        return days == 1 ? MOSAICL(@"library.sources.interval.daily") : MOSAICLF(@"library.sources.interval.every_days", (long)days);
    }
    return hours == 1 ? MOSAICL(@"library.sources.interval.hourly") : MOSAICLF(@"library.sources.interval.every_hours", (long)hours);
}

static NSString* MOSAICSourceLastCheckText(MOSAICRuntimeSource* source) {
    if (source.lastCheckedAt == nil) return MOSAICL(@"library.sources.interval.never_checked");
    NSDateFormatter* formatter = [[NSDateFormatter alloc] init];
    formatter.dateStyle = NSDateFormatterShortStyle;
    formatter.timeStyle = NSDateFormatterShortStyle;
    return MOSAICLF(@"library.sources.last_checked_format", [formatter stringFromDate:source.lastCheckedAt]);
}

@interface MosaicSourceToggle : UISwitch
@property(nonatomic, copy) NSString* sourceIdentifier;
@end
@implementation MosaicSourceToggle
@end

@interface MosaicSourceCell : UITableViewCell
@property(nonatomic, strong) UIView* iconBackground;
@property(nonatomic, strong) UIImageView* sourceIcon;
@property(nonatomic, strong) UILabel* nameLabel;
@property(nonatomic, strong) UILabel* badgeLabel;
@property(nonatomic, strong) UILabel* urlLabel;
@property(nonatomic, strong) UILabel* stateLabel;
@property(nonatomic, strong) MosaicSourceToggle* toggle;
- (void)configureWithSource:(MOSAICRuntimeSource*)source;
@end

@implementation MosaicSourceCell

- (instancetype)initWithStyle:(UITableViewCellStyle)style reuseIdentifier:(NSString* _Nullable)reuseIdentifier {
    self = [super initWithStyle:style reuseIdentifier:reuseIdentifier];
    if (!self) return nil;

    self.backgroundColor = UIColor.secondarySystemGroupedBackgroundColor;

    self.iconBackground = [[UIView alloc] init];
    self.iconBackground.translatesAutoresizingMaskIntoConstraints = NO;
    self.iconBackground.layer.cornerRadius = 12.0;
    self.iconBackground.layer.cornerCurve = kCACornerCurveContinuous;
    [self.contentView addSubview:self.iconBackground];

    self.sourceIcon = [[UIImageView alloc] initWithImage:[UIImage systemImageNamed:@"network"]];
    self.sourceIcon.translatesAutoresizingMaskIntoConstraints = NO;
    self.sourceIcon.contentMode = UIViewContentModeScaleAspectFit;
    [self.iconBackground addSubview:self.sourceIcon];

    self.nameLabel = [[UILabel alloc] init];
    self.nameLabel.font = [UIFont preferredFontForTextStyle:UIFontTextStyleHeadline];
    self.nameLabel.adjustsFontForContentSizeCategory = YES;
    self.nameLabel.numberOfLines = 1;

    self.badgeLabel = [[UILabel alloc] init];
    self.badgeLabel.font = [UIFont systemFontOfSize:10.0 weight:UIFontWeightSemibold];
    self.badgeLabel.textAlignment = NSTextAlignmentCenter;
    self.badgeLabel.layer.cornerRadius = 8.0;
    self.badgeLabel.layer.cornerCurve = kCACornerCurveContinuous;
    self.badgeLabel.layer.masksToBounds = YES;
    self.badgeLabel.hidden = YES;
    [self.badgeLabel.heightAnchor constraintEqualToConstant:16.0].active = YES;
    [self.badgeLabel.widthAnchor constraintGreaterThanOrEqualToConstant:58.0].active = YES;

    UIStackView* titleRow = [[UIStackView alloc] initWithArrangedSubviews:@[ self.nameLabel, self.badgeLabel ]];
    titleRow.axis = UILayoutConstraintAxisHorizontal;
    titleRow.spacing = 7.0;
    titleRow.alignment = UIStackViewAlignmentCenter;

    self.urlLabel = [[UILabel alloc] init];
    self.urlLabel.font = [UIFont monospacedSystemFontOfSize:12.0 weight:UIFontWeightRegular];
    self.urlLabel.textColor = UIColor.secondaryLabelColor;
    self.urlLabel.lineBreakMode = NSLineBreakByTruncatingMiddle;
    self.urlLabel.numberOfLines = 1;

    self.stateLabel = [[UILabel alloc] init];
    self.stateLabel.font = [UIFont preferredFontForTextStyle:UIFontTextStyleCaption1];
    self.stateLabel.adjustsFontForContentSizeCategory = YES;
    self.stateLabel.textColor = UIColor.tertiaryLabelColor;
    self.stateLabel.numberOfLines = 2;

    UIStackView* labels = [[UIStackView alloc] initWithArrangedSubviews:@[ titleRow, self.urlLabel, self.stateLabel ]];
    labels.translatesAutoresizingMaskIntoConstraints = NO;
    labels.axis = UILayoutConstraintAxisVertical;
    labels.spacing = 3.0;
    [self.contentView addSubview:labels];

    self.toggle = [[MosaicSourceToggle alloc] init];
    self.toggle.translatesAutoresizingMaskIntoConstraints = NO;
    [self.contentView addSubview:self.toggle];

    [NSLayoutConstraint activateConstraints:@[
        [self.iconBackground.leadingAnchor constraintEqualToAnchor:self.contentView.layoutMarginsGuide.leadingAnchor],
        [self.iconBackground.topAnchor constraintEqualToAnchor:self.contentView.topAnchor constant:15.0],
        [self.iconBackground.widthAnchor constraintEqualToConstant:42.0],
        [self.iconBackground.heightAnchor constraintEqualToConstant:42.0],
        [self.sourceIcon.centerXAnchor constraintEqualToAnchor:self.iconBackground.centerXAnchor],
        [self.sourceIcon.centerYAnchor constraintEqualToAnchor:self.iconBackground.centerYAnchor],
        [self.sourceIcon.widthAnchor constraintEqualToConstant:20.0],
        [self.sourceIcon.heightAnchor constraintEqualToConstant:20.0],
        [labels.leadingAnchor constraintEqualToAnchor:self.iconBackground.trailingAnchor constant:12.0],
        [labels.topAnchor constraintEqualToAnchor:self.contentView.topAnchor constant:13.0],
        [labels.bottomAnchor constraintEqualToAnchor:self.contentView.bottomAnchor constant:-13.0],
        [labels.trailingAnchor constraintLessThanOrEqualToAnchor:self.toggle.leadingAnchor constant:-12.0],
        [self.toggle.trailingAnchor constraintEqualToAnchor:self.contentView.layoutMarginsGuide.trailingAnchor],
        [self.toggle.centerYAnchor constraintEqualToAnchor:self.contentView.centerYAnchor],
        [self.contentView.heightAnchor constraintGreaterThanOrEqualToConstant:82.0],
    ]];
    return self;
}

- (void)prepareForReuse {
    [super prepareForReuse];
    [self.toggle removeTarget:nil action:NULL forControlEvents:UIControlEventAllEvents];
    self.toggle.sourceIdentifier = @"";
}

- (void)configureWithSource:(MOSAICRuntimeSource*)source {
    self.nameLabel.text = source.displayName;
    self.urlLabel.text = source.catalogURL.absoluteString;
    self.toggle.sourceIdentifier = source.identifier;
    self.toggle.on = source.isEnabled;
    self.toggle.hidden = source.isBuiltIn;

    UIColor* accent = source.lastError.length > 0 ? UIColor.systemOrangeColor : UIColor.systemBlueColor;
    self.iconBackground.backgroundColor = [accent colorWithAlphaComponent:0.12];
    self.sourceIcon.tintColor = accent;
    self.sourceIcon.image = [UIImage systemImageNamed:source.isBuiltIn ? @"checkmark.seal.fill" : @"network"];

    if (source.isBuiltIn) {
        self.badgeLabel.hidden = NO;
        self.badgeLabel.text = MOSAICL(@"library.sources.official");
        self.badgeLabel.textColor = UIColor.systemBlueColor;
        self.badgeLabel.backgroundColor = [UIColor.systemBlueColor colorWithAlphaComponent:0.12];
    } else if (!source.isEnabled) {
        self.badgeLabel.hidden = NO;
        self.badgeLabel.text = MOSAICL(@"library.sources.disable");
        self.badgeLabel.textColor = UIColor.secondaryLabelColor;
        self.badgeLabel.backgroundColor = [UIColor.secondaryLabelColor colorWithAlphaComponent:0.10];
    } else {
        self.badgeLabel.hidden = YES;
    }

    NSString* timing = [NSString stringWithFormat:@"%@  •  %@",
                        MOSAICSourceIntervalText(source.checkInterval), MOSAICSourceLastCheckText(source)];
    if (source.lastError.length > 0) {
        self.stateLabel.textColor = UIColor.systemOrangeColor;
        self.stateLabel.text = [NSString stringWithFormat:@"%@\n%@", timing, source.lastError];
    } else {
        self.stateLabel.textColor = UIColor.tertiaryLabelColor;
        self.stateLabel.text = timing;
    }
}

@end

#pragma mark - Add source sheet

@interface MosaicAddSourceController : UIViewController <UITextFieldDelegate>
@property(nonatomic, strong) UITextField* nameField;
@property(nonatomic, strong) UITextField* urlField;
@property(nonatomic, strong) UILabel* validationLabel;
@property(nonatomic, strong) UIButton* addButton;
@property(nonatomic, strong) UIActivityIndicatorView* spinner;
@property(nonatomic, copy, nullable) void (^completionHandler)(MOSAICRuntimeSource* source);
@end

@implementation MosaicAddSourceController

- (void)viewDidLoad {
    [super viewDidLoad];
    self.title = MOSAICL(@"library.sources.new_source");
    self.view.backgroundColor = UIColor.systemGroupedBackgroundColor;
    self.navigationItem.leftBarButtonItem = [[UIBarButtonItem alloc]
        initWithBarButtonSystemItem:UIBarButtonSystemItemCancel target:self action:@selector(cancel)];

    UIScrollView* scroll = [[UIScrollView alloc] init];
    scroll.translatesAutoresizingMaskIntoConstraints = NO;
    scroll.alwaysBounceVertical = YES;
    scroll.keyboardDismissMode = UIScrollViewKeyboardDismissModeInteractive;
    [self.view addSubview:scroll];

    UIView* heroRow = [[UIView alloc] init];
    [heroRow.heightAnchor constraintEqualToConstant:68.0].active = YES;

    UIView* iconShell = [[UIView alloc] init];
    iconShell.translatesAutoresizingMaskIntoConstraints = NO;
    iconShell.backgroundColor = [UIColor.systemBlueColor colorWithAlphaComponent:0.12];
    iconShell.layer.cornerRadius = 18.0;
    iconShell.layer.cornerCurve = kCACornerCurveContinuous;
    [heroRow addSubview:iconShell];

    UIImageView* icon = [[UIImageView alloc] initWithImage:[UIImage systemImageNamed:@"link.badge.plus"]];
    icon.translatesAutoresizingMaskIntoConstraints = NO;
    icon.contentMode = UIViewContentModeScaleAspectFit;
    icon.tintColor = UIColor.systemBlueColor;
    [iconShell addSubview:icon];

    [NSLayoutConstraint activateConstraints:@[
        [iconShell.leadingAnchor constraintEqualToAnchor:heroRow.leadingAnchor],
        [iconShell.topAnchor constraintEqualToAnchor:heroRow.topAnchor],
        [iconShell.widthAnchor constraintEqualToConstant:68.0],
        [iconShell.heightAnchor constraintEqualToConstant:68.0],
        [icon.centerXAnchor constraintEqualToAnchor:iconShell.centerXAnchor],
        [icon.centerYAnchor constraintEqualToAnchor:iconShell.centerYAnchor],
        [icon.widthAnchor constraintEqualToConstant:42.0],
        [icon.heightAnchor constraintEqualToConstant:42.0],
    ]];

    UILabel* title = [[UILabel alloc] init];
    title.text = MOSAICL(@"library.sources.add_a_catalog");
    title.font = [UIFont systemFontOfSize:17.0 weight:UIFontWeightSemibold];
    title.adjustsFontForContentSizeCategory = YES;

    UILabel* detail = [[UILabel alloc] init];
    detail.text = MOSAICL(@"library.sources.connect_a_compatible_mosaic_source_the_catalog");
    detail.font = [UIFont systemFontOfSize:12.5 weight:UIFontWeightRegular];
    detail.textColor = UIColor.secondaryLabelColor;
    detail.numberOfLines = 0;
    detail.adjustsFontForContentSizeCategory = YES;

    self.nameField = [[UITextField alloc] init];
    self.nameField.placeholder = MOSAICL(@"library.sources.source_name");
    self.nameField.autocapitalizationType = UITextAutocapitalizationTypeWords;
    self.nameField.returnKeyType = UIReturnKeyNext;
    self.nameField.delegate = self;
    [self.nameField.heightAnchor constraintEqualToConstant:52.0].active = YES;
    [self.nameField addTarget:self action:@selector(fieldsChanged) forControlEvents:UIControlEventEditingChanged];

    self.urlField = [[UITextField alloc] init];
    self.urlField.placeholder = @"https://example.com/catalog.txt";
    self.urlField.keyboardType = UIKeyboardTypeURL;
    self.urlField.textContentType = UITextContentTypeURL;
    self.urlField.autocapitalizationType = UITextAutocapitalizationTypeNone;
    self.urlField.autocorrectionType = UITextAutocorrectionTypeNo;
    self.urlField.returnKeyType = UIReturnKeyDone;
    self.urlField.delegate = self;
    [self.urlField.heightAnchor constraintEqualToConstant:52.0].active = YES;
    [self.urlField addTarget:self action:@selector(fieldsChanged) forControlEvents:UIControlEventEditingChanged];

    UIView* separator = [[UIView alloc] init];
    separator.backgroundColor = UIColor.separatorColor;
    [separator.heightAnchor constraintEqualToConstant:1.0 / UIScreen.mainScreen.scale].active = YES;

    UIStackView* fields = [[UIStackView alloc] initWithArrangedSubviews:@[ self.nameField, separator, self.urlField ]];
    fields.axis = UILayoutConstraintAxisVertical;
    fields.spacing = 0.0;
    fields.layoutMarginsRelativeArrangement = YES;
    fields.layoutMargins = UIEdgeInsetsMake(0, 16.0, 0, 16.0);
    fields.backgroundColor = UIColor.secondarySystemGroupedBackgroundColor;
    fields.layer.cornerRadius = 16.0;
    fields.layer.cornerCurve = kCACornerCurveContinuous;

    UILabel* security = [[UILabel alloc] init];
    security.font = [UIFont preferredFontForTextStyle:UIFontTextStyleFootnote];
    security.textColor = UIColor.secondaryLabelColor;
    security.numberOfLines = 0;
    security.text = MOSAICL(@"library.sources.the_official_source_keeps_priority_over_its_pa");

    self.validationLabel = [[UILabel alloc] init];
    self.validationLabel.font = [UIFont preferredFontForTextStyle:UIFontTextStyleFootnote];
    self.validationLabel.textColor = UIColor.systemRedColor;
    self.validationLabel.numberOfLines = 0;
    self.validationLabel.hidden = YES;

    self.addButton = [UIButton buttonWithType:UIButtonTypeSystem];
    UIButtonConfiguration* addConfiguration = [UIButtonConfiguration filledButtonConfiguration];
    addConfiguration.title = MOSAICL(@"library.sources.add_source");
    addConfiguration.image = [UIImage systemImageNamed:@"plus"];
    addConfiguration.imagePadding = 8.0;
    addConfiguration.cornerStyle = UIButtonConfigurationCornerStyleLarge;
    self.addButton.configuration = addConfiguration;
    [self.addButton.heightAnchor constraintGreaterThanOrEqualToConstant:50.0].active = YES;
    [self.addButton addTarget:self action:@selector(addSource) forControlEvents:UIControlEventTouchUpInside];

    self.spinner = [[UIActivityIndicatorView alloc] initWithActivityIndicatorStyle:UIActivityIndicatorViewStyleMedium];

    UIStackView* content = [[UIStackView alloc] initWithArrangedSubviews:@[
        heroRow, title, detail, fields, security, self.validationLabel, self.addButton, self.spinner
    ]];
    content.translatesAutoresizingMaskIntoConstraints = NO;
    content.axis = UILayoutConstraintAxisVertical;
    content.spacing = 14.0;
    content.alignment = UIStackViewAlignmentFill;
    [content setCustomSpacing:20.0 afterView:detail];
    [content setCustomSpacing:20.0 afterView:security];
    [scroll addSubview:content];

    [NSLayoutConstraint activateConstraints:@[
        [scroll.leadingAnchor constraintEqualToAnchor:self.view.leadingAnchor],
        [scroll.trailingAnchor constraintEqualToAnchor:self.view.trailingAnchor],
        [scroll.topAnchor constraintEqualToAnchor:self.view.safeAreaLayoutGuide.topAnchor],
        [scroll.bottomAnchor constraintEqualToAnchor:self.view.bottomAnchor],
        [content.leadingAnchor constraintEqualToAnchor:scroll.contentLayoutGuide.leadingAnchor constant:24.0],
        [content.trailingAnchor constraintEqualToAnchor:scroll.contentLayoutGuide.trailingAnchor constant:-24.0],
        [content.topAnchor constraintEqualToAnchor:scroll.contentLayoutGuide.topAnchor constant:24.0],
        [content.bottomAnchor constraintEqualToAnchor:scroll.contentLayoutGuide.bottomAnchor constant:-28.0],
        [content.widthAnchor constraintEqualToAnchor:scroll.frameLayoutGuide.widthAnchor constant:-48.0],
    ]];

    [self fieldsChanged];
}

- (void)viewDidAppear:(BOOL)animated {
    [super viewDidAppear:animated];
    [self.nameField becomeFirstResponder];
}

- (void)cancel {
    [self dismissViewControllerAnimated:YES completion:nil];
}

- (NSString*)trimmedText:(UITextField*)field {
    return [field.text stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet] ?: @"";
}

- (BOOL)hasValidHTTPSURL {
    NSURLComponents* components = [NSURLComponents componentsWithString:[self trimmedText:self.urlField]];
    return [components.scheme.lowercaseString isEqualToString:@"https"] && components.host.length > 0;
}

- (void)fieldsChanged {
    BOOL valid = [self trimmedText:self.nameField].length > 0 && [self hasValidHTTPSURL];
    self.addButton.enabled = valid;
    if (!self.validationLabel.hidden && valid) self.validationLabel.hidden = YES;
}

- (BOOL)textFieldShouldReturn:(UITextField*)textField {
    if (textField == self.nameField) [self.urlField becomeFirstResponder];
    else [self addSource];
    return NO;
}

- (void)setBusy:(BOOL)busy {
    self.nameField.enabled = !busy;
    self.urlField.enabled = !busy;
    self.addButton.enabled = !busy && [self trimmedText:self.nameField].length > 0 && [self hasValidHTTPSURL];
    self.navigationItem.leftBarButtonItem.enabled = !busy;
    if (busy) [self.spinner startAnimating]; else [self.spinner stopAnimating];
}

- (void)addSource {
    if (!self.addButton.enabled) {
        self.validationLabel.text = MOSAICL(@"library.sources.enter_a_name_and_a_valid_https_url");
        self.validationLabel.hidden = NO;
        return;
    }

    [self.view endEditing:YES];
    [self setBusy:YES];
    self.validationLabel.hidden = YES;
    NSError* error = nil;
    MOSAICRuntimeSource* source = [MosaicRuntimeUpdateService.sharedService
        addSourceWithName:[self trimmedText:self.nameField]
                catalogURL:[NSURL URLWithString:[self trimmedText:self.urlField]]
             checkInterval:6.0 * 3600.0
                     error:&error];
    [self setBusy:NO];
    if (source == nil) {
        self.validationLabel.text = error.localizedDescription ?: MOSAICL(@"library.sources.unable_to_add_source");
        self.validationLabel.hidden = NO;
        return;
    }

    void (^completion)(MOSAICRuntimeSource*) = self.completionHandler;
    [self dismissViewControllerAnimated:YES completion:^{
        if (completion != nil) completion(source);
    }];
}

@end

#pragma mark - Source manager

@interface MosaicSourceManagementController ()
@property(nonatomic, assign) BOOL onboardingMode;
@property(nonatomic, assign) BOOL checking;
@end

@implementation MosaicSourceManagementController

- (instancetype)initWithOnboardingMode:(BOOL)onboardingMode {
    self = [super initWithStyle:UITableViewStyleInsetGrouped];
    if (self) _onboardingMode = onboardingMode;
    return self;
}

- (void)viewDidLoad {
    [super viewDidLoad];
    self.title = MOSAICL(@"library.sources.sources");
    self.tableView.backgroundColor = UIColor.systemGroupedBackgroundColor;
    self.tableView.rowHeight = UITableViewAutomaticDimension;
    self.tableView.estimatedRowHeight = 86.0;
    [self.tableView registerClass:MosaicSourceCell.class forCellReuseIdentifier:@"SourceCell"];
    [self buildHeader];

    if (self.onboardingMode) {
        self.navigationItem.rightBarButtonItem = [[UIBarButtonItem alloc]
            initWithBarButtonSystemItem:UIBarButtonSystemItemDone target:self action:@selector(done)];
    }
}

- (void)viewWillAppear:(BOOL)animated {
    [super viewWillAppear:animated];
    [self.tableView reloadData];
}

- (void)buildHeader {
    UIView* header = [[UIView alloc] initWithFrame:CGRectMake(0, 0, 1, 150.0)];
    header.autoresizingMask = UIViewAutoresizingFlexibleWidth;

    UIImage* headerImage = [UIImage systemImageNamed:@"network.badge.shield.half.filled"];
    if (headerImage == nil) headerImage = [UIImage systemImageNamed:@"network"];
    UIImageView* icon = [[UIImageView alloc] initWithImage:headerImage];
    icon.translatesAutoresizingMaskIntoConstraints = NO;
    icon.tintColor = UIColor.systemBlueColor;
    icon.contentMode = UIViewContentModeScaleAspectFit;

    UIView* iconShell = [[UIView alloc] init];
    iconShell.translatesAutoresizingMaskIntoConstraints = NO;
    iconShell.backgroundColor = [UIColor.systemBlueColor colorWithAlphaComponent:0.12];
    iconShell.layer.cornerRadius = 16.0;
    iconShell.layer.cornerCurve = kCACornerCurveContinuous;
    [iconShell addSubview:icon];

    UILabel* title = [[UILabel alloc] init];
    title.translatesAutoresizingMaskIntoConstraints = NO;
    title.text = MOSAICL(@"library.sources.runtime_and_tool_catalogs");
    title.font = [UIFont systemFontOfSize:18.0 weight:UIFontWeightSemibold];
    title.adjustsFontForContentSizeCategory = YES;

    UILabel* detail = [[UILabel alloc] init];
    detail.translatesAutoresizingMaskIntoConstraints = NO;
    detail.text = self.onboardingMode
        ? @"Mosaic userà queste sorgenti per proporti i componenti disponibili nel prossimo passaggio. Puoi iniziare solo con quella ufficiale o aggiungerne altre adesso."
        : @"Gestisci da un unico posto i cataloghi usati per runtime, compilatori, SDK e utility.";
    detail.font = [UIFont preferredFontForTextStyle:UIFontTextStyleSubheadline];
    detail.textColor = UIColor.secondaryLabelColor;
    detail.numberOfLines = 0;
    detail.adjustsFontForContentSizeCategory = YES;

    [header addSubview:iconShell];
    [header addSubview:title];
    [header addSubview:detail];
    [NSLayoutConstraint activateConstraints:@[
        [iconShell.leadingAnchor constraintEqualToAnchor:header.leadingAnchor constant:20.0],
        [iconShell.topAnchor constraintEqualToAnchor:header.topAnchor constant:18.0],
        [iconShell.widthAnchor constraintEqualToConstant:52.0],
        [iconShell.heightAnchor constraintEqualToConstant:52.0],
        [icon.centerXAnchor constraintEqualToAnchor:iconShell.centerXAnchor],
        [icon.centerYAnchor constraintEqualToAnchor:iconShell.centerYAnchor],
        [icon.widthAnchor constraintEqualToConstant:25.0],
        [icon.heightAnchor constraintEqualToConstant:25.0],
        [title.leadingAnchor constraintEqualToAnchor:iconShell.trailingAnchor constant:14.0],
        [title.trailingAnchor constraintEqualToAnchor:header.trailingAnchor constant:-20.0],
        [title.topAnchor constraintEqualToAnchor:iconShell.topAnchor constant:2.0],
        [detail.leadingAnchor constraintEqualToAnchor:title.leadingAnchor],
        [detail.trailingAnchor constraintEqualToAnchor:title.trailingAnchor],
        [detail.topAnchor constraintEqualToAnchor:title.bottomAnchor constant:5.0],
    ]];
    self.tableView.tableHeaderView = header;
}

- (NSArray<MOSAICRuntimeSource*>*)sources {
    return MosaicRuntimeUpdateService.sharedService.sources;
}

- (nullable MOSAICRuntimeSource*)sourceWithIdentifier:(NSString*)identifier {
    for (MOSAICRuntimeSource* source in self.sources) {
        if ([source.identifier isEqualToString:identifier]) return source;
    }
    return nil;
}

- (NSInteger)numberOfSectionsInTableView:(UITableView*)tableView {
    (void)tableView;
    return 2;
}

- (NSInteger)tableView:(UITableView*)tableView numberOfRowsInSection:(NSInteger)section {
    (void)tableView;
    return section == 0 ? (NSInteger)self.sources.count : 2;
}

- (nullable NSString*)tableView:(UITableView*)tableView titleForHeaderInSection:(NSInteger)section {
    (void)tableView;
    return section == 0 ? MOSAICL(@"library.sources.configured_sources") : MOSAICL(@"files.browser.actions");
}

- (nullable NSString*)tableView:(UITableView*)tableView titleForFooterInSection:(NSInteger)section {
    (void)tableView;
    if (section == 0) {
        return MOSAICL(@"library.sources.footer");
    }
    return self.checking ? MOSAICL(@"library.sources.checking_catalogs") : MOSAICL(@"library.sources.manual_check_note");
}

- (UITableViewCell*)tableView:(UITableView*)tableView cellForRowAtIndexPath:(NSIndexPath*)indexPath {
    if (indexPath.section == 0) {
        MosaicSourceCell* cell = [tableView dequeueReusableCellWithIdentifier:@"SourceCell" forIndexPath:indexPath];
        MOSAICRuntimeSource* source = self.sources[(NSUInteger)indexPath.row];
        [cell configureWithSource:source];
        [cell.toggle addTarget:self action:@selector(sourceToggleChanged:) forControlEvents:UIControlEventValueChanged];
        return cell;
    }

    static NSString* const actionIdentifier = @"SourceActionCell";
    UITableViewCell* cell = [tableView dequeueReusableCellWithIdentifier:actionIdentifier];
    if (cell == nil) cell = [[UITableViewCell alloc] initWithStyle:UITableViewCellStyleSubtitle reuseIdentifier:actionIdentifier];
    cell.textLabel.font = [UIFont preferredFontForTextStyle:UIFontTextStyleBody];
    cell.detailTextLabel.font = [UIFont preferredFontForTextStyle:UIFontTextStyleCaption1];
    cell.detailTextLabel.textColor = UIColor.secondaryLabelColor;
    cell.accessoryView = nil;
    cell.accessoryType = UITableViewCellAccessoryNone;

    if (indexPath.row == 0) {
        cell.imageView.image = [UIImage systemImageNamed:@"plus.circle.fill"];
        cell.imageView.tintColor = UIColor.systemBlueColor;
        cell.textLabel.text = MOSAICL(@"library.sources.add_source");
        cell.textLabel.textColor = UIColor.systemBlueColor;
        cell.detailTextLabel.text = MOSAICL(@"library.sources.connect_a_mosaic_compatible_https_catalog");
        cell.accessoryType = UITableViewCellAccessoryDisclosureIndicator;
    } else {
        cell.imageView.image = [UIImage systemImageNamed:@"arrow.clockwise.circle.fill"];
        cell.imageView.tintColor = UIColor.systemBlueColor;
        cell.textLabel.text = MOSAICL(@"library.sources.check_all_sources");
        cell.textLabel.textColor = self.checking ? UIColor.secondaryLabelColor : UIColor.labelColor;
        cell.detailTextLabel.text = MOSAICL(@"library.sources.refresh_catalog_availability_versions_and_stat");
        if (self.checking) {
            UIActivityIndicatorView* spinner = [[UIActivityIndicatorView alloc] initWithActivityIndicatorStyle:UIActivityIndicatorViewStyleMedium];
            [spinner startAnimating];
            cell.accessoryView = spinner;
        }
    }
    return cell;
}

- (void)tableView:(UITableView*)tableView didSelectRowAtIndexPath:(NSIndexPath*)indexPath {
    [tableView deselectRowAtIndexPath:indexPath animated:YES];
    if (indexPath.section == 0) {
        [self presentFrequencyForSource:self.sources[(NSUInteger)indexPath.row]
                            sourceView:[tableView cellForRowAtIndexPath:indexPath]];
    } else if (indexPath.row == 0) {
        [self presentAddSource];
    } else {
        [self checkAllSources];
    }
}

- (UISwipeActionsConfiguration* _Nullable)tableView:(UITableView*)tableView
 trailingSwipeActionsConfigurationForRowAtIndexPath:(NSIndexPath*)indexPath {
    (void)tableView;
    if (indexPath.section != 0) return nil;
    MOSAICRuntimeSource* source = self.sources[(NSUInteger)indexPath.row];
    if (source.isBuiltIn) return nil;

    __weak __typeof__(self) weakSelf = self;
    UIContextualAction* remove = [UIContextualAction contextualActionWithStyle:UIContextualActionStyleDestructive
        title:MOSAICL(@"library.sources.remove") handler:^(UIContextualAction* action, UIView* sourceView, void (^completionHandler)(BOOL)) {
        (void)action;
        (void)sourceView;
        __typeof__(self) self = weakSelf;
        if (self == nil) {
            completionHandler(NO);
            return;
        }
        [self confirmRemovalOfSource:source completion:completionHandler];
    }];
    remove.image = [UIImage systemImageNamed:@"trash"];
    UISwipeActionsConfiguration* configuration = [UISwipeActionsConfiguration configurationWithActions:@[ remove ]];
    configuration.performsFirstActionWithFullSwipe = NO;
    return configuration;
}

- (void)sourceToggleChanged:(MosaicSourceToggle*)toggle {
    MOSAICRuntimeSource* source = [self sourceWithIdentifier:toggle.sourceIdentifier];
    if (source == nil || source.isBuiltIn) return;
    BOOL requested = toggle.isOn;
    source.enabled = requested;
    NSError* error = nil;
    if (![MosaicRuntimeUpdateService.sharedService updateSource:source error:&error]) {
        toggle.on = !requested;
        [self presentError:error fallback:@"Impossibile aggiornare la sorgente."];
    }
    [self.tableView reloadData];
}

- (void)presentFrequencyForSource:(MOSAICRuntimeSource*)source sourceView:(UIView*)sourceView {
    UIAlertController* sheet = [UIAlertController alertControllerWithTitle:source.displayName
        message:MOSAICL(@"library.sources.choose_the_minimum_interval_between_automatic_")
        preferredStyle:UIAlertControllerStyleActionSheet];
    NSArray<NSDictionary*>* choices = @[
        @{ @"title": MOSAICL(@"library.sources.hourly"), @"seconds": @(3600.0) },
        @{ @"title": MOSAICL(@"library.sources.every_6_hours"), @"seconds": @(6.0 * 3600.0) },
        @{ @"title": MOSAICL(@"library.sources.every_12_hours"), @"seconds": @(12.0 * 3600.0) },
        @{ @"title": MOSAICL(@"library.sources.daily"), @"seconds": @(24.0 * 3600.0) },
        @{ @"title": MOSAICL(@"library.sources.weekly"), @"seconds": @(7.0 * 24.0 * 3600.0) },
    ];
    __weak __typeof__(self) weakSelf = self;
    for (NSDictionary* choice in choices) {
        NSTimeInterval interval = [choice[@"seconds"] doubleValue];
        NSString* actionTitle = choice[@"title"];
        if (fabs(source.checkInterval - interval) < 1.0)
            actionTitle = [actionTitle stringByAppendingString:@"  ✓"];
        [sheet addAction:[UIAlertAction actionWithTitle:actionTitle style:UIAlertActionStyleDefault handler:^(UIAlertAction* action) {
            (void)action;
            __typeof__(self) self = weakSelf;
            if (self == nil) return;
            MOSAICRuntimeSource* fresh = [self sourceWithIdentifier:source.identifier];
            if (fresh == nil) return;
            fresh.checkInterval = interval;
            NSError* error = nil;
            if (![MosaicRuntimeUpdateService.sharedService updateSource:fresh error:&error])
                [self presentError:error fallback:@"Impossibile cambiare la frequenza."];
            [self.tableView reloadData];
        }]];
    }
    [sheet addAction:[UIAlertAction actionWithTitle:MOSAICL(@"common.cancel") style:UIAlertActionStyleCancel handler:nil]];
    UIPopoverPresentationController* popover = sheet.popoverPresentationController;
    if (popover != nil) {
        popover.sourceView = sourceView;
        popover.sourceRect = sourceView.bounds;
    }
    [self presentViewController:sheet animated:YES completion:nil];
}

- (void)presentAddSource {
    MosaicAddSourceController* editor = [[MosaicAddSourceController alloc] init];
    __weak __typeof__(self) weakSelf = self;
    editor.completionHandler = ^(MOSAICRuntimeSource* source) {
        (void)source;
        __typeof__(self) self = weakSelf;
        [self.tableView reloadData];
    };
    UINavigationController* navigation = [[UINavigationController alloc] initWithRootViewController:editor];
    navigation.modalPresentationStyle = UIModalPresentationPageSheet;
    if (@available(iOS 15.0, *)) {
        UISheetPresentationController* sheet = navigation.sheetPresentationController;
        sheet.detents = @[ UISheetPresentationControllerDetent.mediumDetent,
                           UISheetPresentationControllerDetent.largeDetent ];
        sheet.prefersGrabberVisible = YES;
        sheet.preferredCornerRadius = 24.0;
    }
    [self presentViewController:navigation animated:YES completion:nil];
}

- (void)confirmRemovalOfSource:(MOSAICRuntimeSource*)source completion:(void (^)(BOOL))completion {
    UIAlertController* alert = [UIAlertController alertControllerWithTitle:MOSAICL(@"library.sources.remove_the_source")
        message:MOSAICL(@"library.sources.already_installed_packages_remain_available_bu")
        preferredStyle:UIAlertControllerStyleAlert];
    [alert addAction:[UIAlertAction actionWithTitle:MOSAICL(@"common.cancel") style:UIAlertActionStyleCancel handler:^(UIAlertAction* action) {
        (void)action;
        completion(NO);
    }]];
    __weak __typeof__(self) weakSelf = self;
    [alert addAction:[UIAlertAction actionWithTitle:MOSAICL(@"library.sources.remove") style:UIAlertActionStyleDestructive handler:^(UIAlertAction* action) {
        (void)action;
        __typeof__(self) self = weakSelf;
        if (self == nil) {
            completion(NO);
            return;
        }
        NSError* error = nil;
        BOOL removed = [MosaicRuntimeUpdateService.sharedService removeSourceIdentifier:source.identifier error:&error];
        if (!removed) [self presentError:error fallback:@"Impossibile rimuovere la sorgente."];
        [self.tableView reloadData];
        completion(removed);
    }]];
    [self presentViewController:alert animated:YES completion:nil];
}

- (void)checkAllSources {
    if (self.checking) return;
    self.checking = YES;
    [self.tableView reloadData];
    __weak __typeof__(self) weakSelf = self;
    [MosaicRuntimeUpdateService.sharedService
        checkForUpdatesWithCompletion:^(NSArray<MOSAICRuntimeUpdateInfo*>* updates, NSError* error) {
        __typeof__(self) self = weakSelf;
        if (self == nil) return;
        self.checking = NO;
        [self.tableView reloadData];
        if (error != nil && updates.count == 0)
            [self presentError:error fallback:@"Impossibile controllare le sorgenti."];
    }];
}

- (void)presentError:(nullable NSError*)error fallback:(NSString*)fallback {
    NSString* message = error.localizedDescription ?: fallback;
    UIAlertController* alert = [UIAlertController alertControllerWithTitle:MOSAICL(@"library.sources.sources")
        message:message preferredStyle:UIAlertControllerStyleAlert];
    [alert addAction:[UIAlertAction actionWithTitle:MOSAICL(@"common.ok") style:UIAlertActionStyleCancel handler:nil]];
    [self presentViewController:alert animated:YES completion:nil];
}

- (void)done {
    void (^completion)(void) = self.completionHandler;
    [self dismissViewControllerAnimated:YES completion:^{
        if (completion != nil) completion();
    }];
}

@end

NS_ASSUME_NONNULL_END
