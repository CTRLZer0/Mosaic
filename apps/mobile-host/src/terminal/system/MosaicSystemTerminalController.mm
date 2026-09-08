/*
 * Mosaic — native system terminal.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: first-class desktop terminal over CommandRuntime and Mosaic VFS.
 * Changelog:
 * - 2026-09-07: use the full Mosaic VFS root and the configurable guest home.
 * - 2026-08-29: provide a bounded HTTPS curl bootstrap until the full package is ACTIVE.
 * - 2026-08-29: bootstrap ACTIVE runtime/tool packages into the terminal registry.
 * - 2026-08-29: replace the bottom command field with native inline terminal editing.
 * - 2026-08-29: confine the shell root to the curated writable /Files mount.
 * - 2026-08-28: initial implementation.
 */
#import "MosaicSystemTerminalController.h"
#import "MosaicMobile-Swift.h"

#import "MosaicRuntimeUpdateService.h"
#import "MosaicClipboardHistory.h"
#import "MosaicBrowserService.h"
#import "MosaicInstalledExecutableLauncher.h"
#import "MosaicKeyboardAccessoryView.h"
#import "MosaicKeyboardPreferences.h"
#import "MosaicLogManager.h"
#import "MosaicLocalization.h"
#import "MosaicTerminalPreferences.h"
#import "MosaicToolchainManager.h"
#import "MosaicVirtualFileSystem.h"

#include <mosaic/process/CommandRuntime.h>
#include <mosaic/runtime/RuntimeBootstrap.h>
#include <mosaic/runtime/RuntimePackageStore.h>
#include <mosaic/runtime/UserlandRuntime.h>

#include <algorithm>
#include <chrono>
#include <memory>
#include <mutex>
#include <string>

NS_ASSUME_NONNULL_BEGIN

static constexpr NSUInteger kBootstrapCurlMaximumBytes = 16 * 1024 * 1024;

static NSString* MOSAICTerminalLogAppName(void) {
    NSString* localized = MOSAICL(@"system_app.terminal");
    return localized.length > 0 ? localized : @"Mosaic Terminal";
}

static NSString* MOSAICBeginTerminalLogSession(NSString* command, NSString* cwd, NSString* source) {
    MOSAICLogManager* manager = MOSAICLogManager.sharedManager;
    NSString* logID = [manager beginSessionForApp:MOSAICTerminalLogAppName()
                                        appVersion:nil
                                  bundleIdentifier:@"dev.mosaic.terminal"];
    [manager appendLine:[NSString stringWithFormat:@"[info] [cli] source=%@ cwd=%@",
                         source.length > 0 ? source : @"interactive",
                         cwd.length > 0 ? cwd : @"/"]
              toSession:logID];
    [manager appendLine:[NSString stringWithFormat:@"[info] [cli] command=%@", command ?: @""]
              toSession:logID];
    return logID;
}

static void MOSAICAppendTerminalLogText(NSString* text, NSString* channel, NSString* logID) {
    if (text.length == 0 || logID.length == 0) return;
    MOSAICLogManager* manager = MOSAICLogManager.sharedManager;
    NSArray<NSString*>* lines = [text componentsSeparatedByCharactersInSet:NSCharacterSet.newlineCharacterSet];
    for (NSString* line in lines) {
        if (line.length == 0) continue;
        [manager appendLine:[NSString stringWithFormat:@"[%@] %@", channel, line] toSession:logID];
    }
}

static void MOSAICFinishTerminalLogSession(NSString* logID, NSString* stdoutText,
                                           NSString* stderrText, NSInteger exitCode) {
    if (logID.length == 0) return;
    MOSAICAppendTerminalLogText(stdoutText, @"stdout", logID);
    MOSAICAppendTerminalLogText(stderrText, @"stderr", logID);
    NSString* statusLine = exitCode == 0
        ? @"[info] [cli] exit=0"
        : [NSString stringWithFormat:@"[error] [cli] exit=%ld", (long)exitCode];
    [MOSAICLogManager.sharedManager appendLine:statusLine toSession:logID];
    [MOSAICLogManager.sharedManager endSession:logID
                                         outcome:[NSString stringWithFormat:@"Exit %ld", (long)exitCode]];
}

static std::filesystem::path MOSAICTerminalRuntimeStoreRoot(void) {
    NSURL* root = MOSAICRuntimePackageStoreRootURL();
    return std::filesystem::path(root.path.fileSystemRepresentation ?: "");
}

static std::string MOSAICTerminalRuntimeFingerprint(mosaic::runtime::RuntimePackageStore& store) {
    std::vector<std::string> packageIDs = store.packageIDs();
    std::sort(packageIDs.begin(), packageIDs.end());
    std::string fingerprint;
    for (const std::string& packageID : packageIDs) {
        const auto version = store.activeVersion(packageID);
        if (!version.has_value()) continue;
        fingerprint += packageID;
        fingerprint.push_back('@');
        fingerprint += *version;
        fingerprint.push_back('\n');
    }
    return fingerprint;
}

static mosaic::process::CommandResult MOSAICBootstrapCurl(
    const std::vector<std::string>& arguments,
    mosaic::process::CommandEnvironment& environment,
    std::string_view standardInput) {
    (void)environment;
    (void)standardInput;
    mosaic::process::CommandResult result;
    bool failOnHTTPError = false;
    bool silent = false;
    bool showError = false;
    NSString* userAgent = @"curl/mosaic-bootstrap";
    std::string urlText;

    auto usage = [&](std::string message) {
        result.exitCode = 2;
        result.stderrText = "curl: " + std::move(message) + "\n";
        return result;
    };

    for (size_t index = 1; index < arguments.size(); ++index) {
        const std::string& argument = arguments[index];
        if (argument == "--") {
            if (++index >= arguments.size()) return usage("missing URL");
            if (!urlText.empty()) return usage("bootstrap supports one URL");
            urlText = arguments[index];
            if (index + 1 != arguments.size()) return usage("bootstrap supports one URL");
            break;
        }
        if (argument == "--fail" || argument == "--fail-with-body") {
            failOnHTTPError = true;
            continue;
        }
        if (argument == "--silent") { silent = true; continue; }
        if (argument == "--show-error") { showError = true; continue; }
        if (argument == "--location" || argument == "--compressed") continue;
        if (argument == "--user-agent" || argument == "-A") {
            if (++index >= arguments.size()) return usage("missing user-agent value");
            userAgent = [NSString stringWithUTF8String:arguments[index].c_str()] ?: @"curl/mosaic-bootstrap";
            continue;
        }
        if (argument.size() > 1 && argument[0] == '-' && argument[1] != '-') {
            for (size_t flag = 1; flag < argument.size(); ++flag) {
                switch (argument[flag]) {
                    case 'f': failOnHTTPError = true; break;
                    case 's': silent = true; break;
                    case 'S': showError = true; break;
                    case 'L': break;  // NSURLSession follows redirects by default.
                    default: return usage("unsupported bootstrap option -" + std::string(1, argument[flag]));
                }
            }
            continue;
        }
        if (!argument.empty() && argument[0] == '-') {
            return usage("unsupported bootstrap option " + argument);
        }
        if (!urlText.empty()) return usage("bootstrap supports one URL");
        urlText = argument;
    }

    if (urlText.empty()) return usage("missing URL");
    NSString* urlString = [NSString stringWithUTF8String:urlText.c_str()];
    NSURL* url = urlString != nil ? [NSURL URLWithString:urlString] : nil;
    NSString* scheme = url.scheme.lowercaseString;
    if (url == nil || (!([scheme isEqualToString:@"https"] || [scheme isEqualToString:@"http"]))) {
        return usage("bootstrap accepts only HTTP(S) URLs");
    }

    NSMutableURLRequest* request = [NSMutableURLRequest requestWithURL:url];
    request.HTTPMethod = @"GET";
    request.timeoutInterval = 60.0;
    [request setValue:userAgent forHTTPHeaderField:@"User-Agent"];

    NSURLSessionConfiguration* configuration = NSURLSessionConfiguration.ephemeralSessionConfiguration;
    configuration.timeoutIntervalForRequest = 60.0;
    configuration.timeoutIntervalForResource = 120.0;
    configuration.requestCachePolicy = NSURLRequestReloadIgnoringLocalCacheData;
    NSURLSession* session = [NSURLSession sessionWithConfiguration:configuration];

    dispatch_semaphore_t semaphore = dispatch_semaphore_create(0);
    __block NSData* responseData = nil;
    __block NSHTTPURLResponse* httpResponse = nil;
    __block NSError* requestError = nil;
    NSURLSessionDataTask* task = [session dataTaskWithRequest:request
        completionHandler:^(NSData* data, NSURLResponse* response, NSError* error) {
        responseData = data;
        if ([response isKindOfClass:NSHTTPURLResponse.class]) httpResponse = (NSHTTPURLResponse*)response;
        requestError = error;
        dispatch_semaphore_signal(semaphore);
    }];
    [task resume];
    dispatch_semaphore_wait(semaphore, DISPATCH_TIME_FOREVER);
    [session finishTasksAndInvalidate];

    auto appendNetworkError = [&](NSString* message) {
        if (!silent || showError) {
            result.stderrText = "curl: ";
            result.stderrText += message.UTF8String ?: "request failed";
            result.stderrText.push_back('\n');
        }
    };

    if (requestError != nil) {
        result.exitCode = requestError.code == NSURLErrorTimedOut ? 28 : 7;
        appendNetworkError(requestError.localizedDescription ?: @"request failed");
        return result;
    }
    if (responseData.length > kBootstrapCurlMaximumBytes) {
        result.exitCode = 63;
        appendNetworkError(@"bootstrap response exceeds 16 MiB limit");
        return result;
    }
    if (failOnHTTPError && httpResponse.statusCode >= 400) {
        result.exitCode = 22;
        appendNetworkError([NSString stringWithFormat:@"HTTP %ld", (long)httpResponse.statusCode]);
        return result;
    }
    if (responseData.length > 0) {
        result.stdoutText.assign(static_cast<const char*>(responseData.bytes), responseData.length);
    }
    return result;
}


static mosaic::process::CommandResult MOSAICOpenBrowserTool(
    const std::vector<std::string>& arguments,
    mosaic::process::CommandEnvironment& environment,
    std::string_view standardInput) {
    (void)environment;
    (void)standardInput;
    mosaic::process::CommandResult result;
    NSMutableArray<NSURL*>* urls = [NSMutableArray array];
    BOOL optionMode = YES;
    for (size_t index = 1; index < arguments.size(); ++index) {
        const std::string& argument = arguments[index];
        if (optionMode && argument == "--") { optionMode = NO; continue; }
        if (optionMode && (argument == "-g" || argument == "-n" || argument == "-j")) continue;
        if (optionMode && (argument == "-a" || argument == "-b")) {
            if (index + 1 < arguments.size()) ++index;  // Browser selection is owned by Mosaic.
            continue;
        }
        NSString* value = [NSString stringWithUTF8String:argument.c_str()];
        NSURL* url = value.length > 0 ? [NSURL URLWithString:value] : nil;
        NSString* scheme = url.scheme.lowercaseString;
        if (url == nil || (!([scheme isEqualToString:@"http"] || [scheme isEqualToString:@"https"]))) {
            result.exitCode = 1;
            result.stderrText = "open: Mosaic browser currently accepts HTTP(S) URLs\n";
            return result;
        }
        [urls addObject:url];
    }
    if (urls.count == 0) {
        result.exitCode = 2;
        result.stderrText = "usage: open [options] <http(s) URL>\n";
        return result;
    }
    for (NSURL* url in urls) {
        if (![MosaicBrowserService.sharedService openURL:url]) {
            result.exitCode = 1;
            result.stderrText = "open: unable to present Mosaic browser\n";
            return result;
        }
    }
    return result;
}

static void MOSAICInstallTerminalHostTools(mosaic::runtime::UserlandRuntimeHost& host) {
    if (!host.toolRegistry()->supports("open")) {
        host.installTool("open", MOSAICOpenBrowserTool,
                         "open HTTP(S) URLs using the selected Mosaic browser backend");
    }
}

class MOSAICTerminalDisplayFilter final {
public:
    std::string consume(std::string_view bytes) {
        std::string visible;
        visible.reserve(bytes.size());
        for (char c : bytes) {
            if (!candidate_.empty()) {
                candidate_.push_back(c);
                if (c == '\n') {
                    if (!hide(candidate_)) visible += candidate_;
                    candidate_.clear();
                    lineStart_ = true;
                } else if (!couldBeDiagnostic(candidate_)) {
                    visible += candidate_;
                    candidate_.clear();
                    lineStart_ = false;
                }
                continue;
            }
            if (lineStart_ && c == '[') {
                candidate_.assign(1, c);
                continue;
            }
            visible.push_back(c);
            lineStart_ = c == '\n';
        }
        return visible;
    }

    std::string flush() {
        std::string visible;
        if (!candidate_.empty() && !hide(candidate_)) visible.swap(candidate_);
        candidate_.clear();
        return visible;
    }

private:
    static bool starts(std::string_view value, std::string_view prefix) {
        return value.size() >= prefix.size() && value.substr(0, prefix.size()) == prefix;
    }
    static bool prefixOf(std::string_view partial, std::string_view full) {
        return partial.size() <= full.size() && full.substr(0, partial.size()) == partial;
    }
    static bool contains(std::string_view value, std::string_view token) {
        return value.find(token) != std::string_view::npos;
    }
    static bool couldBeDiagnostic(std::string_view line) {
        static constexpr std::string_view prefixes[] = {
            "[MosaicDynamicLoad]", "[MosaicSys]", "[MosaicRunner]", "[MosaicSandbox]", "[MosaicPTY]"
        };
        for (auto prefix : prefixes) if (prefixOf(line, prefix) || starts(line, prefix)) return true;
        return false;
    }
    static bool hide(std::string_view line) {
        if (starts(line, "[MosaicDynamicLoad]")) return true;
        if (starts(line, "[MosaicSandbox]")) return false;
        if (starts(line, "[MosaicPTY]")) return !contains(line, "fail") && !contains(line, "error");
        if (starts(line, "[MosaicRunner]")) {
            return !contains(line, "fatal") && !contains(line, "runner error") && !contains(line, "guest fault");
        }
        if (starts(line, "[MosaicSys]")) {
            return !contains(line, "target load failed") && !contains(line, "has no main") &&
                   !contains(line, "rejected") && !contains(line, "fatal");
        }
        return false;
    }
    bool lineStart_ = true;
    std::string candidate_;
};

@interface MosaicSystemTerminalController () <MosaicTerminalSurfaceHost> {
    mosaic::process::CommandLimits _limits;
    std::unique_ptr<mosaic::runtime::UserlandRuntimeHost> _runtimeHost;
    std::unique_ptr<mosaic::process::CommandRuntime> _runtime;
    std::shared_ptr<mosaic::process::ExecutableLauncher> _executableLauncher;
    mosaic::process::CommandEnvironment _environment;
    std::string _runtimePackageFingerprint;
    std::mutex _terminalTransportMutex;
    mosaic::process::InteractiveTerminalSession::InputWriter _terminalInputWriter;
    mosaic::process::InteractiveTerminalSession::ResizeWriter _terminalResizeWriter;
}
@property(nonatomic, strong) MosaicTerminalSurface* terminalSurface;
@property(nonatomic, strong) UIView* terminalView;
@property(nonatomic, strong, nullable) MosaicKeyboardAccessoryView* keyboardAccessory;
@property(nonatomic, strong) dispatch_queue_t executionQueue;
@property(nonatomic, strong) NSMutableArray<NSString*>* history;
@property(nonatomic, assign) NSInteger historyIndex;
@property(nonatomic, strong) NSMutableString* commandBuffer;
@property(nonatomic, assign) NSUInteger commandCursor;
@property(nonatomic, copy) NSString* promptText;
@property(nonatomic, assign) NSInteger terminalColumns;
@property(nonatomic, assign) NSInteger terminalRows;
@property(nonatomic, assign) BOOL commandRunning;
@property(nonatomic, assign) BOOL pendingGuestIdentityRefresh;
- (void)insertKeyboardAccessoryText:(NSString*)text;
@end

@implementation MosaicSystemTerminalController

- (void)reloadInstalledRuntimePackagesIfNeeded {
    mosaic::runtime::RuntimePackageStore store(MOSAICTerminalRuntimeStoreRoot());
    const auto prepareStatus = store.prepare();
    if (!prepareStatus) {
        if (_runtime == nullptr) {
            _runtimeHost = std::make_unique<mosaic::runtime::UserlandRuntimeHost>(_limits);
            if (_executableLauncher == nullptr) _executableLauncher = MOSAICCreateInstalledExecutableLauncher();
            _runtimeHost->setExecutableLauncher(_executableLauncher);
            _runtimeHost->installTool("curl", MOSAICBootstrapCurl,
                                      "temporary HTTPS bootstrap until curl package activation");
            MOSAICInstallTerminalHostTools(*_runtimeHost);
            _runtime = std::make_unique<mosaic::process::CommandRuntime>(
                _limits, _runtimeHost->toolRegistry(), _executableLauncher);
        }
        NSLog(@"[MosaicTerminal] runtime package store unavailable: %s",
              prepareStatus.message.c_str());
        return;
    }

    const std::string fingerprint = MOSAICTerminalRuntimeFingerprint(store);
    if (_runtime != nullptr && fingerprint == _runtimePackageFingerprint) return;

    auto host = std::make_unique<mosaic::runtime::UserlandRuntimeHost>(_limits);
    if (_executableLauncher == nullptr) _executableLauncher = MOSAICCreateInstalledExecutableLauncher();
    host->setExecutableLauncher(_executableLauncher);
    const auto bootstrap = mosaic::runtime::bootstrapActiveRuntimePackages(
        store, *host, "ios", "arm64");
    for (const auto& failure : bootstrap.failures) {
        NSLog(@"[MosaicTerminal] package bootstrap failed for %s: %s",
              failure.packageID.c_str(), failure.message.c_str());
    }

    // The fallback exists only while no full curl provider is ACTIVE. Once the
    // package manager activates curl, bootstrap registers the real adapter first
    // and this branch is skipped on the next fingerprint refresh.
    if (!host->toolRegistry()->supports("curl")) {
        host->installTool("curl", MOSAICBootstrapCurl,
                          "temporary HTTPS bootstrap until curl package activation");
    }
    MOSAICInstallTerminalHostTools(*host);

    // Destroy CommandRuntime first because it retains the registry owned by the
    // old host. Replacing the pair atomically on the serial terminal queue also
    // makes newly activated package versions visible without reopening the UI.
    _runtime.reset();
    _runtimeHost.reset();
    _runtimeHost = std::move(host);
    _runtime = std::make_unique<mosaic::process::CommandRuntime>(
        _limits, _runtimeHost->toolRegistry(), _executableLauncher);

    // Do not cache a fingerprint when one or more ACTIVE packages failed to
    // load. The next command retries bootstrap instead of permanently hiding a
    // provider until its version changes.
    _runtimePackageFingerprint = bootstrap.failures.empty() ? fingerprint : std::string{};
}

- (void)configureGuestEnvironmentResetCWD:(BOOL)resetCWD {
    MosaicVirtualFileSystem* vfs = MosaicVirtualFileSystem.sharedFileSystem;
    [vfs refreshGuestNamespace];

    _environment.root = std::filesystem::path(vfs.backingRootURL.path.UTF8String ?: "");
    if (resetCWD || _environment.cwd.empty()) {
        _environment.cwd = std::filesystem::path(vfs.guestHomeURL.path.UTF8String ?: "");
    }

    NSString* guestUsername = vfs.guestUsername.length > 0 ? vfs.guestUsername : MOSAICGuestUsername();
    NSString* guestHome = [@"/Users" stringByAppendingPathComponent:guestUsername];
    std::string guestHomeUTF8 = guestHome.UTF8String ?: "/Users/admin";

    _environment.variables.clear();
    _environment.variables["HOME"] = guestHomeUTF8;
    _environment.variables["PWD"] = guestHomeUTF8;
    _environment.variables["USER"] = guestUsername.UTF8String ?: "admin";
    _environment.variables["LOGNAME"] = guestUsername.UTF8String ?: "admin";
    _environment.variables["PATH"] =
        guestHomeUTF8 + "/.local/bin:" + guestHomeUTF8 + "/.opencode/bin:" +
        guestHomeUTF8 + "/.deno/bin:" + guestHomeUTF8 + "/.bun/bin:" +
        guestHomeUTF8 + "/.cargo/bin:" + guestHomeUTF8 + "/go/bin:" +
        "/usr/local/bin:/usr/bin:/bin:/usr/sbin:/sbin";
    _environment.variables["SHELL"] = "/bin/mosaic-sh";
    _environment.variables["TMPDIR"] = "/tmp";
    _environment.variables["TERM"] = "xterm-256color";
    _environment.variables["COLORTERM"] = "truecolor";
    _environment.variables["XDG_CONFIG_HOME"] = guestHomeUTF8 + "/.config";
    _environment.variables["XDG_CACHE_HOME"] = guestHomeUTF8 + "/.cache";
    _environment.variables["XDG_DATA_HOME"] = guestHomeUTF8 + "/.local/share";
    _environment.variables["XDG_STATE_HOME"] = guestHomeUTF8 + "/.local/state";
    _environment.variables["MOSAIC_VFS"] = "1";
    _environment.variables["MOSAIC_VFS_MOUNT"] = "/";
    _environment.variables["MOSAIC_GUEST_STANDARD_VFS"] = "1";

    const std::string guestCABundle = "/Files/.mosaic/ssl/ca-bundle.pem";
    _environment.variables["SSL_CERT_FILE"] = guestCABundle;
    _environment.variables["CODEX_CA_CERTIFICATE"] = guestCABundle;
    _environment.variables["NODE_EXTRA_CA_CERTS"] = guestCABundle;
    _environment.variables["REQUESTS_CA_BUNDLE"] = guestCABundle;
    _environment.variables["CURL_CA_BUNDLE"] = guestCABundle;
    _environment.variables["GIT_SSL_CAINFO"] = guestCABundle;
}

- (void)guestUsernameDidChange:(NSNotification*)notification {
    (void)notification;
    if (self.commandRunning) {
        self.pendingGuestIdentityRefresh = YES;
        return;
    }
    [self configureGuestEnvironmentResetCWD:YES];
    [self.terminalSurface feedText:@"\r\n"];
    [self appendPrompt];
}

- (void)applyPendingGuestIdentityRefreshIfNeeded {
    if (!self.pendingGuestIdentityRefresh || self.commandRunning) return;
    self.pendingGuestIdentityRefresh = NO;
    [self configureGuestEnvironmentResetCWD:YES];
}

- (void)viewDidLoad {
    [super viewDidLoad];
    self.view.backgroundColor = UIColor.blackColor;
    self.executionQueue = dispatch_queue_create("dev.mosaic.system-terminal", DISPATCH_QUEUE_SERIAL);
    self.history = [NSMutableArray array];
    self.historyIndex = -1;
    self.commandBuffer = [NSMutableString string];
    self.commandCursor = 0;
    self.promptText = @"";
    self.terminalColumns = 80;
    self.terminalRows = 24;
    self.commandRunning = NO;
    self.pendingGuestIdentityRefresh = NO;

    _limits.maxCommandBytes = 64 * 1024;
    _limits.maxInputBytes = 8 * 1024 * 1024;
    _limits.maxOutputBytes = 16 * 1024 * 1024;
    _limits.maxArguments = 512;
    _limits.maxCommands = 64;
    [self reloadInstalledRuntimePackagesIfNeeded];

    [self configureGuestEnvironmentResetCWD:YES];

    self.terminalSurface = [[MosaicTerminalSurface alloc] initWithFrame:CGRectZero];
    self.terminalSurface.host = self;
    self.terminalView = self.terminalSurface.view;
    self.terminalView.translatesAutoresizingMaskIntoConstraints = NO;
    self.terminalView.backgroundColor = UIColor.blackColor;
    [self.view addSubview:self.terminalView];
    [NSNotificationCenter.defaultCenter addObserver:self
                                           selector:@selector(keyboardPreferencesChanged:)
                                               name:MOSAICKeyboardPreferencesDidChangeNotification
                                             object:nil];
    [NSNotificationCenter.defaultCenter addObserver:self
                                           selector:@selector(browserDidDismiss:)
                                               name:MosaicBrowserDidDismissNotification
                                             object:MosaicBrowserService.sharedService];
    [NSNotificationCenter.defaultCenter addObserver:self
                                           selector:@selector(guestUsernameDidChange:)
                                               name:MOSAICTerminalUsernameDidChangeNotification
                                             object:nil];
    [self refreshKeyboardAccessory];

    NSLayoutConstraint* bottomConstraint = nil;
    if (@available(iOS 15.0, *)) {
        UIKeyboardLayoutGuide* keyboardGuide = self.view.keyboardLayoutGuide;
        keyboardGuide.followsUndockedKeyboard = YES;
        bottomConstraint = [self.terminalView.bottomAnchor
            constraintEqualToAnchor:keyboardGuide.topAnchor constant:-6.0];
    } else {
        bottomConstraint = [self.terminalView.bottomAnchor
            constraintEqualToAnchor:self.view.bottomAnchor constant:-6.0];
    }
    [NSLayoutConstraint activateConstraints:@[
        [self.terminalView.topAnchor constraintEqualToAnchor:self.view.topAnchor constant:6.0],
        [self.terminalView.leadingAnchor constraintEqualToAnchor:self.view.leadingAnchor constant:8.0],
        [self.terminalView.trailingAnchor constraintEqualToAnchor:self.view.trailingAnchor constant:-8.0],
        bottomConstraint,
    ]];

    [self appendPrompt];
}

- (void)viewDidLayoutSubviews {
    [super viewDidLayoutSubviews];
    // Custom Mosaic windows can be resized without recreating the controller.
    // Force SwiftTerm to recompute its cell grid from the actual content area;
    // its sizeChanged delegate then propagates cols/rows to the active VTTY.
    [self.terminalSurface synchronizeViewport];
}

- (void)viewDidAppear:(BOOL)animated {
    [super viewDidAppear:animated];
    [self focusInput];
}

- (void)dealloc {
    [NSNotificationCenter.defaultCenter removeObserver:self];
}

- (void)keyboardPreferencesChanged:(NSNotification*)notification {
    (void)notification;
    [self refreshKeyboardAccessory];
}

- (void)browserDidDismiss:(NSNotification*)notification {
    UIViewController* presenter = notification.userInfo[@"presenter"];
    if (presenter != nil && presenter != self) return;
    dispatch_async(dispatch_get_main_queue(), ^{
        [self focusInput];
        if (self.commandRunning) {
            mosaic::process::InteractiveTerminalSession::ResizeWriter writer;
            {
                std::lock_guard<std::mutex> lock(self->_terminalTransportMutex);
                writer = self->_terminalResizeWriter;
            }
            if (writer) writer((size_t)MAX(1, self.terminalColumns),
                               (size_t)MAX(1, self.terminalRows));
        }
    });
}

- (void)refreshKeyboardAccessory {
    if (!MOSAICKeyboardAccessoryEnabled()) {
        self.keyboardAccessory = nil;
        [self.terminalSurface setInputAccessoryView:nil];
        return;
    }
    if (self.keyboardAccessory == nil) {
        __weak __typeof__(self) weakSelf = self;
        self.keyboardAccessory = [[MosaicKeyboardAccessoryView alloc]
            initWithKeyHandler:^(NSString* identifier, NSUInteger keyCode,
                                 NSString* characters, NSUInteger modifiers) {
            [weakSelf handleKeyboardAccessoryIdentifier:identifier keyCode:keyCode
                                             characters:characters modifiers:modifiers];
        }];
    }
    [self.terminalSurface setInputAccessoryView:self.keyboardAccessory];
}

- (void)runCommandForAutomation:(NSString*)command
                     completion:(void (^)(NSString* stdoutText,
                                           NSString* stderrText,
                                           NSInteger exitCode))completion {
    [self loadViewIfNeeded];
    NSString* requestedCommand = [command copy];
    void (^runCommand)(void) = ^{
        [self reloadInstalledRuntimePackagesIfNeeded];
        NSString* logID = MOSAICBeginTerminalLogSession(
            requestedCommand, @"/", @"automation");
        mosaic::process::CommandResult result;
        auto previousProgressHandler = self->_environment.progressHandler;
        self->_environment.progressHandler = [logID](std::string_view line) {
            if (line.empty()) return;
            NSString* message = [[NSString alloc] initWithBytes:line.data()
                                                         length:line.size()
                                                       encoding:NSUTF8StringEncoding];
            MOSAICAppendTerminalLogText(message, @"runner", logID);
        };
        auto previousTerminalSession = self->_environment.terminalSession;
        const bool ptyAutomation = getenv("MOSAIC_AUTOTEST_TERMINAL_PTY") != NULL;
        auto ptyOutput = std::make_shared<std::string>();
        auto ptyOutputMutex = std::make_shared<std::mutex>();
        if (ptyAutomation) {
            auto terminalSession = std::make_shared<mosaic::process::InteractiveTerminalSession>();
            terminalSession->columns = 100;
            terminalSession->rows = 30;
            terminalSession->outputHandler = [ptyOutput, ptyOutputMutex](std::string_view bytes) {
                std::lock_guard<std::mutex> lock(*ptyOutputMutex);
                ptyOutput->append(bytes.data(), bytes.size());
            };
            self->_environment.terminalSession = std::move(terminalSession);
        }
        if (self->_runtime == nullptr) {
            result.exitCode = 74;
            result.stderrText = "terminal runtime unavailable";
        } else {
            result = self->_runtime->run(
                std::string(requestedCommand.UTF8String ?: ""), self->_environment);
        }
        self->_environment.progressHandler = std::move(previousProgressHandler);
        self->_environment.terminalSession = std::move(previousTerminalSession);
        if (ptyAutomation) {
            std::lock_guard<std::mutex> lock(*ptyOutputMutex);
            if (!ptyOutput->empty()) result.stdoutText = *ptyOutput;
        }

        NSString* stdoutText = result.stdoutText.empty()
            ? @""
            : [NSString stringWithUTF8String:result.stdoutText.c_str()] ?: @"";
        NSString* stderrText = result.stderrText.empty()
            ? @""
            : [NSString stringWithUTF8String:result.stderrText.c_str()] ?: @"";
        NSInteger exitCode = result.exitCode;
        MOSAICFinishTerminalLogSession(logID, stdoutText, stderrText, exitCode);
        dispatch_async(dispatch_get_main_queue(), ^{
            if (completion != nil) completion(stdoutText, stderrText, exitCode);
        });
    };
    dispatch_async(self.executionQueue, ^{
        if (getenv("MOSAIC_AUTOTEST_SKIP_BOOTSTRAP_REPAIR") != NULL) {
            runCommand();
            return;
        }

        [MosaicToolchainManager.sharedManager ensureBootstrapWithCompletion:^(NSError* error) {
            dispatch_async(self.executionQueue, ^{
                if (error != nil) {
                    NSLog(@"[MosaicTerminalAutomation] bootstrap repair failed: %@",
                          error.localizedDescription);
                }
                runCommand();
            });
        }];
    });
}

- (NSArray<UIKeyCommand*>* _Nullable)keyCommands {
    return @[
        [UIKeyCommand keyCommandWithInput:@"k" modifierFlags:UIKeyModifierCommand action:@selector(clearTranscript)],
        [UIKeyCommand keyCommandWithInput:UIKeyInputUpArrow modifierFlags:0 action:@selector(historyPrevious)],
        [UIKeyCommand keyCommandWithInput:UIKeyInputDownArrow modifierFlags:0 action:@selector(historyNext)],
        [UIKeyCommand keyCommandWithInput:@"l" modifierFlags:UIKeyModifierCommand action:@selector(focusInput)],
    ];
}

- (void)redrawCurrentCommand {
    if (self.commandRunning) return;
    NSString* prompt = self.promptText ?: @"";
    NSString* buffer = self.commandBuffer ?: @"";
    NSString* line = [NSString stringWithFormat:@"\r\x1b[2K%@%@", prompt, buffer];
    [self.terminalSurface feedText:line];
    NSUInteger tail = buffer.length > self.commandCursor ? buffer.length - self.commandCursor : 0;
    if (tail > 0) {
        [self.terminalSurface feedText:[NSString stringWithFormat:@"\x1b[%luD", (unsigned long)tail]];
    }
}

- (void)insertKeyboardAccessoryText:(NSString*)text {
    if (self.commandRunning || text.length == 0) return;
    NSUInteger cursor = MIN(self.commandCursor, self.commandBuffer.length);
    [self.commandBuffer insertString:text atIndex:cursor];
    self.commandCursor = cursor + text.length;
    [self redrawCurrentCommand];
}

- (NSUInteger)shellWordBoundaryFromPosition:(NSUInteger)position backward:(BOOL)backward {
    NSString* text = self.commandBuffer ?: @"";
    NSUInteger length = text.length;
    position = MIN(length, position);
    NSCharacterSet* whitespace = NSCharacterSet.whitespaceAndNewlineCharacterSet;
    if (backward) {
        while (position > 0 && [whitespace characterIsMember:[text characterAtIndex:position - 1]]) position -= 1;
        while (position > 0 && ![whitespace characterIsMember:[text characterAtIndex:position - 1]]) position -= 1;
        return position;
    }
    while (position < length && ![whitespace characterIsMember:[text characterAtIndex:position]]) position += 1;
    while (position < length && [whitespace characterIsMember:[text characterAtIndex:position]]) position += 1;
    return position;
}

- (void)deleteCommandBackward {
    if (self.commandRunning || self.commandCursor == 0 || self.commandBuffer.length == 0) return;
    NSRange range = [self.commandBuffer rangeOfComposedCharacterSequenceAtIndex:self.commandCursor - 1];
    [self.commandBuffer deleteCharactersInRange:range];
    self.commandCursor = range.location;
    [self redrawCurrentCommand];
}

- (void)deleteCommandForward {
    if (self.commandRunning || self.commandCursor >= self.commandBuffer.length) return;
    NSRange range = [self.commandBuffer rangeOfComposedCharacterSequenceAtIndex:self.commandCursor];
    [self.commandBuffer deleteCharactersInRange:range];
    [self redrawCurrentCommand];
}

- (BOOL)sendActivePTYData:(NSData*)data {
    if (data.length == 0) return NO;
    mosaic::process::InteractiveTerminalSession::InputWriter writer;
    {
        std::lock_guard<std::mutex> lock(_terminalTransportMutex);
        writer = _terminalInputWriter;
    }
    if (!writer) return NO;
    return writer(std::string_view((const char*)data.bytes, data.length));
}

- (BOOL)sendActivePTYText:(NSString*)text {
    NSData* data = [text dataUsingEncoding:NSUTF8StringEncoding];
    return data.length > 0 && [self sendActivePTYData:data];
}

- (void)handleKeyboardAccessoryIdentifier:(NSString*)identifier
                                  keyCode:(NSUInteger)keyCode
                               characters:(NSString*)characters
                                 modifiers:(NSUInteger)modifiers {
    (void)keyCode;
    if (self.commandRunning) {
        NSDictionary<NSString*, NSString*>* sequences = @{
            @"up": @"\x1b[A", @"down": @"\x1b[B", @"right": @"\x1b[C", @"left": @"\x1b[D",
            @"home": @"\x1b[H", @"end": @"\x1b[F", @"pageUp": @"\x1b[5~", @"pageDown": @"\x1b[6~",
            @"forwardDelete": @"\x1b[3~", @"escape": @"\x1b",
            @"control.c": @"\x03", @"control.d": @"\x04", @"control.z": @"\x1a", @"control.l": @"\x0c",
            @"control.a": @"\x01", @"control.e": @"\x05", @"control.k": @"\x0b", @"control.u": @"\x15", @"control.w": @"\x17",
            @"f1": @"\x1bOP", @"f2": @"\x1bOQ", @"f3": @"\x1bOR", @"f4": @"\x1bOS",
            @"f5": @"\x1b[15~", @"f6": @"\x1b[17~", @"f7": @"\x1b[18~", @"f8": @"\x1b[19~",
            @"f9": @"\x1b[20~", @"f10": @"\x1b[21~", @"f11": @"\x1b[23~", @"f12": @"\x1b[24~",
        };
        NSString* sequence = sequences[identifier];
        if (sequence.length > 0) { (void)[self sendActivePTYText:sequence]; return; }
        if (characters.length > 0) (void)[self sendActivePTYText:characters];
        return;
    }
    if ([identifier isEqualToString:@"up"]) { [self historyPrevious]; return; }
    if ([identifier isEqualToString:@"down"]) { [self historyNext]; return; }
    if ([identifier isEqualToString:@"control.l"]) { [self clearTranscript]; return; }
    if ([identifier isEqualToString:@"control.c"]) {
        [self.commandBuffer setString:@""];
        self.commandCursor = 0;
        [self.terminalSurface feedText:@"^C\r\n"];
        [self appendPrompt];
        return;
    }
    if ([identifier isEqualToString:@"control.a"] || [identifier isEqualToString:@"home"]) {
        self.commandCursor = 0;
        [self redrawCurrentCommand];
        return;
    }
    if ([identifier isEqualToString:@"control.e"] || [identifier isEqualToString:@"end"]) {
        self.commandCursor = self.commandBuffer.length;
        [self redrawCurrentCommand];
        return;
    }
    if ([identifier isEqualToString:@"control.u"]) {
        if (self.commandCursor > 0) {
            [self.commandBuffer deleteCharactersInRange:NSMakeRange(0, self.commandCursor)];
            self.commandCursor = 0;
            [self redrawCurrentCommand];
        }
        return;
    }
    if ([identifier isEqualToString:@"control.k"]) {
        if (self.commandCursor < self.commandBuffer.length) {
            [self.commandBuffer deleteCharactersInRange:NSMakeRange(
                self.commandCursor, self.commandBuffer.length - self.commandCursor)];
            [self redrawCurrentCommand];
        }
        return;
    }
    if ([identifier isEqualToString:@"control.w"]) {
        NSUInteger start = [self shellWordBoundaryFromPosition:self.commandCursor backward:YES];
        if (start < self.commandCursor) {
            [self.commandBuffer deleteCharactersInRange:NSMakeRange(start, self.commandCursor - start)];
            self.commandCursor = start;
            [self redrawCurrentCommand];
        }
        return;
    }
    if ([identifier isEqualToString:@"forwardDelete"]) { [self deleteCommandForward]; return; }
    if ([identifier isEqualToString:@"left"]) {
        if ((modifiers & (1UL << 19)) != 0) self.commandCursor = [self shellWordBoundaryFromPosition:self.commandCursor backward:YES];
        else if (self.commandCursor > 0) self.commandCursor -= 1;
        [self redrawCurrentCommand];
        return;
    }
    if ([identifier isEqualToString:@"right"]) {
        if ((modifiers & (1UL << 19)) != 0) self.commandCursor = [self shellWordBoundaryFromPosition:self.commandCursor backward:NO];
        else self.commandCursor = MIN(self.commandBuffer.length, self.commandCursor + 1);
        [self redrawCurrentCommand];
        return;
    }
    if ([identifier isEqualToString:@"pageUp"] || [identifier isEqualToString:@"pageDown"]) {
        CGFloat direction = [identifier isEqualToString:@"pageUp"] ? -1.0 : 1.0;
        [self.terminalSurface scrollPage:direction];
        return;
    }

    // Function/job-control keys become raw PTY input once an interactive
    // terminal session is attached. In shell-line mode, avoid inserting their
    // escape sequences into the command string.
    if ([identifier hasPrefix:@"f"] || [identifier isEqualToString:@"escape"] ||
        [identifier isEqualToString:@"control.d"] || [identifier isEqualToString:@"control.z"]) return;
    [self insertKeyboardAccessoryText:characters];
}

- (void)handleSwiftTermInputData:(NSData*)data {
    if (data.length == 0) return;
    if (self.commandRunning) {
        // Only an attached TTY owns keyboard input. Batch commands keep the
        // shell line frozen until completion instead of silently mutating it.
        (void)[self sendActivePTYData:data];
        return;
    }

    NSString* sequence = [[NSString alloc] initWithData:data encoding:NSUTF8StringEncoding];
    if ([sequence isEqualToString:@"\x1b[A"]) { [self historyPrevious]; return; }
    if ([sequence isEqualToString:@"\x1b[B"]) { [self historyNext]; return; }
    if ([sequence isEqualToString:@"\x1b[C"]) {
        self.commandCursor = MIN(self.commandBuffer.length, self.commandCursor + 1);
        [self redrawCurrentCommand]; return;
    }
    if ([sequence isEqualToString:@"\x1b[D"]) {
        if (self.commandCursor > 0) self.commandCursor -= 1;
        [self redrawCurrentCommand]; return;
    }
    if ([sequence isEqualToString:@"\x1b[H"] || [sequence isEqualToString:@"\x1bOH"]) {
        self.commandCursor = 0; [self redrawCurrentCommand]; return;
    }
    if ([sequence isEqualToString:@"\x1b[F"] || [sequence isEqualToString:@"\x1bOF"]) {
        self.commandCursor = self.commandBuffer.length; [self redrawCurrentCommand]; return;
    }
    if ([sequence isEqualToString:@"\x1b[3~"]) { [self deleteCommandForward]; return; }

    const uint8_t* bytes = (const uint8_t*)data.bytes;
    if (data.length == 1) {
        switch (bytes[0]) {
            case '\r': case '\n': [self submitCurrentCommand]; return;
            case 0x7f: case 0x08: [self deleteCommandBackward]; return;
            case 0x03:
                [self.commandBuffer setString:@""];
                self.commandCursor = 0;
                [self.terminalSurface feedText:@"^C\r\n"];
                [self appendPrompt];
                return;
            case 0x01: self.commandCursor = 0; [self redrawCurrentCommand]; return;
            case 0x05: self.commandCursor = self.commandBuffer.length; [self redrawCurrentCommand]; return;
            case 0x0c: [self clearTranscript]; return;
            default: break;
        }
    }

    if (sequence.length > 0 && [sequence rangeOfString:@"\x1b"].location == NSNotFound &&
        [sequence rangeOfCharacterFromSet:NSCharacterSet.newlineCharacterSet].location == NSNotFound) {
        [self insertKeyboardAccessoryText:sequence];
    }
}

#pragma mark - SwiftTerm host

- (void)mosaicTerminalSurface:(MosaicTerminalSurface*)terminal send:(NSData*)data {
    (void)terminal;
    [self handleSwiftTermInputData:data];
}

- (void)mosaicTerminalSurface:(MosaicTerminalSurface*)terminal
         resizedColumns:(NSInteger)columns rows:(NSInteger)rows {
    (void)terminal;
    self.terminalColumns = MAX(1, columns);
    self.terminalRows = MAX(1, rows);
    mosaic::process::InteractiveTerminalSession::ResizeWriter writer;
    {
        std::lock_guard<std::mutex> lock(_terminalTransportMutex);
        writer = _terminalResizeWriter;
    }
    if (self.commandRunning && writer) writer((size_t)self.terminalColumns, (size_t)self.terminalRows);
}

- (void)mosaicTerminalSurface:(MosaicTerminalSurface*)terminal setTitle:(NSString*)title {
    (void)terminal;
    if (title.length > 0) self.title = title;
}

- (void)mosaicTerminalSurface:(MosaicTerminalSurface*)terminal openLink:(NSString*)link {
    (void)terminal;
    NSURL* url = [NSURL URLWithString:link ?: @""];
    if (url != nil) [MosaicBrowserService.sharedService openURL:url fromPresenter:self];
}

- (void)mosaicTerminalSurface:(MosaicTerminalSurface*)terminal copyToClipboard:(NSData*)data {
    (void)terminal;
    NSString* text = [[NSString alloc] initWithData:data encoding:NSUTF8StringEncoding];
    if (text.length > 0) [MosaicClipboardHistory.sharedHistory useText:text];
}

- (NSData* _Nullable)mosaicTerminalSurfaceClipboardRead:(MosaicTerminalSurface*)terminal {
    (void)terminal;
    NSString* text = [MosaicClipboardHistory.sharedHistory currentTextUserInitiated];
    return text.length > 0 ? [text dataUsingEncoding:NSUTF8StringEncoding] : nil;
}

- (BOOL)canBecomeFirstResponder { return YES; }

- (void)focusInput {
    [self.terminalSurface focus];
}

- (NSString*)currentCommand {
    return [self.commandBuffer copy] ?: @"";
}

- (void)replaceCurrentCommand:(NSString*)command {
    if (self.commandRunning) return;
    [self.commandBuffer setString:command ?: @""];
    self.commandCursor = self.commandBuffer.length;
    [self redrawCurrentCommand];
}

- (void)historyPrevious {
    if (self.commandRunning || self.history.count == 0) return;
    if (self.historyIndex < 0) self.historyIndex = (NSInteger)self.history.count - 1;
    else self.historyIndex = MAX(0, self.historyIndex - 1);
    [self replaceCurrentCommand:self.history[(NSUInteger)self.historyIndex]];
}

- (void)historyNext {
    if (self.commandRunning || self.history.count == 0 || self.historyIndex < 0) return;
    self.historyIndex += 1;
    if (self.historyIndex >= (NSInteger)self.history.count) {
        self.historyIndex = -1;
        [self replaceCurrentCommand:@""];
        return;
    }
    [self replaceCurrentCommand:self.history[(NSUInteger)self.historyIndex]];
}

- (void)clearTranscript {
    NSString* command = self.commandRunning ? @"" : [self currentCommand];
    [self.terminalSurface feedText:@"\x1b[2J\x1b[3J\x1b[H"];
    if (!self.commandRunning) {
        [self appendPrompt];
        if (command.length > 0) [self replaceCurrentCommand:command];
    }
    [self focusInput];
}

- (NSString*)guestPWD {
    std::error_code error;
    std::filesystem::path root = std::filesystem::weakly_canonical(_environment.root, error);
    error.clear();
    std::filesystem::path cwd = std::filesystem::weakly_canonical(_environment.cwd, error);
    if (error || root.empty() || cwd.empty()) return MOSAICGuestHomePath();
    std::filesystem::path relative = cwd.lexically_relative(root);
    std::string guest = "/";
    if (!relative.empty() && relative != ".") guest += relative.generic_string();
    return [NSString stringWithUTF8String:guest.c_str()] ?: MOSAICGuestHomePath();
}

- (NSString*)promptPWD {
    NSString* pwd = [self guestPWD];
    NSString* home = MOSAICGuestHomePath();
    if ([pwd isEqualToString:home]) return @"~";
    NSString* prefix = [home stringByAppendingString:@"/"];
    if ([pwd hasPrefix:prefix]) return [@"~/" stringByAppendingString:[pwd substringFromIndex:prefix.length]];
    return pwd;
}

- (void)appendPrompt {
    self.promptText = [NSString stringWithFormat:@"%@@mosaic %@ %% ", MOSAICTerminalUsername(), [self promptPWD]];
    [self.commandBuffer setString:@""];
    self.commandCursor = 0;
    [self.terminalSurface feedText:self.promptText];
    [self scrollToBottom];
}

- (NSString*)normalizedTerminalOutput:(NSString*)text {
    if (text.length == 0) return @"";
    NSMutableString* output = [NSMutableString stringWithCapacity:text.length + 16];
    unichar previous = 0;
    for (NSUInteger index = 0; index < text.length; ++index) {
        unichar character = [text characterAtIndex:index];
        if (character == '\n' && previous != '\r') [output appendString:@"\r"];
        [output appendFormat:@"%C", character];
        previous = character;
    }
    return output;
}

- (void)appendRawText:(NSString*)text {
    if (text.length == 0) return;
    [self.terminalSurface feedText:[self normalizedTerminalOutput:text]];
    [self scrollToBottom];
}

- (void)scrollToBottom {
    [self.terminalSurface scrollToBottom];
}

- (void)submitCurrentCommand {
    if (self.commandRunning) return;
    NSString* command = [[self currentCommand] stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet];
    [self.terminalSurface feedText:@"\r\n"];
    [self.commandBuffer setString:@""];
    self.commandCursor = 0;
    if (command.length == 0) { [self appendPrompt]; return; }

    if (self.history.count == 0 || ![self.history.lastObject isEqualToString:command]) {
        [self.history addObject:command];
        if (self.history.count > 256) [self.history removeObjectAtIndex:0];
    }
    self.historyIndex = -1;
    self.commandRunning = YES;

    // The first fullscreen frame must be generated against the real SwiftTerm
    // viewport. Starting the guest with the historical 80x24 placeholder and
    // resizing later causes alternate-screen TUIs to scroll/clamp their first
    // frame, which permanently hides the header rows.
    [self.terminalSurface synchronizeViewport];
    self.terminalColumns = MAX(1, [self.terminalSurface currentColumns]);
    self.terminalRows = MAX(1, [self.terminalSurface currentRows]);
    const NSInteger launchColumns = self.terminalColumns;
    const NSInteger launchRows = self.terminalRows;

    NSString* terminalLogID = MOSAICBeginTerminalLogSession(command, [self guestPWD], @"interactive");
    MOSAICAppendTerminalLogText(
        [NSString stringWithFormat:@"terminal geometry: %ldx%ld viewport=%.1fx%.1f\n",
                                   (long)launchColumns, (long)launchRows,
                                   self.terminalView.bounds.size.width,
                                   self.terminalView.bounds.size.height],
        @"terminal", terminalLogID);
    std::string nativeCommand(command.UTF8String ?: "");
    __weak __typeof__(self) weakSelf = self;
    dispatch_async(self.executionQueue, ^{
        __strong __typeof__(weakSelf) self = weakSelf;
        if (self == nil) return;
        [self reloadInstalledRuntimePackagesIfNeeded];
        if (self->_runtime == nullptr) {
            NSString* errorText = @"terminal runtime unavailable";
            MOSAICFinishTerminalLogSession(terminalLogID, @"", errorText, 74);
            dispatch_async(dispatch_get_main_queue(), ^{
                __strong __typeof__(weakSelf) self = weakSelf;
                if (self == nil) return;
                [self appendRawText:[errorText stringByAppendingString:@"\n[exit 74]\n"]];
                self.commandRunning = NO;
                [self applyPendingGuestIdentityRefreshIfNeeded];
                [self appendPrompt];
                [self focusInput];
            });
            return;
        }

        auto previousProgressHandler = self->_environment.progressHandler;
        auto previousTerminalSession = self->_environment.terminalSession;
        auto terminalSession = std::make_shared<mosaic::process::InteractiveTerminalSession>();
        terminalSession->columns = (size_t)MAX(1, launchColumns);
        terminalSession->rows = (size_t)MAX(1, launchRows);
        __weak MosaicSystemTerminalController* weakTerminal = self;
        NSString* ptyLogID = [terminalLogID copy];
        auto displayFilter = std::make_shared<MOSAICTerminalDisplayFilter>();
        auto displayFilterMutex = std::make_shared<std::mutex>();
        terminalSession->outputHandler = [weakTerminal, ptyLogID, displayFilter, displayFilterMutex](std::string_view bytes) {
            if (bytes.empty()) return;
            NSData* rawData = [NSData dataWithBytes:bytes.data() length:bytes.size()];
            NSString* text = [[NSString alloc] initWithData:rawData encoding:NSUTF8StringEncoding];
            if (text.length > 0) MOSAICAppendTerminalLogText(text, @"pty", ptyLogID);
            std::string visible;
            {
                std::lock_guard<std::mutex> lock(*displayFilterMutex);
                visible = displayFilter->consume(bytes);
            }
            if (visible.empty()) return;
            NSData* data = [NSData dataWithBytes:visible.data() length:visible.size()];
            dispatch_async(dispatch_get_main_queue(), ^{
                MosaicSystemTerminalController* terminal = weakTerminal;
                if (terminal == nil || !terminal.commandRunning) return;
                // The terminal emulator owns viewport tracking while a VTTY
                // session is active. Never force UIScrollView to the bottom:
                // alternate-screen TUIs intentionally keep a fixed full-screen
                // viewport and forcing it truncates their upper rows.
                [terminal.terminalSurface feedData:data];
            });
        };
        terminalSession->connectedHandler = [weakTerminal, launchColumns, launchRows](
            mosaic::process::InteractiveTerminalSession::InputWriter input,
            mosaic::process::InteractiveTerminalSession::ResizeWriter resize) {
            MosaicSystemTerminalController* terminal = weakTerminal;
            if (terminal == nil) return;
            auto initialResize = resize;
            {
                std::lock_guard<std::mutex> lock(terminal->_terminalTransportMutex);
                terminal->_terminalInputWriter = std::move(input);
                terminal->_terminalResizeWriter = std::move(resize);
            }
            // Repeat the authoritative geometry at attach time so the VTTY sees
            // it before the guest emits its first alternate-screen frame.
            if (initialResize) initialResize((size_t)MAX(1, launchColumns),
                                             (size_t)MAX(1, launchRows));
        };
        terminalSession->disconnectedHandler = [weakTerminal]() {
            MosaicSystemTerminalController* terminal = weakTerminal;
            if (terminal == nil) return;
            std::lock_guard<std::mutex> lock(terminal->_terminalTransportMutex);
            terminal->_terminalInputWriter = {};
            terminal->_terminalResizeWriter = {};
        };
        self->_environment.terminalSession = terminalSession;
        self->_environment.progressHandler = [terminalLogID](std::string_view line) {
            if (line.empty()) return;
            NSString* message = [[NSString alloc] initWithBytes:line.data()
                                                         length:line.size()
                                                       encoding:NSUTF8StringEncoding];
            if (message.length == 0) return;
            MOSAICAppendTerminalLogText(message, @"runner", terminalLogID);
        };
        mosaic::process::CommandResult result = self->_runtime->run(nativeCommand, self->_environment);
        self->_environment.progressHandler = std::move(previousProgressHandler);
        self->_environment.terminalSession = std::move(previousTerminalSession);
        NSString* stdoutText = result.stdoutText.empty() ? @"" : [NSString stringWithUTF8String:result.stdoutText.c_str()] ?: @"";
        NSString* stderrText = result.stderrText.empty() ? @"" : [NSString stringWithUTF8String:result.stderrText.c_str()] ?: @"";
        int exitCode = result.exitCode;
        MOSAICFinishTerminalLogSession(terminalLogID, stdoutText, stderrText, exitCode);
        dispatch_async(dispatch_get_main_queue(), ^{
            __strong __typeof__(weakSelf) self = weakSelf;
            if (self == nil) return;
            if (stdoutText.length > 0) [self appendRawText:stdoutText];
            if (stderrText.length > 0) [self appendRawText:stderrText];
            if (exitCode != 0) {
                [self appendRawText:[NSString stringWithFormat:@"[exit %d]\n", exitCode]];
            }
            self.commandRunning = NO;
            [self applyPendingGuestIdentityRefreshIfNeeded];
            [self appendPrompt];
            [self focusInput];
        });
    });
}

@end

NS_ASSUME_NONNULL_END
