/*
 * Mosaic — command palette.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: keyboard-first search across applications and desktop actions.
 * Changelog:
 * - 2026-08-28: initial implementation.
 */
#import <UIKit/UIKit.h>

NS_ASSUME_NONNULL_BEGIN

@class MOSAICLibraryEntry;

@interface MosaicCommandPaletteAction : NSObject
@property(nonatomic, copy) NSString* identifier;
@property(nonatomic, copy) NSString* title;
@property(nonatomic, copy) NSString* subtitle;
@property(nonatomic, copy) NSString* symbolName;
@property(nonatomic, copy) void (^handler)(void);
+ (instancetype)actionWithIdentifier:(NSString*)identifier
                               title:(NSString*)title
                            subtitle:(NSString*)subtitle
                              symbol:(NSString*)symbolName
                             handler:(void (^)(void))handler;
@end

@interface MosaicCommandPaletteController : UIViewController

- (instancetype)initWithApplications:(NSArray<MOSAICLibraryEntry*>*)applications
                     applicationOpen:(void (^)(MOSAICLibraryEntry* entry))applicationOpen
                             actions:(NSArray<MosaicCommandPaletteAction*>*)actions;

@end

NS_ASSUME_NONNULL_END
