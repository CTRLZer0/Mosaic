/*
 * Mosaic — Android native constructor lifecycle contracts.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Dependency ordering, DT_INIT/DT_INIT_ARRAY, one-shot and failure-state tests.
 * Changelog:
 * - 2026-09-01: initial constructor lifecycle coverage.
 */
#include <mosaic/android/AndroidNativeInitializers.h>

#include <cassert>
#include <cstdint>
#include <cstring>
#include <span>
#include <vector>

namespace {

constexpr uint64_t kImageStart = 0x1000;
constexpr uint64_t kImageSize = 0x1000;

void write64(std::vector<uint8_t>& bytes, size_t offset, uint64_t value) {
    std::memcpy(bytes.data() + offset, &value, sizeof(value));
}

class RecordingGate final : public mosaic::android::AndroidNativeCallGate {
public:
    mosaic::core::Status callInt32(uint64_t,
                                   std::span<const uint64_t>,
                                   int32_t&) override {
        return mosaic::core::Status::error(mosaic::core::StatusCode::Unsupported,
                                           "int32 calls not used by constructor test");
    }

    mosaic::core::Status callVoid(uint64_t functionAddress,
                                  std::span<const uint64_t>) override {
        calls.push_back(functionAddress);
        if (failAddress != 0 && functionAddress == failAddress) {
            return mosaic::core::Status::error(mosaic::core::StatusCode::InternalError,
                                               "synthetic constructor failure");
        }
        return mosaic::core::Status::ok();
    }

    std::vector<uint64_t> calls;
    uint64_t failAddress = 0;
};

mosaic::android::AndroidNativeLoadedLibrary makeLibrary(
    size_t index,
    uint64_t loadBias) {
    using namespace mosaic::android;
    AndroidNativeLoadedLibrary library;
    library.planLibraryIndex = index;
    library.layout.imageStart = kImageStart;
    library.layout.imageEnd = kImageStart + kImageSize;
    library.layout.imageSize = kImageSize;
    library.imageBytes.resize(kImageSize, 0);
    library.loadBias = loadBias;
    library.relocated = true;
    return library;
}

mosaic::android::AndroidNativeLibraryPlan makePlan(
    const char* soname,
    uint64_t initAddress) {
    using namespace mosaic::android;
    AndroidNativeLibraryPlan plan;
    plan.soname = soname;
    plan.elf.loadSegments.push_back(AndroidElfLoadSegment{
        0, 0x300, kImageStart, 0x300, 0x1000, 0x5,
    });
    plan.elf.dynamic.hasInit = true;
    plan.elf.dynamic.initVirtualAddress = initAddress;
    return plan;
}

}  // namespace

int main() {
    using namespace mosaic::android;

    AndroidNativeLoadedNamespace loaded;
    loaded.plan.libraries.push_back(makePlan("libconsumer.so", 0x1100));
    loaded.plan.libraries.push_back(makePlan("libdependency.so", 0x1120));
    loaded.plan.loadGroups.push_back(AndroidNativeLoadGroup{{1}, false});
    loaded.plan.loadGroups.push_back(AndroidNativeLoadGroup{{0}, false});

    loaded.libraries.push_back(makeLibrary(0, 0x10000000));
    loaded.libraries.push_back(makeLibrary(1, 0x20000000));

    loaded.plan.libraries[0].elf.dynamic.hasInitArray = true;
    loaded.plan.libraries[0].elf.dynamic.initArrayVirtualAddress = 0x1400;
    loaded.plan.libraries[0].elf.dynamic.initArraySize = 3 * sizeof(uint64_t);
    const uint64_t arrayCall = loaded.libraries[0].loadBias + 0x1180;
    const size_t initArrayOffset = static_cast<size_t>(0x1400 - kImageStart);
    write64(loaded.libraries[0].imageBytes, initArrayOffset, arrayCall);
    write64(loaded.libraries[0].imageBytes, initArrayOffset + 8, 0);
    write64(loaded.libraries[0].imageBytes, initArrayOffset + 16, UINT64_MAX);

    RecordingGate gate;
    AndroidNativeInitializerReport report;
    assert(initializeAndroidNativeNamespace(loaded, gate, report));
    assert(report.librariesInitialized == 2);
    assert(report.initFunctionsCalled == 2);
    assert(report.initArrayFunctionsCalled == 1);
    assert(report.initArrayEntriesSkipped == 2);
    assert(gate.calls == std::vector<uint64_t>({
        loaded.libraries[1].loadBias + 0x1120,
        loaded.libraries[0].loadBias + 0x1100,
        arrayCall,
    }));

    // A second namespace initialization is idempotent.
    gate.calls.clear();
    assert(initializeAndroidNativeNamespace(loaded, gate, report));
    assert(report.alreadyInitialized == 2);
    assert(report.librariesInitialized == 0);
    assert(gate.calls.empty());

    // A failure after entering guest code is terminal, preventing duplicate side effects.
    AndroidNativeLoadedNamespace failed;
    failed.plan.libraries.push_back(makePlan("libfail.so", 0x1100));
    failed.plan.loadGroups.push_back(AndroidNativeLoadGroup{{0}, false});
    failed.libraries.push_back(makeLibrary(0, 0x30000000));
    failed.plan.libraries[0].elf.dynamic.hasInitArray = true;
    failed.plan.libraries[0].elf.dynamic.initArrayVirtualAddress = 0x1400;
    failed.plan.libraries[0].elf.dynamic.initArraySize = sizeof(uint64_t);
    const uint64_t failingArray = failed.libraries[0].loadBias + 0x1180;
    write64(failed.libraries[0].imageBytes, initArrayOffset, failingArray);

    RecordingGate failingGate;
    failingGate.failAddress = failingArray;
    const auto failedStatus = initializeAndroidNativeNamespace(failed, failingGate, report);
    assert(!failedStatus);
    assert(failed.libraries[0].initializationFailed);
    assert(!failed.libraries[0].initialized);
    assert(failingGate.calls.size() == 2);

    failingGate.failAddress = 0;
    failingGate.calls.clear();
    const auto retryStatus = initializeAndroidNativeNamespace(failed, failingGate, report);
    assert(!retryStatus);
    assert(retryStatus.code == mosaic::core::StatusCode::IntegrityFailure);
    assert(failingGate.calls.empty());

    // An array function outside executable PT_LOAD memory is rejected before call-gate entry.
    AndroidNativeLoadedNamespace invalid;
    invalid.plan.libraries.push_back(makePlan("libinvalid.so", 0x1100));
    invalid.plan.loadGroups.push_back(AndroidNativeLoadGroup{{0}, false});
    invalid.libraries.push_back(makeLibrary(0, 0x40000000));
    invalid.plan.libraries[0].elf.dynamic.hasInitArray = true;
    invalid.plan.libraries[0].elf.dynamic.initArrayVirtualAddress = 0x1400;
    invalid.plan.libraries[0].elf.dynamic.initArraySize = sizeof(uint64_t);
    write64(invalid.libraries[0].imageBytes, initArrayOffset,
            invalid.libraries[0].loadBias + 0x1800);

    RecordingGate invalidGate;
    const auto invalidStatus = initializeAndroidNativeNamespace(invalid, invalidGate, report);
    assert(!invalidStatus);
    assert(invalidStatus.code == mosaic::core::StatusCode::IntegrityFailure);
    // DT_INIT ran before the invalid array entry, so the library becomes terminally failed.
    assert(invalid.libraries[0].initializationFailed);
    assert(invalidGate.calls.size() == 1);
    return 0;
}
