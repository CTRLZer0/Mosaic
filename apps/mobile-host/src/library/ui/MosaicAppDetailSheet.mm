#import "MosaicAppDetailSheet.h"

#import "MosaicAppLogsController.h"
#import "MosaicLogManager.h"
#import "MosaicRuntime.h"
#import "MosaicLocalization.h"

NS_ASSUME_NONNULL_BEGIN

@interface MosaicAppDetailSheet ()
@property(nonatomic, strong) MOSAICLibraryEntry* entry;
@property(nonatomic, copy, nullable) NSString* architecture;
@property(nonatomic, strong) UIImageView* iconView;
@property(nonatomic, strong) UILabel* nameLabel;
@property(nonatomic, strong) UILabel* subtitleLabel;
@property(nonatomic, strong) UILabel* aotBadgeLabel;
@property(nonatomic, strong) UIButton* runButton;
@property(nonatomic, strong, nullable) UIButton* buildAOTButton;
@property(nonatomic, strong) UIStackView* quickActionsStack;
@property(nonatomic, strong) UIButton* toolsButton;
@property(nonatomic, strong) UIStackView* primaryStack;
@property(nonatomic, strong) UIStackView* infoStack;
@property(nonatomic, strong, nullable) UILabel* statusValueLabel;
@property(nonatomic, strong) UIStackView* technicalStack;
@property(nonatomic, strong) UIButton* technicalToggle;
@property(nonatomic, assign) BOOL technicalExpanded;
@property(nonatomic, assign) BOOL technicalLoading;
@property(nonatomic, assign) BOOL buildingAOT;
@property(nonatomic, assign) BOOL runtimeOperationInFlight;
@end

@implementation MosaicAppDetailSheet

- (instancetype)initWithEntry:(MOSAICLibraryEntry*)entry {
    self = [super initWithNibName:nil bundle:nil];
    if (self) {
        _entry = entry;
    }
    return self;
}

- (void)viewDidLoad {
    [super viewDidLoad];
    self.view.backgroundColor = UIColor.systemBackgroundColor;

    if ([self respondsToSelector:@selector(setIsModalInPresentation:)]) {
        self.modalInPresentation = NO;
    }

    [self buildHeader];
    [self buildActions];
    [self buildInfoRows];
    [self buildTechnicalSection];
    [self buildConstraints];
}

#pragma mark - Layout

- (void)buildHeader {
    self.iconView = [[UIImageView alloc] initWithImage:
        [MOSAICLibraryManager.sharedManager iconForEntry:self.entry]];
    self.iconView.translatesAutoresizingMaskIntoConstraints = NO;
    self.iconView.contentMode = UIViewContentModeScaleAspectFill;
    self.iconView.layer.cornerRadius = 16;
    self.iconView.layer.cornerCurve = kCACornerCurveContinuous;
    self.iconView.clipsToBounds = YES;
    [self.view addSubview:self.iconView];

    self.nameLabel = [[UILabel alloc] init];
    self.nameLabel.translatesAutoresizingMaskIntoConstraints = NO;
    self.nameLabel.font = [UIFont preferredFontForTextStyle:UIFontTextStyleTitle2];
    self.nameLabel.adjustsFontForContentSizeCategory = YES;
    self.nameLabel.text = self.entry.name;
    self.nameLabel.textAlignment = NSTextAlignmentLeft;
    [self.view addSubview:self.nameLabel];

    NSMutableArray<NSString*>* subtitleParts = [NSMutableArray array];
    if (self.entry.version.length > 0) {
        [subtitleParts addObject:MOSAICLF(@"library.detail.version_format", self.entry.version)];
    }
    if (self.entry.platformLabel.length > 0) {
        [subtitleParts addObject:self.entry.platformLabel];
    }
    if (self.entry.bundleIdentifier.length > 0) {
        [subtitleParts addObject:self.entry.bundleIdentifier];
    }
    self.subtitleLabel = [[UILabel alloc] init];
    self.subtitleLabel.translatesAutoresizingMaskIntoConstraints = NO;
    self.subtitleLabel.font = [UIFont preferredFontForTextStyle:UIFontTextStyleSubheadline];
    self.subtitleLabel.adjustsFontForContentSizeCategory = YES;
    self.subtitleLabel.textColor = UIColor.secondaryLabelColor;
    self.subtitleLabel.textAlignment = NSTextAlignmentLeft;
    self.subtitleLabel.numberOfLines = 0;
    self.subtitleLabel.text = [subtitleParts componentsJoinedByString:@" • "];
    [self.view addSubview:self.subtitleLabel];
}

- (void)buildActions {
    MOSAICLibraryManager* manager = MOSAICLibraryManager.sharedManager;
    BOOL nativeMobile = self.entry.nativeMobileApplication;
    BOOL launchPrepared = [manager isAOTReady:self.entry];
    NSString* bundlePath = [manager bundleURLForEntry:self.entry].path;
    self.architecture = MOSAICDetectArchitecture(bundlePath);
    BOOL supported = MOSAICArchitectureIsSupported(self.architecture);
    BOOL minimumVersionSatisfied = !nativeMobile ||
        MOSAICSystemMeetsBundleMinimumVersion(bundlePath, nil);

    self.runButton = [UIButton buttonWithType:UIButtonTypeSystem];
    self.runButton.translatesAutoresizingMaskIntoConstraints = NO;
    UIButtonConfiguration* configuration = [UIButtonConfiguration filledButtonConfiguration];
    configuration.title = MOSAICL(@"common.open");
    configuration.image = [UIImage systemImageNamed:@"play.fill"];
    configuration.imagePadding = 8;
    configuration.cornerStyle = UIButtonConfigurationCornerStyleLarge;
    self.runButton.configuration = configuration;
    // The native path is preparation-free, but it still obeys the same
    // architecture/minimum-OS preflight used by the planner and launcher.
    self.runButton.enabled = supported && minimumVersionSatisfied;
    [self.runButton addTarget:self
                       action:@selector(runTapped)
             forControlEvents:UIControlEventTouchUpInside];
    [self.view addSubview:self.runButton];

    if (!nativeMobile && !launchPrepared && supported) {
        self.buildAOTButton = [UIButton buttonWithType:UIButtonTypeSystem];
        self.buildAOTButton.translatesAutoresizingMaskIntoConstraints = NO;
        UIButtonConfiguration* buildConfiguration =
            [UIButtonConfiguration borderedProminentButtonConfiguration];
        buildConfiguration.title = MOSAICL(@"library.detail.prepare_aot");
        buildConfiguration.image = [UIImage systemImageNamed:@"hammer.fill"];
        buildConfiguration.imagePadding = 8;
        buildConfiguration.cornerStyle = UIButtonConfigurationCornerStyleLarge;
        self.buildAOTButton.configuration = buildConfiguration;
        [self.buildAOTButton addTarget:self
                                action:@selector(buildAOTTapped)
                      forControlEvents:UIControlEventTouchUpInside];
        [self.view addSubview:self.buildAOTButton];
    }

    UIButton* analyzeButton = [self compactActionButtonWithTitle:MOSAICL(@"library.detail.analyze")
                                                            image:@"checkmark.seal"
                                                           action:@selector(analyzeTapped)];
    UIButton* planButton = [self compactActionButtonWithTitle:MOSAICL(@"library.detail.plan")
                                                         image:@"arrow.triangle.branch"
                                                        action:@selector(planTapped)];
    self.quickActionsStack = [[UIStackView alloc] initWithArrangedSubviews:@[
        analyzeButton, planButton
    ]];
    self.quickActionsStack.axis = UILayoutConstraintAxisHorizontal;
    self.quickActionsStack.distribution = UIStackViewDistributionFillEqually;
    self.quickActionsStack.spacing = 8;

    self.toolsButton = [UIButton buttonWithType:UIButtonTypeSystem];
    self.toolsButton.translatesAutoresizingMaskIntoConstraints = NO;
    UIButtonConfiguration* toolsConfiguration =
        [UIButtonConfiguration borderedButtonConfiguration];
    toolsConfiguration.title = MOSAICL(@"library.detail.more_actions");
    toolsConfiguration.image = [UIImage systemImageNamed:@"ellipsis.circle"];
    toolsConfiguration.imagePadding = 8;
    toolsConfiguration.cornerStyle = UIButtonConfigurationCornerStyleLarge;
    self.toolsButton.configuration = toolsConfiguration;
    [self.toolsButton addTarget:self
                         action:@selector(toolsTapped)
               forControlEvents:UIControlEventTouchUpInside];

    NSMutableArray* primaryViews = [NSMutableArray arrayWithObject:self.runButton];
    if (self.buildAOTButton) {
        [primaryViews addObject:self.buildAOTButton];
    }
    [primaryViews addObject:self.quickActionsStack];
    [primaryViews addObject:self.toolsButton];

    self.primaryStack = [[UIStackView alloc] initWithArrangedSubviews:primaryViews];
    self.primaryStack.translatesAutoresizingMaskIntoConstraints = NO;
    self.primaryStack.axis = UILayoutConstraintAxisVertical;
    self.primaryStack.spacing = 10;
    [self.view addSubview:self.primaryStack];
}

- (UIButton*)compactActionButtonWithTitle:(NSString*)title
                                     image:(NSString*)imageName
                                    action:(SEL)action {
    UIButton* button = [UIButton buttonWithType:UIButtonTypeSystem];
    UIButtonConfiguration* configuration = [UIButtonConfiguration tintedButtonConfiguration];
    configuration.title = title;
    configuration.image = [UIImage systemImageNamed:imageName];
    configuration.imagePadding = 6;
    configuration.cornerStyle = UIButtonConfigurationCornerStyleMedium;
    button.configuration = configuration;
    [button addTarget:self action:action forControlEvents:UIControlEventTouchUpInside];
    return button;
}

- (void)buildInfoRows {
    self.infoStack = [[UIStackView alloc] init];
    self.infoStack.translatesAutoresizingMaskIntoConstraints = NO;
    self.infoStack.axis = UILayoutConstraintAxisVertical;
    self.infoStack.spacing = 0;
    [self.view addSubview:self.infoStack];

    MOSAICLibraryManager* manager = MOSAICLibraryManager.sharedManager;
    uint64_t size = [manager bundleSizeForEntry:self.entry];
    NSString* bundlePath = [manager bundleURLForEntry:self.entry].path;

    [self addInfoRowWithTitle:MOSAICL(@"common.size") value:[MOSAICLibraryManager formattedSize:size]];
    [self addInfoRowWithTitle:MOSAICL(@"common.version") value:self.entry.version ?: @"—"];
    NSString* archLabel = self.architecture ?: @"—";
    [self addInfoRowWithTitle:MOSAICL(@"common.architecture") value:archLabel];
    NSString* launchSummary = [NSString stringWithFormat:MOSAICLocalizedPluralString(@"library.detail.launch_summary", self.entry.launchCount),
        [MOSAICLibraryManager formattedDate:self.entry.lastLaunchAt],
        (long)self.entry.launchCount];
    [self addInfoRowWithTitle:MOSAICL(@"library.detail.last_launch") value:launchSummary];

    BOOL nativeMobile = self.entry.nativeMobileApplication;
    NSString* minimumVersion = nil;
    BOOL minimumVersionSatisfied = !nativeMobile ||
        MOSAICSystemMeetsBundleMinimumVersion(bundlePath, &minimumVersion);
    if (nativeMobile && minimumVersion.length > 0) {
        [self addInfoRowWithTitle:@"iOS/iPadOS minimo"
                            value:minimumVersion
                       valueColor:minimumVersionSatisfied
                            ? UIColor.labelColor : UIColor.systemRedColor];
    }

    BOOL launchPrepared = [manager isAOTReady:self.entry];
    BOOL supported = MOSAICArchitectureIsSupported(self.architecture);
    NSString* statusText = MOSAICL(@"library.detail.aot_image_missing");
    UIColor* statusColor = UIColor.systemOrangeColor;
    if (aotReady) {
        statusText = MOSAICL(@"library.detail.ready_aot");
        statusColor = UIColor.systemGreenColor;
    } else if (!supported) {
        statusText = [self.architecture isEqualToString:@"x86-64"]
            ? MOSAICL(@"library.detail.intel_requires_apple_silicon")
            : (self.architecture.length == 0
                   ? MOSAICL(@"library.detail.unrecognized_architecture")
                   : MOSAICL(@"library.detail.unsupported_architecture"));
        statusColor = UIColor.systemRedColor;
    } else if (nativeMobile && !minimumVersionSatisfied) {
        statusText = minimumVersion.length > 0
            ? [NSString stringWithFormat:@"Richiede iOS/iPadOS %@+", minimumVersion]
            : @"Versione iOS/iPadOS non compatibile";
        statusColor = UIColor.systemRedColor;
    } else if (nativeMobile) {
        statusText = @"Pronta (nativa)";
        statusColor = UIColor.systemGreenColor;
    } else if (launchPrepared) {
        statusText = @"Pronta (AOT)";
        statusColor = UIColor.systemGreenColor;
    }
    self.statusValueLabel = [self addInfoRowWithTitle:MOSAICL(@"common.status")
                                                value:statusText
                                          valueColor:statusColor];
}

- (UILabel*)addInfoRowWithTitle:(NSString*)title value:(NSString*)value {
    return [self addInfoRowWithTitle:title value:value valueColor:UIColor.labelColor];
}

- (UILabel*)addInfoRowWithTitle:(NSString*)title
                      value:(NSString*)value
                valueColor:(UIColor*)valueColor {
    UIStackView* row = [[UIStackView alloc] init];
    row.axis = UILayoutConstraintAxisHorizontal;
    row.distribution = UIStackViewDistributionFill;
    row.alignment = UIStackViewAlignmentCenter;
    row.spacing = 12;
    row.layoutMargins = UIEdgeInsetsMake(10, 16, 10, 16);
    row.layoutMarginsRelativeArrangement = YES;

    UILabel* titleLabel = [[UILabel alloc] init];
    titleLabel.font = [UIFont preferredFontForTextStyle:UIFontTextStyleBody];
    titleLabel.adjustsFontForContentSizeCategory = YES;
    titleLabel.text = title;
    titleLabel.textColor = UIColor.secondaryLabelColor;
    titleLabel.textAlignment = NSTextAlignmentLeft;

    UILabel* valueLabel = [[UILabel alloc] init];
    valueLabel.font = [UIFont preferredFontForTextStyle:UIFontTextStyleBody];
    valueLabel.adjustsFontForContentSizeCategory = YES;
    valueLabel.text = value;
    valueLabel.textColor = valueColor;
    valueLabel.textAlignment = NSTextAlignmentRight;
    valueLabel.numberOfLines = 0;

    [row addArrangedSubview:titleLabel];
    [row addArrangedSubview:valueLabel];
    [titleLabel setContentHuggingPriority:UILayoutPriorityRequired
                                  forAxis:UILayoutConstraintAxisHorizontal];

    UIView* separator = [UIView new];
    separator.backgroundColor = UIColor.separatorColor;
    separator.translatesAutoresizingMaskIntoConstraints = NO;
    [separator.heightAnchor constraintEqualToConstant:1.0 / UIScreen.mainScreen.scale].active = YES;
    [self.infoStack addArrangedSubview:row];
    [self.infoStack addArrangedSubview:separator];
    return valueLabel;
}

- (void)buildTechnicalSection {
    self.technicalStack = [[UIStackView alloc] init];
    self.technicalStack.translatesAutoresizingMaskIntoConstraints = NO;
    self.technicalStack.axis = UILayoutConstraintAxisVertical;
    self.technicalStack.spacing = 0;
    [self.view addSubview:self.technicalStack];

    self.technicalToggle = [UIButton buttonWithType:UIButtonTypeSystem];
    self.technicalToggle.translatesAutoresizingMaskIntoConstraints = NO;
    UIButtonConfiguration* configuration =
        [UIButtonConfiguration plainButtonConfiguration];
    configuration.title = MOSAICL(@"library.detail.technical_details");
    configuration.image = [UIImage systemImageNamed:@"chevron.down"];
    configuration.imagePlacement = NSDirectionalRectEdgeTrailing;
    configuration.imagePadding = 8;
    self.technicalToggle.configuration = configuration;
    [self.technicalToggle addTarget:self
                             action:@selector(technicalToggleTapped)
                   forControlEvents:UIControlEventTouchUpInside];
    [self.technicalStack addArrangedSubview:self.technicalToggle];
}

- (void)buildConstraints {
    UILayoutGuide* safeArea = self.view.safeAreaLayoutGuide;

    [self.iconView.topAnchor constraintEqualToAnchor:safeArea.topAnchor constant:20].active = YES;
    [self.iconView.leadingAnchor constraintEqualToAnchor:self.view.leadingAnchor constant:20].active = YES;
    [self.iconView.widthAnchor constraintEqualToConstant:64].active = YES;
    [self.iconView.heightAnchor constraintEqualToConstant:64].active = YES;

    [self.nameLabel.leadingAnchor constraintEqualToAnchor:self.iconView.trailingAnchor constant:14].active = YES;
    [self.nameLabel.trailingAnchor constraintEqualToAnchor:self.view.trailingAnchor constant:-20].active = YES;
    [self.nameLabel.topAnchor constraintEqualToAnchor:self.iconView.topAnchor constant:7].active = YES;

    [self.subtitleLabel.topAnchor constraintEqualToAnchor:self.nameLabel.bottomAnchor constant:4].active = YES;
    [self.subtitleLabel.leadingAnchor constraintEqualToAnchor:self.nameLabel.leadingAnchor].active = YES;
    [self.subtitleLabel.trailingAnchor constraintEqualToAnchor:self.nameLabel.trailingAnchor].active = YES;

    [self.primaryStack.topAnchor constraintEqualToAnchor:self.subtitleLabel.bottomAnchor constant:16].active = YES;
    [self.primaryStack.leadingAnchor constraintEqualToAnchor:self.view.leadingAnchor constant:20].active = YES;
    [self.primaryStack.trailingAnchor constraintEqualToAnchor:self.view.trailingAnchor constant:-20].active = YES;

    [self.infoStack.topAnchor constraintEqualToAnchor:self.primaryStack.bottomAnchor constant:18].active = YES;
    [self.infoStack.leadingAnchor constraintEqualToAnchor:self.view.leadingAnchor].active = YES;
    [self.infoStack.trailingAnchor constraintEqualToAnchor:self.view.trailingAnchor].active = YES;

    [self.technicalStack.topAnchor constraintEqualToAnchor:self.infoStack.bottomAnchor constant:12].active = YES;
    [self.technicalStack.leadingAnchor constraintEqualToAnchor:self.view.leadingAnchor constant:20].active = YES;
    [self.technicalStack.trailingAnchor constraintEqualToAnchor:self.view.trailingAnchor constant:-20].active = YES;
}

#pragma mark - Technical details

- (void)technicalToggleTapped {
    if (self.technicalExpanded) {
        self.technicalExpanded = NO;
        [self collapseTechnical];
        return;
    }
    self.technicalExpanded = YES;
    [self expandTechnical];
}

- (void)expandTechnical {
    self.technicalLoading = YES;
    UIButtonConfiguration* configuration = self.technicalToggle.configuration;
    configuration.title = MOSAICL(@"library.detail.technical_details");
    configuration.image = [UIImage systemImageNamed:@"chevron.up"];
    self.technicalToggle.configuration = configuration;

    UIActivityIndicatorView* spinner =
        [[UIActivityIndicatorView alloc] initWithActivityIndicatorStyle:UIActivityIndicatorViewStyleMedium];
    spinner.translatesAutoresizingMaskIntoConstraints = NO;
    [spinner startAnimating];
    [self.technicalStack addArrangedSubview:spinner];

    MOSAICLibraryEntry* entry = self.entry;
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
        MOSAICRuntimeSummary* summary = MOSAICRuntimeSummaryForBundle(
            [MOSAICLibraryManager.sharedManager bundleURLForEntry:entry].path);
        dispatch_async(dispatch_get_main_queue(), ^{
            [spinner removeFromSuperview];
            self.technicalLoading = NO;
            [self populateTechnicalWithSummary:summary];
        });
    });
}

- (void)populateTechnicalWithSummary:(nullable MOSAICRuntimeSummary*)summary {
    if (self.entry.nativeMobileApplication) {
        NSString* bundlePath = [MOSAICLibraryManager.sharedManager bundleURLForEntry:self.entry].path;
        NSString* minimumVersion = nil;
        BOOL minimumVersionSatisfied = MOSAICSystemMeetsBundleMinimumVersion(
            bundlePath, &minimumVersion);
        NSOperatingSystemVersion host = NSProcessInfo.processInfo.operatingSystemVersion;
        [self addTechnicalRowWithTitle:@"Eseguibile" value:self.entry.executablePath];
        [self addTechnicalRowWithTitle:@"Piattaforma" value:self.entry.platformLabel];
        [self addTechnicalRowWithTitle:@"Architettura" value:self.architecture ?: @"—"];
        if (minimumVersion.length > 0) {
            [self addTechnicalRowWithTitle:@"MinimumOSVersion" value:minimumVersion];
        }
        [self addTechnicalRowWithTitle:@"Sistema host"
                                 value:[NSString stringWithFormat:@"%ld.%ld.%ld · %@",
                                     (long)host.majorVersion,
                                     (long)host.minorVersion,
                                     (long)host.patchVersion,
                                     minimumVersionSatisfied ? @"compatibile" : @"troppo vecchio"]];
        [self addTechnicalRowWithTitle:@"Runtime" value:@"Native iOS/iPadOS runner"];
        [self addTechnicalRowWithTitle:@"Dati" value:@"Mosaic VFS · AppData isolato"];
        if (self.entry.launchCount > 0) {
            [self addTechnicalRowWithTitle:@"Durata media"
                                     value:[NSString stringWithFormat:@"%.1f s", self.entry.averageExecutionTime]];
        }
        return;
    }
    if (!summary) {
        [self addTechnicalRowWithTitle:MOSAICL(@"library.detail.executable") value:self.entry.executablePath];
        [self addTechnicalRowWithTitle:MOSAICL(@"common.architecture") value:self.architecture ?: @"—"];
        [self addTechnicalRowWithTitle:MOSAICL(@"library.detail.code_signing") value:@"—"];
        [self addTechnicalRowWithTitle:MOSAICL(@"library.detail.dependencies") value:@"—"];
        return;
    }
    [self addTechnicalRowWithTitle:MOSAICL(@"library.detail.executable") value:self.entry.executablePath];
    [self addTechnicalRowWithTitle:MOSAICL(@"common.architecture") value:summary.architecture];
    [self addTechnicalRowWithTitle:MOSAICL(@"library.detail.code_signing")
                             value:summary.codeSignatureValid ? MOSAICL(@"library.detail.signature_valid") : MOSAICL(@"library.detail.signature_invalid")];
    [self addTechnicalRowWithTitle:MOSAICL(@"library.detail.dependencies")
                             value:MOSAICLF(@"library.detail.dependency_counts_format",
                                             (long)summary.forwardCount,
                                             (long)summary.compatibilityCount,
                                             (long)summary.guestCount)];
    if (self.entry.launchCount > 0) {
        [self addTechnicalRowWithTitle:MOSAICL(@"library.detail.average_duration")
                                 value:MOSAICLF(@"library.detail.seconds_format", self.entry.averageExecutionTime)];
    }
}

- (void)addTechnicalRowWithTitle:(NSString*)title value:(NSString*)value {
    UIStackView* row = [[UIStackView alloc] init];
    row.axis = UILayoutConstraintAxisHorizontal;
    row.distribution = UIStackViewDistributionFill;
    row.alignment = UIStackViewAlignmentCenter;
    row.spacing = 12;
    row.layoutMargins = UIEdgeInsetsMake(8, 0, 8, 0);
    row.layoutMarginsRelativeArrangement = YES;

    UILabel* titleLabel = [[UILabel alloc] init];
    titleLabel.font = [UIFont preferredFontForTextStyle:UIFontTextStyleCaption1];
    titleLabel.adjustsFontForContentSizeCategory = YES;
    titleLabel.text = title;
    titleLabel.textColor = UIColor.secondaryLabelColor;
    titleLabel.textAlignment = NSTextAlignmentLeft;

    UILabel* valueLabel = [[UILabel alloc] init];
    valueLabel.font = [UIFont preferredFontForTextStyle:UIFontTextStyleCaption1];
    valueLabel.adjustsFontForContentSizeCategory = YES;
    valueLabel.text = value;
    valueLabel.textColor = UIColor.secondaryLabelColor;
    valueLabel.textAlignment = NSTextAlignmentRight;
    valueLabel.numberOfLines = 0;

    [row addArrangedSubview:titleLabel];
    [row addArrangedSubview:valueLabel];
    [titleLabel setContentHuggingPriority:UILayoutPriorityRequired
                                  forAxis:UILayoutConstraintAxisHorizontal];
    [self.technicalStack addArrangedSubview:row];
}

- (void)collapseTechnical {
    UIButtonConfiguration* configuration = self.technicalToggle.configuration;
    configuration.image = [UIImage systemImageNamed:@"chevron.down"];
    self.technicalToggle.configuration = configuration;

    NSArray* arranged = [self.technicalStack.arrangedSubviews copy];
    for (UIView* view in arranged) {
        if (view == self.technicalToggle) {
            continue;
        }
        [self.technicalStack removeArrangedSubview:view];
        [view removeFromSuperview];
    }
}

#pragma mark - Actions

- (void)toolsTapped {
    UIAlertController* menu = [UIAlertController
        alertControllerWithTitle:MOSAICL(@"library.detail.tools")
                         message:MOSAICL(@"library.detail.advanced_actions_for_this_application")
                  preferredStyle:UIAlertControllerStyleActionSheet];
    [menu addAction:[UIAlertAction actionWithTitle:MOSAICL(@"library.detail.dependencies")
                                             style:UIAlertActionStyleDefault
                                           handler:^(UIAlertAction* action) {
        (void)action;
        [self dependenciesTapped];
    }]];
    [menu addAction:[UIAlertAction actionWithTitle:MOSAICL(@"library.detail.log")
                                             style:UIAlertActionStyleDefault
                                           handler:^(UIAlertAction* action) {
        (void)action;
        [self logsTapped];
    }]];
    [menu addAction:[UIAlertAction actionWithTitle:MOSAICL(@"library.detail.app_data")
                                             style:UIAlertActionStyleDefault
                                           handler:^(UIAlertAction* action) {
        (void)action;
        [self dataTapped];
    }]];
    [menu addAction:[UIAlertAction actionWithTitle:MOSAICL(@"library.detail.compatibility_profile")
                                             style:UIAlertActionStyleDefault
                                           handler:^(UIAlertAction* action) {
        (void)action;
        [self profileTapped];
    }]];
    [menu addAction:[UIAlertAction actionWithTitle:MOSAICL(@"library.detail.export_compatibility_report")
                                             style:UIAlertActionStyleDefault
                                           handler:^(UIAlertAction* action) {
        (void)action;
        [self reportTapped];
    }]];
    [menu addAction:[UIAlertAction actionWithTitle:MOSAICL(@"library.detail.export_diagnostic_bundle")
                                             style:UIAlertActionStyleDefault
                                           handler:^(UIAlertAction* action) {
        (void)action;
        [self diagnosticTapped];
    }]];
    [menu addAction:[UIAlertAction actionWithTitle:MOSAICL(@"library.detail.share_bundle")
                                             style:UIAlertActionStyleDefault
                                           handler:^(UIAlertAction* action) {
        (void)action;
        [self shareTapped];
    }]];
    [menu addAction:[UIAlertAction actionWithTitle:MOSAICL(@"library.detail.copy_bundle_id")
                                             style:UIAlertActionStyleDefault
                                           handler:^(UIAlertAction* action) {
        (void)action;
        [self copyTapped];
    }]];
    [menu addAction:[UIAlertAction actionWithTitle:MOSAICL(@"library.detail.delete_app")
                                             style:UIAlertActionStyleDestructive
                                           handler:^(UIAlertAction* action) {
        (void)action;
        [self deleteTapped];
    }]];
    [menu addAction:[UIAlertAction actionWithTitle:MOSAICL(@"common.cancel")
                                             style:UIAlertActionStyleCancel
                                           handler:nil]];
    if (menu.popoverPresentationController != nil) {
        menu.popoverPresentationController.sourceView = self.toolsButton;
        menu.popoverPresentationController.sourceRect = self.toolsButton.bounds;
    }
    [self presentViewController:menu animated:YES completion:nil];
}

- (void)runTapped {
    if (self.delegate) {
        [self.delegate detailSheet:self didRequestRun:self.entry];
    }
}

- (void)buildAOTTapped {
    if (self.entry.nativeMobileApplication || self.buildingAOT) {
        return;
    }
    self.buildingAOT = YES;
    self.buildAOTButton.enabled = NO;
    UIButtonConfiguration* configuration = self.buildAOTButton.configuration;
    configuration.title = MOSAICL(@"library.detail.generating");
    configuration.image = nil;
    self.buildAOTButton.configuration = configuration;

    NSURL* bundleURL = [MOSAICLibraryManager.sharedManager bundleURLForEntry:self.entry];
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
        NSError* buildError = nil;
        BOOL ok = MOSAICBuildAOTImage(bundleURL.path, &buildError);
        dispatch_async(dispatch_get_main_queue(), ^{
            self.buildingAOT = NO;
            self.buildAOTButton.enabled = YES;
            UIButtonConfiguration* current = self.buildAOTButton.configuration;
            current.title = MOSAICL(@"library.detail.prepare_aot");
            current.image = [UIImage systemImageNamed:@"hammer.fill"];
            self.buildAOTButton.configuration = current;

            if (!ok) {
                UIAlertController* alert = [UIAlertController
                    alertControllerWithTitle:MOSAICL(@"library.detail.aot_generation_failed")
                                     message:buildError.localizedDescription
                              preferredStyle:UIAlertControllerStyleAlert];
                [alert addAction:[UIAlertAction actionWithTitle:MOSAICL(@"common.ok")
                                                          style:UIAlertActionStyleCancel
                                                        handler:nil]];
                [self presentViewController:alert animated:YES completion:nil];
                return;
            }

            [self hideBuildAOTButton];
            self.runButton.enabled = YES;
            self.statusValueLabel.text = MOSAICL(@"library.detail.ready_aot");
            self.statusValueLabel.textColor = UIColor.systemGreenColor;
            if (self.delegate) {
                [self.delegate detailSheet:self didFinishAOTBuild:self.entry];
            }

            UIAlertController* alert = [UIAlertController
                alertControllerWithTitle:MOSAICL(@"library.detail.aot_image_generated")
                                 message:MOSAICL(@"library.detail.the_app_is_now_ready_to_run")
                          preferredStyle:UIAlertControllerStyleAlert];
            [alert addAction:[UIAlertAction actionWithTitle:MOSAICL(@"common.ok")
                                                      style:UIAlertActionStyleCancel
                                                    handler:nil]];
            [self presentViewController:alert animated:YES completion:nil];
        });
    });
}

#pragma mark - Compatibility and diagnostics

- (void)analyzeTapped {
    [self runRuntimeOperationWithTitle:MOSAICL(@"library.detail.compatibility_analysis")
                                worker:^id _Nullable(NSError** error) {
        return MOSAICAnalyzeCompatibility(
            [MOSAICLibraryManager.sharedManager bundleURLForEntry:self.entry].path, error);
    } completion:^(id result) {
        NSDictionary* report = (NSDictionary*)result;
        BOOL nativeMobile = [report[@"nativeMobileRuntime"] boolValue];
        BOOL nativeReady = [report[@"nativeMobilePreflightReady"] boolValue];
        NSString* state = [self localizedCompatibilityState:report[@"state"]];
        self.statusValueLabel.text = nativeMobile
            ? (nativeReady ? @"Pronta (nativa)" : @"Non pronta (preflight)")
            : state;
        self.statusValueLabel.textColor = nativeMobile && !nativeReady
            ? UIColor.systemRedColor
            : [self colorForStateCode:[report[@"stateCode"] integerValue]];
        self.runButton.enabled = !nativeMobile || nativeReady;
        NSMutableString* message = [NSMutableString stringWithFormat:
            @"%@ · %@\n%@\n%@\n\n%@",
            state,
            report[@"architecture"] ?: MOSAICL(@"library.detail.architecture_unknown"),
            [self formattedGeneratedAt:report[@"generatedAt"]],
            report[@"reason"] ?: MOSAICL(@"library.detail.no_reason")];
        NSString* profile = report[@"profileID"];
        if (profile.length > 0) {
            [message appendFormat:@"\n%@", MOSAICLF(@"library.detail.profile_format", profile)];
        } else {
            [message appendFormat:@"\n%@", MOSAICL(@"library.detail.profile_no_match")];
        }
        [message appendFormat:@"\n\n%@", MOSAICLF(@"library.detail.entry_signature_aot_format",
            [report[@"hasEntryPoint"] boolValue] ? MOSAICL(@"library.detail.present") : MOSAICL(@"library.detail.missing"),
            [report[@"hasCodeSignature"] boolValue] ? MOSAICL(@"library.detail.present") : MOSAICL(@"library.detail.missing"),
            [report[@"aotImagePresent"] boolValue] ?
                MOSAICLF(@"library.detail.present_size_format",
                    [MOSAICLibraryManager formattedSize:[report[@"aotImageSize"] unsignedLongLongValue]])
                : MOSAICL(@"library.detail.not_generated"))];
        NSDictionary* dependencySummary = report[@"dependencySummary"];
        if (dependencySummary.count > 0) {
            [message appendFormat:@"\n\n%@", MOSAICL(@"library.detail.dependencies_by_category")];
            for (NSString* key in [dependencySummary.allKeys sortedArrayUsingSelector:
                                   @selector(localizedCaseInsensitiveCompare:)]) {
                [message appendFormat:@"\n• %@: %@", key, dependencySummary[key]];
            }
        }
        NSArray* findings = report[@"findings"];
        if (findings.count > 0) {
            [message appendFormat:@"\n\n%@\n", MOSAICL(@"library.detail.findings")];
            for (NSString* finding in findings) [message appendFormat:@"• %@\n", finding];
        }
        [self showAlertWithTitle:MOSAICL(@"settings.compatibility.title") message:message];
    }];
}

- (void)planTapped {
    [self runRuntimeOperationWithTitle:MOSAICL(@"library.detail.execution_plan")
                                worker:^id _Nullable(NSError** error) {
        return MOSAICExecutionPlanForBundle(
            [MOSAICLibraryManager.sharedManager bundleURLForEntry:self.entry].path, error);
    } completion:^(id result) {
        NSDictionary* plan = (NSDictionary*)result;
        BOOL nativeMobile = [plan[@"nativeMobileRuntime"] boolValue];
        NSString* readiness = [plan[@"ready"] boolValue]
            ? MOSAICL(@"library.detail.ready_to_launch")
            : ([plan[@"requiresPreparation"] boolValue]
                   ? MOSAICL(@"library.detail.state.preparation")
                   : MOSAICL(@"library.detail.not_ready"));
        NSMutableString* message = [NSMutableString stringWithFormat:
            @"%@\n%@\n%@\n\n%@\n\n%@",
            plan[@"providerName"] ?: MOSAICL(@"library.detail.no_provider"),
            readiness,
            MOSAICLF(@"library.detail.preference_format", plan[@"requestedPreference"] ?: MOSAICL(@"library.detail.auto")),
            plan[@"nextAction"] ?: MOSAICL(@"library.detail.no_suggested_action"),
            plan[@"rationale"] ?: MOSAICL(@"library.detail.no_reason")];
        [message appendFormat:@"\n\n%@", MOSAICLF(@"library.detail.generated_jit_format",
            [self formattedGeneratedAt:plan[@"generatedAt"]],
            [plan[@"usesJIT"] boolValue] ? MOSAICL(@"library.detail.active") : MOSAICL(@"library.detail.disabled"))];
        NSDictionary* analysis = plan[@"analysis"];
        if (analysis.count > 0) {
            [message appendFormat:@"\n%@", MOSAICLF(@"library.detail.compatibility_format",
                [self localizedCompatibilityState:analysis[@"state"]],
                analysis[@"architecture"] ?: MOSAICL(@"library.detail.unknown_architecture"))];
        }
        NSArray* candidates = plan[@"candidates"];
        if (candidates.count > 0) {
            [message appendFormat:@"\n\n%@\n", MOSAICL(@"library.detail.available_providers")];
            for (NSDictionary* candidate in candidates) {
                NSString* availability = [candidate[@"available"] boolValue]
                    ? ([candidate[@"prepared"] boolValue] ? MOSAICL(@"library.detail.provider_ready") : MOSAICL(@"library.detail.provider_needs_preparation"))
                    : MOSAICL(@"library.detail.provider_unavailable");
                [message appendFormat:@"• %@ — %@%@%@\n", candidate[@"name"],
                    availability,
                    [candidate[@"fileBackedExec"] boolValue] ? MOSAICL(@"library.detail.file_backed_suffix") : @"",
                    [candidate[@"jitEnabled"] boolValue] ? MOSAICL(@"library.detail.jit_suffix") : @""];
            }
        }
        self.statusValueLabel.text = readiness;
        self.statusValueLabel.textColor = [plan[@"ready"] boolValue]
            ? UIColor.systemGreenColor
            : ([plan[@"requiresPreparation"] boolValue]
                   ? UIColor.systemOrangeColor
                   : UIColor.systemRedColor);
        [self showAlertWithTitle:MOSAICL(@"library.detail.execution_plan") message:message];
    }];
}

- (void)dependenciesTapped {
    [self runRuntimeOperationWithTitle:MOSAICL(@"library.detail.dependencies")
                                worker:^id _Nullable(NSError** error) {
        return MOSAICAnalyzeCompatibility(
            [MOSAICLibraryManager.sharedManager bundleURLForEntry:self.entry].path, error);
    } completion:^(id result) {
        NSArray* records = [(NSDictionary*)result objectForKey:@"dependencyRecords"];
        if (records.count == 0) {
            [self showAlertWithTitle:MOSAICL(@"library.detail.dependencies") message:MOSAICL(@"library.detail.no_dependencies_detected")];
            return;
        }
        NSMutableString* message = [NSMutableString string];
        for (NSDictionary* record in records) {
            [message appendFormat:@"%@\n%@\n\n", record[@"installName"], record[@"disposition"]];
        }
        [self showAlertWithTitle:MOSAICL(@"library.detail.dependencies") message:message];
    }];
}

- (void)runRuntimeOperationWithTitle:(NSString*)title
                              worker:(id _Nullable (^)(NSError** error))worker
                          completion:(void (^)(id result))completion {
    if (self.runtimeOperationInFlight) {
        return;
    }
    self.runtimeOperationInFlight = YES;
    self.quickActionsStack.userInteractionEnabled = NO;
    self.toolsButton.enabled = NO;
    UIActivityIndicatorView* spinner = [[UIActivityIndicatorView alloc]
        initWithActivityIndicatorStyle:UIActivityIndicatorViewStyleMedium];
    spinner.translatesAutoresizingMaskIntoConstraints = NO;
    [self.view addSubview:spinner];
    [spinner.centerXAnchor constraintEqualToAnchor:self.view.centerXAnchor].active = YES;
    [spinner.centerYAnchor constraintEqualToAnchor:self.view.centerYAnchor].active = YES;
    [spinner startAnimating];
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
        NSError* error = nil;
        id result = worker(&error);
        dispatch_async(dispatch_get_main_queue(), ^{
            [spinner removeFromSuperview];
            self.runtimeOperationInFlight = NO;
            self.quickActionsStack.userInteractionEnabled = YES;
            self.toolsButton.enabled = YES;
            if (result == nil) {
                [self showAlertWithTitle:MOSAICLF(@"library.detail.operation_failed_format", title)
                                 message:error.localizedDescription ?: MOSAICL(@"settings.core.unknown_error")];
                return;
            }
            completion(result);
        });
    });
}

- (UIColor*)colorForStateCode:(NSInteger)stateCode {
    switch (stateCode) {
        case 0: return UIColor.systemGreenColor;
        case 1: return UIColor.systemOrangeColor;
        case 2: return UIColor.systemBlueColor;
        default: return UIColor.systemRedColor;
    }
}

- (NSString*)localizedCompatibilityState:(NSString*)state {
    if ([state isEqualToString:@"Ready"]) return MOSAICL(@"library.detail.state.ready");
    if ([state isEqualToString:@"Preparation required"]) return MOSAICL(@"library.detail.state.preparation");
    if ([state isEqualToString:@"Experimental"]) return MOSAICL(@"library.detail.state.experimental");
    if ([state isEqualToString:@"Unsupported"]) return MOSAICL(@"library.detail.state.unsupported");
    return state.length > 0 ? state : MOSAICL(@"diagnostics.thermal.unknown");
}

- (NSString*)formattedGeneratedAt:(NSString*)timestamp {
    if (timestamp.length == 0) return MOSAICL(@"library.detail.state.updated_now");
    NSISO8601DateFormatter* isoFormatter = [[NSISO8601DateFormatter alloc] init];
    NSDate* date = [isoFormatter dateFromString:timestamp];
    if (!date) return MOSAICLF(@"library.detail.updated_format", timestamp);
    NSDateFormatter* formatter = [[NSDateFormatter alloc] init];
    formatter.dateStyle = NSDateFormatterShortStyle;
    formatter.timeStyle = NSDateFormatterShortStyle;
    return MOSAICLF(@"library.detail.updated_format", [formatter stringFromDate:date]);
}

- (void)logsTapped {
    MosaicAppLogsController* logs = [[MosaicAppLogsController alloc] initWithAppName:self.entry.name];
    [self.navigationController pushViewController:logs animated:YES];
}

- (void)dataTapped {
    NSURL* dataURL = [MOSAICLibraryManager.sharedManager appDataDirectoryForEntry:self.entry create:YES];
    UIAlertController* alert = [UIAlertController alertControllerWithTitle:MOSAICL(@"library.detail.app_data")
        message:MOSAICLF(@"library.detail.app_data_path_format", dataURL.path)
        preferredStyle:UIAlertControllerStyleAlert];
    [alert addAction:[UIAlertAction actionWithTitle:MOSAICL(@"common.close") style:UIAlertActionStyleCancel handler:nil]];
    [alert addAction:[UIAlertAction actionWithTitle:MOSAICL(@"library.detail.reset_data") style:UIAlertActionStyleDestructive
        handler:^(UIAlertAction* action) {
            (void)action;
            NSError* error = nil;
            BOOL ok = [MOSAICLibraryManager.sharedManager resetAppDataForEntry:self.entry error:&error];
            [self showAlertWithTitle:ok ? MOSAICL(@"settings.library.dialog.data_reset") : MOSAICL(@"settings.library.dialog.reset_failed")
                             message:ok ? MOSAICL(@"library.detail.data_reset_message")
                                       : error.localizedDescription];
        }]];
    [self presentViewController:alert animated:YES completion:nil];
}

- (void)reportTapped {
    NSString* bundlePath = [MOSAICLibraryManager.sharedManager bundleURLForEntry:self.entry].path;
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
        NSError* error = nil;
        NSString* markdown = MOSAICCompatibilityMarkdownForBundle(bundlePath, &error);
        if (markdown == nil) {
            dispatch_async(dispatch_get_main_queue(), ^{
                [self showAlertWithTitle:MOSAICL(@"library.detail.report_unavailable")
                                 message:error.localizedDescription ?: MOSAICL(@"library.detail.analysis_failed")];
            });
            return;
        }
        NSString* fileName = [NSString stringWithFormat:@"%@-compatibility.md",
                              self.entry.bundleIdentifier ?: self.entry.entryID];
        NSURL* url = [NSURL fileURLWithPath:[NSTemporaryDirectory() stringByAppendingPathComponent:fileName]];
        [markdown writeToURL:url atomically:YES encoding:NSUTF8StringEncoding error:nil];
        dispatch_async(dispatch_get_main_queue(), ^{
            UIActivityViewController* activity = [[UIActivityViewController alloc]
                initWithActivityItems:@[ url ] applicationActivities:nil];
            activity.popoverPresentationController.sourceView = self.view;
            activity.popoverPresentationController.sourceRect = self.view.bounds;
            [self presentViewController:activity animated:YES completion:nil];
        });
    });
}

- (void)diagnosticTapped {
    NSString* bundlePath = [MOSAICLibraryManager.sharedManager bundleURLForEntry:self.entry].path;
    NSString* appName = self.entry.name;
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
        NSError* error = nil;
        NSString* report = MOSAICCompatibilityMarkdownForBundle(bundlePath, &error);
        NSDictionary* plan = MOSAICExecutionPlanForBundle(bundlePath, &error);
        if (report == nil || plan == nil) {
            dispatch_async(dispatch_get_main_queue(), ^{
                [self showAlertWithTitle:MOSAICL(@"library.detail.package_unavailable")
                                 message:error.localizedDescription ?: MOSAICL(@"library.detail.analysis_failed")];
            });
            return;
        }
        NSArray<MOSAICLogSession*>* sessions =
            [MOSAICLogManager.sharedManager sessionsForApp:appName];
        NSMutableString* diagnostic = [NSMutableString stringWithFormat:
            @"# Mosaic Diagnostic Bundle\n\n"
             "## Application\n\n"
             "- Name: %@\n"
             "- Bundle identifier: %@\n"
             "- Version: %@\n"
             "- Platform: %@\n"
             "- Architecture: %@\n"
             "- Imported: %@\n\n"
             "## Execution plan\n\n"
             "- Provider: %@\n"
             "- Ready: %@\n"
             "- Preparation required: %@\n"
             "- Native mobile runtime: %@\n"
             "- Rationale: %@\n"
             "- Recorded sessions: %lu\n\n"
             "## Compatibility report\n\n%@",
            self.entry.name ?: @"—",
            self.entry.bundleIdentifier ?: @"—",
            self.entry.version ?: @"—",
            self.entry.platformLabel ?: @"—",
            MOSAICDetectArchitecture(bundlePath) ?: @"—",
            [MOSAICLibraryManager formattedDate:self.entry.importedAt],
            plan[@"providerName"] ?: @"—",
            [plan[@"ready"] boolValue] ? @"yes" : @"no",
            [plan[@"requiresPreparation"] boolValue] ? @"yes" : @"no",
            [plan[@"nativeMobileRuntime"] boolValue] ? @"yes" : @"no",
            plan[@"rationale"] ?: @"—",
            (unsigned long)sessions.count,
            report];
        if (sessions.count > 0) {
            MOSAICLogSession* latest = sessions.firstObject;
            NSString* contents = [MOSAICLogManager.sharedManager contentsForSession:latest];
            if (contents.length > 65536) {
                contents = [contents substringFromIndex:contents.length - 65536];
            }
            [diagnostic appendFormat:@"\n\n## Latest run log\n\n<pre>\n%@\n</pre>\n", contents];
        }
        NSString* fileName = [NSString stringWithFormat:@"%@-diagnostic.md",
                              self.entry.bundleIdentifier ?: self.entry.entryID];
        NSURL* url = [NSURL fileURLWithPath:[NSTemporaryDirectory() stringByAppendingPathComponent:fileName]];
        [diagnostic writeToURL:url atomically:YES encoding:NSUTF8StringEncoding error:nil];
        dispatch_async(dispatch_get_main_queue(), ^{
            UIActivityViewController* activity = [[UIActivityViewController alloc]
                initWithActivityItems:@[ url ] applicationActivities:nil];
            activity.popoverPresentationController.sourceView = self.view;
            activity.popoverPresentationController.sourceRect = self.view.bounds;
            [self presentViewController:activity animated:YES completion:nil];
        });
    });
}

- (void)profileTapped {
    [self runRuntimeOperationWithTitle:MOSAICL(@"library.detail.compatibility_profile")
                                worker:^id _Nullable(NSError** error) {
        return MOSAICAnalyzeCompatibility(
            [MOSAICLibraryManager.sharedManager bundleURLForEntry:self.entry].path, error);
    } completion:^(id result) {
        NSDictionary* report = (NSDictionary*)result;
        NSString* profile = report[@"profileID"];
        [self showAlertWithTitle:MOSAICL(@"library.detail.compatibility_profile")
                         message:profile.length > 0
                             ? MOSAICLF(@"library.detail.applied_profile_format", profile)
                             : MOSAICL(@"library.detail.no_profile_match")];
    }];
}

- (void)showAlertWithTitle:(NSString*)title message:(NSString*)message {
    UIAlertController* alert = [UIAlertController alertControllerWithTitle:title
                                                                   message:message
                                                            preferredStyle:UIAlertControllerStyleAlert];
    [alert addAction:[UIAlertAction actionWithTitle:MOSAICL(@"common.ok")
                                              style:UIAlertActionStyleDefault
                                            handler:nil]];
    [self presentViewController:alert animated:YES completion:nil];
}

- (void)hideBuildAOTButton {
    if (!self.buildAOTButton) {
        return;
    }
    [self.primaryStack removeArrangedSubview:self.buildAOTButton];
    [self.buildAOTButton removeFromSuperview];
    self.buildAOTButton = nil;
    self.runButton.enabled = YES;
}

- (void)shareTapped {
    NSURL* bundleURL = [MOSAICLibraryManager.sharedManager bundleURLForEntry:self.entry];
    UIActivityViewController* activity =
        [[UIActivityViewController alloc] initWithActivityItems:@[ bundleURL ]
                                          applicationActivities:nil];
    if (activity.popoverPresentationController != nil) {
        activity.popoverPresentationController.sourceView = self.view;
        activity.popoverPresentationController.sourceRect = self.view.bounds;
    }
    [self presentViewController:activity animated:YES completion:nil];
}

- (void)copyTapped {
    if (self.entry.bundleIdentifier.length > 0) {
        UIPasteboard.generalPasteboard.string = self.entry.bundleIdentifier;
    }
}

- (void)deleteTapped {
    UIAlertController* alert = [UIAlertController
        alertControllerWithTitle:MOSAICL(@"library.detail.delete_app")
                         message:[NSString stringWithFormat:
                             @"Vuoi rimuovere \"%@\" dalla libreria? Il bundle verrà "
                              "cancellato dal dispositivo.",
                             self.entry.name]
                  preferredStyle:UIAlertControllerStyleAlert];
    [alert addAction:[UIAlertAction actionWithTitle:MOSAICL(@"common.cancel")
                                              style:UIAlertActionStyleCancel
                                            handler:nil]];
    [alert addAction:[UIAlertAction actionWithTitle:MOSAICL(@"common.delete")
                                              style:UIAlertActionStyleDestructive
                                            handler:^(UIAlertAction* action) {
        (void)action;
        if (self.delegate) {
            [self.delegate detailSheet:self didRequestDelete:self.entry];
        }
    }]];
    [self presentViewController:alert animated:YES completion:nil];
}

@end

NS_ASSUME_NONNULL_END
