#import "MosaicMachO.h"

#import <mach-o/fat.h>
#import <mach-o/loader.h>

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
    return (uint32_t)((value + 4095) & ~4095ull);
}

static BOOL IsMachO64Magic(uint32_t magic) {
    return magic == MH_MAGIC_64 || magic == MH_CIGAM_64;
}

static BOOL RewriteDylibPath(struct dylib_command* dylib, NSString* replacement) {
    const uint32_t offset = dylib->dylib.name.offset;
    if (offset >= dylib->cmdsize) {
        return NO;
    }
    const char* utf8 = replacement.UTF8String;
    const size_t length = utf8 != nullptr ? strlen(utf8) + 1 : 0;
    const size_t capacity = dylib->cmdsize - offset;
    if (length == 0 || length > capacity) {
        return NO;
    }
    char* destination = (char*)dylib + offset;
    memset(destination, 0, capacity);
    memcpy(destination, utf8, length);
    return YES;
}

static NSString* MacOSFrameworkAlias(NSString* path) {
    static NSDictionary<NSString*, NSString*>* aliases;
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{
        aliases = @{
            @"Cocoa" : @"M0", @"ApplicationServices" : @"M1",
            @"Carbon" : @"M2", @"CoreWLAN" : @"M3",
            @"DiskArbitration" : @"M4", @"ForceFeedback" : @"M5",
            @"IOBluetooth" : @"M6", @"OpenDirectory" : @"M7",
            @"OpenGL" : @"M8", @"Quartz" : @"M9",
            @"ScreenCaptureKit" : @"MA", @"SecurityInterface" : @"MB",
            @"ServiceManagement" : @"MD"
        };
    });
    if (![path hasPrefix:@"/System/Library/Frameworks/"]) {
        return nil;
    }
    NSString* component = [path substringFromIndex:
        @"/System/Library/Frameworks/".length];
    NSString* framework = component.pathComponents.firstObject;
    return [framework.pathExtension isEqualToString:@"framework"]
        ? aliases[framework.stringByDeletingPathExtension] : nil;
}

static BOOL RewriteGuestDependencies(struct mach_header_64* header, NSError** error) {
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
            NSString* replacement = nil;
            if ([path containsString:@"/IOKit.framework/"]) {
                // iOS IOKit esiste ma è privo della famiglia desktop IODisplay*
                // (IODisplayCreateInfoDictionary: solo macOS). Il vero framework
                // è comunque già caricato dal sistema, quindi un lookup per nome
                // non può mai essere intercettato: si riscrive il load command su
                // un'identità dyld distinta, @rpath/MI.framework/MI, embedded nel
                // runner (stesso pattern di M0..MG). È corto (23+NUL byte) e
                // entra anche negli slot @rpath/IOKit.framework/IOKit.
                replacement = @"@rpath/MI.framework/MI";
            } else if ([path containsString:@"/AudioUnit.framework/"]) {
                // Su iOS AudioUnit non è un framework separato nel dyld cache
                // (su iOS 26 è confluito in AudioToolbox): Chromium fallisce
                // con "Library not loaded: /System/Library/Frameworks/
                // AudioUnit.framework/AudioUnit". Reindirizza su shim
                // @rpath/MH.framework/MH, che re-esporta AudioToolbox (tutta
                // l'API AudioUnit). Stesso pattern di MI/IOKit.
                replacement = @"@rpath/MH.framework/MH";
            } else if ([path containsString:@"/CoreMediaIO.framework/"]) {
                // CoreMediaIO (cattura video) è macOS-only: Chromium fallisce
                // con "Symbol not found: _CMIOObjectGetPropertyData".
                // Reindirizza su shim di stub @rpath/MQ.framework/MQ.
                replacement = @"@rpath/MQ.framework/MQ";
            } else if ([path containsString:@"/CoreFoundation.framework/"]) {
                // CoreFoundation esiste su iOS ma manca di alcuni simboli
                // dati macOS-only (es. NSURLQuarantinePropertiesKey).
                // Reindirizza su @rpath/MS.framework/MS, che RI-ESPORTA il
                // vero CoreFoundation (tutti gli altri simboli invariati) e
                // aggiunge i mancanti. Deve stare PRIMA della canonicalizza-
                // zione generica qui sotto, altrimenti CF resterebbe nativa.
                replacement = @"@rpath/MS.framework/MS";
            } else if ([path containsString:@"/CFNetwork.framework/"]) {
                // CFNetwork iOS non espone le chiavi proxy macOS usate da
                // QtNetwork. CFN ri-esporta il framework nativo e fornisce
                // soltanto i simboli dati mancanti.
                replacement = @"@rpath/CFN.framework/CFN";
            } else if ([path containsString:@"/CoreGraphics.framework/"]) {
                // CoreGraphics esiste su iOS ma manca della famiglia display
                // macOS (CGDisplay*, CGWindow*, CGEvent*). Reindirizza su
                // @rpath/MT.framework/MT, che RI-ESPORTA il vero
                // CoreGraphics e aggiunge gli stub display mancanti.
                replacement = @"@rpath/MT.framework/MT";
            } else if ([path containsString:@"/ColorSync.framework/"]) {
                // Qt Cocoa imports CGDisplayCreateUUIDFromDisplayID through
                // ColorSync's macOS install name. Use a distinct re-export
                // identity backed by MT so dyld can satisfy that two-level
                // import without duplicating the CoreGraphics provider.
                replacement = @"@rpath/ColorSync.framework/ColorSync";
            } else if ([path containsString:@"/Foundation.framework/"]) {
                // Foundation esiste su iOS ma manca di alcune classi
                // macOS-only (NSAppleEventDescriptor, NSScriptCommand,
                // NSUserNotification, …). Reindirizza su @rpath/MY.framework/MY
                // (copia di MZ, che ri-esporta il vero Foundation e stuba le
                // classi mancanti). Prima della canonicalizzazione generica.
                replacement = @"@rpath/MY.framework/MY";
            } else if ([path containsString:@"/Security.framework/"]) {
                // Security su iOS manca della famiglia desktop
                // (Authorization*, SecKeychain*): @rpath/MU.framework/MU
                // (copia di MZ) ri-esporta Security e stuba i mancanti.
                replacement = @"@rpath/MU.framework/MU";
            } else if ([path containsString:@"/Metal.framework/"]) {
                replacement = @"@rpath/MW.framework/MW";
            } else if ([path containsString:@"/CoreVideo.framework/"]) {
                // CVDisplayLink è macOS-only: @rpath/MV.framework/MV stuba
                // la famiglia, ri-esportando il CoreVideo reale.
                replacement = @"@rpath/MV.framework/MV";
            } else if ([path containsString:@"/CoreText.framework/"]) {
                replacement = @"@rpath/MX.framework/MX";
            } else if ([path containsString:@"/AuthenticationServices.framework/"]) {
                replacement = @"@rpath/NU.framework/NU";
            } else if ([path containsString:@"/SafariServices.framework/"]) {
                replacement = @"@rpath/NV.framework/NV";
            } else if ([path containsString:@"/LocalAuthenticationEmbeddedUI.framework/"]) {
                replacement = @"@rpath/NW.framework/NW";
            } else if ([path containsString:@"/CoreLocation.framework/"]) {
                // CoreLocation exists on iOS, but its macOS accuracy constants
                // are absent from the iOS export table. NX re-exports the
                // framework and supplies only those data symbols.
                replacement = @"@rpath/NX.framework/NX";
            } else if ([path containsString:@"/CoreServices.framework/"]) {
                // CoreServices (AE*, LS*, MDItem*) è macOS-only: alias
                // @rpath/MJ.framework/MJ dell'implementazione MC.
                replacement = @"@rpath/MJ.framework/MJ";
            } else if ([path isEqualToString:@"/usr/lib/libsandbox.1.dylib"]) {
                replacement = @"@rpath/MK.framework/MK";
            } else if ([path containsString:@"/AppKit.framework/"]) {
                replacement = @"@rpath/MosaicAppKitCompat.framework/MosaicAppKitCompat";
            } else if ([path isEqualToString:@"/usr/lib/libSystem.B.dylib"]) {
                replacement = @"@rpath/MSys.framework/MSys";
            } else if (MacOSFrameworkAlias(path) != nil) {
                NSString* alias = MacOSFrameworkAlias(path);
                replacement = [NSString stringWithFormat:@"@rpath/%@.framework/%@",
                    alias, alias];
            } else if ([path isEqualToString:@"/usr/lib/libcups.2.dylib"]) {
                replacement = @"@rpath/ME.framework/ME";
            } else if ([path isEqualToString:@"/usr/lib/libpmenergy.dylib"]) {
                replacement = @"@rpath/MF.framework/MF";
            } else if ([path isEqualToString:@"/usr/lib/libpmsample.dylib"]) {
                replacement = @"@rpath/MG.framework/MG";
            } else if ([path hasPrefix:@"/System/Library/Frameworks/"] &&
                       [path containsString:@".framework/Versions/"]) {
                // iOS exposes its public frameworks through the dyld shared
                // cache without the macOS `Versions/A` component. Derive the
                // canonical path generically so AVFoundation, Metal,
                // IOSurface, CoreMedia, Security, etc. stay fully native.
                NSRange frameworkRange = [path rangeOfString:@".framework/"];
                if (frameworkRange.location != NSNotFound) {
                    NSString* frameworkRoot = [path substringToIndex:
                        frameworkRange.location + @".framework".length];
                    NSString* frameworkName = frameworkRoot.lastPathComponent;
                    frameworkName = [frameworkName stringByDeletingPathExtension];
                    replacement = [frameworkRoot stringByAppendingPathComponent:frameworkName];
                }
            }
            if (replacement != nil && !RewriteDylibPath(dylib, replacement)) {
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
    for (uint32_t i = 0; i < header->ncmds && cursor + sizeof(struct load_command) <= commandsEnd; ++i) {
        const struct load_command* command = (const struct load_command*)cursor;
        if (command->cmdsize < sizeof(struct load_command) ||
            cursor + command->cmdsize > commandsEnd) {
            break;
        }
        const uint32_t commandOffset = (uint32_t)(cursor - bytes);
        switch (command->cmd) {
            case LC_SEGMENT_64: {
                const struct segment_command_64* segment =
                    (const struct segment_command_64*)cursor;
                if (strncmp(segment->segname, "__TEXT", 16) == 0) {
                    info.textVMSize = segment->vmsize;
                    info.textVMAddress = segment->vmaddr;
                    const struct section_64* section =
                        (const struct section_64*)(cursor + sizeof(struct segment_command_64));
                    const uint32_t sectionCount =
                        (command->cmdsize - sizeof(struct segment_command_64)) /
                        sizeof(struct section_64);
                    for (uint32_t j = 0; j < sectionCount; ++j) {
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
                               BOOL convertExecutable, NSError** error) {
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

    // 3. Rewrite the platform to iOS so dyld4 accepts the image.
    if (info.platform != 0 && info.platform != kPlatformIOS &&
        info.buildVersionCommandOffset != 0) {
        struct build_version_command* build = (struct build_version_command*)
            (bytes + info.buildVersionCommandOffset);
        build->platform = kPlatformIOS;
    } else if (info.versionMinCommandOffset != 0) {
        struct version_min_command* versionMin =
            (struct version_min_command*)(bytes + info.versionMinCommandOffset);
        versionMin->cmd = kLCVersionMinIPhoneOS;
    }

    // macOS AppKit is replaced by the compatibility framework embedded in the
    // runner. Versioned Foundation paths are canonicalised for the iOS dyld
    // shared cache.
    if (!RewriteGuestDependencies(header, error)) {
        return nil;
    }

    if (!convertExecutable) {
        return patched;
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
    return PatchGuestImage(machO, dylibName, YES, error);
}

NSData* MOSAICPatchGuestDylib(NSData* machO, NSError** error) {
    return PatchGuestImage(machO, @"", NO, error);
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

    const uint32_t reservedSize = Align16(signatureSpace);
    const uint64_t newLength = info.codeLimit + reservedSize;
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
    memcpy(prepared.mutableBytes, machO.bytes, machO.length);
    uint8_t* bytes = (uint8_t*)prepared.mutableBytes;
    struct mach_header_64* header = (struct mach_header_64*)bytes;

    // Grow __LINKEDIT so it covers the signature area.
    if (info.linkEditCommandOffset != 0) {
        struct segment_command_64* linkEdit =
            (struct segment_command_64*)(bytes + info.linkEditCommandOffset);
        const uint64_t growth = newLength - machO.length;
        linkEdit->vmsize = AlignPage(info.linkEditVMSize + growth);
        linkEdit->filesize = newLength - info.linkEditFileOffset;
    }

    // Add the LC_CODE_SIGNATURE load command (or update the existing one).
    uint32_t dataOffset = (uint32_t)info.codeLimit;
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
    if (info.codeLimit + blob.length > preparedImage.length) {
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
