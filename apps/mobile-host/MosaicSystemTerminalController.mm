/*
 * Mosaic — native system terminal.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: first-class desktop terminal over CommandRuntime and Mosaic VFS.
 * Changelog:
 * - 2026-08-29: confine the shell root to the curated writable /Files mount.
 * - 2026-08-28: initial implementation.
 */
#import "MosaicSystemTerminalController.h"

#import "MosaicVirtualFileSystem.h"

#include <mosaic/process/CommandRuntime.h>

#include <memory>
#include <string>

NS_ASSUME_NONNULL_BEGIN

@interface MosaicSystemTerminalController () <UITextFieldDelegate> {
    std::unique_ptr<mosaic::process::CommandRuntime> _runtime;
    mosaic::process::CommandEnvironment _environment;
}
@property(nonatomic, strong) UITextView* transcriptView;
@property(nonatomic, strong) UITextField* inputField;
@property(nonatomic, strong) UILabel* promptLabel;
@property(nonatomic, strong) dispatch_queue_t executionQueue;
@property(nonatomic, strong) NSMutableArray<NSString*>* history;
@property(nonatomic, assign) NSInteger historyIndex;
@end

@implementation MosaicSystemTerminalController

- (void)viewDidLoad {
    [super viewDidLoad];
    self.view.backgroundColor = UIColor.blackColor;
    self.executionQueue = dispatch_queue_create("dev.mosaic.system-terminal", DISPATCH_QUEUE_SERIAL);
    self.history = [NSMutableArray array];
    self.historyIndex = -1;

    mosaic::process::CommandLimits limits;
    limits.maxCommandBytes = 64 * 1024;
    limits.maxInputBytes = 8 * 1024 * 1024;
    limits.maxOutputBytes = 16 * 1024 * 1024;
    limits.maxArguments = 512;
    limits.maxCommands = 64;
    _runtime = std::make_unique<mosaic::process::CommandRuntime>(limits);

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
    _environment.variables["TERM"] = "xterm-256color";
    _environment.variables["MOSAIC_VFS"] = "1";
    _environment.variables["MOSAIC_VFS_MOUNT"] = "/Files";

    self.transcriptView = [[UITextView alloc] initWithFrame:CGRectZero];
    self.transcriptView.translatesAutoresizingMaskIntoConstraints = NO;
    self.transcriptView.backgroundColor = [UIColor colorWithWhite:0.025 alpha:1.0];
    self.transcriptView.textColor = [UIColor colorWithRed:0.82 green:0.92 blue:0.84 alpha:1.0];
    self.transcriptView.tintColor = UIColor.systemGreenColor;
    self.transcriptView.font = [UIFont monospacedSystemFontOfSize:13.0 weight:UIFontWeightRegular];
    self.transcriptView.editable = NO;
    self.transcriptView.selectable = YES;
    self.transcriptView.alwaysBounceVertical = YES;
    self.transcriptView.textContainerInset = UIEdgeInsetsMake(14.0, 14.0, 14.0, 14.0);
    [self.view addSubview:self.transcriptView];

    UIVisualEffectView* inputBar = [[UIVisualEffectView alloc]
        initWithEffect:[UIBlurEffect effectWithStyle:UIBlurEffectStyleSystemThinMaterialDark]];
    inputBar.translatesAutoresizingMaskIntoConstraints = NO;
    [self.view addSubview:inputBar];

    self.promptLabel = [[UILabel alloc] initWithFrame:CGRectZero];
    self.promptLabel.translatesAutoresizingMaskIntoConstraints = NO;
    self.promptLabel.font = [UIFont monospacedSystemFontOfSize:13.0 weight:UIFontWeightSemibold];
    self.promptLabel.textColor = UIColor.systemGreenColor;
    [inputBar.contentView addSubview:self.promptLabel];

    self.inputField = [[UITextField alloc] initWithFrame:CGRectZero];
    self.inputField.translatesAutoresizingMaskIntoConstraints = NO;
    self.inputField.font = [UIFont monospacedSystemFontOfSize:13.0 weight:UIFontWeightRegular];
    self.inputField.textColor = UIColor.labelColor;
    self.inputField.tintColor = UIColor.systemGreenColor;
    self.inputField.backgroundColor = UIColor.clearColor;
    self.inputField.autocapitalizationType = UITextAutocapitalizationTypeNone;
    self.inputField.autocorrectionType = UITextAutocorrectionTypeNo;
    self.inputField.smartQuotesType = UITextSmartQuotesTypeNo;
    self.inputField.smartDashesType = UITextSmartDashesTypeNo;
    self.inputField.smartInsertDeleteType = UITextSmartInsertDeleteTypeNo;
    self.inputField.returnKeyType = UIReturnKeySend;
    self.inputField.delegate = self;
    self.inputField.placeholder = @"command";
    [inputBar.contentView addSubview:self.inputField];

    UIButton* clearButton = [UIButton buttonWithType:UIButtonTypeSystem];
    clearButton.translatesAutoresizingMaskIntoConstraints = NO;
    UIButtonConfiguration* clearConfiguration = [UIButtonConfiguration plainButtonConfiguration];
    clearConfiguration.image = [UIImage systemImageNamed:@"trash"];
    clearConfiguration.baseForegroundColor = UIColor.secondaryLabelColor;
    clearButton.configuration = clearConfiguration;
    clearButton.accessibilityLabel = @"Pulisci terminale";
    [clearButton addTarget:self action:@selector(clearTranscript)
          forControlEvents:UIControlEventPrimaryActionTriggered];
    [inputBar.contentView addSubview:clearButton];

    [NSLayoutConstraint activateConstraints:@[
        [inputBar.leadingAnchor constraintEqualToAnchor:self.view.leadingAnchor],
        [inputBar.trailingAnchor constraintEqualToAnchor:self.view.trailingAnchor],
        [inputBar.bottomAnchor constraintEqualToAnchor:self.view.bottomAnchor],
        [inputBar.heightAnchor constraintEqualToConstant:48.0],
        [self.transcriptView.topAnchor constraintEqualToAnchor:self.view.topAnchor],
        [self.transcriptView.leadingAnchor constraintEqualToAnchor:self.view.leadingAnchor],
        [self.transcriptView.trailingAnchor constraintEqualToAnchor:self.view.trailingAnchor],
        [self.transcriptView.bottomAnchor constraintEqualToAnchor:inputBar.topAnchor],
        [self.promptLabel.leadingAnchor constraintEqualToAnchor:inputBar.contentView.leadingAnchor constant:12.0],
        [self.promptLabel.centerYAnchor constraintEqualToAnchor:inputBar.contentView.centerYAnchor],
        [self.promptLabel.widthAnchor constraintLessThanOrEqualToConstant:250.0],
        [self.inputField.leadingAnchor constraintEqualToAnchor:self.promptLabel.trailingAnchor constant:8.0],
        [self.inputField.centerYAnchor constraintEqualToAnchor:inputBar.contentView.centerYAnchor],
        [clearButton.leadingAnchor constraintEqualToAnchor:self.inputField.trailingAnchor constant:6.0],
        [clearButton.trailingAnchor constraintEqualToAnchor:inputBar.contentView.trailingAnchor constant:-8.0],
        [clearButton.centerYAnchor constraintEqualToAnchor:inputBar.contentView.centerYAnchor],
        [clearButton.widthAnchor constraintEqualToConstant:34.0],
        [clearButton.heightAnchor constraintEqualToConstant:34.0],
    ]];

    [self appendText:@"Mosaic Native Terminal\nBounded in-process shell · /Files VFS mount · no iOS host shell\nType 'help' to list commands.\n\n"];
    [self refreshPrompt];
}

- (void)viewDidAppear:(BOOL)animated {
    [super viewDidAppear:animated];
    [self.inputField becomeFirstResponder];
}

- (NSArray<UIKeyCommand*>* _Nullable)keyCommands {
    return @[
        [UIKeyCommand keyCommandWithInput:@"k" modifierFlags:UIKeyModifierCommand
                                   action:@selector(clearTranscript)],
        [UIKeyCommand keyCommandWithInput:UIKeyInputUpArrow modifierFlags:0
                                   action:@selector(historyPrevious)],
        [UIKeyCommand keyCommandWithInput:UIKeyInputDownArrow modifierFlags:0
                                   action:@selector(historyNext)],
        [UIKeyCommand keyCommandWithInput:@"l" modifierFlags:UIKeyModifierCommand
                                   action:@selector(focusInput)],
    ];
}

- (BOOL)canBecomeFirstResponder { return YES; }

- (void)focusInput { [self.inputField becomeFirstResponder]; }

- (void)historyPrevious {
    if (self.history.count == 0) return;
    if (self.historyIndex < 0) self.historyIndex = (NSInteger)self.history.count - 1;
    else self.historyIndex = MAX(0, self.historyIndex - 1);
    self.inputField.text = self.history[(NSUInteger)self.historyIndex];
}

- (void)historyNext {
    if (self.history.count == 0 || self.historyIndex < 0) return;
    self.historyIndex += 1;
    if (self.historyIndex >= (NSInteger)self.history.count) {
        self.historyIndex = -1;
        self.inputField.text = @"";
        return;
    }
    self.inputField.text = self.history[(NSUInteger)self.historyIndex];
}

- (void)clearTranscript {
    self.transcriptView.text = @"";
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

- (void)refreshPrompt {
    self.promptLabel.text = [NSString stringWithFormat:@"mosaic:%@ %%", [self guestPWD]];
}

- (void)appendText:(NSString*)text {
    if (text.length == 0) return;
    NSString* existing = self.transcriptView.text ?: @"";
    if (existing.length > 2 * 1024 * 1024) {
        existing = [existing substringFromIndex:existing.length - 1024 * 1024];
    }
    self.transcriptView.text = [existing stringByAppendingString:text];
    if (self.transcriptView.text.length > 0) {
        [self.transcriptView scrollRangeToVisible:NSMakeRange(self.transcriptView.text.length, 0)];
    }
}

- (BOOL)textFieldShouldReturn:(UITextField*)textField {
    NSString* command = [textField.text
        stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet];
    textField.text = @"";
    if (command.length == 0) return NO;

    if (self.history.count == 0 || ![self.history.lastObject isEqualToString:command]) {
        [self.history addObject:command];
        if (self.history.count > 256) [self.history removeObjectAtIndex:0];
    }
    self.historyIndex = -1;

    NSString* prompt = self.promptLabel.text ?: @"mosaic:/Files %";
    [self appendText:[NSString stringWithFormat:@"%@ %@\n", prompt, command]];
    textField.enabled = NO;

    std::string nativeCommand(command.UTF8String ?: "");
    __weak __typeof__(self) weakSelf = self;
    dispatch_async(self.executionQueue, ^{
        __strong __typeof__(weakSelf) self = weakSelf;
        if (self == nil || self->_runtime == nullptr) return;
        mosaic::process::CommandResult result = self->_runtime->run(nativeCommand, self->_environment);
        NSString* stdoutText = result.stdoutText.empty() ? @"" :
            [NSString stringWithUTF8String:result.stdoutText.c_str()] ?: @"";
        NSString* stderrText = result.stderrText.empty() ? @"" :
            [NSString stringWithUTF8String:result.stderrText.c_str()] ?: @"";
        int exitCode = result.exitCode;
        dispatch_async(dispatch_get_main_queue(), ^{
            __strong __typeof__(weakSelf) self = weakSelf;
            if (self == nil) return;
            if (stdoutText.length > 0) [self appendText:stdoutText];
            if (stderrText.length > 0) [self appendText:stderrText];
            if (exitCode != 0) {
                [self appendText:[NSString stringWithFormat:@"[exit %d]\n", exitCode]];
            }
            [self refreshPrompt];
            self.inputField.enabled = YES;
            [self.inputField becomeFirstResponder];
        });
    });
    return NO;
}

@end

NS_ASSUME_NONNULL_END
