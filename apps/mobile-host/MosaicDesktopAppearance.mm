/*
 * Mosaic — desktop appearance preferences.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: persistent dock preferences, normalized wallpaper storage and renderer.
 * Changelog:
 * - 2026-08-28: make Mosaic branding and a visible Dock the initial desktop defaults.
 * - 2026-08-28: make wallpaper normalization explicit and bounded.
 * - 2026-08-28: initial implementation.
 */
#import "MosaicDesktopAppearance.h"

#include <cmath>

NS_ASSUME_NONNULL_BEGIN

NSNotificationName const MOSAICDesktopAppearanceDidChangeNotification =
    @"MOSAICDesktopAppearanceDidChangeNotification";

static NSString* const kDockEdgeKey = @"MOSAICDockEdge";
static NSString* const kDockLayoutModeKey = @"MOSAICDockLayoutMode";
static NSString* const kDockAutoHideKey = @"MOSAICDockAutoHide";
static NSString* const kWallpaperBlurKey = @"MOSAICWallpaperBlur";
static NSString* const kWallpaperDimKey = @"MOSAICWallpaperDim";
static NSString* const kWallpaperFileName = @"wallpaper-v1.jpg";
static const CGFloat kDefaultWallpaperDim = 0.18;
static const CGFloat kMaximumWallpaperDim = 0.85;
static const size_t kMaximumImportedWallpaperBytes = 128U * 1024U * 1024U;
static const CGFloat kMaximumWallpaperDimension = 4096.0;

static NSError* MOSAICAppearanceError(NSInteger code, NSString* message) {
    return [NSError errorWithDomain:@"dev.mosaic.appearance"
                               code:code
                           userInfo:@{NSLocalizedDescriptionKey : message}];
}

static CGFloat MOSAICClamp(CGFloat value, CGFloat minimum, CGFloat maximum) {
    return MIN(MAX(value, minimum), maximum);
}

@interface MOSAICDesktopAppearance ()
@property(nonatomic, strong, nullable) UIImage* cachedWallpaper;
@end

@implementation MOSAICDesktopAppearance

+ (instancetype)sharedAppearance {
    static MOSAICDesktopAppearance* appearance;
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{
        appearance = [[MOSAICDesktopAppearance alloc] init];
    });
    return appearance;
}

- (NSUserDefaults*)defaults {
    return NSUserDefaults.standardUserDefaults;
}

- (NSURL*)appearanceDirectoryURL {
    NSURL* applicationSupport = [NSFileManager.defaultManager
        URLsForDirectory:NSApplicationSupportDirectory
               inDomains:NSUserDomainMask].firstObject;
    NSURL* directory = [[applicationSupport URLByAppendingPathComponent:@"Mosaic"
                                                             isDirectory:YES]
        URLByAppendingPathComponent:@"Appearance" isDirectory:YES];
    [NSFileManager.defaultManager createDirectoryAtURL:directory
                           withIntermediateDirectories:YES
                                            attributes:nil
                                                 error:nil];
    return directory;
}

- (NSURL*)wallpaperURL {
    return [[self appearanceDirectoryURL] URLByAppendingPathComponent:kWallpaperFileName];
}

- (void)notifyChanged {
    void (^post)(void) = ^{
        [NSNotificationCenter.defaultCenter
            postNotificationName:MOSAICDesktopAppearanceDidChangeNotification
                          object:self];
    };
    if (NSThread.isMainThread) post();
    else dispatch_async(dispatch_get_main_queue(), post);
}

#pragma mark - Dock

- (MOSAICDockEdge)dockEdge {
    NSInteger raw = [[self defaults] objectForKey:kDockEdgeKey]
        ? [[self defaults] integerForKey:kDockEdgeKey]
        : MOSAICDockEdgeLeft;
    // Bottom (and any future value) was supported by an older build, but it
    // overlaps iPad system gestures. Treat legacy persisted values as left so
    // the dock can only ever be rendered on a side edge.
    if (raw != MOSAICDockEdgeLeft && raw != MOSAICDockEdgeRight) return MOSAICDockEdgeLeft;
    return (MOSAICDockEdge)raw;
}

- (void)setDockEdge:(MOSAICDockEdge)dockEdge {
    MOSAICDockEdge normalized =
        (dockEdge == MOSAICDockEdgeRight) ? MOSAICDockEdgeRight : MOSAICDockEdgeLeft;
    NSInteger persisted = [[self defaults] objectForKey:kDockEdgeKey]
        ? [[self defaults] integerForKey:kDockEdgeKey] : MOSAICDockEdgeLeft;
    if (persisted == normalized) return;
    [[self defaults] setInteger:normalized forKey:kDockEdgeKey];
    [self notifyChanged];
}

- (MOSAICDockLayoutMode)dockLayoutMode {
    NSInteger raw = [[self defaults] integerForKey:kDockLayoutModeKey];
    return raw == MOSAICDockLayoutModePinned
        ? MOSAICDockLayoutModePinned : MOSAICDockLayoutModeOverlay;
}

- (void)setDockLayoutMode:(MOSAICDockLayoutMode)dockLayoutMode {
    MOSAICDockLayoutMode normalized = dockLayoutMode == MOSAICDockLayoutModePinned
        ? MOSAICDockLayoutModePinned : MOSAICDockLayoutModeOverlay;
    if (self.dockLayoutMode == normalized) return;
    [[self defaults] setInteger:normalized forKey:kDockLayoutModeKey];
    [self notifyChanged];
}

- (BOOL)dockAutoHide {
    id persisted = [[self defaults] objectForKey:kDockAutoHideKey];
    return persisted == nil ? NO : [[self defaults] boolForKey:kDockAutoHideKey];
}

- (void)setDockAutoHide:(BOOL)dockAutoHide {
    if (self.dockAutoHide == dockAutoHide) return;
    [[self defaults] setBool:dockAutoHide forKey:kDockAutoHideKey];
    [self notifyChanged];
}

#pragma mark - Wallpaper

- (BOOL)wallpaperBlurEnabled {
    return [[self defaults] boolForKey:kWallpaperBlurKey];
}

- (void)setWallpaperBlurEnabled:(BOOL)wallpaperBlurEnabled {
    if (self.wallpaperBlurEnabled == wallpaperBlurEnabled) return;
    [[self defaults] setBool:wallpaperBlurEnabled forKey:kWallpaperBlurKey];
    [self notifyChanged];
}

- (CGFloat)wallpaperDimAmount {
    id persisted = [[self defaults] objectForKey:kWallpaperDimKey];
    if (persisted == nil) return kDefaultWallpaperDim;
    return MOSAICClamp([[self defaults] doubleForKey:kWallpaperDimKey], 0.0, kMaximumWallpaperDim);
}

- (void)setWallpaperDimAmount:(CGFloat)wallpaperDimAmount {
    CGFloat normalized = MOSAICClamp(wallpaperDimAmount, 0.0, kMaximumWallpaperDim);
    if (std::fabs(self.wallpaperDimAmount - normalized) < 0.001) return;
    [[self defaults] setDouble:normalized forKey:kWallpaperDimKey];
    [self notifyChanged];
}

- (BOOL)hasCustomWallpaper {
    BOOL isDirectory = NO;
    return [NSFileManager.defaultManager fileExistsAtPath:self.wallpaperURL.path
                                              isDirectory:&isDirectory] && !isDirectory;
}

- (nullable UIImage*)wallpaperImage {
    if (!self.hasCustomWallpaper) {
        self.cachedWallpaper = nil;
        return nil;
    }
    if (self.cachedWallpaper == nil) {
        self.cachedWallpaper = [UIImage imageWithContentsOfFile:self.wallpaperURL.path];
    }
    return self.cachedWallpaper;
}

- (NSString*)wallpaperDisplayName {
    return self.hasCustomWallpaper ? @"Immagine personalizzata" : @"Mosaic predefinito";
}

- (nullable NSData*)normalizedJPEGForImage:(UIImage*)image error:(NSError**)error {
    CGImageRef cgImage = image.CGImage;
    CGFloat width = cgImage != NULL ? (CGFloat)CGImageGetWidth(cgImage) : image.size.width;
    CGFloat height = cgImage != NULL ? (CGFloat)CGImageGetHeight(cgImage) : image.size.height;
    if (width <= 0.0 || height <= 0.0 || !std::isfinite(width) || !std::isfinite(height)) {
        if (error != NULL) *error = MOSAICAppearanceError(
            3, @"L'immagine selezionata non ha dimensioni valide.");
        return nil;
    }

    CGFloat scale = MIN(1.0, kMaximumWallpaperDimension / MAX(width, height));
    CGSize outputSize = CGSizeMake(MAX(1.0, std::floor(width * scale)),
                                   MAX(1.0, std::floor(height * scale)));
    UIGraphicsImageRendererFormat* format = [UIGraphicsImageRendererFormat defaultFormat];
    format.scale = 1.0;
    format.opaque = YES;
    UIGraphicsImageRenderer* renderer = [[UIGraphicsImageRenderer alloc]
        initWithSize:outputSize format:format];
    UIImage* normalized = [renderer imageWithActions:^(UIGraphicsImageRendererContext* context) {
        [UIColor.blackColor setFill];
        [context fillRect:CGRectMake(0.0, 0.0, outputSize.width, outputSize.height)];
        [image drawInRect:CGRectMake(0.0, 0.0, outputSize.width, outputSize.height)];
    }];
    NSData* jpeg = UIImageJPEGRepresentation(normalized, 0.92);
    if (jpeg.length == 0 && error != NULL) {
        *error = MOSAICAppearanceError(4, @"Mosaic non è riuscito a normalizzare lo sfondo.");
    }
    return jpeg;
}

- (BOOL)installWallpaperFromURL:(NSURL*)sourceURL error:(NSError**)error {
    if (sourceURL == nil || !sourceURL.isFileURL) {
        if (error != NULL) *error = MOSAICAppearanceError(
            1, @"Seleziona un file immagine locale valido.");
        return NO;
    }

    BOOL scoped = [sourceURL startAccessingSecurityScopedResource];
    NSFileCoordinator* coordinator = [[NSFileCoordinator alloc] initWithFilePresenter:nil];
    __block NSData* importedData = nil;
    __block NSError* readError = nil;
    NSError* coordinationError = nil;
    [coordinator coordinateReadingItemAtURL:sourceURL
                                    options:NSFileCoordinatorReadingWithoutChanges
                                      error:&coordinationError
                                 byAccessor:^(NSURL* coordinatedURL) {
        importedData = [NSData dataWithContentsOfURL:coordinatedURL
                                             options:NSDataReadingMappedIfSafe
                                               error:&readError];
    }];
    if (scoped) [sourceURL stopAccessingSecurityScopedResource];

    if (importedData.length == 0) {
        if (error != NULL) {
            *error = readError ?: coordinationError ?:
                MOSAICAppearanceError(2, @"Impossibile leggere lo sfondo selezionato.");
        }
        return NO;
    }
    if (importedData.length > kMaximumImportedWallpaperBytes) {
        if (error != NULL) *error = MOSAICAppearanceError(5, @"Lo sfondo selezionato è troppo grande.");
        return NO;
    }

    UIImage* image = [UIImage imageWithData:importedData];
    if (image == nil) {
        if (error != NULL) *error = MOSAICAppearanceError(
            6, @"Il file selezionato non contiene un'immagine supportata.");
        return NO;
    }

    NSData* normalized = [self normalizedJPEGForImage:image error:error];
    if (normalized == nil) return NO;
    NSError* writeError = nil;
    if (![normalized writeToURL:self.wallpaperURL options:NSDataWritingAtomic error:&writeError]) {
        if (error != NULL) {
            *error = writeError ?: MOSAICAppearanceError(7, @"Impossibile salvare lo sfondo.");
        }
        return NO;
    }

    self.cachedWallpaper = [UIImage imageWithData:normalized];
    [self notifyChanged];
    return YES;
}

- (BOOL)clearWallpaper:(NSError**)error {
    if (!self.hasCustomWallpaper) return YES;
    NSError* removeError = nil;
    if (![NSFileManager.defaultManager removeItemAtURL:self.wallpaperURL error:&removeError]) {
        if (error != NULL) *error = removeError;
        return NO;
    }
    self.cachedWallpaper = nil;
    [self notifyChanged];
    return YES;
}

@end

@interface MOSAICWallpaperView ()
@property(nonatomic, strong) UIImageView* imageView;
@property(nonatomic, strong) UIVisualEffectView* blurView;
@property(nonatomic, strong) UIView* dimView;
@end

@implementation MOSAICWallpaperView

- (instancetype)initWithFrame:(CGRect)frame {
    self = [super initWithFrame:frame];
    if (!self) return nil;
    self.userInteractionEnabled = NO;
    self.clipsToBounds = YES;

    self.imageView = [[UIImageView alloc] initWithFrame:CGRectZero];
    self.imageView.translatesAutoresizingMaskIntoConstraints = NO;
    self.imageView.contentMode = UIViewContentModeScaleAspectFill;
    self.imageView.clipsToBounds = YES;
    [self addSubview:self.imageView];

    self.blurView = [[UIVisualEffectView alloc]
        initWithEffect:[UIBlurEffect effectWithStyle:UIBlurEffectStyleSystemThinMaterialDark]];
    self.blurView.translatesAutoresizingMaskIntoConstraints = NO;
    self.blurView.userInteractionEnabled = NO;
    [self addSubview:self.blurView];

    self.dimView = [[UIView alloc] initWithFrame:CGRectZero];
    self.dimView.translatesAutoresizingMaskIntoConstraints = NO;
    self.dimView.backgroundColor = UIColor.blackColor;
    self.dimView.userInteractionEnabled = NO;
    [self addSubview:self.dimView];

    for (UIView* child in @[ self.imageView, self.blurView, self.dimView ]) {
        [NSLayoutConstraint activateConstraints:@[
            [child.topAnchor constraintEqualToAnchor:self.topAnchor],
            [child.bottomAnchor constraintEqualToAnchor:self.bottomAnchor],
            [child.leadingAnchor constraintEqualToAnchor:self.leadingAnchor],
            [child.trailingAnchor constraintEqualToAnchor:self.trailingAnchor],
        ]];
    }

    [NSNotificationCenter.defaultCenter addObserver:self
                                           selector:@selector(appearanceDidChange:)
                                               name:MOSAICDesktopAppearanceDidChangeNotification
                                             object:nil];
    [self refreshAppearance];
    return self;
}

- (void)dealloc {
    [NSNotificationCenter.defaultCenter removeObserver:self];
}

- (void)appearanceDidChange:(NSNotification*)notification {
    (void)notification;
    [self refreshAppearance];
}

- (void)refreshAppearance {
    MOSAICDesktopAppearance* appearance = MOSAICDesktopAppearance.sharedAppearance;
    UIImage* wallpaper = appearance.wallpaperImage;
    self.backgroundColor = UIColor.blackColor;
    self.imageView.image = wallpaper;
    self.imageView.hidden = wallpaper == nil;
    self.blurView.hidden = wallpaper == nil || !appearance.wallpaperBlurEnabled;
    self.dimView.alpha = wallpaper == nil ? 0.0 : appearance.wallpaperDimAmount;
}

@end

NS_ASSUME_NONNULL_END
