/*
 * Mosaic — AssetCacheServices compatibility over NSURLSession.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * AssetCacheServices augments URL loading with Apple's caching-server lookup.
 * When that private service is unavailable, preserve URLSession semantics and
 * delegate behavior while degrading only the caching-server optimization.
 */
#import <Foundation/Foundation.h>

@interface ACSURLSession : NSObject
@property(nonatomic, strong) NSURLSession *mosaicSession;
+ (instancetype)sessionWithConfiguration:(NSURLSessionConfiguration *)configuration
                      canUseCachingServer:(BOOL)canUseCachingServer
                            locateOptions:(NSUInteger)locateOptions
                                 delegate:(id)delegate
                            delegateQueue:(NSOperationQueue *)delegateQueue;
- (NSURLSessionDataTask *)dataTaskWithRequest:(NSURLRequest *)request;
- (NSURLSessionDownloadTask *)downloadTaskWithRequest:(NSURLRequest *)request;
- (void)invalidateAndCancel;
- (void)finishTasksAndInvalidate;
@end

@implementation ACSURLSession
+ (instancetype)sessionWithConfiguration:(NSURLSessionConfiguration *)configuration
                      canUseCachingServer:(BOOL)canUseCachingServer
                            locateOptions:(NSUInteger)locateOptions
                                 delegate:(id)delegate
                            delegateQueue:(NSOperationQueue *)delegateQueue {
    (void)canUseCachingServer;
    (void)locateOptions;
    ACSURLSession *wrapper = [[self alloc] init];
    NSURLSessionConfiguration *effective = configuration ?: [NSURLSessionConfiguration defaultSessionConfiguration];
    wrapper.mosaicSession = [NSURLSession sessionWithConfiguration:effective
                                                           delegate:(id<NSURLSessionDelegate>)delegate
                                                      delegateQueue:delegateQueue];
    return wrapper;
}

- (NSURLSessionDataTask *)dataTaskWithRequest:(NSURLRequest *)request {
    return [self.mosaicSession dataTaskWithRequest:request];
}

- (NSURLSessionDownloadTask *)downloadTaskWithRequest:(NSURLRequest *)request {
    return [self.mosaicSession downloadTaskWithRequest:request];
}

- (void)invalidateAndCancel { [self.mosaicSession invalidateAndCancel]; }
- (void)finishTasksAndInvalidate { [self.mosaicSession finishTasksAndInvalidate]; }
@end
