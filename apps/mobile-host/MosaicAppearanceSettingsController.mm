/*
 * Mosaic — desktop appearance settings.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: dock placement, desktop theme and custom wallpaper configuration.
 * Changelog:
 * - 2026-08-28: avoid self-triggered table rebuilds and move wallpaper processing off-main.
 * - 2026-08-28: initial implementation.
 */
#import "MosaicAppearanceSettingsController.h"

#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>

#import "MosaicDesktopAppearance.h"

NS_ASSUME_NONNULL_BEGIN

static NSString* const kThemeKey = @"MOSAICTheme";
static NSString* const kReduceMotionKey = @"MOSAICReduceMotion";

typedef NS_ENUM(NSInteger, MOSAICAppearanceSection) {
    MOSAICAppearanceSectionDesktop = 0,
    MOSAICAppearanceSectionDock,
    MOSAICAppearanceSectionWallpaper,
    MOSAICAppearanceSectionCount,
};

typedef NS_ENUM(NSInteger, MOSAICDesktopRow) {
    MOSAICDesktopRowTheme = 0,
    MOSAICDesktopRowReduceMotion,
    MOSAICDesktopRowCount,
};

typedef NS_ENUM(NSInteger, MOSAICDockRow) {
    MOSAICDockRowEdge = 0,
    MOSAICDockRowAutoHide,
    MOSAICDockRowLayout,
    MOSAICDockRowCount,
};

typedef NS_ENUM(NSInteger, MOSAICWallpaperRow) {
    MOSAICWallpaperRowPreview = 0,
    MOSAICWallpaperRowChoose,
    MOSAICWallpaperRowBlur,
    MOSAICWallpaperRowDim,
    MOSAICWallpaperRowRemove,
    MOSAICWallpaperRowCount,
};

@interface MosaicAppearanceSettingsController () <UIDocumentPickerDelegate>
@property(nonatomic, strong) MOSAICDesktopAppearance* appearance;
@property(nonatomic, assign) BOOL suppressAppearanceReload;
@property(nonatomic, assign) BOOL wallpaperOperationInFlight;
@property(nonatomic, assign) NSUInteger wallpaperOperationGeneration;
@end

@implementation MosaicAppearanceSettingsController

- (instancetype)init {
    self = [super initWithStyle:UITableViewStyleInsetGrouped];
    if (self) {
        _appearance = MOSAICDesktopAppearance.sharedAppearance;
    }
    return self;
}

- (void)viewDidLoad {
    [super viewDidLoad];
    self.title = @"Aspetto";
    self.navigationItem.rightBarButtonItem = [[UIBarButtonItem alloc]
        initWithImage:[UIImage systemImageNamed:@"xmark"]
                style:UIBarButtonItemStylePlain
               target:self
               action:@selector(closeSettings)];
    [NSNotificationCenter.defaultCenter addObserver:self
                                           selector:@selector(appearanceChanged:)
                                               name:MOSAICDesktopAppearanceDidChangeNotification
                                             object:self.appearance];
}

- (void)dealloc {
    [NSNotificationCenter.defaultCenter removeObserver:self];
}

- (void)closeSettings {
    [self.splitViewController dismissViewControllerAnimated:YES completion:nil];
}

- (void)appearanceChanged:(NSNotification*)notification {
    (void)notification;
    // The desktop and wallpaper presenters still receive the notification.
    // Suppress only this table's rebuild while its own controls are actively
    // mutating the same preference; rebuilding on every slider tick caused
    // visible jank and replaced the UISlider while it was being dragged.
    if (self.suppressAppearanceReload) return;
    [self.tableView reloadData];
}

- (void)performLocalAppearanceMutation:(dispatch_block_t)mutation
                                reload:(BOOL)reload {
    self.suppressAppearanceReload = YES;
    mutation();
    self.suppressAppearanceReload = NO;
    if (reload) [self.tableView reloadData];
}

#pragma mark - Table structure

- (NSInteger)numberOfSectionsInTableView:(UITableView*)tableView {
    (void)tableView;
    return MOSAICAppearanceSectionCount;
}

- (NSInteger)tableView:(UITableView*)tableView numberOfRowsInSection:(NSInteger)section {
    (void)tableView;
    switch ((MOSAICAppearanceSection)section) {
        case MOSAICAppearanceSectionDesktop: return MOSAICDesktopRowCount;
        case MOSAICAppearanceSectionDock: return MOSAICDockRowCount;
        case MOSAICAppearanceSectionWallpaper: return MOSAICWallpaperRowCount;
        case MOSAICAppearanceSectionCount: break;
    }
    return 0;
}

- (nullable NSString*)tableView:(UITableView*)tableView titleForHeaderInSection:(NSInteger)section {
    (void)tableView;
    switch ((MOSAICAppearanceSection)section) {
        case MOSAICAppearanceSectionDesktop: return @"Desktop";
        case MOSAICAppearanceSectionDock: return @"Dock applicazioni";
        case MOSAICAppearanceSectionWallpaper: return @"Sfondo";
        case MOSAICAppearanceSectionCount: break;
    }
    return nil;
}

- (nullable NSString*)tableView:(UITableView*)tableView titleForFooterInSection:(NSInteger)section {
    (void)tableView;
    if (section == MOSAICAppearanceSectionDock) {
        return @"Il dock può comparire dal bordo sinistro, destro o inferiore. Overlay si sovrappone al desktop; Fisso riserva spazio alla superficie di lavoro.";
    }
    if (section == MOSAICAppearanceSectionWallpaper) {
        return @"Le immagini molto grandi vengono ridimensionate e compresse fuori dalla main thread per limitare memoria e costo di compositing.";
    }
    return nil;
}

- (UITableViewCell*)valueCellWithTitle:(NSString*)title value:(NSString*)value {
    UITableViewCell* cell = [[UITableViewCell alloc]
        initWithStyle:UITableViewCellStyleValue1 reuseIdentifier:nil];
    cell.textLabel.text = title;
    cell.detailTextLabel.text = value;
    cell.accessoryType = UITableViewCellAccessoryDisclosureIndicator;
    return cell;
}

- (UITableViewCell*)switchCellWithTitle:(NSString*)title
                                  value:(BOOL)value
                                 action:(SEL)action {
    UITableViewCell* cell = [[UITableViewCell alloc]
        initWithStyle:UITableViewCellStyleDefault reuseIdentifier:nil];
    cell.textLabel.text = title;
    UISwitch* control = [[UISwitch alloc] initWithFrame:CGRectZero];
    control.on = value;
    [control addTarget:self action:action forControlEvents:UIControlEventValueChanged];
    cell.accessoryView = control;
    cell.selectionStyle = UITableViewCellSelectionStyleNone;
    return cell;
}

- (UITableViewCell*)tableView:(UITableView*)tableView
        cellForRowAtIndexPath:(NSIndexPath*)indexPath {
    (void)tableView;
    if (indexPath.section == MOSAICAppearanceSectionDesktop) {
        if (indexPath.row == MOSAICDesktopRowTheme) {
            NSString* theme = [NSUserDefaults.standardUserDefaults stringForKey:kThemeKey]
                ?: @"Automatico";
            return [self valueCellWithTitle:@"Tema" value:theme];
        }
        BOOL reduceMotion = [NSUserDefaults.standardUserDefaults boolForKey:kReduceMotionKey];
        return [self switchCellWithTitle:@"Riduci movimento"
                                   value:reduceMotion
                                  action:@selector(reduceMotionChanged:)];
    }

    if (indexPath.section == MOSAICAppearanceSectionDock) {
        switch ((MOSAICDockRow)indexPath.row) {
            case MOSAICDockRowEdge: {
                NSString* value = @"Sinistra";
                if (self.appearance.dockEdge == MOSAICDockEdgeRight) value = @"Destra";
                if (self.appearance.dockEdge == MOSAICDockEdgeBottom) value = @"In basso";
                return [self valueCellWithTitle:@"Posizione" value:value];
            }
            case MOSAICDockRowAutoHide:
                return [self switchCellWithTitle:@"Nascondi automaticamente"
                                           value:self.appearance.dockAutoHide
                                          action:@selector(autoHideChanged:)];
            case MOSAICDockRowLayout:
                return [self valueCellWithTitle:@"Comportamento"
                                           value:self.appearance.dockLayoutMode == MOSAICDockLayoutModePinned
                                               ? @"Fisso" : @"Overlay"];
            case MOSAICDockRowCount: break;
        }
    }

    switch ((MOSAICWallpaperRow)indexPath.row) {
        case MOSAICWallpaperRowPreview: {
            UITableViewCell* cell = [[UITableViewCell alloc]
                initWithStyle:UITableViewCellStyleSubtitle reuseIdentifier:nil];
            cell.textLabel.text = @"Sfondo corrente";
            cell.detailTextLabel.text = self.wallpaperOperationInFlight
                ? @"Elaborazione…" : self.appearance.wallpaperDisplayName;
            UIImage* image = self.appearance.wallpaperImage;
            cell.imageView.image = image ?: [UIImage systemImageNamed:@"rectangle.fill"];
            cell.imageView.contentMode = UIViewContentModeScaleAspectFill;
            cell.imageView.clipsToBounds = YES;
            cell.imageView.layer.cornerRadius = 9.0;
            cell.selectionStyle = UITableViewCellSelectionStyleNone;
            if (self.wallpaperOperationInFlight) {
                UIActivityIndicatorView* spinner = [[UIActivityIndicatorView alloc]
                    initWithActivityIndicatorStyle:UIActivityIndicatorViewStyleMedium];
                [spinner startAnimating];
                cell.accessoryView = spinner;
            }
            return cell;
        }
        case MOSAICWallpaperRowChoose: {
            UITableViewCell* cell = [[UITableViewCell alloc]
                initWithStyle:UITableViewCellStyleDefault reuseIdentifier:nil];
            cell.textLabel.text = @"Scegli immagine…";
            cell.imageView.image = [UIImage systemImageNamed:@"photo.on.rectangle"];
            cell.accessoryType = UITableViewCellAccessoryDisclosureIndicator;
            cell.userInteractionEnabled = !self.wallpaperOperationInFlight;
            cell.textLabel.textColor = self.wallpaperOperationInFlight
                ? UIColor.tertiaryLabelColor : UIColor.labelColor;
            return cell;
        }
        case MOSAICWallpaperRowBlur:
            return [self switchCellWithTitle:@"Sfocatura"
                                       value:self.appearance.wallpaperBlurEnabled
                                      action:@selector(blurChanged:)];
        case MOSAICWallpaperRowDim: {
            UITableViewCell* cell = [[UITableViewCell alloc]
                initWithStyle:UITableViewCellStyleDefault reuseIdentifier:nil];
            cell.textLabel.text = @"Oscuramento";
            UISlider* slider = [[UISlider alloc] initWithFrame:CGRectMake(0, 0, 180, 32)];
            slider.minimumValue = 0.0f;
            slider.maximumValue = 0.85f;
            slider.value = (float)self.appearance.wallpaperDimAmount;
            slider.continuous = YES;
            [slider addTarget:self action:@selector(dimChanged:)
             forControlEvents:UIControlEventValueChanged];
            cell.accessoryView = slider;
            cell.selectionStyle = UITableViewCellSelectionStyleNone;
            return cell;
        }
        case MOSAICWallpaperRowRemove: {
            UITableViewCell* cell = [[UITableViewCell alloc]
                initWithStyle:UITableViewCellStyleDefault reuseIdentifier:nil];
            cell.textLabel.text = @"Ripristina sfondo predefinito";
            BOOL enabled = self.appearance.hasCustomWallpaper && !self.wallpaperOperationInFlight;
            cell.textLabel.textColor = enabled ? UIColor.systemRedColor : UIColor.tertiaryLabelColor;
            cell.selectionStyle = enabled ? UITableViewCellSelectionStyleDefault
                                          : UITableViewCellSelectionStyleNone;
            cell.userInteractionEnabled = enabled;
            return cell;
        }
        case MOSAICWallpaperRowCount: break;
    }

    return [[UITableViewCell alloc] initWithStyle:UITableViewCellStyleDefault
                                   reuseIdentifier:nil];
}

#pragma mark - Mutations

- (void)autoHideChanged:(UISwitch*)sender {
    [self performLocalAppearanceMutation:^{
        self.appearance.dockAutoHide = sender.isOn;
    } reload:NO];
}

- (void)blurChanged:(UISwitch*)sender {
    [self performLocalAppearanceMutation:^{
        self.appearance.wallpaperBlurEnabled = sender.isOn;
    } reload:NO];
}

- (void)dimChanged:(UISlider*)sender {
    [self performLocalAppearanceMutation:^{
        self.appearance.wallpaperDimAmount = sender.value;
    } reload:NO];
}

- (void)reduceMotionChanged:(UISwitch*)sender {
    [self performLocalAppearanceMutation:^{
        [NSUserDefaults.standardUserDefaults setBool:sender.isOn forKey:kReduceMotionKey];
        [NSNotificationCenter.defaultCenter
            postNotificationName:MOSAICDesktopAppearanceDidChangeNotification
                          object:self.appearance];
    } reload:NO];
}

- (void)showChoiceWithTitle:(NSString*)title
                    options:(NSArray<NSString*>*)options
                   selected:(NSString*)selected
                     source:(UITableViewCell*)source
                    handler:(void (^)(NSString* value))handler {
    UIAlertController* picker = [UIAlertController alertControllerWithTitle:title
                                                                    message:nil
                                                             preferredStyle:UIAlertControllerStyleActionSheet];
    for (NSString* option in options) {
        NSString* displayed = [option isEqualToString:selected]
            ? [@"✓ " stringByAppendingString:option] : option;
        [picker addAction:[UIAlertAction actionWithTitle:displayed
                                                  style:UIAlertActionStyleDefault
                                                handler:^(UIAlertAction* action) {
            (void)action;
            handler(option);
        }]];
    }
    [picker addAction:[UIAlertAction actionWithTitle:@"Annulla"
                                              style:UIAlertActionStyleCancel
                                            handler:nil]];
    if (picker.popoverPresentationController != nil) {
        picker.popoverPresentationController.sourceView = source;
        picker.popoverPresentationController.sourceRect = source.bounds;
    }
    [self presentViewController:picker animated:YES completion:nil];
}

- (void)tableView:(UITableView*)tableView didSelectRowAtIndexPath:(NSIndexPath*)indexPath {
    UITableViewCell* source = [tableView cellForRowAtIndexPath:indexPath];
    [tableView deselectRowAtIndexPath:indexPath animated:YES];

    if (indexPath.section == MOSAICAppearanceSectionDesktop &&
        indexPath.row == MOSAICDesktopRowTheme) {
        NSString* current = [NSUserDefaults.standardUserDefaults stringForKey:kThemeKey]
            ?: @"Automatico";
        [self showChoiceWithTitle:@"Tema"
                          options:@[ @"Automatico", @"Chiaro", @"Scuro" ]
                         selected:current
                           source:source
                          handler:^(NSString* value) {
            [self performLocalAppearanceMutation:^{
                [NSUserDefaults.standardUserDefaults setObject:value forKey:kThemeKey];
                [NSNotificationCenter.defaultCenter
                    postNotificationName:MOSAICDesktopAppearanceDidChangeNotification
                                  object:self.appearance];
            } reload:YES];
        }];
        return;
    }

    if (indexPath.section == MOSAICAppearanceSectionDock) {
        if (indexPath.row == MOSAICDockRowEdge) {
            NSString* current = self.appearance.dockEdge == MOSAICDockEdgeLeft ? @"Sinistra"
                : self.appearance.dockEdge == MOSAICDockEdgeRight ? @"Destra" : @"In basso";
            [self showChoiceWithTitle:@"Posizione dock"
                              options:@[ @"Sinistra", @"Destra", @"In basso" ]
                             selected:current
                               source:source
                              handler:^(NSString* value) {
                [self performLocalAppearanceMutation:^{
                    if ([value isEqualToString:@"Destra"]) {
                        self.appearance.dockEdge = MOSAICDockEdgeRight;
                    } else if ([value isEqualToString:@"In basso"]) {
                        self.appearance.dockEdge = MOSAICDockEdgeBottom;
                    } else {
                        self.appearance.dockEdge = MOSAICDockEdgeLeft;
                    }
                } reload:YES];
            }];
        } else if (indexPath.row == MOSAICDockRowLayout) {
            NSString* current = self.appearance.dockLayoutMode == MOSAICDockLayoutModePinned
                ? @"Fisso" : @"Overlay";
            [self showChoiceWithTitle:@"Comportamento dock"
                              options:@[ @"Overlay", @"Fisso" ]
                             selected:current
                               source:source
                              handler:^(NSString* value) {
                [self performLocalAppearanceMutation:^{
                    self.appearance.dockLayoutMode = [value isEqualToString:@"Fisso"]
                        ? MOSAICDockLayoutModePinned : MOSAICDockLayoutModeOverlay;
                } reload:YES];
            }];
        }
        return;
    }

    if (indexPath.section != MOSAICAppearanceSectionWallpaper) return;
    if (indexPath.row == MOSAICWallpaperRowChoose && !self.wallpaperOperationInFlight) {
        UIDocumentPickerViewController* picker = [[UIDocumentPickerViewController alloc]
            initForOpeningContentTypes:@[ UTTypeImage ] asCopy:YES];
        picker.delegate = self;
        picker.allowsMultipleSelection = NO;
        [self presentViewController:picker animated:YES completion:nil];
    } else if (indexPath.row == MOSAICWallpaperRowRemove &&
               self.appearance.hasCustomWallpaper && !self.wallpaperOperationInFlight) {
        __block NSError* error = nil;
        [self performLocalAppearanceMutation:^{
            NSError* __autoreleasing localError = nil;
            if (![self.appearance clearWallpaper:&localError]) {
                // Presented below after mutation suppression is released.
                error = localError;
            }
        } reload:YES];
        if (error != nil) {
            [self showError:error.localizedDescription ?: @"Impossibile rimuovere lo sfondo."];
        }
    }
}

#pragma mark - Document picker

- (void)documentPicker:(UIDocumentPickerViewController*)controller
 didPickDocumentsAtURLs:(NSArray<NSURL*>*)urls {
    (void)controller;
    NSURL* source = urls.firstObject;
    if (source == nil || self.wallpaperOperationInFlight) return;

    self.wallpaperOperationInFlight = YES;
    self.wallpaperOperationGeneration += 1;
    NSUInteger generation = self.wallpaperOperationGeneration;
    [self.tableView reloadSections:[NSIndexSet indexSetWithIndex:MOSAICAppearanceSectionWallpaper]
                  withRowAnimation:UITableViewRowAnimationNone];

    __weak __typeof__(self) weakSelf = self;
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
        NSError* error = nil;
        BOOL installed = [MOSAICDesktopAppearance.sharedAppearance
            installWallpaperFromURL:source error:&error];
        dispatch_async(dispatch_get_main_queue(), ^{
            __strong __typeof__(weakSelf) strongSelf = weakSelf;
            if (strongSelf == nil || generation != strongSelf.wallpaperOperationGeneration) return;
            strongSelf.wallpaperOperationInFlight = NO;
            [strongSelf.tableView reloadSections:
                [NSIndexSet indexSetWithIndex:MOSAICAppearanceSectionWallpaper]
                                    withRowAnimation:UITableViewRowAnimationFade];
            if (!installed) {
                [strongSelf showError:error.localizedDescription ?: @"Impossibile impostare lo sfondo."];
            }
        });
    });
}

- (void)showError:(NSString*)message {
    UIAlertController* alert = [UIAlertController alertControllerWithTitle:@"Aspetto"
                                                                   message:message
                                                            preferredStyle:UIAlertControllerStyleAlert];
    [alert addAction:[UIAlertAction actionWithTitle:@"OK"
                                             style:UIAlertActionStyleDefault
                                           handler:nil]];
    [self presentViewController:alert animated:YES completion:nil];
}

@end

NS_ASSUME_NONNULL_END
