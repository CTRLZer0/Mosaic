/*
 * Mosaic — responsive settings pages.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: category-local settings models that avoid repository-wide work on appearance.
 * Changelog:
 * - 2026-09-04: refine responsive Settings row density, control scale, typography and separators.
 * - 2026-08-29: add a local terminal username preference, defaulting to admin.
 * - 2026-08-28: initial implementation.
 */
#import "MosaicResponsiveSettingsController.h"

#import "MosaicLocalization.h"
#import "MosaicAppleDesignTokens.h"
#import "MosaicCertificate.h"
#import "MosaicLibrary.h"
#import "MosaicKeyboardSettingsController.h"
#import "MosaicOptionPickerController.h"
#import "MosaicSettingsController.h"
#import "MosaicSettingsIconStyle.h"
#import "MosaicVisualRole.h"
#import "MosaicPresentationThemeRegistry.h"
#import "MosaicTerminalPreferences.h"

NS_ASSUME_NONNULL_BEGIN

static NSString* const kTapActionKey = @"MOSAICTapAction";
static NSString* const kDragReorderKey = @"MOSAICDragReorder";
static NSString* const kLongPressMenuKey = @"MOSAICLongPressMenu";
static NSString* const kAutomaticAOTKey = @"MOSAICAutomaticAOT";
static NSString* const kBackgroundPreparationKey = @"MOSAICBackgroundPreparation";
static NSString* const kPreferCompatibilityKey = @"MOSAICPreferCompatibility";
static NSString* const kGraphicsBackendKey = @"MOSAICGraphicsBackend";
static NSString* const kGraphicsValidationKey = @"MOSAICGraphicsValidation";
static NSString* const kLegacyGraphicsValidationKey = @"MOSAICGraphicsValidtion";
static NSString* const kLogVerbosityKey = @"MOSAICLogVerbosity";
static NSString* const kEditScreenRequestNotification = @"MOSAICEditScreenRequest";

static NSString* const kBackendMetal = @"metal";
static NSString* const kBackendOpenGL = @"opengl";
static NSString* const kBackendVulkan = @"vulkan";
static NSString* const kValidationDisabled = @"disabled";
static NSString* const kValidationStandard = @"standard";
static NSString* const kValidationComplete = @"complete";
static NSString* const kVerbosityMinimal = @"minimal";
static NSString* const kVerbosityNormal = @"normal";
static NSString* const kVerbosityDetailed = @"detailed";
static NSString* const kVerbosityTrace = @"trace";


static NSString* MOSAICNormalizedBackendToken(NSString* value) {
    NSString* lower = value.lowercaseString;
    if ([lower isEqualToString:kBackendOpenGL] || [lower hasPrefix:@"opengl"]) return kBackendOpenGL;
    if ([lower isEqualToString:kBackendVulkan] || [lower hasPrefix:@"vulkan"]) return kBackendVulkan;
    return kBackendMetal;
}

static NSString* MOSAICBackendDisplayName(NSString* token) {
    if ([token isEqualToString:kBackendOpenGL]) return MOSAICL(@"settings.general.opengl_angle");
    if ([token isEqualToString:kBackendVulkan]) return MOSAICL(@"settings.general.vulkan_moltenvk");
    return MOSAICL(@"settings.general.metal_preferred");
}

static NSString* MOSAICNormalizedValidationToken(NSString* value) {
    NSString* lower = value.lowercaseString;
    if ([lower isEqualToString:kValidationStandard] || [lower hasPrefix:@"standard"]) return kValidationStandard;
    if ([lower isEqualToString:kValidationComplete] || [lower hasPrefix:@"complete"]) return kValidationComplete;
    return kValidationDisabled;
}

static NSString* MOSAICValidationDisplayName(NSString* token) {
    if ([token isEqualToString:kValidationStandard]) return MOSAICL(@"settings.general.validation_standard");
    if ([token isEqualToString:kValidationComplete]) return MOSAICL(@"settings.general.validation_complete");
    return MOSAICL(@"settings.general.validation_disabled");
}

static NSString* MOSAICNormalizedVerbosityToken(NSString* value) {
    NSString* lower = value.lowercaseString;
    if ([lower isEqualToString:kVerbosityMinimal]) return kVerbosityMinimal;
    if ([lower isEqualToString:kVerbosityDetailed]) return kVerbosityDetailed;
    if ([lower isEqualToString:kVerbosityTrace]) return kVerbosityTrace;
    return kVerbosityNormal;
}

static NSString* MOSAICVerbosityDisplayName(NSString* token) {
    if ([token isEqualToString:kVerbosityMinimal]) return MOSAICL(@"settings.general.verbosity_minimal");
    if ([token isEqualToString:kVerbosityDetailed]) return MOSAICL(@"settings.general.verbosity_detailed");
    if ([token isEqualToString:kVerbosityTrace]) return MOSAICL(@"settings.general.verbosity_trace");
    return MOSAICL(@"settings.general.verbosity_normal");
}

static NSString* MOSAICLanguageNativeName(NSString* code) {
    for (NSDictionary<NSString*, id>* record in MOSAICAvailableLanguages()) {
        if (![record[@"code"] isKindOfClass:NSString.class] ||
            ![record[@"code"] isEqualToString:code]) continue;
        NSString* nativeName = [record[@"native_name"] isKindOfClass:NSString.class]
            ? record[@"native_name"] : nil;
        NSString* name = [record[@"name"] isKindOfClass:NSString.class] ? record[@"name"] : nil;
        return nativeName.length > 0 ? nativeName : (name.length > 0 ? name : code);
    }
    return code;
}

static NSString* MOSAICLanguageSelectionDisplayName(void) {
    NSString* stored = [NSUserDefaults.standardUserDefaults stringForKey:MOSAICLanguageDefaultsKey];
    NSString* resolved = MOSAICCurrentLanguageCode();
    if (stored.length == 0 || [stored isEqualToString:@"system"]) {
        return MOSAICLF(@"settings.general.language_system_format", MOSAICLanguageNativeName(resolved));
    }
    return MOSAICLanguageNativeName(resolved);
}

typedef NS_ENUM(NSInteger, MOSAICResponsiveRowKind) {
    MOSAICResponsiveRowKindValue = 0,
    MOSAICResponsiveRowKindSwitch,
    MOSAICResponsiveRowKindPicker,
    MOSAICResponsiveRowKindAction,
    MOSAICResponsiveRowKindCertificate,
};

static UIImage* MOSAICResponsiveSettingsRowIcon(NSString* rowKey) {
    static NSDictionary<NSString*, NSArray*>* styles;
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{
        styles = @{
            @"settings.general.language" : @[ @"globe", UIColor.systemBlueColor ],
            @"settings.general.tap_an_app" : @[ @"hand.tap.fill", UIColor.systemBlueColor ],
            @"settings.general.drag_to_reorder" : @[ @"arrow.up.arrow.down", UIColor.systemIndigoColor ],
            @"settings.general.long_press_menu" : @[ @"hand.point.up.left.fill", UIColor.systemOrangeColor ],
            @"settings.general.edit_desktop" : @[ @"rectangle.3.group.fill", UIColor.systemPurpleColor ],
            @"settings.general.terminal_username" : @[ @"terminal.fill", UIColor.systemGrayColor ],
            @"settings.general.keyboard" : @[ @"keyboard", UIColor.systemGrayColor ],
            @"settings.general.signing_certificate" : @[ @"checkmark.seal.fill", UIColor.systemGreenColor ],
            @"settings.runtime.title" : @[ @"cpu.fill", UIColor.systemOrangeColor ],
            @"settings.general.preference" : @[ @"slider.horizontal.3", UIColor.systemBlueColor ],
            @"settings.general.automatic_aot_preparation" : @[ @"bolt.fill", UIColor.systemYellowColor ],
            @"settings.general.background_preparation" : @[ @"clock.arrow.circlepath", UIColor.systemTealColor ],
            @"settings.general.clear_aot_cache" : @[ @"trash.slash.fill", UIColor.systemRedColor ],
            @"settings.general.preferred_backend" : @[ @"gpu", UIColor.systemPurpleColor ],
            @"settings.general.graphics_validation" : @[ @"checkmark.shield.fill", UIColor.systemGreenColor ],
            @"settings.general.metal" : @[ @"apple.logo", UIColor.systemGrayColor ],
            @"settings.general.opengl_angle" : @[ @"cube.fill", UIColor.systemBlueColor ],
            @"settings.general.vulkan_moltenvk" : @[ @"triangle.fill", UIColor.systemRedColor ],
            @"settings.general.host_bundle" : @[ @"shippingbox.fill", UIColor.systemBlueColor ],
            @"settings.general.architectures" : @[ @"memorychip.fill", UIColor.systemPurpleColor ],
            @"settings.general.execution_provider" : @[ @"bolt.horizontal.fill", UIColor.systemOrangeColor ],
            @"settings.general.tracing_api" : @[ @"waveform.path.ecg", UIColor.systemTealColor ],
            @"settings.general.symbol_tracing" : @[ @"textformat.abc", UIColor.systemIndigoColor ],
            @"settings.general.objective_c_selector_tracing" : @[ @"curlybraces", UIColor.systemPinkColor ],
            @"settings.general.framework_routing_diagnostics" : @[ @"point.3.connected.trianglepath.dotted", UIColor.systemBlueColor ],
            @"settings.general.compatibility_override" : @[ @"switch.2", UIColor.systemOrangeColor ],
            @"settings.general.performance_counters" : @[ @"gauge.with.dots.needle.50percent", UIColor.systemGreenColor ],
            @"settings.general.aot_debug_information" : @[ @"ladybug.fill", UIColor.systemRedColor ],
            @"logs.overview.log_verbosity" : @[ @"doc.text.magnifyingglass", UIColor.systemGrayColor ],
        };
    });
    NSArray* style = styles[rowKey];
    if (style.count != 2) return nil;
    NSString* symbolName = style[0];
    UIColor* color = style[1];
    CGSize size = MOSAICAppleSettingsIconTileSize();
    if ([rowKey isEqualToString:@"settings.general.opengl_angle"]) {
        return MOSAICSettingsBrandIcon(@"opengl", symbolName, color, size, MOSAICAppleSettingsIconSymbolSize());
    }
    if ([rowKey isEqualToString:@"settings.general.vulkan_moltenvk"]) {
        return MOSAICSettingsBrandIcon(@"vulkan", symbolName, color, size, MOSAICAppleSettingsIconSymbolSize());
    }
    return MOSAICSettingsStyledIcon(symbolName, color, size, MOSAICAppleSettingsIconSymbolSize());
}

@interface MosaicResponsiveSettingsController ()
@property(nonatomic, assign) MOSAICResponsiveSettingsMode mode;
@property(nonatomic, copy) NSArray<NSArray<NSDictionary*>*>* sections;
@end

@implementation MosaicResponsiveSettingsController

- (instancetype)initWithMode:(MOSAICResponsiveSettingsMode)mode {
    self = [super initWithStyle:UITableViewStyleInsetGrouped];
    if (self) _mode = mode;
    return self;
}

- (void)viewDidLoad {
    [super viewDidLoad];
    [NSNotificationCenter.defaultCenter addObserver:self
                                           selector:@selector(languageDidChange:)
                                               name:MOSAICLanguageDidChangeNotification
                                             object:nil];
    self.title = [self titleForMode];
    self.tableView.backgroundColor = UIColor.clearColor;
    self.tableView.separatorColor = [UIColor.separatorColor colorWithAlphaComponent:0.42];
    self.tableView.rowHeight = MOSAICAppleSettingsRowHeight();
    if (@available(iOS 15.0, *)) self.tableView.sectionHeaderTopPadding = 8.0;
    self.navigationItem.rightBarButtonItem = [[UIBarButtonItem alloc]
        initWithImage:[UIImage systemImageNamed:@"xmark"]
                style:UIBarButtonItemStylePlain
               target:self
               action:@selector(closeSettings)];
    [self rebuildLocalModel];
}

- (void)dealloc {
    [NSNotificationCenter.defaultCenter removeObserver:self];
}

- (void)languageDidChange:(NSNotification*)notification {
    (void)notification;
    self.title = [self titleForMode];
    [self rebuildLocalModel];
}

- (void)viewWillAppear:(BOOL)animated {
    [super viewWillAppear:animated];
    // Category-local rebuilds are O(number of visible rows): no filesystem or
    // log traversal is performed here.
    [self rebuildLocalModel];
}

- (NSString*)titleForMode {
    switch (self.mode) {
        case MOSAICResponsiveSettingsModeGeneral: return MOSAICL(@"settings.general.mode_general");
        case MOSAICResponsiveSettingsModeExecution: return MOSAICL(@"settings.general.mode_execution");
        case MOSAICResponsiveSettingsModeCompatibility: return MOSAICL(@"settings.general.mode_compatibility");
        case MOSAICResponsiveSettingsModeDeveloper: return MOSAICL(@"settings.general.mode_developer");
    }
}

- (void)closeSettings {
    [self.splitViewController dismissViewControllerAnimated:YES completion:nil];
}

- (void)rebuildLocalModel {
    NSUserDefaults* defaults = NSUserDefaults.standardUserDefaults;
    switch (self.mode) {
        case MOSAICResponsiveSettingsModeGeneral: {
            NSInteger tap = [defaults integerForKey:kTapActionKey];
            NSString* certificate = MOSAICCertificateDescription() ?: MOSAICL(@"common.none");
            NSString* terminalUsername = MOSAICTerminalUsername();
            self.sections = @[
                @[
                    @{ @"titleKey": @"settings.general.language", @"value": MOSAICLanguageSelectionDisplayName(),
                       @"kind": @(MOSAICResponsiveRowKindPicker), @"action": @"language" },
                    @{ @"titleKey": @"settings.general.tap_an_app", @"value": tap == 1 ? MOSAICL(@"settings.general.show_details") : MOSAICL(@"settings.general.open_immediately"),
                       @"kind": @(MOSAICResponsiveRowKindPicker), @"action": @"tap" },
                    @{ @"titleKey": @"settings.general.drag_to_reorder", @"key": kDragReorderKey,
                       @"default": @YES, @"kind": @(MOSAICResponsiveRowKindSwitch) },
                    @{ @"titleKey": @"settings.general.long_press_menu", @"key": kLongPressMenuKey,
                       @"default": @YES, @"kind": @(MOSAICResponsiveRowKindSwitch) },
                    @{ @"titleKey": @"settings.general.edit_desktop", @"kind": @(MOSAICResponsiveRowKindAction),
                       @"action": @"edit" },
                ],
                @[
                    @{ @"titleKey": @"settings.general.terminal_username", @"value": terminalUsername,
                       @"kind": @(MOSAICResponsiveRowKindPicker), @"action": @"terminalUsername" },
                    @{ @"titleKey": @"settings.general.keyboard", @"valueKey": @"settings.keyboard.summary",
                       @"kind": @(MOSAICResponsiveRowKindPicker), @"action": @"keyboard" },
                ],
                @[
                    @{ @"titleKey": @"settings.general.signing_certificate", @"value": certificate,
                       @"kind": @(MOSAICResponsiveRowKindCertificate) },
                ],
            ];
            break;
        }
        case MOSAICResponsiveSettingsModeExecution: {
            NSString* preference = [defaults boolForKey:kPreferCompatibilityKey]
                ? MOSAICL(@"settings.general.compatibility") : MOSAICL(@"settings.general.performance");
            self.sections = @[
                @[
                    @{ @"titleKey": @"settings.runtime.title", @"valueKey": @"settings.general.aot_arm64",
                       @"kind": @(MOSAICResponsiveRowKindValue) },
                    @{ @"titleKey": @"settings.general.preference", @"value": preference,
                       @"kind": @(MOSAICResponsiveRowKindPicker), @"action": @"preference" },
                    @{ @"titleKey": @"settings.general.automatic_aot_preparation", @"key": kAutomaticAOTKey,
                       @"default": @YES, @"kind": @(MOSAICResponsiveRowKindSwitch) },
                    @{ @"titleKey": @"settings.general.background_preparation", @"key": kBackgroundPreparationKey,
                       @"default": @YES, @"kind": @(MOSAICResponsiveRowKindSwitch) },
                ],
                @[
                    @{ @"titleKey": @"settings.general.clear_aot_cache", @"kind": @(MOSAICResponsiveRowKindAction),
                       @"action": @"clearAOT" },
                ],
            ];
            break;
        }
        case MOSAICResponsiveSettingsModeCompatibility: {
            NSString* backendToken = MOSAICNormalizedBackendToken([defaults stringForKey:kGraphicsBackendKey] ?: kBackendMetal);
            [defaults setObject:backendToken forKey:kGraphicsBackendKey];
            NSString* legacyValidation = [defaults stringForKey:kLegacyGraphicsValidationKey];
            NSString* validationToken = MOSAICNormalizedValidationToken(
                [defaults stringForKey:kGraphicsValidationKey] ?: legacyValidation ?: kValidationDisabled);
            [defaults setObject:validationToken forKey:kGraphicsValidationKey];
            [defaults removeObjectForKey:kLegacyGraphicsValidationKey];
            self.sections = @[
                @[
                    @{ @"titleKey": @"settings.general.preferred_backend", @"value": MOSAICBackendDisplayName(backendToken),
                       @"backendToken": backendToken, @"kind": @(MOSAICResponsiveRowKindPicker), @"action": @"graphics" },
                    @{ @"titleKey": @"settings.general.graphics_validation", @"value": MOSAICValidationDisplayName(validationToken),
                       @"kind": @(MOSAICResponsiveRowKindPicker), @"action": @"validation" },
                ],
                @[
                    @{ @"titleKey": @"settings.general.metal", @"valueKey": @"settings.general.rendering_e_compositing_nativi_apple",
                       @"kind": @(MOSAICResponsiveRowKindValue) },
                    @{ @"titleKey": @"settings.general.opengl_angle", @"valueKey": @"settings.general.fallback_for_legacy_apps",
                       @"kind": @(MOSAICResponsiveRowKindValue) },
                    @{ @"titleKey": @"settings.general.vulkan_moltenvk", @"valueKey": @"settings.general.optional_provider",
                       @"kind": @(MOSAICResponsiveRowKindValue) },
                ],
            ];
            break;
        }
        case MOSAICResponsiveSettingsModeDeveloper: {
            NSString* verbosityToken = MOSAICNormalizedVerbosityToken([defaults stringForKey:kLogVerbosityKey] ?: kVerbosityNormal);
            [defaults setObject:verbosityToken forKey:kLogVerbosityKey];
            NSString* verbosity = MOSAICVerbosityDisplayName(verbosityToken);
            self.sections = @[
                @[
                    @{ @"titleKey": @"settings.general.host_bundle", @"value": @"dev.mosaic.Mobile",
                       @"kind": @(MOSAICResponsiveRowKindValue) },
                    @{ @"titleKey": @"settings.general.architectures", @"valueKey": @"settings.general.arm64_arm64e",
                       @"kind": @(MOSAICResponsiveRowKindValue) },
                    @{ @"titleKey": @"settings.general.execution_provider", @"valueKey": @"settings.general.aot_fixed",
                       @"kind": @(MOSAICResponsiveRowKindValue) },
                ],
                @[
                    @{ @"titleKey": @"settings.general.tracing_api", @"key": @"MOSAICAPITracing", @"default": @NO,
                       @"kind": @(MOSAICResponsiveRowKindSwitch) },
                    @{ @"titleKey": @"settings.general.symbol_tracing", @"key": @"MOSAICSymbolTracing", @"default": @NO,
                       @"kind": @(MOSAICResponsiveRowKindSwitch) },
                    @{ @"titleKey": @"settings.general.objective_c_selector_tracing", @"key": @"MOSAICObjCTracing", @"default": @NO,
                       @"kind": @(MOSAICResponsiveRowKindSwitch) },
                    @{ @"titleKey": @"settings.general.framework_routing_diagnostics", @"key": @"MOSAICRoutingDiagnostics", @"default": @NO,
                       @"kind": @(MOSAICResponsiveRowKindSwitch) },
                    @{ @"titleKey": @"settings.general.compatibility_override", @"key": @"MOSAICCompatibilityOverride", @"default": @NO,
                       @"kind": @(MOSAICResponsiveRowKindSwitch) },
                    @{ @"titleKey": @"settings.general.performance_counters", @"key": @"MOSAICPerformanceCounters", @"default": @NO,
                       @"kind": @(MOSAICResponsiveRowKindSwitch) },
                    @{ @"titleKey": @"settings.general.aot_debug_information", @"key": @"MOSAICAOTDebugInfo", @"default": @NO,
                       @"kind": @(MOSAICResponsiveRowKindSwitch) },
                    @{ @"titleKey": @"logs.overview.log_verbosity", @"value": verbosity,
                       @"kind": @(MOSAICResponsiveRowKindPicker), @"action": @"verbosity" },
                ],
            ];
            break;
        }
    }
    [self.tableView reloadData];
}

- (NSInteger)numberOfSectionsInTableView:(UITableView*)tableView {
    (void)tableView;
    return (NSInteger)self.sections.count;
}

- (NSInteger)tableView:(UITableView*)tableView numberOfRowsInSection:(NSInteger)section {
    (void)tableView;
    return (NSInteger)self.sections[section].count;
}

- (nullable NSString*)tableView:(UITableView*)tableView titleForFooterInSection:(NSInteger)section {
    (void)tableView;
    if (section != self.sections.count - 1) return nil;
    switch (self.mode) {
        case MOSAICResponsiveSettingsModeGeneral: return MOSAICL(@"settings.general.footer_general");
        case MOSAICResponsiveSettingsModeExecution: return MOSAICL(@"settings.general.footer_execution");
        case MOSAICResponsiveSettingsModeCompatibility: return MOSAICL(@"settings.general.footer_compatibility");
        case MOSAICResponsiveSettingsModeDeveloper: return MOSAICL(@"settings.general.footer_developer");
    }
}

- (UITableViewCell*)tableView:(UITableView*)tableView
        cellForRowAtIndexPath:(NSIndexPath*)indexPath {
    NSDictionary* row = self.sections[indexPath.section][indexPath.row];
    MOSAICResponsiveRowKind kind = (MOSAICResponsiveRowKind)[row[@"kind"] integerValue];
    if (kind == MOSAICResponsiveRowKindSwitch) {
        UITableViewCell* cell = [tableView dequeueReusableCellWithIdentifier:@"ResponsiveSwitch"];
        if (!cell) {
            cell = [[UITableViewCell alloc] initWithStyle:UITableViewCellStyleDefault
                                          reuseIdentifier:@"ResponsiveSwitch"];
            cell.selectionStyle = UITableViewCellSelectionStyleNone;
            cell.mosaicVisualRole = MosaicVisualRoleSettingsRow;
        }
        NSString* titleKey = row[@"titleKey"];
        cell.textLabel.text = titleKey.length > 0 ? MOSAICL(titleKey) : (row[@"title"] ?: @"");
        cell.textLabel.font = MOSAICAppleFontBody();
        cell.imageView.image = MOSAICResponsiveSettingsRowIcon(titleKey);
        UISwitch* control = [[UISwitch alloc] initWithFrame:CGRectZero];
        NSString* key = row[@"key"];
        id persisted = [NSUserDefaults.standardUserDefaults objectForKey:key];
        control.on = persisted ? [NSUserDefaults.standardUserDefaults boolForKey:key]
                               : [row[@"default"] boolValue];
        control.accessibilityIdentifier = key;
        control.transform = CGAffineTransformMakeScale(MOSAICAppleCompactControlScale(), MOSAICAppleCompactControlScale());
        [control addTarget:self action:@selector(switchChanged:)
          forControlEvents:UIControlEventValueChanged];
        cell.accessoryView = control;
        MosaicApplyActivePresentationVisualStyleToView(cell);
        return cell;
    }

    UITableViewCell* cell = [tableView dequeueReusableCellWithIdentifier:@"ResponsiveValue"];
    if (!cell) {
        cell = [[UITableViewCell alloc] initWithStyle:UITableViewCellStyleValue1
                                      reuseIdentifier:@"ResponsiveValue"];
    }
    cell.mosaicVisualRole = MosaicVisualRoleSettingsRow;
    NSString* titleKey = row[@"titleKey"];
    cell.textLabel.text = titleKey.length > 0 ? MOSAICL(titleKey) : (row[@"title"] ?: @"");
    cell.textLabel.font = MOSAICAppleFontBody();
    NSString* valueKey = row[@"valueKey"];
    NSString* value = valueKey.length > 0 ? MOSAICL(valueKey) : (row[@"value"] ?: @"");
    if ([row[@"action"] isEqualToString:@"graphics"] && [row[@"backendToken"] isEqualToString:kBackendOpenGL]) {
        cell.imageView.image = MOSAICSettingsBrandIcon(@"opengl", @"cube.fill",
            UIColor.systemBlueColor, MOSAICAppleSettingsIconTileSize(), MOSAICAppleSettingsIconSymbolSize());
    } else if ([row[@"action"] isEqualToString:@"graphics"] && [row[@"backendToken"] isEqualToString:kBackendVulkan]) {
        cell.imageView.image = MOSAICSettingsBrandIcon(@"vulkan", @"triangle.fill",
            UIColor.systemRedColor, MOSAICAppleSettingsIconTileSize(), MOSAICAppleSettingsIconSymbolSize());
    } else if ([row[@"action"] isEqualToString:@"graphics"] && [row[@"backendToken"] isEqualToString:kBackendMetal]) {
        cell.imageView.image = MOSAICSettingsStyledIcon(@"apple.logo", UIColor.systemGrayColor,
            MOSAICAppleSettingsIconTileSize(), MOSAICAppleSettingsIconSymbolSize());
    } else {
        cell.imageView.image = MOSAICResponsiveSettingsRowIcon(titleKey);
    }
    cell.detailTextLabel.text = value;
    cell.detailTextLabel.font = MOSAICAppleFontDetail();
    cell.detailTextLabel.textColor = UIColor.secondaryLabelColor;
    cell.textLabel.textColor = UIColor.labelColor;
    cell.selectionStyle = UITableViewCellSelectionStyleNone;
    cell.accessoryType = UITableViewCellAccessoryNone;
    if (kind == MOSAICResponsiveRowKindPicker || kind == MOSAICResponsiveRowKindCertificate) {
        cell.selectionStyle = UITableViewCellSelectionStyleDefault;
        cell.accessoryType = UITableViewCellAccessoryDisclosureIndicator;
    } else if (kind == MOSAICResponsiveRowKindAction) {
        cell.selectionStyle = UITableViewCellSelectionStyleDefault;
        cell.textLabel.textColor = self.view.tintColor;
    }
    MosaicApplyActivePresentationVisualStyleToView(cell);
    return cell;
}

- (void)switchChanged:(UISwitch*)control {
    NSString* key = control.accessibilityIdentifier;
    if (key.length > 0) {
        [NSUserDefaults.standardUserDefaults setBool:control.isOn forKey:key];
    }
}

- (void)tableView:(UITableView*)tableView didSelectRowAtIndexPath:(NSIndexPath*)indexPath {
    [tableView deselectRowAtIndexPath:indexPath animated:YES];
    NSDictionary* row = self.sections[indexPath.section][indexPath.row];
    MOSAICResponsiveRowKind kind = (MOSAICResponsiveRowKind)[row[@"kind"] integerValue];
    if (kind == MOSAICResponsiveRowKindCertificate) {
        MosaicSettingsController* certificate = [[MosaicSettingsController alloc]
            initWithCategory:MOSAICSettingsCategoryCertificate];
        [self.navigationController pushViewController:certificate animated:YES];
        return;
    }
    NSString* action = row[@"action"];
    if ([action isEqualToString:@"edit"]) {
        [NSNotificationCenter.defaultCenter postNotificationName:kEditScreenRequestNotification object:nil];
        [self.splitViewController dismissViewControllerAnimated:YES completion:nil];
    } else if ([action isEqualToString:@"language"]) {
        NSMutableArray<NSString*>* options = [NSMutableArray arrayWithObject:MOSAICL(@"settings.general.language_system")];
        NSMutableArray<NSString*>* values = [NSMutableArray arrayWithObject:@"system"];
        for (NSDictionary<NSString*, id>* record in MOSAICAvailableLanguages()) {
            NSString* code = [record[@"code"] isKindOfClass:NSString.class] ? record[@"code"] : nil;
            if (code.length == 0) continue;
            [values addObject:code];
            [options addObject:MOSAICLanguageNativeName(code)];
        }
        NSString* stored = [NSUserDefaults.standardUserDefaults stringForKey:MOSAICLanguageDefaultsKey] ?: @"system";
        NSUInteger selected = [values indexOfObject:stored];
        if (selected == NSNotFound) selected = 0;
        __weak __typeof__(self) weakSelf = self;
        MosaicOptionPickerController* picker = [[MosaicOptionPickerController alloc]
            initWithTitle:MOSAICL(@"settings.general.language") options:options selectedIndex:(NSInteger)selected
            onSelect:^(NSInteger index) {
                if (index < 0 || (NSUInteger)index >= values.count) return;
                MOSAICSetLanguageCode(values[(NSUInteger)index]);
                [weakSelf rebuildLocalModel];
            }];
        [self.navigationController pushViewController:picker animated:YES];
    } else if ([action isEqualToString:@"tap"]) {
        [self pushPickerWithTitle:MOSAICL(@"settings.general.tap_an_app")
                          options:@[ MOSAICL(@"settings.general.open_immediately"), MOSAICL(@"settings.general.show_details") ]
                           values:@[ @0, @1 ] key:kTapActionKey boolSecond:NO];
    } else if ([action isEqualToString:@"terminalUsername"]) {
        [self presentTerminalUsernameEditor];
    } else if ([action isEqualToString:@"keyboard"]) {
        MosaicKeyboardSettingsController* keyboard = [[MosaicKeyboardSettingsController alloc] init];
        [self.navigationController pushViewController:keyboard animated:YES];
    } else if ([action isEqualToString:@"preference"]) {
        [self pushPickerWithTitle:MOSAICL(@"settings.general.preference")
                          options:@[ MOSAICL(@"settings.general.performance"), MOSAICL(@"settings.general.compatibility") ]
                           values:@[ @0, @1 ] key:kPreferCompatibilityKey boolSecond:YES];
    } else if ([action isEqualToString:@"graphics"]) {
        [self pushPickerWithTitle:MOSAICL(@"settings.general.graphics_backend_title")
                          options:@[ MOSAICL(@"settings.general.metal_preferred"), MOSAICL(@"settings.general.opengl_angle"), MOSAICL(@"settings.general.vulkan_moltenvk") ]
                           values:@[ kBackendMetal, kBackendOpenGL, kBackendVulkan ] key:kGraphicsBackendKey boolSecond:NO];
    } else if ([action isEqualToString:@"validation"]) {
        [self pushPickerWithTitle:MOSAICL(@"settings.general.graphics_validation")
                          options:@[ MOSAICL(@"settings.general.validation_disabled"), MOSAICL(@"settings.general.validation_standard"), MOSAICL(@"settings.general.validation_complete") ]
                           values:@[ kValidationDisabled, kValidationStandard, kValidationComplete ] key:kGraphicsValidationKey boolSecond:NO];
    } else if ([action isEqualToString:@"verbosity"]) {
        [self pushPickerWithTitle:MOSAICL(@"settings.general.log_verbosity_title")
                          options:@[ MOSAICL(@"settings.general.verbosity_minimal"), MOSAICL(@"settings.general.verbosity_normal"), MOSAICL(@"settings.general.verbosity_detailed"), MOSAICL(@"settings.general.verbosity_trace") ]
                           values:@[ kVerbosityMinimal, kVerbosityNormal, kVerbosityDetailed, kVerbosityTrace ] key:kLogVerbosityKey boolSecond:NO];
    } else if ([action isEqualToString:@"clearAOT"]) {
        [self confirmClearAOTCache];
    }
}

- (void)presentTerminalUsernameEditor {
    UIAlertController* alert = [UIAlertController
        alertControllerWithTitle:MOSAICL(@"settings.general.terminal_username")
                         message:MOSAICL(@"settings.general.used_only_in_the_terminal_prompt_letters_numbe")
                  preferredStyle:UIAlertControllerStyleAlert];
    [alert addTextFieldWithConfigurationHandler:^(UITextField* textField) {
        textField.text = MOSAICTerminalUsername();
        textField.placeholder = @"admin";
        textField.autocapitalizationType = UITextAutocapitalizationTypeNone;
        textField.autocorrectionType = UITextAutocorrectionTypeNo;
        textField.smartQuotesType = UITextSmartQuotesTypeNo;
        textField.smartDashesType = UITextSmartDashesTypeNo;
        textField.clearButtonMode = UITextFieldViewModeWhileEditing;
    }];

    __weak __typeof__(self) weakSelf = self;
    [alert addAction:[UIAlertAction actionWithTitle:MOSAICL(@"common.cancel")
                                              style:UIAlertActionStyleCancel
                                            handler:nil]];
    [alert addAction:[UIAlertAction actionWithTitle:MOSAICL(@"settings.general.restore_admin")
                                              style:UIAlertActionStyleDefault
                                            handler:^(UIAlertAction* action) {
        (void)action;
        MOSAICSetTerminalUsername(@"admin");
        [weakSelf rebuildLocalModel];
    }]];
    [alert addAction:[UIAlertAction actionWithTitle:MOSAICL(@"settings.general.save")
                                              style:UIAlertActionStyleDefault
                                            handler:^(UIAlertAction* action) {
        (void)action;
        MOSAICSetTerminalUsername(alert.textFields.firstObject.text);
        [weakSelf rebuildLocalModel];
    }]];
    [self presentViewController:alert animated:YES completion:nil];
}

- (void)pushPickerWithTitle:(NSString*)title
                    options:(NSArray<NSString*>*)options
                     values:(NSArray*)values
                        key:(NSString*)key
                 boolSecond:(BOOL)boolSecond {
    id stored = [NSUserDefaults.standardUserDefaults objectForKey:key];
    NSInteger selected = 0;
    if (boolSecond) {
        selected = [NSUserDefaults.standardUserDefaults boolForKey:key] ? 1 : 0;
    } else if ([stored isKindOfClass:NSNumber.class] && values.count > 0) {
        NSUInteger found = [values indexOfObject:stored];
        selected = found == NSNotFound ? [stored integerValue] : (NSInteger)found;
    } else if (stored != nil && values.count > 0) {
        NSUInteger found = [values indexOfObject:stored];
        selected = found == NSNotFound ? 0 : (NSInteger)found;
    }
    __weak __typeof__(self) weakSelf = self;
    MosaicOptionPickerController* picker = [[MosaicOptionPickerController alloc]
        initWithTitle:title options:options selectedIndex:selected onSelect:^(NSInteger index) {
        if (boolSecond) {
            [NSUserDefaults.standardUserDefaults setBool:index == 1 forKey:key];
        } else if (index >= 0 && (NSUInteger)index < values.count) {
            [NSUserDefaults.standardUserDefaults setObject:values[(NSUInteger)index] forKey:key];
        }
        [weakSelf rebuildLocalModel];
    }];
    [self.navigationController pushViewController:picker animated:YES];
}

- (void)confirmClearAOTCache {
    UIAlertController* alert = [UIAlertController
        alertControllerWithTitle:MOSAICL(@"settings.general.clear_the_aot_cache")
                         message:MOSAICL(@"settings.general.prepared_images_will_be_removed_in_the_backgro")
                  preferredStyle:UIAlertControllerStyleAlert];
    [alert addAction:[UIAlertAction actionWithTitle:MOSAICL(@"common.cancel") style:UIAlertActionStyleCancel handler:nil]];
    [alert addAction:[UIAlertAction actionWithTitle:MOSAICL(@"common.clear") style:UIAlertActionStyleDestructive
                                            handler:^(UIAlertAction* action) {
        (void)action;
        [self clearAOTCacheInBackground];
    }]];
    [self presentViewController:alert animated:YES completion:nil];
}

- (void)clearAOTCacheInBackground {
    self.view.userInteractionEnabled = NO;
    __weak __typeof__(self) weakSelf = self;
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{
        NSInteger removed = 0;
        MOSAICLibraryManager* manager = MOSAICLibraryManager.sharedManager;
        for (MOSAICLibraryEntry* entry in manager.apps) {
            NSString* path = [[manager bundleURLForEntry:entry].path
                stringByAppendingPathComponent:@"Contents/Resources/Mosaic/main.aot"];
            if ([NSFileManager.defaultManager removeItemAtPath:path error:nil]) removed++;
        }
        dispatch_async(dispatch_get_main_queue(), ^{
            __strong __typeof__(weakSelf) strongSelf = weakSelf;
            if (!strongSelf) return;
            strongSelf.view.userInteractionEnabled = YES;
            UIAlertController* done = [UIAlertController
                alertControllerWithTitle:MOSAICL(@"settings.general.cache_cleared")
                                 message:[NSString stringWithFormat:MOSAICLocalizedPluralString(@"settings.general.images_removed", removed), (long)removed]
                          preferredStyle:UIAlertControllerStyleAlert];
            [done addAction:[UIAlertAction actionWithTitle:MOSAICL(@"common.ok") style:UIAlertActionStyleDefault handler:nil]];
            [strongSelf presentViewController:done animated:YES completion:nil];
        });
    });
}

@end

NS_ASSUME_NONNULL_END