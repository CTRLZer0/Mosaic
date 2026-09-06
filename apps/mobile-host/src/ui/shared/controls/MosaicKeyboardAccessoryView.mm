/*
 * Mosaic — native-looking extended keyboard accessory.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#import "MosaicKeyboardAccessoryView.h"
#import "MosaicKeyboardPreferences.h"

NS_ASSUME_NONNULL_BEGIN

static constexpr NSUInteger kMosaicModifierControl = (1UL << 18);
static constexpr NSUInteger kMosaicModifierOption = (1UL << 19);
static constexpr NSUInteger kMosaicModifierCommand = (1UL << 20);

@interface MosaicKeyboardAccessoryView ()
@property(nonatomic, copy) MOSAICKeyboardAccessoryKeyHandler keyHandler;
@property(nonatomic, strong) UIScrollView* scrollView;
@property(nonatomic, strong) UIStackView* stackView;
@property(nonatomic, strong) NSMutableDictionary<NSString*, UIButton*>* modifierButtons;
@property(nonatomic, assign) NSUInteger activeModifiers;
@end

@implementation MosaicKeyboardAccessoryView

- (instancetype)initWithKeyHandler:(MOSAICKeyboardAccessoryKeyHandler)handler {
    self = [super initWithFrame:CGRectMake(0, 0, 0, 48) inputViewStyle:UIInputViewStyleKeyboard];
    if (self == nil) return nil;
    _keyHandler = [handler copy];
    _modifierButtons = [NSMutableDictionary dictionary];
    self.autoresizingMask = UIViewAutoresizingFlexibleHeight;

    _scrollView = [[UIScrollView alloc] initWithFrame:CGRectZero];
    _scrollView.translatesAutoresizingMaskIntoConstraints = NO;
    _scrollView.showsHorizontalScrollIndicator = NO;
    _scrollView.alwaysBounceHorizontal = YES;
    _scrollView.contentInset = UIEdgeInsetsMake(6, 8, 6, 8);
    [self addSubview:_scrollView];

    _stackView = [[UIStackView alloc] initWithFrame:CGRectZero];
    _stackView.translatesAutoresizingMaskIntoConstraints = NO;
    _stackView.axis = UILayoutConstraintAxisHorizontal;
    _stackView.alignment = UIStackViewAlignmentCenter;
    _stackView.spacing = 6.0;
    [_scrollView addSubview:_stackView];

    [NSLayoutConstraint activateConstraints:@[
        [_scrollView.leadingAnchor constraintEqualToAnchor:self.leadingAnchor],
        [_scrollView.trailingAnchor constraintEqualToAnchor:self.trailingAnchor],
        [_scrollView.topAnchor constraintEqualToAnchor:self.topAnchor],
        [_scrollView.bottomAnchor constraintEqualToAnchor:self.bottomAnchor],
        [_stackView.leadingAnchor constraintEqualToAnchor:_scrollView.contentLayoutGuide.leadingAnchor],
        [_stackView.trailingAnchor constraintEqualToAnchor:_scrollView.contentLayoutGuide.trailingAnchor],
        [_stackView.topAnchor constraintEqualToAnchor:_scrollView.contentLayoutGuide.topAnchor],
        [_stackView.bottomAnchor constraintEqualToAnchor:_scrollView.contentLayoutGuide.bottomAnchor],
        [_stackView.heightAnchor constraintEqualToAnchor:_scrollView.frameLayoutGuide.heightAnchor constant:-12.0],
    ]];
    [NSNotificationCenter.defaultCenter addObserver:self
                                           selector:@selector(keyboardPreferencesChanged:)
                                               name:MOSAICKeyboardPreferencesDidChangeNotification
                                             object:nil];
    [self reloadFromPreferences];
    return self;
}

- (void)dealloc {
    [NSNotificationCenter.defaultCenter removeObserver:self];
}

- (CGSize)intrinsicContentSize {
    return CGSizeMake(UIViewNoIntrinsicMetric, 48.0);
}

- (void)keyboardPreferencesChanged:(NSNotification*)notification {
    (void)notification;
    [self reloadFromPreferences];
}

- (NSDictionary*)keySpecWithTitle:(NSString*)title identifier:(NSString*)identifier
                          keyCode:(NSUInteger)keyCode characters:(NSString*)characters {
    return @{ @"title": title, @"id": identifier, @"keyCode": @(keyCode),
              @"characters": characters ?: @"" };
}

- (NSArray<NSDictionary*>*)specsForGroup:(NSString*)group {
    if ([group isEqualToString:MOSAICKeyboardGroupModifiers]) {
        return @[
            [self keySpecWithTitle:@"esc" identifier:@"escape" keyCode:53 characters:@"\x1b"],
            [self keySpecWithTitle:@"tab" identifier:@"tab" keyCode:48 characters:@"\t"],
            @{ @"title": @"⌃", @"id": @"modifier.control", @"modifier": @(kMosaicModifierControl) },
            @{ @"title": @"⌥", @"id": @"modifier.option", @"modifier": @(kMosaicModifierOption) },
            @{ @"title": @"⌘", @"id": @"modifier.command", @"modifier": @(kMosaicModifierCommand) },
        ];
    }
    if ([group isEqualToString:MOSAICKeyboardGroupNavigation]) {
        return @[
            [self keySpecWithTitle:@"←" identifier:@"left" keyCode:123 characters:@""],
            [self keySpecWithTitle:@"↑" identifier:@"up" keyCode:126 characters:@""],
            [self keySpecWithTitle:@"↓" identifier:@"down" keyCode:125 characters:@""],
            [self keySpecWithTitle:@"→" identifier:@"right" keyCode:124 characters:@""],
            [self keySpecWithTitle:@"home" identifier:@"home" keyCode:115 characters:@""],
            [self keySpecWithTitle:@"end" identifier:@"end" keyCode:119 characters:@""],
            [self keySpecWithTitle:@"pg↑" identifier:@"pageUp" keyCode:116 characters:@""],
            [self keySpecWithTitle:@"pg↓" identifier:@"pageDown" keyCode:121 characters:@""],
        ];
    }
    if ([group isEqualToString:MOSAICKeyboardGroupFunctions]) {
        const NSUInteger codes[] = {122, 120, 99, 118, 96, 97, 98, 100, 101, 109, 103, 111};
        NSMutableArray* result = [NSMutableArray arrayWithCapacity:12];
        for (NSUInteger index = 0; index < 12; ++index) {
            [result addObject:[self keySpecWithTitle:[NSString stringWithFormat:@"F%lu", (unsigned long)index + 1]
                                         identifier:[NSString stringWithFormat:@"f%lu", (unsigned long)index + 1]
                                            keyCode:codes[index] characters:@""]];
        }
        return result;
    }
    if ([group isEqualToString:MOSAICKeyboardGroupTerminal]) {
        return @[
            @{ @"title": @"⌃C", @"id": @"control.c", @"keyCode": @8, @"characters": @"c", @"forcedModifiers": @(kMosaicModifierControl) },
            @{ @"title": @"⌃D", @"id": @"control.d", @"keyCode": @2, @"characters": @"d", @"forcedModifiers": @(kMosaicModifierControl) },
            @{ @"title": @"⌃Z", @"id": @"control.z", @"keyCode": @6, @"characters": @"z", @"forcedModifiers": @(kMosaicModifierControl) },
            @{ @"title": @"⌃L", @"id": @"control.l", @"keyCode": @37, @"characters": @"l", @"forcedModifiers": @(kMosaicModifierControl) },
            [self keySpecWithTitle:@"~" identifier:@"tilde" keyCode:50 characters:@"~"],
            [self keySpecWithTitle:@"|" identifier:@"pipe" keyCode:42 characters:@"|"],
            [self keySpecWithTitle:@"/" identifier:@"slash" keyCode:44 characters:@"/"],
            [self keySpecWithTitle:@"\\" identifier:@"backslash" keyCode:42 characters:@"\\"],
            [self keySpecWithTitle:@"-" identifier:@"minus" keyCode:27 characters:@"-"],
            [self keySpecWithTitle:@"_" identifier:@"underscore" keyCode:27 characters:@"_"],
            [self keySpecWithTitle:@"$" identifier:@"dollar" keyCode:21 characters:@"$"],
        ];
    }
    return @[];
}

- (UIButton*)buttonForSpec:(NSDictionary*)spec {
    UIButton* button = [UIButton buttonWithType:UIButtonTypeSystem];
    button.accessibilityIdentifier = [@"MosaicKeyboard." stringByAppendingString:spec[@"id"] ?: @"key"];
    button.titleLabel.font = [UIFont systemFontOfSize:14.0 weight:UIFontWeightMedium];
    button.configuration = [UIButtonConfiguration grayButtonConfiguration];
    button.configuration.cornerStyle = UIButtonConfigurationCornerStyleMedium;
    button.configuration.contentInsets = NSDirectionalEdgeInsetsMake(5, 10, 5, 10);
    [button setTitle:spec[@"title"] forState:UIControlStateNormal];
    [button.heightAnchor constraintEqualToConstant:34.0].active = YES;
    [button.widthAnchor constraintGreaterThanOrEqualToConstant:40.0].active = YES;
    NSNumber* modifier = spec[@"modifier"];
    if (modifier != nil) self.modifierButtons[spec[@"id"]] = button;

    __weak __typeof__(self) weakSelf = self;
    [button addAction:[UIAction actionWithHandler:^(__kindof UIAction* action) {
        (void)action;
        __strong __typeof__(weakSelf) self = weakSelf;
        if (self == nil) return;
        [self activateSpec:spec];
    }] forControlEvents:UIControlEventTouchUpInside];
    return button;
}

- (UIView*)separatorView {
    UIView* separator = [[UIView alloc] initWithFrame:CGRectZero];
    separator.translatesAutoresizingMaskIntoConstraints = NO;
    separator.backgroundColor = UIColor.separatorColor;
    [separator.widthAnchor constraintEqualToConstant:1.0 / UIScreen.mainScreen.scale].active = YES;
    [separator.heightAnchor constraintEqualToConstant:24.0].active = YES;
    return separator;
}

- (void)activateSpec:(NSDictionary*)spec {
    NSNumber* modifier = spec[@"modifier"];
    if (modifier != nil) {
        self.activeModifiers ^= modifier.unsignedIntegerValue;
        [self updateModifierButtons];
        return;
    }
    NSUInteger modifiers = self.activeModifiers;
    NSNumber* forced = spec[@"forcedModifiers"];
    if (forced != nil) modifiers |= forced.unsignedIntegerValue;
    if (self.keyHandler != nil) {
        self.keyHandler(spec[@"id"] ?: @"key",
                        [spec[@"keyCode"] unsignedIntegerValue],
                        spec[@"characters"] ?: @"", modifiers);
    }
    self.activeModifiers = 0;
    [self updateModifierButtons];
}

- (void)updateModifierButtons {
    NSDictionary<NSString*, NSNumber*>* flags = @{
        @"modifier.control": @(kMosaicModifierControl),
        @"modifier.option": @(kMosaicModifierOption),
        @"modifier.command": @(kMosaicModifierCommand),
    };
    [self.modifierButtons enumerateKeysAndObjectsUsingBlock:^(NSString* identifier, UIButton* button, BOOL* stop) {
        (void)stop;
        BOOL selected = (self.activeModifiers & flags[identifier].unsignedIntegerValue) != 0;
        UIButtonConfiguration* configuration = button.configuration ?: [UIButtonConfiguration grayButtonConfiguration];
        configuration.baseForegroundColor = selected ? self.tintColor : UIColor.labelColor;
        configuration.baseBackgroundColor = selected
            ? [self.tintColor colorWithAlphaComponent:0.16] : UIColor.systemFillColor;
        button.configuration = configuration;
        button.accessibilityValue = selected ? @"on" : @"off";
    }];
}
- (void)reloadFromPreferences {
    for (UIView* view in self.stackView.arrangedSubviews.copy) {
        [self.stackView removeArrangedSubview:view];
        [view removeFromSuperview];
    }
    [self.modifierButtons removeAllObjects];
    self.activeModifiers = 0;

    BOOL needsSeparator = NO;
    for (NSString* group in MOSAICKeyboardGroupOrder()) {
        if (!MOSAICKeyboardGroupEnabled(group)) continue;
        NSArray<NSDictionary*>* specs = [self specsForGroup:group];
        if (specs.count == 0) continue;
        if (needsSeparator) [self.stackView addArrangedSubview:[self separatorView]];
        for (NSDictionary* spec in specs) {
            [self.stackView addArrangedSubview:[self buttonForSpec:spec]];
        }
        needsSeparator = YES;
    }
    [self updateModifierButtons];
    [self invalidateIntrinsicContentSize];
}

@end

NS_ASSUME_NONNULL_END
