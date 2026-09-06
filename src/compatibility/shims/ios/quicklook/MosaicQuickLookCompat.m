/*
 * Mosaic — MQL desktop compatibility provider
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 */

#import <Foundation/Foundation.h>

// QuickLookUI.framework is macOS-only. Xcode uses its seamless-opening types
// as an optional transition layer around editors/previews. Preserve the typed
// object surface while making desktop window animations inert on iPad.
@interface QLSeamlessOpener : NSObject { id _delegate; id _closerDelegate; NSURL* _applicationURL; }
+ (instancetype)seamlessOpenerWithDelegate:(id)delegate;
- (id)delegate; - (void)setDelegate:(id)delegate;
- (id)closerDelegate; - (void)setCloserDelegate:(id)delegate;
- (NSURL*)applicationURL; - (void)setApplicationURL:(NSURL*)URL;
- (void)openItems:(NSArray*)items; - (void)openItems:(NSArray*)items withOptions:(NSDictionary*)options;
- (int)openItemsSynchronously:(NSArray*)items;
@end
@implementation QLSeamlessOpener
+ (instancetype)seamlessOpenerWithDelegate:(id)delegate { QLSeamlessOpener* o=[[self alloc] init]; o.delegate=delegate; return o; }
- (id)delegate { return _delegate; } - (void)setDelegate:(id)v { _delegate=v; }
- (id)closerDelegate { return _closerDelegate; } - (void)setCloserDelegate:(id)v { _closerDelegate=v; }
- (NSURL*)applicationURL { return _applicationURL; } - (void)setApplicationURL:(NSURL*)v { _applicationURL=[v copy]; }
- (void)openItems:(NSArray*)items { (void)items; }
- (void)openItems:(NSArray*)items withOptions:(NSDictionary*)options { (void)items; (void)options; }
- (int)openItemsSynchronously:(NSArray*)items { (void)items; return 0; }
@end

@interface QLSeamlessDocumentOpener : NSObject { NSURL* _URL; double _loadingProgress; BOOL _opening; }
+ (instancetype)seamlessDocumentOpenerForURL:(NSURL*)URL;
+ (instancetype)existingSeamlessDocumentOpenerForURL:(NSURL*)URL;
+ (BOOL)isSeamlesslyOpeningDocuments;
- (instancetype)initWithURL:(NSURL*)URL; - (NSURL*)URL;
- (void)beginDocumentLoading; - (void)endDocumentLoading;
- (void)beginDocumentOpening; - (void)endDocumentOpening;
- (BOOL)isOpening; - (double)loadingProgress; - (void)setLoadingProgress:(double)value;
@end
@implementation QLSeamlessDocumentOpener
+ (instancetype)seamlessDocumentOpenerForURL:(NSURL*)URL { return [[self alloc] initWithURL:URL]; }
+ (instancetype)existingSeamlessDocumentOpenerForURL:(NSURL*)URL { (void)URL; return nil; }
+ (BOOL)isSeamlesslyOpeningDocuments { return NO; }
- (instancetype)initWithURL:(NSURL*)URL { if ((self=[super init])) _URL=[URL copy]; return self; }
- (NSURL*)URL { return _URL; }
- (void)beginDocumentLoading {} - (void)endDocumentLoading {}
- (void)beginDocumentOpening { _opening=YES; } - (void)endDocumentOpening { _opening=NO; }
- (BOOL)isOpening { return _opening; }
- (double)loadingProgress { return _loadingProgress; } - (void)setLoadingProgress:(double)v { _loadingProgress=v; }
@end

@interface QLSeamlessDocumentCloser : NSObject { id _displayState; }
+ (instancetype)seamlessDocumentCloserForURL:(NSURL*)URL;
+ (instancetype)seamlessDocumentCloserForWindow:(id)window;
+ (instancetype)existingSeamlessDocumentCloserForWindow:(id)window;
- (id)displayState; - (void)setDisplayState:(id)state; - (BOOL)isAnimating;
@end
@implementation QLSeamlessDocumentCloser
+ (instancetype)seamlessDocumentCloserForURL:(NSURL*)URL { (void)URL; return [[self alloc] init]; }
+ (instancetype)seamlessDocumentCloserForWindow:(id)window { (void)window; return [[self alloc] init]; }
+ (instancetype)existingSeamlessDocumentCloserForWindow:(id)window { (void)window; return nil; }
- (id)displayState { return _displayState; } - (void)setDisplayState:(id)v { _displayState=v; }
- (BOOL)isAnimating { return NO; }
@end
