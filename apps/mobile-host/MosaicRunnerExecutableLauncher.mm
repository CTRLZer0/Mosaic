/*
 * Mosaic — isolated native CLI launcher.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Materializes PATH-resolved arm64 Mach-O command trees as temporary
 *         guest bundles and executes them through Mosaic's generation-bound
 *         iOS runner instead of host fork/exec or in-process dlopen.
 * Changelog:
 * - 2026-08-29: initial synchronous runner-backed ExecutableLauncher.
 */
#import "MosaicRunnerExecutableLauncher.h"

#import <CommonCrypto/CommonDigest.h>
#import <Foundation/Foundation.h>
#import <mach-o/fat.h>
#import <mach-o/loader.h>
#import <sys/stat.h>

#import "MosaicLaunch.h"

#include <mosaic/process/ExecutableLauncher.h>

#include <charconv>
#include <chrono>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace {

using mosaic::process::CommandEnvironment;
using mosaic::process::CommandResult;
using mosaic::process::ExecutableLauncher;

constexpr size_t kMaximumCapturedOutput = 16 * 1024 * 1024;
constexpr NSTimeInterval kSynchronousLaunchTimeout = 30.0;
constexpr NSTimeInterval kTerminationGracePeriod = 5.0;

bool executablePermission(const std::filesystem::path& path) {
    std::error_code error;
    const auto status = std::filesystem::status(path, error);
    if (error || !std::filesystem::is_regular_file(status)) return false;
    using perms = std::filesystem::perms;
    const auto mode = status.permissions();
    return (mode & (perms::owner_exec | perms::group_exec | perms::others_exec)) != perms::none;
}

uint32_t swapped32(uint32_t value, bool swapped) {
    return swapped ? __builtin_bswap32(value) : value;
}

uint64_t swapped64(uint64_t value, bool swapped) {
    return swapped ? __builtin_bswap64(value) : value;
}

bool arm64ExecutableImage(const std::filesystem::path& path) {
    NSData* data = [NSData dataWithContentsOfFile:
        [NSString stringWithUTF8String:path.c_str()]
                                        options:NSDataReadingMappedIfSafe
                                          error:nil];
    if (data.length < sizeof(uint32_t)) return false;
    const auto* bytes = static_cast<const uint8_t*>(data.bytes);
    const uint32_t magic = *reinterpret_cast<const uint32_t*>(bytes);
    if (magic == MH_MAGIC_64) {
        if (data.length < sizeof(mach_header_64)) return false;
        const auto* header = reinterpret_cast<const mach_header_64*>(bytes);
        return header->cputype == CPU_TYPE_ARM64 && header->filetype == MH_EXECUTE;
    }
    if (magic != FAT_MAGIC && magic != FAT_CIGAM &&
        magic != FAT_MAGIC_64 && magic != FAT_CIGAM_64) return false;

    const bool swapped = magic == FAT_CIGAM || magic == FAT_CIGAM_64;
    const bool wide = magic == FAT_MAGIC_64 || magic == FAT_CIGAM_64;
    if (data.length < sizeof(fat_header)) return false;
    const auto* header = reinterpret_cast<const fat_header*>(bytes);
    const uint32_t count = swapped32(header->nfat_arch, swapped);
    if (count == 0 || count > 64) return false;
    const uint64_t entrySize = wide ? sizeof(fat_arch_64) : sizeof(fat_arch);
    const uint64_t tableSize = sizeof(fat_header) + static_cast<uint64_t>(count) * entrySize;
    if (tableSize > data.length) return false;

    for (uint32_t index = 0; index < count; ++index) {
        cpu_type_t cpu = 0;
        uint64_t offset = 0;
        uint64_t size = 0;
        if (wide) {
            const auto* arch = reinterpret_cast<const fat_arch_64*>(
                bytes + sizeof(fat_header)) + index;
            cpu = static_cast<cpu_type_t>(swapped32(static_cast<uint32_t>(arch->cputype), swapped));
            offset = swapped64(arch->offset, swapped);
            size = swapped64(arch->size, swapped);
        } else {
            const auto* arch = reinterpret_cast<const fat_arch*>(
                bytes + sizeof(fat_header)) + index;
            cpu = static_cast<cpu_type_t>(swapped32(static_cast<uint32_t>(arch->cputype), swapped));
            offset = swapped32(arch->offset, swapped);
            size = swapped32(arch->size, swapped);
        }
        if (cpu != CPU_TYPE_ARM64 || offset > data.length || size > data.length - offset ||
            size < sizeof(mach_header_64)) continue;
        const auto* slice = reinterpret_cast<const mach_header_64*>(bytes + offset);
        if (slice->magic == MH_MAGIC_64 && slice->cputype == CPU_TYPE_ARM64 &&
            slice->filetype == MH_EXECUTE) return true;
    }
    return false;
}

std::string sha256Hex(std::string_view value) {
    unsigned char digest[CC_SHA256_DIGEST_LENGTH];
    CC_SHA256(value.data(), static_cast<CC_LONG>(value.size()), digest);
    static constexpr char hex[] = "0123456789abcdef";
    std::string result(CC_SHA256_DIGEST_LENGTH * 2, '0');
    for (size_t index = 0; index < CC_SHA256_DIGEST_LENGTH; ++index) {
        result[index * 2] = hex[digest[index] >> 4];
        result[index * 2 + 1] = hex[digest[index] & 0x0f];
    }
    return result;
}

std::string executableFingerprint(const std::filesystem::path& path) {
    std::error_code error;
    const auto size = std::filesystem::file_size(path, error);
    if (error) return {};
    error.clear();
    const auto modified = std::filesystem::last_write_time(path, error);
    if (error) return {};
    const auto ticks = modified.time_since_epoch().count();
    const std::string identity = path.string() + "\n" + std::to_string(size) + "\n" +
        std::to_string(static_cast<long long>(ticks));
    return sha256Hex(identity);
}

NSURL* wrapperRootURL() {
    NSURL* support = [NSFileManager.defaultManager
        URLForDirectory:NSApplicationSupportDirectory
               inDomain:NSUserDomainMask
      appropriateForURL:nil
                 create:YES
                  error:nil];
    return [support URLByAppendingPathComponent:@"Mosaic/CLIWrappers" isDirectory:YES];
}

bool copyItem(NSFileManager* manager, NSURL* source, NSURL* destination, NSError** error) {
    [manager removeItemAtURL:destination error:nil];
    return [manager copyItemAtURL:source toURL:destination error:error];
}

NSURL* materializeWrapper(const std::filesystem::path& executable, std::string& failure) {
    const std::string fingerprint = executableFingerprint(executable);
    if (fingerprint.empty()) {
        failure = "cannot fingerprint native executable";
        return nil;
    }

    NSFileManager* manager = NSFileManager.defaultManager;
    NSURL* root = wrapperRootURL();
    if (root == nil || ![manager createDirectoryAtURL:root withIntermediateDirectories:YES
                   attributes:nil error:nil]) {
        failure = "cannot prepare native CLI wrapper cache";
        return nil;
    }

    NSString* key = [NSString stringWithUTF8String:fingerprint.c_str()];
    NSURL* bundle = [root URLByAppendingPathComponent:
        [key stringByAppendingPathExtension:@"app"] isDirectory:YES];
    NSURL* ready = [bundle URLByAppendingPathComponent:@"Contents/.mosaic-cli-ready"];
    NSString* readyValue = [NSString stringWithContentsOfURL:ready
                                                    encoding:NSUTF8StringEncoding
                                                       error:nil];
    if ([readyValue isEqualToString:key]) return bundle;

    NSURL* temporary = [root URLByAppendingPathComponent:
        [NSString stringWithFormat:@".%@.%@.tmp", key, NSUUID.UUID.UUIDString]
                                    isDirectory:YES];
    [manager removeItemAtURL:temporary error:nil];
    NSURL* contents = [temporary URLByAppendingPathComponent:@"Contents" isDirectory:YES];
    NSURL* macOS = [contents URLByAppendingPathComponent:@"MacOS" isDirectory:YES];
    NSError* error = nil;
    if (![manager createDirectoryAtURL:macOS withIntermediateDirectories:YES attributes:nil error:&error]) {
        failure = error.localizedDescription.UTF8String ?: "cannot create CLI wrapper";
        return nil;
    }

    const std::filesystem::path parent = executable.parent_path();
    const bool packagedBinLayout = parent.filename() == "bin" && !parent.parent_path().empty();
    if (packagedBinLayout) {
        NSURL* packageRoot = [NSURL fileURLWithPath:
            [NSString stringWithUTF8String:parent.parent_path().c_str()] isDirectory:YES];
        NSArray<NSURL*>* children = [manager contentsOfDirectoryAtURL:packageRoot
                                           includingPropertiesForKeys:nil
                                                              options:0
                                                                error:&error];
        if (children == nil) {
            failure = error.localizedDescription.UTF8String ?: "cannot enumerate CLI package";
            [manager removeItemAtURL:temporary error:nil];
            return nil;
        }
        for (NSURL* child in children) {
            if ([child.lastPathComponent isEqualToString:@"bin"]) {
                NSArray<NSURL*>* binaries = [manager contentsOfDirectoryAtURL:child
                                                   includingPropertiesForKeys:nil
                                                                      options:0
                                                                        error:&error];
                if (binaries == nil) {
                    failure = error.localizedDescription.UTF8String ?: "cannot enumerate CLI bin directory";
                    [manager removeItemAtURL:temporary error:nil];
                    return nil;
                }
                for (NSURL* binary in binaries) {
                    if (!copyItem(manager, binary,
                                  [macOS URLByAppendingPathComponent:binary.lastPathComponent], &error)) {
                        failure = error.localizedDescription.UTF8String ?: "cannot copy CLI binary";
                        [manager removeItemAtURL:temporary error:nil];
                        return nil;
                    }
                }
            } else {
                if (!copyItem(manager, child,
                              [contents URLByAppendingPathComponent:child.lastPathComponent], &error)) {
                    // Broken/stale convenience symlinks are non-essential to a
                    // package whose authoritative executable lives in bin/.
                    NSNumber* symbolic = nil;
                    [child getResourceValue:&symbolic forKey:NSURLIsSymbolicLinkKey error:nil];
                    if (symbolic.boolValue) {
                        error = nil;
                        continue;
                    }
                    failure = error.localizedDescription.UTF8String ?: "cannot copy CLI package resource";
                    [manager removeItemAtURL:temporary error:nil];
                    return nil;
                }
            }
        }
    } else {
        NSURL* source = [NSURL fileURLWithPath:[NSString stringWithUTF8String:executable.c_str()]];
        NSURL* destination = [macOS URLByAppendingPathComponent:source.lastPathComponent];
        if (!copyItem(manager, source, destination, &error)) {
            failure = error.localizedDescription.UTF8String ?: "cannot copy CLI executable";
            [manager removeItemAtURL:temporary error:nil];
            return nil;
        }
    }

    NSString* executableName = [NSString stringWithUTF8String:executable.filename().c_str()];
    NSDictionary* info = @{
        @"CFBundleExecutable": executableName,
        @"CFBundleIdentifier": [@"dev.mosaic.cli." stringByAppendingString:key],
        @"CFBundleName": executableName,
        @"CFBundlePackageType": @"APPL",
        @"CFBundleShortVersionString": @"1.0",
        @"CFBundleVersion": @"1",
    };
    NSURL* infoURL = [contents URLByAppendingPathComponent:@"Info.plist"];
    if (![info writeToURL:infoURL error:&error] ||
        ![key writeToURL:[contents URLByAppendingPathComponent:@".mosaic-cli-ready"]
             atomically:YES encoding:NSUTF8StringEncoding error:&error]) {
        failure = error.localizedDescription.UTF8String ?: "cannot write CLI wrapper metadata";
        [manager removeItemAtURL:temporary error:nil];
        return nil;
    }

    [manager removeItemAtURL:bundle error:nil];
    if (![manager moveItemAtURL:temporary toURL:bundle error:&error]) {
        failure = error.localizedDescription.UTF8String ?: "cannot activate CLI wrapper";
        [manager removeItemAtURL:temporary error:nil];
        return nil;
    }
    return bundle;
}

bool runnerDiagnosticLine(std::string_view line) {
    static constexpr std::string_view prefixes[] = {
        "Preparazione AOT automatica",
        "AOT non disponibile",
        "Runner Slot",
        "Prima preparazione del bundle completo",
        "SDK/AOT:",
        "Bundle AOT Slot pronto",
        "[MosaicRunner]",
    };
    for (const auto prefix : prefixes) {
        if (line.starts_with(prefix)) return true;
    }
    return false;
}

struct CaptureState {
    std::mutex mutex;
    std::string output;
    bool truncated = false;
    MOSAICGuestLaunchResult* terminalResult = nil;
    dispatch_semaphore_t completion = dispatch_semaphore_create(0);
};

void appendGuestOutput(const std::shared_ptr<CaptureState>& state, NSString* text) {
    if (text.length == 0) return;
    std::string raw(text.UTF8String ?: "");
    size_t offset = 0;
    std::lock_guard lock(state->mutex);
    while (offset <= raw.size()) {
        const size_t next = raw.find('\n', offset);
        std::string_view line(raw.data() + offset,
            next == std::string::npos ? raw.size() - offset : next - offset);
        if (!line.empty() && !runnerDiagnosticLine(line)) {
            const size_t needed = line.size() + 1;
            if (state->output.size() + needed <= kMaximumCapturedOutput) {
                state->output.append(line);
                state->output.push_back('\n');
            } else {
                state->truncated = true;
            }
        }
        if (next == std::string::npos) break;
        offset = next + 1;
    }
}

int resultExitCode(MOSAICGuestLaunchResult* result) {
    if (result == nil) return 126;
    NSString* message = result.message ?: @"";
    static NSString* const prefix = @"Exit code ";
    if ([message hasPrefix:prefix]) {
        std::string value([message substringFromIndex:prefix.length].UTF8String ?: "");
        int code = 0;
        const auto parsed = std::from_chars(value.data(), value.data() + value.size(), code);
        if (parsed.ec == std::errc{} && parsed.ptr == value.data() + value.size() &&
            code >= 0 && code <= 255) return code;
    }
    return result.ran ? 0 : 126;
}

class RunnerExecutableLauncher final : public ExecutableLauncher {
public:
    bool supportsExecutable(const std::filesystem::path& hostPath) const override {
        std::error_code error;
        const auto canonical = std::filesystem::weakly_canonical(hostPath, error);
        return !error && !canonical.empty() && executablePermission(canonical) &&
            arm64ExecutableImage(canonical);
    }

    CommandResult runExecutable(const std::filesystem::path& hostPath,
                                const std::vector<std::string>& arguments,
                                CommandEnvironment environment,
                                std::string_view standardInput) override {
        (void)environment;
        CommandResult result;
        if (!standardInput.empty()) {
            result.exitCode = 126;
            result.stderrText =
                "native CLI stdin transport is not available for synchronous runner launch\n";
            return result;
        }

        std::error_code error;
        const auto canonical = std::filesystem::weakly_canonical(hostPath, error);
        if (error || canonical.empty() || !supportsExecutable(canonical)) {
            result.exitCode = 126;
            result.stderrText = "native executable is not a supported arm64 Mach-O CLI\n";
            return result;
        }

        std::string wrapperFailure;
        NSURL* wrapper = materializeWrapper(canonical, wrapperFailure);
        if (wrapper == nil) {
            result.exitCode = 126;
            result.stderrText = "native CLI wrapper: " + wrapperFailure + "\n";
            return result;
        }

        NSMutableArray<NSString*>* guestArguments = [NSMutableArray array];
        for (size_t index = 1; index < arguments.size(); ++index) {
            NSString* argument = [NSString stringWithUTF8String:arguments[index].c_str()];
            if (argument == nil) {
                result.exitCode = 2;
                result.stderrText = "native CLI argument is not valid UTF-8\n";
                return result;
            }
            [guestArguments addObject:argument];
        }

        auto state = std::make_shared<CaptureState>();
        MOSAICGuestLaunchResult* launchResult = MOSAICLaunchGuest(
            wrapper.path,
            guestArguments,
            ^(NSString* line) {
                appendGuestOutput(state, line);
            },
            ^(MOSAICGuestLaunchResult* terminal) {
                {
                    std::lock_guard lock(state->mutex);
                    state->terminalResult = terminal;
                }
                dispatch_semaphore_signal(state->completion);
            });

        MOSAICGuestLaunchResult* finalResult = launchResult;
        if (launchResult.remainsRunning) {
            const dispatch_time_t deadline = dispatch_time(
                DISPATCH_TIME_NOW, static_cast<int64_t>(kSynchronousLaunchTimeout * NSEC_PER_SEC));
            if (dispatch_semaphore_wait(state->completion, deadline) != 0) {
                if (launchResult.inputKey.length > 0) {
                    MOSAICRequestGuestTermination(
                        launchResult.inputKey, @"synchronous native CLI timeout");
                    const dispatch_time_t grace = dispatch_time(
                        DISPATCH_TIME_NOW, static_cast<int64_t>(kTerminationGracePeriod * NSEC_PER_SEC));
                    (void)dispatch_semaphore_wait(state->completion, grace);
                }
                result.exitCode = 124;
                result.stderrText = "native CLI timed out in isolated runner\n";
            } else {
                std::lock_guard lock(state->mutex);
                finalResult = state->terminalResult ?: launchResult;
            }
        }

        {
            std::lock_guard lock(state->mutex);
            result.stdoutText = state->output;
            result.outputTruncated = state->truncated;
        }
        if (result.exitCode == 124) return result;
        result.exitCode = resultExitCode(finalResult);
        if (result.outputTruncated && result.exitCode == 0) result.exitCode = 75;
        if (result.exitCode != 0 && result.stdoutText.empty() && finalResult.message.length > 0) {
            result.stderrText = std::string(finalResult.message.UTF8String ?: "native CLI failed") + "\n";
        }
        return result;
    }
};

}  // namespace

std::shared_ptr<mosaic::process::ExecutableLauncher>
MOSAICCreateRunnerExecutableLauncher() {
    return std::make_shared<RunnerExecutableLauncher>();
}
