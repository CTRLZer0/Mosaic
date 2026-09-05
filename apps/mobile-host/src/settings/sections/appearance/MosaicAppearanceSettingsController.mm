/*
 * Mosaic — desktop appearance settings.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: dock placement, desktop theme and custom wallpaper configuration.
 * Changelog:
 * - 2026-09-04: refine Appearance row density, controls, wallpaper preview border and typography for desktop Settings.
 * - 2026-08-28: avoid self-triggered table rebuilds and move wallpaper processing off-main.
 * - 2026-08-28: initial implementation.
 */
#import "MosaicAppearanceSettingsController.h"

#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>

#import "MosaicDesktopAppearance.h"
#import "MosaicAppleDesignTokens.h"
#import "MosaicLocalization.h"
#import "MosaicPresentationThemeRegistry.h"
#import "MosaicSettingsIconStyle.h"
#import "MosaicVisualRole.h"

NS_ASSUME_NONNULL_BEGIN

static NSString* const kThemeKey = @"MOSAICTheme";
static NSString* const kReduceMotionKey = @"MOSAICReduceMotion";

// Keep main's existing persistence contract (Automatico/Chiaro/Scuro) so the
// desktop controller continues to apply the selected interface appearance.
// Only presentation is localized here; no global presentation-theme system is
// pulled in from ui/dual-style-system.
static NSString* MOSAICThemeDisplayName(NSString* storedValue) {
    if ([storedValue isEqualToString:@"Chiaro"]) return MOSAICL(@"appearance.theme.light");
    if ([storedValue isEqualToString:@"Scuro"]) return MOSAICL(@"appearance.theme.dark");
    return MOSAICL(@"appearance.theme.automatic");
}

static NSString* MOSAICThemeStoredValueForDisplayName(NSString* displayName) {
    if ([displayName isEqualToString:MOSAICL(@"appearance.theme.light")]) return @"Chiaro";
    if ([displayName isEqualToString:MOSAICL(@"appearance.theme.dark")]) return @"Scuro";
    return @"Automatico";
}

static UIImage* _Nullable MOSAICAppearanceRowIcon(NSString* title) {
    static NSDictionary<NSString*, NSArray*>* styles;
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{
        styles = @{
            MOSAICL(@"appearance.theme.title") : @[ @"circle.lefthalf.filled", UIColor.systemGrayColor ],
            MOSAICL(@"appearance.icon_style.title") : @[ @"square.grid.2x2", UIColor.systemBlueColor ],
            MOSAICL(@"appearance.reduce_motion.title") : @[ @"figure.walk.motion", UIColor.systemBlueColor ],
            MOSAICL(@"appearance.dock.position") : @[ @"dock.rectangle", UIColor.systemIndigoColor ],
            MOSAICL(@"appearance.dock.auto_hide") : @[ @"eye.slash.fill", UIColor.systemPurpleColor ],
            MOSAICL(@"appearance.dock.behavior") : @[ @"rectangle.split.3x1.fill", UIColor.systemTealColor ],
            MOSAICL(@"appearance.wallpaper.current") : @[ @"photo.fill", UIColor.systemBlueColor ],
            MOSAICL(@"appearance.wallpaper.choose") : @[ @"photo.on.rectangle.angled", UIColor.systemBlueColor ],
            MOSAICL(@"appearance.wallpaper.blur") : @[ @"drop.fill", UIColor.systemCyanColor ],
            MOSAICL(@"appearance.wallpaper.dimming") : @[ @"sun.min.fill", UIColor.systemOrangeColor ],
            MOSAICL(@"appearance.wallpaper.restore") : @[ @"arrow.counterclockwise", UIColor.systemRedColor ],
        };
    });
    NSArray* style = styles[title];
    if (style.count != 2) return nil;
    return MOSAICSettingsStyledIcon(style[0], style[1], MOSAICAppleSettingsIconTileSize(), MOSAICAppleSettingsIconSymbolSize());
}

typedef NS_ENUM(NSInteger, MOSAICAppearanceSection) {
    MOSAICAppearanceSectionDesktop = 0,
    MOSAICAppearanceSectionDock,
    MOSAICAppearanceSectionWallpaper,
    MOSAICAppearanceSectionCount,
};

typedef NS_ENUM(NSInteger, MOSAICDesktopRow) {
    MOSAICDesktopRowTheme = 0,
    MOSAICDesktopRowIconStyle,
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
    self.title = MOSAICL(@"settings.appearance.title");
    self.tableView.backgroundColor = UIColor.clearColor;
    self.tableView.separatorColor = [UIColor.separatorColor colorWithAlphaComponent:0.42];
    self.tableView.rowHeight = MOSAICAppleSettingsRowHeight();
    if (@available(iOS 15.0, *)) self.tableView.sectionHeaderTopPadding = 8.0;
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

- (void)tableView:(UITableView*)tableView
  willDisplayCell:(UITableViewCell*)cell
forRowAtIndexPath:(NSIndexPath*)indexPath {
    (void)tableView;
    (void)indexPath;
    if (cell.mosaicVisualRole.length == 0) cell.mosaicVisualRole = MosaicVisualRoleSettingsRow;
    MosaicApplyActivePresentationVisualStyleToView(cell);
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
        case MOSAICAppearanceSectionDesktop: return MOSAICL(@"appearance.section.desktop");
        case MOSAICAppearanceSectionDock: return MOSAICL(@"appearance.section.dock");
        case MOSAICAppearanceSectionWallpaper: return MOSAICL(@"appearance.section.wallpaper");
        case MOSAICAppearanceSectionCount: break;
    }
    return nil;
}

- (nullable NSString*)tableView:(UITableView*)tableView titleForFooterInSection:(NSInteger)section {
    (void)tableView;
    if (section == MOSAICAppearanceSectionDesktop) {
        return MOSAICL(@"appearance.footer.icon_style");
    }
    if (section == MOSAICAppearanceSectionDock) {
        return MOSAICL(@"appearance.footer.dock");
    }
    if (section == MOSAICAppearanceSectionWallpaper) {
        return MOSAICL(@"appearance.footer.wallpaper");
    }
    return nil;
}

- (UITableViewCell*)valueCellWithTitle:(NSString*)title value:(NSString*)value {
    UITableViewCell* cell = [[UITableViewCell alloc]
        initWithStyle:UITableViewCellStyleValue1 reuseIdentifier:nil];
    cell.textLabel.text = title;
    cell.imageView.image = MOSAICAppearanceRowIcon(title);
    cell.detailTextLabel.text = value;
    cell.textLabel.font = MOSAICAppleFontBody();
    cell.detailTextLabel.font = MOSAICAppleFontDetail();
    cell.detailTextLabel.textColor = UIColor.secondaryLabelColor;
    cell.accessoryType = UITableViewCellAccessoryDisclosureIndicator;
    return cell;
}

- (UITableViewCell*)switchCellWithTitle:(NSString*)title
                                  value:(BOOL)value
                                 action:(SEL)action {
    UITableViewCell* cell = [[UITableViewCell alloc]
        initWithStyle:UITableViewCellStyleDefault reuseIdentifier:nil];
    cell.textLabel.text = title;
    cell.textLabel.font = MOSAICAppleFontBody();
    cell.imageView.image = MOSAICAppearanceRowIcon(title);
    UISwitch* control = [[UISwitch alloc] initWithFrame:CGRectZero];
    control.on = value;
    control.transform = CGAffineTransformMakeScale(MOSAICAppleCompactControlScale(), MOSAICAppleCompactControlScale());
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
            NSString* storedTheme = [NSUserDefaults.standardUserDefaults stringForKey:kThemeKey] ?: @"Automatico";
            return [self valueCellWithTitle:MOSAICL(@"appearance.theme.title")
                                      value:MOSAICThemeDisplayName(storedTheme)];
        }
        if (indexPath.row == MOSAICDesktopRowIconStyle) {
            return [self valueCellWithTitle:MOSAICL(@"appearance.icon_style.title")
                                      value:MOSAICSettingsIconStyleDisplayName(MOSAICCurrentSettingsIconStyle())];
        }
        BOOL reduceMotion = [NSUserDefaults.standardUserDefaults boolForKey:kReduceMotionKey];
        return [self switchCellWithTitle:MOSAICL(@"appearance.reduce_motion.title")
                                   value:reduceMotion
                                  action:@selector(reduceMotionChanged:)];
    }

    if (indexPath.section == MOSAICAppearanceSectionDock) {
        switch ((MOSAICDockRow)indexPath.row) {
            case MOSAICDockRowEdge: {
                NSString* value = MOSAICL(@"appearance.dock.left");
                if (self.appearance.dockEdge == MOSAICDockEdgeRight) value = MOSAICL(@"appearance.dock.right");
                if (self.appearance.dockEdge == MOSAICDockEdgeBottom) value = MOSAICL(@"appearance.dock.bottom");
                return [self valueCellWithTitle:MOSAICL(@"appearance.dock.position") value:value];
            }
            case MOSAICDockRowAutoHide:
                return [self switchCellWithTitle:MOSAICL(@"appearance.dock.auto_hide")
                                           value:self.appearance.dockAutoHide
                                          action:@selector(autoHideChanged:)];
            case MOSAICDockRowLayout:
                return [self valueCellWithTitle:MOSAICL(@"appearance.dock.behavior")
                                           value:self.appearance.dockLayoutMode == MOSAICDockLayoutModePinned
                                               ? MOSAICL(@"appearance.dock.pinned")
                                               : MOSAICL(@"appearance.dock.overlay")];
            case MOSAICDockRowCount: break;
        }
    }

    switch ((MOSAICWallpaperRow)indexPath.row) {
        case MOSAICWallpaperRowPreview: {
            UITableViewCell* cell = [[UITableViewCell alloc]
                initWithStyle:UITableViewCellStyleSubtitle reuseIdentifier:nil];
            cell.textLabel.text = MOSAICL(@"appearance.wallpaper.current");
            cell.detailTextLabel.text = self.wallpaperOperationInFlight
                ? MOSAICL(@"common.processing") : self.appearance.wallpaperDisplayName;
            UIImage* image = self.appearance.wallpaperImage;
            cell.imageView.image = image ?: [UIImage systemImageNamed:@"rectangle.fill"];
            cell.imageView.contentMode = UIViewContentModeScaleAspectFill;
            cell.imageView.clipsToBounds = YES;
            MOSAICAppleApplyContinuousCorner(cell.imageView.layer, MOSAICAppleRadiusCompact());
            cell.imageView.layer.borderWidth = 0.5;
            cell.imageView.layer.borderColor = [UIColor.separatorColor colorWithAlphaComponent:0.40].CGColor;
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
            cell.textLabel.text = MOSAICL(@"appearance.wallpaper.choose");
            cell.imageView.image = MOSAICAppearanceRowIcon(cell.textLabel.text);
            cell.accessoryType = UITableViewCellAccessoryDisclosureIndicator;
            cell.userInteractionEnabled = !self.wallpaperOperationInFlight;
            cell.textLabel.textColor = self.wallpaperOperationInFlight
                ? UIColor.tertiaryLabelColor : UIColor.labelColor;
            return cell;
        }
        case MOSAICWallpaperRowBlur:
            return [self switchCellWithTitle:MOSAICL(@"appearance.wallpaper.blur")
                                       value:self.appearance.wallpaperBlurEnabled
                                      action:@selector(blurChanged:)];
        case MOSAICWallpaperRowDim: {
            UITableViewCell* cell = [[UITableViewCell alloc]
                initWithStyle:UITableViewCellStyleDefault reuseIdentifier:nil];
            cell.textLabel.text = MOSAICL(@"appearance.wallpaper.dimming");
            cell.imageView.image = MOSAICAppearanceRowIcon(cell.textLabel.text);
            UISlider* slider = [[UISlider alloc] initWithFrame:CGRectMake(0, 0, 180, 32)];
            slider.minimumValue = 0.0f;
            slider.maximumValue = 0.85f;
            slider.value = (float)self.appearance.wallpaperDimAmount;
            slider.continuous = YES;
            slider.transform = CGAffineTransformMakeScale(1.0, MOSAICAppleCompactControlScale());
            [slider addTarget:self action:@selector(dimChanged:)
             forControlEvents:UIControlEventValueChanged];
            cell.accessoryView = slider;
            cell.selectionStyle = UITableViewCellSelectionStyleNone;
            return cell;
        }
        case MOSAICWallpaperRowRemove: {
            UITableViewCell* cell = [[UITableViewCell alloc]
                initWithStyle:UITableViewCellStyleDefault reuseIdentifier:nil];
            cell.textLabel.text = MOSAICL(@"appearance.wallpaper.restore");
            cell.imageView.image = MOSAICAppearanceRowIcon(cell.textLabel.text);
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
    [picker addAction:[UIAlertAction actionWithTitle:MOSAICL(@"common.cancel")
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
        NSString* storedTheme = [NSUserDefaults.standardUserDefaults stringForKey:kThemeKey] ?: @"Automatico";
        NSString* current = MOSAICThemeDisplayName(storedTheme);
        NSArray<NSString*>* options = @[
            MOSAICL(@"appearance.theme.automatic"),
            MOSAICL(@"appearance.theme.light"),
            MOSAICL(@"appearance.theme.dark"),
        ];
        [self showChoiceWithTitle:MOSAICL(@"appearance.theme.title")
                          options:options selected:current source:source
                          handler:^(NSString* value) {
            [self performLocalAppearanceMutation:^{
                [NSUserDefaults.standardUserDefaults setObject:MOSAICThemeStoredValueForDisplayName(value)
                                                        forKey:kThemeKey];
                [NSNotificationCenter.defaultCenter
                    postNotificationName:MOSAICDesktopAppearanceDidChangeNotification
                                  object:self.appearance];
            } reload:YES];
        }];
        return;
    }

    if (indexPath.section == MOSAICAppearanceSectionDesktop &&
        indexPath.row == MOSAICDesktopRowIconStyle) {
        NSString* colorful = MOSAICSettingsIconStyleDisplayName(MOSAICSettingsIconStyleColorful);
        NSString* minimal = MOSAICSettingsIconStyleDisplayName(MOSAICSettingsIconStyleMinimal);
        NSString* system = MOSAICSettingsIconStyleDisplayName(MOSAICSettingsIconStyleSystem);
        NSArray<NSString*>* options = @[ colorful, minimal, system ];
        NSString* current = MOSAICSettingsIconStyleDisplayName(MOSAICCurrentSettingsIconStyle());
        [self showChoiceWithTitle:MOSAICL(@"appearance.icon_style.title")
                          options:options selected:current source:source
                          handler:^(NSString* value) {
            MOSAICSettingsIconStyle style = [value isEqualToString:minimal]
                ? MOSAICSettingsIconStyleMinimal
                : [value isEqualToString:system]
                    ? MOSAICSettingsIconStyleSystem : MOSAICSettingsIconStyleColorful;
            [NSUserDefaults.standardUserDefaults setInteger:style forKey:MOSAICSettingsIconStyleDefaultsKey];
            [NSNotificationCenter.defaultCenter postNotificationName:MOSAICSettingsIconStyleDidChangeNotification
                                                              object:nil];
            [self.tableView reloadData];
        }];
        return;
    }

    if (indexPath.section == MOSAICAppearanceSectionDock) {
        if (indexPath.row == MOSAICDockRowEdge) {
            NSString* left = MOSAICL(@"appearance.dock.left");
            NSString* right = MOSAICL(@"appearance.dock.right");
            NSString* bottom = MOSAICL(@"appearance.dock.bottom");
            NSString* current = self.appearance.dockEdge == MOSAICDockEdgeLeft ? left
                : self.appearance.dockEdge == MOSAICDockEdgeRight ? right : bottom;
            [self showChoiceWithTitle:MOSAICL(@"appearance.dock.position_title")
                              options:@[ left, right, bottom ] selected:current source:source
                              handler:^(NSString* value) {
                [self performLocalAppearanceMutation:^{
                    if ([value isEqualToString:right]) {
                        self.appearance.dockEdge = MOSAICDockEdgeRight;
                    } else if ([value isEqualToString:bottom]) {
                        self.appearance.dockEdge = MOSAICDockEdgeBottom;
                    } else {
                        self.appearance.dockEdge = MOSAICDockEdgeLeft;
                    }
                } reload:YES];
            }];
        } else if (indexPath.row == MOSAICDockRowLayout) {
            NSString* overlay = MOSAICL(@"appearance.dock.overlay");
            NSString* pinned = MOSAICL(@"appearance.dock.pinned");
            NSString* current = self.appearance.dockLayoutMode == MOSAICDockLayoutModePinned
                ? pinned : overlay;
            [self showChoiceWithTitle:MOSAICL(@"appearance.dock.behavior_title")
                              options:@[ overlay, pinned ] selected:current source:source
                              handler:^(NSString* value) {
                [self performLocalAppearanceMutation:^{
                    self.appearance.dockLayoutMode = [value isEqualToString:pinned]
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
            if (![self.appearance clearWallpaper:&error]) {
                // Presented below after mutation suppression is released.
            }
        } reload:YES];
        if (error != nil) {
            [self showError:error.localizedDescription ?: @"Unable to Remove Wallpaper."];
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
                [strongSelf showError:error.localizedDescription ?: @"Unable to Set Wallpaper."];
            }
        });
    });
}

- (void)showError:(NSString*)message {
    UIAlertController* alert = [UIAlertController alertControllerWithTitle:MOSAICL(@"settings.appearance.title")
                                                                   message:message
                                                            preferredStyle:UIAlertControllerStyleAlert];
    [alert addAction:[UIAlertAction actionWithTitle:MOSAICL(@"common.ok")
                                             style:UIAlertActionStyleDefault
                                           handler:nil]];
    [self presentViewController:alert animated:YES completion:nil];
}

@end

NS_ASSUME_NONNULL_END
