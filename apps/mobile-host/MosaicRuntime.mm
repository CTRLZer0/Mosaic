#import "MosaicRuntime.h"

#import "MosaicLaunch.h"

#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include <mosaic/aot/AOTExecutionProvider.h>
#include <mosaic/aot/AOTImage.h>
#include <mosaic/runtime/ApplicationRuntime.h>

@implementation MOSAICExecutionOutcome
@end

@implementation MOSAICRuntimeSummary
@end

static NSString* const kAOTRelativePath = @"Contents/Resources/Mosaic/main.aot";

static NSString* AOTImagePathForBundle(NSString* bundlePath) {
    return [bundlePath stringByAppendingPathComponent:kAOTRelativePath];
}

static NSString* ArchitectureName(mosaic::loader::Architecture architecture) {
    if (architecture == mosaic::loader::Architecture::Arm64e) {
        return @"arm64e";
    }
    if (architecture == mosaic::loader::Architecture::X86_64) {
        return @"x86-64";
    }
    return @"arm64";
}

static size_t CountDisposition(const std::vector<mosaic::runtime::DependencyPlan>& dependencies,
                               mosaic::runtime::DependencyDisposition disposition) {
    size_t count = 0;
    for (const auto& dependency : dependencies) {
        if (dependency.disposition == disposition) {
            ++count;
        }
    }
    return count;
}

/// Loads the AOT provider and runs preflight, filling `plan` and returning
/// the provider (kept alive because the plan references its images).
[[maybe_unused]] static std::shared_ptr<mosaic::aot::AOTExecutionProvider> LoadAndPreflight(
    NSString* bundlePath, mosaic::runtime::LaunchPlan& plan,
    mosaic::core::Status& status) {
    NSString* aotPath = AOTImagePathForBundle(bundlePath);
    if (![NSFileManager.defaultManager fileExistsAtPath:aotPath]) {
        status = mosaic::core::Status::error(mosaic::core::StatusCode::NotFound,
                                             "AOT image missing: " + std::string(aotPath.fileSystemRepresentation));
        return nullptr;
    }
    auto provider = std::make_shared<mosaic::aot::AOTExecutionProvider>();
    const std::string aotFile(aotPath.fileSystemRepresentation);
    status = provider->loadImage(aotFile);
    if (!status) {
        return nullptr;
    }
    mosaic::runtime::ApplicationRuntime runtime(provider);
    const std::string path(bundlePath.fileSystemRepresentation);
    status = runtime.preflight(path, plan);
    return status ? provider : nullptr;
}

[[maybe_unused]] static NSString* HeaderForPlan(
    const mosaic::runtime::LaunchPlan& plan) {
    NSMutableString* header = [NSMutableString string];
    [header appendFormat:@"%@ (%@)\n",
                [NSString stringWithUTF8String:plan.application.displayName.c_str()],
                ArchitectureName(plan.mainImage.architecture)];
    [header appendFormat:@"Dipendenze: %zu forward, %zu compat, %zu guest\n",
                CountDisposition(plan.dependencies,
                                 mosaic::runtime::DependencyDisposition::HostForward),
                CountDisposition(plan.dependencies,
                                 mosaic::runtime::DependencyDisposition::CompatibilityLayer),
                CountDisposition(plan.dependencies,
                                 mosaic::runtime::DependencyDisposition::GuestImage)];
    return header;
}

MOSAICExecutionOutcome* MOSAICRunGuestExecution(NSString* bundlePath) {
    MOSAICExecutionOutcome* outcome = [[MOSAICExecutionOutcome alloc] init];

    // Il vecchio percorso (mmap + mprotect dell'immagine AOT) è stato
    // disattivato: su iOS il kernel nega a un processo non "debugged" di
    // rendere eseguibile la memoria del guest (EACCES su mprotect).
    // Al suo posto usiamo il flusso JIT-less ispirato a LiveContainer:
    // il guest viene convertito in dylib, firmato con lo stesso certificato
    // dell'host e caricato via dlopen — dyld mappa i segmenti eseguibili
    // senza bisogno di un debugger. Il vecchio percorso resta disponibile
    // negli strumenti host (mosaic-run) e nei test.
    MOSAICGuestLaunchResult* launch = MOSAICLaunchGuest(bundlePath, @[], nil);
    outcome.ran = launch.ran;
    outcome.title = launch.title;
    outcome.message = launch.message;
    outcome.duration = launch.duration;
    return outcome;
}

#if 0
// Percorso legacy (mantenuto come riferimento, non più usato dall'app):
// esecuzione in-process dell'immagine AOT via mmap + fixup + mprotect.
MOSAICExecutionOutcome* MOSAICRunGuestExecutionLegacy(NSString* bundlePath) {
    MOSAICExecutionOutcome* outcome = [[MOSAICExecutionOutcome alloc] init];
    NSDate* startedAt = [NSDate date];

    mosaic::runtime::LaunchPlan plan;
    mosaic::core::Status status;
    auto provider = LoadAndPreflight(bundlePath, plan, status);
    if (!provider) {
        outcome.ran = NO;
        outcome.title = @"Immagine AOT non valida";
        outcome.message = [NSString stringWithUTF8String:status.message.c_str()];
        outcome.duration = [[NSDate date] timeIntervalSinceDate:startedAt];
        return outcome;
    }

    NSString* header = HeaderForPlan(plan);
    mosaic::runtime::ApplicationRuntime runtime(provider);
    mosaic::runtime::ExecutionResult execution;
    const std::string path(bundlePath.fileSystemRepresentation);
    const std::string aotFile(AOTImagePathForBundle(bundlePath).fileSystemRepresentation);
    status = runtime.executeAOTImage(path, aotFile, {}, execution);
    if (!status) {
        outcome.ran = NO;
        outcome.title = @"Esecuzione interrotta";
        outcome.message = [[header stringByAppendingString:@"\n"]
            stringByAppendingString:[NSString stringWithUTF8String:status.message.c_str()]];
        outcome.duration = [[NSDate date] timeIntervalSinceDate:startedAt];
        return outcome;
    }

    outcome.ran = YES;
    outcome.title = @"Guest terminato";
    NSMutableString* summary = [NSMutableString stringWithString:header];
    [summary appendFormat:@"\nFixup applicati: %zu\n", execution.fixupCount];
    [summary appendFormat:@"Initializer: %zu • Terminators: %zu\n",
                execution.initializerCount, execution.terminatorCount];
    [summary appendFormat:@"ObjC: %zu classi, %zu metodi, %zu selettori\n",
                execution.objectiveCClassCount, execution.objectiveCMethodCount,
                execution.selectorCount];
    [summary appendFormat:@"Immagini guest: %zu • Exit code: %d",
                execution.guestImageCount, execution.exitCode];
    outcome.message = summary;
    outcome.duration = [[NSDate date] timeIntervalSinceDate:startedAt];
    return outcome;
}
#endif

BOOL MOSAICBuildAOTImage(NSString* bundlePath, NSError** error) {
    NSURL* bundleURL = [NSURL fileURLWithPath:bundlePath];
    NSURL* infoPlistURL = [bundleURL URLByAppendingPathComponent:@"Contents/Info.plist"];
    NSDictionary* info = [NSDictionary dictionaryWithContentsOfURL:infoPlistURL];
    NSString* executableName = info[@"CFBundleExecutable"];
    if (!info || executableName.length == 0) {
        if (error != nullptr) {
            *error = [NSError errorWithDomain:@"dev.mosaic.aot" code:1 userInfo:@{
                NSLocalizedDescriptionKey : @"Bundle non valido: manca CFBundleExecutable."
            }];
        }
        return NO;
    }

    NSString* executableRelative =
        [@"Contents/MacOS/" stringByAppendingString:executableName];
    NSString* executablePath =
        [bundlePath stringByAppendingPathComponent:executableRelative];
    if (![NSFileManager.defaultManager fileExistsAtPath:executablePath]) {
        if (error != nullptr) {
            *error = [NSError errorWithDomain:@"dev.mosaic.aot" code:2 userInfo:@{
                NSLocalizedDescriptionKey :
                    [NSString stringWithFormat:@"Eseguibile principale mancante: %@",
                                                executableRelative]
            }];
        }
        return NO;
    }

    NSString* aotPath = AOTImagePathForBundle(bundlePath);
    NSString* aotDirectory = [aotPath stringByDeletingLastPathComponent];
    [NSFileManager.defaultManager createDirectoryAtPath:aotDirectory
                            withIntermediateDirectories:YES
                                             attributes:nil
                                                  error:nil];

    mosaic::aot::AOTImageBuilder builder;
    std::vector<mosaic::aot::AOTSegmentDescriptor> segments;
    const std::string executableFile(executablePath.fileSystemRepresentation);
    const std::string outputFile(aotPath.fileSystemRepresentation);
    mosaic::core::Status status = builder.build(executableFile, outputFile, segments);
    if (!status) {
        if (error != nullptr) {
            *error = [NSError errorWithDomain:@"dev.mosaic.aot" code:3 userInfo:@{
                NSLocalizedDescriptionKey :
                    [NSString stringWithUTF8String:status.message.c_str()]
            }];
        }
        return NO;
    }
    return YES;
}

static NSString* GuestExecutablePath(NSString* bundlePath) {
    NSURL* bundleURL = [NSURL fileURLWithPath:bundlePath];
    NSURL* infoPlistURL = [bundleURL URLByAppendingPathComponent:@"Contents/Info.plist"];
    NSDictionary* info = [NSDictionary dictionaryWithContentsOfURL:infoPlistURL];
    NSString* executableName = info[@"CFBundleExecutable"];
    if (executableName.length == 0) {
        return nil;
    }
    NSString* relative = [@"Contents/MacOS/" stringByAppendingString:executableName];
    NSString* path = [bundlePath stringByAppendingPathComponent:relative];
    return [NSFileManager.defaultManager fileExistsAtPath:path] ? path : nil;
}

NSString* MOSAICDetectArchitecture(NSString* bundlePath) {
    NSString* executablePath = GuestExecutablePath(bundlePath);
    if (executablePath == nil) {
        return nil;
    }
    // Read the Mach-O header directly: magic + cputype are the first bytes.
    // Supports both thin Mach-O and universal (FAT) binaries.
    NSData* data = [NSData dataWithContentsOfFile:executablePath options:NSDataReadingMappedIfSafe
                                            error:nil];
    if (data.length < 8) {
        return nil;
    }
    const uint8_t* bytes = (const uint8_t*)data.bytes;
    const uint32_t magic = CFSwapInt32LittleToHost(*(uint32_t*)bytes);
    if (magic == 0xcafebabe || magic == 0xcafebabf) {
        // Universal binary: pick the first ARM64 slice, else x86-64.
        const uint32_t count = CFSwapInt32BigToHost(*(uint32_t*)(bytes + 4));
        const uint32_t entrySize = magic == 0xcafebabf ? 32 : 20;
        if (data.length < 8 + count * entrySize) {
            return nil;
        }
        NSString* fallback = nil;
        for (uint32_t i = 0; i < count; ++i) {
            const uint32_t cpuType = CFSwapInt32BigToHost(*(uint32_t*)(bytes + 8 + i * entrySize));
            const uint32_t cpuSubtype = CFSwapInt32BigToHost(*(uint32_t*)(bytes + 8 + i * entrySize + 4)) & 0xff000000;
            if (cpuType == 0x0100000c) {
                return cpuSubtype == 2 ? @"arm64e" : @"arm64";
            }
            if (cpuType == 0x01000007 && fallback == nil) {
                fallback = @"x86-64";
            }
        }
        return fallback;
    }
    // Thin Mach-O: magic is little-endian 0xfeedfacf.
    if (magic != 0xfeedfacf) {
        return nil;
    }
    const uint32_t cpuType = CFSwapInt32LittleToHost(*(uint32_t*)(bytes + 4));
    const uint32_t cpuSubtype = CFSwapInt32LittleToHost(*(uint32_t*)(bytes + 8));
    if (cpuType == 0x0100000c) {
        return (cpuSubtype & ~0xff000000U) == 2 ? @"arm64e" : @"arm64";
    }
    if (cpuType == 0x01000007) {
        return @"x86-64";
    }
    return nil;
}

BOOL MOSAICArchitectureIsSupported(NSString* architecture) {
    return [architecture isEqualToString:@"arm64"] ||
           [architecture isEqualToString:@"arm64e"];
}

MOSAICRuntimeSummary* MOSAICRuntimeSummaryForBundle(NSString* bundlePath) {
    mosaic::runtime::LaunchPlan plan;
    mosaic::core::Status status;
    auto provider = LoadAndPreflight(bundlePath, plan, status);
    if (!provider) {
        return nil;
    }

    MOSAICRuntimeSummary* summary = [[MOSAICRuntimeSummary alloc] init];
    summary.displayName = [NSString stringWithUTF8String:plan.application.displayName.c_str()];
    summary.architecture = ArchitectureName(plan.mainImage.architecture);
    summary.forwardCount = (NSInteger)CountDisposition(
        plan.dependencies, mosaic::runtime::DependencyDisposition::HostForward);
    summary.compatibilityCount = (NSInteger)CountDisposition(
        plan.dependencies, mosaic::runtime::DependencyDisposition::CompatibilityLayer);
    summary.guestCount = (NSInteger)CountDisposition(
        plan.dependencies, mosaic::runtime::DependencyDisposition::GuestImage);
    summary.codeSignatureValid = plan.codeSignatureValid;
    return summary;
}
