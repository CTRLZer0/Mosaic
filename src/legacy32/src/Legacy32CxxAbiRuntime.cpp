#include <Legacy32CxxAbiRuntime.h>

#include <AOT32MemoryArena.h>
#include <Dyld32PlatformImports.h>

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

namespace mosaic::legacy32 {
namespace {

enum class RttiKind : uint8_t { Class, SingleInheritance, VirtualMultipleInheritance };

struct RttiNode {
    uint32_t address = 0;
    uint32_t typeInfo = 0;
    size_t parent = std::numeric_limits<size_t>::max();
    bool publicEdge = true;
    bool publicFromTop = true;
};

core::Status invalid(std::string_view message) {
    return core::Status::error(core::StatusCode::InvalidArgument, message);
}

core::Status unsupported(std::string_view message) {
    return core::Status::error(core::StatusCode::Unsupported, message);
}

uint32_t decodeU32(const std::array<uint8_t, 4>& bytes) {
    return static_cast<uint32_t>(bytes[0]) |
           (static_cast<uint32_t>(bytes[1]) << 8U) |
           (static_cast<uint32_t>(bytes[2]) << 16U) |
           (static_cast<uint32_t>(bytes[3]) << 24U);
}

core::Status readU32(const AOT32MemoryArena& memory, uint32_t address, uint32_t& value) {
    std::array<uint8_t, 4> bytes{};
    auto status = memory.read(address, bytes);
    if (!status) return status;
    value = decodeU32(bytes);
    return core::Status::ok();
}

core::Status addSigned(uint32_t base, int32_t displacement, uint32_t& out) {
    const int64_t result = static_cast<int64_t>(base) + displacement;
    if (result < 0 || result > std::numeric_limits<uint32_t>::max())
        return invalid("Legacy32 RTTI address adjustment exceeds ARM32 range");
    out = static_cast<uint32_t>(result);
    return core::Status::ok();
}

std::string_view canonical(std::string_view symbol) {
    while (!symbol.empty() && symbol.front() == '_') symbol.remove_prefix(1U);
    return symbol;
}

} // namespace

core::Status Legacy32CxxAbiRuntime::guardAcquire(
    uint32_t guardAddress, uint32_t owner, GuardAcquireResult& result) {
    result = GuardAcquireResult::Initialized;
    if (guardAddress == 0U || (guardAddress & 0x3U) != 0U)
        return invalid("Legacy32 __cxa_guard_acquire received an invalid ARM guard address");

    std::array<uint8_t, 4> bytes{};
    auto status = memory_.read(guardAddress, bytes);
    if (!status)
        return status;

    constexpr uint8_t kPending = 1U << 1U;

    if (bytes[0] != 0U) {
        guardOwners_.erase(guardAddress);
        result = GuardAcquireResult::Initialized;
        return core::Status::ok();
    }

    if ((bytes[1] & kPending) != 0U) {
        const auto found = guardOwners_.find(guardAddress);
        if (found != guardOwners_.end() && found->second == owner) {
            return core::Status::error(
                core::StatusCode::IntegrityFailure,
                "Legacy32 __cxa_guard_acquire detected recursive static initialization");
        }
        result = GuardAcquireResult::Pending;
        return core::Status::ok();
    }

    bytes[1] = kPending;
    status = memory_.write(guardAddress, bytes);
    if (!status)
        return status;
    guardOwners_[guardAddress] = owner;
    result = GuardAcquireResult::Acquired;
    return core::Status::ok();
}

core::Status Legacy32CxxAbiRuntime::guardRelease(uint32_t guardAddress) {
    if (guardAddress == 0U || (guardAddress & 0x3U) != 0U)
        return invalid("Legacy32 __cxa_guard_release received an invalid ARM guard address");

    std::array<uint8_t, 4> bytes{};
    auto status = memory_.read(guardAddress, bytes);
    if (!status)
        return status;

    constexpr uint8_t kComplete = 1U << 0U;
    bytes[0] = kComplete;
    bytes[1] = kComplete;
    status = memory_.write(guardAddress, bytes);
    if (!status)
        return status;
    guardOwners_.erase(guardAddress);
    return core::Status::ok();
}

core::Status Legacy32CxxAbiRuntime::guardAbort(uint32_t guardAddress) {
    if (guardAddress == 0U || (guardAddress & 0x3U) != 0U)
        return invalid("Legacy32 __cxa_guard_abort received an invalid ARM guard address");

    std::array<uint8_t, 4> bytes{};
    auto status = memory_.read(guardAddress, bytes);
    if (!status)
        return status;
    bytes[1] = 0U;
    status = memory_.write(guardAddress, bytes);
    if (!status)
        return status;
    guardOwners_.erase(guardAddress);
    return core::Status::ok();
}

core::Status Legacy32CxxAbiRuntime::dynamicCast(Arm32State& state) {
    const uint32_t sourceObject = state.r[0];
    const uint32_t sourceType = state.r[1];
    const uint32_t destinationType = state.r[2];
    if (sourceObject == 0U) {
        state.r[0] = 0U;
        return core::Status::ok();
    }
    if (sourceType == 0U || destinationType == 0U)
        return invalid("Legacy32 __dynamic_cast received a null type_info");

    auto typeKind = [&](uint32_t typeInfo, RttiKind& kind) -> core::Status {
        uint32_t vptr = 0U;
        auto status = readU32(memory_, typeInfo, vptr);
        if (!status) return status;
        const Dyld32PlatformImport* imported = nullptr;
        if (vptr >= 8U) imported = imports_.find(vptr - 8U);
        if (imported == nullptr) imported = imports_.find(vptr);
        if (imported == nullptr) {
            char message[128]{};
            std::snprintf(message, sizeof(message),
                          "Legacy32 RTTI type_info vtable %08x is not a platform ABI identity", vptr);
            return unsupported(message);
        }
        const std::string_view symbol = canonical(imported->symbolName);
        if (symbol.find("__vmi_class_type_infoE") != std::string_view::npos) {
            kind = RttiKind::VirtualMultipleInheritance;
        } else if (symbol.find("__si_class_type_infoE") != std::string_view::npos) {
            kind = RttiKind::SingleInheritance;
        } else if (symbol.find("__class_type_infoE") != std::string_view::npos) {
            kind = RttiKind::Class;
        } else {
            return unsupported("Legacy32 RTTI uses an unsupported type_info implementation");
        }
        return core::Status::ok();
    };

    auto sameType = [&](uint32_t lhs, uint32_t rhs, bool& same) -> core::Status {
        same = lhs == rhs;
        if (same) return core::Status::ok();
        uint32_t lhsName = 0U, rhsName = 0U;
        auto status = readU32(memory_, lhs + 4U, lhsName);
        if (!status) return status;
        status = readU32(memory_, rhs + 4U, rhsName);
        if (!status) return status;
        std::string lhsText, rhsText;
        status = memory_.readCString(lhsName, 64U * 1024U, lhsText);
        if (!status) return status;
        status = memory_.readCString(rhsName, 64U * 1024U, rhsText);
        if (!status) return status;
        same = lhsText == rhsText;
        return core::Status::ok();
    };

    uint32_t sourceVtable = 0U;
    auto status = readU32(memory_, sourceObject, sourceVtable);
    if (!status) return status;
    if (sourceVtable < 8U)
        return invalid("Legacy32 __dynamic_cast source has an invalid vtable");
    uint32_t rawOffsetToTop = 0U, dynamicType = 0U;
    status = readU32(memory_, sourceVtable - 8U, rawOffsetToTop);
    if (!status) return status;
    status = readU32(memory_, sourceVtable - 4U, dynamicType);
    if (!status) return status;
    uint32_t completeObject = 0U;
    status = addSigned(sourceObject, static_cast<int32_t>(rawOffsetToTop), completeObject);
    if (!status) return status;

    constexpr size_t kMaximumRttiNodes = 4096U;
    constexpr size_t kMaximumRttiDepth = 256U;
    std::vector<RttiNode> nodes;
    nodes.reserve(64U);

    auto walk = [&](auto&& self, uint32_t typeInfo, uint32_t object,
                    size_t parent, bool publicEdge, bool publicFromTop,
                    size_t depth) -> core::Status {
        if (depth > kMaximumRttiDepth || nodes.size() >= kMaximumRttiNodes)
            return core::Status::error(core::StatusCode::ResourceExhausted,
                                       "Legacy32 RTTI hierarchy exceeds safety limits");
        const size_t current = nodes.size();
        nodes.push_back({object, typeInfo, parent, publicEdge, publicFromTop});

        RttiKind kind = RttiKind::Class;
        auto localStatus = typeKind(typeInfo, kind);
        if (!localStatus) return localStatus;
        if (kind == RttiKind::Class) return core::Status::ok();
        if (kind == RttiKind::SingleInheritance) {
            uint32_t baseType = 0U;
            localStatus = readU32(memory_, typeInfo + 8U, baseType);
            if (!localStatus) return localStatus;
            if (baseType == 0U) return invalid("Legacy32 single-inheritance RTTI has no base type");
            return self(self, baseType, object, current, true, publicFromTop, depth + 1U);
        }

        uint32_t baseCount = 0U;
        localStatus = readU32(memory_, typeInfo + 12U, baseCount);
        if (!localStatus) return localStatus;
        if (baseCount > 1024U)
            return core::Status::error(core::StatusCode::ResourceExhausted,
                                       "Legacy32 VMI RTTI base count exceeds safety limit");
        for (uint32_t index = 0U; index < baseCount; ++index) {
            const uint64_t entry64 = static_cast<uint64_t>(typeInfo) + 16U +
                                     static_cast<uint64_t>(index) * 8U;
            if (entry64 > std::numeric_limits<uint32_t>::max())
                return invalid("Legacy32 VMI RTTI entry address overflows");
            const uint32_t entry = static_cast<uint32_t>(entry64);
            uint32_t baseType = 0U, rawFlags = 0U;
            localStatus = readU32(memory_, entry, baseType);
            if (!localStatus) return localStatus;
            localStatus = readU32(memory_, entry + 4U, rawFlags);
            if (!localStatus) return localStatus;
            const bool isVirtual = (rawFlags & 0x1U) != 0U;
            const bool isPublic = (rawFlags & 0x2U) != 0U;
            const int32_t offset = static_cast<int32_t>(rawFlags) >> 8;
            int32_t displacement = offset;
            if (isVirtual) {
                uint32_t subVtable = 0U, rawVirtualOffset = 0U, slot = 0U;
                localStatus = readU32(memory_, object, subVtable);
                if (!localStatus) return localStatus;
                localStatus = addSigned(subVtable, offset, slot);
                if (!localStatus) return localStatus;
                localStatus = readU32(memory_, slot, rawVirtualOffset);
                if (!localStatus) return localStatus;
                displacement = static_cast<int32_t>(rawVirtualOffset);
            }
            uint32_t baseObject = 0U;
            localStatus = addSigned(object, displacement, baseObject);
            if (!localStatus) return localStatus;
            localStatus = self(self, baseType, baseObject, current, isPublic,
                               publicFromTop && isPublic, depth + 1U);
            if (!localStatus) return localStatus;
        }
        return core::Status::ok();
    };

    status = walk(walk, dynamicType, completeObject,
                  std::numeric_limits<size_t>::max(), true, true, 0U);
    if (!status) return status;

    std::vector<size_t> sourceNodes;
    std::vector<size_t> destinationNodes;
    for (size_t index = 0; index < nodes.size(); ++index) {
        bool isSource = false, isDestination = false;
        status = sameType(nodes[index].typeInfo, sourceType, isSource);
        if (!status) return status;
        status = sameType(nodes[index].typeInfo, destinationType, isDestination);
        if (!status) return status;
        if (isSource && nodes[index].address == sourceObject) sourceNodes.push_back(index);
        if (isDestination) destinationNodes.push_back(index);
    }
    if (sourceNodes.empty() || destinationNodes.empty()) {
        state.r[0] = 0U;
        return core::Status::ok();
    }

    auto publicBaseOf = [&](size_t baseIndex, size_t derivedIndex) {
        size_t cursor = baseIndex;
        while (cursor < nodes.size() && cursor != derivedIndex) {
            if (!nodes[cursor].publicEdge) return false;
            cursor = nodes[cursor].parent;
        }
        return cursor == derivedIndex;
    };

    std::unordered_set<uint32_t> successfulAddresses;
    for (const size_t destination : destinationNodes) {
        bool accepted = false;
        for (const size_t source : sourceNodes) {
            // Public down-cast: the actual source subobject is a public base of
            // this destination subobject. Cross-cast: both are publicly reachable
            // from the same most-derived object.
            if (publicBaseOf(source, destination) ||
                (nodes[source].publicFromTop && nodes[destination].publicFromTop)) {
                accepted = true;
                break;
            }
        }
        if (accepted) successfulAddresses.insert(nodes[destination].address);
    }

    state.r[0] = successfulAddresses.size() == 1U ? *successfulAddresses.begin() : 0U;
    if (const char* trace = std::getenv("MOSAIC_LEGACY32_TRACE");
        trace != nullptr && trace[0] != '\0' && trace[0] != '0') {
        std::fprintf(stderr,
                     "[legacy32-cxx] dynamic_cast src=%08x top=%08x dynamic=%08x nodes=%zu result=%08x\n",
                     sourceObject, completeObject, dynamicType, nodes.size(), state.r[0]);
    }
    return core::Status::ok();
}

} // namespace mosaic::legacy32
