/*
 * Mosaic — opt-in on-device MosaicXEC tier benchmark.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#import "MosaicXECDeviceBenchmark.h"

#import <Foundation/Foundation.h>

#include <algorithm>
#include <cstdlib>
#include <string>
#include <sys/sysctl.h>

#include <mosaic/exec/XECCPUBenchmark.h>

namespace {

using namespace mosaic::exec;

size_t environmentCount(const char* name, size_t fallback, size_t maximum) {
    const char* value = getenv(name);
    if (value == nullptr || value[0] == '\0') return fallback;
    char* end = nullptr;
    const unsigned long long parsed = strtoull(value, &end, 10);
    if (end == value || *end != '\0' || parsed == 0) return fallback;
    return std::min(static_cast<size_t>(parsed), maximum);
}

std::string utf8(NSString* value) {
    const char* bytes = value.UTF8String;
    return bytes == nullptr ? std::string("unknown") : std::string(bytes);
}

std::string machineIdentifier() {
    size_t size = 0;
    if (sysctlbyname("hw.machine", nullptr, &size, nullptr, 0) != 0 || size == 0)
        return "unknown";
    std::string buffer(size, '\0');
    if (sysctlbyname("hw.machine", buffer.data(), &size, nullptr, 0) != 0)
        return "unknown";
    return std::string(buffer.c_str());
}

NSString* safeRunID() {
    NSString* raw = [NSString stringWithUTF8String:
        getenv("MOSAIC_AUTOTEST_RUN_ID") ?: ""];
    if (raw.length == 0) raw = NSUUID.UUID.UUIDString;
    NSCharacterSet* allowed = [NSCharacterSet characterSetWithCharactersInString:
        @"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-"];
    NSMutableString* result = [NSMutableString string];
    for (NSUInteger index = 0; index < raw.length; ++index) {
        const unichar value = [raw characterAtIndex:index];
        if ([allowed characterIsMember:value]) [result appendFormat:@"%C", value];
    }
    return result.length > 0 ? result : NSUUID.UUID.UUIDString;
}

std::string failureJson(const std::string& diagnostic) {
    std::string escaped;
    escaped.reserve(diagnostic.size() + 64);
    for (const char value : diagnostic) {
        if (value == '"' || value == '\\') escaped.push_back('\\');
        escaped.push_back(value);
    }
    return "{\"schema\":1,\"resultsValid\":false,\"setupError\":\"" +
        escaped + "\"}";
}

}  // namespace

void MOSAICRunXECDeviceBenchmark(void) {
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
        XECBenchmarkConfig config;
        config.samples = environmentCount("MOSAIC_XEC_BENCHMARK_SAMPLES",
                                          5'000, 10'000);
        config.warmups = environmentCount("MOSAIC_XEC_BENCHMARK_WARMUPS",
                                          500, 2'000);
        const char* buildConfiguration =
            getenv("MOSAIC_AUTOTEST_XEC_BUILD_CONFIGURATION");
        const char* lto = getenv("MOSAIC_AUTOTEST_XEC_LTO");
        config.releaseBuild = buildConfiguration != nullptr &&
            std::string(buildConfiguration) == "Release";
        config.ltoEnabled = lto != nullptr &&
            (std::string(lto) == "ON" || std::string(lto) == "TRUE" ||
             std::string(lto) == "1");
        config.deviceModel = machineIdentifier();
        config.osVersion = utf8(NSProcessInfo.processInfo.operatingSystemVersionString);
        config.xecCommitSHA = utf8([NSString stringWithUTF8String:
            getenv("MOSAIC_AUTOTEST_XEC_SOURCE_REVISION") ?: "unknown"]);
        config.compilerBuildConfiguration =
            std::string("AppleClang ") + __clang_version__ + " / iOS arm64 " +
            (buildConfiguration != nullptr && buildConfiguration[0] != '\0'
                 ? buildConfiguration
                 : "unknown") +
            " / LTO " +
            (lto != nullptr && lto[0] != '\0' ? lto : "unknown");

        XECBenchmarkReport report;
        std::string diagnostic;
        const bool success = runXECBenchmark(config, report, diagnostic);
        if (success) {
            NSLog(@"[MosaicXECTierBenchmark]\n%s", report.toTable().c_str());
        }
        const std::string json = success ? report.toJson() : failureJson(diagnostic);

        NSURL* documents = [NSFileManager.defaultManager
            URLsForDirectory:NSDocumentDirectory inDomains:NSUserDomainMask].firstObject;
        NSURL* directory = [documents URLByAppendingPathComponent:@"Automation"
                                                        isDirectory:YES];
        [NSFileManager.defaultManager createDirectoryAtURL:directory
                                withIntermediateDirectories:YES
                                                 attributes:nil
                                                      error:nil];
        NSURL* target = [directory URLByAppendingPathComponent:
            [[safeRunID() stringByAppendingString:@"-xec-tier-benchmark"]
                stringByAppendingPathExtension:@"json"]];
        NSData* data = [NSData dataWithBytes:json.data()
                                      length:json.size()];
        if (data != nil && [data writeToURL:target options:NSDataWritingAtomic error:nil]) {
            NSLog(@"[MosaicXECTierBenchmark] report written: %@", target.path);
        } else {
            NSLog(@"[MosaicXECTierBenchmark] unable to write report");
        }
    });
}
