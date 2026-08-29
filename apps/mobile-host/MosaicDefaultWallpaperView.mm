/*
 * Mosaic — branded default wallpaper.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 * Changelog:
 * - 2026-08-29: lift default Mosaic logo brightness and add a subtle glow.
 */
#import "MosaicDefaultWallpaperView.h"

#import "MosaicDesktopAppearance.h"

NS_ASSUME_NONNULL_BEGIN

@interface MosaicDefaultWallpaperView ()
@property(nonatomic, strong) CAGradientLayer* gradientLayer;
@property(nonatomic, strong) UIImageView* logoView;
@end

@implementation MosaicDefaultWallpaperView

- (instancetype)initWithFrame:(CGRect)frame {
    self = [super initWithFrame:frame];
    if (!self) return nil;
    self.userInteractionEnabled = NO;

    self.gradientLayer = [CAGradientLayer layer];
    self.gradientLayer.colors = @[
        (id)[UIColor colorWithRed:0.035 green:0.045 blue:0.075 alpha:1.0].CGColor,
        (id)[UIColor colorWithRed:0.075 green:0.060 blue:0.115 alpha:1.0].CGColor,
        (id)[UIColor colorWithRed:0.025 green:0.030 blue:0.045 alpha:1.0].CGColor,
    ];
    self.gradientLayer.locations = @[ @0.0, @0.52, @1.0 ];
    self.gradientLayer.startPoint = CGPointMake(0.0, 0.0);
    self.gradientLayer.endPoint = CGPointMake(1.0, 1.0);
    [self.layer addSublayer:self.gradientLayer];

    NSString* logoPath = [NSBundle.mainBundle pathForResource:@"logo-nobg" ofType:@"png"];
    UIImage* logo = logoPath.length > 0 ? [UIImage imageWithContentsOfFile:logoPath] : nil;
    self.logoView = [[UIImageView alloc] initWithImage:logo];
    self.logoView.contentMode = UIViewContentModeScaleAspectFit;
    self.logoView.alpha = 0.28;
    self.logoView.layer.shadowColor = UIColor.whiteColor.CGColor;
    self.logoView.layer.shadowOpacity = 0.10;
    self.logoView.layer.shadowRadius = 16.0;
    self.logoView.layer.shadowOffset = CGSizeZero;
    [self addSubview:self.logoView];

    [NSNotificationCenter.defaultCenter addObserver:self
                                           selector:@selector(appearanceChanged:)
                                               name:MOSAICDesktopAppearanceDidChangeNotification
                                             object:nil];
    [self refreshVisibility];
    return self;
}

- (void)dealloc {
    [NSNotificationCenter.defaultCenter removeObserver:self];
}

- (void)layoutSubviews {
    [super layoutSubviews];
    self.gradientLayer.frame = self.bounds;
    CGFloat maximumWidth = MIN(self.bounds.size.width * 0.46, 620.0);
    CGFloat maximumHeight = MIN(self.bounds.size.height * 0.30, 260.0);
    self.logoView.frame = CGRectMake((self.bounds.size.width - maximumWidth) * 0.5,
                                     (self.bounds.size.height - maximumHeight) * 0.5 - 8.0,
                                     maximumWidth,
                                     maximumHeight);
}

- (void)appearanceChanged:(NSNotification*)notification {
    (void)notification;
    [self refreshVisibility];
}

- (void)refreshVisibility {
    self.hidden = MOSAICDesktopAppearance.sharedAppearance.hasCustomWallpaper;
}

@end

NS_ASSUME_NONNULL_END
