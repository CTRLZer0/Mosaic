/*
 * Mosaic — Mac App Store frontend.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Lightweight UIKit catalog browser backed by Apple's public search
 *         endpoint. Account, purchase and download actions are capability-
 *         gated and never ask for or persist Apple Account credentials.
 *
 * Changelog:
 *   2026-08-27: Initial public catalog browser and capability UI.
 */
#import "MosaicStoreController.h"

#include <mosaic/store/StoreProvider.h>

NS_ASSUME_NONNULL_BEGIN

static NSUInteger const kMosaicStoreResultLimit = 50;
static NSUInteger const kMosaicStoreMaximumResponseBytes = 4 * 1024 * 1024;
static NSTimeInterval const kMosaicStoreSearchDelay = 0.25;

@interface MosaicStoreController () <UISearchResultsUpdating>
@property(nonatomic, strong) UISearchController* searchController;
@property(nonatomic, strong) UISegmentedControl* modeControl;
@property(nonatomic, strong) NSURLSession* session;
@property(nonatomic, strong, nullable) NSURLSessionDataTask* searchTask;
@property(nonatomic, copy) NSArray<NSDictionary<NSString*, id>*>* results;
@property(nonatomic, assign) NSUInteger searchGeneration;
@property(nonatomic, copy, nullable) NSString* lastErrorMessage;
@end

@implementation MosaicStoreController

- (instancetype)init {
    self = [super initWithStyle:UITableViewStyleInsetGrouped];
    if (!self) {
        return nil;
    }
    return self;
}

- (void)viewDidLoad {
    [super viewDidLoad];

    self.title = @"Store";
    self.results = @[];
    self.navigationItem.largeTitleDisplayMode = UINavigationItemLargeTitleDisplayModeNever;

    NSURLSessionConfiguration* configuration =
        [NSURLSessionConfiguration ephemeralSessionConfiguration];
    configuration.timeoutIntervalForRequest = 15.0;
    configuration.timeoutIntervalForResource = 20.0;
    configuration.requestCachePolicy = NSURLRequestReloadIgnoringLocalCacheData;
    self.session = [NSURLSession sessionWithConfiguration:configuration];

    self.modeControl = [[UISegmentedControl alloc]
        initWithItems:@[ @"Scopri", @"Acquistate" ]];
    self.modeControl.selectedSegmentIndex = 0;
    [self.modeControl addTarget:self
                         action:@selector(modeChanged:)
               forControlEvents:UIControlEventValueChanged];
    self.navigationItem.titleView = self.modeControl;

    UIBarButtonItem* accountButton = [[UIBarButtonItem alloc]
        initWithImage:[UIImage systemImageNamed:@"person.crop.circle"]
                style:UIBarButtonItemStylePlain
               target:self
               action:@selector(accountTapped)];
    accountButton.accessibilityLabel = @"Account Apple";
    self.navigationItem.rightBarButtonItem = accountButton;

    self.searchController = [[UISearchController alloc] initWithSearchResultsController:nil];
    self.searchController.searchResultsUpdater = self;
    self.searchController.obscuresBackgroundDuringPresentation = NO;
    self.searchController.searchBar.placeholder = @"Cerca app e giochi per Mac";
    self.navigationItem.searchController = self.searchController;
    self.navigationItem.hidesSearchBarWhenScrolling = NO;
    self.definesPresentationContext = YES;

    [self updateEmptyState];
}

- (void)dealloc {
    [self.searchTask cancel];
    [self.session invalidateAndCancel];
}

#pragma mark - Modes and capabilities

- (void)modeChanged:(UISegmentedControl*)sender {
    self.searchGeneration += 1;
    [self.searchTask cancel];
    self.searchTask = nil;
    self.lastErrorMessage = nil;
    self.results = @[];

    BOOL discover = sender.selectedSegmentIndex == 0;
    self.searchController.searchBar.userInteractionEnabled = discover;
    self.searchController.searchBar.alpha = discover ? 1.0 : 0.55;
    [self.tableView reloadData];
    [self updateEmptyState];

    if (discover && self.searchController.searchBar.text.length >= 2) {
        [self scheduleSearchForText:self.searchController.searchBar.text];
    }
}

- (void)accountTapped {
    const mosaic::store::StoreCapabilities capabilities =
        mosaic::store::catalogOnlyCapabilities();
    NSString* diagnostic = [NSString stringWithUTF8String:capabilities.diagnostic.c_str()] ?:
        @"Backend Store autenticato non disponibile.";
    NSString* message = [NSString stringWithFormat:
        @"%@\n\nMosaic non richiede né conserva la password del tuo Account Apple. "
         "L'accesso agli acquisti verrà abilitato soltanto quando un provider "
         "autenticato può completare l'intero flusso Apple in modo verificabile.",
        diagnostic];

    UIAlertController* alert = [UIAlertController
        alertControllerWithTitle:@"Account Apple"
                         message:message
                  preferredStyle:UIAlertControllerStyleAlert];
    [alert addAction:[UIAlertAction actionWithTitle:@"OK"
                                              style:UIAlertActionStyleCancel
                                            handler:nil]];
    [self presentViewController:alert animated:YES completion:nil];
}

#pragma mark - Search

- (void)updateSearchResultsForSearchController:(UISearchController*)searchController {
    if (self.modeControl.selectedSegmentIndex != 0) {
        return;
    }
    [self scheduleSearchForText:searchController.searchBar.text ?: @""];
}

- (void)scheduleSearchForText:(NSString*)text {
    NSString* query = [text stringByTrimmingCharactersInSet:
        NSCharacterSet.whitespaceAndNewlineCharacterSet];

    self.searchGeneration += 1;
    NSUInteger generation = self.searchGeneration;
    [self.searchTask cancel];
    self.searchTask = nil;
    self.lastErrorMessage = nil;

    if (query.length < 2) {
        self.results = @[];
        [self.tableView reloadData];
        [self updateEmptyState];
        return;
    }

    dispatch_after(dispatch_time(DISPATCH_TIME_NOW,
                                 (int64_t)(kMosaicStoreSearchDelay * NSEC_PER_SEC)),
                   dispatch_get_main_queue(), ^{
        if (generation != self.searchGeneration || self.modeControl.selectedSegmentIndex != 0) {
            return;
        }
        [self performSearchForQuery:query generation:generation];
    });
}

- (NSString*)storeCountryCode {
    NSString* country = [NSLocale.currentLocale objectForKey:NSLocaleCountryCode];
    if (country.length != 2) {
        country = @"US";
    }
    return country.uppercaseString;
}

- (void)performSearchForQuery:(NSString*)query generation:(NSUInteger)generation {
    NSURLComponents* components = [[NSURLComponents alloc] init];
    components.scheme = @"https";
    components.host = @"itunes.apple.com";
    components.path = @"/search";
    components.queryItems = @[
        [NSURLQueryItem queryItemWithName:@"term" value:query],
        [NSURLQueryItem queryItemWithName:@"media" value:@"software"],
        [NSURLQueryItem queryItemWithName:@"entity" value:@"macSoftware"],
        [NSURLQueryItem queryItemWithName:@"country" value:[self storeCountryCode]],
        [NSURLQueryItem queryItemWithName:@"limit"
                                    value:[NSString stringWithFormat:@"%lu",
                                        (unsigned long)kMosaicStoreResultLimit]],
    ];

    NSURL* url = components.URL;
    if (url == nil) {
        [self finishSearchGeneration:generation
                             results:@[]
                               error:@"Impossibile costruire la richiesta Store."];
        return;
    }

    NSMutableURLRequest* request = [NSMutableURLRequest requestWithURL:url];
    request.HTTPMethod = @"GET";
    [request setValue:@"application/json" forHTTPHeaderField:@"Accept"];

    __weak __typeof__(self) weakSelf = self;
    self.searchTask = [self.session dataTaskWithRequest:request
                                     completionHandler:^(NSData* _Nullable data,
                                                         NSURLResponse* _Nullable response,
                                                         NSError* _Nullable error) {
        __strong __typeof__(weakSelf) strongSelf = weakSelf;
        if (strongSelf == nil || error.code == NSURLErrorCancelled) {
            return;
        }

        NSString* failure = nil;
        NSArray<NSDictionary<NSString*, id>*>* parsedResults = @[];
        NSHTTPURLResponse* http = [response isKindOfClass:NSHTTPURLResponse.class]
            ? (NSHTTPURLResponse*)response : nil;

        if (error != nil) {
            failure = error.localizedDescription ?: @"Errore di rete.";
        } else if (http == nil || http.statusCode < 200 || http.statusCode >= 300) {
            failure = [NSString stringWithFormat:@"Il catalogo ha risposto con HTTP %ld.",
                (long)http.statusCode];
        } else if (data == nil) {
            failure = @"Il catalogo ha restituito una risposta vuota.";
        } else if (data.length > kMosaicStoreMaximumResponseBytes) {
            failure = @"La risposta del catalogo supera il limite di sicurezza.";
        } else {
            NSError* jsonError = nil;
            id root = [NSJSONSerialization JSONObjectWithData:data options:0 error:&jsonError];
            if (![root isKindOfClass:NSDictionary.class]) {
                failure = jsonError.localizedDescription ?: @"Risposta Store non valida.";
            } else {
                id rawResults = ((NSDictionary*)root)[@"results"];
                if (![rawResults isKindOfClass:NSArray.class]) {
                    failure = @"Il catalogo non contiene un elenco risultati valido.";
                } else {
                    parsedResults = [strongSelf sanitizedResults:rawResults];
                }
            }
        }

        dispatch_async(dispatch_get_main_queue(), ^{
            [strongSelf finishSearchGeneration:generation
                                       results:parsedResults
                                         error:failure];
        });
    }];
    [self.searchTask resume];
}

- (NSArray<NSDictionary<NSString*, id>*>*)sanitizedResults:(NSArray*)rawResults {
    NSMutableArray<NSDictionary<NSString*, id>*>* clean = [NSMutableArray array];
    NSUInteger count = MIN(rawResults.count, kMosaicStoreResultLimit);

    for (NSUInteger index = 0; index < count; ++index) {
        id raw = rawResults[index];
        if (![raw isKindOfClass:NSDictionary.class]) {
            continue;
        }
        NSDictionary* item = (NSDictionary*)raw;
        NSString* name = [item[@"trackName"] isKindOfClass:NSString.class]
            ? item[@"trackName"] : nil;
        NSNumber* adamID = [item[@"trackId"] isKindOfClass:NSNumber.class]
            ? item[@"trackId"] : nil;
        NSString* kind = [item[@"kind"] isKindOfClass:NSString.class]
            ? item[@"kind"] : nil;
        if (name.length == 0 || adamID == nil ||
            (kind != nil && ![kind isEqualToString:@"mac-software"])) {
            continue;
        }

        NSMutableDictionary<NSString*, id>* value = [NSMutableDictionary dictionary];
        value[@"name"] = name;
        value[@"adamID"] = adamID;

        NSDictionary<NSString*, NSString*>* stringFields = @{
            @"seller" : @"sellerName",
            @"version" : @"version",
            @"price" : @"formattedPrice",
            @"url" : @"trackViewUrl",
            @"minimumOS" : @"minimumOsVersion",
            @"description" : @"description",
        };
        [stringFields enumerateKeysAndObjectsUsingBlock:^(NSString* target,
                                                          NSString* source,
                                                          BOOL* stop) {
            (void)stop;
            id sourceValue = item[source];
            if ([sourceValue isKindOfClass:NSString.class] &&
                [(NSString*)sourceValue length] > 0) {
                value[target] = sourceValue;
            }
        }];

        id genres = item[@"genres"];
        if ([genres isKindOfClass:NSArray.class] && [(NSArray*)genres count] > 0) {
            id firstGenre = [(NSArray*)genres firstObject];
            if ([firstGenre isKindOfClass:NSString.class]) {
                value[@"genre"] = firstGenre;
            }
        }

        [clean addObject:value];
    }
    return clean;
}

- (void)finishSearchGeneration:(NSUInteger)generation
                       results:(NSArray<NSDictionary<NSString*, id>*>*)results
                         error:(nullable NSString*)errorMessage {
    if (generation != self.searchGeneration || self.modeControl.selectedSegmentIndex != 0) {
        return;
    }
    self.searchTask = nil;
    self.results = results;
    self.lastErrorMessage = errorMessage;
    [self.tableView reloadData];
    [self updateEmptyState];
}

#pragma mark - Empty state

- (void)updateEmptyState {
    if (self.results.count > 0) {
        self.tableView.backgroundView = nil;
        return;
    }

    UIContentUnavailableConfiguration* configuration =
        [UIContentUnavailableConfiguration emptyConfiguration];

    if (self.modeControl.selectedSegmentIndex == 1) {
        configuration.image = [UIImage systemImageNamed:@"person.crop.circle.badge.exclamationmark"];
        configuration.text = @"Acquisti non disponibili";
        configuration.secondaryText =
            @"Questa build può consultare il catalogo pubblico, ma non dispone ancora "
             "di un provider Apple autenticato per cronologia acquisti e download.";
    } else if (self.lastErrorMessage.length > 0) {
        configuration.image = [UIImage systemImageNamed:@"wifi.exclamationmark"];
        configuration.text = @"Catalogo non disponibile";
        configuration.secondaryText = self.lastErrorMessage;
    } else if (self.searchController.searchBar.text.length < 2) {
        configuration.image = [UIImage systemImageNamed:@"bag"];
        configuration.text = @"Mac App Store";
        configuration.secondaryText = @"Cerca app e giochi per macOS.";
    } else {
        configuration.image = [UIImage systemImageNamed:@"magnifyingglass"];
        configuration.text = @"Nessun risultato";
        configuration.secondaryText = @"Prova con un nome o una parola chiave diversa.";
    }

    self.tableView.backgroundView =
        [[UIContentUnavailableView alloc] initWithConfiguration:configuration];
}

#pragma mark - Table view

- (NSInteger)tableView:(UITableView*)tableView numberOfRowsInSection:(NSInteger)section {
    (void)tableView;
    (void)section;
    return self.modeControl.selectedSegmentIndex == 0 ? (NSInteger)self.results.count : 0;
}

- (UITableViewCell*)tableView:(UITableView*)tableView
        cellForRowAtIndexPath:(NSIndexPath*)indexPath {
    static NSString* const reuseIdentifier = @"MosaicStoreResult";
    UITableViewCell* cell = [tableView dequeueReusableCellWithIdentifier:reuseIdentifier];
    if (cell == nil) {
        cell = [[UITableViewCell alloc] initWithStyle:UITableViewCellStyleDefault
                                      reuseIdentifier:reuseIdentifier];
        cell.accessoryType = UITableViewCellAccessoryDisclosureIndicator;
    }

    UIListContentConfiguration* content = [cell defaultContentConfiguration];
    content.image = [UIImage systemImageNamed:@"macwindow"];

    if (indexPath.row < 0 || indexPath.row >= (NSInteger)self.results.count) {
        content.text = @"";
        content.secondaryText = @"";
        cell.contentConfiguration = content;
        return cell;
    }

    NSDictionary<NSString*, id>* item = self.results[(NSUInteger)indexPath.row];
    content.text = item[@"name"];

    NSMutableArray<NSString*>* detail = [NSMutableArray array];
    for (NSString* key in @[ @"seller", @"version", @"price" ]) {
        id value = item[key];
        if ([value isKindOfClass:NSString.class] && [(NSString*)value length] > 0) {
            [detail addObject:value];
        }
    }
    content.secondaryText = [detail componentsJoinedByString:@"  •  "];
    cell.contentConfiguration = content;
    return cell;
}

- (void)tableView:(UITableView*)tableView didSelectRowAtIndexPath:(NSIndexPath*)indexPath {
    [tableView deselectRowAtIndexPath:indexPath animated:YES];
    if (indexPath.row < 0 || indexPath.row >= (NSInteger)self.results.count) {
        return;
    }

    NSDictionary<NSString*, id>* item = self.results[(NSUInteger)indexPath.row];
    NSMutableArray<NSString*>* metadata = [NSMutableArray array];
    for (NSArray<NSString*>* field in @[
        @[ @"Sviluppatore", @"seller" ],
        @[ @"Versione", @"version" ],
        @[ @"Prezzo", @"price" ],
        @[ @"Categoria", @"genre" ],
        @[ @"macOS minimo", @"minimumOS" ],
    ]) {
        id value = item[field[1]];
        if ([value isKindOfClass:NSString.class] && [(NSString*)value length] > 0) {
            [metadata addObject:[NSString stringWithFormat:@"%@: %@", field[0], value]];
        }
    }
    [metadata addObject:@"Download in Mosaic: richiede un provider Apple autenticato."];

    UIAlertController* detail = [UIAlertController
        alertControllerWithTitle:item[@"name"]
                         message:[metadata componentsJoinedByString:@"\n"]
                  preferredStyle:UIAlertControllerStyleActionSheet];

    NSString* urlString = [item[@"url"] isKindOfClass:NSString.class] ? item[@"url"] : nil;
    NSURL* productURL = urlString.length > 0 ? [NSURL URLWithString:urlString] : nil;
    if ([productURL.scheme.lowercaseString isEqualToString:@"https"]) {
        [detail addAction:[UIAlertAction actionWithTitle:@"Apri pagina Apple"
                                                   style:UIAlertActionStyleDefault
                                                 handler:^(UIAlertAction* action) {
            (void)action;
            [UIApplication.sharedApplication openURL:productURL
                                             options:@{}
                                   completionHandler:nil];
        }]];
    }

    UIAlertAction* download = [UIAlertAction actionWithTitle:@"Download in Mosaic"
                                                       style:UIAlertActionStyleDefault
                                                     handler:nil];
    download.enabled = NO;
    [detail addAction:download];
    [detail addAction:[UIAlertAction actionWithTitle:@"Chiudi"
                                               style:UIAlertActionStyleCancel
                                             handler:nil]];

    UIPopoverPresentationController* popover = detail.popoverPresentationController;
    if (popover != nil) {
        UITableViewCell* cell = [tableView cellForRowAtIndexPath:indexPath];
        popover.sourceView = cell;
        popover.sourceRect = cell.bounds;
    }
    [self presentViewController:detail animated:YES completion:nil];
}

@end

NS_ASSUME_NONNULL_END
