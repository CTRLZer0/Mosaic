/*
 * Mosaic — mobile runtime bridge.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: presentation-neutral bridge to analysis, planning and preparation.
 * Changelog:
 * - 2026-08-31: gate native-mobile planning on architecture and MinimumOSVersion.
 * - 2026-08-31: surface native IPA capability findings through the shared compatibility report.
 * - 2026-08-31: expose native iOS/iPadOS runner readiness without synthetic AOT artifacts.
 * - 2026-08-31: resolve both macOS and native iOS/iPadOS bundle executables.
 * - 2026-08-27: route AOT generation through the shared preparation service.
 */
#import "MosaicRuntime.h"

#import "MosaicLaunch.h"
#import "MosaicLocalization.h"

#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include <mosaic/aot/AOTExecutionProvider.h>
#include <mosaic/aot/AOTImage.h>
#include <mosaic/aot/AOTPreparation.h>
#include <mosaic/compatibility/CompatibilityAnalyzer.h>
#include <mosaic/compatibility/DependencyInspector.h>
#include <mosaic/exec/ExecutionProvider.h>
#include <mosaic/exec/ProviderRegistry.h>
#include <mosaic/loader/MachOLoader.h>
#include <mosaic/process/ApplicationBundle.h>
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

static BOOL InspectApplicationBundle(NSString* bundlePath,
                                     mosaic::process::ApplicationInfo& application) {
    if (bundlePath.length == 0) return NO;
    const auto status = mosaic::process::ApplicationBundle().inspect(
        std::string(bundlePath.fileSystemRepresentation), application);
    return !!status;
}

static BOOL NativeMobileBundle(NSString* bundlePath) {
    mosaic::process::ApplicationInfo application;
    return InspectApplicationBundle(bundlePath, application) &&
           application.isNativeMobileApplication();
}

static BOOL ParseAppleSystemVersion(NSString* value, NSOperatingSystemVersion* version) {
    if (value.length == 0 || version == nullptr) return NO;
    NSArray<NSString*>* components = [value componentsSeparatedByString:@"."];
    if (components.count == 0 || components.count > 3) return NO;

    NSInteger numbers[3] = {0, 0, 0};
    NSCharacterSet* digits = NSCharacterSet.decimalDigitCharacterSet;
    for (NSUInteger index = 0; index < components.count; ++index) {
        NSString* component = components[index];
        if (component.length == 0 ||
            [component rangeOfCharacterFromSet:digits.invertedSet].location != NSNotFound) {
            return NO;
        }
        unsigned long long number = component.longLongValue;
        if (number > NSIntegerMax) return NO;
        numbers[index] = (NSInteger)number;
    }
    *version = (NSOperatingSystemVersion){numbers[0], numbers[1], numbers[2]};
    return YES;
}

static NSString* CurrentSystemVersionLabel(void) {
    NSOperatingSystemVersion version = NSProcessInfo.processInfo.operatingSystemVersion;
    return [NSString stringWithFormat:@"%ld.%ld.%ld",
                                      (long)version.majorVersion,
                                      (long)version.minorVersion,
                                      (long)version.patchVersion];
}

BOOL MOSAICSystemMeetsBundleMinimumVersion(
    NSString* bundlePath,
    NSString* _Nullable * _Nullable minimumVersion) {
    if (minimumVersion != nullptr) *minimumVersion = nil;
    mosaic::process::ApplicationInfo application;
    if (!InspectApplicationBundle(bundlePath, application) ||
        !application.isNativeMobileApplication() ||
        application.minimumSystemVersion.empty()) {
        return YES;
    }

    NSString* value = [NSString stringWithUTF8String:application.minimumSystemVersion.c_str()];
    if (minimumVersion != nullptr) *minimumVersion = value;
    NSOperatingSystemVersion required = {0, 0, 0};
    // Invalid metadata is reported as a finding but is intentionally non-blocking;
    // Apple bundles in the wild occasionally contain vendor-specific version text.
    if (!ParseAppleSystemVersion(value, &required)) return YES;
    return [NSProcessInfo.processInfo isOperatingSystemAtLeastVersion:required];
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
    if (!status) return nullptr;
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

    // The mobile path is JIT-less: Mosaic converts the selected ARM64 guest
    // executable into a signed dylib and lets dyld map executable segments in
    // an isolated runner slot. The mmap+mprotect AOT executor remains available
    // to host-side tools and tests where the platform permits it.
    MOSAICGuestLaunchResult* launch = MOSAICLaunchGuest(bundlePath, @[], nil, nil);
    outcome.ran = launch.ran;
    outcome.title = launch.title;
    outcome.message = launch.message;
    outcome.duration = launch.duration;
    return outcome;
}

#if 0
MOSAICExecutionOutcome* MOSAICRunGuestExecutionLegacy(NSString* bundlePath) {
    MOSAICExecutionOutcome* outcome = [[MOSAICExecutionOutcome alloc] init];
    NSDate* startedAt = [NSDate date];

    mosaic::runtime::LaunchPlan plan;
    mosaic::core::Status status;
    auto provider = LoadAndPreflight(bundlePath, plan, status);
    if (!provider) {
        outcome.ran = NO;
        outcome.title = MOSAICL(@"runtime.invalid_aot_image");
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
        outcome.title = MOSAICL(@"runtime.execution_interrupted");
        outcome.message = [[header stringByAppendingString:@"\n"]
            stringByAppendingString:[NSString stringWithUTF8String:status.message.c_str()]];
        outcome.duration = [[NSDate date] timeIntervalSinceDate:startedAt];
        return outcome;
    }

    outcome.ran = YES;
    outcome.title = MOSAICL(@"runtime.guest_terminated");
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
    if (NativeMobileBundle(bundlePath)) return YES;
    mosaic::aot::AOTPreparationResult preparation;
    const mosaic::core::Status status = mosaic::aot::AOTPreparationService().ensureForBundle(
        std::string(bundlePath.fileSystemRepresentation), preparation);
    if (!status) {
        if (error != nullptr) {
            *error = [NSError errorWithDomain:@"dev.mosaic.aot" code:1 userInfo:@{
                NSLocalizedDescriptionKey :
                    [NSString stringWithUTF8String:status.message.c_str()]
            }];
        }
        return NO;
    }
    return YES;
}

static NSString* GuestExecutablePath(NSString* bundlePath) {
    mosaic::process::ApplicationInfo application;
    if (!InspectApplicationBundle(bundlePath, application) || application.executablePath.empty()) return nil;
    NSString* path = [NSString stringWithUTF8String:application.executablePath.c_str()];
    return [NSFileManager.defaultManager fileExistsAtPath:path] ? path : nil;
}

NSString* MOSAICDetectArchitecture(NSString* bundlePath) {
    NSString* executablePath = GuestExecutablePath(bundlePath);
    if (executablePath == nil) return nil;
    mosaic::loader::ImageInfo image;
    const mosaic::core::Status status = mosaic::loader::MachOLoader().inspectImage(
        std::string(executablePath.fileSystemRepresentation), image);
    return status ? ArchitectureName(image.architecture) : nil;
}

BOOL MOSAICArchitectureIsSupported(NSString* architecture) {
    return [architecture isEqualToString:@"arm64"] ||
           [architecture isEqualToString:@"arm64e"];
}

namespace {

void SetRuntimeError(NSError** error, NSString* message) {
    if (error == nullptr) return;
    *error = [NSError errorWithDomain:@"dev.mosaic.runtime" code:1 userInfo:@{
        NSLocalizedDescriptionKey : message ?: MOSAICL(@"errors.runtime_operation")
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

NSArray<NSString*>* NativeMobileCapabilityFindings(NSString* bundlePath) {
    if (!NativeMobileBundle(bundlePath)) return @[];
    NSMutableArray<NSString*>* findings = [NSMutableArray array];
    NSFileManager* fileManager = NSFileManager.defaultManager;
    NSDictionary* info = [NSDictionary dictionaryWithContentsOfFile:
        [bundlePath stringByAppendingPathComponent:@"Info.plist"]] ?: @{};

    NSString* plugInsPath = [bundlePath stringByAppendingPathComponent:@"PlugIns"];
    NSArray<NSString*>* plugIns = [fileManager contentsOfDirectoryAtPath:plugInsPath error:nil] ?: @[];
    NSUInteger extensionCount = 0;
    for (NSString* item in plugIns) {
        if ([item.pathExtension.lowercaseString isEqualToString:@"appex"]) ++extensionCount;
    }
    if (extensionCount > 0) {
        [findings addObject:[NSString stringWithFormat:
            @"Contiene %lu app extension: il bundle viene preservato, ma la runner corrente non le ospita come processi separati.",
            (unsigned long)extensionCount]];
    }

    for (NSString* component in @[@"AppClips", @"Watch"]) {
        BOOL isDirectory = NO;
        NSString* path = [bundlePath stringByAppendingPathComponent:component];
        if ([fileManager fileExistsAtPath:path isDirectory:&isDirectory] && isDirectory) {
            [findings addObject:[NSString stringWithFormat:
                @"Contiene %@ components: richiedono lifecycle di sistema dedicato e non vengono promossi a guest separati.",
                component]];
        }
    }

    NSArray* backgroundModes = [info[@"UIBackgroundModes"] isKindOfClass:NSArray.class]
        ? info[@"UIBackgroundModes"] : nil;
    if (backgroundModes.count > 0) {
        [findings addObject:[NSString stringWithFormat:
            @"Dichiara background modes (%@): l'esecuzione resta vincolata al lifecycle della runner Mosaic.",
            [backgroundModes componentsJoinedByString:@", "]]];
    }

    id requiredCapabilities = info[@"UIRequiredDeviceCapabilities"];
    if ([requiredCapabilities isKindOfClass:NSArray.class] &&
        [(NSArray*)requiredCapabilities count] > 0) {
        [findings addObject:[NSString stringWithFormat:
            @"Dichiara capability hardware obbligatorie: %@.",
            [(NSArray*)requiredCapabilities componentsJoinedByString:@", "]]];
    } else if ([requiredCapabilities isKindOfClass:NSDictionary.class] &&
               [(NSDictionary*)requiredCapabilities count] > 0) {
        NSArray* keys = [[(NSDictionary*)requiredCapabilities allKeys]
            sortedArrayUsingSelector:@selector(localizedCaseInsensitiveCompare:)];
        [findings addObject:[NSString stringWithFormat:
            @"Dichiara capability hardware obbligatorie: %@.",
            [keys componentsJoinedByString:@", "]]];
    }

    NSArray* backgroundTasks = [info[@"BGTaskSchedulerPermittedIdentifiers"] isKindOfClass:NSArray.class]
        ? info[@"BGTaskSchedulerPermittedIdentifiers"] : nil;
    if (backgroundTasks.count > 0) {
        [findings addObject:[NSString stringWithFormat:
            @"Dichiara %lu BGTaskScheduler identifier: la pianificazione di sistema non è ancora virtualizzata.",
            (unsigned long)backgroundTasks.count]];
    }
    return findings;
}

bool LoadCompatibilityProfiles(mosaic::compatibility::CompatibilityDatabase& database) {
    NSMutableArray<NSString*>* candidates = [NSMutableArray array];
    NSString* directory = [[NSBundle mainBundle]
        pathForResource:@"CompatibilityProfiles" ofType:nil];
    if (directory.length > 0) [candidates addObject:directory];

    NSString* profile = [[NSBundle mainBundle] pathForResource:@"memdbg"
                                                          ofType:@"profile"];
    if (profile.length > 0) {
        [candidates addObject:[profile stringByDeletingLastPathComponent]];
    }

    NSFileManager* fileManager = NSFileManager.defaultManager;
    for (NSString* path in candidates) {
        BOOL isDirectory = NO;
        if (![fileManager fileExistsAtPath:path isDirectory:&isDirectory] || !isDirectory) continue;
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
    bool enableForProcess(mosaic::platform::ProcessId) override { return available_ && prepared_; }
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
    const bool nativeMobile = NativeMobileBundle(bundlePath);
    const bool aotArtifactReady = [NSFileManager.defaultManager
        fileExistsAtPath:AOTImagePathForBundle(bundlePath)];
    NSString* architecture = MOSAICDetectArchitecture(bundlePath);
    NSString* minimumVersion = nil;
    const bool nativePreflightReady = !nativeMobile ||
        (MOSAICArchitectureIsSupported(architecture) &&
         MOSAICSystemMeetsBundleMinimumVersion(bundlePath, &minimumVersion));
    const bool launchAvailable = nativeMobile ? nativePreflightReady : true;
    const bool launchPreparationReady = nativeMobile ? nativePreflightReady : aotArtifactReady;
    registry->registerProvider(std::make_shared<FrontendProvider>(
        mosaic::exec::ProviderKind::AOT,
        nativeMobile ? "Native iOS/iPadOS" : "AOT",
        launchAvailable, launchPreparationReady, false));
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
            @"sdk" : StringFromUTF8(dependency.sdk),
            @"category" : StringFromUTF8(dependency.category),
            @"disposition" : DependencyDispositionLabel(dependency.disposition),
            @"dispositionCode" : @(static_cast<NSInteger>(dependency.disposition)),
            @"reason" : StringFromUTF8(dependency.reason),
        }];
    }
    NSMutableArray* findings = [NSMutableArray arrayWithCapacity:report.findings.size()];
    for (const auto& finding : report.findings) [findings addObject:StringFromUTF8(finding)];
    NSMutableArray* dependencies = [NSMutableArray arrayWithCapacity:report.dependencies.size()];
    for (const auto& dependency : report.dependencies) [dependencies addObject:StringFromUTF8(dependency)];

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
    BOOL architectureSupported = MOSAICArchitectureIsSupported(architecture);
    BOOL nativeMobile = NativeMobileBundle(bundlePath);
    NSString* minimumVersion = nil;
    BOOL minimumVersionSatisfied = !nativeMobile ||
        MOSAICSystemMeetsBundleMinimumVersion(bundlePath, &minimumVersion);
    BOOL nativePreflightReady = !nativeMobile ||
        (architectureSupported && minimumVersionSatisfied);

    if (nativeMobile) {
        if (minimumVersion.length > 0 && !minimumVersionSatisfied) {
            [findings addObject:[NSString stringWithFormat:
                @"Richiede iOS/iPadOS %@ o successivo; il sistema corrente è %@.",
                minimumVersion, CurrentSystemVersionLabel()]];
        }
        [findings addObjectsFromArray:NativeMobileCapabilityFindings(bundlePath)];
    }

    return @{
        @"bundleIdentifier" : StringFromUTF8(report.identity.bundleIdentifier),
        @"executable" : StringFromUTF8(report.identity.executableName),
        @"version" : StringFromUTF8(report.identity.version),
        @"architecture" : architecture,
        @"architectureSupported" : @(architectureSupported),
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
        @"nativeMobileRuntime" : @(nativeMobile),
        @"nativeMobilePreflightReady" : @(nativePreflightReady),
        @"minimumSystemVersion" : minimumVersion ?: @"",
        @"minimumSystemVersionSatisfied" : @(minimumVersionSatisfied),
        @"hostSystemVersion" : CurrentSystemVersionLabel(),
        @"platform" : nativeMobile ? @"iOS / iPadOS" : @"macOS",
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
    const BOOL nativeMobile = NativeMobileBundle(bundlePath);
    std::unique_ptr<mosaic::exec::ProviderRegistry> providers(
        FrontendProviderRegistry(bundlePath));
    mosaic::runtime::ApplicationRuntime runtime;
    report.executionPreference = UserExecutionPreference(report.executionPreference);
    mosaic::runtime::ExecutionPlan plan = runtime.planExecution(report, *providers);

    NSString* forced = [NSUserDefaults.standardUserDefaults objectForKey:@"MOSAICForcedProvider"];
    if (!nativeMobile && [forced isKindOfClass:NSString.class] && ![forced isEqualToString:@"Auto"]) {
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

    NSDictionary* analysis = ReportDictionary(report, bundlePath, profilePackLoaded);
    if (nativeMobile) {
        // Preserve the existing ProviderKind ABI used by current mobile UI
        // consumers while advertising the concrete path by name/flags. The
        // launcher dispatches from ApplicationBundle layout and never attempts
        // to consume an AOT image for this bundle.
        const BOOL nativeReady = [analysis[@"nativeMobilePreflightReady"] boolValue];
        plan.provider = mosaic::exec::ProviderKind::AOT;
        plan.providerName = "Native iOS/iPadOS";
        plan.available = nativeReady;
        plan.requiresPreparation = false;
        plan.usesJIT = false;
        if (nativeReady) {
            plan.rationale =
                "Native Apple mobile bundle: use the signed generation-bound runner slot, shared VFS, IOSurface compositor and Mosaic input transport.";
        } else if (![analysis[@"architectureSupported"] boolValue]) {
            plan.rationale = "Native Apple mobile bundle uses an architecture that this runner cannot execute.";
        } else {
            NSString* required = analysis[@"minimumSystemVersion"] ?: @"";
            NSString* host = analysis[@"hostSystemVersion"] ?: @"";
            plan.rationale = std::string([NSString stringWithFormat:
                @"Native Apple mobile bundle requires iOS/iPadOS %@; current system is %@.",
                required, host].UTF8String);
        }
    }

    NSString* nextAction = nativeMobile
        ? ([analysis[@"nativeMobilePreflightReady"] boolValue]
            ? @"Avvia nativamente nella runner slot isolata."
            : @"Il bundle non può essere avviato sul sistema corrente; verifica il preflight nativo.")
        : @"Avvia l'app con il provider selezionato.";
    if (!nativeMobile && plan.requiresPreparation) {
        nextAction = @"L'immagine AOT verrà generata automaticamente al primo avvio.";
    } else if (!plan.available || plan.provider == mosaic::exec::ProviderKind::Unknown) {
        nextAction = nativeMobile
            ? @"Il bundle non può essere avviato sul sistema corrente; verifica architettura e MinimumOSVersion."
            : @"Nessun provider pronto: verifica compatibilità e dipendenze.";
    } else if (plan.usesJIT) {
        nextAction = @"Avvia con cautela: il provider selezionato usa JIT.";
    }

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
        @"nativeMobileRuntime" : @(nativeMobile),
        @"nativeMobilePreflightReady" : analysis[@"nativeMobilePreflightReady"] ?: @YES,
    };
}

NSString* MOSAICCompatibilityMarkdownForBundle(NSString* bundlePath, NSError** error) {
    mosaic::compatibility::CompatibilityReport report;
    bool profilePackLoaded = false;
    if (!AnalyzeBundle(bundlePath, report, error, &profilePackLoaded)) return nil;
    NSMutableString* markdown = [StringFromUTF8(report.toMarkdown()) mutableCopy];
    NSDictionary* analysis = ReportDictionary(report, bundlePath, profilePackLoaded);
    if ([analysis[@"nativeMobileRuntime"] boolValue]) {
        [markdown appendString:@"\n\n## Native mobile preflight\n\n"];
        [markdown appendFormat:@"- Architecture: %@ (%@)\n",
            analysis[@"architecture"] ?: @"unknown",
            [analysis[@"architectureSupported"] boolValue] ? @"supported" : @"unsupported"];
        NSString* minimum = analysis[@"minimumSystemVersion"];
        if (minimum.length > 0) {
            [markdown appendFormat:@"- MinimumOSVersion: %@ (%@ on host %@)\n",
                minimum,
                [analysis[@"minimumSystemVersionSatisfied"] boolValue] ? @"satisfied" : @"not satisfied",
                analysis[@"hostSystemVersion"] ?: @"unknown"];
        }
        NSArray* findings = analysis[@"findings"];
        if (findings.count > 0) {
            [markdown appendString:@"- Findings:\n"];
            for (NSString* finding in findings) [markdown appendFormat:@"  - %@\n", finding];
        }
    }
    return markdown;
}

MOSAICRuntimeSummary* MOSAICRuntimeSummaryForBundle(NSString* bundlePath) {
    mosaic::runtime::LaunchPlan plan;
    mosaic::core::Status status;
    auto provider = LoadAndPreflight(bundlePath, plan, status);
    if (!provider) return nil;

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
