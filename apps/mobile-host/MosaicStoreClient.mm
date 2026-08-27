/*
 * Mosaic — Mac App Store network client.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Public App Store chart, search, lookup, reviews and artwork access.
 * Changelog: 2026-08-27 — initial discovery/detail client.
 */
#import "MosaicStoreClient.h"

NS_ASSUME_NONNULL_BEGIN

static NSString* const kMOSAICStoreErrorDomain = @"dev.mosaic.store.public";
static NSUInteger const kMOSAICStoreMaximumJSONBytes = 4 * 1024 * 1024;
static NSUInteger const kMOSAICStoreMaximumImageBytes = 12 * 1024 * 1024;
static NSUInteger const kMOSAICStoreChartLimit = 25;
static NSUInteger const kMOSAICStoreSearchLimit = 50;

@interface MosaicStoreClient ()
@property(nonatomic, copy, readwrite) NSString* countryCode;
@property(nonatomic, strong) NSURLSession* session;
@property(nonatomic, strong) NSCache<NSString*, UIImage*>* imageCache;
@end

@implementation MosaicStoreClient

- (instancetype)initWithCountryCode:(NSString*)countryCode {
    self = [super init];
    if (!self) {
        return nil;
    }

    NSString* normalized = [countryCode lowercaseString];
    _countryCode = normalized.length == 2 ? normalized : @"us";

    NSURLSessionConfiguration* configuration =
        [NSURLSessionConfiguration ephemeralSessionConfiguration];
    configuration.timeoutIntervalForRequest = 15.0;
    configuration.timeoutIntervalForResource = 25.0;
    configuration.requestCachePolicy = NSURLRequestUseProtocolCachePolicy;
    _session = [NSURLSession sessionWithConfiguration:configuration];

    _imageCache = [[NSCache alloc] init];
    _imageCache.countLimit = 160;
    _imageCache.totalCostLimit = 48 * 1024 * 1024;
    return self;
}

- (void)dealloc {
    [self.session invalidateAndCancel];
}

#pragma mark - Helpers

- (NSError*)errorWithCode:(NSInteger)code description:(NSString*)description {
    return [NSError errorWithDomain:kMOSAICStoreErrorDomain
                               code:code
                           userInfo:@{ NSLocalizedDescriptionKey : description }];
}

- (nullable NSString*)stringValue:(id)value {
    return [value isKindOfClass:NSString.class] && [(NSString*)value length] > 0
        ? (NSString*)value : nil;
}

- (nullable NSString*)labelFromObject:(id)object {
    if (![object isKindOfClass:NSDictionary.class]) {
        return nil;
    }
    return [self stringValue:((NSDictionary*)object)[@"label"]];
}

- (nullable NSDictionary*)attributesFromObject:(id)object {
    if (![object isKindOfClass:NSDictionary.class]) {
        return nil;
    }
    id attributes = ((NSDictionary*)object)[@"attributes"];
    return [attributes isKindOfClass:NSDictionary.class] ? attributes : nil;
}

- (NSURLSessionDataTask*)performJSONRequest:(NSURLRequest*)request
                                 completion:(void (^)(id _Nullable root,
                                                      NSError* _Nullable error))completion {
    NSURLSessionDataTask* task = [self.session dataTaskWithRequest:request
        completionHandler:^(NSData* _Nullable data,
                            NSURLResponse* _Nullable response,
                            NSError* _Nullable networkError) {
        NSError* failure = networkError;
        id root = nil;
        NSHTTPURLResponse* http = [response isKindOfClass:NSHTTPURLResponse.class]
            ? (NSHTTPURLResponse*)response : nil;

        if (failure == nil && (http == nil || http.statusCode < 200 || http.statusCode >= 300)) {
            failure = [self errorWithCode:2
                              description:[NSString stringWithFormat:
                                  @"Apple Store ha risposto con HTTP %ld.",
                                  (long)http.statusCode]];
        }
        if (failure == nil && data == nil) {
            failure = [self errorWithCode:3 description:@"Apple Store ha restituito una risposta vuota."];
        }
        if (failure == nil && data.length > kMOSAICStoreMaximumJSONBytes) {
            failure = [self errorWithCode:4 description:@"La risposta Apple Store supera il limite di sicurezza."];
        }
        if (failure == nil) {
            NSError* jsonError = nil;
            root = [NSJSONSerialization JSONObjectWithData:data options:0 error:&jsonError];
            if (root == nil) {
                failure = jsonError ?: [self errorWithCode:5 description:@"Risposta JSON Apple Store non valida."];
            }
        }

        dispatch_async(dispatch_get_main_queue(), ^{
            completion(root, failure);
        });
    }];
    [task resume];
    return task;
}

- (NSMutableDictionary<NSString*, id>*)normalizedLookupItem:(NSDictionary*)item {
    NSMutableDictionary<NSString*, id>* value = [NSMutableDictionary dictionary];

    NSDictionary<NSString*, NSString*>* strings = @{
        @"name" : @"trackName",
        @"seller" : @"sellerName",
        @"version" : @"version",
        @"price" : @"formattedPrice",
        @"url" : @"trackViewUrl",
        @"sellerURL" : @"sellerUrl",
        @"minimumOS" : @"minimumOsVersion",
        @"description" : @"description",
        @"releaseNotes" : @"releaseNotes",
        @"genre" : @"primaryGenreName",
        @"artwork" : @"artworkUrl100",
        @"artworkLarge" : @"artworkUrl512",
        @"contentRating" : @"trackContentRating",
        @"currentVersionReleaseDate" : @"currentVersionReleaseDate",
        @"releaseDate" : @"releaseDate",
        @"bundleID" : @"bundleId",
        @"fileSizeBytes" : @"fileSizeBytes",
        @"currency" : @"currency",
    };
    [strings enumerateKeysAndObjectsUsingBlock:^(NSString* target, NSString* source, BOOL* stop) {
        (void)stop;
        NSString* text = [self stringValue:item[source]];
        if (text != nil) {
            value[target] = text;
        }
    }];

    NSNumber* adamID = [item[@"trackId"] isKindOfClass:NSNumber.class] ? item[@"trackId"] : nil;
    if (adamID != nil) {
        value[@"adamID"] = adamID;
    }
    NSNumber* rating = [item[@"averageUserRating"] isKindOfClass:NSNumber.class]
        ? item[@"averageUserRating"] : nil;
    if (rating != nil) {
        value[@"rating"] = rating;
    }
    NSNumber* ratingCount = [item[@"userRatingCount"] isKindOfClass:NSNumber.class]
        ? item[@"userRatingCount"] : nil;
    if (ratingCount != nil) {
        value[@"ratingCount"] = ratingCount;
    }
    NSNumber* price = [item[@"price"] isKindOfClass:NSNumber.class] ? item[@"price"] : nil;
    if (price != nil) {
        value[@"numericPrice"] = price;
    }

    for (NSString* key in @[ @"genres", @"languageCodesISO2A", @"advisories",
                              @"screenshotUrls", @"ipadScreenshotUrls" ]) {
        id array = item[key];
        if ([array isKindOfClass:NSArray.class]) {
            value[key] = array;
        }
    }
    return value;
}

- (NSArray<NSDictionary<NSString*, id>*>*)normalizedSearchResults:(NSArray*)rawResults {
    NSMutableArray<NSDictionary<NSString*, id>*>* apps = [NSMutableArray array];
    NSUInteger count = MIN(rawResults.count, kMOSAICStoreSearchLimit);
    for (NSUInteger index = 0; index < count; ++index) {
        id raw = rawResults[index];
        if (![raw isKindOfClass:NSDictionary.class]) {
            continue;
        }
        NSDictionary* item = (NSDictionary*)raw;
        NSString* kind = [self stringValue:item[@"kind"]];
        if (kind != nil && ![kind isEqualToString:@"mac-software"]) {
            continue;
        }
        NSMutableDictionary* normalized = [self normalizedLookupItem:item];
        if ([normalized[@"name"] isKindOfClass:NSString.class] && normalized[@"adamID"] != nil) {
            [apps addObject:normalized];
        }
    }
    return apps;
}

- (NSArray<NSDictionary<NSString*, id>*>*)normalizedChartEntries:(id)rawEntries {
    NSArray* entries = nil;
    if ([rawEntries isKindOfClass:NSArray.class]) {
        entries = rawEntries;
    } else if ([rawEntries isKindOfClass:NSDictionary.class]) {
        entries = @[ rawEntries ];
    } else {
        return @[];
    }

    NSMutableArray<NSDictionary<NSString*, id>*>* apps = [NSMutableArray array];
    NSUInteger rank = 1;
    for (id raw in entries) {
        if (![raw isKindOfClass:NSDictionary.class]) {
            continue;
        }
        NSDictionary* entry = (NSDictionary*)raw;
        NSString* name = [self labelFromObject:entry[@"im:name"]];
        NSDictionary* idAttributes = [self attributesFromObject:entry[@"id"]];
        NSString* rawID = [self stringValue:idAttributes[@"im:id"]];
        NSNumber* adamID = rawID.length > 0 ? @([rawID longLongValue]) : nil;
        if (name.length == 0 || adamID == nil || adamID.longLongValue <= 0) {
            continue;
        }

        NSMutableDictionary<NSString*, id>* app = [NSMutableDictionary dictionary];
        app[@"name"] = name;
        app[@"adamID"] = adamID;
        app[@"rank"] = @(rank++);

        NSString* seller = [self labelFromObject:entry[@"im:artist"]];
        if (seller != nil) {
            app[@"seller"] = seller;
        }
        NSString* summary = [self labelFromObject:entry[@"summary"]];
        if (summary != nil) {
            app[@"description"] = summary;
        }
        NSString* price = [self labelFromObject:entry[@"im:price"]];
        if (price != nil) {
            app[@"price"] = price;
        }

        NSDictionary* categoryAttributes = [self attributesFromObject:entry[@"category"]];
        NSString* genre = [self stringValue:categoryAttributes[@"label"]];
        if (genre != nil) {
            app[@"genre"] = genre;
        }

        id rawImages = entry[@"im:image"];
        if ([rawImages isKindOfClass:NSArray.class]) {
            NSString* artwork = [self labelFromObject:[(NSArray*)rawImages lastObject]];
            if (artwork != nil) {
                app[@"artwork"] = artwork;
            }
        }

        id rawLink = entry[@"link"];
        NSDictionary* linkAttributes = nil;
        if ([rawLink isKindOfClass:NSDictionary.class]) {
            linkAttributes = [self attributesFromObject:rawLink];
        } else if ([rawLink isKindOfClass:NSArray.class]) {
            for (id candidate in (NSArray*)rawLink) {
                NSDictionary* candidateAttributes = [self attributesFromObject:candidate];
                NSString* href = [self stringValue:candidateAttributes[@"href"]];
                if ([href hasPrefix:@"https://apps.apple.com/"]) {
                    linkAttributes = candidateAttributes;
                    break;
                }
            }
        }
        NSString* url = [self stringValue:linkAttributes[@"href"]];
        if (url != nil) {
            app[@"url"] = url;
        }
        [apps addObject:app];
    }
    return apps;
}

#pragma mark - Public catalog

- (NSURLSessionDataTask*)fetchChart:(MOSAICStoreChart)chart
                            genreID:(nullable NSNumber*)genreID
                         completion:(MOSAICStoreAppsCompletion)completion {
    NSString* feed = nil;
    switch (chart) {
        case MOSAICStoreChartTrending: feed = @"topfreemacapps"; break;
        case MOSAICStoreChartTopFree: feed = @"topfreemacapps"; break;
        case MOSAICStoreChartTopPaid: feed = @"toppaidmacapps"; break;
        case MOSAICStoreChartTopGrossing: feed = @"topgrossingmacapps"; break;
    }

    NSString* path = [NSString stringWithFormat:@"/%@/rss/%@/limit=%lu",
        self.countryCode, feed, (unsigned long)kMOSAICStoreChartLimit];
    if (genreID != nil) {
        path = [path stringByAppendingFormat:@"/genre=%@", genreID];
    }
    path = [path stringByAppendingString:@"/json"];

    NSURLComponents* components = [[NSURLComponents alloc] init];
    components.scheme = @"https";
    components.host = @"itunes.apple.com";
    components.path = path;
    NSURL* url = components.URL;
    if (url == nil) {
        NSError* error = [self errorWithCode:10 description:@"Impossibile costruire la URL della classifica Mac."];
        dispatch_async(dispatch_get_main_queue(), ^{ completion(@[], error); });
        return [[NSURLSessionDataTask alloc] init];
    }

    NSMutableURLRequest* request = [NSMutableURLRequest requestWithURL:url];
    [request setValue:@"application/json" forHTTPHeaderField:@"Accept"];
    return [self performJSONRequest:request completion:^(id root, NSError* error) {
        if (error != nil) {
            completion(@[], error);
            return;
        }
        NSDictionary* dictionary = [root isKindOfClass:NSDictionary.class] ? root : nil;
        NSDictionary* feedObject = [dictionary[@"feed"] isKindOfClass:NSDictionary.class]
            ? dictionary[@"feed"] : nil;
        NSArray* apps = [self normalizedChartEntries:feedObject[@"entry"]];
        completion(apps, nil);
    }];
}

- (NSURLSessionDataTask*)searchForQuery:(NSString*)query
                             completion:(MOSAICStoreAppsCompletion)completion {
    NSURLComponents* components = [[NSURLComponents alloc] init];
    components.scheme = @"https";
    components.host = @"itunes.apple.com";
    components.path = @"/search";
    components.queryItems = @[
        [NSURLQueryItem queryItemWithName:@"term" value:query],
        [NSURLQueryItem queryItemWithName:@"media" value:@"software"],
        [NSURLQueryItem queryItemWithName:@"entity" value:@"macSoftware"],
        [NSURLQueryItem queryItemWithName:@"country" value:self.countryCode.uppercaseString],
        [NSURLQueryItem queryItemWithName:@"limit"
                                    value:[NSString stringWithFormat:@"%lu",
                                        (unsigned long)kMOSAICStoreSearchLimit]],
    ];
    NSURL* url = components.URL;
    if (url == nil) {
        NSError* error = [self errorWithCode:11 description:@"Impossibile costruire la ricerca Apple Store."];
        dispatch_async(dispatch_get_main_queue(), ^{ completion(@[], error); });
        return [[NSURLSessionDataTask alloc] init];
    }

    return [self performJSONRequest:[NSURLRequest requestWithURL:url]
        completion:^(id root, NSError* error) {
        if (error != nil) {
            completion(@[], error);
            return;
        }
        NSDictionary* dictionary = [root isKindOfClass:NSDictionary.class] ? root : nil;
        id rawResults = dictionary[@"results"];
        if (![rawResults isKindOfClass:NSArray.class]) {
            completion(@[], [self errorWithCode:12 description:@"Risultati ricerca Apple Store non validi."]);
            return;
        }
        completion([self normalizedSearchResults:rawResults], nil);
    }];
}

- (NSURLSessionDataTask*)lookupAppWithID:(NSNumber*)adamID
                              completion:(MOSAICStoreAppCompletion)completion {
    NSURLComponents* components = [[NSURLComponents alloc] init];
    components.scheme = @"https";
    components.host = @"itunes.apple.com";
    components.path = @"/lookup";
    components.queryItems = @[
        [NSURLQueryItem queryItemWithName:@"id" value:adamID.stringValue],
        [NSURLQueryItem queryItemWithName:@"country" value:self.countryCode.uppercaseString],
        [NSURLQueryItem queryItemWithName:@"entity" value:@"macSoftware"],
    ];
    NSURL* url = components.URL;
    if (url == nil) {
        NSError* error = [self errorWithCode:13 description:@"Impossibile costruire il lookup Apple Store."];
        dispatch_async(dispatch_get_main_queue(), ^{ completion(nil, error); });
        return [[NSURLSessionDataTask alloc] init];
    }

    return [self performJSONRequest:[NSURLRequest requestWithURL:url]
        completion:^(id root, NSError* error) {
        if (error != nil) {
            completion(nil, error);
            return;
        }
        NSDictionary* dictionary = [root isKindOfClass:NSDictionary.class] ? root : nil;
        NSArray* results = [dictionary[@"results"] isKindOfClass:NSArray.class]
            ? dictionary[@"results"] : nil;
        NSDictionary* item = [results.firstObject isKindOfClass:NSDictionary.class]
            ? results.firstObject : nil;
        if (item == nil) {
            completion(nil, [self errorWithCode:14 description:@"L'app non è disponibile in questo Store."]);
            return;
        }
        completion([self normalizedLookupItem:item], nil);
    }];
}

- (NSURLSessionDataTask*)fetchReviewsForAppID:(NSNumber*)adamID
                                   completion:(MOSAICStoreReviewsCompletion)completion {
    NSString* path = [NSString stringWithFormat:@"/%@/rss/customerreviews/page=1/id=%@/sortby=mostrecent/json",
        self.countryCode, adamID.stringValue];
    NSURLComponents* components = [[NSURLComponents alloc] init];
    components.scheme = @"https";
    components.host = @"itunes.apple.com";
    components.path = path;
    NSURL* url = components.URL;
    if (url == nil) {
        NSError* error = [self errorWithCode:15 description:@"Impossibile costruire la richiesta recensioni."];
        dispatch_async(dispatch_get_main_queue(), ^{ completion(@[], error); });
        return [[NSURLSessionDataTask alloc] init];
    }

    return [self performJSONRequest:[NSURLRequest requestWithURL:url]
        completion:^(id root, NSError* error) {
        if (error != nil) {
            completion(@[], error);
            return;
        }
        NSDictionary* dictionary = [root isKindOfClass:NSDictionary.class] ? root : nil;
        NSDictionary* feed = [dictionary[@"feed"] isKindOfClass:NSDictionary.class]
            ? dictionary[@"feed"] : nil;
        id rawEntries = feed[@"entry"];
        NSArray* entries = [rawEntries isKindOfClass:NSArray.class] ? rawEntries : @[];
        NSMutableArray<NSDictionary<NSString*, id>*>* reviews = [NSMutableArray array];
        for (id raw in entries) {
            if (![raw isKindOfClass:NSDictionary.class] || reviews.count >= 5) {
                continue;
            }
            NSDictionary* entry = (NSDictionary*)raw;
            NSString* content = [self labelFromObject:entry[@"content"]];
            NSString* title = [self labelFromObject:entry[@"title"]];
            NSString* author = [self labelFromObject:entry[@"author"]];
            if ([entry[@"author"] isKindOfClass:NSDictionary.class]) {
                author = [self labelFromObject:((NSDictionary*)entry[@"author"])[@"name"]];
            }
            NSString* ratingString = [self labelFromObject:entry[@"im:rating"]];
            if (content.length == 0 || ratingString.length == 0) {
                continue;
            }
            NSMutableDictionary* review = [NSMutableDictionary dictionary];
            review[@"content"] = content;
            review[@"rating"] = @([ratingString integerValue]);
            if (title.length > 0) review[@"title"] = title;
            if (author.length > 0) review[@"author"] = author;
            [reviews addObject:review];
        }
        completion(reviews, nil);
    }];
}

#pragma mark - Artwork

- (nullable NSURLSessionDataTask*)loadImageAtURLString:(nullable NSString*)urlString
                                            completion:(MOSAICStoreImageCompletion)completion {
    if (urlString.length == 0) {
        dispatch_async(dispatch_get_main_queue(), ^{ completion(nil); });
        return nil;
    }
    UIImage* cached = [self.imageCache objectForKey:urlString];
    if (cached != nil) {
        dispatch_async(dispatch_get_main_queue(), ^{ completion(cached); });
        return nil;
    }

    NSURL* url = [NSURL URLWithString:urlString];
    if (url == nil || ![url.scheme.lowercaseString isEqualToString:@"https"]) {
        dispatch_async(dispatch_get_main_queue(), ^{ completion(nil); });
        return nil;
    }

    NSURLSessionDataTask* task = [self.session dataTaskWithURL:url
        completionHandler:^(NSData* _Nullable data,
                            NSURLResponse* _Nullable response,
                            NSError* _Nullable error) {
        UIImage* image = nil;
        NSHTTPURLResponse* http = [response isKindOfClass:NSHTTPURLResponse.class]
            ? (NSHTTPURLResponse*)response : nil;
        if (error == nil && data.length > 0 && data.length <= kMOSAICStoreMaximumImageBytes &&
            http.statusCode >= 200 && http.statusCode < 300) {
            image = [UIImage imageWithData:data];
            if (image != nil) {
                [self.imageCache setObject:image forKey:urlString cost:(NSUInteger)data.length];
            }
        }
        dispatch_async(dispatch_get_main_queue(), ^{ completion(image); });
    }];
    [task resume];
    return task;
}

@end

NS_ASSUME_NONNULL_END
