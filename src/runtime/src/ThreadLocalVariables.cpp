#include "ThreadLocalVariables.h"

#if defined(__aarch64__)
#include <pthread.h>
#endif

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <memory>
#include <vector>

namespace mosaic::runtime::detail {

namespace {

constexpr uint32_t kSectionTypeMask = 0xff;
constexpr uint32_t kThreadLocalRegular = 0x11;
constexpr uint32_t kThreadLocalZeroFill = 0x12;
constexpr uint32_t kThreadLocalVariables = 0x13;

#if defined(__aarch64__)
struct ThreadLocalKey {
    pthread_key_t value{};
    bool initialized = false;

    ~ThreadLocalKey() {
        if (initialized) {
            pthread_key_delete(value);
        }
    }
};
#endif

struct ThreadLocalThunkV2 {
    uint64_t function = 0;
    uint32_t key = 0;
    uint32_t offset = 0;
    int32_t initialContentDelta = 0;
    uint32_t initialContentSize = 0;
};

static_assert(sizeof(ThreadLocalThunkV2) == 3 * sizeof(uint64_t));

} // namespace

core::Status prepareThreadLocalVariables(loader::MappedImage& image,
                                         std::vector<std::shared_ptr<void>>& retainedRuntimeObjects,
                                         bool& prepared) {
    prepared = false;
    std::vector<const loader::SectionInfo*> templateSections;
    std::vector<const loader::SectionInfo*> thunkSections;
    bool allZeroFill = true;
    for (const auto& segment : image.info().segments) {
        for (const auto& section : segment.sections) {
            const uint32_t sectionType = section.flags & kSectionTypeMask;
            if (sectionType == kThreadLocalRegular || sectionType == kThreadLocalZeroFill) {
                templateSections.push_back(&section);
                allZeroFill = allZeroFill && sectionType == kThreadLocalZeroFill;
            } else if (sectionType == kThreadLocalVariables) {
                thunkSections.push_back(&section);
            }
        }
    }
    if (thunkSections.empty()) {
        return core::Status::ok();
    }
#if !defined(__aarch64__) && !defined(_WIN32)
    return core::Status::error(core::StatusCode::Unsupported,
                               "thread-local guest descriptors require a TLV runtime");
#else
    if (templateSections.empty()) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "thread-local descriptors have no storage template");
    }

    const auto byAddress = [](const auto* left, const auto* right) {
        return left->virtualAddress < right->virtualAddress;
    };
    std::sort(templateSections.begin(), templateSections.end(), byAddress);
    std::sort(thunkSections.begin(), thunkSections.end(), byAddress);

    const uint64_t templateAddress = templateSections.front()->virtualAddress;
    uint64_t templateEnd = templateAddress;
    for (const auto* section : templateSections) {
        if (section->virtualAddress < templateEnd ||
            section->size > std::numeric_limits<uint64_t>::max() - section->virtualAddress) {
            return core::Status::error(core::StatusCode::InvalidFormat,
                                       "thread-local template sections overlap or overflow");
        }
        templateEnd = section->virtualAddress + section->size;
    }
    const uint64_t templateSize = templateEnd - templateAddress;
    if (templateSize > std::numeric_limits<uint32_t>::max() ||
        !image.offsetForVMAddress(templateAddress, templateSize).has_value()) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "thread-local storage template is outside guest memory");
    }
    const auto templateRuntime = image.runtimeAddressForVMAddress(templateAddress);
    if (!templateRuntime.has_value()) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "thread-local storage template has no runtime address");
    }

    struct PendingThunk {
        size_t imageOffset = 0;
        uint64_t runtimeAddress = 0;
        uint64_t bootstrapAddress = 0;
        uint64_t variableOffset = 0;
    };
    std::vector<PendingThunk> pending;
    for (const auto* section : thunkSections) {
        if (section->size % sizeof(ThreadLocalThunkV2) != 0) {
            return core::Status::error(core::StatusCode::InvalidFormat,
                                       "thread-local descriptor section has a partial entry");
        }
        const auto sectionOffset = image.offsetForVMAddress(section->virtualAddress, section->size);
        const auto sectionRuntime = image.runtimeAddressForVMAddress(section->virtualAddress);
        if (!sectionOffset.has_value() || !sectionRuntime.has_value()) {
            return core::Status::error(core::StatusCode::InvalidFormat,
                                       "thread-local descriptors are outside guest memory");
        }
        for (uint64_t index = 0; index < section->size / sizeof(ThreadLocalThunkV2); ++index) {
            const size_t descriptorOffset =
                *sectionOffset + static_cast<size_t>(index * sizeof(ThreadLocalThunkV2));
            uint64_t bootstrapAddress = 0;
            uint64_t variableOffset = 0;
            const auto bytes = image.bytes();
            std::memcpy(&bootstrapAddress, bytes.data() + descriptorOffset,
                        sizeof(bootstrapAddress));
            std::memcpy(&variableOffset, bytes.data() + descriptorOffset + 2 * sizeof(uint64_t),
                        sizeof(variableOffset));
            if (bootstrapAddress == 0 ||
                bootstrapAddress > std::numeric_limits<uint64_t>::max() - 8) {
                return core::Status::error(core::StatusCode::InvalidFormat,
                                           "thread-local bootstrap function is invalid");
            }
            if (variableOffset > templateSize) {
                return core::Status::error(core::StatusCode::InvalidFormat,
                                           "thread-local variable points outside its template");
            }
            pending.push_back({descriptorOffset,
                               *sectionRuntime + index * sizeof(ThreadLocalThunkV2),
                               bootstrapAddress, variableOffset});
        }
    }

#if defined(__aarch64__)
    auto key = std::make_shared<ThreadLocalKey>();
    if (pthread_key_create(&key->value, &std::free) != 0) {
        return core::Status::error(core::StatusCode::InternalError,
                                   "could not allocate a thread-local storage key");
    }
    key->initialized = true;
    if (static_cast<uint64_t>(key->value) > std::numeric_limits<uint32_t>::max()) {
        return core::Status::error(core::StatusCode::Unsupported,
                                   "thread-local storage key exceeds the dyld ABI");
    }
    const uint32_t keyValue = static_cast<uint32_t>(key->value);
#else
    static std::atomic<uint32_t> nextKey{1};
    const uint32_t keyValue = nextKey.fetch_add(1, std::memory_order_relaxed);
    if (keyValue == 0) return core::Status::error(core::StatusCode::ResourceExhausted,
                                                  "translated TLV key space is exhausted");
#endif

    auto mutableBytes = image.mutableBytesForRelocation();
    for (const auto& descriptor : pending) {
        const uint64_t deltaBase =
            descriptor.runtimeAddress + offsetof(ThreadLocalThunkV2, initialContentDelta);
        const auto delta = static_cast<int64_t>(*templateRuntime) - static_cast<int64_t>(deltaBase);
        if (!allZeroFill && (delta < std::numeric_limits<int32_t>::min() ||
                             delta > std::numeric_limits<int32_t>::max())) {
            return core::Status::error(core::StatusCode::Unsupported,
                                       "thread-local template is too far from its descriptor");
        }
        ThreadLocalThunkV2 thunk;
#if defined(_WIN32)
        // The translated provider implements the bootstrap/resolver directly.
        thunk.function = descriptor.bootstrapAddress;
#else
        // Apple keeps _tlv_get_addr eight bytes after _tlv_bootstrap on ARM64.
        thunk.function = descriptor.bootstrapAddress + 8;
#endif
        thunk.key = keyValue;
        thunk.offset = static_cast<uint32_t>(descriptor.variableOffset);
        thunk.initialContentDelta = allZeroFill ? 0 : static_cast<int32_t>(delta);
        thunk.initialContentSize = static_cast<uint32_t>(templateSize);
        std::memcpy(mutableBytes.data() + descriptor.imageOffset, &thunk, sizeof(thunk));
    }
#if defined(__aarch64__)
    retainedRuntimeObjects.push_back(std::move(key));
#else
    (void)retainedRuntimeObjects;
#endif
    prepared = true;
    return core::Status::ok();
#endif
}

} // namespace mosaic::runtime::detail
