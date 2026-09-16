#import "MosaicMachO.h"

#import <mach-o/fat.h>
#import <mach-o/fixup-chains.h>
#import <mach-o/loader.h>
#import <mach-o/nlist.h>
#import <TargetConditionals.h>

#include <mosaic/compatibility/ShimRegistry.h>

// AOT container layout (must match src/aot/include/mosaic/aot/AOTImage.h).
static const uint32_t kMosaicAOTMagic = 0x4D4F5341;  // "MOSA"

typedef struct {
    uint32_t magic;
    uint32_t version;
    uint64_t baseAddress;
    uint64_t imageSize;
    uint64_t entryPointAddress;
    uint64_t segmentCount;
    uint64_t payloadOffset;
    uint64_t codeSignatureSize;
} MOSAICAOTHeader;

typedef struct {
    uint64_t vmAddress;
    uint64_t vmSize;
    uint64_t fileOffset;
    uint32_t protections;
    char name[16];
} MOSAICAOTSegmentDescriptor;

// Command constants (mach-o/loader.h lacks a few on older SDKs).
static const uint32_t kLCVersionMinIPhoneOS = 0x25;
static const uint32_t kLCBuildVersion = 0x32;
static const uint32_t kPlatformIOS = 2;
// MH_NO_REEXPORTED_DYLIBS = 0x100000 (LiveContainer's LCPatchExecSlice sets it).
// NB: 0x400 is MH_NO_DYNAMIC_ACCESS — that flag would forbid dlopen entirely.
static const uint32_t kMHNoReexportedDylibs = 0x00100000;
static const uint32_t kMHPIE = 0x00200000;

static NSError* MachOError(NSString* message) {
    return [NSError errorWithDomain:@"dev.mosaic.macho" code:1 userInfo:@{
        NSLocalizedDescriptionKey : message
    }];
}

static uint32_t Align8(uint32_t value) {
    return (value + 7) & ~7u;
}

static uint32_t Align16(uint64_t value) {
    return (uint32_t)((value + 15) & ~15ull);
}

static uint32_t AlignPage(uint64_t value) {
    // arm64 iOS devices use 16 KiB VM pages. `__LINKEDIT.vmsize` must be
    // aligned to that same page size or AMFI reports the embedded signature as
    // invalid when dyld loads a provider from app data. Keep the 4 KiB value
    // for macOS/unit-test tooling.
#if TARGET_OS_IOS && defined(__arm64__)
    const uint64_t pageSize = 16384;
#else
    const uint64_t pageSize = 4096;
#endif
    return (uint32_t)((value + pageSize - 1) & ~(pageSize - 1));
}

static void NormalizeDarwinExtendedSymbol(char* symbol, size_t capacity) {
    if (symbol == nullptr || capacity == 0) return;
    char* terminator = (char*)memchr(symbol, '\0', capacity);
    if (terminator == nullptr) return;
    static const char suffix[] = "$DARWIN_EXTSN";
    const size_t symbolLength = (size_t)(terminator - symbol);
    const size_t suffixLength = sizeof(suffix) - 1;
    if (symbolLength >= suffixLength &&
        memcmp(symbol + symbolLength - suffixLength, suffix, suffixLength) == 0) {
        symbol[symbolLength - suffixLength] = '\0';
    }
}

static BOOL NormalizeHostToolImports(NSMutableData* image, NSError** error) {
    if (image.length < sizeof(struct mach_header_64)) {
        if (error != nullptr) {
            *error = MachOError(@"Immagine host tool troncata.");
        }
        return NO;
    }

    uint8_t* bytes = (uint8_t*)image.mutableBytes;
    struct mach_header_64* header = (struct mach_header_64*)bytes;
    uint8_t* cursor = bytes + sizeof(*header);
    struct symtab_command* symtab = nullptr;
    struct linkedit_data_command* chainedFixups = nullptr;
    for (uint32_t index = 0; index < header->ncmds; ++index) {
        const uint64_t offset = (uint64_t)(cursor - bytes);
        if (offset + sizeof(struct load_command) > image.length) break;
        struct load_command* command = (struct load_command*)cursor;
        if (command->cmdsize < sizeof(struct load_command) ||
            offset + command->cmdsize > image.length) break;
        if (command->cmd == LC_SYMTAB && command->cmdsize >= sizeof(struct symtab_command)) {
            symtab = (struct symtab_command*)command;
        } else if (command->cmd == LC_DYLD_CHAINED_FIXUPS &&
                   command->cmdsize >= sizeof(struct linkedit_data_command)) {
            chainedFixups = (struct linkedit_data_command*)command;
        }
        cursor += command->cmdsize;
    }
    if (symtab == nullptr) {
        if (error != nullptr) {
            *error = MachOError(@"LC_SYMTAB mancante nell'host tool.");
        }
        return NO;
    }

    const uint64_t symbolsEnd = (uint64_t)symtab->symoff +
        (uint64_t)symtab->nsyms * sizeof(struct nlist_64);
    const uint64_t stringsEnd = (uint64_t)symtab->stroff + symtab->strsize;
    if (symbolsEnd > image.length || stringsEnd > image.length) {
        if (error != nullptr) {
            *error = MachOError(@"Tabella simboli non valida nell'host tool.");
        }
        return NO;
    }

    struct nlist_64* symbols = (struct nlist_64*)(bytes + symtab->symoff);
    char* strings = (char*)(bytes + symtab->stroff);
    for (uint32_t index = 0; index < symtab->nsyms; ++index) {
        const uint32_t stringOffset = symbols[index].n_un.n_strx;
        if (stringOffset == 0 || stringOffset >= symtab->strsize) continue;
        NormalizeDarwinExtendedSymbol(strings + stringOffset,
                                      symtab->strsize - stringOffset);
    }

    // Modern ld emits imported names a second time in chained-fixup metadata.
    // dyld binds from this pool rather than LC_SYMTAB, so both representations
    // must be normalized together.
    if (chainedFixups != nullptr) {
        const uint64_t payloadEnd = (uint64_t)chainedFixups->dataoff +
            chainedFixups->datasize;
        if (payloadEnd > image.length ||
            chainedFixups->datasize < sizeof(struct dyld_chained_fixups_header)) {
            if (error != nullptr) {
                *error = MachOError(@"LC_DYLD_CHAINED_FIXUPS non valido nell'host tool.");
            }
            return NO;
        }
        uint8_t* payload = bytes + chainedFixups->dataoff;
        struct dyld_chained_fixups_header* fixups =
            (struct dyld_chained_fixups_header*)payload;
        if (fixups->symbols_format != 0 ||
            fixups->imports_offset >= chainedFixups->datasize ||
            fixups->symbols_offset >= chainedFixups->datasize) {
            if (error != nullptr) {
                *error = MachOError(@"Formato chained-fixup non supportato nell'host tool.");
            }
            return NO;
        }

        size_t importSize = 0;
        switch (fixups->imports_format) {
            case DYLD_CHAINED_IMPORT:
                importSize = sizeof(struct dyld_chained_import);
                break;
            case DYLD_CHAINED_IMPORT_ADDEND:
                importSize = sizeof(struct dyld_chained_import_addend);
                break;
            case DYLD_CHAINED_IMPORT_ADDEND64:
                importSize = sizeof(struct dyld_chained_import_addend64);
                break;
            default:
                if (error != nullptr) {
                    *error = MachOError(@"Tabella import chained-fixup non supportata.");
                }
                return NO;
        }
        const uint64_t importsEnd = (uint64_t)fixups->imports_offset +
            (uint64_t)fixups->imports_count * importSize;
        if (importsEnd > chainedFixups->datasize) {
            if (error != nullptr) {
                *error = MachOError(@"Tabella import chained-fixup troncata.");
            }
            return NO;
        }

        char* chainedStrings = (char*)payload + fixups->symbols_offset;
        const size_t chainedStringsSize = chainedFixups->datasize - fixups->symbols_offset;
        for (uint32_t index = 0; index < fixups->imports_count; ++index) {
            const uint8_t* importEntry = payload + fixups->imports_offset + index * importSize;
            uint32_t nameOffset = 0;
            if (fixups->imports_format == DYLD_CHAINED_IMPORT) {
                nameOffset = ((const struct dyld_chained_import*)importEntry)->name_offset;
            } else if (fixups->imports_format == DYLD_CHAINED_IMPORT_ADDEND) {
                nameOffset = ((const struct dyld_chained_import_addend*)importEntry)->name_offset;
            } else {
                nameOffset = ((const struct dyld_chained_import_addend64*)importEntry)->name_offset;
            }
            if (nameOffset < chainedStringsSize) {
                NormalizeDarwinExtendedSymbol(chainedStrings + nameOffset,
                                              chainedStringsSize - nameOffset);
            }
        }
    }
    return YES;
}

static BOOL IsMachO64Magic(uint32_t magic) {
    return magic == MH_MAGIC_64 || magic == MH_CIGAM_64;
}

static uint32_t MinimumLoadCommandSize(uint32_t command) {
    switch (command) {
        case LC_SEGMENT_64: return (uint32_t)sizeof(struct segment_command_64);
        case LC_SYMTAB: return (uint32_t)sizeof(struct symtab_command);
        case LC_LOAD_DYLIB:
        case LC_ID_DYLIB:
        case LC_LOAD_WEAK_DYLIB:
        case LC_REEXPORT_DYLIB:
        case LC_LAZY_LOAD_DYLIB:
        case LC_LOAD_UPWARD_DYLIB:
            return (uint32_t)sizeof(struct dylib_command);
        case LC_LOAD_DYLINKER:
        case LC_ID_DYLINKER:
            return (uint32_t)sizeof(struct dylinker_command);
        case LC_RPATH: return (uint32_t)sizeof(struct rpath_command);
        case LC_CODE_SIGNATURE:
        case LC_DYLD_CHAINED_FIXUPS:
#ifdef LC_DYLD_EXPORTS_TRIE
        case LC_DYLD_EXPORTS_TRIE:
#endif
        case LC_FUNCTION_STARTS:
        case LC_DATA_IN_CODE:
            return (uint32_t)sizeof(struct linkedit_data_command);
        case LC_MAIN: return (uint32_t)sizeof(struct entry_point_command);
        case kLCBuildVersion: return (uint32_t)sizeof(struct build_version_command);
        case LC_VERSION_MIN_MACOSX:
        case LC_VERSION_MIN_IPHONEOS:
        case LC_VERSION_MIN_TVOS:
        case LC_VERSION_MIN_WATCHOS:
            return (uint32_t)sizeof(struct version_min_command);
        default: return (uint32_t)sizeof(struct load_command);
    }
}

static uint32_t LoadCommandSlack(const struct mach_header_64* header, size_t imageLength) {
    if (header == nullptr || imageLength < sizeof(*header) ||
        header->sizeofcmds > imageLength - sizeof(*header)) return 0;

    const uint8_t* base = reinterpret_cast<const uint8_t*>(header);
    const uint8_t* cursor = base + sizeof(*header);
    const uint8_t* commandsEnd = cursor + header->sizeofcmds;
    uint64_t firstPayload = imageLength;
    for (uint32_t index = 0; index < header->ncmds; ++index) {
        if ((size_t)(commandsEnd - cursor) < sizeof(struct load_command)) return 0;
        const auto* command = reinterpret_cast<const struct load_command*>(cursor);
        if (command->cmdsize < sizeof(struct load_command) ||
            command->cmdsize > (uint32_t)(commandsEnd - cursor)) return 0;
        if (command->cmd == LC_SEGMENT_64 && command->cmdsize >= sizeof(struct segment_command_64)) {
            const auto* segment = reinterpret_cast<const struct segment_command_64*>(cursor);
            if (segment->filesize > 0 && segment->fileoff > (uint64_t)(commandsEnd - base) &&
                segment->fileoff <= imageLength) firstPayload = std::min(firstPayload, segment->fileoff);
            const uint32_t availableSections =
                (command->cmdsize - (uint32_t)sizeof(struct segment_command_64)) /
                (uint32_t)sizeof(struct section_64);
            const uint32_t sectionCount = std::min(segment->nsects, availableSections);
            const auto* sections = reinterpret_cast<const struct section_64*>(
                cursor + sizeof(struct segment_command_64));
            for (uint32_t sectionIndex = 0; sectionIndex < sectionCount; ++sectionIndex) {
                const uint32_t fileOffset = sections[sectionIndex].offset;
                if (fileOffset > (uint32_t)(commandsEnd - base) && fileOffset <= imageLength)
                    firstPayload = std::min(firstPayload, (uint64_t)fileOffset);
            }
        }
        cursor += command->cmdsize;
    }
    const uint64_t commandsOffset = (uint64_t)(commandsEnd - base);
    if (firstPayload <= commandsOffset || firstPayload - commandsOffset > UINT32_MAX) return 0;
    return (uint32_t)(firstPayload - commandsOffset);
}

static BOOL RewriteDylibPath(struct mach_header_64* header, size_t imageLength,
                             struct dylib_command* dylib, NSString* replacement) {
    const uint32_t offset = dylib->dylib.name.offset;
    if (header == nullptr || dylib == nullptr || offset >= dylib->cmdsize) return NO;
    const char* utf8 = replacement.UTF8String;
    const size_t length = utf8 != nullptr ? strlen(utf8) + 1 : 0;
    if (length == 0 || length > UINT32_MAX - offset) return NO;

    const uint32_t oldSize = dylib->cmdsize;
    const uint32_t requiredSize = Align8(offset + (uint32_t)length);
    if (requiredSize > oldSize) {
        const uint32_t growth = requiredSize - oldSize;
        if (LoadCommandSlack(header, imageLength) < growth) return NO;
        uint8_t* base = reinterpret_cast<uint8_t*>(header);
        uint8_t* commandsEnd = base + sizeof(*header) + header->sizeofcmds;
        uint8_t* commandEnd = reinterpret_cast<uint8_t*>(dylib) + oldSize;
        if (commandEnd > commandsEnd) return NO;
        const size_t tailSize = (size_t)(commandsEnd - commandEnd);
        memmove(commandEnd + growth, commandEnd, tailSize);
        memset(commandEnd, 0, growth);
        dylib->cmdsize = requiredSize;
        header->sizeofcmds += growth;
    }

    const size_t capacity = dylib->cmdsize - offset;
    char* destination = reinterpret_cast<char*>(dylib) + offset;
    memset(destination, 0, capacity);
    memcpy(destination, utf8, length);
    return YES;
}

static BOOL RewriteLoadCommandString(struct load_command* command,
                                     uint32_t offset,
                                     NSString* replacement) {
    if (command == nullptr || offset >= command->cmdsize || replacement.length == 0) {
        return NO;
    }
    const char* utf8 = replacement.UTF8String;
    const size_t length = utf8 != nullptr ? strlen(utf8) + 1 : 0;
    const size_t capacity = command->cmdsize - offset;
    if (length == 0 || length > capacity) {
        return NO;
    }
    char* destination = (char*)command + offset;
    memset(destination, 0, capacity);
    memcpy(destination, utf8, length);
    return YES;
}

static NSArray<NSString*>* LexicalPathComponents(NSString* path) {
    NSMutableArray<NSString*>* components = [NSMutableArray array];
    for (NSString* component in path.pathComponents) {
        if ([component isEqualToString:@"."]) continue;
        if ([component isEqualToString:@".."] && components.count > 0 &&
            ![components.lastObject isEqualToString:@".."]) {
            [components removeLastObject];
        } else {
            [components addObject:component];
        }
    }
    return components;
}

static NSString* LoaderRelativeExecutableAnchor(NSString* path,
                                                NSString* imageRelativePath = nil,
                                                NSString* executableRelativePath = nil) {
    static NSString* const executableAnchor = @"@executable_path";
    static NSString* const executablePrefix = @"@executable_path/";
    if (imageRelativePath != nil && executableRelativePath != nil &&
        ([path isEqualToString:executableAnchor] || [path hasPrefix:executablePrefix])) {
        NSString* suffix = [path isEqualToString:executableAnchor]
            ? @"" : [path substringFromIndex:executablePrefix.length];
        NSString* target = [[executableRelativePath.stringByDeletingLastPathComponent
            stringByAppendingPathComponent:suffix] stringByStandardizingPath];
        NSArray<NSString*>* from = LexicalPathComponents(imageRelativePath.stringByDeletingLastPathComponent);
        NSArray<NSString*>* to = LexicalPathComponents(target);
        NSUInteger common = 0;
        while (common < from.count && common < to.count &&
               [from[common] isEqualToString:to[common]]) ++common;
        NSMutableArray<NSString*>* relative = [NSMutableArray arrayWithObject:@"@loader_path"];
        for (NSUInteger index = common; index < from.count; ++index) [relative addObject:@".."];
        for (NSUInteger index = common; index < to.count; ++index) [relative addObject:to[index]];
        return [relative componentsJoinedByString:@"/"];
    }
    if ([path isEqualToString:executableAnchor]) {
        return @"@loader_path";
    }
    if (![path hasPrefix:executablePrefix]) {
        return nil;
    }
    return [@"@loader_path/" stringByAppendingString:
        [path substringFromIndex:executablePrefix.length]];
}

static BOOL RewriteConvertedExecutableAnchors(struct mach_header_64* header,
                                              NSError** error,
                                              NSString* imageRelativePath = nil,
                                              NSString* executableRelativePath = nil) {
    // Once MH_EXECUTE becomes MH_DYLIB, dyld's @executable_path refers to the
    // Mosaic runner executable rather than the original guest main image.
    // @loader_path preserves the exact original anchor for both LC_RPATH and
    // direct load commands because this converted image is loaded from the
    // guest's original Contents/MacOS location.
    uint8_t* cursor = (uint8_t*)header + sizeof(*header);
    for (uint32_t index = 0; index < header->ncmds; ++index) {
        struct load_command* command = (struct load_command*)cursor;
        uint32_t stringOffset = 0;

        if (command->cmd == LC_RPATH) {
            if (command->cmdsize < sizeof(struct rpath_command)) {
                if (error != nullptr) *error = MachOError(@"LC_RPATH troncato.");
                return NO;
            }
            stringOffset = ((struct rpath_command*)command)->path.offset;
        } else if (command->cmd == LC_LOAD_DYLIB ||
                   command->cmd == LC_LOAD_WEAK_DYLIB ||
                   command->cmd == LC_REEXPORT_DYLIB ||
                   command->cmd == LC_LOAD_UPWARD_DYLIB ||
                   command->cmd == LC_LAZY_LOAD_DYLIB) {
            if (command->cmdsize < sizeof(struct dylib_command)) {
                if (error != nullptr) *error = MachOError(@"Load command dylib troncato.");
                return NO;
            }
            stringOffset = ((struct dylib_command*)command)->dylib.name.offset;
        } else {
            cursor += command->cmdsize;
            continue;
        }

        if (stringOffset >= command->cmdsize) {
            if (error != nullptr) *error = MachOError(@"Stringa load command non valida.");
            return NO;
        }
        const char* value = (const char*)command + stringOffset;
        const size_t capacity = command->cmdsize - stringOffset;
        if (memchr(value, '\0', capacity) == nullptr) {
            if (error != nullptr) *error = MachOError(@"Stringa load command non terminata.");
            return NO;
        }

        NSString* path = [NSString stringWithUTF8String:value];
        NSString* replacement = LoaderRelativeExecutableAnchor(path, imageRelativePath,
                                                               executableRelativePath);
        if (replacement != nil &&
            !RewriteLoadCommandString(command, stringOffset, replacement)) {
            if (error != nullptr) {
                *error = MachOError([NSString stringWithFormat:
                    @"Spazio insufficiente per preservare l'anchor di %@ come %@.", path, replacement]);
            }
            return NO;
        }
        cursor += command->cmdsize;
    }
    return YES;
}

static BOOL RewriteGuestPlatforms(struct mach_header_64* header, NSError** error) {
    if (header == nullptr) return NO;
    uint8_t* cursor = (uint8_t*)header + sizeof(*header);
    for (uint32_t index = 0; index < header->ncmds; ++index) {
        struct load_command* command = (struct load_command*)cursor;
        if (command->cmdsize < sizeof(struct load_command)) {
            if (error != nullptr) *error = MachOError(@"Load command piattaforma troncato.");
            return NO;
        }
        if (command->cmd == kLCBuildVersion) {
            if (command->cmdsize < sizeof(struct build_version_command)) {
                if (error != nullptr) *error = MachOError(@"LC_BUILD_VERSION troncato.");
                return NO;
            }
            ((struct build_version_command*)command)->platform = kPlatformIOS;
        } else if (command->cmd == LC_VERSION_MIN_MACOSX ||
                   command->cmd == LC_VERSION_MIN_TVOS ||
                   command->cmd == LC_VERSION_MIN_WATCHOS) {
            if (command->cmdsize < sizeof(struct version_min_command)) {
                if (error != nullptr) *error = MachOError(@"LC_VERSION_MIN troncato.");
                return NO;
            }
            ((struct version_min_command*)command)->cmd = kLCVersionMinIPhoneOS;
        }
        cursor += command->cmdsize;
    }
    return YES;
}

static NSString* CompatibilityReplacement(NSString* path) {
    if (path.length == 0) {
        return nil;
    }
    static const mosaic::compatibility::ShimRegistry registry =
        mosaic::compatibility::ShimRegistry::makeDefault();
    const char* utf8 = path.UTF8String;
    if (utf8 == nullptr) {
        return nil;
    }
    const auto replacement = registry.replacementForInstallName(utf8);
    if (!replacement.has_value()) {
        return nil;
    }
    return [NSString stringWithUTF8String:replacement->c_str()];
}

static NSString* CanonicalNativeFrameworkPath(NSString* path) {
    const BOOL systemFramework = [path hasPrefix:@"/System/Library/Frameworks/"];
    const BOOL privateFramework = [path hasPrefix:@"/System/Library/PrivateFrameworks/"];
    if ((!systemFramework && !privateFramework) ||
        ![path containsString:@".framework/Versions/"]) {
        return nil;
    }

    // macOS public and private frameworks may carry one or more
    // `Versions/<revision>` components that do not exist in iOS' dyld shared
    // cache. Strip only those framework-version components and preserve every
    // other path component, including nested subframeworks. Compatibility
    // redirects are still resolved by ShimRegistry before this mechanical step.
    NSMutableString* rewritten = [path mutableCopy];
    BOOL changed = NO;
    while (YES) {
        NSRange marker = [rewritten rangeOfString:@".framework/Versions/"];
        if (marker.location == NSNotFound) break;
        const NSUInteger versionStart = NSMaxRange(marker);
        if (versionStart >= rewritten.length) return nil;
        NSRange nextSlash = [rewritten rangeOfString:@"/" options:0
            range:NSMakeRange(versionStart, rewritten.length - versionStart)];
        if (nextSlash.location == NSNotFound || nextSlash.location == versionStart) return nil;
        const NSUInteger keepThroughFrameworkSlash =
            marker.location + @".framework/".length;
        [rewritten deleteCharactersInRange:NSMakeRange(
            keepThroughFrameworkSlash,
            NSMaxRange(nextSlash) - keepThroughFrameworkSlash)];
        changed = YES;
    }
    return changed ? rewritten : nil;
}

static BOOL RewriteGuestDependencies(struct mach_header_64* header, size_t imageLength, NSError** error) {
    uint8_t* cursor = (uint8_t*)header + sizeof(*header);
    for (uint32_t index = 0; index < header->ncmds; ++index) {
        struct load_command* command = (struct load_command*)cursor;
        if (command->cmd == LC_LOAD_DYLIB || command->cmd == LC_LOAD_WEAK_DYLIB ||
            command->cmd == LC_REEXPORT_DYLIB || command->cmd == LC_LOAD_UPWARD_DYLIB) {
            struct dylib_command* dylib = (struct dylib_command*)command;
            if (dylib->dylib.name.offset >= dylib->cmdsize) {
                if (error != nullptr) {
                    *error = MachOError(@"Dipendenza Mach-O con nome non valido.");
                }
                return NO;
            }
            const char* name = (const char*)dylib + dylib->dylib.name.offset;
            const size_t capacity = dylib->cmdsize - dylib->dylib.name.offset;
            if (memchr(name, '\0', capacity) == nullptr) {
                if (error != nullptr) {
                    *error = MachOError(@"Dipendenza Mach-O non terminata.");
                }
                return NO;
            }

            NSString* path = [NSString stringWithUTF8String:name];
            // Compatibility policy lives in the shared registry. MosaicMachO
            // only applies the selected install name to the binary image.
            NSString* replacement = CompatibilityReplacement(path);
            if (replacement == nil) {
                replacement = CanonicalNativeFrameworkPath(path);
            }
            if (replacement != nil && !RewriteDylibPath(header, imageLength, dylib, replacement)) {
                if (error != nullptr) {
                    *error = MachOError([NSString stringWithFormat:
                        @"Spazio insufficiente per riscrivere %@.", path]);
                }
                return NO;
            }
        }
        cursor += command->cmdsize;
    }
    return YES;
}

@implementation MOSAICMachOInfo
@end

MOSAICMachOInfo* MOSAICParseMachO(NSData* data, NSError** error) {
    if (data.length < sizeof(struct mach_header_64)) {
        if (error != nullptr) {
            *error = MachOError(@"Mach-O troppo piccolo.");
        }
        return nil;
    }
    const uint8_t* bytes = (const uint8_t*)data.bytes;
    const struct mach_header_64* header = (const struct mach_header_64*)bytes;
    if (!IsMachO64Magic(header->magic)) {
        if (error != nullptr) {
            *error = MachOError(@"Il guest non è un Mach-O 64-bit.");
        }
        return nil;
    }
    if (header->cputype != CPU_TYPE_ARM64 && header->cputype != CPU_TYPE_ARM64_32) {
        if (error != nullptr) {
            *error = MachOError(@"Il guest non è arm64.");
        }
        return nil;
    }
    if (data.length < sizeof(struct mach_header_64) + header->sizeofcmds) {
        if (error != nullptr) {
            *error = MachOError(@"Load command del Mach-O troncati.");
        }
        return nil;
    }

    MOSAICMachOInfo* info = [[MOSAICMachOInfo alloc] init];
    info.is64Bit = YES;
    info.cputype = header->cputype;
    info.cpusubtype = header->cpusubtype;
    info.filetype = header->filetype;
    info.textVMSize = 0;
    info.textVMAddress = 0;
    info.loadCommandFreeSpace = 0;
    info.hasLoadDylinker = NO;
    info.hasDylibIdentifier = NO;
    info.dylibIdentifierOffset = 0;
    info.hasCodeSignature = NO;
    info.linkEditCommandOffset = 0;
    info.linkEditFileOffset = 0;
    info.linkEditVMSize = 0;
    info.linkEditFileSize = 0;
    info.entryPointOffset = 0;
    info.platform = 0;
    info.buildVersionCommandOffset = 0;
    info.versionMinCommandOffset = 0;
    info.codeLimit = data.length;

    const uint8_t* cursor = bytes + sizeof(struct mach_header_64);
    const uint8_t* commandsEnd = cursor + header->sizeofcmds;
    if (header->ncmds > header->sizeofcmds / sizeof(struct load_command)) {
        if (error != nullptr) *error = MachOError(@"Numero di load command incoerente con sizeofcmds.");
        return nil;
    }
    for (uint32_t i = 0; i < header->ncmds; ++i) {
        const size_t remaining = (size_t)(commandsEnd - cursor);
        if (remaining < sizeof(struct load_command)) {
            if (error != nullptr) *error = MachOError(@"Tabella load command troncata.");
            return nil;
        }
        const struct load_command* command = (const struct load_command*)cursor;
        const uint32_t minimumSize = MinimumLoadCommandSize(command->cmd);
        if (command->cmdsize < minimumSize || command->cmdsize > remaining ||
            (command->cmdsize & 7u) != 0) {
            if (error != nullptr) *error = MachOError(@"Load command con dimensione non valida.");
            return nil;
        }
        const uint32_t commandOffset = (uint32_t)(cursor - bytes);
        switch (command->cmd) {
            case LC_SEGMENT_64: {
                const struct segment_command_64* segment =
                    (const struct segment_command_64*)cursor;
                const uint32_t availableSections =
                    (command->cmdsize - (uint32_t)sizeof(struct segment_command_64)) /
                    (uint32_t)sizeof(struct section_64);
                if (segment->nsects > availableSections) {
                    if (error != nullptr) *error = MachOError(@"LC_SEGMENT_64 con tabella sezioni troncata.");
                    return nil;
                }
                if (strncmp(segment->segname, "__TEXT", 16) == 0) {
                    info.textVMSize = segment->vmsize;
                    info.textVMAddress = segment->vmaddr;
                    const struct section_64* section =
                        (const struct section_64*)(cursor + sizeof(struct segment_command_64));
                    for (uint32_t j = 0; j < segment->nsects; ++j) {
                        if (strncmp(section[j].sectname, "__text", 16) == 0) {
                            if (section[j].offset > sizeof(struct mach_header_64) + header->sizeofcmds) {
                                info.loadCommandFreeSpace =
                                    section[j].offset - (uint32_t)sizeof(struct mach_header_64) -
                                    header->sizeofcmds;
                            }
                            break;
                        }
                    }
                } else if (strncmp(segment->segname, "__LINKEDIT", 16) == 0) {
                    info.linkEditCommandOffset = commandOffset;
                    info.linkEditFileOffset = segment->fileoff;
                    info.linkEditVMSize = segment->vmsize;
                    info.linkEditFileSize = segment->filesize;
                }
                break;
            }
            case LC_LOAD_DYLINKER:
                info.hasLoadDylinker = YES;
                info.loadDylinkerOffset = commandOffset;
                break;
            case LC_ID_DYLIB:
                info.hasDylibIdentifier = YES;
                info.dylibIdentifierOffset = commandOffset;
                break;
            case LC_CODE_SIGNATURE: {
                const struct linkedit_data_command* cs =
                    (const struct linkedit_data_command*)cursor;
                if ((uint64_t)cs->dataoff + cs->datasize > data.length) {
                    if (error != nullptr) *error = MachOError(@"LC_CODE_SIGNATURE fuori dai limiti del file.");
                    return nil;
                }
                info.hasCodeSignature = YES;
                info.codeSignatureCommandOffset = commandOffset;
                info.codeSignatureDataOffset = cs->dataoff;
                info.codeSignatureDataSize = cs->datasize;
                break;
            }
            case LC_MAIN: {
                const struct entry_point_command* entry =
                    (const struct entry_point_command*)cursor;
                info.entryPointOffset = entry->entryoff;
                break;
            }
            case kLCBuildVersion: {
                const struct build_version_command* build =
                    (const struct build_version_command*)cursor;
                const uint64_t required = (uint64_t)sizeof(struct build_version_command) +
                    (uint64_t)build->ntools * sizeof(struct build_tool_version);
                if (required > command->cmdsize) {
                    if (error != nullptr) *error = MachOError(@"LC_BUILD_VERSION con tool list troncata.");
                    return nil;
                }
                info.platform = build->platform;
                info.buildVersionCommandOffset = commandOffset;
                break;
            }
            case LC_VERSION_MIN_MACOSX:
            case LC_VERSION_MIN_IPHONEOS:
            case LC_VERSION_MIN_TVOS:
            case LC_VERSION_MIN_WATCHOS:
                info.versionMinCommandOffset = commandOffset;
                break;
            default:
                break;
        }
        cursor += command->cmdsize;
    }
    if (cursor != commandsEnd) {
        if (error != nullptr) *error = MachOError(@"sizeofcmds non coincide con la tabella load command.");
        return nil;
    }

    // If a code signature already exists the blob lives at dataoff and the
    // "code" ends there; otherwise the whole file is the code.
    if (info.hasCodeSignature && info.codeSignatureDataOffset <= data.length) {
        info.codeLimit = info.codeSignatureDataOffset;
    } else {
        info.codeLimit = data.length;
    }
    return info;
}

NSData* MOSAICExtractMachOFromAOT(NSString* aotPath, NSError** error) {
    NSData* file = [NSData dataWithContentsOfFile:aotPath options:NSDataReadingMappedIfSafe
                                            error:error];
    if (file == nil || file.length < sizeof(MOSAICAOTHeader)) {
        if (error != nullptr && *error == nil) {
            *error = MachOError(@"Immagine AOT mancante o troncata.");
        }
        return nil;
    }
    const uint8_t* bytes = (const uint8_t*)file.bytes;
    MOSAICAOTHeader header;
    memcpy(&header, bytes, sizeof(header));
    if (header.magic != kMosaicAOTMagic) {
        if (error != nullptr) {
            *error = MachOError(@"Il file non è un'immagine AOT.");
        }
        return nil;
    }
    if (header.payloadOffset == 0 || header.imageSize == 0 ||
        header.payloadOffset > file.length ||
        header.imageSize > file.length - header.payloadOffset) {
        if (error != nullptr) {
            *error = MachOError(@"Immagine AOT con payload non valido.");
        }
        return nil;
    }
    return [file subdataWithRange:NSMakeRange((NSUInteger)header.payloadOffset,
                                              (NSUInteger)header.imageSize)];
}

static NSData* PatchGuestImage(NSData* machO, NSString* dylibName,
                               BOOL convertExecutable,
                               BOOL rewriteGuestDependencies,
                               NSError** error,
                               NSString* imageRelativePath = nil,
                               NSString* executableRelativePath = nil) {
    NSError* parseError = nil;
    MOSAICMachOInfo* info = MOSAICParseMachO(machO, &parseError);
    if (info == nil) {
        if (error != nullptr) {
            *error = parseError;
        }
        return nil;
    }

    NSMutableData* patched = [machO mutableCopy];
    uint8_t* bytes = (uint8_t*)patched.mutableBytes;
    struct mach_header_64* header = (struct mach_header_64*)bytes;

    // 1. Only the process launcher needs LiveContainer's executable-to-dylib
    // conversion. Existing frameworks and dylibs must retain their type and
    // LC_ID_DYLIB or their dependent install names become invalid.
    if (convertExecutable) {
        if (info.filetype != MH_EXECUTE) {
            if (error != nullptr) {
                *error = MachOError(@"L'immagine principale non è un eseguibile Mach-O.");
            }
            return nil;
        }
        header->filetype = MH_DYLIB;
        header->flags |= kMHNoReexportedDylibs;
        header->flags &= ~kMHPIE;
    } else if (info.filetype != MH_DYLIB && info.filetype != MH_BUNDLE) {
        if (error != nullptr) {
            *error = MachOError(@"La dipendenza guest non è una dylib o un bundle.");
        }
        return nil;
    }

    // 2. Shrink __PAGEZERO to a single page just below the 4 GiB boundary so
    //    dyld does not try to reserve the whole zero page range.
    uint8_t* cursor = bytes + sizeof(struct mach_header_64);
    for (uint32_t i = 0; i < header->ncmds; ++i) {
        const struct load_command* command = (const struct load_command*)cursor;
        if (command->cmd == LC_SEGMENT_64) {
            const struct segment_command_64* segment =
                (const struct segment_command_64*)cursor;
            if (strncmp(segment->segname, "__PAGEZERO", 16) == 0 && segment->vmaddr == 0) {
                struct segment_command_64* mutableSegment =
                    (struct segment_command_64*)cursor;
                mutableSegment->vmaddr = 0x100000000ull - 0x4000;
                mutableSegment->vmsize = 0x4000;
                break;
            }
        }
        cursor += command->cmdsize;
    }

    // 3. Rewrite every platform declaration to iOS so dyld4 accepts
    // multi-platform desktop images as well. Some Apple dylibs contain more
    // than one LC_BUILD_VERSION (for example macOS + Mac Catalyst); updating
    // only the last parsed command leaves a mixed macOS/iOS image that dyld
    // rejects as an incompatible platform.
    if (!RewriteGuestPlatforms(header, error)) {
        return nil;
    }

    // Guest applications use Mosaic's compatibility frameworks. Command-line
    // tools loaded directly by the iOS host must retain their native system
    // dependencies: rewriting libSystem to MSys would require an LC_RPATH that
    // these compact binaries generally have no header space to add.
    if (rewriteGuestDependencies && !RewriteGuestDependencies(header, patched.length, error)) {
        return nil;
    }

    if (!convertExecutable) {
        if (imageRelativePath != nil && executableRelativePath != nil &&
            !RewriteConvertedExecutableAnchors(header, error, imageRelativePath,
                                                executableRelativePath)) return nil;
        return patched;
    }

    // The image is about to stop being the process executable. Preserve all
    // original executable-relative dependency/run-path semantics before adding
    // the dylib identity, otherwise dyld resolves embedded frameworks relative
    // to MosaicAOTSlotN instead of Guest.app/Contents/MacOS.
    if (!RewriteConvertedExecutableAnchors(header, error)) {
        return nil;
    }

    // 4. Insert LC_ID_DYLIB (needed for dlopen). Prefer load-command slack;
    //    otherwise reuse the LC_LOAD_DYLINKER command space.
    const char* name = dylibName.UTF8String != nullptr
        ? dylibName.UTF8String : "guest";
    const uint32_t nameLength = (uint32_t)strlen(name) + 1;
    const uint32_t dylibCommandSize = (uint32_t)sizeof(struct dylib_command) + Align8(nameLength);

    BOOL inserted = NO;
    if (info.loadCommandFreeSpace >= dylibCommandSize) {
        struct dylib_command* dylib = (struct dylib_command*)
            (bytes + sizeof(struct mach_header_64) + header->sizeofcmds);
        memset(dylib, 0, dylibCommandSize);
        dylib->cmd = LC_ID_DYLIB;
        dylib->cmdsize = dylibCommandSize;
        dylib->dylib.name.offset = (uint32_t)sizeof(struct dylib_command);
        dylib->dylib.timestamp = 2;
        dylib->dylib.current_version = 0x10000;
        dylib->dylib.compatibility_version = 0x10000;
        memcpy((uint8_t*)dylib + dylib->dylib.name.offset, name, nameLength);
        header->ncmds += 1;
        header->sizeofcmds += dylibCommandSize;
        inserted = YES;
    } else if (info.hasLoadDylinker && info.loadDylinkerOffset != 0) {
        struct load_command* dylinker = (struct load_command*)(bytes + info.loadDylinkerOffset);
        const uint32_t available = dylinker->cmdsize;
        if (available <= sizeof(struct dylib_command)) {
            if (error != nullptr) {
                *error = MachOError(@"LC_LOAD_DYLINKER troppo piccolo per LC_ID_DYLIB.");
            }
            return nil;
        }
        struct dylib_command* dylib = (struct dylib_command*)dylinker;
        memset(dylib, 0, available);
        dylib->cmd = LC_ID_DYLIB;
        dylib->cmdsize = available;
        dylib->dylib.name.offset = (uint32_t)sizeof(struct dylib_command);
        dylib->dylib.timestamp = 2;
        dylib->dylib.current_version = 0x10000;
        dylib->dylib.compatibility_version = 0x10000;
        const uint32_t nameBytes = available - (uint32_t)sizeof(struct dylib_command);
        // `memset` above provides the terminator. Never overwrite the last
        // available byte when the original LC_LOAD_DYLINKER command is too
        // small for the requested install name: dyld rejects an unterminated
        // LC_ID_DYLIB as a malformed Mach-O.
        const uint32_t copyBytes = nameBytes > 0
            ? MIN(nameLength - 1, nameBytes - 1) : 0;
        memcpy((uint8_t*)dylib + dylib->dylib.name.offset, name, copyBytes);
        inserted = YES;
    }

    if (!inserted) {
        if (error != nullptr) {
            *error = MachOError(@"Spazio insufficiente nei load command per LC_ID_DYLIB.");
        }
        return nil;
    }

    return patched;
}

NSData* MOSAICPatchGuestMachO(NSData* machO, NSString* dylibName, NSError** error) {
    return PatchGuestImage(machO, dylibName, YES, YES, error);
}

NSData* MOSAICPatchHostToolMachO(NSData* machO, NSString* dylibName, NSError** error) {
    NSData* patched = PatchGuestImage(machO, dylibName, YES, NO, error);
    if (patched == nil) return nil;
    NSMutableData* normalized = [patched mutableCopy];
    if (!NormalizeHostToolImports(normalized, error)) return nil;
    return normalized;
}

NSData* MOSAICPatchGuestDylib(NSData* machO, NSError** error) {
    return PatchGuestImage(machO, @"", NO, YES, error);
}

NSData* MOSAICPatchGuestDylibAtPath(NSData* machO, NSString* imageRelativePath,
                                  NSString* executableRelativePath, NSError** error) {
    return PatchGuestImage(machO, @"", NO, YES, error,
                          imageRelativePath.stringByStandardizingPath,
                          executableRelativePath.stringByStandardizingPath);
}

NSData* MOSAICPrepareCodeSignature(NSData* machO, uint32_t signatureSpace,
                                    NSError** error) {
    NSError* parseError = nil;
    MOSAICMachOInfo* info = MOSAICParseMachO(machO, &parseError);
    if (info == nil) {
        if (error != nullptr) {
            *error = parseError;
        }
        return nil;
    }
    if (info.codeLimit > machO.length) {
        if (error != nullptr) {
            *error = MachOError(@"codeLimit non valido.");
        }
        return nil;
    }

    // Apple places the code-signature blob at a 16-byte file offset. macOS
    // tooling tolerates an unaligned dataoff, but AMFI rejects a dynamically
    // loaded iOS image with errno=1 even when every hash verifies. Preserve
    // the padding as part of the signed code region.
    if (info.codeLimit > UINT32_MAX - 15) {
        if (error != nullptr) {
            *error = MachOError(@"Immagine troppo grande per una firma Mach-O a 32 bit.");
        }
        return nil;
    }
    const uint32_t dataOffset = Align16(info.codeLimit);
    const uint32_t reservedSize = Align16(signatureSpace);
    const uint64_t newLength = (uint64_t)dataOffset + reservedSize;
    if (newLength > UINT32_MAX) {
        if (error != nullptr) {
            *error = MachOError(@"Immagine firmata troppo grande.");
        }
        return nil;
    }

    // Padded image: the reserved signature area is zero-filled until the final
    // blob is written with MOSAICWriteCodeSignature. The header is final NOW so
    // code hashes computed afterwards cover the exact bytes on disk.
    NSMutableData* prepared = [NSMutableData dataWithLength:(NSUInteger)newLength];
    // When the input is already signed, codeLimit is the old LC_CODE_SIGNATURE
    // dataoff. The replacement CMS can be smaller than the original one, so
    // newLength may legitimately be shorter than machO.length. Copy only the
    // signed code region and discard the old signature blob; copying the whole
    // input would write past `prepared` and corrupt the process heap while a
    // large guest (for example FreeCAD) is being staged.
    memcpy(prepared.mutableBytes, machO.bytes, (size_t)info.codeLimit);
    uint8_t* bytes = (uint8_t*)prepared.mutableBytes;
    struct mach_header_64* header = (struct mach_header_64*)bytes;

    // Grow __LINKEDIT so it covers the signature area.
    if (info.linkEditCommandOffset != 0) {
        struct segment_command_64* linkEdit =
            (struct segment_command_64*)(bytes + info.linkEditCommandOffset);
        if (info.linkEditFileOffset > newLength) {
            if (error != nullptr) {
                *error = MachOError(@"Segmento __LINKEDIT oltre la nuova immagine firmata.");
            }
            return nil;
        }
        const uint64_t linkEditFileSize = newLength - info.linkEditFileOffset;
        linkEdit->filesize = linkEditFileSize;
        linkEdit->vmsize = AlignPage(linkEditFileSize);
    }

    // Add the LC_CODE_SIGNATURE load command (or update the existing one).
    if (info.hasCodeSignature && info.codeSignatureCommandOffset != 0) {
        struct linkedit_data_command* cs =
            (struct linkedit_data_command*)(bytes + info.codeSignatureCommandOffset);
        cs->dataoff = dataOffset;
        cs->datasize = reservedSize;
    } else {
        if (info.loadCommandFreeSpace < sizeof(struct linkedit_data_command)) {
            if (error != nullptr) {
                *error = MachOError(
                    @"Spazio insufficiente nei load command per LC_CODE_SIGNATURE.");
            }
            return nil;
        }
        struct linkedit_data_command* cs = (struct linkedit_data_command*)
            (bytes + sizeof(struct mach_header_64) + header->sizeofcmds);
        memset(cs, 0, sizeof(struct linkedit_data_command));
        cs->cmd = LC_CODE_SIGNATURE;
        cs->cmdsize = (uint32_t)sizeof(struct linkedit_data_command);
        cs->dataoff = dataOffset;
        cs->datasize = reservedSize;
        header->ncmds += 1;
        header->sizeofcmds += (uint32_t)sizeof(struct linkedit_data_command);
    }

    return prepared;
}

NSData* MOSAICWriteCodeSignature(NSData* preparedImage, NSData* blob, NSError** error) {
    NSError* parseError = nil;
    MOSAICMachOInfo* info = MOSAICParseMachO(preparedImage, &parseError);
    if (info == nil) {
        if (error != nullptr) {
            *error = parseError;
        }
        return nil;
    }
    if (blob.length > info.codeSignatureDataSize ||
        info.codeLimit > preparedImage.length ||
        blob.length > preparedImage.length - info.codeLimit) {
        if (error != nullptr) {
            *error = MachOError(@"Blob di firma più grande dello spazio riservato.");
        }
        return nil;
    }
    // MOSAICPrepareCodeSignature creates a mutable zero-padded buffer. Reuse
    // it when possible: a Chromium framework can exceed 240 MB and another
    // full copy here would produce a needlessly high memory peak on iPad.
    NSMutableData* signedImage = [preparedImage isKindOfClass:NSMutableData.class]
        ? (NSMutableData*)preparedImage : [preparedImage mutableCopy];
    memcpy((uint8_t*)signedImage.mutableBytes + info.codeLimit, blob.bytes, blob.length);
    return signedImage;
}
