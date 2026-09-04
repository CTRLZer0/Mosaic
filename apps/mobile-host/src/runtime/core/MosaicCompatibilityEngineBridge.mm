/*
 * Mosaic — mobile CompatibilityEngine bridge.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#import "MosaicCompatibilityEngineBridge.h"

#import "MosaicRuntimeUpdateService.h"

#include <filesystem>
#include <memory>
#include <mutex>
#include <string>

namespace {
std::mutex gEngineMutex;
std::unique_ptr<mosaic::compatibility::CompatibilityEngine> gEngine;
std::filesystem::path gKnowledgePath;
bool gKnowledgeDirty = false;

std::filesystem::path UTF8Path(NSString* value) {
    if (value.length == 0) return {};
    const char* bytes = value.fileSystemRepresentation;
    return bytes != nullptr ? std::filesystem::path(bytes) : std::filesystem::path{};
}

NSString* CompatibilityProfileDirectory(void) {
    NSString* directory = [NSBundle.mainBundle pathForResource:@"CompatibilityProfiles" ofType:nil];
    if (directory.length > 0) return directory;
    NSString* profile = [NSBundle.mainBundle pathForResource:@"memdbg" ofType:@"profile"];
    return profile.length > 0 ? profile.stringByDeletingLastPathComponent : nil;
}

NSURL* CompatibilityKnowledgeURL(void) {
    NSURL* applicationSupport = [NSFileManager.defaultManager
        URLForDirectory:NSApplicationSupportDirectory
               inDomain:NSUserDomainMask
      appropriateForURL:nil
                 create:YES
                  error:nil];
    NSURL* directory = [[applicationSupport URLByAppendingPathComponent:@"Mosaic" isDirectory:YES]
        URLByAppendingPathComponent:@"Compatibility" isDirectory:YES];
    [NSFileManager.defaultManager createDirectoryAtURL:directory
                           withIntermediateDirectories:YES
                                            attributes:nil
                                                 error:nil];
    return [directory URLByAppendingPathComponent:@"knowledge.mosaicknowledge" isDirectory:NO];
}

std::filesystem::path ActiveSupportPackDirectory(void) {
    const char* environment = getenv("MOSAIC_SUPPORT_PACK_DIR");
    if (environment != nullptr && environment[0] != '\0') return std::filesystem::path(environment);
    return UTF8Path(MOSAICCompatibilityPackActivationRootURL().path);
}

mosaic::core::Status EnsureEngineLocked(void) {
    if (gEngine != nullptr) return mosaic::core::Status::ok();
    mosaic::compatibility::CompatibilityEngineOptions options;
    options.supportPackDirectory = ActiveSupportPackDirectory();
    options.profileDirectory = UTF8Path(CompatibilityProfileDirectory());
    options.cacheCapacity = 128;
    options.enableCache = true;
    auto engine = std::make_unique<mosaic::compatibility::CompatibilityEngine>(std::move(options));
    const auto status = engine->initialize();
    if (!status) return status;

    NSURL* knowledgeURL = CompatibilityKnowledgeURL();
    gKnowledgePath = UTF8Path(knowledgeURL.path);
    if (!gKnowledgePath.empty() &&
        [NSFileManager.defaultManager fileExistsAtPath:knowledgeURL.path]) {
        (void)engine->loadKnowledge(gKnowledgePath);
    }
    gEngine = std::move(engine);
    gKnowledgeDirty = false;
    return mosaic::core::Status::ok();
}

mosaic::compatibility::CompatibilityEngine* EngineOrNull(void) {
    std::lock_guard lock(gEngineMutex);
    const auto status = EnsureEngineLocked();
    return status ? gEngine.get() : nullptr;
}

bool IsDependencySuggestion(const mosaic::compatibility::CompatibilitySuggestion& suggestion) {
    using Kind = mosaic::compatibility::CompatibilitySuggestionKind;
    return suggestion.kind == Kind::DependencyProvider && suggestion.confidence >= 0.50 &&
           (suggestion.subject.starts_with("@rpath/") ||
            suggestion.subject.starts_with("@loader_path/"));
}
}  // namespace

void MOSAICCompatibilityEngineInitialize(void) {
    std::lock_guard lock(gEngineMutex);
    const auto status = EnsureEngineLocked();
    if (!status) {
        NSLog(@"[MosaicCompatEngine] initialization failed: %s", status.message.c_str());
    }
}

bool FlushKnowledgeLocked(void) {
    if (!gKnowledgeDirty || gEngine == nullptr || gKnowledgePath.empty()) return true;
    const bool saved = gEngine->saveKnowledge(gKnowledgePath);
    if (saved) gKnowledgeDirty = false;
    return saved;
}

BOOL MOSAICCompatibilityEngineIngestLogLine(NSString* line) {
    if (line.length == 0) return NO;
    auto* engine = EngineOrNull();
    if (engine == nullptr) return NO;
    const char* utf8 = line.UTF8String;
    if (utf8 == nullptr) return NO;
    const bool learned = engine->ingestLogLine(utf8);
    if (learned) {
        std::lock_guard lock(gEngineMutex);
        gKnowledgeDirty = true;
    }
    return learned ? YES : NO;
}

void MOSAICCompatibilityEngineFlushKnowledge(void) {
    std::lock_guard lock(gEngineMutex);
    if (!FlushKnowledgeLocked()) {
        NSLog(@"[MosaicCompatEngine] unable to persist compatibility knowledge");
    }
}

void MOSAICCompatibilityEngineReloadSupportPacks(void) {
    auto* engine = EngineOrNull();
    if (engine == nullptr) return;
    const auto status = engine->reloadSupportPacks();
    if (!status) {
        NSLog(@"[MosaicCompatEngine] support-pack reload failed: %s", status.message.c_str());
    }
}

mosaic::core::Status MOSAICCompatibilityEngineAnalyze(
    NSString* bundlePath,
    mosaic::compatibility::CompatibilityEngineResult& out) {
    if (bundlePath.length == 0) {
        return mosaic::core::Status::error(
            mosaic::core::StatusCode::InvalidArgument, "empty bundle path");
    }
    auto* engine = EngineOrNull();
    if (engine == nullptr) {
        return mosaic::core::Status::error(
            mosaic::core::StatusCode::InternalError, "CompatibilityEngine unavailable");
    }
    const char* path = bundlePath.fileSystemRepresentation;
    if (path == nullptr) {
        return mosaic::core::Status::error(
            mosaic::core::StatusCode::InvalidArgument, "bundle path is not representable");
    }
    return engine->analyze(path, out);
}

mosaic::compatibility::ShimRegistry MOSAICCompatibilityEngineRegistrySnapshot(void) {
    auto* engine = EngineOrNull();
    return engine != nullptr
        ? engine->registrySnapshot()
        : mosaic::compatibility::ShimRegistry::makeDefault();
}

NSArray<NSString*>* MOSAICCompatibilityEngineDependencyHotSet(NSString* bundlePath) {
    mosaic::compatibility::CompatibilityEngineResult result;
    const auto status = MOSAICCompatibilityEngineAnalyze(bundlePath, result);
    if (!status) return @[];
    NSMutableOrderedSet<NSString*>* hotSet = [NSMutableOrderedSet orderedSet];
    for (const auto& suggestion : result.suggestions) {
        if (!IsDependencySuggestion(suggestion)) continue;
        NSString* subject = [NSString stringWithUTF8String:suggestion.subject.c_str()];
        if (subject.length == 0) continue;
        [hotSet addObject:subject];
        if (hotSet.count >= 64) break;
    }
    return hotSet.array;
}
