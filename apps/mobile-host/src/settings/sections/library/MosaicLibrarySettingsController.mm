/*
 * Mosaic — per-application library management settings.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: one-row-per-app library browser plus per-app AOT/cache/data lifecycle.
 * Changelog:
 * - 2026-08-29: keep the per-app header aligned with the visible split-view pane.
 * - 2026-08-29: add app list, detailed maintenance page and safe async operations.
 */
#import "MosaicLibrarySettingsController.h"

#import "MosaicLibrary.h"
#import "MosaicRuntime.h"

NS_ASSUME_NONNULL_BEGIN

static uint64_t MOSAICDirectorySizeAtURL(NSURL* url) {
    if (url == nil || ![NSFileManager.defaultManager fileExistsAtPath:url.path]) return 0;
    NSNumber* isDirectory = nil;
    [url getResourceValue:&isDirectory forKey:NSURLIsDirectoryKey error:nil];
    if (!isDirectory.boolValue) {
        NSNumber* size = nil;
        [url getResourceValue:&size forKey:NSURLFileSizeKey error:nil];
        return size.unsignedLongLongValue;
    }

    uint64_t total = 0;
    NSDirectoryEnumerator<NSURL*>* enumerator =
        [NSFileManager.defaultManager enumeratorAtURL:url
                           includingPropertiesForKeys:@[ NSURLFileSizeKey, NSURLIsDirectoryKey ]
                                              options:NSDirectoryEnumerationSkipsHiddenFiles
                                         errorHandler:nil];
    for (NSURL* child in enumerator) {
        NSNumber* childIsDirectory = nil;
        [child getResourceValue:&childIsDirectory forKey:NSURLIsDirectoryKey error:nil];
        if (childIsDirectory.boolValue) continue;
        NSNumber* size = nil;
        [child getResourceValue:&size forKey:NSURLFileSizeKey error:nil];
        total += size.unsignedLongLongValue;
    }
    return total;
}

static NSString* MOSAICAOTPathForEntry(MOSAICLibraryEntry* entry) {
    NSString* bundle = [MOSAICLibraryManager.sharedManager bundleURLForEntry:entry].path;
    return [bundle stringByAppendingPathComponent:@"Contents/Resources/Mosaic/main.aot"];
}

#pragma mark - Per-app detail

@interface MosaicLibraryAppSettingsController : UITableViewController
@property(nonatomic, strong) MOSAICLibraryEntry* entry;
@property(nonatomic, strong) UIImageView* iconView;
@property(nonatomic, strong) UILabel* nameLabel;
@property(nonatomic, strong) UILabel* subtitleLabel;
@property(nonatomic, strong) UILabel* statusBadge;
@property(nonatomic, strong) NSLayoutConstraint* headerLeadingConstraint;
@property(nonatomic, strong) NSLayoutConstraint* headerTrailingConstraint;
@property(nonatomic, copy, nullable) NSString* architecture;
@property(nonatomic, assign) uint64_t bundleSize;
@property(nonatomic, assign) uint64_t appDataSize;
@property(nonatomic, assign) uint64_t cacheSize;
@property(nonatomic, assign) NSUInteger metricGeneration;
@property(nonatomic, assign) BOOL operationInFlight;
@end

@implementation MosaicLibraryAppSettingsController

- (instancetype)initWithEntry:(MOSAICLibraryEntry*)entry {
    self = [super initWithStyle:UITableViewStyleInsetGrouped];
    if (self) _entry = entry;
    return self;
}

- (void)viewDidLoad {
    [super viewDidLoad];
    self.title = self.entry.name ?: @"Applicazione";
    [self buildHeader];
    [self refreshPresentation];
}

- (void)viewWillAppear:(BOOL)animated {
    [super viewWillAppear:animated];
    [self refreshPresentation];
}

- (void)viewDidLayoutSubviews {
    [super viewDidLayoutSubviews];

    UIView* header = self.tableView.tableHeaderView;
    if (header == nil) return;

    // UITableView does not automatically resize a tableHeaderView that was
    // created before the split-view secondary column received its final
    // width. Keep the custom header synchronized with the table bounds.
    CGFloat width = self.tableView.bounds.size.width;
    if (width > 0.0 && fabs(header.frame.size.width - width) >= 0.5) {
        CGRect frame = header.frame;
        frame.size.width = width;
        header.frame = frame;
        self.tableView.tableHeaderView = header;
    }

    // In overlay/beside split-view states the table keeps its full width while
    // inset-grouped sections move inside the safe area. A tableHeaderView does
    // not inherit that horizontal inset, so its icon and labels would remain
    // under the Settings sidebar. Mirror the current table safe-area insets so
    // the app identity stays aligned with the visible grouped content.
    UIEdgeInsets safeInsets = self.tableView.safeAreaInsets;
    CGFloat leading = 22.0 + MAX(0.0, safeInsets.left);
    CGFloat trailing = -(22.0 + MAX(0.0, safeInsets.right));
    if (fabs(self.headerLeadingConstraint.constant - leading) >= 0.5) {
        self.headerLeadingConstraint.constant = leading;
    }
    if (fabs(self.headerTrailingConstraint.constant - trailing) >= 0.5) {
        self.headerTrailingConstraint.constant = trailing;
    }
}

- (void)buildHeader {
    UIView* header = [[UIView alloc] initWithFrame:CGRectMake(0, 0, 1, 126.0)];
    header.autoresizingMask = UIViewAutoresizingFlexibleWidth;

    self.iconView = [[UIImageView alloc] initWithFrame:CGRectZero];
    self.iconView.translatesAutoresizingMaskIntoConstraints = NO;
    self.iconView.contentMode = UIViewContentModeScaleAspectFill;
    self.iconView.clipsToBounds = YES;
    self.iconView.layer.cornerRadius = 18.0;
    self.iconView.layer.cornerCurve = kCACornerCurveContinuous;
    [header addSubview:self.iconView];

    self.nameLabel = [[UILabel alloc] initWithFrame:CGRectZero];
    self.nameLabel.translatesAutoresizingMaskIntoConstraints = NO;
    self.nameLabel.font = [UIFont preferredFontForTextStyle:UIFontTextStyleTitle2];
    self.nameLabel.adjustsFontForContentSizeCategory = YES;
    self.nameLabel.numberOfLines = 1;
    [header addSubview:self.nameLabel];

    self.subtitleLabel = [[UILabel alloc] initWithFrame:CGRectZero];
    self.subtitleLabel.translatesAutoresizingMaskIntoConstraints = NO;
    self.subtitleLabel.font = [UIFont preferredFontForTextStyle:UIFontTextStyleSubheadline];
    self.subtitleLabel.textColor = UIColor.secondaryLabelColor;
    self.subtitleLabel.adjustsFontForContentSizeCategory = YES;
    self.subtitleLabel.numberOfLines = 2;
    [header addSubview:self.subtitleLabel];

    self.statusBadge = [[UILabel alloc] initWithFrame:CGRectZero];
    self.statusBadge.translatesAutoresizingMaskIntoConstraints = NO;
    self.statusBadge.font = [UIFont systemFontOfSize:12.0 weight:UIFontWeightSemibold];
    self.statusBadge.textAlignment = NSTextAlignmentCenter;
    self.statusBadge.layer.cornerRadius = 11.0;
    self.statusBadge.layer.masksToBounds = YES;
    [header addSubview:self.statusBadge];

    self.headerLeadingConstraint =
        [self.iconView.leadingAnchor constraintEqualToAnchor:header.leadingAnchor constant:22.0];
    self.headerTrailingConstraint =
        [self.nameLabel.trailingAnchor constraintEqualToAnchor:header.trailingAnchor constant:-22.0];

    [NSLayoutConstraint activateConstraints:@[
        self.headerLeadingConstraint,
        [self.iconView.centerYAnchor constraintEqualToAnchor:header.centerYAnchor],
        [self.iconView.widthAnchor constraintEqualToConstant:76.0],
        [self.iconView.heightAnchor constraintEqualToConstant:76.0],

        [self.nameLabel.leadingAnchor constraintEqualToAnchor:self.iconView.trailingAnchor constant:16.0],
        self.headerTrailingConstraint,
        [self.nameLabel.topAnchor constraintEqualToAnchor:self.iconView.topAnchor constant:4.0],

        [self.subtitleLabel.leadingAnchor constraintEqualToAnchor:self.nameLabel.leadingAnchor],
        [self.subtitleLabel.trailingAnchor constraintEqualToAnchor:self.nameLabel.trailingAnchor],
        [self.subtitleLabel.topAnchor constraintEqualToAnchor:self.nameLabel.bottomAnchor constant:3.0],

        [self.statusBadge.leadingAnchor constraintEqualToAnchor:self.nameLabel.leadingAnchor],
        [self.statusBadge.topAnchor constraintEqualToAnchor:self.subtitleLabel.bottomAnchor constant:8.0],
        [self.statusBadge.heightAnchor constraintEqualToConstant:22.0],
        [self.statusBadge.widthAnchor constraintGreaterThanOrEqualToConstant:86.0],
    ]];

    self.tableView.tableHeaderView = header;
}

- (void)refreshPresentation {
    self.iconView.image = [MOSAICLibraryManager.sharedManager iconForEntry:self.entry];
    self.nameLabel.text = self.entry.name ?: @"Applicazione";
    NSMutableArray<NSString*>* subtitle = [NSMutableArray array];
    if (self.entry.version.length > 0) {
        [subtitle addObject:[@"Versione " stringByAppendingString:self.entry.version]];
    }
    if (self.entry.bundleIdentifier.length > 0) [subtitle addObject:self.entry.bundleIdentifier];
    self.subtitleLabel.text = subtitle.count > 0 ? [subtitle componentsJoinedByString:@" • "] : @"Bundle importato";
    [self updateAOTBadge];
    [self beginMetricRefresh];
    [self.tableView reloadData];
}

- (void)updateAOTBadge {
    BOOL ready = [MOSAICLibraryManager.sharedManager isAOTReady:self.entry];
    self.statusBadge.text = ready ? @"  AOT pronta  " : @"  AOT da generare  ";
    self.statusBadge.textColor = ready ? UIColor.systemGreenColor : UIColor.systemOrangeColor;
    self.statusBadge.backgroundColor = [self.statusBadge.textColor colorWithAlphaComponent:0.13];
}

- (NSArray<NSURL*>*)cacheURLs {
    NSURL* data = [MOSAICLibraryManager.sharedManager appDataDirectoryForEntry:self.entry create:NO];
    if (data == nil) return @[];
    return @[
        [data URLByAppendingPathComponent:@"Library/Caches" isDirectory:YES],
        [data URLByAppendingPathComponent:@"Caches" isDirectory:YES],
        [data URLByAppendingPathComponent:@"tmp" isDirectory:YES],
    ];
}

- (void)beginMetricRefresh {
    self.metricGeneration += 1;
    NSUInteger generation = self.metricGeneration;
    MOSAICLibraryEntry* entry = self.entry;
    NSArray<NSURL*>* cacheURLs = [self cacheURLs];
    NSURL* dataURL = [MOSAICLibraryManager.sharedManager appDataDirectoryForEntry:entry create:NO];
    NSString* bundlePath = [MOSAICLibraryManager.sharedManager bundleURLForEntry:entry].path;

    dispatch_async(dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{
        uint64_t bundleSize = [MOSAICLibraryManager.sharedManager bundleSizeForEntry:entry];
        uint64_t appDataSize = MOSAICDirectorySizeAtURL(dataURL);
        uint64_t cacheSize = 0;
        for (NSURL* url in cacheURLs) cacheSize += MOSAICDirectorySizeAtURL(url);
        NSString* architecture = MOSAICDetectArchitecture(bundlePath);
        dispatch_async(dispatch_get_main_queue(), ^{
            if (generation != self.metricGeneration) return;
            self.bundleSize = bundleSize;
            self.appDataSize = appDataSize;
            self.cacheSize = cacheSize;
            self.architecture = architecture;
            [self.tableView reloadData];
        });
    });
}

#pragma mark - Table

- (NSInteger)numberOfSectionsInTableView:(UITableView*)tableView {
    (void)tableView;
    return 4;
}

- (NSInteger)tableView:(UITableView*)tableView numberOfRowsInSection:(NSInteger)section {
    (void)tableView;
    switch (section) {
        case 0: return 4;
        case 1: return 2;
        case 2: return 2;
        case 3: return 1;
        default: return 0;
    }
}

- (nullable NSString*)tableView:(UITableView*)tableView titleForHeaderInSection:(NSInteger)section {
    (void)tableView;
    switch (section) {
        case 0: return @"Informazioni";
        case 1: return @"Preparazione AOT";
        case 2: return @"Cache e dati";
        case 3: return @"Applicazione";
        default: return nil;
    }
}

- (nullable NSString*)tableView:(UITableView*)tableView titleForFooterInSection:(NSInteger)section {
    (void)tableView;
    if (section == 1) {
        return @"Rigenera forza una nuova immagine AOT. Invalida rimuove soltanto l'immagine corrente: verrà ricreata automaticamente al prossimo avvio o su richiesta.";
    }
    if (section == 2) {
        return @"Svuota cache elimina solo directory temporanee comuni. Resetta dati rimuove invece l'intero ambiente dati isolato dell'app.";
    }
    if (section == 3) {
        return @"La disinstallazione rimuove il bundle dalla libreria. Se l'app è in esecuzione, terminala prima dal Dock.";
    }
    return nil;
}

- (UITableViewCell*)valueCell:(NSString*)title value:(NSString*)value {
    UITableViewCell* cell = [[UITableViewCell alloc]
        initWithStyle:UITableViewCellStyleValue1 reuseIdentifier:nil];
    cell.textLabel.text = title;
    cell.detailTextLabel.text = value;
    cell.selectionStyle = UITableViewCellSelectionStyleNone;
    return cell;
}

- (UITableViewCell*)actionCell:(NSString*)title symbol:(NSString*)symbol color:(UIColor*)color {
    UITableViewCell* cell = [[UITableViewCell alloc]
        initWithStyle:UITableViewCellStyleDefault reuseIdentifier:nil];
    cell.textLabel.text = title;
    cell.textLabel.textColor = color;
    cell.imageView.image = [UIImage systemImageNamed:symbol];
    cell.imageView.tintColor = color;
    cell.accessoryType = UITableViewCellAccessoryNone;
    cell.selectionStyle = self.operationInFlight
        ? UITableViewCellSelectionStyleNone : UITableViewCellSelectionStyleDefault;
    cell.userInteractionEnabled = !self.operationInFlight;
    return cell;
}

- (UITableViewCell*)tableView:(UITableView*)tableView cellForRowAtIndexPath:(NSIndexPath*)indexPath {
    (void)tableView;
    if (indexPath.section == 0) {
        if (indexPath.row == 0) {
            return [self valueCell:@"Stato AOT"
                             value:[MOSAICLibraryManager.sharedManager isAOTReady:self.entry]
                                 ? @"Pronta" : @"Non generata"];
        }
        if (indexPath.row == 1) {
            return [self valueCell:@"Architettura" value:self.architecture ?: @"Calcolo…"];
        }
        if (indexPath.row == 2) {
            return [self valueCell:@"Dimensione app"
                             value:self.bundleSize > 0
                                 ? [MOSAICLibraryManager formattedSize:self.bundleSize] : @"Calcolo…"];
        }
        return [self valueCell:@"Dati app"
                         value:self.appDataSize > 0
                             ? [MOSAICLibraryManager formattedSize:self.appDataSize] : @"0 B"];
    }

    if (indexPath.section == 1) {
        if (indexPath.row == 0) {
            return [self actionCell:@"Rigenera AOT" symbol:@"arrow.clockwise.circle"
                              color:self.view.tintColor];
        }
        return [self actionCell:@"Invalida immagine AOT" symbol:@"bolt.slash"
                          color:UIColor.systemOrangeColor];
    }

    if (indexPath.section == 2) {
        if (indexPath.row == 0) {
            NSString* title = self.cacheSize > 0
                ? [NSString stringWithFormat:@"Svuota cache (%@)",
                    [MOSAICLibraryManager formattedSize:self.cacheSize]]
                : @"Svuota cache";
            return [self actionCell:title symbol:@"trash.slash" color:self.view.tintColor];
        }
        return [self actionCell:@"Resetta dati applicazione" symbol:@"externaldrive.badge.xmark"
                          color:UIColor.systemRedColor];
    }

    return [self actionCell:@"Disinstalla applicazione" symbol:@"trash"
                      color:UIColor.systemRedColor];
}

- (void)tableView:(UITableView*)tableView didSelectRowAtIndexPath:(NSIndexPath*)indexPath {
    [tableView deselectRowAtIndexPath:indexPath animated:YES];
    if (self.operationInFlight || indexPath.section == 0) return;
    if (indexPath.section == 1 && indexPath.row == 0) {
        [self confirmRegenerateAOT];
    } else if (indexPath.section == 1) {
        [self confirmInvalidateAOT];
    } else if (indexPath.section == 2 && indexPath.row == 0) {
        [self confirmClearCache];
    } else if (indexPath.section == 2) {
        [self confirmResetData];
    } else if (indexPath.section == 3) {
        [self confirmUninstall];
    }
}

#pragma mark - Operation state

- (void)setOperationBusy:(BOOL)busy {
    self.operationInFlight = busy;
    self.tableView.userInteractionEnabled = !busy;
    if (busy) {
        UIActivityIndicatorView* spinner = [[UIActivityIndicatorView alloc]
            initWithActivityIndicatorStyle:UIActivityIndicatorViewStyleMedium];
        [spinner startAnimating];
        self.navigationItem.rightBarButtonItem = [[UIBarButtonItem alloc] initWithCustomView:spinner];
    } else {
        self.navigationItem.rightBarButtonItem = nil;
    }
    [self.tableView reloadData];
}

- (void)showAlertWithTitle:(NSString*)title message:(NSString*)message {
    UIAlertController* alert = [UIAlertController alertControllerWithTitle:title
                                                                    message:message
                                                             preferredStyle:UIAlertControllerStyleAlert];
    [alert addAction:[UIAlertAction actionWithTitle:@"OK" style:UIAlertActionStyleDefault handler:nil]];
    [self presentViewController:alert animated:YES completion:nil];
}

#pragma mark - AOT

- (void)confirmRegenerateAOT {
    UIAlertController* alert = [UIAlertController
        alertControllerWithTitle:@"Rigenerare l'immagine AOT?"
                         message:@"Mosaic invaliderà temporaneamente l'immagine corrente e ne genererà una nuova. In caso di errore proverà a ripristinare quella precedente."
                  preferredStyle:UIAlertControllerStyleAlert];
    [alert addAction:[UIAlertAction actionWithTitle:@"Annulla" style:UIAlertActionStyleCancel handler:nil]];
    [alert addAction:[UIAlertAction actionWithTitle:@"Rigenera" style:UIAlertActionStyleDefault
                                            handler:^(UIAlertAction* action) {
        (void)action;
        [self regenerateAOT];
    }]];
    [self presentViewController:alert animated:YES completion:nil];
}

- (void)regenerateAOT {
    [self setOperationBusy:YES];
    NSString* bundlePath = [MOSAICLibraryManager.sharedManager bundleURLForEntry:self.entry].path;
    NSString* aotPath = MOSAICAOTPathForEntry(self.entry);
    NSString* backupPath = [aotPath stringByAppendingFormat:@".settings-backup-%@", NSUUID.UUID.UUIDString];

    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
        NSFileManager* fm = NSFileManager.defaultManager;
        BOOL hadAOT = [fm fileExistsAtPath:aotPath];
        NSError* moveError = nil;
        if (hadAOT && ![fm moveItemAtPath:aotPath toPath:backupPath error:&moveError]) {
            dispatch_async(dispatch_get_main_queue(), ^{
                [self setOperationBusy:NO];
                [self showAlertWithTitle:@"Rigenerazione non riuscita"
                                 message:moveError.localizedDescription ?: @"Impossibile invalidare l'immagine AOT corrente."];
            });
            return;
        }

        NSError* buildError = nil;
        BOOL ok = MOSAICBuildAOTImage(bundlePath, &buildError);
        if (ok) {
            if (hadAOT) [fm removeItemAtPath:backupPath error:nil];
        } else if (hadAOT) {
            [fm removeItemAtPath:aotPath error:nil];
            [fm moveItemAtPath:backupPath toPath:aotPath error:nil];
        }

        dispatch_async(dispatch_get_main_queue(), ^{
            [self setOperationBusy:NO];
            [self updateAOTBadge];
            [self beginMetricRefresh];
            [self.tableView reloadData];
            [self showAlertWithTitle:ok ? @"AOT rigenerata" : @"Rigenerazione non riuscita"
                             message:ok ? @"La nuova immagine AOT è pronta."
                                       : (buildError.localizedDescription ?: @"Errore sconosciuto durante la preparazione AOT.")];
        });
    });
}

- (void)confirmInvalidateAOT {
    UIAlertController* alert = [UIAlertController
        alertControllerWithTitle:@"Invalidare l'immagine AOT?"
                         message:@"Verrà rimossa solo l'immagine preparata. Il bundle originale e i dati dell'app non vengono modificati."
                  preferredStyle:UIAlertControllerStyleAlert];
    [alert addAction:[UIAlertAction actionWithTitle:@"Annulla" style:UIAlertActionStyleCancel handler:nil]];
    [alert addAction:[UIAlertAction actionWithTitle:@"Invalida" style:UIAlertActionStyleDestructive
                                            handler:^(UIAlertAction* action) {
        (void)action;
        [self invalidateAOT];
    }]];
    [self presentViewController:alert animated:YES completion:nil];
}

- (void)invalidateAOT {
    [self setOperationBusy:YES];
    NSString* aotPath = MOSAICAOTPathForEntry(self.entry);
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{
        NSError* error = nil;
        BOOL exists = [NSFileManager.defaultManager fileExistsAtPath:aotPath];
        BOOL ok = !exists || [NSFileManager.defaultManager removeItemAtPath:aotPath error:&error];
        dispatch_async(dispatch_get_main_queue(), ^{
            [self setOperationBusy:NO];
            [self updateAOTBadge];
            [self beginMetricRefresh];
            [self.tableView reloadData];
            [self showAlertWithTitle:ok ? @"AOT invalidata" : @"Operazione non riuscita"
                             message:ok ? @"L'immagine verrà rigenerata quando necessaria."
                                       : error.localizedDescription];
        });
    });
}

#pragma mark - Cache and app data

- (void)confirmClearCache {
    UIAlertController* alert = [UIAlertController
        alertControllerWithTitle:@"Svuotare la cache?"
                         message:@"Verranno eliminati soltanto i contenuti delle directory di cache e temporanee dell'ambiente isolato. Documenti e preferenze restano invariati."
                  preferredStyle:UIAlertControllerStyleAlert];
    [alert addAction:[UIAlertAction actionWithTitle:@"Annulla" style:UIAlertActionStyleCancel handler:nil]];
    [alert addAction:[UIAlertAction actionWithTitle:@"Svuota" style:UIAlertActionStyleDestructive
                                            handler:^(UIAlertAction* action) {
        (void)action;
        [self clearCache];
    }]];
    [self presentViewController:alert animated:YES completion:nil];
}

- (void)clearCache {
    [self setOperationBusy:YES];
    NSArray<NSURL*>* cacheURLs = [self cacheURLs];
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{
        NSFileManager* fm = NSFileManager.defaultManager;
        NSError* firstError = nil;
        BOOL ok = YES;
        for (NSURL* url in cacheURLs) {
            if (![fm fileExistsAtPath:url.path]) continue;
            NSError* error = nil;
            if (![fm removeItemAtURL:url error:&error]) {
                ok = NO;
                if (firstError == nil) firstError = error;
                continue;
            }
            [fm createDirectoryAtURL:url withIntermediateDirectories:YES attributes:nil error:nil];
        }
        dispatch_async(dispatch_get_main_queue(), ^{
            [self setOperationBusy:NO];
            [self beginMetricRefresh];
            [self showAlertWithTitle:ok ? @"Cache svuotata" : @"Cache parzialmente svuotata"
                             message:ok ? @"Le directory temporanee dell'app sono state ripulite."
                                       : firstError.localizedDescription];
        });
    });
}

- (void)confirmResetData {
    UIAlertController* alert = [UIAlertController
        alertControllerWithTitle:@"Resettare tutti i dati dell'app?"
                         message:@"Questa operazione elimina l'intero ambiente dati isolato dell'app e non può essere annullata."
                  preferredStyle:UIAlertControllerStyleAlert];
    [alert addAction:[UIAlertAction actionWithTitle:@"Annulla" style:UIAlertActionStyleCancel handler:nil]];
    [alert addAction:[UIAlertAction actionWithTitle:@"Resetta dati" style:UIAlertActionStyleDestructive
                                            handler:^(UIAlertAction* action) {
        (void)action;
        [self resetData];
    }]];
    [self presentViewController:alert animated:YES completion:nil];
}

- (void)resetData {
    [self setOperationBusy:YES];
    MOSAICLibraryEntry* entry = self.entry;
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{
        NSError* error = nil;
        BOOL ok = [MOSAICLibraryManager.sharedManager resetAppDataForEntry:entry error:&error];
        dispatch_async(dispatch_get_main_queue(), ^{
            [self setOperationBusy:NO];
            [self beginMetricRefresh];
            [self showAlertWithTitle:ok ? @"Dati resettati" : @"Reset non riuscito"
                             message:ok ? @"L'ambiente dati isolato è stato ricreato vuoto."
                                       : error.localizedDescription];
        });
    });
}

#pragma mark - Uninstall

- (void)confirmUninstall {
    UIAlertController* alert = [UIAlertController
        alertControllerWithTitle:[NSString stringWithFormat:@"Disinstallare %@?", self.entry.name]
                         message:@"Puoi mantenere i dati isolati per una futura reinstallazione oppure rimuovere anche quelli. Se l'app è in esecuzione, terminala prima dal Dock."
                  preferredStyle:UIAlertControllerStyleAlert];
    [alert addAction:[UIAlertAction actionWithTitle:@"Annulla" style:UIAlertActionStyleCancel handler:nil]];
    [alert addAction:[UIAlertAction actionWithTitle:@"Disinstalla" style:UIAlertActionStyleDestructive
                                            handler:^(UIAlertAction* action) {
        (void)action;
        [self uninstallRemovingData:NO];
    }]];
    [alert addAction:[UIAlertAction actionWithTitle:@"Disinstalla e rimuovi dati"
                                              style:UIAlertActionStyleDestructive
                                            handler:^(UIAlertAction* action) {
        (void)action;
        [self uninstallRemovingData:YES];
    }]];
    [self presentViewController:alert animated:YES completion:nil];
}

- (void)uninstallRemovingData:(BOOL)removeData {
    [self setOperationBusy:YES];
    MOSAICLibraryEntry* entry = self.entry;
    NSURL* bundleURL = [MOSAICLibraryManager.sharedManager bundleURLForEntry:entry];
    NSURL* dataURL = [MOSAICLibraryManager.sharedManager appDataDirectoryForEntry:entry create:NO];

    dispatch_async(dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{
        NSFileManager* fm = NSFileManager.defaultManager;
        NSError* error = nil;
        BOOL bundleExists = [fm fileExistsAtPath:bundleURL.path];
        BOOL ok = !bundleExists || [fm removeItemAtURL:bundleURL error:&error];
        if (ok && removeData && [fm fileExistsAtPath:dataURL.path]) {
            NSError* dataError = nil;
            if (![fm removeItemAtURL:dataURL error:&dataError] && error == nil) error = dataError;
        }

        dispatch_async(dispatch_get_main_queue(), ^{
            [self setOperationBusy:NO];
            if (!ok) {
                [self showAlertWithTitle:@"Disinstallazione non riuscita"
                                 message:error.localizedDescription ?: @"Impossibile rimuovere il bundle applicazione."];
                return;
            }
            // removeEntry also updates the persisted library model. The bundle
            // has already been deleted off-main-thread, so its second filesystem
            // removal is a cheap no-op rather than a large synchronous delete.
            [MOSAICLibraryManager.sharedManager removeEntry:entry];
            [self.navigationController popViewControllerAnimated:YES];
        });
    });
}

@end

#pragma mark - Library list

@interface MosaicLibrarySettingsController () <UISearchResultsUpdating>
@property(nonatomic, copy) NSArray<MOSAICLibraryEntry*>* allEntries;
@property(nonatomic, copy) NSArray<MOSAICLibraryEntry*>* visibleEntries;
@property(nonatomic, strong) UISearchController* searchController;
@end

@implementation MosaicLibrarySettingsController

- (instancetype)init {
    return [super initWithStyle:UITableViewStyleInsetGrouped];
}

- (void)viewDidLoad {
    [super viewDidLoad];
    self.title = @"Libreria";
    self.tableView.rowHeight = 64.0;
    self.tableView.keyboardDismissMode = UIScrollViewKeyboardDismissModeOnDrag;

    self.searchController = [[UISearchController alloc] initWithSearchResultsController:nil];
    self.searchController.searchResultsUpdater = self;
    self.searchController.obscuresBackgroundDuringPresentation = NO;
    self.searchController.searchBar.placeholder = @"Cerca applicazioni";
    self.navigationItem.searchController = self.searchController;
    self.navigationItem.hidesSearchBarWhenScrolling = NO;
    self.definesPresentationContext = YES;

    self.refreshControl = [[UIRefreshControl alloc] init];
    [self.refreshControl addTarget:self action:@selector(reloadEntries)
                  forControlEvents:UIControlEventValueChanged];
    [self reloadEntries];
}

- (void)viewWillAppear:(BOOL)animated {
    [super viewWillAppear:animated];
    [self reloadEntries];
}

- (void)reloadEntries {
    NSArray<MOSAICLibraryEntry*>* entries = [MOSAICLibraryManager.sharedManager.apps copy];
    self.allEntries = [entries sortedArrayUsingComparator:^NSComparisonResult(
        MOSAICLibraryEntry* left, MOSAICLibraryEntry* right) {
        return [left.name localizedStandardCompare:right.name];
    }];
    [self applyFilter];
    [self.refreshControl endRefreshing];
    [self.tableView reloadData];
}

- (void)updateSearchResultsForSearchController:(UISearchController*)searchController {
    (void)searchController;
    [self applyFilter];
    [self.tableView reloadData];
}

- (void)applyFilter {
    NSString* query = [self.searchController.searchBar.text
        stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet];
    if (query.length == 0) {
        self.visibleEntries = self.allEntries ?: @[];
        return;
    }
    NSPredicate* predicate = [NSPredicate predicateWithBlock:^BOOL(
        MOSAICLibraryEntry* entry, NSDictionary* bindings) {
        (void)bindings;
        return [entry.name localizedCaseInsensitiveContainsString:query] ||
               [entry.bundleIdentifier localizedCaseInsensitiveContainsString:query];
    }];
    self.visibleEntries = [self.allEntries filteredArrayUsingPredicate:predicate];
}

- (NSInteger)numberOfSectionsInTableView:(UITableView*)tableView {
    (void)tableView;
    return 1;
}

- (NSInteger)tableView:(UITableView*)tableView numberOfRowsInSection:(NSInteger)section {
    (void)tableView; (void)section;
    return (NSInteger)self.visibleEntries.count;
}

- (nullable NSString*)tableView:(UITableView*)tableView titleForHeaderInSection:(NSInteger)section {
    (void)tableView; (void)section;
    return self.allEntries.count > 0
        ? [NSString stringWithFormat:@"%lu applicazioni", (unsigned long)self.allEntries.count]
        : nil;
}

- (nullable NSString*)tableView:(UITableView*)tableView titleForFooterInSection:(NSInteger)section {
    (void)tableView; (void)section;
    if (self.allEntries.count == 0) {
        return @"Le applicazioni importate compariranno qui e potranno essere gestite singolarmente.";
    }
    return @"Seleziona un'app per gestire immagine AOT, cache, dati isolati e disinstallazione.";
}

- (UITableViewCell*)tableView:(UITableView*)tableView cellForRowAtIndexPath:(NSIndexPath*)indexPath {
    static NSString* identifier = @"MosaicLibrarySettingsApp";
    UITableViewCell* cell = [tableView dequeueReusableCellWithIdentifier:identifier];
    if (cell == nil) {
        cell = [[UITableViewCell alloc] initWithStyle:UITableViewCellStyleSubtitle reuseIdentifier:identifier];
        cell.accessoryType = UITableViewCellAccessoryDisclosureIndicator;
        cell.imageView.contentMode = UIViewContentModeScaleAspectFill;
        cell.imageView.clipsToBounds = YES;
        cell.imageView.layer.cornerRadius = 10.0;
        cell.imageView.layer.cornerCurve = kCACornerCurveContinuous;
    }

    MOSAICLibraryEntry* entry = self.visibleEntries[(NSUInteger)indexPath.row];
    cell.textLabel.text = entry.name;
    BOOL ready = [MOSAICLibraryManager.sharedManager isAOTReady:entry];
    NSMutableArray<NSString*>* detail = [NSMutableArray array];
    if (entry.version.length > 0) [detail addObject:[@"v" stringByAppendingString:entry.version]];
    [detail addObject:ready ? @"AOT pronta" : @"AOT da generare"];
    if (entry.bundleIdentifier.length > 0) [detail addObject:entry.bundleIdentifier];
    cell.detailTextLabel.text = [detail componentsJoinedByString:@" • "];
    cell.detailTextLabel.textColor = UIColor.secondaryLabelColor;
    cell.imageView.image = [MOSAICLibraryManager.sharedManager iconForEntry:entry];
    return cell;
}

- (void)tableView:(UITableView*)tableView didSelectRowAtIndexPath:(NSIndexPath*)indexPath {
    [tableView deselectRowAtIndexPath:indexPath animated:YES];
    MOSAICLibraryEntry* entry = self.visibleEntries[(NSUInteger)indexPath.row];
    MosaicLibraryAppSettingsController* detail =
        [[MosaicLibraryAppSettingsController alloc] initWithEntry:entry];
    [self.navigationController pushViewController:detail animated:YES];
}

@end

NS_ASSUME_NONNULL_END