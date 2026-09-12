/*
 * Mosaic — native Apple guest path adapter.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: preserves @executable_path semantics when Apple guest images are
 * loaded by Mosaic's separate runner executable. Converted main images anchor
 * directly at @loader_path; embedded images derive a path back to Guest.app.
 */
#import "MosaicMachO.h"

#import <mach-o/loader.h>

#include <cstring>

namespace {

NSError* EmbeddedPathError(NSString* message) {
    return [NSError errorWithDomain:@"dev.mosaic.macho.native-embedded"
                               code:1
                           userInfo:@{NSLocalizedDescriptionKey : message}];
}

NSString* LoaderAnchorForBundleRelativePath(NSString* relativePath, NSError** error) {
    if (relativePath.length == 0 || relativePath.isAbsolutePath) {
        if (error != nullptr) *error = EmbeddedPathError(@"Percorso embedded non relativo al bundle.");
        return nil;
    }
    NSArray<NSString*>* components = relativePath.pathComponents;
    if (components.count == 0) {
        if (error != nullptr) *error = EmbeddedPathError(@"Percorso embedded vuoto.");
        return nil;
    }
    for (NSString* component in components) {
        if (component.length == 0 || [component isEqualToString:@"."] ||
            [component isEqualToString:@".."] || [component isEqualToString:@"/"]) {
            if (error != nullptr) *error = EmbeddedPathError(@"Percorso embedded con traversal non valido.");
            return nil;
        }
    }

    NSMutableString* anchor = [NSMutableString stringWithString:@"@loader_path"];
    // The last path component is the Mach-O file itself. Every preceding
    // component is one directory that must be traversed upward to recover the
    // primary Guest.app root that @executable_path originally referenced.
    for (NSUInteger index = 1; index < components.count; ++index) {
        [anchor appendString:@"/.."];
    }
    return anchor;
}

NSString* ReanchoredExecutablePath(NSString* path, NSString* loaderAnchor) {
    static NSString* const executableAnchor = @"@executable_path";
    if ([path isEqualToString:executableAnchor]) return loaderAnchor;
    NSString* prefix = [executableAnchor stringByAppendingString:@"/"];
    if (![path hasPrefix:prefix]) return nil;
    return [loaderAnchor stringByAppendingString:
        [path substringFromIndex:executableAnchor.length]];
}

BOOL RewriteCommandString(struct load_command* command,
                          uint32_t offset,
                          NSString* replacement) {
    if (command == nullptr || offset >= command->cmdsize) return NO;
    const char* utf8 = replacement.UTF8String;
    const size_t length = utf8 != nullptr ? std::strlen(utf8) + 1u : 0u;
    const size_t capacity = command->cmdsize - offset;
    if (length == 0 || length > capacity) return NO;
    char* destination = reinterpret_cast<char*>(command) + offset;
    std::memset(destination, 0, capacity);
    std::memcpy(destination, utf8, length);
    return YES;
}

BOOL RewriteExecutableAnchors(struct mach_header_64* header,
                              NSString* loaderAnchor,
                              NSError** error) {
    uint8_t* cursor = reinterpret_cast<uint8_t*>(header) + sizeof(*header);
    uint8_t* commandsEnd = cursor + header->sizeofcmds;
    for (uint32_t index = 0; index < header->ncmds; ++index) {
        if (cursor + sizeof(struct load_command) > commandsEnd) {
            if (error != nullptr) *error = EmbeddedPathError(@"Load command guest troncati.");
            return NO;
        }
        auto* command = reinterpret_cast<struct load_command*>(cursor);
        if (command->cmdsize < sizeof(struct load_command) ||
            cursor + command->cmdsize > commandsEnd) {
            if (error != nullptr) *error = EmbeddedPathError(@"Load command guest non valido.");
            return NO;
        }

        uint32_t stringOffset = 0;
        if (command->cmd == LC_LOAD_DYLIB || command->cmd == LC_LOAD_WEAK_DYLIB ||
            command->cmd == LC_REEXPORT_DYLIB || command->cmd == LC_LOAD_UPWARD_DYLIB) {
            if (command->cmdsize < sizeof(struct dylib_command)) {
                if (error != nullptr) *error = EmbeddedPathError(@"Dipendenza guest troncata.");
                return NO;
            }
            stringOffset = reinterpret_cast<struct dylib_command*>(command)->dylib.name.offset;
        } else if (command->cmd == LC_RPATH) {
            if (command->cmdsize < sizeof(struct rpath_command)) {
                if (error != nullptr) *error = EmbeddedPathError(@"LC_RPATH guest troncato.");
                return NO;
            }
            stringOffset = reinterpret_cast<struct rpath_command*>(command)->path.offset;
        } else {
            cursor += command->cmdsize;
            continue;
        }

        if (stringOffset >= command->cmdsize) {
            if (error != nullptr) *error = EmbeddedPathError(@"Offset percorso guest non valido.");
            return NO;
        }
        const char* raw = reinterpret_cast<const char*>(command) + stringOffset;
        const size_t capacity = command->cmdsize - stringOffset;
        if (std::memchr(raw, '\0', capacity) == nullptr) {
            if (error != nullptr) *error = EmbeddedPathError(@"Percorso guest non terminato.");
            return NO;
        }
        NSString* path = [NSString stringWithUTF8String:raw];
        NSString* replacement = ReanchoredExecutablePath(path, loaderAnchor);
        if (replacement != nil && !RewriteCommandString(command, stringOffset, replacement)) {
            if (error != nullptr) {
                *error = EmbeddedPathError([NSString stringWithFormat:
                    @"Il load command di %@ non ha spazio per preservare @executable_path dalla posizione %@.",
                    path, loaderAnchor]);
            }
            return NO;
        }
        cursor += command->cmdsize;
    }
    return YES;
}

}  // namespace

NSData* MOSAICPatchConvertedGuestExecutablePaths(NSData* machO, NSError** error) {
    MOSAICMachOInfo* info = MOSAICParseMachO(machO, error);
    if (info == nil) return nil;
    // This adapter is intentionally post-conversion: the core patcher owns
    // MH_EXECUTE -> MH_DYLIB, platform normalization and signing layout.
    if (info.filetype != MH_DYLIB) {
        if (error != nullptr) {
            *error = EmbeddedPathError(@"Il main guest convertito non è una dylib Mach-O.");
        }
        return nil;
    }

    NSMutableData* patched = [machO mutableCopy];
    auto* header = reinterpret_cast<struct mach_header_64*>(patched.mutableBytes);
    if (!RewriteExecutableAnchors(header, @"@loader_path", error)) return nil;
    return patched;
}

NSData* MOSAICPatchNativeEmbeddedMachO(NSData* machO,
                                       NSString* bundleRelativePath,
                                       NSError** error) {
    MOSAICMachOInfo* info = MOSAICParseMachO(machO, error);
    if (info == nil) return nil;
    if (info.filetype != MH_DYLIB && info.filetype != MH_BUNDLE) {
        if (error != nullptr) {
            *error = EmbeddedPathError(
                @"L'immagine native embedded non è una dylib/framework o un bundle Mach-O.");
        }
        return nil;
    }

    NSString* loaderAnchor = LoaderAnchorForBundleRelativePath(bundleRelativePath, error);
    if (loaderAnchor == nil) return nil;
    NSMutableData* patched = [machO mutableCopy];
    auto* header = reinterpret_cast<struct mach_header_64*>(patched.mutableBytes);
    if (!RewriteExecutableAnchors(header, loaderAnchor, error)) return nil;
    return patched;
}
