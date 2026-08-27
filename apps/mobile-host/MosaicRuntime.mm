#import "MosaicRuntime.h"

#import "MosaicLaunch.h"

#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include <mosaic/aot/AOTExecutionProvider.h>
#include <mosaic/aot/AOTImage.h>
#include <mosaic/compatibility/CompatibilityAnalyzer.h>
#include <mosaic/compatibility/DependencyInspector.h>
#include <mosaic/exec/ExecutionProvider.h>
#include <mosaic/exec/ProviderRegistry.h>
#include <mosaic/runtime/ApplicationRuntime.h>

#include <TargetConditionals.h>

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

namespace {

void SetRuntimeError(NSError** error, NSString* message) {
    if (error == nullptr) return;
    *error = [NSError errorWithDomain:@"dev.mosaic.runtime" code:1 userInfo:@{
        NSLocalizedDescriptionKey : message ?: @"Operazione runtime non riuscita."
    }];
}

NSString* StringFromUTF8(const std::string& value) {
    return value.empty() ? @"" : [NSString stringWithUTF8String:value.c_str()];
}

NSString* CompatibilityStateLabel(mosaic::compatibility::CompatibilityState state) {
    return StringFromUTF8(mosaic::compatibility::compatibilityStateName(state));
}

NSString* DependencyDispositionLabel(
    mosaic::compatibility::DependencyDisposition disposition) {
    return StringFromUTF8(mosaic::compatibility::dependencyDispositionName(disposition));
}

NSString* ProviderKindLabel(mosaic::exec::ProviderKind kind) {
    return StringFromUTF8(mosaic::exec::providerKindName(kind));
}

NSString* ISO8601DateString(NSDate* date) {
    NSISO8601DateFormatter* formatter = [[NSISO8601DateFormatter alloc] init];
    formatter.formatOptions = NSISO8601DateFormatWithInternetDateTime |
                              NSISO8601DateFormatWithFractionalSeconds;
    return [formatter stringFromDate:date] ?: @"";
}

/// Profile packs are shipped as resources so the mobile analyzer uses the
/// same declarative data as the desktop tools.  Resolve the directory on each
/// request: importing or replacing a profile pack is immediately reflected in
/// the next analysis without restarting Mosaic.
bool LoadCompatibilityProfiles(mosaic::compatibility::CompatibilityDatabase& database) {
    NSMutableArray<NSString*>* candidates = [NSMutableArray array];
    NSString* directory = [[NSBundle mainBundle]
        pathForResource:@"CompatibilityProfiles" ofType:nil];
    if (directory.length > 0) [candidates addObject:directory];

    // Xcode may flatten a single resource depending on the generator.  The
    // direct lookup keeps the runtime compatible with both layouts.
    NSString* profile = [[NSBundle mainBundle] pathForResource:@"memdbg"
                                                          ofType:@"profile"];
    if (profile.length > 0) {
        [candidates addObject:[profile stringByDeletingLastPathComponent]];
    }

    NSFileManager* fileManager = NSFileManager.defaultManager;
    for (NSString* path in candidates) {
        BOOL isDirectory = NO;
        if (![fileManager fileExistsAtPath:path isDirectory:&isDirectory] || !isDirectory) {
            continue;
        }
        const mosaic::core::Status status = database.loadDirectory(
            std::string(path.fileSystemRepresentation));
        if (status) return true;
    }
    return false;
}

mosaic::compatibility::ExecutionPreference UserExecutionPreference(
    mosaic::compatibility::ExecutionPreference fallback) {
    NSString* mode = [NSUserDefaults.standardUserDefaults objectForKey:@"MOSAICExecutionMode"];
    if (![mode isKindOfClass:NSString.class] || [mode isEqualToString:@"Auto"]) return fallback;
    if ([mode isEqualToString:@"AOT"]) return mosaic::compatibility::ExecutionPreference::AOT;
    if ([mode isEqualToString:@"Native"]) return mosaic::compatibility::ExecutionPreference::Native;
    if ([mode isEqualToString:@"Interprete"]) {
        return mosaic::compatibility::ExecutionPreference::Interpreter;
    }
    return fallback;
}

bool AnalyzeBundle(NSString* bundlePath,
                   mosaic::compatibility::CompatibilityReport& report,
                   NSError** error,
                   bool* profilePackLoaded = nullptr) {
    if (bundlePath.length == 0) {
        SetRuntimeError(error, @"Percorso del bundle vuoto.");
        return false;
    }
    mosaic::compatibility::CompatibilityDatabase database;
    const bool loadedProfiles = LoadCompatibilityProfiles(database);
    if (profilePackLoaded != nullptr) *profilePackLoaded = loadedProfiles;
    mosaic::compatibility::CompatibilityAnalyzer analyzer(
        loadedProfiles ? &database : nullptr);
    const mosaic::core::Status status = analyzer.analyze(
        std::string(bundlePath.fileSystemRepresentation), report);
    if (!status) {
        SetRuntimeError(error, StringFromUTF8(status.message));
        return false;
    }
    return true;
}

/// A read-only provider description used by the UI planner. The real launch
/// path still owns provider lifecycles; keeping this snapshot provider local
/// prevents opening files or enabling JIT merely by viewing a detail screen.
class FrontendProvider final : public mosaic::exec::ExecutionProvider {
public:
    FrontendProvider(mosaic::exec::ProviderKind kind, const char* name,
                     bool available, bool prepared, bool jit)
        : kind_(kind), name_(name), available_(available), prepared_(prepared), jit_(jit) {}

    mosaic::exec::ProviderKind kind() const override { return kind_; }
    std::string_view name() const override { return name_; }
    bool isPrepared() const override { return prepared_; }
    bool isAvailable() override { return available_; }
    bool prepare() override { return available_ && prepared_; }
    bool enableForProcess(pid_t) override { return available_ && prepared_; }
    mosaic::exec::JITCapabilities capabilities() override {
        mosaic::exec::JITCapabilities capabilities;
        capabilities.jitEnabled = jit_;
        capabilities.fileBackedExec = kind_ == mosaic::exec::ProviderKind::AOT && prepared_;
        return capabilities;
    }

private:
    mosaic::exec::ProviderKind kind_;
    const char* name_;
    bool available_;
    bool prepared_;
    bool jit_;
};

mosaic::exec::ProviderRegistry* FrontendProviderRegistry(NSString* bundlePath) {
    auto registry = std::make_unique<mosaic::exec::ProviderRegistry>();
    const bool aotReady = [NSFileManager.defaultManager
        fileExistsAtPath:AOTImagePathForBundle(bundlePath)];
    // AOT is advertised as available even before its image exists: this is
    // what lets the shared planner report "preparation required" instead of
    // hiding the preferred path behind an interpreter fallback.
    registry->registerProvider(std::make_shared<FrontendProvider>(
        mosaic::exec::ProviderKind::AOT, "AOT", true, aotReady, false));
#if TARGET_OS_OSX || TARGET_OS_SIMULATOR
    const bool nativeAvailable = true;
#else
    const bool nativeAvailable = false;
#endif
    registry->registerProvider(std::make_shared<FrontendProvider>(
        mosaic::exec::ProviderKind::Native, "Native", nativeAvailable,
        nativeAvailable, nativeAvailable));
    registry->registerProvider(std::make_shared<FrontendProvider>(
        mosaic::exec::ProviderKind::DebugJIT, "Debug JIT", false, false, false));
    // The mobile launcher currently has one concrete path: signed,
    // file-backed AOT images loaded by MosaicAOT.appex.  Keep the interpreter
    // provider visible in the architecture, but do not advertise it as
    // launchable until a real interpreter frontend is wired into this host.
    registry->registerProvider(std::make_shared<FrontendProvider>(
        mosaic::exec::ProviderKind::Interpreter, "Interpreter", false, false, false));
    return registry.release();
}

NSDictionary* ReportDictionary(const mosaic::compatibility::CompatibilityReport& report,
                               NSString* bundlePath,
                               bool profilePackLoaded) {
    NSMutableArray* dependencyRecords = [NSMutableArray arrayWithCapacity:report.dependencyRecords.size()];
    for (const auto& dependency : report.dependencyRecords) {
        [dependencyRecords addObject:@{
            @"installName" : StringFromUTF8(dependency.installName),
            @"resolvedPath" : StringFromUTF8(dependency.resolvedPath),
            @"disposition" : DependencyDispositionLabel(dependency.disposition),
            @"dispositionCode" : @(static_cast<NSInteger>(dependency.disposition)),
            @"reason" : StringFromUTF8(dependency.reason),
        }];
    }
    NSMutableArray* findings = [NSMutableArray arrayWithCapacity:report.findings.size()];
    for (const auto& finding : report.findings) {
        [findings addObject:StringFromUTF8(finding)];
    }
    NSMutableArray* dependencies = [NSMutableArray arrayWithCapacity:report.dependencies.size()];
    for (const auto& dependency : report.dependencies) {
        [dependencies addObject:StringFromUTF8(dependency)];
    }

    NSMutableDictionary* dependencySummary = [NSMutableDictionary dictionary];
    for (const auto& dependency : report.dependencyRecords) {
        NSString* label = DependencyDispositionLabel(dependency.disposition);
        NSInteger count = [dependencySummary[label] integerValue];
        dependencySummary[label] = @(count + 1);
    }

    NSDictionary* aotAttributes = [NSFileManager.defaultManager
        attributesOfItemAtPath:AOTImagePathForBundle(bundlePath) error:nil];
    BOOL aotPresent = aotAttributes != nil;
    NSNumber* aotSize = aotAttributes[NSFileSize] ?: @0;
    NSDate* aotModifiedAt = aotAttributes[NSFileModificationDate];
    NSString* architecture = ArchitectureName(report.architecture);
    return @{
        @"bundleIdentifier" : StringFromUTF8(report.identity.bundleIdentifier),
        @"executable" : StringFromUTF8(report.identity.executableName),
        @"version" : StringFromUTF8(report.identity.version),
        @"architecture" : architecture,
        @"architectureSupported" : @(MOSAICArchitectureIsSupported(architecture)),
        @"state" : CompatibilityStateLabel(report.state),
        @"stateCode" : @(static_cast<NSInteger>(report.state)),
        @"executionPreference" : StringFromUTF8(
            mosaic::compatibility::executionPreferenceName(report.executionPreference)),
        @"profileID" : StringFromUTF8(report.profileID),
        @"reason" : StringFromUTF8(report.reason),
        @"findings" : findings,
        @"dependencies" : dependencies,
        @"dependencyRecords" : dependencyRecords,
        @"hasEntryPoint" : @(report.hasEntryPoint),
        @"hasCodeSignature" : @(report.hasCodeSignature),
        @"generatedAt" : ISO8601DateString([NSDate date]),
        @"profilePackLoaded" : @(profilePackLoaded),
        @"aotImagePresent" : @(aotPresent),
        @"aotImageSize" : aotSize,
        @"aotImageModifiedAt" : aotModifiedAt ? ISO8601DateString(aotModifiedAt) : @"",
        @"dependencySummary" : dependencySummary,
    };
}

}  // namespace

NSDictionary* MOSAICAnalyzeCompatibility(NSString* bundlePath, NSError** error) {
    mosaic::compatibility::CompatibilityReport report;
    bool profilePackLoaded = false;
    if (!AnalyzeBundle(bundlePath, report, error, &profilePackLoaded)) return nil;
    return ReportDictionary(report, bundlePath, profilePackLoaded);
}

NSDictionary* MOSAICExecutionPlanForBundle(NSString* bundlePath, NSError** error) {
    mosaic::compatibility::CompatibilityReport report;
    bool profilePackLoaded = false;
    if (!AnalyzeBundle(bundlePath, report, error, &profilePackLoaded)) return nil;
    std::unique_ptr<mosaic::exec::ProviderRegistry> providers(
        FrontendProviderRegistry(bundlePath));
    mosaic::runtime::ApplicationRuntime runtime;
    report.executionPreference = UserExecutionPreference(report.executionPreference);
    mosaic::runtime::ExecutionPlan plan = runtime.planExecution(report, *providers);
    NSString* forced = [NSUserDefaults.standardUserDefaults objectForKey:@"MOSAICForcedProvider"];
    if ([forced isKindOfClass:NSString.class] && ![forced isEqualToString:@"Auto"]) {
        mosaic::exec::ProviderKind forcedKind = mosaic::exec::ProviderKind::Unknown;
        if ([forced isEqualToString:@"AOT"]) forcedKind = mosaic::exec::ProviderKind::AOT;
        else if ([forced isEqualToString:@"Native"]) forcedKind = mosaic::exec::ProviderKind::Native;
        else if ([forced isEqualToString:@"Debug JIT"]) forcedKind = mosaic::exec::ProviderKind::DebugJIT;
        else if ([forced isEqualToString:@"Interprete"]) forcedKind = mosaic::exec::ProviderKind::Interpreter;
        for (const auto& candidate : plan.candidates) {
            if (candidate.kind != forcedKind) continue;
            plan.provider = candidate.kind;
            plan.providerName = candidate.name;
            plan.available = candidate.available;
            plan.requiresPreparation = candidate.available && !candidate.prepared;
            plan.usesJIT = candidate.capabilities.jitEnabled;
            plan.rationale = std::string("Provider imposto dalle impostazioni sviluppatore: ") +
                             candidate.name + ".";
            break;
        }
    }
    NSString* nextAction = @"Avvia l'app con il provider selezionato.";
    if (plan.requiresPreparation) {
        nextAction = @"Genera l'immagine AOT prima di avviare l'app.";
    } else if (!plan.available || plan.provider == mosaic::exec::ProviderKind::Unknown) {
        nextAction = @"Nessun provider pronto: verifica compatibilità e dipendenze.";
    } else if (plan.usesJIT) {
        nextAction = @"Avvia con cautela: il provider selezionato usa JIT.";
    }
    NSDictionary* analysis = ReportDictionary(report, bundlePath, profilePackLoaded);
    NSMutableArray* candidates = [NSMutableArray arrayWithCapacity:plan.candidates.size()];
    for (const auto& candidate : plan.candidates) {
        [candidates addObject:@{
            @"provider" : ProviderKindLabel(candidate.kind),
            @"providerCode" : @(static_cast<NSInteger>(candidate.kind)),
            @"name" : StringFromUTF8(candidate.name),
            @"available" : @(candidate.available),
            @"prepared" : @(candidate.prepared),
            @"jitEnabled" : @(candidate.capabilities.jitEnabled),
            @"fileBackedExec" : @(candidate.capabilities.fileBackedExec),
        }];
    }
    return @{
        @"provider" : ProviderKindLabel(plan.provider),
        @"providerCode" : @(static_cast<NSInteger>(plan.provider)),
        @"providerName" : StringFromUTF8(plan.providerName),
        @"requestedPreference" : StringFromUTF8(
            mosaic::compatibility::executionPreferenceName(plan.requestedPreference)),
        @"available" : @(plan.available),
        @"ready" : @(plan.isReady()),
        @"requiresPreparation" : @(plan.requiresPreparation),
        @"usesJIT" : @(plan.usesJIT),
        @"rationale" : StringFromUTF8(plan.rationale),
        @"nextAction" : nextAction,
        @"generatedAt" : ISO8601DateString([NSDate date]),
        @"analysis" : analysis,
        @"profileID" : analysis[@"profileID"] ?: @"",
        @"compatibilityReason" : analysis[@"reason"] ?: @"",
        @"aotImagePresent" : analysis[@"aotImagePresent"] ?: @NO,
        @"candidates" : candidates,
        @"compatibilityState" : CompatibilityStateLabel(report.state),
    };
}

NSString* MOSAICCompatibilityMarkdownForBundle(NSString* bundlePath, NSError** error) {
    mosaic::compatibility::CompatibilityReport report;
    if (!AnalyzeBundle(bundlePath, report, error, nullptr)) return nil;
    return StringFromUTF8(report.toMarkdown());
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
