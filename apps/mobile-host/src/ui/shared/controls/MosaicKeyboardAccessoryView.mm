/*
 * Mosaic — native-looking extended keyboard accessory.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#import "MosaicKeyboardAccessoryView.h"
#import "MosaicClipboardHistory.h"
#import "MosaicKeyboardPreferences.h"
#import "MosaicLocalization.h"

NS_ASSUME_NONNULL_BEGIN

static constexpr NSUInteger kMosaicModifierControl = (1UL << 18);
static constexpr NSUInteger kMosaicModifierOption = (1UL << 19);
static constexpr NSUInteger kMosaicModifierCommand = (1UL << 20);

@interface MosaicKeyboardAccessoryView ()
@property(nonatomic, copy) MOSAICKeyboardAccessoryKeyHandler keyHandler;
@property(nonatomic, strong) UIStackView* quickStackView;
@property(nonatomic, strong) UIButton* groupButton;
@property(nonatomic, strong) UIButton* clipboardButton;
@property(nonatomic, strong) UIScrollView* scrollView;
@property(nonatomic, strong) UIStackView* stackView;
@property(nonatomic, copy, nullable) NSString* activeGroup;
@property(nonatomic, assign) NSUInteger repeatGeneration;
@property(nonatomic, strong) NSMutableDictionary<NSString*, UIButton*>* modifierButtons;
@property(nonatomic, assign) NSUInteger activeModifiers;
@property(nonatomic, assign) NSUInteger lockedModifiers;
@property(nonatomic, strong) UISelectionFeedbackGenerator* selectionFeedback;
@end

@implementation MosaicKeyboardAccessoryView

- (instancetype)initWithKeyHandler:(MOSAICKeyboardAccessoryKeyHandler)handler {
    self = [super initWithFrame:CGRectMake(0, 0, 0, 56) inputViewStyle:UIInputViewStyleKeyboard];
    if (self == nil) return nil;
    _keyHandler = [handler copy];
    _modifierButtons = [NSMutableDictionary dictionary];
    _selectionFeedback = [[UISelectionFeedbackGenerator alloc] init];
    [_selectionFeedback prepare];
    self.autoresizingMask = UIViewAutoresizingFlexibleHeight;

    _quickStackView = [[UIStackView alloc] initWithFrame:CGRectZero];
    _quickStackView.translatesAutoresizingMaskIntoConstraints = NO;
    _quickStackView.axis = UILayoutConstraintAxisHorizontal;
    _quickStackView.alignment = UIStackViewAlignmentCenter;
    _quickStackView.spacing = 5.0;
    [self addSubview:_quickStackView];

    _groupButton = [UIButton buttonWithType:UIButtonTypeSystem];
    _groupButton.translatesAutoresizingMaskIntoConstraints = NO;
    _groupButton.showsMenuAsPrimaryAction = NO;
    [_groupButton addTarget:self action:@selector(showNextGroup) forControlEvents:UIControlEventTouchUpInside];
    _groupButton.configuration = [UIButtonConfiguration plainButtonConfiguration];
    _groupButton.configuration.cornerStyle = UIButtonConfigurationCornerStyleMedium;
    _groupButton.configuration.contentInsets = NSDirectionalEdgeInsetsMake(5, 7, 5, 7);
    [_groupButton.heightAnchor constraintEqualToConstant:44.0].active = YES;
    [self addSubview:_groupButton];

    _clipboardButton = [UIButton buttonWithType:UIButtonTypeSystem];
    _clipboardButton.translatesAutoresizingMaskIntoConstraints = NO;
    _clipboardButton.showsMenuAsPrimaryAction = YES;
    _clipboardButton.accessibilityIdentifier = @"MosaicKeyboard.clipboardHistory";
    _clipboardButton.accessibilityLabel = MOSAICL(@"clipboard.history");
    _clipboardButton.configuration = [UIButtonConfiguration plainButtonConfiguration];
    _clipboardButton.configuration.cornerStyle = UIButtonConfigurationCornerStyleMedium;
    _clipboardButton.configuration.image = [UIImage systemImageNamed:@"doc.on.clipboard"];
    _clipboardButton.configuration.contentInsets = NSDirectionalEdgeInsetsMake(5, 8, 5, 8);
    [_clipboardButton.heightAnchor constraintEqualToConstant:44.0].active = YES;
    [_clipboardButton.widthAnchor constraintEqualToConstant:44.0].active = YES;
    [self addSubview:_clipboardButton];
    [self rebuildClipboardMenu];

    _scrollView = [[UIScrollView alloc] initWithFrame:CGRectZero];
    _scrollView.translatesAutoresizingMaskIntoConstraints = NO;
    _scrollView.showsHorizontalScrollIndicator = NO;
    _scrollView.alwaysBounceHorizontal = YES;
    _scrollView.directionalLockEnabled = YES;
    _scrollView.delaysContentTouches = NO;
    _scrollView.contentInset = UIEdgeInsetsMake(6, 4, 6, 8);
    [self addSubview:_scrollView];

    _stackView = [[UIStackView alloc] initWithFrame:CGRectZero];
    _stackView.translatesAutoresizingMaskIntoConstraints = NO;
    _stackView.axis = UILayoutConstraintAxisHorizontal;
    _stackView.alignment = UIStackViewAlignmentCenter;
    _stackView.spacing = 5.0;
    [_scrollView addSubview:_stackView];

    [NSLayoutConstraint activateConstraints:@[
        [_quickStackView.leadingAnchor constraintEqualToAnchor:self.leadingAnchor constant:8.0],
        [_quickStackView.centerYAnchor constraintEqualToAnchor:self.centerYAnchor],
        [_groupButton.leadingAnchor constraintEqualToAnchor:_quickStackView.trailingAnchor constant:5.0],
        [_groupButton.centerYAnchor constraintEqualToAnchor:self.centerYAnchor],
        [_clipboardButton.leadingAnchor constraintEqualToAnchor:_groupButton.trailingAnchor constant:2.0],
        [_clipboardButton.centerYAnchor constraintEqualToAnchor:self.centerYAnchor],
        [_scrollView.leadingAnchor constraintEqualToAnchor:_clipboardButton.trailingAnchor constant:2.0],
        [_scrollView.trailingAnchor constraintEqualToAnchor:self.trailingAnchor],
        [_scrollView.topAnchor constraintEqualToAnchor:self.topAnchor],
        [_scrollView.bottomAnchor constraintEqualToAnchor:self.bottomAnchor],
        [_stackView.leadingAnchor constraintEqualToAnchor:_scrollView.contentLayoutGuide.leadingAnchor],
        [_stackView.trailingAnchor constraintEqualToAnchor:_scrollView.contentLayoutGuide.trailingAnchor],
        [_stackView.topAnchor constraintEqualToAnchor:_scrollView.contentLayoutGuide.topAnchor],
        [_stackView.bottomAnchor constraintEqualToAnchor:_scrollView.contentLayoutGuide.bottomAnchor],
        [_stackView.heightAnchor constraintEqualToAnchor:_scrollView.frameLayoutGuide.heightAnchor constant:-12.0],
    ]];
    [NSNotificationCenter.defaultCenter addObserver:self selector:@selector(keyboardPreferencesChanged:)
                                               name:MOSAICKeyboardPreferencesDidChangeNotification object:nil];
    [NSNotificationCenter.defaultCenter addObserver:self selector:@selector(keyboardPreferencesChanged:)
                                               name:MOSAICLanguageDidChangeNotification object:nil];
    [self reloadFromPreferences];
    return self;
}

- (void)dealloc {
    [NSNotificationCenter.defaultCenter removeObserver:self];
}

- (CGSize)intrinsicContentSize {
    return CGSizeMake(UIViewNoIntrinsicMetric, 56.0);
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
            [self keySpecWithTitle:@"⌦" identifier:@"forwardDelete" keyCode:117 characters:@""],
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
            @{ @"title": @"⌃A", @"id": @"control.a", @"keyCode": @0, @"characters": @"a", @"forcedModifiers": @(kMosaicModifierControl) },
            @{ @"title": @"⌃E", @"id": @"control.e", @"keyCode": @14, @"characters": @"e", @"forcedModifiers": @(kMosaicModifierControl) },
            @{ @"title": @"⌃U", @"id": @"control.u", @"keyCode": @32, @"characters": @"u", @"forcedModifiers": @(kMosaicModifierControl) },
            @{ @"title": @"⌃K", @"id": @"control.k", @"keyCode": @40, @"characters": @"k", @"forcedModifiers": @(kMosaicModifierControl) },
            @{ @"title": @"⌃W", @"id": @"control.w", @"keyCode": @13, @"characters": @"w", @"forcedModifiers": @(kMosaicModifierControl) },
            @{ @"title": @"⌃L", @"id": @"control.l", @"keyCode": @37, @"characters": @"l", @"forcedModifiers": @(kMosaicModifierControl) },
            @{ @"title": @"⌃D", @"id": @"control.d", @"keyCode": @2, @"characters": @"d", @"forcedModifiers": @(kMosaicModifierControl) },
            @{ @"title": @"⌃Z", @"id": @"control.z", @"keyCode": @6, @"characters": @"z", @"forcedModifiers": @(kMosaicModifierControl) },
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

- (BOOL)specRepeats:(NSDictionary*)spec {
    NSString* identifier = spec[@"id"] ?: @"";
    return [@[ @"left", @"right", @"up", @"down", @"pageUp", @"pageDown", @"forwardDelete" ] containsObject:identifier];
}

- (void)stopRepeating {
    self.repeatGeneration += 1;
}

- (void)scheduleRepeatForSpec:(NSDictionary*)spec generation:(NSUInteger)generation delay:(NSTimeInterval)delay {
    __weak __typeof__(self) weakSelf = self;
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(delay * NSEC_PER_SEC)),
                   dispatch_get_main_queue(), ^{
        __strong __typeof__(weakSelf) self = weakSelf;
        if (self == nil || generation != self.repeatGeneration) return;
        [self activateSpec:spec];
        [self scheduleRepeatForSpec:spec generation:generation delay:0.075];
    });
}

- (void)beginRepeatingSpec:(NSDictionary*)spec {
    [self stopRepeating];
    [self activateSpec:spec];
    NSUInteger generation = self.repeatGeneration;
    [self scheduleRepeatForSpec:spec generation:generation delay:0.38];
}

- (UIButton*)buttonForSpec:(NSDictionary*)spec {
    UIButton* button = [UIButton buttonWithType:UIButtonTypeSystem];
    button.accessibilityIdentifier = [@"MosaicKeyboard." stringByAppendingString:spec[@"id"] ?: @"key"];
    button.titleLabel.font = [UIFont systemFontOfSize:14.0 weight:UIFontWeightMedium];
    button.configuration = [UIButtonConfiguration grayButtonConfiguration];
    button.configuration.cornerStyle = UIButtonConfigurationCornerStyleMedium;
    button.configuration.contentInsets = NSDirectionalEdgeInsetsMake(5, 9, 5, 9);
    [button setTitle:spec[@"title"] forState:UIControlStateNormal];
    [button.heightAnchor constraintEqualToConstant:44.0].active = YES;
    [button.widthAnchor constraintGreaterThanOrEqualToConstant:44.0].active = YES;
    NSNumber* modifier = spec[@"modifier"];
    if (modifier != nil) {
        button.tag = (NSInteger)modifier.unsignedIntegerValue;
        self.modifierButtons[spec[@"id"]] = button;
        UILongPressGestureRecognizer* longPress = [[UILongPressGestureRecognizer alloc]
            initWithTarget:self action:@selector(modifierLongPressed:)];
        longPress.minimumPressDuration = 0.45;
        [button addGestureRecognizer:longPress];
    }

    __weak __typeof__(self) weakSelf = self;
    if ([self specRepeats:spec]) {
        [button addAction:[UIAction actionWithHandler:^(__kindof UIAction* action) {
            (void)action;
            [weakSelf beginRepeatingSpec:spec];
        }] forControlEvents:UIControlEventTouchDown];
        [button addAction:[UIAction actionWithHandler:^(__kindof UIAction* action) {
            (void)action;
            [weakSelf stopRepeating];
        }] forControlEvents:(UIControlEventTouchUpInside | UIControlEventTouchUpOutside |
                            UIControlEventTouchCancel | UIControlEventTouchDragExit)];
    } else {
        [button addAction:[UIAction actionWithHandler:^(__kindof UIAction* action) {
            (void)action;
            [weakSelf activateSpec:spec];
        }] forControlEvents:UIControlEventTouchUpInside];
    }
    return button;
}

- (void)modifierLongPressed:(UILongPressGestureRecognizer*)gesture {
    if (gesture.state != UIGestureRecognizerStateBegan) return;
    UIButton* button = [gesture.view isKindOfClass:UIButton.class] ? (UIButton*)gesture.view : nil;
    NSUInteger modifier = (NSUInteger)button.tag;
    if (modifier == 0) return;
    if ((self.lockedModifiers & modifier) != 0) {
        self.lockedModifiers &= ~modifier;
    } else {
        self.lockedModifiers |= modifier;
        self.activeModifiers &= ~modifier;
    }
    [self.selectionFeedback selectionChanged];
    [self.selectionFeedback prepare];
    [self updateModifierButtons];
}

- (void)activateSpec:(NSDictionary*)spec {
    NSNumber* modifier = spec[@"modifier"];
    if (modifier != nil) {
        NSUInteger mask = modifier.unsignedIntegerValue;
        if ((self.lockedModifiers & mask) != 0) {
            self.lockedModifiers &= ~mask;
            self.activeModifiers &= ~mask;
        } else {
            self.activeModifiers ^= mask;
        }
        [self.selectionFeedback selectionChanged];
        [self.selectionFeedback prepare];
        [self updateModifierButtons];
        return;
    }
    NSUInteger modifiers = self.activeModifiers | self.lockedModifiers;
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
        NSUInteger mask = flags[identifier].unsignedIntegerValue;
        BOOL selected = (self.activeModifiers & mask) != 0;
        BOOL locked = (self.lockedModifiers & mask) != 0;
        UIButtonConfiguration* configuration = button.configuration ?: [UIButtonConfiguration grayButtonConfiguration];
        configuration.baseForegroundColor = (selected || locked) ? self.tintColor : UIColor.labelColor;
        configuration.baseBackgroundColor = locked
            ? [self.tintColor colorWithAlphaComponent:0.30]
            : (selected ? [self.tintColor colorWithAlphaComponent:0.16] : UIColor.systemFillColor);
        button.configuration = configuration;
        button.accessibilityValue = locked ? @"locked" : (selected ? @"on" : @"off");
    }];
}

- (NSString*)clipboardPreviewForText:(NSString*)text {
    NSString* preview = [text stringByReplacingOccurrencesOfString:@"\r\n" withString:@" ↵ "];
    preview = [preview stringByReplacingOccurrencesOfString:@"\n" withString:@" ↵ "];
    preview = [preview stringByReplacingOccurrencesOfString:@"\r" withString:@" ↵ "];
    preview = [preview stringByReplacingOccurrencesOfString:@"\t" withString:@" ⇥ "];
    if ([[preview stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet] length] == 0) {
        preview = MOSAICL(@"clipboard.whitespace");
    }
    static constexpr NSUInteger kPreviewLimit = 54;
    if (preview.length > kPreviewLimit) {
        preview = [[preview substringToIndex:kPreviewLimit - 1] stringByAppendingString:@"…"];
    }
    return preview;
}

- (UIAction*)clipboardActionForText:(NSString*)text {
    __weak __typeof__(self) weakSelf = self;
    return [UIAction actionWithTitle:[self clipboardPreviewForText:text]
                              image:[UIImage systemImageNamed:@"doc.text"]
                         identifier:nil
                            handler:^(__kindof UIAction* action) {
        (void)action;
        __strong __typeof__(weakSelf) self = weakSelf;
        if (self == nil || text.length == 0) return;
        [MosaicClipboardHistory.sharedHistory useText:text];
        if (self.keyHandler != nil) {
            self.keyHandler(@"clipboard.paste", UINT32_MAX, text, 0);
        }
        self.activeModifiers = 0;
        [self updateModifierButtons];
        [self.selectionFeedback selectionChanged];
        [self.selectionFeedback prepare];
    }];
}

- (NSArray<UIMenuElement*>*)clipboardMenuElements {
    MosaicClipboardHistory* history = MosaicClipboardHistory.sharedHistory;
    [history captureCurrentPasteboard];
    NSArray<NSString*>* items = history.items;
    NSMutableArray<UIMenuElement*>* elements = [NSMutableArray array];
    NSUInteger primaryCount = MIN((NSUInteger)8, items.count);
    for (NSUInteger index = 0; index < primaryCount; ++index) {
        [elements addObject:[self clipboardActionForText:items[index]]];
    }
    if (items.count > primaryCount) {
        NSMutableArray<UIMenuElement*>* older = [NSMutableArray array];
        for (NSUInteger index = primaryCount; index < items.count; ++index) {
            [older addObject:[self clipboardActionForText:items[index]]];
        }
        [elements addObject:[UIMenu menuWithTitle:MOSAICL(@"clipboard.older_items")
                                            image:[UIImage systemImageNamed:@"clock"]
                                       identifier:nil options:0 children:older]];
    }
    if (items.count == 0) {
        UIAction* empty = [UIAction actionWithTitle:MOSAICL(@"clipboard.empty_history")
                                             image:[UIImage systemImageNamed:@"clipboard"]
                                        identifier:nil handler:^(__kindof UIAction* action) { (void)action; }];
        empty.attributes = UIMenuElementAttributesDisabled;
        [elements addObject:empty];
    } else {
        [elements addObject:[UIMenu menuWithTitle:@"" image:nil identifier:nil
                                        options:UIMenuOptionsDisplayInline children:@[
            [UIAction actionWithTitle:MOSAICL(@"clipboard.clear_history")
                                image:[UIImage systemImageNamed:@"trash"]
                           identifier:nil
                              handler:^(__kindof UIAction* action) {
                (void)action;
                [MosaicClipboardHistory.sharedHistory clearHistory];
            }]
        ]]];
        ((UIAction*)((UIMenu*)elements.lastObject).children.firstObject).attributes = UIMenuElementAttributesDestructive;
    }
    return elements;
}

- (void)rebuildClipboardMenu {
    __weak __typeof__(self) weakSelf = self;
    UIDeferredMenuElement* deferred = [UIDeferredMenuElement elementWithProvider:^(
        void (^completion)(NSArray<UIMenuElement*>* elements)) {
        __strong __typeof__(weakSelf) self = weakSelf;
        completion(self != nil ? [self clipboardMenuElements] : @[]);
    }];
    self.clipboardButton.menu = [UIMenu menuWithTitle:MOSAICL(@"clipboard.history")
                                               image:nil identifier:nil options:0 children:@[deferred]];
}

- (NSString*)menuTitleForGroup:(NSString*)group {
    if ([group isEqualToString:MOSAICKeyboardGroupNavigation]) return MOSAICL(@"settings.keyboard.group_navigation");
    if ([group isEqualToString:MOSAICKeyboardGroupFunctions]) return MOSAICL(@"settings.keyboard.group_functions");
    return MOSAICL(@"settings.keyboard.group_terminal");
}

- (NSString*)compactTitleForGroup:(NSString*)group {
    if ([group isEqualToString:MOSAICKeyboardGroupNavigation]) return @"Nav";
    if ([group isEqualToString:MOSAICKeyboardGroupFunctions]) return @"Fn";
    return @">_";
}

- (NSArray<NSString*>*)enabledPageGroups {
    NSMutableArray<NSString*>* result = [NSMutableArray array];
    for (NSString* group in MOSAICKeyboardGroupOrder()) {
        if ([group isEqualToString:MOSAICKeyboardGroupModifiers]) continue;
        if (MOSAICKeyboardGroupEnabled(group)) [result addObject:group];
    }
    return result;
}

- (void)showGroup:(NSString*)group {
    BOOL changed = ![self.activeGroup isEqualToString:group];
    self.activeGroup = group;
    MOSAICSetKeyboardPreferredGroup(group);
    [self reloadActiveGroup];
    [self rebuildGroupMenu];
    if (changed) {
        [self.selectionFeedback selectionChanged];
        [self.selectionFeedback prepare];
    }
}

- (void)showNextGroup {
    NSArray<NSString*>* groups = [self enabledPageGroups];
    if (groups.count < 2) return;
    NSUInteger index = [groups indexOfObject:self.activeGroup ?: @""];
    if (index == NSNotFound) index = 0;
    else index = (index + 1) % groups.count;
    [self showGroup:groups[index]];
}

- (void)rebuildGroupMenu {
    NSArray<NSString*>* groups = [self enabledPageGroups];
    NSMutableArray<UIMenuElement*>* actions = [NSMutableArray arrayWithCapacity:groups.count];
    __weak __typeof__(self) weakSelf = self;
    for (NSString* group in groups) {
        UIAction* action = [UIAction actionWithTitle:[self menuTitleForGroup:group]
                                              image:nil
                                         identifier:nil
                                            handler:^(__kindof UIAction* item) {
            (void)item;
            [weakSelf showGroup:group];
        }];
        action.state = [group isEqualToString:self.activeGroup] ? UIMenuElementStateOn : UIMenuElementStateOff;
        [actions addObject:action];
    }
    self.groupButton.menu = [UIMenu menuWithChildren:actions];
    self.groupButton.hidden = groups.count == 0;
    self.groupButton.accessibilityLabel = self.activeGroup.length > 0 ? [self menuTitleForGroup:self.activeGroup] : nil;
    UIButtonConfiguration* configuration = self.groupButton.configuration ?: [UIButtonConfiguration plainButtonConfiguration];
    configuration.title = self.activeGroup.length > 0 ? [self compactTitleForGroup:self.activeGroup] : @"";
    configuration.image = [UIImage systemImageNamed:@"chevron.down"];
    configuration.imagePlacement = NSDirectionalRectEdgeTrailing;
    configuration.imagePadding = 4.0;
    self.groupButton.configuration = configuration;
}

- (void)reloadActiveGroup {
    [self stopRepeating];
    for (UIView* view in self.stackView.arrangedSubviews.copy) {
        [self.stackView removeArrangedSubview:view];
        [view removeFromSuperview];
    }
    if (self.activeGroup.length == 0) {
        self.scrollView.hidden = YES;
        return;
    }
    self.scrollView.hidden = NO;
    for (NSDictionary* spec in [self specsForGroup:self.activeGroup]) {
        [self.stackView addArrangedSubview:[self buttonForSpec:spec]];
    }
    [self.scrollView setContentOffset:CGPointZero animated:NO];
}

- (void)reloadFromPreferences {
    [self stopRepeating];
    for (UIView* view in self.quickStackView.arrangedSubviews.copy) {
        [self.quickStackView removeArrangedSubview:view];
        [view removeFromSuperview];
    }
    [self.modifierButtons removeAllObjects];
    self.activeModifiers = 0;
    if (!MOSAICKeyboardGroupEnabled(MOSAICKeyboardGroupModifiers)) self.lockedModifiers = 0;

    if (MOSAICKeyboardGroupEnabled(MOSAICKeyboardGroupModifiers)) {
        for (NSDictionary* spec in [self specsForGroup:MOSAICKeyboardGroupModifiers]) {
            [self.quickStackView addArrangedSubview:[self buttonForSpec:spec]];
        }
    }

    NSArray<NSString*>* groups = [self enabledPageGroups];
    if (self.activeGroup.length == 0 || ![groups containsObject:self.activeGroup]) {
        NSString* preferred = MOSAICKeyboardPreferredGroup();
        self.activeGroup = [groups containsObject:preferred] ? preferred : groups.firstObject;
        if (self.activeGroup.length > 0) MOSAICSetKeyboardPreferredGroup(self.activeGroup);
    }
    [self reloadActiveGroup];
    [self rebuildGroupMenu];
    self.clipboardButton.accessibilityLabel = MOSAICL(@"clipboard.history");
    [self rebuildClipboardMenu];
    [self updateModifierButtons];
    [self invalidateIntrinsicContentSize];
}

@end

NS_ASSUME_NONNULL_END
