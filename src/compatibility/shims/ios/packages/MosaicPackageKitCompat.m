/*
 * Mosaic — MPK desktop compatibility provider
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 */

#import <Foundation/Foundation.h>

// PackageKit.framework is a macOS-only installer service. IDEKit links its
// package inspection/install types even when no install is requested. Keep the
// metadata/preflight surface functional while making actual installation inert.
@interface PKPackage : NSObject { NSURL* _fileURL; }
+ (instancetype)packageWithURL:(NSURL*)url;
- (instancetype)initWithURL:(NSURL*)url options:(id)options;
- (NSURL*)fileURL;
- (NSString*)packageVersion;
@end
@implementation PKPackage
+ (instancetype)packageWithURL:(NSURL*)url { return [[self alloc] initWithURL:url options:nil]; }
- (instancetype)initWithURL:(NSURL*)url options:(id)options {
    (void)options; if ((self = [super init])) _fileURL = [url copy]; return self;
}
- (NSURL*)fileURL { return _fileURL; }
- (NSString*)packageVersion { return @"0"; }
@end

@interface PKPackageSpecifier : NSObject { PKPackage* _package; }
- (instancetype)initWithPackage:(PKPackage*)package;
- (NSString*)displayName;
@end
@implementation PKPackageSpecifier
- (instancetype)initWithPackage:(PKPackage*)package {
    if ((self = [super init])) _package = package; return self;
}
- (NSString*)displayName { return _package.fileURL.lastPathComponent ?: @"Package"; }
@end

@interface PKInstallRequest : NSObject { NSArray* _packages; NSString* _destinationPath; }
+ (instancetype)requestWithPackages:(NSArray*)packages destination:(NSString*)destination;
- (instancetype)initWithPackages:(NSArray*)packages destination:(NSString*)destination;
- (BOOL)performPreflightCheckReturningError:(NSError**)error;
- (uint64_t)totalSizeRequired;
@end
@implementation PKInstallRequest
+ (instancetype)requestWithPackages:(NSArray*)packages destination:(NSString*)destination {
    return [[self alloc] initWithPackages:packages destination:destination];
}
- (instancetype)initWithPackages:(NSArray*)packages destination:(NSString*)destination {
    if ((self = [super init])) { _packages = [packages copy] ?: @[]; _destinationPath = [destination copy]; }
    return self;
}
- (BOOL)performPreflightCheckReturningError:(NSError**)error { if (error) *error = nil; return YES; }
- (uint64_t)totalSizeRequired { return 0; }
@end

@interface PKInstallClient : NSObject
- (instancetype)initWithRequest:(PKInstallRequest*)request delegate:(id)delegate
                         options:(uint64_t)options error:(NSError**)error;
@end
@implementation PKInstallClient
- (instancetype)initWithRequest:(PKInstallRequest*)request delegate:(id)delegate
                         options:(uint64_t)options error:(NSError**)error {
    (void)request; (void)delegate; (void)options; if (error) *error = nil;
    return [super init];
}
@end
