/*
 * Mosaic — native Files interaction refinements.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: application artwork, clickable path history, creation/move context
 *         actions and shaped previews for the Mosaic Files system application.
 * Changelog:
 * - 2026-08-29: initial implementation.
 */
#import "MosaicSystemFilesController.h"

#import <objc/runtime.h>

#import "MosaicLibrary.h"
#import "MosaicVFSDestinationPickerController.h"
#import "MosaicVirtualFileSystem.h"
#import "MosaicLocalization.h"

NS_ASSUME_NONNULL_BEGIN

static const void* kMosaicFilesContextIndexPathKey = &kMosaicFilesContextIndexPathKey;
static const void* kMosaicFilesPathButtonKey = &kMosaicFilesPathButtonKey;

@interface MosaicSystemFilesController (EnhancementPrivate)
@property(nonatomic, strong) MosaicVirtualFileSystem* fileSystem;
@property(nonatomic, strong) UICollectionView* collectionView;
@property(nonatomic, strong) UIVisualEffectView* toolbar;
@property(nonatomic, strong) UILabel* pathLabel;
@property(nonatomic, strong) UIButton* actionButton;
@property(nonatomic, copy) NSArray<MosaicVFSNode*>* filteredNodes;
@property(nonatomic, strong) NSMutableArray<NSString*>* backHistory;
@property(nonatomic, strong) NSMutableArray<NSString*>* forwardHistory;
- (void)reloadDirectory;
- (void)updateDirectoryActionMenu;
- (void)previewNode:(MosaicVFSNode*)node;
- (void)promptRenameNode:(MosaicVFSNode*)node;
- (void)confirmRemoveNode:(MosaicVFSNode*)node;
- (void)presentError:(NSError*)error;
- (NSString*)detailForNode:(MosaicVFSNode*)node;
- (NSString*)mosaic_displayPathForCanonicalPath:(NSString*)path;
@end

@implementation MosaicSystemFilesController (Enhancements)

+ (void)load {
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{
        Class cls = MosaicSystemFilesController.class;
        NSArray<NSArray<NSString*>*>* selectorPairs = @[
            @[ NSStringFromSelector(@selector(viewDidLoad)), NSStringFromSelector(@selector(mosaic_files_viewDidLoad)) ],
            @[ NSStringFromSelector(@selector(reloadDirectory)), NSStringFromSelector(@selector(mosaic_files_reloadDirectory)) ],
            @[ NSStringFromSelector(@selector(updateDirectoryActionMenu)), NSStringFromSelector(@selector(mosaic_files_updateDirectoryActionMenu)) ],
            @[ NSStringFromSelector(@selector(collectionView:cellForItemAtIndexPath:)),
               NSStringFromSelector(@selector(mosaic_files_collectionView:cellForItemAtIndexPath:)) ],
            @[ NSStringFromSelector(@selector(collectionView:contextMenuConfigurationForItemAtIndexPath:point:)),
               NSStringFromSelector(@selector(mosaic_files_collectionView:contextMenuConfigurationForItemAtIndexPath:point:)) ],
        ];
        for (NSArray<NSString*>* pair in selectorPairs) {
            Method original = class_getInstanceMethod(cls, NSSelectorFromString(pair[0]));
            Method replacement = class_getInstanceMethod(cls, NSSelectorFromString(pair[1]));
            if (original != NULL && replacement != NULL) method_exchangeImplementations(original, replacement);
        }
    });
}

#pragma mark - Installation

- (void)mosaic_files_viewDidLoad {
    [self mosaic_files_viewDidLoad];

    UIButton* pathButton = [UIButton buttonWithType:UIButtonTypeSystem];
    pathButton.translatesAutoresizingMaskIntoConstraints = NO;
    UIButtonConfiguration* configuration = [UIButtonConfiguration plainButtonConfiguration];
    configuration.baseForegroundColor = UIColor.secondaryLabelColor;
    configuration.contentInsets = NSDirectionalEdgeInsetsMake(0, 6, 0, 6);
    configuration.titleLineBreakMode = NSLineBreakByTruncatingMiddle;
    pathButton.configuration = configuration;
    pathButton.contentHorizontalAlignment = UIControlContentHorizontalAlignmentLeading;
    pathButton.showsMenuAsPrimaryAction = YES;
    pathButton.accessibilityLabel = MOSAICL(@"files.browser.path_and_history");
    [self.toolbar.contentView addSubview:pathButton];
    [NSLayoutConstraint activateConstraints:@[
        [pathButton.leadingAnchor constraintEqualToAnchor:self.pathLabel.leadingAnchor],
        [pathButton.trailingAnchor constraintEqualToAnchor:self.pathLabel.trailingAnchor],
        [pathButton.topAnchor constraintEqualToAnchor:self.pathLabel.topAnchor constant:-7.0],
        [pathButton.bottomAnchor constraintEqualToAnchor:self.pathLabel.bottomAnchor constant:7.0],
    ]];
    self.pathLabel.hidden = YES;
    objc_setAssociatedObject(self, kMosaicFilesPathButtonKey, pathButton, OBJC_ASSOCIATION_RETAIN_NONATOMIC);

    [self.collectionView addInteraction:[[UIContextMenuInteraction alloc] initWithDelegate:(id<UIContextMenuInteractionDelegate>)self]];
    [self mosaic_refreshPathHistoryButton];
}

- (void)mosaic_files_reloadDirectory {
    [self mosaic_files_reloadDirectory];
    [self mosaic_refreshPathHistoryButton];
}

#pragma mark - Path history

- (UIButton*)mosaic_pathHistoryButton {
    return objc_getAssociatedObject(self, kMosaicFilesPathButtonKey);
}

- (void)mosaic_refreshPathHistoryButton {
    UIButton* button = [self mosaic_pathHistoryButton];
    if (button == nil) return;
    UIButtonConfiguration* configuration = button.configuration ?: [UIButtonConfiguration plainButtonConfiguration];
    configuration.title = [self mosaic_displayPathForCanonicalPath:self.currentVirtualPath ?: @"/"];
    button.configuration = configuration;

    NSMutableArray<UIMenuElement*>* items = [NSMutableArray array];
    NSArray<NSString*>* back = [[self.backHistory reverseObjectEnumerator] allObjects];
    for (NSString* path in back) {
        [items addObject:[self mosaic_historyActionForPath:path]];
    }
    UIAction* current = [UIAction actionWithTitle:[self mosaic_displayPathForCanonicalPath:self.currentVirtualPath ?: @"/"]
                                            image:[UIImage systemImageNamed:@"location.fill"]
                                       identifier:nil
                                          handler:^(__kindof UIAction* action) { (void)action; }];
    current.attributes = UIMenuElementAttributesDisabled;
    [items addObject:current];
    for (NSString* path in [self.forwardHistory reverseObjectEnumerator]) {
        [items addObject:[self mosaic_historyActionForPath:path]];
    }
    button.menu = [UIMenu menuWithTitle:MOSAICL(@"files.browser.path_history") children:items];
}

- (UIAction*)mosaic_historyActionForPath:(NSString*)path {
    __weak __typeof__(self) weakSelf = self;
    return [UIAction actionWithTitle:[self mosaic_displayPathForCanonicalPath:path]
                               image:[UIImage systemImageNamed:@"clock.arrow.circlepath"]
                          identifier:nil
                             handler:^(__kindof UIAction* action) {
        (void)action;
        [weakSelf openVirtualPath:path];
    }];
}

#pragma mark - Application artwork

- (nullable MOSAICLibraryEntry*)mosaic_libraryEntryForNode:(MosaicVFSNode*)node {
    if (node.locationKind != MosaicVFSLocationKindApplications || !node.isPackage || node.backingURL == nil) return nil;
    NSString* candidate = node.backingURL.URLByStandardizingPath.path;
    for (MOSAICLibraryEntry* entry in MOSAICLibraryManager.sharedManager.apps) {
        NSURL* bundleURL = entry.bundleURL ?: [MOSAICLibraryManager.sharedManager bundleURLForEntry:entry];
        if ([bundleURL.URLByStandardizingPath.path isEqualToString:candidate]) return entry;
    }
    return nil;
}

- (UICollectionViewCell*)mosaic_files_collectionView:(UICollectionView*)collectionView
                          cellForItemAtIndexPath:(NSIndexPath*)indexPath {
    UICollectionViewCell* cell = [self mosaic_files_collectionView:collectionView cellForItemAtIndexPath:indexPath];
    if (indexPath.item >= (NSInteger)self.filteredNodes.count) return cell;
    MosaicVFSNode* node = self.filteredNodes[(NSUInteger)indexPath.item];
    MOSAICLibraryEntry* entry = [self mosaic_libraryEntryForNode:node];
    if (entry == nil) return cell;

    UIImage* icon = [MOSAICLibraryManager.sharedManager iconForEntry:entry];
    UIImageView* iconView = nil;
    @try {
        id value = [cell valueForKey:@"iconView"];
        if ([value isKindOfClass:UIImageView.class]) iconView = value;
    } @catch (__unused NSException* exception) {
    }

    if (iconView != nil) {
        iconView.image = icon;
        iconView.tintColor = nil;
        iconView.contentMode = UIViewContentModeScaleAspectFill;
        iconView.clipsToBounds = YES;
        iconView.layer.cornerRadius = 12.0;
        iconView.layer.cornerCurve = kCACornerCurveContinuous;
        return cell;
    }

    if ([cell isKindOfClass:UICollectionViewListCell.class]) {
        UIListContentConfiguration* content = [UIListContentConfiguration subtitleCellConfiguration];
        content.text = node.name;
        content.secondaryText = [self detailForNode:node];
        content.image = icon;
        content.imageProperties.cornerRadius = 8.0;
        cell.contentConfiguration = content;
    }
    return cell;
}

#pragma mark - Creation menus

- (void)mosaic_files_updateDirectoryActionMenu {
    [self mosaic_files_updateDirectoryActionMenu];
    if (![self.fileSystem isWritableVirtualPath:self.currentVirtualPath]) return;

    __weak __typeof__(self) weakSelf = self;
    UIAction* file = [UIAction actionWithTitle:MOSAICL(@"files.browser.new_file")
                                         image:[UIImage systemImageNamed:@"doc.badge.plus"]
                                    identifier:nil
                                       handler:^(__kindof UIAction* action) {
        (void)action;
        [weakSelf mosaic_promptCreateFileInDirectory:weakSelf.currentVirtualPath];
    }];
    NSMutableArray<UIMenuElement*>* children = [self.actionButton.menu.children mutableCopy] ?: [NSMutableArray array];
    [children addObject:file];
    self.actionButton.menu = [UIMenu menuWithTitle:self.currentVirtualPath children:children];
}

- (void)mosaic_promptCreateFileInDirectory:(NSString*)directory {
    if (![self.fileSystem isWritableVirtualPath:directory]) return;
    UIAlertController* alert = [UIAlertController alertControllerWithTitle:MOSAICL(@"files.browser.new_file")
                                                                    message:directory
                                                             preferredStyle:UIAlertControllerStyleAlert];
    [alert addTextFieldWithConfigurationHandler:^(UITextField* field) {
        field.placeholder = MOSAICL(@"common.name");
        field.autocorrectionType = UITextAutocorrectionTypeNo;
    }];
    [alert addTextFieldWithConfigurationHandler:^(UITextField* field) {
        field.placeholder = MOSAICL(@"files.browser.extension_e_g_txt_json_md");
        field.autocapitalizationType = UITextAutocapitalizationTypeNone;
        field.autocorrectionType = UITextAutocorrectionTypeNo;
    }];
    __weak __typeof__(self) weakSelf = self;
    [alert addAction:[UIAlertAction actionWithTitle:MOSAICL(@"common.cancel") style:UIAlertActionStyleCancel handler:nil]];
    [alert addAction:[UIAlertAction actionWithTitle:MOSAICL(@"files.browser.create") style:UIAlertActionStyleDefault handler:^(UIAlertAction* action) {
        (void)action;
        NSString* name = [alert.textFields[0].text stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet] ?: @"";
        NSString* ext = [alert.textFields[1].text stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet] ?: @"";
        while ([ext hasPrefix:@"."]) ext = [ext substringFromIndex:1];
        NSString* filename = ext.length > 0 ? [name stringByAppendingPathExtension:ext] : name;
        NSError* error = nil;
        if (![weakSelf.fileSystem createEmptyFileNamed:filename inVirtualDirectory:directory error:&error]) {
            [weakSelf presentError:error];
        }
    }]];
    [self presentViewController:alert animated:YES completion:nil];
}

- (void)mosaic_promptCreateFolderInDirectory:(NSString*)directory {
    if (![self.fileSystem isWritableVirtualPath:directory]) return;
    UIAlertController* alert = [UIAlertController alertControllerWithTitle:MOSAICL(@"files.browser.new_folder")
                                                                    message:directory
                                                             preferredStyle:UIAlertControllerStyleAlert];
    [alert addTextFieldWithConfigurationHandler:^(UITextField* field) {
        field.placeholder = MOSAICL(@"common.name");
        field.autocorrectionType = UITextAutocorrectionTypeNo;
    }];
    __weak __typeof__(self) weakSelf = self;
    [alert addAction:[UIAlertAction actionWithTitle:MOSAICL(@"common.cancel") style:UIAlertActionStyleCancel handler:nil]];
    [alert addAction:[UIAlertAction actionWithTitle:MOSAICL(@"files.browser.create") style:UIAlertActionStyleDefault handler:^(UIAlertAction* action) {
        (void)action;
        NSError* error = nil;
        if (![weakSelf.fileSystem createDirectoryNamed:alert.textFields.firstObject.text ?: @""
                                    inVirtualDirectory:directory error:&error]) {
            [weakSelf presentError:error];
        }
    }]];
    [self presentViewController:alert animated:YES completion:nil];
}

#pragma mark - Item context menus

- (UIContextMenuConfiguration*)mosaic_files_collectionView:(UICollectionView*)collectionView
    contextMenuConfigurationForItemAtIndexPath:(NSIndexPath*)indexPath
                                         point:(CGPoint)point {
    (void)point;
    if (indexPath.item >= (NSInteger)self.filteredNodes.count) return nil;
    MosaicVFSNode* node = self.filteredNodes[(NSUInteger)indexPath.item];
    __weak __typeof__(self) weakSelf = self;

    UIContextMenuConfiguration* configuration =
        [UIContextMenuConfiguration configurationWithIdentifier:node.virtualPath
                                                 previewProvider:nil
                                                  actionProvider:^UIMenu* _Nullable(NSArray<UIMenuElement*>* suggested) {
        (void)suggested;
        NSMutableArray<UIMenuElement*>* actions = [NSMutableArray array];
        if (node.isDirectory) {
            [actions addObject:[UIAction actionWithTitle:MOSAICL(@"common.open")
                                                   image:[UIImage systemImageNamed:@"folder"]
                                              identifier:nil
                                                 handler:^(__kindof UIAction* action) {
                (void)action;
                [weakSelf openVirtualPath:node.virtualPath];
            }]];
            if ([weakSelf.fileSystem isWritableVirtualPath:node.virtualPath]) {
                UIMenu* create = [UIMenu menuWithTitle:MOSAICL(@"files.browser.create_here")
                                                 image:[UIImage systemImageNamed:@"plus"]
                                            identifier:nil
                                               options:0
                                              children:@[
                    [UIAction actionWithTitle:MOSAICL(@"files.browser.new_file") image:[UIImage systemImageNamed:@"doc.badge.plus"]
                                   identifier:nil handler:^(__kindof UIAction* action) {
                        (void)action;
                        [weakSelf mosaic_promptCreateFileInDirectory:node.virtualPath];
                    }],
                    [UIAction actionWithTitle:MOSAICL(@"files.browser.new_folder") image:[UIImage systemImageNamed:@"folder.badge.plus"]
                                   identifier:nil handler:^(__kindof UIAction* action) {
                        (void)action;
                        [weakSelf mosaic_promptCreateFolderInDirectory:node.virtualPath];
                    }]
                ]];
                [actions addObject:create];
            }
        } else {
            [actions addObject:[UIAction actionWithTitle:MOSAICL(@"files.browser.preview")
                                                   image:[UIImage systemImageNamed:@"eye"]
                                              identifier:nil
                                                 handler:^(__kindof UIAction* action) {
                (void)action;
                [weakSelf previewNode:node];
            }]];
        }

        if (!node.isReadOnly && [weakSelf.fileSystem isWritableVirtualPath:node.virtualPath]) {
            [actions addObject:[UIAction actionWithTitle:MOSAICL(@"files.browser.move")
                                                   image:[UIImage systemImageNamed:@"folder.badge.arrow.forward"]
                                              identifier:nil
                                                 handler:^(__kindof UIAction* action) {
                (void)action;
                [weakSelf mosaic_presentMovePickerForNode:node];
            }]];
            [actions addObject:[UIAction actionWithTitle:MOSAICL(@"files.browser.rename")
                                                   image:[UIImage systemImageNamed:@"pencil"]
                                              identifier:nil
                                                 handler:^(__kindof UIAction* action) {
                (void)action;
                [weakSelf promptRenameNode:node];
            }]];
            UIAction* remove = [UIAction actionWithTitle:MOSAICL(@"common.delete")
                                                   image:[UIImage systemImageNamed:@"trash"]
                                              identifier:nil
                                                 handler:^(__kindof UIAction* action) {
                (void)action;
                [weakSelf confirmRemoveNode:node];
            }];
            remove.attributes = UIMenuElementAttributesDestructive;
            [actions addObject:remove];
        }
        return [UIMenu menuWithTitle:@"" children:actions];
    }];
    objc_setAssociatedObject(configuration, kMosaicFilesContextIndexPathKey,
                             indexPath, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    return configuration;
}

- (void)mosaic_presentMovePickerForNode:(MosaicVFSNode*)node {
    __weak __typeof__(self) weakSelf = self;
    MosaicVFSDestinationPickerController* picker = [[MosaicVFSDestinationPickerController alloc]
        initWithFileSystem:self.fileSystem currentPath:@"/" completion:^(NSString* destinationVirtualPath) {
        NSError* error = nil;
        if (![weakSelf.fileSystem moveNodeAtVirtualPath:node.virtualPath
                                       toDirectoryPath:destinationVirtualPath
                                                 error:&error]) {
            [weakSelf presentError:error];
        }
    }];
    UINavigationController* navigation = [[UINavigationController alloc] initWithRootViewController:picker];
    navigation.modalPresentationStyle = UIModalPresentationFormSheet;
    navigation.preferredContentSize = CGSizeMake(520.0, 620.0);
    [self presentViewController:navigation animated:YES completion:nil];
}

#pragma mark - Empty-space context menu

- (UIContextMenuConfiguration* _Nullable)contextMenuInteraction:(UIContextMenuInteraction*)interaction
                       configurationForMenuAtLocation:(CGPoint)location {
    if (interaction.view != self.collectionView) return nil;
    if ([self.collectionView indexPathForItemAtPoint:location] != nil) return nil;
    if (![self.fileSystem isWritableVirtualPath:self.currentVirtualPath]) return nil;

    __weak __typeof__(self) weakSelf = self;
    return [UIContextMenuConfiguration configurationWithIdentifier:@"mosaic.files.directory"
                                                   previewProvider:nil
                                                    actionProvider:^UIMenu* _Nullable(NSArray<UIMenuElement*>* suggested) {
        (void)suggested;
        UIAction* file = [UIAction actionWithTitle:MOSAICL(@"files.browser.new_file")
                                             image:[UIImage systemImageNamed:@"doc.badge.plus"]
                                        identifier:nil
                                           handler:^(__kindof UIAction* action) {
            (void)action;
            [weakSelf mosaic_promptCreateFileInDirectory:weakSelf.currentVirtualPath];
        }];
        UIAction* folder = [UIAction actionWithTitle:MOSAICL(@"files.browser.new_folder")
                                               image:[UIImage systemImageNamed:@"folder.badge.plus"]
                                          identifier:nil
                                             handler:^(__kindof UIAction* action) {
            (void)action;
            [weakSelf mosaic_promptCreateFolderInDirectory:weakSelf.currentVirtualPath];
        }];
        return [UIMenu menuWithTitle:weakSelf.currentVirtualPath ?: @"" children:@[ file, folder ]];
    }];
}

#pragma mark - Preview silhouettes

- (nullable UIImageView*)mosaic_iconViewForCell:(UICollectionViewCell*)cell {
    @try {
        id value = [cell valueForKey:@"iconView"];
        if ([value isKindOfClass:UIImageView.class]) return value;
    } @catch (__unused NSException* exception) {
    }
    return nil;
}

- (UITargetedPreview*)collectionView:(UICollectionView*)collectionView
    previewForHighlightingContextMenuWithConfiguration:(UIContextMenuConfiguration*)configuration {
    NSIndexPath* indexPath = objc_getAssociatedObject(configuration, kMosaicFilesContextIndexPathKey);
    UICollectionViewCell* cell = indexPath != nil ? [collectionView cellForItemAtIndexPath:indexPath] : nil;
    if (cell == nil) return nil;

    UIImageView* iconView = [self mosaic_iconViewForCell:cell];
    UIView* previewView = iconView ?: cell.contentView;
    CGFloat radius = iconView != nil ? MAX(iconView.layer.cornerRadius, 10.0) : 12.0;
    UIPreviewParameters* parameters = [[UIPreviewParameters alloc] init];
    parameters.backgroundColor = UIColor.clearColor;
    parameters.visiblePath = [UIBezierPath bezierPathWithRoundedRect:previewView.bounds cornerRadius:radius];
    return [[UITargetedPreview alloc] initWithView:previewView parameters:parameters];
}

- (UITargetedPreview*)collectionView:(UICollectionView*)collectionView
    previewForDismissingContextMenuWithConfiguration:(UIContextMenuConfiguration*)configuration {
    return [self collectionView:collectionView
        previewForHighlightingContextMenuWithConfiguration:configuration];
}

- (UIDragPreviewParameters*)collectionView:(UICollectionView*)collectionView
    dragPreviewParametersForItemAtIndexPath:(NSIndexPath*)indexPath {
    UICollectionViewCell* cell = [collectionView cellForItemAtIndexPath:indexPath];
    if (cell == nil) return nil;
    UIImageView* iconView = [self mosaic_iconViewForCell:cell];
    UIView* target = iconView ?: cell.contentView;
    UIDragPreviewParameters* parameters = [[UIDragPreviewParameters alloc] init];
    parameters.backgroundColor = UIColor.clearColor;
    CGRect frame = [cell.contentView convertRect:target.bounds fromView:target];
    CGFloat radius = iconView != nil ? MAX(iconView.layer.cornerRadius, 10.0) : 12.0;
    parameters.visiblePath = [UIBezierPath bezierPathWithRoundedRect:frame cornerRadius:radius];
    return parameters;
}

@end

NS_ASSUME_NONNULL_END
