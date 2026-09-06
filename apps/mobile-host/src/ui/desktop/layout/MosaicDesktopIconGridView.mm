/*
 * Mosaic — desktop application icons.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#import "MosaicDesktopIconGridView.h"

#import "MosaicDesktopLayoutStore.h"
#import "MosaicLibrary.h"
#import "MosaicLocalization.h"

NS_ASSUME_NONNULL_BEGIN

@interface MosaicDesktopIconControl : UIControl <UIContextMenuInteractionDelegate>
@property(nonatomic, strong) UIImageView* iconView;
@property(nonatomic, strong) UILabel* titleLabel;
@property(nonatomic, strong) MOSAICLibraryEntry* entry;
@end

@implementation MosaicDesktopIconControl

- (instancetype)initWithFrame:(CGRect)frame {
    self = [super initWithFrame:frame];
    if (!self) return nil;
    self.accessibilityTraits = UIAccessibilityTraitButton;

    self.iconView = [[UIImageView alloc] initWithFrame:CGRectZero];
    self.iconView.contentMode = UIViewContentModeScaleAspectFill;
    self.iconView.clipsToBounds = YES;
    self.iconView.layer.cornerRadius = 18.0;
    self.iconView.layer.cornerCurve = kCACornerCurveContinuous;
    self.iconView.layer.shadowColor = UIColor.blackColor.CGColor;
    self.iconView.layer.shadowOpacity = 0.24;
    self.iconView.layer.shadowRadius = 8.0;
    self.iconView.layer.shadowOffset = CGSizeMake(0, 4);
    [self addSubview:self.iconView];

    self.titleLabel = [[UILabel alloc] initWithFrame:CGRectZero];
    self.titleLabel.font = [UIFont systemFontOfSize:12.0 weight:UIFontWeightSemibold];
    self.titleLabel.textColor = UIColor.whiteColor;
    self.titleLabel.textAlignment = NSTextAlignmentCenter;
    self.titleLabel.numberOfLines = 2;
    self.titleLabel.layer.shadowColor = UIColor.blackColor.CGColor;
    self.titleLabel.layer.shadowOpacity = 0.75;
    self.titleLabel.layer.shadowRadius = 2.0;
    self.titleLabel.layer.shadowOffset = CGSizeMake(0, 1);
    [self addSubview:self.titleLabel];

    [self addInteraction:[[UIContextMenuInteraction alloc] initWithDelegate:self]];
    return self;
}

- (void)layoutSubviews {
    [super layoutSubviews];
    const CGFloat icon = MIN(72.0, MAX(56.0, self.bounds.size.width - 20.0));
    self.iconView.frame = CGRectMake((self.bounds.size.width - icon) * 0.5, 4.0, icon, icon);
    self.titleLabel.frame = CGRectMake(2.0, CGRectGetMaxY(self.iconView.frame) + 6.0,
                                       self.bounds.size.width - 4.0, 32.0);
}

- (void)setHighlighted:(BOOL)highlighted {
    [super setHighlighted:highlighted];
    [UIView animateWithDuration:0.10 animations:^{
        self.transform = highlighted ? CGAffineTransformMakeScale(0.94, 0.94)
                                     : CGAffineTransformIdentity;
    }];
}

- (UIContextMenuConfiguration* _Nullable)contextMenuInteraction:(UIContextMenuInteraction*)interaction
                          configurationForMenuAtLocation:(CGPoint)location {
    (void)interaction;
    (void)location;
    MOSAICLibraryEntry* entry = self.entry;
    if (entry == nil) return nil;
    return [UIContextMenuConfiguration configurationWithIdentifier:nil previewProvider:nil
        actionProvider:^UIMenu*(NSArray<UIMenuElement*>* suggestedActions) {
        (void)suggestedActions;
        MOSAICDesktopLayoutStore* store = MOSAICDesktopLayoutStore.sharedStore;
        BOOL pinned = [store isEntryPinnedToDock:entry];
        UIAction* pin = [UIAction actionWithTitle:pinned ? MOSAICL(@"desktop.customize.remove_from_dock") : MOSAICL(@"desktop.customize.pin_to_dock")
                                             image:[UIImage systemImageNamed:pinned ? @"pin.slash" : @"pin"]
                                        identifier:nil
                                           handler:^(UIAction* action) {
            (void)action;
            [store setEntry:entry pinnedToDock:!pinned];
        }];
        UIAction* remove = [UIAction actionWithTitle:MOSAICL(@"ui.desktop_icon_grid_view.remove_from_desktop")
                                                image:[UIImage systemImageNamed:@"rectangle.badge.minus"]
                                           identifier:nil
                                              handler:^(UIAction* action) {
            (void)action;
            [store setEntry:entry onDesktop:NO];
        }];
        return [UIMenu menuWithChildren:@[ pin, remove ]];
    }];
}

@end

@interface MosaicDesktopIconGridView ()
@property(nonatomic, strong) NSArray<MosaicDesktopIconControl*>* controls;
@end

@implementation MosaicDesktopIconGridView

- (instancetype)initWithFrame:(CGRect)frame {
    self = [super initWithFrame:frame];
    if (!self) return nil;
    self.backgroundColor = UIColor.clearColor;
    self.controls = @[];
    [NSNotificationCenter.defaultCenter addObserver:self
                                           selector:@selector(layoutChanged:)
                                               name:MOSAICDesktopLayoutDidChangeNotification
                                             object:nil];
    [self reloadEntries];
    return self;
}

- (void)dealloc {
    [NSNotificationCenter.defaultCenter removeObserver:self];
}

- (void)layoutChanged:(NSNotification*)notification {
    (void)notification;
    [self reloadEntries];
}

- (void)reloadEntries {
    for (UIView* view in self.controls) [view removeFromSuperview];
    NSMutableArray<MosaicDesktopIconControl*>* controls = [NSMutableArray array];
    for (MOSAICLibraryEntry* entry in MOSAICDesktopLayoutStore.sharedStore.desktopEntries) {
        MosaicDesktopIconControl* control = [[MosaicDesktopIconControl alloc] initWithFrame:CGRectZero];
        control.entry = entry;
        control.iconView.image = [MOSAICLibraryManager.sharedManager iconForEntry:entry];
        control.titleLabel.text = entry.name;
        control.accessibilityLabel = entry.name;
        // A plain UIControl sends touch-up-inside for a finger tap.  Primary
        // action is useful for keyboard/pointer activation, but relying on it
        // alone makes icons appear inert on iPad touch input.
        [control addTarget:self action:@selector(iconTapped:)
          forControlEvents:UIControlEventTouchUpInside | UIControlEventPrimaryActionTriggered];
        [self addSubview:control];
        [controls addObject:control];
    }
    self.controls = controls;
    [self setNeedsLayout];
}

- (void)layoutSubviews {
    [super layoutSubviews];
    const CGFloat cellWidth = 104.0;
    const CGFloat cellHeight = 122.0;
    const CGFloat spacingX = 18.0;
    const CGFloat spacingY = 14.0;
    NSInteger rows = MAX(1, (NSInteger)floor((self.bounds.size.height + spacingY) /
                                             (cellHeight + spacingY)));
    [self.controls enumerateObjectsUsingBlock:^(MosaicDesktopIconControl* control,
                                                 NSUInteger index,
                                                 BOOL* stop) {
        (void)stop;
        NSInteger column = (NSInteger)index / rows;
        NSInteger row = (NSInteger)index % rows;
        CGFloat x = 20.0 + column * (cellWidth + spacingX);
        CGFloat y = 16.0 + row * (cellHeight + spacingY);
        control.frame = CGRectMake(x, y, cellWidth, cellHeight);
    }];
}

- (void)iconTapped:(MosaicDesktopIconControl*)sender {
    if (sender.entry != nil) {
        [self.delegate desktopIconGrid:self didActivateEntry:sender.entry];
    }
}

@end

NS_ASSUME_NONNULL_END
