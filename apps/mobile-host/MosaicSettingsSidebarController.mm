#import "MosaicSettingsSidebarController.h"

#import "MosaicSettingsController.h"

NS_ASSUME_NONNULL_BEGIN

@interface MosaicSettingsSidebarController ()
@property(nonatomic, strong) NSArray<NSDictionary*>* categories;
@property(nonatomic, strong) NSMutableDictionary<NSNumber*, MosaicSettingsController*>* cachedDetails;
@end

@implementation MosaicSettingsSidebarController

- (instancetype)init {
    UICollectionLayoutListConfiguration* listConfig =
        [[UICollectionLayoutListConfiguration alloc]
            initWithAppearance:UICollectionLayoutListAppearanceSidebar];
    listConfig.showsSeparators = NO;
    listConfig.headerMode = UICollectionLayoutListHeaderModeNone;
    UICollectionViewCompositionalLayout* layout =
        [UICollectionViewCompositionalLayout layoutWithListConfiguration:listConfig];
    self = [super initWithCollectionViewLayout:layout];
    if (self) {
        _cachedDetails = [NSMutableDictionary dictionary];
    }
    return self;
}

- (void)viewDidLoad {
    [super viewDidLoad];
    self.title = @"Impostazioni";
    self.navigationItem.rightBarButtonItem =
        [[UIBarButtonItem alloc] initWithBarButtonSystemItem:UIBarButtonSystemItemDone
                                                      target:self
                                                      action:@selector(dismissSettings)];
    [self.collectionView registerClass:UICollectionViewListCell.class
            forCellWithReuseIdentifier:@"SidebarCell"];
    self.collectionView.backgroundColor = UIColor.clearColor;

    self.categories = @[
        @{ @"title" : @"Interazione", @"icon" : @"hand.tap",
           @"color" : UIColor.systemBlueColor,
           @"cat" : @(MOSAICSettingsCategoryInteraction) },
        @{ @"title" : @"Esecuzione", @"icon" : @"cpu",
           @"color" : UIColor.systemPurpleColor,
           @"cat" : @(MOSAICSettingsCategoryExecution) },
        @{ @"title" : @"Certificato di firma", @"icon" : @"signature",
           @"color" : UIColor.systemOrangeColor,
           @"cat" : @(MOSAICSettingsCategoryCertificate) },
        @{ @"title" : @"Informazioni", @"icon" : @"info.circle",
           @"color" : UIColor.systemGrayColor,
           @"cat" : @(MOSAICSettingsCategoryInfo) },
        @{ @"title" : @"Libreria", @"icon" : @"square.grid.2x2",
           @"color" : UIColor.systemGreenColor,
           @"cat" : @(MOSAICSettingsCategoryLibrary) },
        @{ @"title" : @"Log e crash", @"icon" : @"doc.text",
           @"color" : UIColor.systemRedColor,
           @"cat" : @(MOSAICSettingsCategoryLogs) },
        @{ @"title" : @"Crediti", @"icon" : @"heart",
           @"color" : UIColor.systemPinkColor,
           @"cat" : @(MOSAICSettingsCategoryCredits) },
    ];
}

#pragma mark - Icon tiles

/// Renders an SF Symbol on a rounded, tinted tile — the iOS 18+ Settings look.
- (UIImage*)iconTileForSymbol:(NSString*)symbolName color:(UIColor*)color {
    CGFloat size = 30;
    UIGraphicsImageRenderer* renderer =
        [[UIGraphicsImageRenderer alloc] initWithSize:CGSizeMake(size, size)];
    return [renderer imageWithActions:^(UIGraphicsImageRendererContext* context) {
        (void)context;
        UIBezierPath* path = [UIBezierPath bezierPathWithRoundedRect:CGRectMake(0, 0, size, size)
                                                        cornerRadius:7];
        [color setFill];
        [path fill];
        UIImage* symbol = [UIImage systemImageNamed:symbolName];
        symbol = [symbol imageWithConfiguration:
            [UIImageSymbolConfiguration configurationWithPointSize:16
                                                            weight:UIImageSymbolWeightMedium]];
        symbol = [symbol imageWithTintColor:UIColor.whiteColor
                              renderingMode:UIImageRenderingModeAlwaysOriginal];
        CGFloat x = (size - symbol.size.width) / 2;
        CGFloat y = (size - symbol.size.height) / 2;
        [symbol drawInRect:CGRectMake(x, y, symbol.size.width, symbol.size.height)];
    }];
}

#pragma mark - Collection view

- (NSInteger)numberOfSectionsInCollectionView:(UICollectionView*)collectionView {
    (void)collectionView;
    return 1;
}

- (NSInteger)collectionView:(UICollectionView*)collectionView
     numberOfItemsInSection:(NSInteger)section {
    (void)collectionView;
    (void)section;
    return (NSInteger)self.categories.count;
}

- (UICollectionViewCell*)collectionView:(UICollectionView*)collectionView
                 cellForItemAtIndexPath:(NSIndexPath*)indexPath {
    UICollectionViewListCell* cell = (UICollectionViewListCell*)[collectionView
        dequeueReusableCellWithReuseIdentifier:@"SidebarCell" forIndexPath:indexPath];
    NSDictionary* item = self.categories[indexPath.item];
    UIListContentConfiguration* content =
        [UIListContentConfiguration sidebarCellConfiguration];
    content.text = item[@"title"];
    content.textProperties.font = [UIFont preferredFontForTextStyle:UIFontTextStyleBody];
    content.image = [self iconTileForSymbol:item[@"icon"] color:item[@"color"]];
    content.imageProperties.reservedLayoutSize = CGSizeMake(30, 30);
    cell.contentConfiguration = content;
    cell.accessories = @[];
    return cell;
}

- (void)collectionView:(UICollectionView*)collectionView
    didSelectItemAtIndexPath:(NSIndexPath*)indexPath {
    (void)collectionView;
    NSDictionary* item = self.categories[indexPath.item];
    MOSAICSettingsCategory category = (MOSAICSettingsCategory)[item[@"cat"] integerValue];
    NSNumber* key = @(category);
    MosaicSettingsController* detail = self.cachedDetails[key];
    if (!detail) {
        detail = [[MosaicSettingsController alloc] initWithCategory:category];
        self.cachedDetails[key] = detail;
    }
    UINavigationController* nav = [[UINavigationController alloc] initWithRootViewController:detail];
    [self showDetailViewController:nav sender:self];
}

#pragma mark - Actions

- (void)dismissSettings {
    [self.splitViewController dismissViewControllerAnimated:YES completion:nil];
}

@end

NS_ASSUME_NONNULL_END
