/*
 * Mosaic — isolated CLI payload trampoline.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Entry point for synthetic CLI bundles. Applies a bounded execution
 *         context, then transfers control to the staged/patched native payload.
 * Changelog:
 * - 2026-08-29: route payload stdin/stdout/stderr through VFS-owned invocation files.
 */
#import <Foundation/Foundation.h>

#include <crt_externs.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <mach-o/dyld.h>
#include <mach-o/loader.h>
#include <sys/stat.h>
#include <unistd.h>

#include <mosaic/runtime/DarwinMainABI.h>
#include <mosaic/runtime/DarwinProcessContext.h>

#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <string>
#include <vector>

namespace {
using ToolMain = MosaicDarwinMainFunc;

struct LoadedEntry {
    ToolMain entry = nullptr;
    const mach_header_64* header = nullptr;
    intptr_t slide = 0;
    MosaicDarwinEntryStatus lcMainStatus = MOSAIC_DARWIN_ENTRY_NULL_HEADER;
    bool usedLCMain = false;
};

struct ProcessGlobalsScope {
    MosaicDarwinProcessGlobals globals{};
    bool active = false;

    void install(int argc, char** argv, char** envp) {
        mosaicDarwinInstallProcessGlobals(&globals, argc, argv, envp);
        active = true;
    }

    ~ProcessGlobalsScope() {
        if (active) mosaicDarwinRestoreProcessGlobals(&globals);
    }
};

LoadedEntry findEntry(void* handle, const std::filesystem::path& payload) {
    LoadedEntry loaded;
    if (handle == nullptr) return loaded;

    std::error_code ec;
    const auto canonicalPayload = std::filesystem::weakly_canonical(payload, ec);
    if (ec) return loaded;
    for (uint32_t index = 0; index < _dyld_image_count(); ++index) {
        const char* rawName = _dyld_get_image_name(index);
        if (rawName == nullptr) continue;
        ec.clear();
        const auto candidate = std::filesystem::weakly_canonical(rawName, ec);
        if (ec || candidate != canonicalPayload) continue;
        loaded.header = reinterpret_cast<const mach_header_64*>(_dyld_get_image_header(index));
        loaded.slide = _dyld_get_image_vmaddr_slide(index);
        break;
    }
    if (loaded.header == nullptr) return loaded;

    MosaicDarwinEntryInfo entryInfo{};
    loaded.lcMainStatus = mosaicDarwinResolveLCMain(loaded.header, loaded.slide, &entryInfo);
    if (loaded.lcMainStatus == MOSAIC_DARWIN_ENTRY_OK) {
        loaded.entry = reinterpret_cast<ToolMain>(entryInfo.runtimeAddress);
        loaded.usedLCMain = true;
        return loaded;
    }

    // dlsym(handle, ...) may resolve through dependencies. Only accept a fallback
    // `main` that belongs to the payload image itself; otherwise a dependency can
    // accidentally become the process entry point.
    if (void* symbol = dlsym(handle, "main")) {
        Dl_info symbolInfo{};
        if (dladdr(symbol, &symbolInfo) != 0 && symbolInfo.dli_fbase == loaded.header)
            loaded.entry = reinterpret_cast<ToolMain>(symbol);
    } else {
        (void)dlerror();
    }
    return loaded;
}

bool pathWithin(NSString* root, NSString* candidate) {
    if (root.length == 0 || candidate.length == 0) return false;
    NSString* cleanRoot = root.stringByStandardizingPath.stringByResolvingSymlinksInPath;
    NSString* cleanCandidate = candidate.stringByStandardizingPath.stringByResolvingSymlinksInPath;
    if (cleanRoot.length == 0 || cleanCandidate.length == 0) return false;
    if ([cleanCandidate isEqualToString:cleanRoot]) return true;
    if ([cleanRoot isEqualToString:@"/"]) return [cleanCandidate hasPrefix:@"/"];
    return [cleanCandidate hasPrefix:[cleanRoot stringByAppendingString:@"/"]];
}

void writeDiagnostic(NSString* message) {
    NSString* line = [NSString stringWithFormat:@"mosaic-cli: %@\n", message ?: @"unknown error"];
    NSData* data = [line dataUsingEncoding:NSUTF8StringEncoding];
    if (data.length != 0) (void)write(STDERR_FILENO, data.bytes, data.length);
}

bool applyEnvironment(NSDictionary* context) {
    NSDictionary* variables = [context[@"environment"] isKindOfClass:NSDictionary.class]
        ? context[@"environment"] : @{};
    if (variables.count > 256) {
        writeDiagnostic(@"too many environment variables");
        return false;
    }
    for (id rawKey in variables) {
        id rawValue = variables[rawKey];
        if (![rawKey isKindOfClass:NSString.class] || ![rawValue isKindOfClass:NSString.class]) {
            writeDiagnostic(@"invalid environment entry");
            return false;
        }
        NSString* key = (NSString*)rawKey;
        NSString* value = (NSString*)rawValue;
        if (key.length == 0 || key.length > 128 || value.length > 64 * 1024 ||
            [key rangeOfString:@"="].location != NSNotFound) {
            writeDiagnostic(@"environment entry exceeds limits");
            return false;
        }
        // Runner identity and bundle transport remain authoritative.
        if ([key hasPrefix:@"MOSAIC_RUNNER_"] || [key isEqualToString:@"MOSAIC_GUEST_BUNDLE_PATH"] ||
            [key isEqualToString:@"MOSAIC_GUEST_FRAME_KEY"]) continue;
        setenv(key.UTF8String, value.UTF8String, 1);
    }
    return true;
}

bool contextRelativeIO(NSDictionary* context) {
    id layout = context[@"ioLayout"];
    return [layout isKindOfClass:NSString.class] && [layout isEqualToString:@"context-relative-v1"];
}

bool inheritedPTYIO(NSDictionary* context) {
    id layout = context[@"ioLayout"];
    return [layout isKindOfClass:NSString.class] && [layout isEqualToString:@"pty-v1"];
}

NSString* invocationIOPath(NSDictionary* context, NSString* key, NSString* invocationRoot) {
    NSString* requested = [context[key] isKindOfClass:NSString.class] ? context[key] : nil;
    if (requested.length == 0 || invocationRoot.length == 0 ||
        [requested hasPrefix:@"/"] || [requested isEqualToString:@"."] ||
        [requested isEqualToString:@".."] || ![requested.lastPathComponent isEqualToString:requested]) return nil;
    // The invocation directory itself was already validated against the shared
    // VFS. Keep stdio files as direct children so a not-yet-created output file
    // never needs symlink/canonical-path resolution to prove containment.
    return [invocationRoot stringByAppendingPathComponent:requested];
}

bool attachInput(NSDictionary* context, NSString* bundlePath, NSString* root,
                 NSString* invocationRoot) {
    NSString* requested = [context[@"stdin"] isKindOfClass:NSString.class] ? context[@"stdin"] : nil;
    NSString* path = @"/dev/null";
    if (requested.length > 0) {
        if (contextRelativeIO(context)) {
            path = invocationIOPath(context, @"stdin", invocationRoot);
            if (path.length == 0) {
                writeDiagnostic(@"invalid context-relative stdin path");
                return false;
            }
        } else if ([requested hasPrefix:@"/"]) {
            if (!pathWithin(root, requested)) {
                writeDiagnostic(@"stdin path escapes VFS root");
                return false;
            }
            path = requested.stringByStandardizingPath;
        } else {
            if ([requested.pathComponents containsObject:@".."]) {
                writeDiagnostic(@"invalid stdin resource path");
                return false;
            }
            path = [bundlePath stringByAppendingPathComponent:requested].stringByStandardizingPath;
        }
    }
    int inputFlags = O_RDONLY | O_CLOEXEC;
#ifdef O_NOFOLLOW
    if (contextRelativeIO(context)) inputFlags |= O_NOFOLLOW;
#endif
    const int input = open(path.fileSystemRepresentation, inputFlags);
    bool safeInput = input >= 0;
    if (safeInput && contextRelativeIO(context)) {
        struct stat attributes = {};
        safeInput = fstat(input, &attributes) == 0 && S_ISREG(attributes.st_mode) &&
            attributes.st_nlink == 1;
    }
    if (!safeInput || dup2(input, STDIN_FILENO) < 0) {
        if (input >= 0) close(input);
        writeDiagnostic(@"cannot attach stdin");
        return false;
    }
    close(input);
    return true;
}

bool attachOutput(NSDictionary* context, NSString* key, NSString* root,
                  NSString* invocationRoot, int descriptor, NSString* label) {
    NSString* path = nil;
    if (contextRelativeIO(context)) {
        path = invocationIOPath(context, key, invocationRoot);
    } else {
        NSString* requested = [context[key] isKindOfClass:NSString.class] ? context[key] : nil;
        if (requested.length > 0 && [requested hasPrefix:@"/"] && pathWithin(root, requested))
            path = requested.stringByStandardizingPath;
    }
    if (path.length == 0) {
        writeDiagnostic([NSString stringWithFormat:@"invalid %@ path", label]);
        return false;
    }
    int flags = O_WRONLY | O_CREAT | O_CLOEXEC;
#ifdef O_NOFOLLOW
    flags |= O_NOFOLLOW;
#endif
    const int output = open(path.fileSystemRepresentation, flags, 0600);
    struct stat attributes = {};
    const bool safeOutput = output >= 0 && fstat(output, &attributes) == 0 &&
        S_ISREG(attributes.st_mode) && attributes.st_nlink == 1;
    if (!safeOutput || ftruncate(output, 0) != 0 || dup2(output, descriptor) < 0) {
        if (output >= 0) close(output);
        writeDiagnostic([NSString stringWithFormat:@"cannot attach %@", label]);
        return false;
    }
    close(output);
    return true;
}

bool applyContext(NSDictionary* context, NSString* bundlePath, NSString* invocationRoot) {
    if (!applyEnvironment(context)) return false;

    NSString* root = [context[@"root"] isKindOfClass:NSString.class] ? context[@"root"] : nil;
    NSString* cwd = [context[@"workingDirectory"] isKindOfClass:NSString.class]
        ? context[@"workingDirectory"] : root;
    NSString* identity = [context[@"executableIdentity"] isKindOfClass:NSString.class]
        ? context[@"executableIdentity"] : nil;
    if (root.length == 0 || cwd.length == 0 || identity.length == 0 ||
        ![root hasPrefix:@"/"] || !pathWithin(root, cwd)) {
        writeDiagnostic(@"invalid VFS root/cwd/executable identity");
        return false;
    }

    setenv("MOSAIC_GUEST_ROOT", root.fileSystemRepresentation, 1);
    setenv("MOSAIC_CLI_ROOT", root.fileSystemRepresentation, 1); // legacy provider ABI alias
    setenv("MOSAIC_CLI_CWD", cwd.fileSystemRepresentation, 1);
    setenv("MOSAIC_GUEST_EXECUTABLE_PATH", identity.UTF8String, 1);
    if (chdir(cwd.fileSystemRepresentation) != 0) {
        writeDiagnostic(@"cannot enter requested working directory");
        return false;
    }

    // A PTY is attached by the App Extension immediately before entering this
    // trampoline. Preserve fd 0/1/2 exactly: replacing them with invocation files
    // would make isatty()/termios fail inside interactive Darwin CLIs.
    if (inheritedPTYIO(context)) {
        const char* virtualTTY = getenv("MOSAIC_VTTY");
        const char* virtualTTYContext = getenv("MOSAIC_VTTY_CONTEXT");
        if (virtualTTY == nullptr || virtualTTY[0] != '1' ||
            virtualTTYContext == nullptr || virtualTTYContext[0] == '\0') {
            writeDiagnostic(@"runner requested terminal I/O without a virtual TTY context");
            return false;
        }
        return true;
    }

    // Attach stdout/stderr last: setup diagnostics before this point remain in
    // the runner log, while every byte produced by the payload is isolated from
    // runner heartbeat/progress output and can be returned verbatim to the shell.
    if (!attachInput(context, bundlePath, root, invocationRoot)) return false;
    if (!attachOutput(context, @"stdout", root, invocationRoot, STDOUT_FILENO, @"stdout")) return false;
    if (!attachOutput(context, @"stderr", root, invocationRoot, STDERR_FILENO, @"stderr")) return false;
    return true;
}
}  // namespace

int main(int argc, char** argv) {
    @autoreleasepool {
        const char* rawBundle = getenv("MOSAIC_GUEST_BUNDLE_PATH");
        if (rawBundle == nullptr || rawBundle[0] == '\0') {
            writeDiagnostic(@"runner did not expose guest bundle path");
            return 126;
        }
        NSString* bundlePath = [NSString stringWithUTF8String:rawBundle];
        if (argc < 2 || argv[1] == nullptr) {
            writeDiagnostic(@"missing invocation context path");
            return 126;
        }
        NSString* contextPath = [NSString stringWithUTF8String:argv[1]];
        NSURL* vfsContainer = [NSFileManager.defaultManager
            containerURLForSecurityApplicationGroupIdentifier:@"group.dev.mosaic.vfs"];
        NSString* vfsRoot = [[vfsContainer URLByAppendingPathComponent:@"MosaicVFS" isDirectory:YES] path];
        if (vfsRoot.length == 0 || contextPath.length == 0 || !pathWithin(vfsRoot, contextPath)) {
            writeDiagnostic(@"invocation context escapes Mosaic VFS");
            return 126;
        }
        NSDictionary* context = [NSDictionary dictionaryWithContentsOfFile:contextPath];
        NSString* invocationRoot = contextPath.stringByDeletingLastPathComponent;
        if (![context isKindOfClass:NSDictionary.class] ||
            !applyContext(context, bundlePath, invocationRoot)) return 126;

        NSArray* rawArguments = [context[@"arguments"] isKindOfClass:NSArray.class]
            ? context[@"arguments"] : nil;
        if (rawArguments == nil || rawArguments.count == 0 || rawArguments.count > 512) {
            writeDiagnostic(@"invalid serialized CLI argv");
            return 126;
        }

        std::vector<std::string> ownedArguments;
        ownedArguments.reserve(rawArguments.count);
        for (id rawArgument in rawArguments) {
            if (![rawArgument isKindOfClass:NSString.class] ||
                [rawArgument lengthOfBytesUsingEncoding:NSUTF8StringEncoding] > 64 * 1024) {
                writeDiagnostic(@"invalid serialized CLI argv entry");
                return 126;
            }
            ownedArguments.emplace_back([rawArgument UTF8String] ?: "");
        }
        std::vector<char*> targetArgv;
        targetArgv.reserve(ownedArguments.size() + 1);
        for (auto& argument : ownedArguments) targetArgv.push_back(argument.data());
        targetArgv.push_back(nullptr);

        // Install the guest process identity before dlopen. dyld executes image
        // initializers/constructors while loading the payload, and those must see
        // the same argc/argv/envp/progname that LC_MAIN receives later.
        char** guestEnviron = mosaicDarwinEffectiveEnvironment(nullptr);
        ProcessGlobalsScope processGlobals;
        processGlobals.install((int)ownedArguments.size(), targetArgv.data(), guestEnviron);

        NSString* payloadString = [bundlePath
            stringByAppendingPathComponent:@"Contents/Frameworks/MosaicCLIPayload"];
        std::filesystem::path payload(payloadString.fileSystemRepresentation);
        void* handle = dlopen(payload.c_str(), RTLD_NOW | RTLD_LOCAL);
        if (handle == nullptr) {
            const char* reason = dlerror();
            writeDiagnostic([NSString stringWithFormat:@"cannot load payload: %s",
                reason != nullptr ? reason : "unknown dyld error"]);
            return 126;
        }
        const LoadedEntry loadedEntry = findEntry(handle, payload);
        ToolMain entry = loadedEntry.entry;
        if (entry == nullptr) {
            writeDiagnostic([NSString stringWithFormat:
                @"payload has no callable entry (LC_MAIN: %s)",
                mosaicDarwinEntryStatusName(loadedEntry.lcMainStatus)]);
            return 126;
        }
        if (const char* diagnostics = getenv("MOSAIC_CLI_IMAGE_DIAGNOSTICS");
            diagnostics != nullptr && diagnostics[0] == '1') {
            char line[256];
            const int written = snprintf(
                line, sizeof(line),
                "[MosaicCLI] payload-header=%p slide=0x%llx entry=%p source=%s lc-main=%s\n",
                (const void*)loadedEntry.header,
                (unsigned long long)(uintptr_t)loadedEntry.slide,
                (const void*)entry,
                loadedEntry.usedLCMain ? "LC_MAIN" : "exported-main",
                mosaicDarwinEntryStatusName(loadedEntry.lcMainStatus));
            if (written > 0) {
                const size_t length = (size_t)written < sizeof(line)
                    ? (size_t)written : sizeof(line) - 1;
                (void)write(STDERR_FILENO, line, length);
            }
        }

        NSString* guestIdentity = [context[@"executableIdentity"] isKindOfClass:NSString.class]
            ? context[@"executableIdentity"] : @"";
        std::string appleExecutablePath = "executable_path=";
        appleExecutablePath += guestIdentity.fileSystemRepresentation ?: "";
        char* appleVector[] = {appleExecutablePath.data(), nullptr};

        int status = entry((int)ownedArguments.size(), targetArgv.data(), guestEnviron, appleVector);

        // The runner calls this main as a function; returning from the target
        // does not invoke libc exit(), so flush process stdio explicitly before
        // control returns to the runner and it publishes the terminal response.
        fflush(nullptr);
        return status;
    }
}
