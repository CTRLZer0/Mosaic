/*
 * Mosaic — performance overlay settings implementation.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: live preview and persisted controls for the per-application performance HUD.
 * Changelog:
 * - 2026-09-04: align HUD settings rows, controls, borders and icon tiles with the macOS Settings visual language.
 * - 2026-08-30: add independent background-opacity slider and text-color selector with live preview.
 * - 2026-08-30: avoid a duplicate preview reload after preference notifications.
 * - 2026-08-30: describe FT as presentation interval rather than GPU execution time.
 * - 2026-08-30: register defaults before cells are materialized so switches match the HUD on first open.
 * - 2026-08-30: initial NVIDIA/Apple/Minimal preview, metric toggles and placement controls.
 */
#import "MosaicPerformanceSettingsController.h"

#import "MosaicLocalization.h"
#import "MosaicAppleDesignTokens.h"
#import "MosaicPerformanceHUD.h"
#import "MosaicSettingsIconStyle.h"

#include <math.h>

NS_ASSUME_NONNULL_BEGIN


static UIImage* MOSAICPerformanceRowIcon(NSString* rowKey) {
    static NSDictionary<NSString*, NSArray*>* map;
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{
        map = @{
            @"settings.performance.show_overlay" : @[ @"rectangle.inset.filled", UIColor.systemBlueColor ],
            @"settings.performance.metric.fps" : @[ @"speedometer", UIColor.systemGreenColor ],
            @"settings.performance.metric.frame_interval" : @[ @"waveform.path.ecg", UIColor.systemOrangeColor ],
            @"settings.performance.metric.guest_cpu" : @[ @"cpu.fill", UIColor.systemPurpleColor ],
            @"settings.performance.metric.guest_ram" : @[ @"memorychip.fill", UIColor.systemIndigoColor ],
            @"settings.performance.metric.available_memory" : @[ @"gauge.with.dots.needle.33percent", UIColor.systemTealColor ],
            @"settings.performance.metric.runner_generation" : @[ @"shippingbox.fill", UIColor.systemBlueColor ],
            @"settings.performance.show_mosaic_performance" : @[ @"m.square.fill", UIColor.systemGrayColor ],
            @"settings.performance.style" : @[ @"paintpalette.fill", UIColor.systemPurpleColor ],
            @"settings.performance.position" : @[ @"square.grid.2x2.fill", UIColor.systemIndigoColor ],
            @"settings.performance.background_opacity" : @[ @"circle.lefthalf.filled", UIColor.systemGrayColor ],
            @"settings.performance.text_color" : @[ @"textformat", UIColor.systemBlueColor ],
            @"settings.performance.refresh_rate" : @[ @"arrow.clockwise.circle.fill", UIColor.systemTealColor ],
        };
    });
    NSArray* style = map[rowKey];
    if (style.count != 2) return nil;
    return MOSAICSettingsStyledIcon(style[0], style[1], MOSAICAppleSettingsIconTileSize(), MOSAICAppleSettingsIconSymbolSize());
}

static void MOSAICRegisterPerformanceSettingsDefaults(void) {
    [NSUserDefaults.standardUserDefaults registerDefaults:@{
        MOSAICPerformanceHUDEnabledKey : @NO,
        MOSAICPerformanceHUDStyleKey : @(MOSAICPerformanceHUDStyleNVIDIA),
        MOSAICPerformanceHUDPositionKey : @(MOSAICPerformanceHUDPositionTopLeft),
        MOSAICPerformanceHUDOpacityKey : @1.0,
        MOSAICPerformanceHUDTextColorKey : @(MOSAICPerformanceHUDTextColorAutomatic),
        MOSAICPerformanceHUDShowFPSKey : @YES,
        MOSAICPerformanceHUDShowFrameTimeKey : @YES,
        MOSAICPerformanceHUDShowGuestCPUKey : @YES,
        MOSAICPerformanceHUDShowGuestMemoryKey : @YES,
        MOSAICPerformanceHUDShowAvailableMemoryKey : @NO,
        MOSAICPerformanceHUDShowRunnerKey : @NO,
        MOSAICPerformanceHUDShowMosaicKey : @NO,
        MOSAICPerformanceHUDRefreshRateKey : @2,
    }];
}

@interface MOSAICPerformanceSettingSwitch : UISwitch
@property(nonatomic, copy) NSString* defaultsKey;
@end
@implementation MOSAICPerformanceSettingSwitch
@end

@interface MOSAICPerformanceOpacitySlider : UISlider
@property(nonatomic, strong) UILabel* valueLabel;
@end
@implementation MOSAICPerformanceOpacitySlider
@end

@interface MosaicPerformanceSettingsController ()
@property(nonatomic, strong) MosaicPerformanceHUDView* previewHUD;
@end

@implementation MosaicPerformanceSettingsController

- (instancetype)init {
    return [super initWithStyle:UITableViewStyleInsetGrouped];
}

- (void)viewDidLoad {
    [super viewDidLoad];
    MOSAICRegisterPerformanceSettingsDefaults();
    self.title = MOSAICL(@"settings.performance.title");
    self.tableView.backgroundColor = UIColor.clearColor;
    self.tableView.separatorColor = [UIColor.separatorColor colorWithAlphaComponent:0.42];
    if (@available(iOS 15.0, *)) self.tableView.sectionHeaderTopPadding = 8.0;
    self.tableView.rowHeight = UITableViewAutomaticDimension;
    self.tableView.estimatedRowHeight = 56.0;
}

- (NSInteger)numberOfSectionsInTableView:(UITableView*)tableView {
    (void)tableView;
    return 4;
}

- (NSInteger)tableView:(UITableView*)tableView numberOfRowsInSection:(NSInteger)section {
    (void)tableView;
    switch (section) {
        case 0: return 1;
        case 1: return 6;
        case 2: return 6;
        default: return 1;
    }
}

- (NSString* _Nullable)tableView:(UITableView*)tableView titleForHeaderInSection:(NSInteger)section {
    (void)tableView;
    switch (section) {
        case 0: return MOSAICL(@"settings.performance.sections.preview");
        case 1: return MOSAICL(@"settings.performance.sections.overlay");
        case 2: return MOSAICL(@"settings.performance.sections.app_metrics");
        default: return MOSAICL(@"settings.performance.sections.mosaic");
    }
}

- (NSString* _Nullable)tableView:(UITableView*)tableView titleForFooterInSection:(NSInteger)section {
    (void)tableView;
    switch (section) {
        case 0:
            return MOSAICL(@"settings.performance.footer.preview");
        case 1:
            return MOSAICL(@"settings.performance.footer.overlay");
        case 2:
            return MOSAICL(@"settings.performance.footer.metrics");
        default:
            return MOSAICL(@"settings.performance.footer.mosaic");
    }
}

- (UITableViewCell*)tableView:(UITableView*)tableView cellForRowAtIndexPath:(NSIndexPath*)indexPath {
    if (indexPath.section == 0) return [self previewCell];
    if (indexPath.section == 1) {
        switch (indexPath.row) {
            case 0: return [self switchCellWithTitle:MOSAICL(@"settings.performance.show_overlay") iconKey:@"settings.performance.show_overlay" key:MOSAICPerformanceHUDEnabledKey];
            case 1: return [self styleCell];
            case 2: return [self positionCell];
            case 3: return [self opacityCell];
            case 4: return [self textColorCell];
            default: return [self refreshRateCell];
        }
    }
    if (indexPath.section == 2) {
        static NSArray<NSArray<NSString*>*>* rows;
        static dispatch_once_t onceToken;
        dispatch_once(&onceToken, ^{
            rows = @[
                @[ @"settings.performance.metric.fps", MOSAICPerformanceHUDShowFPSKey ],
                @[ @"settings.performance.metric.frame_interval", MOSAICPerformanceHUDShowFrameTimeKey ],
                @[ @"settings.performance.metric.guest_cpu", MOSAICPerformanceHUDShowGuestCPUKey ],
                @[ @"settings.performance.metric.guest_ram", MOSAICPerformanceHUDShowGuestMemoryKey ],
                @[ @"settings.performance.metric.available_memory", MOSAICPerformanceHUDShowAvailableMemoryKey ],
                @[ @"settings.performance.metric.runner_generation", MOSAICPerformanceHUDShowRunnerKey ],
            ];
        });
        NSArray<NSString*>* item = rows[(NSUInteger)indexPath.row];
        return [self switchCellWithTitle:MOSAICL(item[0]) iconKey:item[0] key:item[1]];
    }
    return [self switchCellWithTitle:MOSAICL(@"settings.performance.show_mosaic_performance")
                              iconKey:@"settings.performance.show_mosaic_performance"
                                  key:MOSAICPerformanceHUDShowMosaicKey];
}

- (UITableViewCell*)previewCell {
    UITableViewCell* cell = [[UITableViewCell alloc] initWithStyle:UITableViewCellStyleDefault reuseIdentifier:nil];
    cell.selectionStyle = UITableViewCellSelectionStyleNone;
    cell.backgroundColor = UIColor.secondarySystemGroupedBackgroundColor;

    UIView* canvas = [[UIView alloc] initWithFrame:CGRectZero];
    canvas.translatesAutoresizingMaskIntoConstraints = NO;
    canvas.backgroundColor = [UIColor colorWithRed:0.055 green:0.06 blue:0.07 alpha:1.0];
    canvas.layer.cornerRadius = MOSAICAppleRadiusControl();
    canvas.layer.borderWidth = 0.6;
    canvas.layer.borderColor = [UIColor.separatorColor colorWithAlphaComponent:0.35].CGColor;
    canvas.layer.cornerCurve = kCACornerCurveContinuous;
    canvas.clipsToBounds = YES;
    [cell.contentView addSubview:canvas];

    UILabel* hint = [[UILabel alloc] initWithFrame:CGRectZero];
    hint.translatesAutoresizingMaskIntoConstraints = NO;
    hint.text = MOSAICL(@"settings.performance.guest_preview");
    hint.textColor = [UIColor colorWithWhite:1.0 alpha:0.14];
    hint.font = [UIFont systemFontOfSize:18.0 weight:UIFontWeightSemibold];
    [canvas addSubview:hint];

    MosaicPerformanceHUDView* preview = [[MosaicPerformanceHUDView alloc] initWithAppName:@"FreeCAD" previewMode:YES];
    [canvas addSubview:preview];
    [NSLayoutConstraint activateConstraints:@[
        [canvas.leadingAnchor constraintEqualToAnchor:cell.contentView.leadingAnchor constant:12.0],
        [canvas.trailingAnchor constraintEqualToAnchor:cell.contentView.trailingAnchor constant:-12.0],
        [canvas.topAnchor constraintEqualToAnchor:cell.contentView.topAnchor constant:10.0],
        [canvas.bottomAnchor constraintEqualToAnchor:cell.contentView.bottomAnchor constant:-10.0],
        [canvas.heightAnchor constraintEqualToConstant:180.0],
        [hint.centerXAnchor constraintEqualToAnchor:canvas.centerXAnchor],
        [hint.centerYAnchor constraintEqualToAnchor:canvas.centerYAnchor],
        [preview.leadingAnchor constraintEqualToAnchor:canvas.leadingAnchor],
        [preview.trailingAnchor constraintEqualToAnchor:canvas.trailingAnchor],
        [preview.topAnchor constraintEqualToAnchor:canvas.topAnchor],
        [preview.bottomAnchor constraintEqualToAnchor:canvas.bottomAnchor],
    ]];
    self.previewHUD = preview;
    return cell;
}

- (UITableViewCell*)switchCellWithTitle:(NSString*)title iconKey:(NSString*)iconKey key:(NSString*)key {
    UITableViewCell* cell = [[UITableViewCell alloc] initWithStyle:UITableViewCellStyleDefault reuseIdentifier:nil];
    cell.selectionStyle = UITableViewCellSelectionStyleNone;
    cell.textLabel.text = title;
    cell.textLabel.adjustsFontForContentSizeCategory = YES;
    cell.textLabel.font = MOSAICAppleFontBody();
    cell.imageView.image = MOSAICPerformanceRowIcon(iconKey);
    MOSAICPerformanceSettingSwitch* toggle = [[MOSAICPerformanceSettingSwitch alloc] initWithFrame:CGRectZero];
    toggle.defaultsKey = key;
    toggle.on = [NSUserDefaults.standardUserDefaults boolForKey:key];
    toggle.transform = CGAffineTransformMakeScale(MOSAICAppleCompactControlScale(), MOSAICAppleCompactControlScale());
    [toggle addTarget:self action:@selector(toggleChanged:) forControlEvents:UIControlEventValueChanged];
    cell.accessoryView = toggle;
    return cell;
}

- (UITableViewCell*)segmentedCellWithTitle:(NSString*)title iconKey:(NSString*)iconKey control:(UISegmentedControl*)control {
    UITableViewCell* cell = [[UITableViewCell alloc] initWithStyle:UITableViewCellStyleDefault reuseIdentifier:nil];
    cell.selectionStyle = UITableViewCellSelectionStyleNone;
    UIImageView* icon = [[UIImageView alloc] initWithImage:MOSAICPerformanceRowIcon(iconKey)];
    icon.translatesAutoresizingMaskIntoConstraints = NO;
    icon.contentMode = UIViewContentModeScaleAspectFit;
    [icon.widthAnchor constraintEqualToConstant:26.0].active = YES;
    [icon.heightAnchor constraintEqualToConstant:26.0].active = YES;
    UILabel* label = [[UILabel alloc] initWithFrame:CGRectZero];
    label.translatesAutoresizingMaskIntoConstraints = NO;
    label.text = title;
    label.font = MOSAICAppleFontBody();
    label.adjustsFontForContentSizeCategory = YES;
    UIStackView* heading = [[UIStackView alloc] initWithArrangedSubviews:@[ icon, label ]];
    heading.axis = UILayoutConstraintAxisHorizontal;
    heading.spacing = MOSAICAppleSpacingS();
    heading.alignment = UIStackViewAlignmentCenter;
    control.translatesAutoresizingMaskIntoConstraints = NO;
    control.selectedSegmentTintColor = UIColor.tertiarySystemFillColor;
    [control setTitleTextAttributes:@{ NSFontAttributeName : [UIFont systemFontOfSize:12.0 weight:UIFontWeightMedium] }
                            forState:UIControlStateNormal];
    control.layer.cornerCurve = kCACornerCurveContinuous;
    UIStackView* stack = [[UIStackView alloc] initWithArrangedSubviews:@[ heading, control ]];
    stack.translatesAutoresizingMaskIntoConstraints = NO;
    stack.axis = UILayoutConstraintAxisVertical;
    stack.spacing = 8.0;
    [cell.contentView addSubview:stack];
    [NSLayoutConstraint activateConstraints:@[
        [stack.leadingAnchor constraintEqualToAnchor:cell.contentView.layoutMarginsGuide.leadingAnchor],
        [stack.trailingAnchor constraintEqualToAnchor:cell.contentView.layoutMarginsGuide.trailingAnchor],
        [stack.topAnchor constraintEqualToAnchor:cell.contentView.topAnchor constant:10.0],
        [stack.bottomAnchor constraintEqualToAnchor:cell.contentView.bottomAnchor constant:-10.0],
    ]];
    return cell;
}

- (UITableViewCell*)styleCell {
    UISegmentedControl* control = [[UISegmentedControl alloc] initWithItems:@[ MOSAICL(@"settings.performance.style_nvidia"), MOSAICL(@"settings.performance.style_apple"), MOSAICL(@"settings.performance.style_minimal") ]];
    NSInteger selected = [NSUserDefaults.standardUserDefaults integerForKey:MOSAICPerformanceHUDStyleKey];
    control.selectedSegmentIndex = MIN(MAX(selected, 0), 2);
    [control addTarget:self action:@selector(styleChanged:) forControlEvents:UIControlEventValueChanged];
    return [self segmentedCellWithTitle:MOSAICL(@"settings.performance.style") iconKey:@"settings.performance.style" control:control];
}

- (UITableViewCell*)positionCell {
    UISegmentedControl* control = [[UISegmentedControl alloc] initWithItems:@[ @"↖︎", @"↗︎", @"↙︎", @"↘︎" ]];
    NSInteger selected = [NSUserDefaults.standardUserDefaults integerForKey:MOSAICPerformanceHUDPositionKey];
    control.selectedSegmentIndex = MIN(MAX(selected, 0), 3);
    control.accessibilityLabel = MOSAICL(@"settings.performance.overlay_position");
    [control addTarget:self action:@selector(positionChanged:) forControlEvents:UIControlEventValueChanged];
    return [self segmentedCellWithTitle:MOSAICL(@"settings.performance.position") iconKey:@"settings.performance.position" control:control];
}

- (UITableViewCell*)opacityCell {
    UITableViewCell* cell = [[UITableViewCell alloc] initWithStyle:UITableViewCellStyleDefault reuseIdentifier:nil];
    cell.selectionStyle = UITableViewCellSelectionStyleNone;

    UIImageView* opacityIcon = [[UIImageView alloc] initWithImage:MOSAICPerformanceRowIcon(@"settings.performance.background_opacity")];
    opacityIcon.translatesAutoresizingMaskIntoConstraints = NO;
    opacityIcon.contentMode = UIViewContentModeScaleAspectFit;
    [opacityIcon.widthAnchor constraintEqualToConstant:26.0].active = YES;
    [opacityIcon.heightAnchor constraintEqualToConstant:26.0].active = YES;
    UILabel* title = [[UILabel alloc] initWithFrame:CGRectZero];
    title.translatesAutoresizingMaskIntoConstraints = NO;
    title.text = MOSAICL(@"settings.performance.background_opacity");
    title.font = MOSAICAppleFontBody();
    title.adjustsFontForContentSizeCategory = YES;
    UIStackView* titleRow = [[UIStackView alloc] initWithArrangedSubviews:@[ opacityIcon, title ]];
    titleRow.axis = UILayoutConstraintAxisHorizontal;
    titleRow.spacing = MOSAICAppleSpacingS();
    titleRow.alignment = UIStackViewAlignmentCenter;

    UILabel* value = [[UILabel alloc] initWithFrame:CGRectZero];
    value.translatesAutoresizingMaskIntoConstraints = NO;
    value.font = [UIFont monospacedDigitSystemFontOfSize:13.0 weight:UIFontWeightMedium];
    value.textColor = UIColor.secondaryLabelColor;
    value.textAlignment = NSTextAlignmentRight;

    MOSAICPerformanceOpacitySlider* slider = [[MOSAICPerformanceOpacitySlider alloc] initWithFrame:CGRectZero];
    slider.translatesAutoresizingMaskIntoConstraints = NO;
    slider.minimumValue = 0.20f;
    slider.maximumValue = 1.00f;
    slider.continuous = YES;
    CGFloat stored = (CGFloat)[NSUserDefaults.standardUserDefaults doubleForKey:MOSAICPerformanceHUDOpacityKey];
    slider.value = (float)MIN(MAX(stored, 0.20), 1.0);
    slider.valueLabel = value;
    slider.accessibilityLabel = MOSAICL(@"settings.performance.overlay_background_opacity");
    value.text = [NSString stringWithFormat:@"%.0f%%", slider.value * 100.0f];
    [slider addTarget:self action:@selector(opacityChanged:) forControlEvents:UIControlEventValueChanged];

    UIStackView* sliderRow = [[UIStackView alloc] initWithArrangedSubviews:@[ slider, value ]];
    sliderRow.translatesAutoresizingMaskIntoConstraints = NO;
    sliderRow.axis = UILayoutConstraintAxisHorizontal;
    sliderRow.spacing = 12.0;
    sliderRow.alignment = UIStackViewAlignmentCenter;

    UIStackView* stack = [[UIStackView alloc] initWithArrangedSubviews:@[ titleRow, sliderRow ]];
    stack.translatesAutoresizingMaskIntoConstraints = NO;
    stack.axis = UILayoutConstraintAxisVertical;
    stack.spacing = 8.0;
    [cell.contentView addSubview:stack];

    [NSLayoutConstraint activateConstraints:@[
        [stack.leadingAnchor constraintEqualToAnchor:cell.contentView.layoutMarginsGuide.leadingAnchor],
        [stack.trailingAnchor constraintEqualToAnchor:cell.contentView.layoutMarginsGuide.trailingAnchor],
        [stack.topAnchor constraintEqualToAnchor:cell.contentView.topAnchor constant:10.0],
        [stack.bottomAnchor constraintEqualToAnchor:cell.contentView.bottomAnchor constant:-10.0],
        [value.widthAnchor constraintEqualToConstant:48.0],
    ]];
    return cell;
}

- (UITableViewCell*)textColorCell {
    UISegmentedControl* control = [[UISegmentedControl alloc]
        initWithItems:@[ MOSAICL(@"settings.performance.text_color_auto"), MOSAICL(@"settings.performance.text_color_white"), MOSAICL(@"settings.performance.text_color_green"), MOSAICL(@"settings.performance.text_color_cyan"), MOSAICL(@"settings.performance.text_color_amber") ]];
    NSInteger selected = [NSUserDefaults.standardUserDefaults integerForKey:MOSAICPerformanceHUDTextColorKey];
    control.selectedSegmentIndex = MIN(MAX(selected, 0), 4);
    control.accessibilityLabel = MOSAICL(@"settings.performance.overlay_text_color");
    [control addTarget:self action:@selector(textColorChanged:) forControlEvents:UIControlEventValueChanged];
    return [self segmentedCellWithTitle:MOSAICL(@"settings.performance.text_color") iconKey:@"settings.performance.text_color" control:control];
}

- (UITableViewCell*)refreshRateCell {
    UISegmentedControl* control = [[UISegmentedControl alloc] initWithItems:@[ @"1 Hz", @"2 Hz", @"4 Hz" ]];
    NSInteger rate = [NSUserDefaults.standardUserDefaults integerForKey:MOSAICPerformanceHUDRefreshRateKey];
    control.selectedSegmentIndex = rate == 1 ? 0 : (rate == 4 ? 2 : 1);
    [control addTarget:self action:@selector(refreshRateChanged:) forControlEvents:UIControlEventValueChanged];
    return [self segmentedCellWithTitle:MOSAICL(@"settings.performance.refresh_rate") iconKey:@"settings.performance.refresh_rate" control:control];
}

- (void)toggleChanged:(MOSAICPerformanceSettingSwitch*)toggle {
    [NSUserDefaults.standardUserDefaults setBool:toggle.isOn forKey:toggle.defaultsKey];
    [self publishPreferenceChange];
}

- (void)styleChanged:(UISegmentedControl*)control {
    [NSUserDefaults.standardUserDefaults setInteger:control.selectedSegmentIndex
                                             forKey:MOSAICPerformanceHUDStyleKey];
    [self publishPreferenceChange];
}

- (void)positionChanged:(UISegmentedControl*)control {
    [NSUserDefaults.standardUserDefaults setInteger:control.selectedSegmentIndex
                                             forKey:MOSAICPerformanceHUDPositionKey];
    [self publishPreferenceChange];
}

- (void)opacityChanged:(MOSAICPerformanceOpacitySlider*)slider {
    CGFloat quantized = round((double)slider.value * 20.0) / 20.0;
    quantized = MIN(MAX(quantized, 0.20), 1.0);
    slider.value = (float)quantized;
    slider.valueLabel.text = [NSString stringWithFormat:@"%.0f%%", quantized * 100.0];
    [NSUserDefaults.standardUserDefaults setDouble:quantized forKey:MOSAICPerformanceHUDOpacityKey];
    [self publishPreferenceChange];
}

- (void)textColorChanged:(UISegmentedControl*)control {
    [NSUserDefaults.standardUserDefaults setInteger:control.selectedSegmentIndex
                                             forKey:MOSAICPerformanceHUDTextColorKey];
    [self publishPreferenceChange];
}

- (void)refreshRateChanged:(UISegmentedControl*)control {
    static const NSInteger rates[] = { 1, 2, 4 };
    NSInteger index = MIN(MAX(control.selectedSegmentIndex, 0), 2);
    [NSUserDefaults.standardUserDefaults setInteger:rates[index]
                                             forKey:MOSAICPerformanceHUDRefreshRateKey];
    [self publishPreferenceChange];
}

- (void)publishPreferenceChange {
    [NSNotificationCenter.defaultCenter postNotificationName:MOSAICPerformanceHUDPreferencesDidChangeNotification
                                                      object:self];
}

@end

NS_ASSUME_NONNULL_END
