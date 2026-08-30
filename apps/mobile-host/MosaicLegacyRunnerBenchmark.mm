/*
 * Mosaic — legacy NSExtension terminal-process benchmark.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Measures the existing generation-bound runner path with a bundled
 *         no-op Mach-O guest so AppExtensionProcess can be compared against the
 *         actual terminal execution path rather than against synthetic timing.
 */
#import <Foundation/Foundation.h>

#import "MosaicLaunch.h"

#include <algorithm>
#include <cstdlib>
#include <numeric>
#include <string>
#include <vector>

namespace {

NSString* LegacyProbeBundlePath(void) {
    NSURL* url = [[[NSBundle.mainBundle.bundleURL
        URLByAppendingPathComponent:@"Mosaic" isDirectory:YES]
        URLByAppendingPathComponent:@"Experiments" isDirectory:YES]
        URLByAppendingPathComponent:@"LegacyProcessProbe.app" isDirectory:YES];
    return url.path;
}

double percentile(const std::vector<double>& sorted, double value) {
    if (sorted.empty()) return 0.0;
    const size_t index = std::min(sorted.size() - 1,
        static_cast<size_t>(value * static_cast<double>(sorted.size() - 1)));
    return sorted[index];
}

}  // namespace

extern "C" char* MOSAICExperimentalLegacyRunnerBenchmark(int32_t requestedIterations) {
    const int iterations = std::max(1, std::min(static_cast<int>(requestedIterations), 16));
    NSString* bundlePath = LegacyProbeBundlePath();
    BOOL isDirectory = NO;
    if (![NSFileManager.defaultManager fileExistsAtPath:bundlePath isDirectory:&isDirectory] ||
        !isDirectory) {
        return strdup(
            "NSExtension runner benchmark unavailable: bundled LegacyProcessProbe.app is missing.\n");
    }

    std::vector<double> samples;
    samples.reserve(static_cast<size_t>(iterations));
    for (int index = 0; index < iterations; ++index) {
        const CFAbsoluteTime started = CFAbsoluteTimeGetCurrent();
        MOSAICGuestLaunchResult* result = MOSAICLaunchGuest(bundlePath, @[], nil, nil);
        const double milliseconds = (CFAbsoluteTimeGetCurrent() - started) * 1000.0;
        if (result == nil || !result.ran) {
            NSString* message = result.message ?: @"runner launch failed";
            std::string report = "NSExtension runner benchmark failed: ";
            report += message.UTF8String ?: "runner launch failed";
            report.push_back('\n');
            return strdup(report.c_str());
        }
        samples.push_back(milliseconds);
    }

    std::vector<double> sorted = samples;
    std::sort(sorted.begin(), sorted.end());
    const double average = std::accumulate(samples.begin(), samples.end(), 0.0) /
        static_cast<double>(samples.size());
    NSString* report = [NSString stringWithFormat:
        @"NSExtension runner benchmark\n"
         "backend: NSExtension + runner slot/generation\n"
         "iterations: %d\n"
         "first launch: %.3f ms\n"
         "avg: %.3f ms\n"
         "p50: %.3f ms\n"
         "p95: %.3f ms\n"
         "note: includes real Mosaic AOT staging, slot acquisition, extension launch and no-op guest teardown.\n",
        iterations,
        samples.front(),
        average,
        percentile(sorted, 0.50),
        percentile(sorted, 0.95)];
    return strdup(report.UTF8String ?: "NSExtension runner benchmark produced no report.\n");
}
