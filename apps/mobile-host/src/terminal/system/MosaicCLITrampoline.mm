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

#include <dlfcn.h>
#include <fcntl.h>
#include <mach-o/dyld.h>
#include <mach-o/loader.h>
#include <unistd.h>

#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <string>
#include <vector>

namespace {
using ToolMain = int (*)(int, char**);

uint64_t entryOffset(const mach_header_64* header) {
    if (header == nullptr || header->magic != MH_MAGIC_64) return 0;
    const uint8_t* cursor = reinterpret_cast<const uint8_t*>(header) + sizeof(*header);
    for (uint32_t index = 0; index < header->ncmds; ++index) {
        const auto* command = reinterpret_cast<const load_command*>(cursor);
        if (command->cmdsize < sizeof(load_command)) return 0;
        if (command->cmd == LC_MAIN && command->cmdsize >= sizeof(entry_point_command)) {
            return reinterpret_cast<const entry_point_command*>(command)->entryoff;
        }
        cursor += command->cmdsize;
    }
    return 0;
}

ToolMain findEntry(void* handle, const std::filesystem::path& payload) {
    if (handle == nullptr) return nullptr;
    if (void* symbol = dlsym(handle, "main")) return reinterpret_cast<ToolMain>(symbol);

    std::error_code ec;
    const auto canonicalPayload = std::filesystem::weakly_canonical(payload, ec);
    if (ec) return nullptr;
    for (uint32_t index = 0; index < _dyld_image_count(); ++index) {
        const char* rawName = _dyld_get_image_name(index);
        if (rawName == nullptr) continue;
        ec.clear();
        const auto candidate = std::filesystem::weakly_canonical(rawName, ec);
        if (ec || candidate != canonicalPayload) continue;
        const auto* header = reinterpret_cast<const mach_header_64*>(_dyld_get_image_header(index));
        const uint64_t offset = entryOffset(header);
        if (offset != 0) {
            return reinterpret_cast<ToolMain>(reinterpret_cast<uintptr_t>(header) + offset);
        }
    }
    return nullptr;
}

bool pathWithin(NSString* root, NSString* candidate) {
    if (root.length == 0 || candidate.length == 0) return false;
    NSString* cleanRoot = root.stringByStandardizingPath;
    NSString* cleanCandidate = candidate.stringByStandardizingPath;
    if ([cleanCandidate isEqualToString:cleanRoot]) return true;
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

bool attachInput(NSDictionary* context, NSString* bundlePath, NSString* root) {
    NSString* requested = [context[@"stdin"] isKindOfClass:NSString.class] ? context[@"stdin"] : nil;
    NSString* path = @"/dev/null";
    if (requested.length > 0) {
        if ([requested hasPrefix:@"/"]) {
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
    const int input = open(path.fileSystemRepresentation, O_RDONLY);
    if (input < 0 || dup2(input, STDIN_FILENO) < 0) {
        if (input >= 0) close(input);
        writeDiagnostic(@"cannot attach stdin");
        return false;
    }
    close(input);
    return true;
}

bool attachOutput(NSDictionary* context, NSString* key, NSString* root,
                  int descriptor, NSString* label) {
    NSString* path = [context[key] isKindOfClass:NSString.class] ? context[key] : nil;
    if (path.length == 0 || ![path hasPrefix:@"/"] || !pathWithin(root, path)) {
        writeDiagnostic([NSString stringWithFormat:@"invalid %@ path", label]);
        return false;
    }
    const int output = open(path.fileSystemRepresentation,
                            O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (output < 0 || dup2(output, descriptor) < 0) {
        if (output >= 0) close(output);
        writeDiagnostic([NSString stringWithFormat:@"cannot attach %@", label]);
        return false;
    }
    close(output);
    return true;
}

bool applyContext(NSDictionary* context, NSString* bundlePath) {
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

    setenv("MOSAIC_CLI_ROOT", root.fileSystemRepresentation, 1);
    setenv("MOSAIC_CLI_CWD", cwd.fileSystemRepresentation, 1);
    setenv("MOSAIC_GUEST_EXECUTABLE_PATH", identity.UTF8String, 1);
    if (chdir(cwd.fileSystemRepresentation) != 0) {
        writeDiagnostic(@"cannot enter requested working directory");
        return false;
    }

    // Attach stdout/stderr last: setup diagnostics before this point remain in
    // the runner log, while every byte produced by the payload is isolated from
    // runner heartbeat/progress output and can be returned verbatim to the shell.
    if (!attachInput(context, bundlePath, root)) return false;
    if (!attachOutput(context, @"stdout", root, STDOUT_FILENO, @"stdout")) return false;
    if (!attachOutput(context, @"stderr", root, STDERR_FILENO, @"stderr")) return false;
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
        if (![context isKindOfClass:NSDictionary.class] || !applyContext(context, bundlePath)) return 126;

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
        ToolMain entry = findEntry(handle, payload);
        if (entry == nullptr) {
            writeDiagnostic(@"payload has no callable LC_MAIN/main entry");
            return 126;
        }

        int status = 126;
        // Runner argv is [trampoline, context-path, original-command, arg1, ...].
        // Strip the private context argument before transferring control so the
        // payload observes exactly the argv that CommandRuntime resolved.
        if (argc <= 2) {
            NSString* identity = context[@"executableIdentity"];
            std::string argvZero(identity.UTF8String ?: "mosaic-cli");
            char* targetArgv[] = {argvZero.data(), nullptr};
            status = entry(1, targetArgv);
        } else {
            status = entry(argc - 2, argv + 2);
        }
        // The runner calls this main as a function; returning from the target
        // does not invoke libc exit(), so flush process stdio explicitly before
        // control returns to the runner and it publishes the terminal response.
        fflush(nullptr);
        return status;
    }
}
