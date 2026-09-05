/*
 * Mosaic — reusable presentation-theme contract implementation.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#import "MosaicPresentationTheme.h"

NS_ASSUME_NONNULL_BEGIN

@implementation MosaicPresentationThemeDescriptor
- (instancetype)initWithIdentifier:(NSString*)identifier
                       displayName:(NSString*)displayName
                           summary:(NSString*)summary
                        symbolName:(NSString*)symbolName
                         sortOrder:(NSInteger)sortOrder {
    self = [super init];
    if (!self) return nil;
    _identifier = [identifier copy];
    _displayName = [displayName copy];
    _summary = [summary copy];
    _symbolName = [symbolName copy];
    _sortOrder = sortOrder;
    return self;
}
@end
BOOL MosaicPresentationThemeIdentifierIsValid(NSString* identifier) {
    if (identifier.length == 0 || identifier.length > 64) return NO;
    NSCharacterSet* allowed = [NSCharacterSet
        characterSetWithCharactersInString:@"abcdefghijklmnopqrstuvwxyz0123456789.-_"];
    NSString* normalized = identifier.lowercaseString;
    if (![normalized isEqualToString:identifier]) return NO;
    return [identifier rangeOfCharacterFromSet:allowed.invertedSet].location == NSNotFound;
}

NS_ASSUME_NONNULL_END
