/*
 * Mosaic — opt-in on-device MosaicXEC benchmark.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: measures XEC's compiled CPU dispatch on the same physical device
 * and a deterministic XIR workload. This is a diagnostic benchmark, not a
 * product execution fallback.
 */
#import "MosaicXECDeviceBenchmark.h"

#import <Foundation/Foundation.h>

#include <mach/mach_time.h>
#include <sys/sysctl.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <span>
#include <string>
#include <vector>

#include <mosaic/exec/XECExecutor.h>

namespace {

using namespace mosaic::exec;

constexpr std::array<size_t, 4> kBatchSizes = {1, 8, 32, 64};
constexpr size_t kDefaultSamples = 40;
constexpr size_t kDefaultWarmups = 8;
constexpr size_t kMaximumSamples = 200;
constexpr size_t kMaximumWarmups = 40;

struct Distribution {
    double p50 = 0.0;
    double p95 = 0.0;
    double p99 = 0.0;
};

struct Measurement {
    Distribution latency;
    uint64_t checksum = 0;
    uint64_t steps = 0;
    bool valid = true;
    std::string diagnostic;
};

uint64_t monotonicNanoseconds() {
    static mach_timebase_info_data_t timebase = [] {
        mach_timebase_info_data_t value{};
        mach_timebase_info(&value);
        return value;
    }();
    const uint64_t ticks = mach_absolute_time();
    return ticks * timebase.numer / timebase.denom;
}

size_t environmentCount(const char* name, size_t fallback, size_t maximum) {
    const char* value = getenv(name);
    if (value == nullptr || value[0] == '\0') return fallback;
    char* end = nullptr;
    const unsigned long long parsed = strtoull(value, &end, 10);
    if (end == value || *end != '\0' || parsed == 0) return fallback;
    return std::min(static_cast<size_t>(parsed), maximum);
}

XIRInstruction instruction(XIROpcode opcode,
                           uint32_t destination = 0,
                           uint32_t source0 = 0,
                           uint32_t source1 = 0,
                           uint64_t immediate = 0) {
    return {static_cast<uint32_t>(opcode), destination, source0, source1, immediate};
}

std::vector<XIRInstruction> makeWorkload() {
    std::vector<XIRInstruction> program;
    program.reserve(256);
    for (uint32_t round = 0; round < 32; ++round) {
        program.push_back(instruction(XIROpcode::MoveImmediate, 0, 0, 0,
                                      0x12340000ULL + round));
        program.push_back(instruction(XIROpcode::MoveImmediate, 1, 0, 0,
                                      0x01010000ULL + round));
        program.push_back(instruction(XIROpcode::Add, 2, 0, 1));
        program.push_back(instruction(XIROpcode::BitXor, 3, 2, 1));
        program.push_back(instruction(XIROpcode::ShiftLeft, 4, 3, 1));
        program.push_back(instruction(XIROpcode::BitOr, 5, 4, 2));
        program.push_back(instruction(XIROpcode::Subtract, 6, 5, 1));
        program.push_back(instruction(XIROpcode::BitAnd, 7, 6, 0));
    }
    return program;
}

uint64_t registerChecksum(const XECMachineState& state) {
    uint64_t result = state.programCounter ^ (state.steps << 1U) ^ state.predicate;
    for (uint64_t value : state.registers) {
        result = (result * 0x9e3779b185ebca87ULL) ^ value;
    }
    return result;
}

Distribution summarize(std::vector<uint64_t> samples) {
    if (samples.empty()) return {};
    std::sort(samples.begin(), samples.end());
    const auto percentile = [&samples](double fraction) {
        const double position = fraction * static_cast<double>(samples.size() - 1);
        const size_t lower = static_cast<size_t>(position);
        const size_t upper = std::min(lower + 1, samples.size() - 1);
        const double remainder = position - static_cast<double>(lower);
        return static_cast<double>(samples[lower]) * (1.0 - remainder) +
               static_cast<double>(samples[upper]) * remainder;
    };
    return {percentile(0.50), percentile(0.95), percentile(0.99)};
}

template <typename Runner>
Measurement measure(size_t batch,
                    size_t warmups,
                    size_t samples,
                    Runner&& runner) {
    std::vector<uint64_t> timings;
    timings.reserve(samples);
    Measurement result;
    for (size_t i = 0; i < warmups + samples; ++i) {
        const uint64_t start = monotonicNanoseconds();
        uint64_t checksum = 0;
        uint64_t steps = 0;
        std::string diagnostic;
        const bool valid = runner(batch, checksum, steps, diagnostic);
        const uint64_t elapsed = monotonicNanoseconds() - start;
        if (!valid) {
            result.valid = false;
            result.diagnostic = diagnostic;
            return result;
        }
        if (i >= warmups) {
            timings.push_back(elapsed);
            result.checksum = (result.checksum * 0x9e3779b185ebca87ULL) ^ checksum;
            result.steps = steps;
        }
    }
    result.latency = summarize(std::move(timings));
    return result;
}

NSString* machineIdentifier() {
    size_t size = 0;
    if (sysctlbyname("hw.machine", nullptr, &size, nullptr, 0) != 0 || size == 0) {
        return @"unknown";
    }
    std::vector<char> buffer(size, '\0');
    if (sysctlbyname("hw.machine", buffer.data(), &size, nullptr, 0) != 0) return @"unknown";
    return [NSString stringWithUTF8String:buffer.data()] ?: @"unknown";
}

NSString* safeRunID() {
    NSString* raw = [NSString stringWithUTF8String:getenv("MOSAIC_AUTOTEST_RUN_ID") ?: ""];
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

NSString* timestamp() {
    NSDateFormatter* formatter = [[NSDateFormatter alloc] init];
    formatter.locale = [[NSLocale alloc] initWithLocaleIdentifier:@"en_US_POSIX"];
    formatter.timeZone = [NSTimeZone timeZoneForSecondsFromGMT:0];
    formatter.dateFormat = @"yyyy-MM-dd'T'HH:mm:ss.SSSXXXXX";
    return [formatter stringFromDate:NSDate.date] ?: @"unknown";
}

NSDictionary* distributionDictionary(const Distribution& distribution) {
    return @{
        @"p50Ns" : @(distribution.p50),
        @"p95Ns" : @(distribution.p95),
        @"p99Ns" : @(distribution.p99),
    };
}

NSDictionary* measurementDictionary(const Measurement& measurement) {
    NSMutableDictionary* result = [@{
        @"valid" : @(measurement.valid),
        @"latency" : distributionDictionary(measurement.latency),
        @"checksum" : @(measurement.checksum),
        @"stepsPerBatch" : @(measurement.steps),
    } mutableCopy];
    if (!measurement.diagnostic.empty()) {
        result[@"diagnostic"] = [NSString stringWithUTF8String:measurement.diagnostic.c_str()] ?: @"unknown";
    }
    return result;
}

}  // namespace

void MOSAICRunXECDeviceBenchmark(void) {
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
        const size_t samples = environmentCount("MOSAIC_XEC_BENCHMARK_SAMPLES",
                                                kDefaultSamples, kMaximumSamples);
        const size_t warmups = environmentCount("MOSAIC_XEC_BENCHMARK_WARMUPS",
                                                kDefaultWarmups, kMaximumWarmups);
        const auto workload = makeWorkload();
        XECCompiledProgram compiled;
        std::string diagnostic;
        if (!XECCompiler::compile(workload, compiled, diagnostic)) {
            NSLog(@"[MosaicXECBenchmark] compile failed: %s", diagnostic.c_str());
            return;
        }

        XECCPUExecutor executor;
        const auto xecRunner = [&](size_t batch, uint64_t& checksum, uint64_t& steps,
                                   std::string& error) {
            std::vector<XECMachineState> states(batch);
            std::array<std::byte, 1> memory{};
            for (auto& state : states) {
                state = {};
                const XECExecutionResult result = executor.execute(
                    compiled, memory, state, compiled.instructions.size());
                if (result.status != XECStatus::BudgetExhausted) {
                    error = result.diagnostic.empty() ? "XEC did not exhaust its instruction budget"
                                                      : result.diagnostic;
                    return false;
                }
                checksum = (checksum * 0x9e3779b185ebca87ULL) ^ registerChecksum(state);
                steps += state.steps;
            }
            return true;
        };
        NSMutableArray* rows = [NSMutableArray arrayWithCapacity:kBatchSizes.size()];
        BOOL valid = YES;
        for (const size_t batch : kBatchSizes) {
            const Measurement xec = measure(batch, warmups, samples, xecRunner);
            const BOOL rowValid = xec.valid;
            valid = valid && rowValid;
            [rows addObject:@{
                @"batch" : @(batch),
                @"xecCpu" : measurementDictionary(xec),
                @"valid" : @(rowValid),
            }];
        }

        NSString* sourceRevision = [NSString stringWithUTF8String:
            getenv("MOSAIC_AUTOTEST_XEC_SOURCE_REVISION") ?: "unknown"];
        NSDictionary* report = @{
            @"schema" : @1,
            @"timestamp" : timestamp(),
            @"device" : machineIdentifier(),
            @"osVersion" : NSProcessInfo.processInfo.operatingSystemVersionString,
            @"xecSourceRevision" : sourceRevision ?: @"unknown",
            @"samples" : @(samples),
            @"warmups" : @(warmups),
            @"instructionCount" : @(workload.size()),
            @"compiledInstructionCount" : @(compiled.instructions.size()),
            @"superinstructionCount" : @(compiled.superinstructionCount),
            @"resultsValid" : @(valid),
            @"batches" : rows,
        };

        NSURL* documents = [NSFileManager.defaultManager
            URLsForDirectory:NSDocumentDirectory inDomains:NSUserDomainMask].firstObject;
        NSURL* directory = [documents URLByAppendingPathComponent:@"Automation" isDirectory:YES];
        [NSFileManager.defaultManager createDirectoryAtURL:directory
                                withIntermediateDirectories:YES
                                                 attributes:nil
                                                      error:nil];
        NSURL* target = [directory URLByAppendingPathComponent:
            [[safeRunID() stringByAppendingString:@"-xec-benchmark"] stringByAppendingPathExtension:@"json"]];
        NSData* data = [NSJSONSerialization dataWithJSONObject:report
                                                         options:NSJSONWritingPrettyPrinted
                                                           error:nil];
        if (data != nil && [data writeToURL:target options:NSDataWritingAtomic error:nil]) {
            NSLog(@"[MosaicXECBenchmark] report written: %@", target.path);
        } else {
            NSLog(@"[MosaicXECBenchmark] unable to write report");
        }
    });
}
