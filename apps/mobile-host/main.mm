#import <UIKit/UIKit.h>

#import <Network/Network.h>
#import <ReplayKit/ReplayKit.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>

#include <dispatch/dispatch.h>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include <mosaic/exec/DebugJITProvider.h>
#include <mosaic/exec/NativeJITProvider.h>
#include <mosaic/exec/ScriptedRegions.h>
#include <mosaic/runtime/ApplicationRuntime.h>

namespace {

std::string_view architectureName(mosaic::loader::Architecture architecture) {
    if (architecture == mosaic::loader::Architecture::Arm64e) {
        return "arm64e";
    }
    return "arm64";
}

size_t countDisposition(const std::vector<mosaic::runtime::DependencyPlan>& dependencies,
                        mosaic::runtime::DependencyDisposition disposition) {
    size_t count = 0;
    for (const auto& dependency : dependencies) {
        if (dependency.disposition == disposition) {
            ++count;
        }
    }
    return count;
}

}  // namespace

@interface MOSAICExecutionOutcome : NSObject
@property(nonatomic, assign) BOOL ran;
@property(nonatomic, assign) BOOL needsJITActivation;
@property(nonatomic, copy) NSString* title;
@property(nonatomic, copy) NSString* message;
@end

@implementation MOSAICExecutionOutcome
@end

static NSString* const kHostBundleIdentifier = @"dev.mosaic.Mobile";
static NSString* const kAppexBundleIdentifier = @"dev.mosaic.Mobile.MosaicJIT";
static NSString* const kAppGroupIdentifier = @"group.dev.mosaic.shared";
static NSString* kLastJITState = @"";

static void ProbeRSDEndpoint(void (^completion)(NSString* result)) {
    nw_parameters_t parameters = nw_parameters_create_secure_tcp(
        NW_PARAMETERS_DISABLE_PROTOCOL, NW_PARAMETERS_DEFAULT_CONFIGURATION);
    nw_endpoint_t endpoint = nw_endpoint_create_host("10.7.0.1", "49152");
    if (!endpoint) {
        completion(@"endpoint non valido");
        return;
    }
    nw_connection_t connection =
        nw_connection_create(endpoint, parameters);
    if (!connection) {
        completion(@"connessione non creabile");
        return;
    }
    dispatch_semaphore_t semaphore = dispatch_semaphore_create(0);
    nw_connection_set_state_changed_handler(connection,
        ^(nw_connection_state_t state, nw_error_t error) {
        if (state == nw_connection_state_ready) {
            completion(@"raggiungibile ✓");
            dispatch_semaphore_signal(semaphore);
        } else if (state == nw_connection_state_failed ||
                   state == nw_connection_state_cancelled) {
            completion(@"non raggiungibile ✗ (tunnel RSD assente)");
            dispatch_semaphore_signal(semaphore);
        }
    });
    nw_connection_start(connection);
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(4 * NSEC_PER_SEC)),
                   dispatch_get_global_queue(QOS_CLASS_DEFAULT, 0), ^{
        if (dispatch_semaphore_wait(semaphore, DISPATCH_TIME_NOW) == 0) {
            return;
        }
        nw_connection_cancel(connection);
        completion(@"timeout: tunnel RSD assente");
    });
}

static MOSAICExecutionOutcome* RunGuestExecution(NSString* bundlePath, BOOL jitConfirmed) {
    MOSAICExecutionOutcome* outcome = [[MOSAICExecutionOutcome alloc] init];

    std::shared_ptr<mosaic::exec::ExecutionProvider> provider =
        std::make_shared<mosaic::exec::NativeJITProvider>();
    if (mosaic::exec::debuggerAttached()) {
        auto debugProvider = std::make_shared<mosaic::exec::DebugJITProvider>();
        debugProvider->setScriptedRegionsEnabled(false);
        provider = debugProvider;
    } else if (!provider->isAvailable()) {
        if (!jitConfirmed) {
            outcome.needsJITActivation = YES;
            outcome.title = @"Attivazione JIT richiesta";
            outcome.message =
                @"Su questo dispositivo l'esecuzione del codice guest richiede l'attivazione "
                 "JIT tramite debugger.\n\nAvvia la trasmissione MosaicJIT: l'esecuzione "
                 "partirà automaticamente appena il debugger è agganciato.";
            return outcome;
        }
        auto debugProvider = std::make_shared<mosaic::exec::DebugJITProvider>();
        if (!debugProvider->isAvailable()) {
            outcome.needsJITActivation = YES;
            outcome.title = @"JIT non disponibile";
            outcome.message =
                @"L'app non risulta firmata con get-task-allow: reinstalla usando il "
                 "provisioning di sviluppo.";
            return outcome;
        }
        if ([kLastJITState isEqualToString:@"attached-noscript"]) {
            debugProvider->setScriptedRegionsEnabled(false);
        }
        provider = debugProvider;
    }

    mosaic::runtime::ApplicationRuntime runtime(provider);
    mosaic::runtime::LaunchPlan plan;
    const std::string path(bundlePath.fileSystemRepresentation);
    const auto preflightStatus = runtime.preflight(path, plan);
    if (!preflightStatus) {
        outcome.ran = NO;
        outcome.title = @"Preflight non riuscito";
        outcome.message = [NSString stringWithFormat:@"%s", preflightStatus.message.c_str()];
        return outcome;
    }

    NSMutableString* header = [NSMutableString string];
    [header appendFormat:@"%@ (%s)\n",
                [NSString stringWithUTF8String:plan.application.displayName.c_str()],
                architectureName(plan.mainImage.architecture)];
    [header appendFormat:@"Dipendenze: %zu forward, %zu compat, %zu guest\n",
                countDisposition(plan.dependencies,
                                 mosaic::runtime::DependencyDisposition::HostForward),
                countDisposition(plan.dependencies,
                                 mosaic::runtime::DependencyDisposition::CompatibilityLayer),
                countDisposition(plan.dependencies,
                                 mosaic::runtime::DependencyDisposition::GuestImage)];

    mosaic::runtime::ExecutionResult execution;
    const auto status = runtime.executeMain(path, {}, execution);
    if (!status) {
        outcome.ran = NO;
        outcome.title = @"Esecuzione interrotta";
        outcome.message =
            [[header stringByAppendingString:@"\n"]
                stringByAppendingString:[NSString stringWithFormat:@"%s",
                                              status.message.c_str()]];
        return outcome;
    }

    outcome.ran = YES;
    outcome.title = @"Guest terminato";
    NSMutableString* summary = [NSMutableString stringWithString:header];
    [summary appendFormat:@"\nFixup applicati: %zu\n", execution.fixupCount];
    [summary appendFormat:@"Initializer: %zu • Terminators: %zu\n",
                execution.initializerCount, execution.terminatorCount];
    [summary appendFormat:@"ObjC: %zu classi, %zu metodi, %zu selettori\n",
                execution.objectiveCClassCount, execution.objectiveCMethodCount,
                execution.selectorCount];
    [summary appendFormat:@"Immagini guest: %zu • Exit code: %d",
                execution.guestImageCount, execution.exitCode];
    outcome.message = summary;
    return outcome;
}

#pragma mark - Library model

@interface MOSAICLibraryEntry : NSObject
@property(nonatomic, copy) NSString* entryID;
@property(nonatomic, copy) NSString* name;
@property(nonatomic, copy, nullable) NSString* bundleIdentifier;
@property(nonatomic, copy, nullable) NSString* version;
@property(nonatomic, copy) NSString* executablePath;
@property(nonatomic, copy) NSString* relativePath;
@property(nonatomic, strong) NSDate* importedAt;
@property(nonatomic, strong, nullable) NSDate* lastLaunchAt;
@end

@implementation MOSAICLibraryEntry
@end

@interface MOSAICLibraryManager : NSObject
@property(nonatomic, readonly) NSArray<MOSAICLibraryEntry*>* apps;
@property(nonatomic, readonly) BOOL pairingInstalled;
+ (instancetype)sharedManager;
- (void)reload;
- (NSURL*)applicationsDirectory;
- (MOSAICLibraryEntry*)importAppBundleAtURL:(NSURL*)url error:(NSError**)error;
- (void)removeEntry:(MOSAICLibraryEntry*)entry;
- (void)markLaunched:(MOSAICLibraryEntry*)entry;
- (BOOL)importPairingFileAtURL:(NSURL*)url error:(NSError**)error;
@end

static NSString* const kPairingRelativePath = @"StikJIT/pairingFile.plist";

@implementation MOSAICLibraryManager {
    NSMutableArray<MOSAICLibraryEntry*>* _apps;
}

+ (instancetype)sharedManager {
    static MOSAICLibraryManager* manager;
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        manager = [[MOSAICLibraryManager alloc] init];
        [manager reload];
    });
    return manager;
}

- (NSURL*)documentsDirectory {
    return [NSFileManager.defaultManager URLsForDirectory:NSDocumentDirectory
                                                inDomains:NSUserDomainMask]
        .firstObject;
}

- (NSURL*)applicationsDirectory {
    return [self.documentsDirectory URLByAppendingPathComponent:@"Applications"];
}

- (NSURL*)indexURL {
    return [self.applicationsDirectory URLByAppendingPathComponent:@".library.json"];
}

- (NSURL*)pairingURL {
    return [self.documentsDirectory URLByAppendingPathComponent:kPairingRelativePath];
}

- (BOOL)pairingInstalled {
    return [NSFileManager.defaultManager fileExistsAtPath:self.pairingURL.path];
}

- (NSArray<MOSAICLibraryEntry*>*)apps {
    return [_apps copy];
}

- (NSDateFormatter*)isoFormatter {
    NSDateFormatter* formatter = [[NSDateFormatter alloc] init];
    formatter.dateFormat = @"yyyy-MM-dd'T'HH:mm:ss'Z'";
    formatter.timeZone = [NSTimeZone timeZoneWithAbbreviation:@"UTC"];
    formatter.locale = [NSLocale localeWithLocaleIdentifier:@"en_US_POSIX"];
    return formatter;
}

- (void)reload {
    _apps = [NSMutableArray array];
    NSData* data = [NSData dataWithContentsOfFile:self.indexURL.path];
    if (!data) {
        return;
    }
    NSError* parseError = nil;
    NSArray* json = [NSJSONSerialization JSONObjectWithData:data options:0 error:&parseError];
    if (![json isKindOfClass:[NSArray class]]) {
        return;
    }
    NSDateFormatter* formatter = [self isoFormatter];
    for (NSDictionary* item in json) {
        if (![item isKindOfClass:[NSDictionary class]]) {
            continue;
        }
        MOSAICLibraryEntry* entry = [[MOSAICLibraryEntry alloc] init];
        entry.entryID = item[@"id"];
        entry.name = item[@"name"];
        entry.bundleIdentifier = item[@"bundleIdentifier"];
        entry.version = item[@"version"];
        entry.executablePath = item[@"executablePath"];
        entry.relativePath = item[@"relativePath"];
        entry.importedAt = [formatter dateFromString:item[@"importedAt"]];
        entry.lastLaunchAt = [formatter dateFromString:item[@"lastLaunchAt"]];
        if (entry.entryID && entry.name && entry.relativePath) {
            [_apps addObject:entry];
        }
    }
}

- (void)save {
    NSDateFormatter* formatter = [self isoFormatter];
    NSMutableArray* json = [NSMutableArray array];
    for (MOSAICLibraryEntry* entry in _apps) {
        NSMutableDictionary* item = [NSMutableDictionary dictionary];
        item[@"id"] = entry.entryID;
        item[@"name"] = entry.name;
        if (entry.bundleIdentifier) {
            item[@"bundleIdentifier"] = entry.bundleIdentifier;
        }
        if (entry.version) {
            item[@"version"] = entry.version;
        }
        item[@"executablePath"] = entry.executablePath;
        item[@"relativePath"] = entry.relativePath;
        item[@"importedAt"] = [formatter stringFromDate:entry.importedAt];
        if (entry.lastLaunchAt) {
            item[@"lastLaunchAt"] = [formatter stringFromDate:entry.lastLaunchAt];
        }
        [json addObject:item];
    }
    NSError* writeError = nil;
    NSData* data =
        [NSJSONSerialization dataWithJSONObject:json
                                        options:NSJSONWritingPrettyPrinted
                                          error:&writeError];
    if (!data || writeError) {
        return;
    }
    [NSFileManager.defaultManager createDirectoryAtURL:self.applicationsDirectory
                           withIntermediateDirectories:YES
                                            attributes:nil
                                                 error:nil];
    [data writeToFile:self.indexURL.path options:NSDataWritingAtomic error:nil];
}

- (MOSAICLibraryEntry*)importAppBundleAtURL:(NSURL*)url error:(NSError**)error {
    BOOL scoped = [url startAccessingSecurityScopedResource];
    @try {
        NSURL* infoPlistURL = [url URLByAppendingPathComponent:@"Contents/Info.plist"];
        NSDictionary* info = [NSDictionary dictionaryWithContentsOfURL:infoPlistURL];
        NSString* executableName = info[@"CFBundleExecutable"];
        if (!info || !executableName) {
            if (error != nullptr) {
                *error = [NSError errorWithDomain:@"dev.mosaic.library" code:2 userInfo:@{
                    NSLocalizedDescriptionKey :
                        @"Non è un bundle macOS valido (manca Contents/Info.plist o "
                         "CFBundleExecutable)."
                }];
            }
            return nil;
        }
        NSString* executableRelative =
            [@"Contents/MacOS/" stringByAppendingString:executableName];
        NSString* executableAbsolute =
            [url.path stringByAppendingPathComponent:executableRelative];
        if (![NSFileManager.defaultManager fileExistsAtPath:executableAbsolute]) {
            if (error != nullptr) {
                *error = [NSError errorWithDomain:@"dev.mosaic.library" code:3 userInfo:@{
                    NSLocalizedDescriptionKey : @"Eseguibile principale mancante in Contents/MacOS."
                }];
            }
            return nil;
        }

        [NSFileManager.defaultManager createDirectoryAtURL:self.applicationsDirectory
                               withIntermediateDirectories:YES
                                                attributes:nil
                                                     error:nil];
        NSString* bundleName = url.lastPathComponent ?: @"Guest.app";
        NSURL* destination =
            [self.applicationsDirectory URLByAppendingPathComponent:bundleName];
        if ([NSFileManager.defaultManager fileExistsAtPath:destination.path]) {
            [NSFileManager.defaultManager removeItemAtURL:destination error:nil];
        }
        NSError* copyError = nil;
        if (![NSFileManager.defaultManager copyItemAtURL:url toURL:destination
                                                   error:&copyError]) {
            if (error != nullptr) {
                *error = copyError;
            }
            return nil;
        }

        MOSAICLibraryEntry* entry = [[MOSAICLibraryEntry alloc] init];
        entry.entryID = [[NSUUID UUID] UUIDString];
        NSString* displayName = info[@"CFBundleName"];
        if (displayName.length == 0) {
            displayName = info[@"CFBundleDisplayName"];
        }
        if (displayName.length == 0) {
            displayName = [bundleName stringByDeletingPathExtension];
        }
        entry.name = displayName;
        entry.bundleIdentifier = info[@"CFBundleIdentifier"];
        entry.version = info[@"CFBundleShortVersionString"];
        entry.executablePath = executableRelative;
        entry.relativePath = bundleName;
        entry.importedAt = [NSDate date];

        [_apps addObject:entry];
        [self save];
        return entry;
    } @finally {
        if (scoped) {
            [url stopAccessingSecurityScopedResource];
        }
    }
}

- (void)removeEntry:(MOSAICLibraryEntry*)entry {
    NSURL* bundleURL =
        [self.applicationsDirectory URLByAppendingPathComponent:entry.relativePath];
    [NSFileManager.defaultManager removeItemAtURL:bundleURL error:nil];
    [_apps removeObject:entry];
    [self save];
}

- (void)markLaunched:(MOSAICLibraryEntry*)entry {
    entry.lastLaunchAt = [NSDate date];
    [self save];
}

- (BOOL)importPairingFileAtURL:(NSURL*)url error:(NSError**)error {
    BOOL scoped = [url startAccessingSecurityScopedResource];
    @try {
        NSData* data = [NSData dataWithContentsOfURL:url];
        if (!data) {
            if (error != nullptr) {
                *error = [NSError errorWithDomain:@"dev.mosaic.library" code:4 userInfo:@{
                    NSLocalizedDescriptionKey : @"Impossibile leggere il file di pairing."
                }];
            }
            return NO;
        }
        NSURL* directory = self.pairingURL.URLByDeletingLastPathComponent;
        [NSFileManager.defaultManager createDirectoryAtURL:directory
                               withIntermediateDirectories:YES
                                                attributes:nil
                                                     error:nil];
        NSURL* temporary = [directory URLByAppendingPathComponent:@".pairingFile.tmp"];
        [data writeToURL:temporary options:NSDataWritingAtomic error:error];
        [NSFileManager.defaultManager removeItemAtURL:self.pairingURL error:nil];
        NSError* replaceError = nil;
        BOOL moved = [NSFileManager.defaultManager moveItemAtURL:temporary
                                                           toURL:self.pairingURL
                                                           error:&replaceError];
        if (!moved) {
            [NSFileManager.defaultManager removeItemAtURL:temporary error:nil];
            if (error != nullptr) {
                *error = replaceError;
            }
            return NO;
        }
        return YES;
    } @finally {
        if (scoped) {
            [url stopAccessingSecurityScopedResource];
        }
    }
}

@end

#pragma mark - Home controller

@interface MosaicHomeController : UIViewController <
    UITableViewDataSource, UITableViewDelegate, UIDocumentPickerDelegate>
@property(nonatomic, strong) UITableView* tableView;
@property(nonatomic, strong) NSMutableArray<MOSAICLibraryEntry*>* entries;
@property(nonatomic, strong) MOSAICLibraryEntry* pendingEntry;
@property(nonatomic, assign) int pendingHostPID;
@property(nonatomic, strong) UILabel* jitStatusLabel;
@property(nonatomic, strong) dispatch_source_t jitPoller;
@property(nonatomic, strong) UIView* jitHeaderView;
@property(nonatomic, strong) UILabel* jitHeaderValue;
@property(nonatomic, strong) UIButton* jitHeaderButton;
@property(nonatomic, copy) NSString* jitHeaderMode;
@property(nonatomic, assign) BOOL executing;
@end

@implementation MosaicHomeController

- (void)viewDidLoad {
    [super viewDidLoad];
    self.view.backgroundColor = UIColor.systemBackgroundColor;
    self.title = @"Mosaic";

    self.entries = [NSMutableArray array];

    self.tableView = [[UITableView alloc] initWithFrame:CGRectZero
                                                  style:UITableViewStyleInsetGrouped];
    self.tableView.translatesAutoresizingMaskIntoConstraints = NO;
    self.tableView.dataSource = self;
    self.tableView.delegate = self;
    self.tableView.rowHeight = UITableViewAutomaticDimension;
    self.tableView.estimatedRowHeight = 60.0;
    [self.view addSubview:self.tableView];

    [NSLayoutConstraint activateConstraints:@[
        [self.tableView.topAnchor constraintEqualToAnchor:self.view.safeAreaLayoutGuide.topAnchor],
        [self.tableView.bottomAnchor constraintEqualToAnchor:self.view.bottomAnchor],
        [self.tableView.leadingAnchor constraintEqualToAnchor:self.view.leadingAnchor],
        [self.tableView.trailingAnchor constraintEqualToAnchor:self.view.trailingAnchor],
    ]];

    UIBarButtonItem* addButton =
        [[UIBarButtonItem alloc] initWithBarButtonSystemItem:UIBarButtonSystemItemAdd
                                                      target:self
                                                      action:@selector(addApplicationTapped)];
    UIBarButtonItem* settingsButton = [[UIBarButtonItem alloc]
        initWithImage:[UIImage systemImageNamed:@"gearshape"]
                style:UIBarButtonItemStylePlain
               target:self
               action:@selector(openSettings)];
    self.navigationItem.rightBarButtonItems = @[ addButton, settingsButton ];

    self.jitHeaderView = [[UIView alloc] initWithFrame:CGRectMake(0, 0, 500, 58)];
    self.jitHeaderView.backgroundColor = UIColor.secondarySystemGroupedBackgroundColor;

    UILabel* titleLabel = [[UILabel alloc] initWithFrame:CGRectMake(16, 10, 80, 20)];
    titleLabel.text = @"JIT";
    titleLabel.font = [UIFont boldSystemFontOfSize:15];
    [self.jitHeaderView addSubview:titleLabel];

    self.jitHeaderValue = [[UILabel alloc] initWithFrame:CGRectMake(96, 12, 220, 20)];
    self.jitHeaderValue.font = [UIFont systemFontOfSize:14];
    self.jitHeaderValue.textAlignment = NSTextAlignmentRight;
    self.jitHeaderValue.autoresizingMask = UIViewAutoresizingFlexibleWidth;
    self.jitHeaderValue.frame = CGRectMake(96, 12, 380, 20);
    [self.jitHeaderView addSubview:self.jitHeaderValue];

    self.jitHeaderButton = [UIButton buttonWithType:UIButtonTypeSystem];
    self.jitHeaderButton.frame = CGRectMake(486, 13, 0, 0);
    self.jitHeaderButton.titleLabel.font = [UIFont boldSystemFontOfSize:14];
    self.jitHeaderButton.layer.cornerRadius = 8;
    [self.jitHeaderButton addTarget:self
                             action:@selector(jitHeaderTapped)
                   forControlEvents:UIControlEventTouchUpInside];
    [self.jitHeaderView addSubview:self.jitHeaderButton];

    self.tableView.tableHeaderView = self.jitHeaderView;

    [self refreshJITHeader];
    [self reloadData];
}

- (void)refreshJITHeader {
    std::shared_ptr<mosaic::exec::ExecutionProvider> native =
        std::make_shared<mosaic::exec::NativeJITProvider>();

    NSString* text;
    UIColor* color;
    NSString* buttonTitle;
    NSString* mode;

    if (native->isAvailable()) {
        text = @"Nativo";
        color = UIColor.systemGreenColor;
        buttonTitle = @"Dettagli";
        mode = @"native";
    } else if (mosaic::exec::debuggerAttached()) {
        text = @"Attivo per questa sessione";
        color = UIColor.systemGreenColor;
        buttonTitle = @"Pronto ✓";
        mode = @"active";
    } else if (!MOSAICLibraryManager.sharedManager.pairingInstalled) {
        text = @"Pairing mancante";
        color = UIColor.systemRedColor;
        buttonTitle = @"Configura";
        mode = @"pairing";
    } else {
        text = @"Da attivare";
        color = UIColor.systemOrangeColor;
        buttonTitle = @"Attiva";
        mode = @"activate";
    }

    self.jitHeaderValue.text = text;
    self.jitHeaderValue.textColor = color;
    self.jitHeaderMode = mode;

    [self.jitHeaderButton setTitle:buttonTitle forState:UIControlStateNormal];
    self.jitHeaderButton.backgroundColor =
        [mode isEqualToString:@"activate"] ? UIColor.systemBlueColor
                                           : UIColor.tertiarySystemFillColor;
    [self.jitHeaderButton setTitleColor:
        [mode isEqualToString:@"activate"] ? UIColor.whiteColor
                                           : UIColor.labelColor
                            forState:UIControlStateNormal];

    CGSize fit = [self.jitHeaderButton sizeThatFits:CGSizeMake(200, 32)];
    CGFloat buttonWidth = MAX(88, ceil(fit.width) + 24);
    CGFloat headerWidth = self.jitHeaderView.bounds.size.width > 0
                              ? self.jitHeaderView.bounds.size.width
                              : 500;
    self.jitHeaderButton.frame =
        CGRectMake(headerWidth - buttonWidth - 16, 13, buttonWidth, 32);

    self.jitHeaderValue.frame =
        CGRectMake(96, 17, headerWidth - buttonWidth - 130, 20);
}

- (void)jitHeaderTapped {
    if ([self.jitHeaderMode isEqualToString:@"activate"]) {
        [self presentJITActivationScreenForEntry:nil];
    } else if ([self.jitHeaderMode isEqualToString:@"pairing"]) {
        [self openSettings];
    } else {
        NSString* message = [self.jitHeaderMode isEqualToString:@"native"]
            ? @"Su Mac il JIT nativo è disponibile: nessuna attivazione necessaria."
            : @"Il JIT è già attivo per questa sessione: puoi eseguire le app guest.";
        UIAlertController* alert = [UIAlertController
            alertControllerWithTitle:@"Stato JIT"
                             message:message
                      preferredStyle:UIAlertControllerStyleAlert];
        [alert addAction:[UIAlertAction actionWithTitle:@"OK"
                                                  style:UIAlertActionStyleCancel
                                                handler:nil]];
        [self presentViewController:alert animated:YES completion:nil];
    }
}
- (void)viewWillAppear:(BOOL)animated {
    [super viewWillAppear:animated];
    [self refreshJITHeader];
    [self reloadData];
}

- (void)reloadData {
    [self.entries removeAllObjects];
    [self.entries addObjectsFromArray:MOSAICLibraryManager.sharedManager.apps];
    [self.tableView reloadData];
}

- (NSInteger)numberOfSectionsInTableView:(UITableView*)tableView {
    return 1;
}

- (NSInteger)tableView:(UITableView*)tableView numberOfRowsInSection:(NSInteger)section {
    return (NSInteger)self.entries.count;
}

- (NSString*)tableView:(UITableView*)tableView titleForHeaderInSection:(NSInteger)section {
    return @"Applicazioni macOS";
}

- (NSString*)tableView:(UITableView*)tableView titleForFooterInSection:(NSInteger)section {
    if (self.entries.count == 0) {
        return @"Nessuna applicazione installata. Usa + per importare un bundle .app "
                "macOS da File.";
    }
    return nil;
}

- (UITableViewCell*)tableView:(UITableView*)tableView
        cellForRowAtIndexPath:(NSIndexPath*)indexPath {
    static NSString* cellID = @"Cell";
    UITableViewCell* cell = [tableView dequeueReusableCellWithIdentifier:cellID];
    if (!cell) {
        cell = [[UITableViewCell alloc] initWithStyle:UITableViewCellStyleSubtitle
                                      reuseIdentifier:cellID];
    }
    MOSAICLibraryEntry* entry = self.entries[indexPath.row];
    cell.textLabel.text = entry.name;
    NSString* versionLabel = entry.version.length > 0 ? entry.version : @"—";
    NSString* bundleLabel = entry.bundleIdentifier ?: @"bundle sconosciuto";
    cell.detailTextLabel.text =
        [NSString stringWithFormat:@"%@ • v%@", bundleLabel, versionLabel];
    cell.imageView.image = [UIImage systemImageNamed:@"app.badge"];
    cell.accessoryType = UITableViewCellAccessoryNone;
    cell.accessoryView = nil;

    UIButton* launch = [UIButton buttonWithType:UIButtonTypeSystem];
    [launch setTitle:@"Avvia" forState:UIControlStateNormal];
    launch.frame = CGRectMake(0, 0, 72, 32);
    launch.layer.cornerRadius = 8;
    launch.backgroundColor = [UIColor systemBlueColor];
    [launch setTitleColor:UIColor.whiteColor forState:UIControlStateNormal];
    launch.tag = indexPath.row;
    [launch addTarget:self
               action:@selector(launchTapped:)
     forControlEvents:UIControlEventTouchUpInside];
    cell.accessoryView = launch;
    return cell;
}

- (UISwipeActionsConfiguration*)tableView:(UITableView*)tableView
    trailingSwipeActionsConfigurationForRowAtIndexPath:(NSIndexPath*)indexPath {
    MOSAICLibraryEntry* entry = self.entries[indexPath.row];
    UIContextualAction* remove =
        [UIContextualAction contextualActionWithStyle:UIContextualActionStyleDestructive
                                                title:@"Elimina"
                                              handler:^(UIContextualAction* action,
                                                          UIView* sourceView,
                                                          void (^completion)(BOOL)) {
            (void)action;
            (void)sourceView;
            [MOSAICLibraryManager.sharedManager removeEntry:entry];
            [self.entries removeObjectAtIndex:indexPath.row];
            [tableView deleteRowsAtIndexPaths:@[ indexPath ]
                             withRowAnimation:UITableViewRowAnimationAutomatic];
            completion(YES);
        }];
    UISwipeActionsConfiguration* configuration =
        [UISwipeActionsConfiguration configurationWithActions:@[ remove ]];
    configuration.performsFirstActionWithFullSwipe = YES;
    return configuration;
}

- (void)addApplicationTapped {
    NSMutableArray<UTType*>* types =
        [NSMutableArray arrayWithObject:UTTypeApplicationBundle];
    [types addObjectsFromArray:@[ UTTypeFolder, UTTypeContent ]];
    UIDocumentPickerViewController* picker =
        [[UIDocumentPickerViewController alloc] initForOpeningContentTypes:types];
    picker.delegate = self;
    picker.allowsMultipleSelection = NO;
    [self presentViewController:picker animated:YES completion:nil];
}

- (void)openSettings {
    Class settingsClass = NSClassFromString(@"MosaicSettingsController");
    UIViewController* controller = [[settingsClass alloc] init];
    [self.navigationController pushViewController:controller animated:YES];
}

- (void)documentPicker:(UIDocumentPickerViewController*)controller
    didPickDocumentsAtURLs:(NSArray<NSURL*>*)urls {
    NSURL* url = urls.firstObject;
    if (!url) {
        return;
    }
    NSError* error = nil;
    MOSAICLibraryEntry* entry =
        [MOSAICLibraryManager.sharedManager importAppBundleAtURL:url error:&error];
    if (!entry) {
        UIAlertController* failure = [UIAlertController
            alertControllerWithTitle:@"Import non riuscito"
                             message:error.localizedDescription ?: @"errore sconosciuto"
                      preferredStyle:UIAlertControllerStyleAlert];
        [failure addAction:[UIAlertAction actionWithTitle:@"OK"
                                                    style:UIAlertActionStyleCancel
                                                  handler:nil]];
        [self presentViewController:failure animated:YES completion:nil];
        return;
    }
    [self.entries addObject:entry];
    [self.tableView reloadData];
}

- (void)documentPickerWasCancelled:(UIDocumentPickerViewController*)controller {
}

- (void)launchTapped:(UIButton*)sender {
    if (self.executing) {
        return;
    }
    NSInteger row = sender.tag;
    if (row >= (NSInteger)self.entries.count) {
        return;
    }
    self.executing = YES;
    [self runExecutionForEntry:self.entries[row] jitConfirmed:NO];
}

- (void)runExecutionForEntry:(MOSAICLibraryEntry*)entry
                jitConfirmed:(BOOL)jitConfirmed {
    [MOSAICLibraryManager.sharedManager markLaunched:entry];
    NSURL* bundleURL =
        [MOSAICLibraryManager.sharedManager.applicationsDirectory
            URLByAppendingPathComponent:entry.relativePath];

    UIAlertController* progress = [UIAlertController
        alertControllerWithTitle:@"Runtime Mosaic"
                          message:[NSString stringWithFormat:@"Esecuzione di %@...", entry.name]
                   preferredStyle:UIAlertControllerStyleAlert];
    [self presentViewController:progress animated:YES completion:nil];

    int hostPID = getpid();
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
        MOSAICExecutionOutcome* outcome = RunGuestExecution(bundleURL.path, jitConfirmed);
        dispatch_async(dispatch_get_main_queue(), ^{
            [progress dismissViewControllerAnimated:YES completion:^{
                [self handleOutcome:outcome entry:entry hostPID:hostPID];
            }];
        });
    });
}

- (void)handleOutcome:(MOSAICExecutionOutcome*)outcome
                 entry:(MOSAICLibraryEntry*)entry
               hostPID:(int)hostPID {
    self.executing = NO;
    if (!outcome.needsJITActivation) {
        UIAlertController* alert = [UIAlertController
            alertControllerWithTitle:outcome.title
                             message:outcome.message
                      preferredStyle:UIAlertControllerStyleAlert];
        [alert addAction:[UIAlertAction actionWithTitle:@"Chiudi"
                                                  style:UIAlertActionStyleCancel
                                                handler:nil]];
        [self presentViewController:alert animated:YES completion:nil];
        return;
    }
    [self presentJITActivationScreenForEntry:entry];
}

- (void)presentJITActivationScreenForEntry:(MOSAICLibraryEntry*)entry {
    self.pendingEntry = entry;

    NSFileManager* fileManager = NSFileManager.defaultManager;
    NSURL* groupContainer =
        [fileManager containerURLForSecurityApplicationGroupIdentifier:kAppGroupIdentifier];
    if (!groupContainer) {
        UIAlertController* failure = [UIAlertController
            alertControllerWithTitle:@"App Group non disponibile"
                             message:@"Impossibile accedere al contenitore condiviso "
                                      "con MosaicJIT."
                      preferredStyle:UIAlertControllerStyleAlert];
        [failure addAction:[UIAlertAction actionWithTitle:@"OK"
                                                    style:UIAlertActionStyleCancel
                                                  handler:nil]];
        [self presentViewController:failure animated:YES completion:nil];
        return;
    }

    [fileManager removeItemAtPath:
                    [groupContainer.path stringByAppendingPathComponent:@"jit-status.json"]
                              error:nil];

    NSDictionary* request = @{
        @"protocolVersion" : @1,
        @"targetPID" : @((unsigned long long)getpid()),
        @"requestID" : @((unsigned long long)[[NSDate date] timeIntervalSince1970]),
    };
    NSData* json =
        [NSJSONSerialization dataWithJSONObject:request options:0 error:nil];
    NSString* requestPath =
        [groupContainer.path stringByAppendingPathComponent:@"jit-request.json"];
    [json writeToFile:requestPath atomically:YES];

    NSString* pairingSource = MOSAICLibraryManager.sharedManager.pairingURL.path;
    if ([fileManager fileExistsAtPath:pairingSource]) {
        NSString* pairingDestination =
            [groupContainer.path stringByAppendingPathComponent:@"pairingFile.plist"];
        [fileManager removeItemAtPath:pairingDestination error:nil];
        [fileManager copyItemAtPath:pairingSource toPath:pairingDestination error:nil];
    }

    UIViewController* activationScreen = [[UIViewController alloc] init];
    activationScreen.view.backgroundColor = UIColor.systemBackgroundColor;
    activationScreen.title = @"Attivazione JIT";

    UILabel* instructions = [[UILabel alloc] initWithFrame:CGRectZero];
    instructions.text =
        @"Tocca il bottone rosso e conferma: iOS lo presenta come \"trasmissione\", ma "
         "non registra nulla — serve solo ad avviare il processo MosaicJIT.\n\n"
         "Appena il debugger è agganciato all'app, l'esecuzione del guest partirà "
         "automaticamente.";
    instructions.numberOfLines = 0;
    instructions.font = [UIFont systemFontOfSize:14];
    instructions.textColor = UIColor.secondaryLabelColor;
    instructions.translatesAutoresizingMaskIntoConstraints = NO;
    [activationScreen.view addSubview:instructions];

    RPSystemBroadcastPickerView* pickerView =
        [[RPSystemBroadcastPickerView alloc] initWithFrame:CGRectMake(0, 0, 220, 60)];
    pickerView.preferredExtension = kAppexBundleIdentifier;
    pickerView.showsMicrophoneButton = NO;
    pickerView.tintColor = UIColor.systemRedColor;
    pickerView.translatesAutoresizingMaskIntoConstraints = NO;
    [activationScreen.view addSubview:pickerView];

    self.jitStatusLabel = [[UILabel alloc] initWithFrame:CGRectZero];
    self.jitStatusLabel.text = @"In attesa della trasmissione…";
    self.jitStatusLabel.numberOfLines = 0;
    self.jitStatusLabel.font = [UIFont systemFontOfSize:13];
    self.jitStatusLabel.textColor = UIColor.secondaryLabelColor;
    self.jitStatusLabel.textAlignment = NSTextAlignmentCenter;
    self.jitStatusLabel.translatesAutoresizingMaskIntoConstraints = NO;
    [activationScreen.view addSubview:self.jitStatusLabel];

    [NSLayoutConstraint activateConstraints:@[
        [instructions.topAnchor constraintEqualToAnchor:activationScreen.view.safeAreaLayoutGuide.topAnchor
                                               constant:24],
        [instructions.leadingAnchor constraintEqualToAnchor:activationScreen.view.leadingAnchor
                                                   constant:24],
        [instructions.trailingAnchor constraintEqualToAnchor:activationScreen.view.trailingAnchor
                                                    constant:-24],
        [pickerView.centerXAnchor constraintEqualToAnchor:activationScreen.view.centerXAnchor],
        [pickerView.topAnchor constraintEqualToAnchor:instructions.bottomAnchor constant:32],
        [pickerView.widthAnchor constraintEqualToConstant:220],
        [pickerView.heightAnchor constraintEqualToConstant:60],
        [self.jitStatusLabel.topAnchor constraintEqualToAnchor:pickerView.bottomAnchor
                                                      constant:24],
        [self.jitStatusLabel.leadingAnchor constraintEqualToAnchor:activationScreen.view.leadingAnchor
                                                          constant:24],
        [self.jitStatusLabel.trailingAnchor constraintEqualToAnchor:activationScreen.view.trailingAnchor
                                                           constant:-24],
    ]];

    activationScreen.navigationItem.leftBarButtonItem = [[UIBarButtonItem alloc]
        initWithTitle:@"Annulla"
                style:UIBarButtonItemStylePlain
               target:self
               action:@selector(cancelJITActivation)];

    UINavigationController* navigation =
        [[UINavigationController alloc] initWithRootViewController:activationScreen];
    [self presentViewController:navigation animated:YES completion:^{
        [self startJITStatusPolling];
    }];
}

- (NSURL*)jitGroupContainer {
    return [NSFileManager.defaultManager
        containerURLForSecurityApplicationGroupIdentifier:kAppGroupIdentifier];
}

- (NSDictionary*)readJITStatus {
    NSURL* statusURL =
        [self.jitGroupContainer URLByAppendingPathComponent:@"jit-status.json"];
    NSData* data = [NSData dataWithContentsOfFile:statusURL.path];
    if (!data) {
        return nil;
    }
    return [NSJSONSerialization JSONObjectWithData:data options:0 error:nil];
}

- (NSString*)currentJITState {
    return [self readJITStatus][@"state"];
}

- (void)startJITStatusPolling {
    dispatch_source_t timer = dispatch_source_create(
        DISPATCH_SOURCE_TYPE_TIMER, 0, 0, dispatch_get_main_queue());
    dispatch_source_set_timer(timer, dispatch_walltime(NULL, 0), 0.4 * NSEC_PER_SEC,
                              0.1 * NSEC_PER_SEC);
    __weak MosaicHomeController* weakSelf = self;
    dispatch_source_set_event_handler(timer, ^{
        NSDictionary* status = [weakSelf readJITStatus];
        NSString* state = status[@"state"] ?: @"";
        if ([state isEqualToString:@"attached"] ||
            [state isEqualToString:@"attached-noscript"] ||
            [state isEqualToString:@"done"]) {
            kLastJITState = state;
            [weakSelf stopJITStatusPolling];
            MOSAICLibraryEntry* entry = weakSelf.pendingEntry;
            weakSelf.pendingEntry = nil;
            [weakSelf dismissViewControllerAnimated:YES completion:^{
                [weakSelf refreshJITHeader];
                if (entry) {
                    [weakSelf runExecutionForEntry:entry jitConfirmed:YES];
                }
            }];
            return;
        }
        if ([state isEqualToString:@"error"]) {
            [weakSelf stopJITStatusPolling];
            UIAlertController* alert = [UIAlertController
                alertControllerWithTitle:@"Attivazione JIT fallita"
                                 message:status[@"detail"] ?: @"errore sconosciuto"
                          preferredStyle:UIAlertControllerStyleAlert];
            [alert addAction:[UIAlertAction actionWithTitle:@"OK"
                                                      style:UIAlertActionStyleCancel
                                                    handler:nil]];
            [weakSelf dismissViewControllerAnimated:YES completion:^{
                [weakSelf refreshJITHeader];
                [weakSelf presentViewController:alert animated:YES completion:nil];
            }];
            return;
        }
        if ([state isEqualToString:@"preparing"]) {
            NSString* detail = status[@"detail"];
            weakSelf.jitStatusLabel.text =
                detail.length > 0 ? detail : @"Preparazione in corso…";
        }
    });
    self.jitPoller = timer;
    dispatch_resume(timer);

    __weak MosaicHomeController* weakSelf2 = self;
    dispatch_after(
        dispatch_time(DISPATCH_TIME_NOW, (int64_t)(600 * NSEC_PER_SEC)),
        dispatch_get_main_queue(), ^{
            if (weakSelf2.jitPoller) {
                [weakSelf2 stopJITStatusPolling];
                UIAlertController* timeout = [UIAlertController
                    alertControllerWithTitle:@"Timeout attivazione"
                                     message:@"Nessuna attivazione ricevuta entro 10 minuti."
                              preferredStyle:UIAlertControllerStyleAlert];
                [timeout addAction:[UIAlertAction actionWithTitle:@"OK"
                                                            style:UIAlertActionStyleCancel
                                                          handler:nil]];
                [weakSelf2 presentViewController:timeout animated:YES completion:nil];
            }
        });
}

- (void)stopJITStatusPolling {
    if (self.jitPoller) {
        dispatch_source_cancel(self.jitPoller);
        self.jitPoller = nil;
    }
}

- (void)cancelJITActivation {
    [self stopJITStatusPolling];
    [self dismissViewControllerAnimated:YES completion:nil];
}

@end

#pragma mark - Settings

@interface MosaicSettingsController : UIViewController <
    UITableViewDataSource, UITableViewDelegate, UIDocumentPickerDelegate>
@property(nonatomic, strong) UITableView* tableView;
@property(nonatomic, copy) NSString* rsdProbeResult;
@property(nonatomic, assign) BOOL rsdProbed;
@end

@implementation MosaicSettingsController

- (void)viewDidLoad {
    [super viewDidLoad];
    self.view.backgroundColor = UIColor.systemBackgroundColor;
    self.title = @"Impostazioni";

    self.tableView = [[UITableView alloc] initWithFrame:CGRectZero
                                                 style:UITableViewStyleInsetGrouped];
    self.tableView.translatesAutoresizingMaskIntoConstraints = NO;
    self.tableView.dataSource = self;
    self.tableView.delegate = self;
    [self.view addSubview:self.tableView];

    [NSLayoutConstraint activateConstraints:@[
        [self.tableView.topAnchor constraintEqualToAnchor:self.view.safeAreaLayoutGuide.topAnchor],
        [self.tableView.bottomAnchor constraintEqualToAnchor:self.view.bottomAnchor],
        [self.tableView.leadingAnchor constraintEqualToAnchor:self.view.leadingAnchor],
        [self.tableView.trailingAnchor constraintEqualToAnchor:self.view.trailingAnchor],
    ]];
}

- (NSInteger)numberOfSectionsInTableView:(UITableView*)tableView {
    return 2;
}

- (NSString*)tableView:(UITableView*)tableView titleForHeaderInSection:(NSInteger)section {
    return section == 0 ? @"JIT e pairing" : @"Informazioni";
}

- (NSInteger)tableView:(UITableView*)tableView numberOfRowsInSection:(NSInteger)section {
    if (section == 0) {
        return MOSAICLibraryManager.sharedManager.pairingInstalled ? 2 : 1;
    }
    return 3;
}

- (UITableViewCell*)tableView:(UITableView*)tableView
        cellForRowAtIndexPath:(NSIndexPath*)indexPath {
    static NSString* cellID = @"SettingsCell";
    UITableViewCell* cell = [tableView dequeueReusableCellWithIdentifier:cellID];
    if (!cell) {
        cell = [[UITableViewCell alloc] initWithStyle:UITableViewCellStyleValue1
                                      reuseIdentifier:cellID];
    }
    cell.accessoryView = nil;
    cell.accessoryType = UITableViewCellAccessoryNone;
    if (indexPath.section == 0) {
        if (indexPath.row == 0) {
            BOOL paired = MOSAICLibraryManager.sharedManager.pairingInstalled;
            cell.textLabel.text = @"File di pairing";
            cell.detailTextLabel.text = paired ? @"Configurato" : @"Non configurato";
            cell.detailTextLabel.textColor =
                paired ? UIColor.systemGreenColor : UIColor.systemOrangeColor;
            cell.imageView.image =
                [UIImage systemImageNamed:paired ? @"key.fill" : @"key.slash"];
            cell.imageView.tintColor =
                paired ? UIColor.systemGreenColor : UIColor.systemOrangeColor;
            cell.accessoryType = UITableViewCellAccessoryDisclosureIndicator;
        } else {
            cell.textLabel.text = @"Rimuovi pairing";
            cell.textLabel.textColor = UIColor.systemRedColor;
            cell.imageView.image = [UIImage systemImageNamed:@"trash"];
            cell.imageView.tintColor = UIColor.systemRedColor;
        }
    } else {
        if (indexPath.row == 0) {
            cell.textLabel.text = @"Bundle";
            cell.detailTextLabel.text = kHostBundleIdentifier;
        } else if (indexPath.row == 1) {
            std::shared_ptr<mosaic::exec::ExecutionProvider> native =
                std::make_shared<mosaic::exec::NativeJITProvider>();
            std::shared_ptr<mosaic::exec::ExecutionProvider> debug =
                std::make_shared<mosaic::exec::DebugJITProvider>();
            NSString* providerLabel = native->isAvailable() ? @"Nativo"
                                     : debug->isAvailable() ? @"Esterno richiesto"
                                                            : @"Non disponibile";
            cell.textLabel.text = @"Provider di esecuzione";
            cell.detailTextLabel.text = providerLabel;
            cell.detailTextLabel.adjustsFontSizeToFitWidth = YES;
        } else {
            cell.textLabel.text = @"Tunnel RSD";
            if (!self.rsdProbed) {
                self.rsdProbed = YES;
                self.rsdProbeResult = @"probe in corso…";
                __weak MosaicSettingsController* weakSelf = self;
                ProbeRSDEndpoint(^(NSString* result) {
                    dispatch_async(dispatch_get_main_queue(), ^{
                        weakSelf.rsdProbeResult = result;
                        NSIndexPath* path =
                            [NSIndexPath indexPathForRow:2 inSection:1];
                        [weakSelf.tableView reloadRowsAtIndexPaths:@[ path ]
                                                  withRowAnimation:UITableViewRowAnimationNone];
                    });
                });
            }
            cell.detailTextLabel.text = self.rsdProbeResult ?: @"—";
            cell.detailTextLabel.adjustsFontSizeToFitWidth = YES;
        }
    }
    return cell;
}

- (void)tableView:(UITableView*)tableView didSelectRowAtIndexPath:(NSIndexPath*)indexPath {
    [tableView deselectRowAtIndexPath:indexPath animated:YES];
    if (indexPath.section == 0 && indexPath.row == 0) {
        UIDocumentPickerViewController* picker =
            [[UIDocumentPickerViewController alloc]
                initForOpeningContentTypes:@[ UTTypePropertyList, UTTypeData ]];
        picker.delegate = self;
        picker.allowsMultipleSelection = NO;
        [self presentViewController:picker animated:YES completion:nil];
        return;
    }
    if (indexPath.section == 0 && indexPath.row == 1) {
        NSURL* pairingURL = [MOSAICLibraryManager.sharedManager.documentsDirectory
            URLByAppendingPathComponent:kPairingRelativePath];
        [NSFileManager.defaultManager removeItemAtURL:pairingURL error:nil];
        [self.tableView reloadData];
    }
}

- (void)documentPicker:(UIDocumentPickerViewController*)controller
    didPickDocumentsAtURLs:(NSArray<NSURL*>*)urls {
    NSURL* url = urls.firstObject;
    if (!url) {
        return;
    }
    NSError* error = nil;
    BOOL ok = [MOSAICLibraryManager.sharedManager importPairingFileAtURL:url error:&error];
    UIAlertController* alert =
        [UIAlertController alertControllerWithTitle:ok ? @"Pairing aggiornato"
                                                       : @"Import non riuscito"
                                            message:error.localizedDescription
                                     preferredStyle:UIAlertControllerStyleAlert];
    [alert addAction:[UIAlertAction actionWithTitle:@"OK"
                                              style:UIAlertActionStyleCancel
                                            handler:nil]];
    [self presentViewController:alert animated:YES completion:nil];
    [self.tableView reloadData];
}

- (void)documentPickerWasCancelled:(UIDocumentPickerViewController*)controller {
}

@end

#pragma mark - Scene lifecycle

@interface MosaicMobileSceneDelegate : UIResponder <UIWindowSceneDelegate>
@property(nonatomic, strong) UIWindow* mainWindow;
@end

@implementation MosaicMobileSceneDelegate

- (void)scene:(UIScene*)scene
    willConnectToSession:(UISceneSession*)session
                 options:(UISceneConnectionOptions*)options {
    (void)session;
    (void)options;
    if (![scene isKindOfClass:[UIWindowScene class]]) {
        return;
    }
    UIWindowScene* windowScene = (UIWindowScene*)scene;

    self.mainWindow = [[UIWindow alloc] initWithWindowScene:windowScene];
    self.mainWindow.rootViewController =
        [[UINavigationController alloc]
            initWithRootViewController:[[MosaicHomeController alloc] init]];
    [self.mainWindow makeKeyAndVisible];
}

@end

int main(int argc, char* argv[]) {
    @autoreleasepool {
        NSString* delegateClassName = NSStringFromClass([MosaicMobileSceneDelegate class]);
        return UIApplicationMain(argc, argv, nil, delegateClassName);
    }
}
