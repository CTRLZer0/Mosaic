#import "MosaicSettingsController.h"

#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>

#import "MosaicAppLogsController.h"
#import "MosaicCertificate.h"
#import "MosaicLibrary.h"
#import "MosaicLogManager.h"
#import "MosaicOptionPickerController.h"

NS_ASSUME_NONNULL_BEGIN

static NSString* const kTapActionKey = @"MOSAICTapAction";
static NSString* const kDragReorderKey = @"MOSAICDragReorder";
static NSString* const kLongPressMenuKey = @"MOSAICLongPressMenu";
static NSString* const kEditScreenRequestNotification = @"MOSAICEditScreenRequest";
static NSString* const kGitHubAvatarURL = @"https://avatars.githubusercontent.com/u/109359355?v=4";
static NSString* const kGitHubProfileURL = @"https://github.com/seregonwar";

/// Row kinds understood by the table view.
typedef NS_ENUM(NSInteger, MOSAICSettingsRowKind) {
    MOSAICSettingsRowKindValue = 0,
    MOSAICSettingsRowKindTapAction,
    MOSAICSettingsRowKindPush,
    MOSAICSettingsRowKindImport,
    MOSAICSettingsRowKindRemove,
    MOSAICSettingsRowKindExport,
    MOSAICSettingsRowKindDelete,
    MOSAICSettingsRowKindWeb,
    MOSAICSettingsRowKindBanner,
    MOSAICSettingsRowKindContributor,
    MOSAICSettingsRowKindLogsForApp,
    MOSAICSettingsRowKindSwitch,
    MOSAICSettingsRowKindAction,
};

@interface MosaicSettingsController () <UIDocumentPickerDelegate>
@property(nonatomic, assign) MOSAICSettingsCategory category;
@property(nonatomic, strong) NSArray<NSArray<NSDictionary*>*>* sections;
@property(nonatomic, strong, nullable) NSData* pendingCertificateData;
@property(nonatomic, strong) UIImage* bannerImage;
@property(nonatomic, strong, nullable) UIImage* contributorAvatar;
@end

@implementation MosaicSettingsController

- (instancetype)initWithCategory:(MOSAICSettingsCategory)category {
    self = [super initWithStyle:UITableViewStyleInsetGrouped];
    if (self) {
        _category = category;
    }
    return self;
}

- (instancetype)init {
    return [self initWithCategory:MOSAICSettingsCategoryInteraction];
}

- (void)viewDidLoad {
    [super viewDidLoad];
    self.title = [self titleForCategory:self.category];
    self.bannerImage = [UIImage imageNamed:@"credits-banner"];
    [self rebuildSections];
    [self loadContributorAvatar];
}

- (void)viewWillAppear:(BOOL)animated {
    [super viewWillAppear:animated];
    // Logs can change while the user is away; refresh so the crash count and
    // session list stay current.
    [self rebuildSections];
}

- (NSString*)titleForCategory:(MOSAICSettingsCategory)category {
    switch (category) {
        case MOSAICSettingsCategoryInteraction: return @"Interazione";
        case MOSAICSettingsCategoryExecution: return @"Esecuzione";
        case MOSAICSettingsCategoryCertificate: return @"Certificato di firma";
        case MOSAICSettingsCategoryInfo: return @"Informazioni";
        case MOSAICSettingsCategoryLibrary: return @"Libreria";
        case MOSAICSettingsCategoryLogs: return @"Log e crash";
        case MOSAICSettingsCategoryCredits: return @"Crediti";
    }
}

- (void)rebuildSections {
    MOSAICLibraryManager* manager = MOSAICLibraryManager.sharedManager;
    uint64_t totalSize = [manager totalLibrarySize];

    NSString* certificateValue = MOSAICCertificateDescription() ?: @"Nessuno";
    NSMutableArray* certificateSection = [NSMutableArray array];
    [certificateSection addObject:@{
        @"title" : @"Certificato di firma",
        @"value" : certificateValue,
        @"kind" : @(MOSAICSettingsRowKindValue),
    }];
    [certificateSection addObject:@{
        @"title" : @"Importa certificato…",
        @"value" : @"",
        @"kind" : @(MOSAICSettingsRowKindImport),
    }];
    if (MOSAICCertificateSourceActive() == MOSAICCertificateSourceImported) {
        [certificateSection addObject:@{
            @"title" : @"Rimuovi certificato importato",
            @"value" : @"",
            @"kind" : @(MOSAICSettingsRowKindRemove),
        }];
    }

    MOSAICLogManager* logs = MOSAICLogManager.sharedManager;
    NSMutableArray* logSection = [NSMutableArray array];
    NSArray<NSString*>* appNames = logs.appNames;
    if (appNames.count == 0) {
        [logSection addObject:@{
            @"title" : @"Nessun log registrato",
            @"value" : @"",
            @"kind" : @(MOSAICSettingsRowKindValue),
        }];
    } else {
        for (NSString* appName in appNames) {
            NSArray<MOSAICLogSession*>* appSessions = [logs sessionsForApp:appName];
            NSInteger crashCount = 0;
            for (MOSAICLogSession* session in appSessions) {
                if (session.crashed) {
                    crashCount += 1;
                }
            }
            NSMutableString* value = [NSMutableString stringWithFormat:@"%lu session%@",
                (unsigned long)appSessions.count,
                appSessions.count == 1 ? @"" : @"i"];
            if (crashCount > 0) {
                [value appendFormat:@" · %ld crash", (long)crashCount];
            }
            [logSection addObject:@{
                @"title" : appName,
                @"value" : value,
                @"kind" : @(MOSAICSettingsRowKindLogsForApp),
                @"appName" : appName,
            }];
        }
    }

    NSMutableArray* creditsSection = [NSMutableArray array];
    [creditsSection addObject:@{
        @"title" : @"",
        @"value" : @"",
        @"kind" : @(MOSAICSettingsRowKindBanner),
    }];
    [creditsSection addObject:@{
        @"title" : @"@seregonwar",
        @"value" : @"Creatore e mantenitore",
        @"kind" : @(MOSAICSettingsRowKindContributor),
        @"url" : kGitHubProfileURL,
    }];
    [creditsSection addObject:@{
        @"title" : @"Progetto open source",
        @"value" : @"© 2026 seregonwar — codice rilasciato sotto licenza open source.",
        @"kind" : @(MOSAICSettingsRowKindValue),
    }];

    NSInteger tapAction = [NSUserDefaults.standardUserDefaults integerForKey:kTapActionKey];
    NSUserDefaults* defaults = NSUserDefaults.standardUserDefaults;
    NSMutableArray* interactionSection = [NSMutableArray array];
    [interactionSection addObject:@{
        @"title" : @"Tocco su un'app",
        @"value" : tapAction == 1 ? @"Mostra dettagli" : @"Apri subito",
        @"kind" : @(MOSAICSettingsRowKindTapAction),
    }];
    [interactionSection addObject:@{
        @"title" : @"Riordina con trascinamento",
        @"value" : @"",
        @"key" : kDragReorderKey,
        @"default" : @YES,
        @"kind" : @(MOSAICSettingsRowKindSwitch),
    }];
    [interactionSection addObject:@{
        @"title" : @"Menu al tocco prolungato",
        @"value" : @"",
        @"key" : kLongPressMenuKey,
        @"default" : @YES,
        @"kind" : @(MOSAICSettingsRowKindSwitch),
    }];
    [interactionSection addObject:@{
        @"title" : @"Modifica schermata",
        @"value" : @"",
        @"kind" : @(MOSAICSettingsRowKindAction),
    }];
    (void)defaults;

    self.sections = @[
        interactionSection,
        @[
            @{
                @"title" : @"Runtime",
                @"value" : @"AOT — immagini ARM64 preparate in anticipo",
                @"kind" : @(MOSAICSettingsRowKindValue),
            },
        ],
        certificateSection,
        @[
            @{ @"title" : @"Bundle host", @"value" : @"dev.mosaic.Mobile",
               @"kind" : @(MOSAICSettingsRowKindValue) },
            @{ @"title" : @"Architetture", @"value" : @"arm64 / arm64e",
               @"kind" : @(MOSAICSettingsRowKindValue) },
            @{ @"title" : @"iOS richiesto", @"value" : @"17.0+",
               @"kind" : @(MOSAICSettingsRowKindValue) },
        ],
        @[
            @{
                @"title" : @"App nella libreria",
                @"value" : [NSString stringWithFormat:@"%lu", (unsigned long)manager.apps.count],
                @"kind" : @(MOSAICSettingsRowKindValue),
            },
            @{
                @"title" : @"Spazio occupato",
                @"value" : [MOSAICLibraryManager formattedSize:totalSize],
                @"kind" : @(MOSAICSettingsRowKindValue),
            },
        ],
        logSection,
        creditsSection,
    ];
    [self.tableView reloadData];
}

#pragma mark - Table view

- (NSInteger)numberOfSectionsInTableView:(UITableView*)tableView {
    return 1;
}

- (nullable NSString*)tableView:(UITableView*)tableView titleForFooterInSection:(NSInteger)section {
    (void)tableView;
    (void)section;
    switch (self.category) {
        case MOSAICSettingsCategoryInteraction:
            return @"Scegli come vuoi interagire con le icone della schermata "
                   @"home: aprire subito l'app oppure mostrare prima i dettagli.";
        case MOSAICSettingsCategoryExecution:
            return @"Mosaic esegue le app con immagini AOT ARM64 preparate in "
                   @"anticipo: nessun JIT, nessun debugger richiesto.";
        case MOSAICSettingsCategoryCertificate:
            return @"I guest vengono firmati on-device con questo certificato "
                   @"(lo stesso dell'host) per poter essere eseguiti senza "
                   @"debugger. Puoi importarlo dalle impostazioni oppure "
                   @"installare l'app con il certificato già integrato.";
        case MOSAICSettingsCategoryInfo:
            return @"Mosaic è un runtime per eseguire applicazioni macOS non "
                   @"modificate sul tuo iPad, partendo dal framework AppKit.";
        case MOSAICSettingsCategoryLibrary:
            return @"Le app importate vivono nella cartella Applicazioni di "
                   @"Mosaic. I dati di utilizzo vengono aggiornati a ogni avvio.";
        case MOSAICSettingsCategoryLogs:
            return [NSString stringWithFormat:
                @"I log di ogni avvio vengono salvati qui, divisi per app. "
                @"Se un guest crasha l'host, la sessione viene segnalata come "
                @"crash (%ld rilevati).",
                (long)MOSAICLogManager.sharedManager.crashCount];
        case MOSAICSettingsCategoryCredits:
            return @"Grazie per usare Mosaic. Il progetto è open source: "
                   @"segnalazioni, idee e contributi sono benvenuti.";
    }
}

- (NSInteger)tableView:(UITableView*)tableView numberOfRowsInSection:(NSInteger)section {
    (void)tableView;
    (void)section;
    return (NSInteger)self.sections[(NSInteger)self.category].count;
}

- (CGFloat)tableView:(UITableView*)tableView heightForRowAtIndexPath:(NSIndexPath*)indexPath {
    (void)tableView;
    NSDictionary* item = self.sections[(NSInteger)self.category][indexPath.row];
    MOSAICSettingsRowKind kind = (MOSAICSettingsRowKind)[item[@"kind"] integerValue];
    if (kind == MOSAICSettingsRowKindBanner) {
        return 140;
    }
    if (kind == MOSAICSettingsRowKindContributor) {
        return 72;
    }
    return UITableViewAutomaticDimension;
}

- (UITableViewCell*)tableView:(UITableView*)tableView
        cellForRowAtIndexPath:(NSIndexPath*)indexPath {
    NSDictionary* item = self.sections[(NSInteger)self.category][indexPath.row];
    MOSAICSettingsRowKind kind = (MOSAICSettingsRowKind)[item[@"kind"] integerValue];

    if (kind == MOSAICSettingsRowKindBanner) {
        static NSString* bannerID = @"BannerCell";
        UITableViewCell* cell = [tableView dequeueReusableCellWithIdentifier:bannerID];
        if (!cell) {
            cell = [[UITableViewCell alloc] initWithStyle:UITableViewCellStyleDefault
                                          reuseIdentifier:bannerID];
            cell.selectionStyle = UITableViewCellSelectionStyleNone;
            UIImageView* banner = [[UIImageView alloc] initWithFrame:CGRectZero];
            banner.translatesAutoresizingMaskIntoConstraints = NO;
            banner.contentMode = UIViewContentModeScaleAspectFit;
            banner.tag = 42;
            [cell.contentView addSubview:banner];
            [NSLayoutConstraint activateConstraints:@[
                [banner.topAnchor constraintEqualToAnchor:cell.contentView.topAnchor constant:8],
                [banner.bottomAnchor constraintEqualToAnchor:cell.contentView.bottomAnchor constant:-8],
                [banner.leadingAnchor constraintEqualToAnchor:cell.contentView.leadingAnchor constant:16],
                [banner.trailingAnchor constraintEqualToAnchor:cell.contentView.trailingAnchor constant:-16],
            ]];
        }
        UIImageView* banner = [cell.contentView viewWithTag:42];
        banner.image = self.bannerImage;
        return cell;
    }

    if (kind == MOSAICSettingsRowKindContributor) {
        static NSString* contributorID = @"ContributorCell";
        UITableViewCell* cell = [tableView dequeueReusableCellWithIdentifier:contributorID];
        if (!cell) {
            cell = [[UITableViewCell alloc] initWithStyle:UITableViewCellStyleSubtitle
                                          reuseIdentifier:contributorID];
            cell.selectionStyle = UITableViewCellSelectionStyleDefault;
            cell.accessoryType = UITableViewCellAccessoryDisclosureIndicator;
        }
        // The avatar goes through cell.imageView so the labels are pushed to
        // the right of the round image (never on top of it).
        UIImage* avatar =
            self.contributorAvatar ?: [UIImage systemImageNamed:@"person.crop.circle.fill"];
        cell.imageView.image = avatar;
        cell.imageView.contentMode = UIViewContentModeScaleAspectFill;
        cell.imageView.layer.cornerRadius = 22;
        cell.imageView.layer.cornerCurve = kCACornerCurveContinuous;
        cell.imageView.clipsToBounds = YES;
        cell.imageView.backgroundColor = UIColor.secondarySystemBackgroundColor;
        cell.textLabel.text = item[@"title"];
        cell.textLabel.font = [UIFont preferredFontForTextStyle:UIFontTextStyleHeadline];
        cell.detailTextLabel.text = item[@"value"];
        cell.detailTextLabel.font = [UIFont preferredFontForTextStyle:UIFontTextStyleSubheadline];
        cell.detailTextLabel.textColor = UIColor.secondaryLabelColor;
        return cell;
    }

    if (kind == MOSAICSettingsRowKindLogsForApp) {
        static NSString* appLogsCellID = @"AppLogsCell";
        UITableViewCell* cell = [tableView dequeueReusableCellWithIdentifier:appLogsCellID];
        if (!cell) {
            cell = [[UITableViewCell alloc] initWithStyle:UITableViewCellStyleSubtitle
                                          reuseIdentifier:appLogsCellID];
            cell.selectionStyle = UITableViewCellSelectionStyleDefault;
            cell.accessoryType = UITableViewCellAccessoryDisclosureIndicator;
        }
        // App icon from the library when the app is still installed, otherwise
        // a generic placeholder.
        NSString* appName = item[@"appName"];
        MOSAICLibraryManager* libManager = MOSAICLibraryManager.sharedManager;
        UIImage* icon = nil;
        for (MOSAICLibraryEntry* entry in libManager.apps) {
            if ([entry.name isEqualToString:appName]) {
                icon = [libManager iconForEntry:entry];
                break;
            }
        }
        cell.imageView.image = icon ?: [UIImage systemImageNamed:@"app.badge"];
        cell.imageView.contentMode = UIViewContentModeScaleAspectFill;
        cell.imageView.layer.cornerRadius = 10;
        cell.imageView.layer.cornerCurve = kCACornerCurveContinuous;
        cell.imageView.clipsToBounds = YES;
        cell.imageView.backgroundColor = UIColor.secondarySystemBackgroundColor;
        cell.textLabel.text = item[@"title"];
        cell.textLabel.font = [UIFont preferredFontForTextStyle:UIFontTextStyleHeadline];
        cell.detailTextLabel.text = item[@"value"];
        cell.detailTextLabel.font = [UIFont preferredFontForTextStyle:UIFontTextStyleSubheadline];
        cell.detailTextLabel.textColor = UIColor.secondaryLabelColor;
        return cell;
    }

    if (kind == MOSAICSettingsRowKindSwitch) {
        static NSString* switchCellID = @"SwitchCell";
        UITableViewCell* cell = [tableView dequeueReusableCellWithIdentifier:switchCellID];
        if (!cell) {
            cell = [[UITableViewCell alloc] initWithStyle:UITableViewCellStyleDefault
                                          reuseIdentifier:switchCellID];
            cell.selectionStyle = UITableViewCellSelectionStyleNone;
            UISwitch* toggle = [[UISwitch alloc] initWithFrame:CGRectZero];
            toggle.tag = 81;
            [cell.contentView addSubview:toggle];
            toggle.translatesAutoresizingMaskIntoConstraints = NO;
            [NSLayoutConstraint activateConstraints:@[
                [toggle.trailingAnchor constraintEqualToAnchor:cell.contentView.trailingAnchor constant:-16],
                [toggle.centerYAnchor constraintEqualToAnchor:cell.contentView.centerYAnchor],
            ]];
        }
        cell.textLabel.text = item[@"title"];
        UISwitch* toggle = [cell.contentView viewWithTag:81];
        NSUserDefaults* defaults = NSUserDefaults.standardUserDefaults;
        BOOL on = [defaults objectForKey:item[@"key"]]
            ? [defaults boolForKey:item[@"key"]]
            : [item[@"default"] boolValue];
        toggle.on = on;
        [toggle removeTarget:nil action:NULL forControlEvents:UIControlEventValueChanged];
        [toggle addTarget:self action:@selector(switchChanged:)
        forControlEvents:UIControlEventValueChanged];
        cell.accessoryType = UITableViewCellAccessoryNone;
        return cell;
    }

    static NSString* cellID = @"SettingsCell";
    UITableViewCell* cell = [tableView dequeueReusableCellWithIdentifier:cellID];
    if (!cell) {
        cell = [[UITableViewCell alloc] initWithStyle:UITableViewCellStyleValue1
                                      reuseIdentifier:cellID];
    }
    cell.textLabel.text = item[@"title"];
    cell.detailTextLabel.text = item[@"value"];
    cell.detailTextLabel.adjustsFontSizeToFitWidth = YES;
    cell.accessoryType = UITableViewCellAccessoryNone;
    cell.selectionStyle = UITableViewCellSelectionStyleNone;
    cell.textLabel.textColor = UIColor.labelColor;

    switch (kind) {
        case MOSAICSettingsRowKindTapAction:
            cell.selectionStyle = UITableViewCellSelectionStyleDefault;
            cell.accessoryType = UITableViewCellAccessoryDisclosureIndicator;
            break;
        case MOSAICSettingsRowKindPush:
        case MOSAICSettingsRowKindExport:
        case MOSAICSettingsRowKindWeb:
            cell.selectionStyle = UITableViewCellSelectionStyleDefault;
            cell.accessoryType = UITableViewCellAccessoryDisclosureIndicator;
            break;
        case MOSAICSettingsRowKindImport:
            cell.selectionStyle = UITableViewCellSelectionStyleDefault;
            cell.accessoryType = UITableViewCellAccessoryDisclosureIndicator;
            cell.textLabel.textColor = self.view.tintColor;
            break;
        case MOSAICSettingsRowKindAction:
            cell.selectionStyle = UITableViewCellSelectionStyleDefault;
            cell.accessoryType = UITableViewCellAccessoryNone;
            cell.textLabel.textColor = self.view.tintColor;
            break;
        case MOSAICSettingsRowKindRemove:
        case MOSAICSettingsRowKindDelete:
            cell.selectionStyle = UITableViewCellSelectionStyleDefault;
            cell.textLabel.textColor = [UIColor systemRedColor];
            break;
        default:
            break;
    }
    return cell;
}

- (void)switchChanged:(UISwitch*)sender {
    // Find which row the switch belongs to and persist its key.
    UIView* view = sender.superview;
    UITableViewCell* cell = nil;
    while (view) {
        if ([view isKindOfClass:UITableViewCell.class]) {
            cell = (UITableViewCell*)view;
            break;
        }
        view = view.superview;
    }
    NSIndexPath* indexPath = cell ? [self.tableView indexPathForCell:cell] : nil;
    if (indexPath == nil) {
        return;
    }
    NSDictionary* item = self.sections[(NSInteger)self.category][indexPath.row];
    if ([item[@"kind"] integerValue] == MOSAICSettingsRowKindSwitch) {
        [NSUserDefaults.standardUserDefaults setBool:sender.on forKey:item[@"key"]];
    }
}

- (void)tableView:(UITableView*)tableView didSelectRowAtIndexPath:(NSIndexPath*)indexPath {
    [tableView deselectRowAtIndexPath:indexPath animated:YES];
    NSDictionary* item = self.sections[(NSInteger)self.category][indexPath.row];
    MOSAICSettingsRowKind kind = (MOSAICSettingsRowKind)[item[@"kind"] integerValue];
    switch (kind) {
        case MOSAICSettingsRowKindTapAction:
            [self promptTapAction];
            break;
        case MOSAICSettingsRowKindAction:
            [self requestEditScreen];
            break;
        case MOSAICSettingsRowKindImport:
            [self presentCertificatePicker];
            break;
        case MOSAICSettingsRowKindRemove:
            MOSAICRemoveImportedCertificate();
            [self rebuildSections];
            break;
        case MOSAICSettingsRowKindLogsForApp: {
            MosaicAppLogsController* logsController =
                [[MosaicAppLogsController alloc] initWithAppName:item[@"appName"]];
            [self.navigationController pushViewController:logsController animated:YES];
            break;
        }
        case MOSAICSettingsRowKindExport:
            [self exportLogSession:item[@"session"]];
            break;
        case MOSAICSettingsRowKindWeb:
        case MOSAICSettingsRowKindContributor:
            [self openURL:item[@"url"] ?: kGitHubProfileURL];
            break;
        default:
            break;
    }
}

#pragma mark - Interaction

- (void)promptTapAction {
    NSInteger current = [NSUserDefaults.standardUserDefaults integerForKey:kTapActionKey];
    UIAlertController* alert = [UIAlertController
        alertControllerWithTitle:@"Tocco su un'app"
                         message:@"Scegli cosa succede quando tocchi un'icona."
                  preferredStyle:UIAlertControllerStyleActionSheet];
    [alert addAction:[UIAlertAction actionWithTitle:@"Apri subito"
                                              style:UIAlertActionStyleDefault
                                            handler:^(UIAlertAction* action) {
        (void)action;
        [NSUserDefaults.standardUserDefaults setInteger:0 forKey:kTapActionKey];
        [self rebuildSections];
    }]];
    [alert addAction:[UIAlertAction actionWithTitle:@"Mostra dettagli"
                                              style:UIAlertActionStyleDefault
                                            handler:^(UIAlertAction* action) {
        (void)action;
        [NSUserDefaults.standardUserDefaults setInteger:1 forKey:kTapActionKey];
        [self rebuildSections];
    }]];
    MosaicOptionPickerController* picker =
        [[MosaicOptionPickerController alloc] initWithTitle:@"Tocco su un'app"
                                                    options:@[ @"Apri subito", @"Mostra dettagli" ]
                                              selectedIndex:current
                                                   onSelect:^(NSInteger index) {
        [NSUserDefaults.standardUserDefaults setInteger:index forKey:kTapActionKey];
        [self rebuildSections];
    }];
    [self.navigationController pushViewController:picker animated:YES];
}

- (void)requestEditScreen {
    // Dismiss settings and ask the grid to enter the jiggle/edit mode.
    [[NSNotificationCenter defaultCenter]
        postNotificationName:kEditScreenRequestNotification object:nil];
    [self.splitViewController dismissViewControllerAnimated:YES completion:nil];
}

#pragma mark - Crash logs

- (void)exportLogSession:(MOSAICLogSession*)session {
    NSURL* url = [MOSAICLogManager.sharedManager exportURLForSession:session];
    if (url == nil) {
        [self showAlertWithTitle:@"Esportazione fallita"
                         message:@"Impossibile preparare il file di log."];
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

#pragma mark - Credits

- (void)loadContributorAvatar {
    NSURL* url = [NSURL URLWithString:kGitHubAvatarURL];
    if (url == nil) {
        return;
    }
    __weak __typeof__(self) weakSelf = self;
    NSURLSessionDataTask* task = [NSURLSession.sharedSession
        dataTaskWithURL:url
      completionHandler:^(NSData* _Nullable data, NSURLResponse* _Nullable response,
                          NSError* _Nullable error) {
        (void)response;
        UIImage* image = nil;
        if (error == nil && data.length > 0) {
            image = [UIImage imageWithData:data];
        }
        dispatch_async(dispatch_get_main_queue(), ^{
            __strong __typeof__(self) strongSelf = weakSelf;
            if (strongSelf == nil) {
                return;
            }
            if (image != nil) {
                strongSelf.contributorAvatar = [strongSelf squareAvatarImage:image];
                [strongSelf.tableView reloadData];
            }
        });
    }];
    [task resume];
}

- (UIImage*)squareAvatarImage:(UIImage*)image {
    UIGraphicsImageRenderer* renderer =
        [[UIGraphicsImageRenderer alloc] initWithSize:CGSizeMake(44, 44)];
    return [renderer imageWithActions:^(UIGraphicsImageRendererContext* context) {
        [image drawInRect:CGRectMake(0, 0, 44, 44)];
    }];
}

- (void)openURL:(NSString*)urlString {
    NSURL* url = [NSURL URLWithString:urlString];
    if (url == nil) {
        return;
    }
    [UIApplication.sharedApplication openURL:url options:@{} completionHandler:nil];
}

#pragma mark - Certificate import

- (void)presentCertificatePicker {
    UIDocumentPickerViewController* picker = [[UIDocumentPickerViewController alloc]
        initForOpeningContentTypes:@[
            [UTType typeWithIdentifier:@"com.apple.pkcs12"],
            UTTypeData,
        ]];
    picker.delegate = self;
    picker.allowsMultipleSelection = NO;
    [self presentViewController:picker animated:YES completion:nil];
}

- (void)documentPicker:(UIDocumentPickerViewController*)controller
    didPickDocumentsAtURLs:(NSArray<NSURL*>*)urls {
    (void)controller;
    NSURL* url = urls.firstObject;
    if (url == nil) {
        return;
    }
    BOOL accessed = [url startAccessingSecurityScopedResource];
    NSData* data = [NSData dataWithContentsOfURL:url];
    if (accessed) {
        [url stopAccessingSecurityScopedResource];
    }
    if (data == nil) {
        [self showAlertWithTitle:@"Importazione fallita"
                         message:@"Impossibile leggere il file selezionato."];
        return;
    }
    self.pendingCertificateData = data;
    [self promptForPassword];
}

- (void)promptForPassword {
    UIAlertController* alert = [UIAlertController
        alertControllerWithTitle:@"Password del certificato"
                         message:@"Inserisci la password del file .p12."
                  preferredStyle:UIAlertControllerStyleAlert];
    [alert addTextFieldWithConfigurationHandler:^(UITextField* textField) {
        textField.secureTextEntry = YES;
        textField.placeholder = @"Password";
        textField.autocapitalizationType = UITextAutocapitalizationTypeNone;
    }];
    [alert addAction:[UIAlertAction actionWithTitle:@"Annulla" style:UIAlertActionStyleCancel
                                            handler:nil]];
    [alert addAction:[UIAlertAction actionWithTitle:@"Importa" style:UIAlertActionStyleDefault
        handler:^(UIAlertAction* action) {
            (void)action;
            NSString* password = alert.textFields.firstObject.text ?: @"";
            [self importPendingCertificateWithPassword:password];
        }]];
    [self presentViewController:alert animated:YES completion:nil];
}

- (void)importPendingCertificateWithPassword:(NSString*)password {
    NSData* data = self.pendingCertificateData;
    self.pendingCertificateData = nil;
    if (data == nil) {
        return;
    }
    NSError* error = nil;
    if (MOSAICImportCertificate(data, password, &error)) {
        [self showAlertWithTitle:@"Certificato importato"
                         message:@"I guest verranno firmati con questo certificato."];
    } else {
        [self showAlertWithTitle:@"Importazione fallita"
                         message:error.localizedDescription ?: @"Errore sconosciuto."];
    }
    [self rebuildSections];
}

- (void)showAlertWithTitle:(NSString*)title message:(NSString*)message {
    UIAlertController* alert = [UIAlertController alertControllerWithTitle:title
                                                                   message:message
                                                            preferredStyle:UIAlertControllerStyleAlert];
    [alert addAction:[UIAlertAction actionWithTitle:@"OK" style:UIAlertActionStyleDefault
                                            handler:nil]];
    [self presentViewController:alert animated:YES completion:nil];
}

@end

NS_ASSUME_NONNULL_END
