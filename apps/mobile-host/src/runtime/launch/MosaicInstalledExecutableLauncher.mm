/*
 * Mosaic — VFS-installed Darwin CLI launcher.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Wraps a thin arm64 Mach-O command in the reusable CLI trampoline,
 *         then executes it inside a generation-bound Mosaic AOT runner.
 */
#import "MosaicInstalledExecutableLauncher.h"

#import <Foundation/Foundation.h>
#import <CommonCrypto/CommonDigest.h>
#import <mach-o/loader.h>

#import "MosaicLaunch.h"
#import "MosaicControlPlaneIO.h"
#import "MosaicLocalization.h"
#import "MosaicMachO.h"
#import "MosaicRunnerTransport.h"

#include <atomic>
#include <chrono>
#include <fcntl.h>
#include <filesystem>
#include <mutex>
#include <sys/stat.h>
#include <thread>
#include <unistd.h>
#include <memory>
#include <string>
#include <vector>

#include <mosaic/process/ExecutableLauncher.h>
#include <mosaic/process/CommandBroker.h>

namespace {
using mosaic::process::CommandEnvironment;
using mosaic::process::CommandResult;
using mosaic::process::ExecutableLauncher;

static constexpr NSTimeInterval kCLICompletionTimeout = 10.0 * 60.0;
static constexpr NSUInteger kCLIOutputMaximumBytes = 64ull * 1024ull * 1024ull;
static NSString* const kCLIBundleVersion = @"2";

class ScopedFD final {
public:
    explicit ScopedFD(int fd = -1) noexcept : fd_(fd) {}
    ~ScopedFD() { if (fd_ >= 0) close(fd_); }
    ScopedFD(const ScopedFD&) = delete;
    ScopedFD& operator=(const ScopedFD&) = delete;
    int get() const noexcept { return fd_; }
private:
    int fd_ = -1;
};

CommandResult Failure(int code, NSString* message) {
    CommandResult result;
    result.exitCode = code;
    result.stderrText = std::string("mosaic-cli: ") + (message.UTF8String ?: "launch failed") + "\n";
    return result;
}

NSString* SHA256Hex(NSData* data) {
    unsigned char digest[CC_SHA256_DIGEST_LENGTH] = {};
    CC_SHA256(data.bytes, (CC_LONG)data.length, digest);
    NSMutableString* value = [NSMutableString stringWithCapacity:CC_SHA256_DIGEST_LENGTH * 2];
    for (unsigned char byte : digest) [value appendFormat:@"%02x", byte];
    return value;
}

NSString* GuestPath(const std::filesystem::path& root, const std::filesystem::path& host) {
    const auto relative = host.lexically_relative(root);
    if (relative.empty() || relative == ".") return @"/";
    std::string value = "/" + relative.generic_string();
    return [NSString stringWithUTF8String:value.c_str()] ?: @"/";
}

NSDictionary<NSString*, NSString*>* EnvironmentDictionary(const CommandEnvironment& environment) {
    NSMutableDictionary<NSString*, NSString*>* values = [NSMutableDictionary dictionary];
    for (const auto& [key, value] : environment.variables) {
        if (values.count >= 256) break;
        NSString* nativeKey = [NSString stringWithUTF8String:key.c_str()];
        NSString* nativeValue = [NSString stringWithUTF8String:value.c_str()];
        if (nativeKey.length != 0 && nativeValue != nil) values[nativeKey] = nativeValue;
    }
    return values;
}

class TerminalTransportPump final : public std::enable_shared_from_this<TerminalTransportPump> {
public:
    TerminalTransportPump(std::string requestRoot,
                          std::shared_ptr<mosaic::process::InteractiveTerminalSession> session,
                          std::string initialInput)
        : root_(std::move(requestRoot)), session_(std::move(session)),
          initialInput_(std::move(initialInput)) {}

    ~TerminalTransportPump() { stop(); }

    bool start() {
        if (!session_ || root_.empty()) return false;
        inputPath_ = root_ + "/terminal.input";
        outputPath_ = root_ + "/terminal.output";
        resizePath_ = root_ + "/terminal.resize";
        attachedPath_ = root_ + "/terminal-attached";
        consumedPath_ = root_ + "/terminal-consumed";
        alive_.store(true);
        thread_ = std::thread([self = shared_from_this()] { self->pump(); });

        std::weak_ptr<TerminalTransportPump> weakSelf = shared_from_this();
        if (session_->connectedHandler) {
            session_->connectedHandler(
                [weakSelf](std::string_view bytes) {
                    auto self = weakSelf.lock();
                    return self && self->append(self->inputPath_, bytes.data(), bytes.size());
                },
                [weakSelf](size_t columns, size_t rows) {
                    auto self = weakSelf.lock();
                    if (!self || columns < 1 || rows < 1 || columns > 1000 || rows > 1000) return false;
                    uint32_t record[2] = { (uint32_t)columns, (uint32_t)rows };
                    return self->append(self->resizePath_, record, sizeof(record));
                });
        }
        if (!initialInput_.empty() && !append(inputPath_, initialInput_.data(), initialInput_.size())) return false;
        return touch(attachedPath_);
    }

    void stop() {
        bool expected = true;
        if (!alive_.compare_exchange_strong(expected, false) && !thread_.joinable()) return;
        if (thread_.joinable()) thread_.join();
        drainOnce();
        if (session_ && session_->disconnectedHandler) session_->disconnectedHandler();
        (void)touch(consumedPath_);
    }

private:
    bool append(const std::string& path, const void* bytes, size_t length) {
        std::lock_guard<std::mutex> lock(writeMutex_);
        int flags = O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC;
#ifdef O_NOFOLLOW
        flags |= O_NOFOLLOW;
#endif
        int fd = open(path.c_str(), flags, 0600);
        struct stat attributes = {};
        if (fd < 0 || fstat(fd, &attributes) != 0 || !S_ISREG(attributes.st_mode) ||
            attributes.st_nlink != 1) {
            if (fd >= 0) close(fd);
            return false;
        }
        const unsigned char* cursor = static_cast<const unsigned char*>(bytes);
        size_t remaining = length;
        while (remaining != 0) {
            ssize_t count = write(fd, cursor, remaining);
            if (count > 0) { cursor += count; remaining -= (size_t)count; continue; }
            if (count < 0 && errno == EINTR) continue;
            close(fd);
            return false;
        }
        close(fd);
        return true;
    }

    bool touch(const std::string& path) {
        int flags = O_WRONLY | O_CREAT | O_CLOEXEC;
#ifdef O_NOFOLLOW
        flags |= O_NOFOLLOW;
#endif
        int fd = open(path.c_str(), flags, 0600);
        struct stat attributes = {};
        const bool safe = fd >= 0 && fstat(fd, &attributes) == 0 &&
            S_ISREG(attributes.st_mode) && attributes.st_nlink == 1;
        if (!safe || ftruncate(fd, 0) != 0) {
            if (fd >= 0) close(fd);
            return false;
        }
        close(fd);
        return true;
    }

    void drainOnce() {
        int flags = O_RDONLY | O_CLOEXEC;
#ifdef O_NOFOLLOW
        flags |= O_NOFOLLOW;
#endif
        int fd = open(outputPath_.c_str(), flags);
        struct stat attributes = {};
        if (fd < 0 || fstat(fd, &attributes) != 0 || !S_ISREG(attributes.st_mode) ||
            attributes.st_nlink != 1) {
            if (fd >= 0) close(fd);
            return;
        }
        unsigned char buffer[8192];
        for (;;) {
            ssize_t count = pread(fd, buffer, sizeof(buffer), outputOffset_);
            if (count > 0) {
                outputOffset_ += count;
                if (session_ && session_->outputHandler)
                    session_->outputHandler(std::string_view((const char*)buffer, (size_t)count));
                continue;
            }
            if (count < 0 && errno == EINTR) continue;
            break;
        }
        close(fd);
    }

    void pump() {
        while (alive_.load()) {
            drainOnce();
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
    }

    std::string root_, inputPath_, outputPath_, resizePath_, attachedPath_, consumedPath_;
    std::shared_ptr<mosaic::process::InteractiveTerminalSession> session_;
    std::string initialInput_;
    std::atomic_bool alive_{false};
    std::mutex writeMutex_;
    std::thread thread_;
    off_t outputOffset_ = 0;
};

std::string TerminalRequestRoot(NSString* inputKey) {
    NSString* groupIdentifier = MOSAICRunnerAppGroupForInputKey(inputKey);
    if (groupIdentifier.length == 0) return {};
    NSURL* groupURL = [NSFileManager.defaultManager
        containerURLForSecurityApplicationGroupIdentifier:groupIdentifier];
    if (groupURL == nil) return {};
    NSString* root = [[[groupURL URLByAppendingPathComponent:@"MosaicRunner/requests" isDirectory:YES]
        URLByAppendingPathComponent:inputKey isDirectory:YES] path];
    return std::string(root.fileSystemRepresentation ?: "");
}


struct BrokerOutputCollector {
    std::string stdoutText;
    std::string stderrText;
};


int CollectBrokerOutput(void* opaque, MosaicBrokerStream stream,
                        const void* bytes, size_t length) {
    auto* collector = static_cast<BrokerOutputCollector*>(opaque);
    if (collector == nullptr || (length != 0 && bytes == nullptr)) return -1;
    std::string& target = stream == MOSAIC_BROKER_STDERR
        ? collector->stderrText : collector->stdoutText;
    if (length > 8 * 1024 * 1024 || target.size() > 8 * 1024 * 1024 - length) return -1;
    target.append(static_cast<const char*>(bytes), length);
    return 0;
}

void ProcessCommandBrokerRequests(NSURL* requestDirectory,
                                  NSString* transportID,
                                  const std::shared_ptr<mosaic::process::CommandBroker>& broker) {
    if (requestDirectory == nil || transportID.length == 0 || broker == nullptr) return;
    NSFileManager* fm = NSFileManager.defaultManager;
    NSURL* directory = [requestDirectory URLByAppendingPathComponent:@"commands" isDirectory:YES];
    if (![fm createDirectoryAtURL:directory withIntermediateDirectories:YES attributes:nil error:nil]) return;
    NSDirectoryEnumerator<NSURL*>* entries = [fm enumeratorAtURL:directory
        includingPropertiesForKeys:nil
        options:(NSDirectoryEnumerationSkipsHiddenFiles | NSDirectoryEnumerationSkipsSubdirectoryDescendants)
        errorHandler:nil];
    if (entries == nil) return;
    MosaicCommandBrokerV1 abi = broker->cABI();
    NSUInteger scannedEntries = 0;
    NSUInteger processedRequests = 0;
    for (NSURL* url in entries) {
        if (++scannedEntries > 256 || processedRequests >= 64) break;
        NSString* fileName = url.lastPathComponent;
        if (![fileName hasSuffix:@".request.plist"]) continue;
        ++processedRequests;
        NSDictionary* request = MOSAICReadControlPlist(directory, fileName, 24 * 1024 * 1024);
        if (request == nil) { [fm removeItemAtURL:url error:nil]; continue; }
        NSString* requestTransport = [request[@"transportID"] isKindOfClass:NSString.class]
            ? request[@"transportID"] : nil;
        NSString* nonce = [request[@"nonce"] isKindOfClass:NSString.class] ? request[@"nonce"] : nil;
        NSArray* rawArgv = [request[@"argv"] isKindOfClass:NSArray.class] ? request[@"argv"] : nil;
        NSArray* rawEnv = [request[@"environment"] isKindOfClass:NSArray.class] ? request[@"environment"] : @[];
        NSString* cwd = [request[@"cwd"] isKindOfClass:NSString.class] ? request[@"cwd"] : @"/";
        NSData* stdinData = [request[@"stdin"] isKindOfClass:NSData.class] ? request[@"stdin"] : [NSData data];
        NSNumber* protocol = [request[@"protocol"] isKindOfClass:NSNumber.class] ? request[@"protocol"] : nil;
        if (protocol.unsignedIntegerValue != 1 || ![requestTransport isEqualToString:transportID] ||
            !MOSAICControlTokenIsSafe(nonce) || rawArgv.count == 0 || rawArgv.count > 512 ||
            rawEnv.count > 4096 || stdinData.length > 16 * 1024 * 1024 ||
            [cwd lengthOfBytesUsingEncoding:NSUTF8StringEncoding] > 64 * 1024) {
            [fm removeItemAtURL:url error:nil];
            continue;
        }

        std::vector<std::string> argvStorage;
        std::vector<const char*> argv;
        bool valid = true;
        for (id value in rawArgv) {
            if (![value isKindOfClass:NSString.class] ||
                [value lengthOfBytesUsingEncoding:NSUTF8StringEncoding] > 64 * 1024) { valid = false; break; }
            argvStorage.emplace_back([(NSString*)value UTF8String] ?: "");
        }
        std::vector<std::string> envStorage;
        std::vector<const char*> envp;
        if (valid) {
            for (id value in rawEnv) {
                if (![value isKindOfClass:NSString.class] ||
                    [value lengthOfBytesUsingEncoding:NSUTF8StringEncoding] > 64 * 1024) { valid = false; break; }
                envStorage.emplace_back([(NSString*)value UTF8String] ?: "");
            }
        }
        if (!valid) { [fm removeItemAtURL:url error:nil]; continue; }
        argv.reserve(argvStorage.size() + 1);
        for (auto& value : argvStorage) argv.push_back(value.c_str());
        argv.push_back(nullptr);
        envp.reserve(envStorage.size() + 1);
        for (auto& value : envStorage) envp.push_back(value.c_str());
        envp.push_back(nullptr);

        BrokerOutputCollector output;
        MosaicBrokerRequest bridge{};
        bridge.argc = static_cast<int>(argvStorage.size());
        bridge.argv = argv.data();
        bridge.envp = envp.data();
        bridge.cwd = cwd.fileSystemRepresentation;
        bridge.stdin_bytes = stdinData.bytes;
        bridge.stdin_length = stdinData.length;
        bridge.write = CollectBrokerOutput;
        bridge.write_context = &output;
        const int exitCode = abi.run != nullptr ? abi.run(abi.context, &bridge) : 126;

        NSString* responseName = [NSString stringWithFormat:@"%@.response.plist", nonce];
        NSDictionary* response = @{
            @"protocol": @1,
            @"transportID": transportID,
            @"nonce": nonce,
            @"exitCode": @(exitCode),
            @"stdout": [NSData dataWithBytes:output.stdoutText.data() length:output.stdoutText.size()],
            @"stderr": [NSData dataWithBytes:output.stderrText.data() length:output.stderrText.size()],
        };
        (void)MOSAICWriteControlPlist(directory, responseName, response, 24 * 1024 * 1024);
        [fm removeItemAtURL:url error:nil];
    }
}

NSString* EmbeddedTrampolinePath(void) {
    return [NSBundle.mainBundle.bundlePath stringByAppendingPathComponent:@"Mosaic/CLI/MosaicCLITrampoline"];
}

NSString* PrepareSyntheticBundle(const std::filesystem::path& hostPath, NSData* rawImage,
                                 NSError** error) {
    NSString* trampoline = EmbeddedTrampolinePath();
    NSData* trampolineImage = [NSData dataWithContentsOfFile:trampoline
        options:NSDataReadingMappedIfSafe error:error];
    if (trampolineImage == nil) return nil;

    NSString* digest = SHA256Hex(rawImage);
    NSString* trampolineDigest = SHA256Hex(trampolineImage);
    NSString* shortDigest = [digest substringToIndex:MIN((NSUInteger)24, digest.length)];
    NSString* shortTrampolineDigest = [trampolineDigest
        substringToIndex:MIN((NSUInteger)12, trampolineDigest.length)];
    NSURL* caches = [NSFileManager.defaultManager URLForDirectory:NSCachesDirectory
        inDomain:NSUserDomainMask appropriateForURL:nil create:YES error:error];
    if (caches == nil) return nil;
    NSURL* root = [[caches URLByAppendingPathComponent:@"MosaicCLI" isDirectory:YES]
        URLByAppendingPathComponent:[NSString stringWithFormat:@"v%@-%@-%@",
            kCLIBundleVersion, shortDigest, shortTrampolineDigest]
        isDirectory:YES];
    NSURL* bundle = [root URLByAppendingPathComponent:@"CLI.app" isDirectory:YES];
    NSString* mainPath = [bundle.path stringByAppendingPathComponent:@"Contents/MacOS/MosaicCLITrampoline"];
    NSString* payloadPath = [bundle.path stringByAppendingPathComponent:@"Contents/Frameworks/MosaicCLIPayload"];
    if ([NSFileManager.defaultManager fileExistsAtPath:mainPath] &&
        [NSFileManager.defaultManager fileExistsAtPath:payloadPath]) return bundle.path;

    NSURL* temporary = [[root URLByDeletingLastPathComponent] URLByAppendingPathComponent:
        [NSString stringWithFormat:@".cli-%@-%@.tmp", shortDigest, NSUUID.UUID.UUIDString]
        isDirectory:YES];
    NSFileManager* fm = NSFileManager.defaultManager;
    [fm removeItemAtURL:temporary error:nil];
    NSURL* temporaryBundle = [temporary URLByAppendingPathComponent:@"CLI.app" isDirectory:YES];
    NSURL* macOS = [temporaryBundle URLByAppendingPathComponent:@"Contents/MacOS" isDirectory:YES];
    NSURL* frameworks = [temporaryBundle URLByAppendingPathComponent:@"Contents/Frameworks" isDirectory:YES];
    if (![fm createDirectoryAtURL:macOS withIntermediateDirectories:YES attributes:nil error:error] ||
        ![fm createDirectoryAtURL:frameworks withIntermediateDirectories:YES attributes:nil error:error]) {
        [fm removeItemAtURL:temporary error:nil];
        return nil;
    }

    if (![fm fileExistsAtPath:trampoline] ||
        ![fm copyItemAtPath:trampoline
                     toPath:[macOS.path stringByAppendingPathComponent:@"MosaicCLITrampoline"] error:error]) {
        [fm removeItemAtURL:temporary error:nil];
        return nil;
    }

    NSError* patchError = nil;
    NSData* payload = MOSAICPatchHostToolMachO(rawImage, @"MosaicCLIPayload", &patchError);
    if (payload == nil || ![payload writeToFile:[frameworks.path stringByAppendingPathComponent:@"MosaicCLIPayload"]
                                      options:NSDataWritingAtomic error:&patchError]) {
        if (error != nullptr) *error = patchError;
        [fm removeItemAtURL:temporary error:nil];
        return nil;
    }
    [fm setAttributes:@{NSFilePosixPermissions:@0755}
          ofItemAtPath:[macOS.path stringByAppendingPathComponent:@"MosaicCLITrampoline"] error:nil];
    [fm setAttributes:@{NSFilePosixPermissions:@0755}
          ofItemAtPath:[frameworks.path stringByAppendingPathComponent:@"MosaicCLIPayload"] error:nil];

    NSDictionary* info = @{
        @"CFBundleExecutable": @"MosaicCLITrampoline",
        @"CFBundleIdentifier": [NSString stringWithFormat:@"dev.mosaic.cli.%@", shortDigest],
        @"CFBundlePackageType": @"APPL",
        @"CFBundleVersion": kCLIBundleVersion,
        @"CFBundleShortVersionString": kCLIBundleVersion,
        @"MosaicOriginalExecutable": [NSString stringWithUTF8String:hostPath.filename().string().c_str()] ?: @"tool",
    };
    if (![info writeToFile:[temporaryBundle.path stringByAppendingPathComponent:@"Contents/Info.plist"]
                 atomically:YES]) {
        if (error != nullptr) *error = [NSError errorWithDomain:@"dev.mosaic.cli" code:2
            userInfo:@{NSLocalizedDescriptionKey:MOSAICL(@"runtime.preparation.cannot_write_synthetic_cli_info_plist")}];
        [fm removeItemAtURL:temporary error:nil];
        return nil;
    }

    [fm createDirectoryAtURL:[root URLByDeletingLastPathComponent]
  withIntermediateDirectories:YES attributes:nil error:nil];
    [fm removeItemAtURL:root error:nil];
    if (![fm moveItemAtURL:temporary toURL:root error:error]) {
        [fm removeItemAtURL:temporary error:nil];
        return nil;
    }
    return bundle.path;
}

class InstalledExecutableLauncher final : public ExecutableLauncher {
public:
    bool supportsExecutable(const std::filesystem::path& hostPath) const override {
        @autoreleasepool {
            NSData* image = [NSData dataWithContentsOfFile:
                [NSString stringWithUTF8String:hostPath.string().c_str()] options:NSDataReadingMappedIfSafe error:nil];
            if (image == nil) return false;
            MOSAICMachOInfo* info = MOSAICParseMachO(image, nil);
            return info != nil && info.filetype == MH_EXECUTE;
        }
    }

    CommandResult runExecutable(const mosaic::process::CommandRuntime& callerRuntime,
                                const std::filesystem::path& hostPath,
                                const std::vector<std::string>& arguments,
                                CommandEnvironment environment,
                                std::string_view standardInput) override {
        @autoreleasepool {
            NSString* nativePath = [NSString stringWithUTF8String:hostPath.string().c_str()];
            NSData* image = [NSData dataWithContentsOfFile:nativePath options:NSDataReadingMappedIfSafe error:nil];
            if (image == nil) return Failure(126, @"cannot read installed executable");
            NSError* error = nil;
            NSString* bundlePath = PrepareSyntheticBundle(hostPath, image, &error);
            if (bundlePath.length == 0) return Failure(126, error.localizedDescription ?: @"cannot prepare CLI bundle");

            NSFileManager* fm = NSFileManager.defaultManager;
            NSString* root = [NSString stringWithUTF8String:environment.root.string().c_str()];
            NSString* cwd = [NSString stringWithUTF8String:environment.cwd.string().c_str()];
            NSString* invocationRoot = [root stringByAppendingPathComponent:
                [NSString stringWithFormat:@"tmp/.mosaic-cli/%@", NSUUID.UUID.UUIDString]];
            if (![fm createDirectoryAtPath:invocationRoot withIntermediateDirectories:YES attributes:nil error:&error])
                return Failure(74, error.localizedDescription ?: @"cannot create CLI invocation directory");
            int invocationFlags = O_RDONLY | O_DIRECTORY | O_CLOEXEC;
#ifdef O_NOFOLLOW
            invocationFlags |= O_NOFOLLOW;
#endif
            ScopedFD invocationFD(open(invocationRoot.fileSystemRepresentation, invocationFlags));
            if (invocationFD.get() < 0) {
                [fm removeItemAtPath:invocationRoot error:nil];
                return Failure(74, @"cannot anchor CLI invocation directory");
            }

            NSString* stdinPath = [invocationRoot stringByAppendingPathComponent:@"stdin"];
            NSString* contextPath = [invocationRoot stringByAppendingPathComponent:@"context.plist"];
            if (!standardInput.empty()) {
                NSData* input = [NSData dataWithBytes:standardInput.data() length:standardInput.size()];
                if (![input writeToFile:stdinPath options:NSDataWritingAtomic error:&error]) {
                    [fm removeItemAtPath:invocationRoot error:nil];
                    return Failure(74, error.localizedDescription ?: @"cannot stage CLI stdin");
                }
            }

            NSMutableArray<NSString*>* serializedArguments = [NSMutableArray arrayWithCapacity:arguments.size()];
            for (const auto& argument : arguments) {
                NSString* value = [NSString stringWithUTF8String:argument.c_str()];
                if (value == nil) {
                    [fm removeItemAtPath:invocationRoot error:nil];
                    return Failure(64, @"invalid UTF-8 in CLI argv");
                }
                [serializedArguments addObject:value];
            }

            const bool interactiveTerminal = environment.terminalSession != nullptr;
            NSString* guestExecutableIdentity = GuestPath(environment.root, hostPath);
            // Installed CLI tools are an explicitly trusted user execution surface.
            // Disable only Mosaic's extra guest sandbox here; the iOS/App Extension
            // sandbox remains fully enforced by the OS. GUI guests keep strict mode.
            NSMutableDictionary<NSString*, NSString*>* cliEnvironment =
                [EnvironmentDictionary(environment) mutableCopy];
            cliEnvironment[@"MOSAIC_SANDBOX_ENABLED"] = @"0";
            cliEnvironment[@"MOSAIC_SANDBOX_MODE"] = @"disabled";
            cliEnvironment[@"MOSAIC_CLI_TRUSTED"] = @"1";
            NSDictionary* context = @{
                @"environment": cliEnvironment,
                @"root": root,
                @"workingDirectory": cwd,
                @"executableIdentity": guestExecutableIdentity,
                @"arguments": serializedArguments,
                @"ioLayout": interactiveTerminal ? @"pty-v1" : @"context-relative-v1",
                @"stdin": interactiveTerminal ? @"" : (standardInput.empty() ? @"" : @"stdin"),
                @"stdout": interactiveTerminal ? @"" : @"stdout",
                @"stderr": interactiveTerminal ? @"" : @"stderr",
            };
            if (![context writeToFile:contextPath atomically:YES]) {
                [fm removeItemAtPath:invocationRoot error:nil];
                return Failure(74, @"cannot write CLI invocation context");
            }

            // Only the private context path crosses the runner transport. The original
            // argv is serialized inside the context so runner/framework arguments can
            // never leak into the guest command line.
            NSArray<NSString*>* guestArguments = @[contextPath];

            auto commandBroker = std::make_shared<mosaic::process::CommandBroker>(callerRuntime, environment);
            __block MOSAICGuestLaunchResult* terminal = nil;
            NSMutableArray<NSString*>* runnerDiagnostics = [NSMutableArray array];
            NSObject* diagnosticsLock = [[NSObject alloc] init];
            auto progressHandler = environment.progressHandler;
            dispatch_semaphore_t completion = dispatch_semaphore_create(0);
            NSMutableDictionary* launchOptions = [NSMutableDictionary dictionaryWithObject:guestExecutableIdentity
                                                                                forKey:@"guestExecutableIdentity"];
            void (^commandBrokerPollHandler)(NSURL*, NSString*) = ^(NSURL* requestDirectory, NSString* transportID) {
                ProcessCommandBrokerRequests(requestDirectory, transportID, commandBroker);
            };
            launchOptions[@"commandBrokerPollHandler"] = [commandBrokerPollHandler copy];
            if (interactiveTerminal) {
                launchOptions[@"terminal"] = @{
                    @"columns": @(MAX((size_t)1, MIN((size_t)1000, environment.terminalSession->columns))),
                    @"rows": @(MAX((size_t)1, MIN((size_t)1000, environment.terminalSession->rows))),
                };
            }
            MOSAICGuestLaunchResult* launch = MOSAICLaunchGuestWithOptions(
                bundlePath, guestArguments, launchOptions, ^(NSString* line) {
                    if (line.length == 0) return;
                    @synchronized (diagnosticsLock) {
                        if (runnerDiagnostics.count < 128) [runnerDiagnostics addObject:line];
                    }
                    // Keep the user-facing terminal useful without flooding it
                    // with per-image dyld diagnostics. Detailed lines are still
                    // retained above and included on failures.
                    if (progressHandler &&
                        ![line hasPrefix:@"[MosaicDynamicLoad]"] &&
                        ![line hasPrefix:@"[MosaicSys]"]) {
                        const char* utf8 = line.UTF8String;
                        if (utf8 != nullptr) progressHandler(std::string_view(utf8));
                    }
                }, ^(MOSAICGuestLaunchResult* result) {
                    terminal = result;
                    dispatch_semaphore_signal(completion);
                });
            if (!launch.ran) {
                // A runner can die after the guest has already redirected stdio
                // and emitted useful diagnostics. Preserve those bytes before
                // deleting the invocation directory; otherwise fatal signals
                // collapse into a generic runner error and hide the guest fault.
                NSData* partialOutput = interactiveTerminal ? nil
                    : MOSAICReadControlDataAt(invocationFD.get(), @"stdout", kCLIOutputMaximumBytes);
                NSData* partialDiagnostic = interactiveTerminal ? nil
                    : MOSAICReadControlDataAt(invocationFD.get(), @"stderr", kCLIOutputMaximumBytes);
                NSArray<NSString*>* diagnostics = nil;
                @synchronized (diagnosticsLock) { diagnostics = [runnerDiagnostics copy]; }
                NSString* message = launch.message ?: launch.title;
                if (diagnostics.count > 0) {
                    NSString* joined = [diagnostics componentsJoinedByString:@"\n"];
                    message = message.length > 0
                        ? [NSString stringWithFormat:@"%@\n%@", message, joined]
                        : joined;
                }
                if (partialOutput.length != 0 || partialDiagnostic.length != 0) {
                    CommandResult result;
                    result.exitCode = launch.exitCode != 0 ? (int)launch.exitCode : 126;
                    if (partialOutput.length != 0)
                        result.stdoutText.assign((const char*)partialOutput.bytes, partialOutput.length);
                    if (partialDiagnostic.length != 0)
                        result.stderrText.assign((const char*)partialDiagnostic.bytes, partialDiagnostic.length);
                    if (message.length > 0) {
                        if (!result.stderrText.empty() && result.stderrText.back() != '\n')
                            result.stderrText.push_back('\n');
                        result.stderrText += std::string("mosaic-cli runner: ") +
                            (message.UTF8String ?: "runner failed") + "\n";
                    }
                    [fm removeItemAtPath:invocationRoot error:nil];
                    return result;
                }
                [fm removeItemAtPath:invocationRoot error:nil];
                return Failure(126, message);
            }
            std::shared_ptr<TerminalTransportPump> terminalPump;
            if (interactiveTerminal && launch.ran && launch.remainsRunning) {
                std::string requestRoot = TerminalRequestRoot(launch.inputKey);
                terminalPump = std::make_shared<TerminalTransportPump>(
                    std::move(requestRoot), environment.terminalSession, std::string(standardInput));
                if (!terminalPump->start()) {
                    if (launch.inputKey.length > 0)
                        (void)MOSAICRequestGuestTermination(launch.inputKey, @"PTY transport setup failed");
                    [fm removeItemAtPath:invocationRoot error:nil];
                    return Failure(74, @"cannot connect interactive PTY transport");
                }
            }

            MOSAICGuestLaunchResult* finalResult = launch;
            if (launch.remainsRunning) {
                const dispatch_time_t deadline = dispatch_time(DISPATCH_TIME_NOW,
                    (int64_t)(kCLICompletionTimeout * NSEC_PER_SEC));
                if (dispatch_semaphore_wait(completion, deadline) != 0) {
                    if (launch.inputKey.length > 0)
                        (void)MOSAICRequestGuestTermination(launch.inputKey, @"CLI timeout");
                    if (terminalPump) terminalPump->stop();
                    [fm removeItemAtPath:invocationRoot error:nil];
                    return Failure(124, @"command timed out in isolated runner");
                }
                if (terminal != nil) finalResult = terminal;
            }
            if (terminalPump) terminalPump->stop();

            CommandResult result;
            result.exitCode = (int)finalResult.exitCode;
            NSData* output = interactiveTerminal ? nil
                : MOSAICReadControlDataAt(invocationFD.get(), @"stdout", kCLIOutputMaximumBytes);
            NSData* diagnostic = interactiveTerminal ? nil
                : MOSAICReadControlDataAt(invocationFD.get(), @"stderr", kCLIOutputMaximumBytes);
            if (output.length != 0)
                result.stdoutText.assign((const char*)output.bytes, output.length);
            if (diagnostic.length != 0)
                result.stderrText.assign((const char*)diagnostic.bytes, diagnostic.length);
            if (result.exitCode != 0 && result.stderrText.empty()) {
                NSArray<NSString*>* diagnostics = nil;
                @synchronized (diagnosticsLock) { diagnostics = [runnerDiagnostics copy]; }
                if (diagnostics.count > 0) {
                    NSString* joined = [diagnostics componentsJoinedByString:@"\n"];
                    result.stderrText = std::string("mosaic-cli runner: ") +
                        (joined.UTF8String ?: "runner failed without diagnostics") + "\n";
                } else if (finalResult.message.length > 0) {
                    result.stderrText = std::string("mosaic-cli runner: ") +
                        (finalResult.message.UTF8String ?: "runner failed") + "\n";
                }
            }
            if (!finalResult.ran && result.exitCode == 0) result.exitCode = 126;
            [fm removeItemAtPath:invocationRoot error:nil];
            return result;
        }
    }
};
} // namespace

std::shared_ptr<mosaic::process::ExecutableLauncher> MOSAICCreateInstalledExecutableLauncher() {
    return std::make_shared<InstalledExecutableLauncher>();
}
