/*
 * Mosaic — performance overlay settings implementation.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: live preview and persisted controls for the per-application performance HUD.
 * Changelog:
 * - 2026-08-30: add independent background-opacity slider and text-color selector with live preview.
 * - 2026-08-30: avoid a duplicate preview reload after preference notifications.
 * - 2026-08-30: describe FT as presentation interval rather than GPU execution time.
 * - 2026-08-30: register defaults before cells are materialized so switches match the HUD on first open.
 * - 2026-08-30: initial NVIDIA/Apple/Minimal preview, metric toggles and placement controls.
 */
#import "MosaicPerformanceSettingsController.h"

#import "MosaicPerformanceHUD.h"

#include <math.h>

NS_ASSUME_NONNULL_BEGIN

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
    self.title = @"Prestazioni";
    self.tableView.backgroundColor = UIColor.systemGroupedBackgroundColor;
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
        case 0: return @"Anteprima";
        case 1: return @"Overlay";
        case 2: return @"Metriche applicazione";
        default: return @"Mosaic";
    }
}

- (NSString* _Nullable)tableView:(UITableView*)tableView titleForFooterInSection:(NSInteger)section {
    (void)tableView;
    switch (section) {
        case 0:
            return @"L'anteprima usa dati simulati. L'overlay reale resta completamente fuori dal framebuffer del guest e non modifica il rendering dell'applicazione.";
        case 1:
            return @"L'opacità modifica solo sfondo, blur, bordo e accento: il testo resta pienamente leggibile e può avere un colore indipendente. La frequenza regola solo l'aggiornamento visivo dell'HUD.";
        case 2:
            return @"FPS e intervallo di presentazione derivano dagli aggiornamenti pubblicati dal guest verso Mosaic; FT non è un timer GPU interno. CPU e memoria arrivano dal processo runner isolato.";
        default:
            return @"Se attivo, aggiunge CPU e RAM del processo Mosaic come riga separata, così è facile distinguere il costo del runtime da quello dell'applicazione.";
    }
}

- (UITableViewCell*)tableView:(UITableView*)tableView cellForRowAtIndexPath:(NSIndexPath*)indexPath {
    if (indexPath.section == 0) return [self previewCell];
    if (indexPath.section == 1) {
        switch (indexPath.row) {
            case 0: return [self switchCellWithTitle:@"Mostra overlay" key:MOSAICPerformanceHUDEnabledKey];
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
                @[ @"FPS", MOSAICPerformanceHUDShowFPSKey ],
                @[ @"Intervallo frame", MOSAICPerformanceHUDShowFrameTimeKey ],
                @[ @"CPU guest", MOSAICPerformanceHUDShowGuestCPUKey ],
                @[ @"RAM guest", MOSAICPerformanceHUDShowGuestMemoryKey ],
                @[ @"Memoria disponibile", MOSAICPerformanceHUDShowAvailableMemoryKey ],
                @[ @"Runner / generazione", MOSAICPerformanceHUDShowRunnerKey ],
            ];
        });
        NSArray<NSString*>* item = rows[(NSUInteger)indexPath.row];
        return [self switchCellWithTitle:item[0] key:item[1]];
    }
    return [self switchCellWithTitle:@"Mostra anche le prestazioni di Mosaic"
                                 key:MOSAICPerformanceHUDShowMosaicKey];
}

- (UITableViewCell*)previewCell {
    UITableViewCell* cell = [[UITableViewCell alloc] initWithStyle:UITableViewCellStyleDefault reuseIdentifier:nil];
    cell.selectionStyle = UITableViewCellSelectionStyleNone;
    cell.backgroundColor = UIColor.secondarySystemGroupedBackgroundColor;

    UIView* canvas = [[UIView alloc] initWithFrame:CGRectZero];
    canvas.translatesAutoresizingMaskIntoConstraints = NO;
    canvas.backgroundColor = [UIColor colorWithRed:0.055 green:0.06 blue:0.07 alpha:1.0];
    canvas.layer.cornerRadius = 16.0;
    canvas.layer.cornerCurve = kCACornerCurveContinuous;
    canvas.clipsToBounds = YES;
    [cell.contentView addSubview:canvas];

    UILabel* hint = [[UILabel alloc] initWithFrame:CGRectZero];
    hint.translatesAutoresizingMaskIntoConstraints = NO;
    hint.text = @"Guest preview";
    hint.textColor = [UIColor colorWithWhite:1.0 alpha:0.22];
    hint.font = [UIFont systemFontOfSize:28 weight:UIFontWeightBold];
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

- (UITableViewCell*)switchCellWithTitle:(NSString*)title key:(NSString*)key {
    UITableViewCell* cell = [[UITableViewCell alloc] initWithStyle:UITableViewCellStyleDefault reuseIdentifier:nil];
    cell.selectionStyle = UITableViewCellSelectionStyleNone;
    cell.textLabel.text = title;
    cell.textLabel.adjustsFontForContentSizeCategory = YES;
    MOSAICPerformanceSettingSwitch* toggle = [[MOSAICPerformanceSettingSwitch alloc] initWithFrame:CGRectZero];
    toggle.defaultsKey = key;
    toggle.on = [NSUserDefaults.standardUserDefaults boolForKey:key];
    [toggle addTarget:self action:@selector(toggleChanged:) forControlEvents:UIControlEventValueChanged];
    cell.accessoryView = toggle;
    return cell;
}

- (UITableViewCell*)segmentedCellWithTitle:(NSString*)title control:(UISegmentedControl*)control {
    UITableViewCell* cell = [[UITableViewCell alloc] initWithStyle:UITableViewCellStyleDefault reuseIdentifier:nil];
    cell.selectionStyle = UITableViewCellSelectionStyleNone;
    UILabel* label = [[UILabel alloc] initWithFrame:CGRectZero];
    label.translatesAutoresizingMaskIntoConstraints = NO;
    label.text = title;
    label.font = [UIFont preferredFontForTextStyle:UIFontTextStyleBody];
    label.adjustsFontForContentSizeCategory = YES;
    control.translatesAutoresizingMaskIntoConstraints = NO;
    UIStackView* stack = [[UIStackView alloc] initWithArrangedSubviews:@[ label, control ]];
    stack.translatesAutoresizingMaskIntoConstraints = NO;
    stack.axis = UILayoutConstraintAxisVertical;
    stack.spacing = 9.0;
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
    UISegmentedControl* control = [[UISegmentedControl alloc] initWithItems:@[ @"NVIDIA", @"Apple", @"Minimal" ]];
    NSInteger selected = [NSUserDefaults.standardUserDefaults integerForKey:MOSAICPerformanceHUDStyleKey];
    control.selectedSegmentIndex = MIN(MAX(selected, 0), 2);
    [control addTarget:self action:@selector(styleChanged:) forControlEvents:UIControlEventValueChanged];
    return [self segmentedCellWithTitle:@"Stile" control:control];
}

- (UITableViewCell*)positionCell {
    UISegmentedControl* control = [[UISegmentedControl alloc] initWithItems:@[ @"↖︎", @"↗︎", @"↙︎", @"↘︎" ]];
    NSInteger selected = [NSUserDefaults.standardUserDefaults integerForKey:MOSAICPerformanceHUDPositionKey];
    control.selectedSegmentIndex = MIN(MAX(selected, 0), 3);
    control.accessibilityLabel = @"Posizione overlay";
    [control addTarget:self action:@selector(positionChanged:) forControlEvents:UIControlEventValueChanged];
    return [self segmentedCellWithTitle:@"Posizione" control:control];
}

- (UITableViewCell*)opacityCell {
    UITableViewCell* cell = [[UITableViewCell alloc] initWithStyle:UITableViewCellStyleDefault reuseIdentifier:nil];
    cell.selectionStyle = UITableViewCellSelectionStyleNone;

    UILabel* title = [[UILabel alloc] initWithFrame:CGRectZero];
    title.translatesAutoresizingMaskIntoConstraints = NO;
    title.text = @"Opacità sfondo";
    title.font = [UIFont preferredFontForTextStyle:UIFontTextStyleBody];
    title.adjustsFontForContentSizeCategory = YES;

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
    slider.accessibilityLabel = @"Opacità dello sfondo dell'overlay";
    value.text = [NSString stringWithFormat:@"%.0f%%", slider.value * 100.0f];
    [slider addTarget:self action:@selector(opacityChanged:) forControlEvents:UIControlEventValueChanged];

    UIStackView* sliderRow = [[UIStackView alloc] initWithArrangedSubviews:@[ slider, value ]];
    sliderRow.translatesAutoresizingMaskIntoConstraints = NO;
    sliderRow.axis = UILayoutConstraintAxisHorizontal;
    sliderRow.spacing = 12.0;
    sliderRow.alignment = UIStackViewAlignmentCenter;

    UIStackView* stack = [[UIStackView alloc] initWithArrangedSubviews:@[ title, sliderRow ]];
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
        initWithItems:@[ @"Auto", @"Bianco", @"Verde", @"Ciano", @"Ambra" ]];
    NSInteger selected = [NSUserDefaults.standardUserDefaults integerForKey:MOSAICPerformanceHUDTextColorKey];
    control.selectedSegmentIndex = MIN(MAX(selected, 0), 4);
    control.accessibilityLabel = @"Colore del testo dell'overlay";
    [control addTarget:self action:@selector(textColorChanged:) forControlEvents:UIControlEventValueChanged];
    return [self segmentedCellWithTitle:@"Colore testo" control:control];
}

- (UITableViewCell*)refreshRateCell {
    UISegmentedControl* control = [[UISegmentedControl alloc] initWithItems:@[ @"1 Hz", @"2 Hz", @"4 Hz" ]];
    NSInteger rate = [NSUserDefaults.standardUserDefaults integerForKey:MOSAICPerformanceHUDRefreshRateKey];
    control.selectedSegmentIndex = rate == 1 ? 0 : (rate == 4 ? 2 : 1);
    [control addTarget:self action:@selector(refreshRateChanged:) forControlEvents:UIControlEventValueChanged];
    return [self segmentedCellWithTitle:@"Aggiornamento HUD" control:control];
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
