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
    [self.collectionView registerClass:UICollectionViewListCell.class
            forCellWithReuseIdentifier:@"SidebarCell"];
    self.collectionView.backgroundColor = UIColor.clearColor;

    self.categories = @[
        @{ @"title" : @"Generale", @"icon" : @"gearshape",
           @"cat" : @(MOSAICSettingsCategoryInteraction) },
        @{ @"title" : @"Aspetto", @"icon" : @"paintbrush",
           @"cat" : @(MOSAICSettingsCategoryAppearance) },
        @{ @"title" : @"Libreria", @"icon" : @"square.grid.2x2",
           @"cat" : @(MOSAICSettingsCategoryLibrary) },
        @{ @"title" : @"Esecuzione", @"icon" : @"cpu",
           @"cat" : @(MOSAICSettingsCategoryExecution) },
        @{ @"title" : @"Compatibilità", @"icon" : @"checkmark.shield",
           @"cat" : @(MOSAICSettingsCategoryCompatibility) },
        @{ @"title" : @"Archiviazione", @"icon" : @"internaldrive",
           @"cat" : @(MOSAICSettingsCategoryStorage) },
        @{ @"title" : @"Log", @"icon" : @"doc.text",
           @"cat" : @(MOSAICSettingsCategoryLogs) },
        @{ @"title" : @"Sviluppatore", @"icon" : @"hammer",
           @"cat" : @(MOSAICSettingsCategoryInfo) },
    ];
}

#pragma mark - Icon tiles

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
    content.image = [UIImage systemImageNamed:item[@"icon"]];
    content.imageProperties.tintColor = UIColor.secondaryLabelColor;
    content.imageProperties.reservedLayoutSize = CGSizeMake(24, 24);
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
