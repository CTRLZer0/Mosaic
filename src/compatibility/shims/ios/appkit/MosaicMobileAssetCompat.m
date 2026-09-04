/*
 * Mosaic — MobileAsset compatibility facade.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Provides the public behavior expected by desktop clients while keeping
 * catalog/download transport pluggable. With no provider installed, queries
 * succeed with an empty catalog and downloads fail explicitly.
 */
#import <Foundation/Foundation.h>

static NSString * const MosaicMobileAssetErrorDomain = @"dev.mosaic.MobileAsset";
static NSMutableDictionary<NSString *, NSNumber *> *gPallasEnabled;
static NSMutableDictionary<NSString *, NSString *> *gPallasAudience;
static NSMutableDictionary<NSString *, NSURL *> *gPallasURL;

static void MosaicEnsurePallasStorage(void) {
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{
        gPallasEnabled = [NSMutableDictionary dictionary];
        gPallasAudience = [NSMutableDictionary dictionary];
        gPallasURL = [NSMutableDictionary dictionary];
    });
}

static NSError *MosaicMobileAssetUnavailableError(void) {
    return [NSError errorWithDomain:MosaicMobileAssetErrorDomain code:1 userInfo:@{
        NSLocalizedDescriptionKey: @"No MobileAsset catalog provider is available."
    }];
}
void MAGetPallasEnabled(NSString *type, BOOL *enabled) {
    MosaicEnsurePallasStorage();
    NSNumber *value = type.length > 0 ? gPallasEnabled[type] : nil;
    if (enabled != NULL) *enabled = value != nil ? value.boolValue : NO;
}

NSString *MAGetPallasAudience(NSString *type) {
    MosaicEnsurePallasStorage();
    return type.length > 0 ? gPallasAudience[type] : nil;
}

void MASetPallasEnabled(NSString *type, BOOL enabled) {
    if (type.length == 0) return;
    MosaicEnsurePallasStorage();
    gPallasEnabled[type] = @(enabled);
}

void MASetPallasAudienceForType(NSString *audience, NSString *type) {
    if (type.length == 0) return;
    MosaicEnsurePallasStorage();
    if (audience.length > 0) gPallasAudience[type] = [audience copy];
    else [gPallasAudience removeObjectForKey:type];
}

void MASetPallasUrlForType(NSURL *url, NSString *type) {
    if (type.length == 0) return;
    MosaicEnsurePallasStorage();
    if (url != nil) gPallasURL[type] = [url copy];
    else [gPallasURL removeObjectForKey:type];
}
@interface MADownloadOptions : NSObject
@property(nonatomic) BOOL discretionary;
@property(nonatomic) BOOL allowsExpensiveAccess;
@property(nonatomic) NSUInteger timeoutIntervalForResource;
@property(nonatomic, copy) NSDictionary *additionalServerParams;
@end

@implementation MADownloadOptions
@end

@interface MAAsset : NSObject
@property(nonatomic, copy) NSDictionary *attributes;
@property(nonatomic, copy) NSString *absoluteAssetId;
@property(nonatomic) NSInteger state;
@property(nonatomic, copy) void (^progressCallback)(id _Nullable notification);
+ (instancetype)loadSync:(NSString *)absoluteAssetId
              withPurpose:(id _Nullable)purpose
                    error:(NSError * _Nullable * _Nullable)error;
- (void)attachProgressCallBack:(void (^)(id _Nullable notification))callback;
- (void)startDownload:(MADownloadOptions *)options
  completionWithError:(void (^)(NSInteger result, NSError * _Nullable error))completion;
- (void)refreshState;
@end

@implementation MAAsset
- (instancetype)init {
    self = [super init];
    if (self) { _attributes = @{}; _state = 0; }
    return self;
}
+ (instancetype)loadSync:(NSString *)absoluteAssetId
              withPurpose:(id)purpose
                    error:(NSError **)error {
    (void)purpose;
    if (error != NULL) *error = MosaicMobileAssetUnavailableError();
    if (absoluteAssetId.length == 0) return nil;
    return nil;
}

- (void)attachProgressCallBack:(void (^)(id notification))callback {
    self.progressCallback = callback;
}

- (void)startDownload:(MADownloadOptions *)options
  completionWithError:(void (^)(NSInteger result, NSError *error))completion {
    (void)options;
    if (completion != nil) completion(-1, MosaicMobileAssetUnavailableError());
}

- (void)refreshState {
    self.state = 0;
}
@end

@interface MAAssetQuery : NSObject
@property(nonatomic, copy) NSString *assetType;
@property(nonatomic, copy) NSArray<MAAsset *> *results;
- (instancetype)initWithType:(NSString *)type;
- (void)queryMetaDataWithError:(void (^)(NSInteger result, NSError * _Nullable error))completion;
@end
@implementation MAAssetQuery
- (instancetype)initWithType:(NSString *)type {
    self = [super init];
    if (self) {
        _assetType = [type copy] ?: @"";
        _results = @[];
    }
    return self;
}

- (void)queryMetaDataWithError:(void (^)(NSInteger result, NSError *error))completion {
    self.results = @[];
    if (completion != nil) completion(0, nil);
}
@end
