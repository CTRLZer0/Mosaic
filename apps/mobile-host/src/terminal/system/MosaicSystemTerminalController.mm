/*
 * Mosaic — native system terminal.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: first-class desktop terminal over CommandRuntime and Mosaic VFS.
 * Changelog:
 * - 2026-08-29: provide a bounded HTTPS curl bootstrap until the full package is ACTIVE.
 * - 2026-08-29: bootstrap ACTIVE runtime/tool packages into the terminal registry.
 * - 2026-08-29: replace the bottom command field with native inline terminal editing.
 * - 2026-08-29: confine the shell root to the curated writable /Files mount.
 * - 2026-08-28: initial implementation.
 */
#import "MosaicSystemTerminalController.h"

#import "MosaicRuntimeUpdateService.h"
#import "MosaicClipboardHistory.h"
#import "MosaicInstalledExecutableLauncher.h"
#import "MosaicKeyboardAccessoryView.h"
#import "MosaicKeyboardPreferences.h"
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
#include <string>

NS_ASSUME_NONNULL_BEGIN

static constexpr NSUInteger kTerminalSoftLimitBytes = 2 * 1024 * 1024;
static constexpr NSUInteger kTerminalRetainedBytes = 1024 * 1024;
static constexpr NSUInteger kBootstrapCurlMaximumBytes = 16 * 1024 * 1024;

typedef void (^MosaicTerminalPasteHandler)(NSString* text);

@interface MosaicTerminalTextView : UITextView
@property(nonatomic, copy, nullable) MosaicTerminalPasteHandler mosaicPasteHandler;
@end

@implementation MosaicTerminalTextView
- (void)paste:(id _Nullable)sender {
    NSString* text = [MosaicClipboardHistory.sharedHistory currentTextUserInitiated];
    if (text.length > 0 && self.mosaicPasteHandler != nil) {
        self.mosaicPasteHandler(text);
        return;
    }
    [super paste:sender];
}
@end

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

@interface MosaicSystemTerminalController () <UITextViewDelegate> {
    mosaic::process::CommandLimits _limits;
    std::unique_ptr<mosaic::runtime::UserlandRuntimeHost> _runtimeHost;
    std::unique_ptr<mosaic::process::CommandRuntime> _runtime;
    std::shared_ptr<mosaic::process::ExecutableLauncher> _executableLauncher;
    mosaic::process::CommandEnvironment _environment;
    std::string _runtimePackageFingerprint;
}
@property(nonatomic, strong) UITextView* terminalView;
@property(nonatomic, strong, nullable) MosaicKeyboardAccessoryView* keyboardAccessory;
@property(nonatomic, strong) dispatch_queue_t executionQueue;
@property(nonatomic, strong) NSMutableArray<NSString*>* history;
@property(nonatomic, assign) NSInteger historyIndex;
@property(nonatomic, assign) NSUInteger currentInputStart;
@property(nonatomic, assign) BOOL commandRunning;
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

- (void)viewDidLoad {
    [super viewDidLoad];
    self.view.backgroundColor = UIColor.blackColor;
    self.executionQueue = dispatch_queue_create("dev.mosaic.system-terminal", DISPATCH_QUEUE_SERIAL);
    self.history = [NSMutableArray array];
    self.historyIndex = -1;
    self.currentInputStart = 0;
    self.commandRunning = NO;

    _limits.maxCommandBytes = 64 * 1024;
    _limits.maxInputBytes = 8 * 1024 * 1024;
    _limits.maxOutputBytes = 16 * 1024 * 1024;
    _limits.maxArguments = 512;
    _limits.maxCommands = 64;
    [self reloadInstalledRuntimePackagesIfNeeded];

    // Do not point CommandRuntime at the app's Documents directory. The native
    // terminal is a Mosaic system tool, but it still follows the curated VFS
    // boundary: its shell root is the writable /Files mount and cannot walk to
    // hidden mobile-host storage with `cd ..` or a symlink.
    MosaicVirtualFileSystem* vfs = MosaicVirtualFileSystem.sharedFileSystem;
    _environment.root = std::filesystem::path(vfs.filesURL.path.UTF8String ?: "");
    _environment.cwd = _environment.root;
    _environment.variables["HOME"] = "/";
    _environment.variables["PWD"] = "/";
    _environment.variables["PATH"] = "/usr/bin:/bin:/usr/sbin:/sbin";
    _environment.variables["SHELL"] = "/bin/mosaic-sh";
    _environment.variables["TMPDIR"] = "/tmp";
    _environment.variables["TERM"] = "xterm-256color";
    _environment.variables["MOSAIC_VFS"] = "1";
    _environment.variables["MOSAIC_VFS_MOUNT"] = "/Files";

    // The terminal uses the writable VFS mount as its command root instead of
    // UserlandEnvironmentProfile. Provision the POSIX temporary directory here
    // so mktemp and installers can rely on the standard /tmp contract.
    std::error_code temporaryError;
    std::filesystem::create_directories(_environment.root / "tmp", temporaryError);
    if (temporaryError) {
        NSLog(@"[MosaicTerminal] impossibile preparare /tmp: %s",
              temporaryError.message().c_str());
    }

    MosaicTerminalTextView* terminalView = [[MosaicTerminalTextView alloc] initWithFrame:CGRectZero];
    __weak __typeof__(self) weakSelf = self;
    terminalView.mosaicPasteHandler = ^(NSString* text) {
        [weakSelf insertKeyboardAccessoryText:text];
    };
    self.terminalView = terminalView;
    self.terminalView.translatesAutoresizingMaskIntoConstraints = NO;
    self.terminalView.backgroundColor = [UIColor colorWithWhite:0.075 alpha:1.0];
    self.terminalView.textColor = UIColor.whiteColor;
    self.terminalView.tintColor = UIColor.whiteColor;
    self.terminalView.font = [UIFont monospacedSystemFontOfSize:15.0
                                                        weight:UIFontWeightRegular];
    self.terminalView.editable = YES;
    self.terminalView.selectable = YES;
    self.terminalView.alwaysBounceVertical = YES;
    self.terminalView.keyboardDismissMode = UIScrollViewKeyboardDismissModeInteractive;
    self.terminalView.textContainerInset = UIEdgeInsetsMake(18.0, 20.0, 18.0, 20.0);
    self.terminalView.textContainer.lineFragmentPadding = 0.0;
    self.terminalView.autocapitalizationType = UITextAutocapitalizationTypeNone;
    self.terminalView.autocorrectionType = UITextAutocorrectionTypeNo;
    self.terminalView.spellCheckingType = UITextSpellCheckingTypeNo;
    self.terminalView.smartQuotesType = UITextSmartQuotesTypeNo;
    self.terminalView.smartDashesType = UITextSmartDashesTypeNo;
    self.terminalView.smartInsertDeleteType = UITextSmartInsertDeleteTypeNo;
    self.terminalView.returnKeyType = UIReturnKeyDefault;
    self.terminalView.delegate = self;
    self.terminalView.typingAttributes = @{
        NSFontAttributeName: self.terminalView.font,
        NSForegroundColorAttributeName: UIColor.whiteColor,
    };
    [self.view addSubview:self.terminalView];
    [NSNotificationCenter.defaultCenter addObserver:self
                                           selector:@selector(keyboardPreferencesChanged:)
                                               name:MOSAICKeyboardPreferencesDidChangeNotification
                                             object:nil];
    [self refreshKeyboardAccessory];

    NSLayoutConstraint* bottomConstraint = nil;
    if (@available(iOS 15.0, *)) {
        UIKeyboardLayoutGuide* keyboardGuide = self.view.keyboardLayoutGuide;
        keyboardGuide.followsUndockedKeyboard = YES;
        bottomConstraint = [self.terminalView.bottomAnchor
            constraintEqualToAnchor:keyboardGuide.topAnchor];
    } else {
        bottomConstraint = [self.terminalView.bottomAnchor constraintEqualToAnchor:self.view.bottomAnchor];
    }
    [NSLayoutConstraint activateConstraints:@[
        [self.terminalView.topAnchor constraintEqualToAnchor:self.view.topAnchor],
        [self.terminalView.leadingAnchor constraintEqualToAnchor:self.view.leadingAnchor],
        [self.terminalView.trailingAnchor constraintEqualToAnchor:self.view.trailingAnchor],
        bottomConstraint,
    ]];

    [self appendRawText:@"Mosaic Terminal\n\n"];
    [self appendPrompt];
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

- (void)refreshKeyboardAccessory {
    if (!MOSAICKeyboardAccessoryEnabled()) {
        self.keyboardAccessory = nil;
        self.terminalView.inputAccessoryView = nil;
        [self.terminalView reloadInputViews];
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
    self.terminalView.inputAccessoryView = self.keyboardAccessory;
    [self.terminalView reloadInputViews];
}

- (void)runCommandForAutomation:(NSString*)command
                     completion:(void (^)(NSString* stdoutText,
                                           NSString* stderrText,
                                           NSInteger exitCode))completion {
    [self loadViewIfNeeded];
    NSString* requestedCommand = [command copy];
    void (^runCommand)(void) = ^{
        [self reloadInstalledRuntimePackagesIfNeeded];
        mosaic::process::CommandResult result;
        if (self->_runtime == nullptr) {
            result.exitCode = 74;
            result.stderrText = "terminal runtime unavailable";
        } else {
            result = self->_runtime->run(
                std::string(requestedCommand.UTF8String ?: ""), self->_environment);
        }

        NSString* stdoutText = result.stdoutText.empty()
            ? @""
            : [NSString stringWithUTF8String:result.stdoutText.c_str()] ?: @"";
        NSString* stderrText = result.stderrText.empty()
            ? @""
            : [NSString stringWithUTF8String:result.stderrText.c_str()] ?: @"";
        NSInteger exitCode = result.exitCode;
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

- (void)insertKeyboardAccessoryText:(NSString*)text {
    if (self.commandRunning || text.length == 0) return;
    NSRange selection = self.terminalView.selectedRange;
    NSUInteger length = self.terminalView.text.length;
    if (selection.location < self.currentInputStart || NSMaxRange(selection) > length) {
        selection = NSMakeRange(length, 0);
    }
    [self.terminalView.textStorage replaceCharactersInRange:selection withString:text];
    self.terminalView.selectedRange = NSMakeRange(selection.location + text.length, 0);
    [self scrollToBottom];
}

- (NSUInteger)shellWordBoundaryFromPosition:(NSUInteger)position backward:(BOOL)backward {
    NSString* text = self.terminalView.text ?: @"";
    NSUInteger length = text.length;
    position = MIN(length, MAX(self.currentInputStart, position));
    NSCharacterSet* whitespace = NSCharacterSet.whitespaceAndNewlineCharacterSet;
    if (backward) {
        while (position > self.currentInputStart &&
               [whitespace characterIsMember:[text characterAtIndex:position - 1]]) position -= 1;
        while (position > self.currentInputStart &&
               ![whitespace characterIsMember:[text characterAtIndex:position - 1]]) position -= 1;
        return position;
    }
    while (position < length && ![whitespace characterIsMember:[text characterAtIndex:position]]) position += 1;
    while (position < length && [whitespace characterIsMember:[text characterAtIndex:position]]) position += 1;
    return position;
}

- (void)handleKeyboardAccessoryIdentifier:(NSString*)identifier
                                  keyCode:(NSUInteger)keyCode
                               characters:(NSString*)characters
                                 modifiers:(NSUInteger)modifiers {
    (void)keyCode;
    if (self.commandRunning) return;
    if ([identifier isEqualToString:@"up"]) { [self historyPrevious]; return; }
    if ([identifier isEqualToString:@"down"]) { [self historyNext]; return; }
    if ([identifier isEqualToString:@"control.l"]) { [self clearTranscript]; return; }
    if ([identifier isEqualToString:@"control.c"]) {
        [self replaceCurrentCommand:@""];
        [self appendRawText:@"^C\n"];
        [self appendPrompt];
        return;
    }

    NSUInteger length = self.terminalView.text.length;
    NSRange selection = self.terminalView.selectedRange;
    if (selection.location < self.currentInputStart || NSMaxRange(selection) > length) {
        selection = NSMakeRange(length, 0);
    }
    if ([identifier isEqualToString:@"control.a"]) {
        self.terminalView.selectedRange = NSMakeRange(self.currentInputStart, 0);
        return;
    }
    if ([identifier isEqualToString:@"control.e"]) {
        self.terminalView.selectedRange = NSMakeRange(length, 0);
        return;
    }
    if ([identifier isEqualToString:@"control.u"]) {
        NSRange range = NSMakeRange(self.currentInputStart, selection.location - self.currentInputStart);
        [self.terminalView.textStorage replaceCharactersInRange:range withString:@""];
        self.terminalView.selectedRange = NSMakeRange(self.currentInputStart, 0);
        return;
    }
    if ([identifier isEqualToString:@"control.k"]) {
        NSRange range = NSMakeRange(selection.location, length - selection.location);
        [self.terminalView.textStorage replaceCharactersInRange:range withString:@""];
        self.terminalView.selectedRange = NSMakeRange(selection.location, 0);
        return;
    }
    if ([identifier isEqualToString:@"control.w"]) {
        NSRange range = selection;
        if (range.length == 0) {
            NSUInteger start = [self shellWordBoundaryFromPosition:selection.location backward:YES];
            range = NSMakeRange(start, selection.location - start);
        }
        if (range.location >= self.currentInputStart && NSMaxRange(range) <= length) {
            [self.terminalView.textStorage replaceCharactersInRange:range withString:@""];
            self.terminalView.selectedRange = NSMakeRange(range.location, 0);
        }
        return;
    }
    if ([identifier isEqualToString:@"forwardDelete"]) {
        NSRange range = selection;
        if (range.length == 0 && range.location < length) {
            range = [self.terminalView.text rangeOfComposedCharacterSequenceAtIndex:range.location];
        }
        if (range.length > 0 && range.location >= self.currentInputStart && NSMaxRange(range) <= length) {
            [self.terminalView.textStorage replaceCharactersInRange:range withString:@""];
            self.terminalView.selectedRange = NSMakeRange(range.location, 0);
        }
        return;
    }
    if ([identifier isEqualToString:@"home"] ||
        ([identifier isEqualToString:@"left"] && (modifiers & (1UL << 20)) != 0)) {
        self.terminalView.selectedRange = NSMakeRange(self.currentInputStart, 0);
        return;
    }
    if ([identifier isEqualToString:@"end"] ||
        ([identifier isEqualToString:@"right"] && (modifiers & (1UL << 20)) != 0)) {
        self.terminalView.selectedRange = NSMakeRange(length, 0);
        return;
    }
    if ([identifier isEqualToString:@"left"]) {
        NSUInteger position = selection.length > 0 ? selection.location
            : ((modifiers & (1UL << 19)) != 0
                ? [self shellWordBoundaryFromPosition:selection.location backward:YES]
                : MAX(self.currentInputStart, selection.location > 0 ? selection.location - 1 : 0));
        self.terminalView.selectedRange = NSMakeRange(position, 0);
        return;
    }
    if ([identifier isEqualToString:@"right"]) {
        NSUInteger position = selection.length > 0 ? NSMaxRange(selection)
            : ((modifiers & (1UL << 19)) != 0
                ? [self shellWordBoundaryFromPosition:selection.location backward:NO]
                : MIN(length, selection.location + 1));
        self.terminalView.selectedRange = NSMakeRange(position, 0);
        return;
    }
    if ([identifier isEqualToString:@"pageUp"] || [identifier isEqualToString:@"pageDown"]) {
        CGFloat direction = [identifier isEqualToString:@"pageUp"] ? -1.0 : 1.0;
        CGPoint offset = self.terminalView.contentOffset;
        CGFloat maximum = MAX(-self.terminalView.adjustedContentInset.top,
            self.terminalView.contentSize.height - self.terminalView.bounds.size.height
                + self.terminalView.adjustedContentInset.bottom);
        offset.y = MIN(maximum, MAX(-self.terminalView.adjustedContentInset.top,
            offset.y + direction * self.terminalView.bounds.size.height * 0.8));
        [self.terminalView setContentOffset:offset animated:YES];
        return;
    }

    // The native Mosaic shell is currently command/result based rather than a
    // PTY stream. Function keys and job-control events are therefore forwarded
    // only by guest input paths; do not inject fake ANSI bytes into commands.
    if ([identifier hasPrefix:@"f"] || [identifier isEqualToString:@"escape"] ||
        [identifier isEqualToString:@"control.d"] || [identifier isEqualToString:@"control.z"]) return;
    [self insertKeyboardAccessoryText:characters];
}

- (BOOL)canBecomeFirstResponder { return YES; }

- (void)focusInput {
    self.terminalView.selectedRange = NSMakeRange(self.terminalView.text.length, 0);
    [self.terminalView becomeFirstResponder];
    [self scrollToBottom];
}

- (NSString*)currentCommand {
    NSUInteger length = self.terminalView.text.length;
    if (self.currentInputStart > length) return @"";
    return [self.terminalView.text substringFromIndex:self.currentInputStart];
}

- (void)replaceCurrentCommand:(NSString*)command {
    if (self.commandRunning) return;
    NSUInteger length = self.terminalView.text.length;
    if (self.currentInputStart > length) self.currentInputStart = length;
    NSRange range = NSMakeRange(self.currentInputStart, length - self.currentInputStart);
    [self.terminalView.textStorage replaceCharactersInRange:range withString:command ?: @""];
    self.terminalView.selectedRange = NSMakeRange(self.terminalView.text.length, 0);
    [self scrollToBottom];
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
    self.terminalView.text = @"";
    self.currentInputStart = 0;
    if (!self.commandRunning) {
        [self appendPrompt];
        [self appendRawText:command];
    }
    [self focusInput];
}

- (NSString*)guestPWD {
    std::error_code error;
    std::filesystem::path root = std::filesystem::weakly_canonical(_environment.root, error);
    error.clear();
    std::filesystem::path cwd = std::filesystem::weakly_canonical(_environment.cwd, error);
    if (error || root.empty() || cwd.empty()) return @"/Files";
    std::filesystem::path relative = cwd.lexically_relative(root);
    std::string guest = "/Files";
    if (!relative.empty() && relative != ".") guest += "/" + relative.generic_string();
    return [NSString stringWithUTF8String:guest.c_str()] ?: @"/Files";
}

- (NSString*)promptPWD {
    NSString* pwd = [self guestPWD];
    if ([pwd isEqualToString:@"/Files"]) return @"~";
    if ([pwd hasPrefix:@"/Files/"]) return [@"~" stringByAppendingString:[pwd substringFromIndex:@"/Files".length]];
    return pwd;
}

- (void)appendPrompt {
    NSString* prompt = [NSString stringWithFormat:@"%@@mosaic %@ %% ", MOSAICTerminalUsername(), [self promptPWD]];
    [self appendRawText:prompt];
    self.currentInputStart = self.terminalView.text.length;
    self.terminalView.selectedRange = NSMakeRange(self.currentInputStart, 0);
    [self scrollToBottom];
}

- (void)trimTerminalBufferIfNeeded {
    NSUInteger length = self.terminalView.text.length;
    if (length <= kTerminalSoftLimitBytes) return;
    NSUInteger desiredCut = length - kTerminalRetainedBytes;
    NSUInteger safeCut = MIN(desiredCut, self.currentInputStart);
    if (safeCut == 0) return;
    [self.terminalView.textStorage deleteCharactersInRange:NSMakeRange(0, safeCut)];
    self.currentInputStart -= safeCut;
}

- (void)appendRawText:(NSString*)text {
    if (text.length == 0) return;
    [self trimTerminalBufferIfNeeded];
    NSDictionary<NSAttributedStringKey, id>* attributes = @{
        NSFontAttributeName: self.terminalView.font,
        NSForegroundColorAttributeName: UIColor.whiteColor,
    };
    NSAttributedString* fragment = [[NSAttributedString alloc] initWithString:text attributes:attributes];
    [self.terminalView.textStorage appendAttributedString:fragment];
    [self scrollToBottom];
}

- (void)scrollToBottom {
    if (self.terminalView.text.length == 0) return;
    [self.terminalView scrollRangeToVisible:NSMakeRange(self.terminalView.text.length, 0)];
}

- (void)submitCurrentCommand {
    if (self.commandRunning) return;
    NSString* command = [[self currentCommand] stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet];
    [self appendRawText:@"\n"];
    self.currentInputStart = self.terminalView.text.length;
    if (command.length == 0) { [self appendPrompt]; return; }

    if (self.history.count == 0 || ![self.history.lastObject isEqualToString:command]) {
        [self.history addObject:command];
        if (self.history.count > 256) [self.history removeObjectAtIndex:0];
    }
    self.historyIndex = -1;
    self.commandRunning = YES;

    std::string nativeCommand(command.UTF8String ?: "");
    __weak __typeof__(self) weakSelf = self;
    dispatch_async(self.executionQueue, ^{
        __strong __typeof__(weakSelf) self = weakSelf;
        if (self == nil) return;
        [self reloadInstalledRuntimePackagesIfNeeded];
        if (self->_runtime == nullptr) return;
        mosaic::process::CommandResult result = self->_runtime->run(nativeCommand, self->_environment);
        NSString* stdoutText = result.stdoutText.empty() ? @"" : [NSString stringWithUTF8String:result.stdoutText.c_str()] ?: @"";
        NSString* stderrText = result.stderrText.empty() ? @"" : [NSString stringWithUTF8String:result.stderrText.c_str()] ?: @"";
        int exitCode = result.exitCode;
        dispatch_async(dispatch_get_main_queue(), ^{
            __strong __typeof__(weakSelf) self = weakSelf;
            if (self == nil) return;
            if (stdoutText.length > 0) [self appendRawText:stdoutText];
            if (stderrText.length > 0) [self appendRawText:stderrText];
            if (exitCode != 0) {
                if (self.terminalView.text.length > 0 && ![self.terminalView.text hasSuffix:@"\n"]) [self appendRawText:@"\n"];
                [self appendRawText:[NSString stringWithFormat:@"[exit %d]\n", exitCode]];
            }
            self.commandRunning = NO;
            [self appendPrompt];
            [self focusInput];
        });
    });
}

#pragma mark - UITextViewDelegate

- (BOOL)textView:(UITextView*)textView shouldChangeTextInRange:(NSRange)range replacementText:(NSString*)text {
    if (textView != self.terminalView || self.commandRunning) return NO;
    NSUInteger end = textView.text.length;
    if (range.location < self.currentInputStart || NSMaxRange(range) < self.currentInputStart) {
        textView.selectedRange = NSMakeRange(end, 0);
        return NO;
    }
    NSRange newline = [text rangeOfCharacterFromSet:NSCharacterSet.newlineCharacterSet];
    if (newline.location != NSNotFound) {
        NSString* prefix = [text substringToIndex:newline.location];
        if (prefix.length > 0) [textView.textStorage replaceCharactersInRange:range withString:prefix];
        [self submitCurrentCommand];
        return NO;
    }
    return YES;
}

@end

NS_ASSUME_NONNULL_END
