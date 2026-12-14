// Mosaic — Darwin C-string facade for Win32 translated guests.
// SPDX-License-Identifier: AGPL-3.0-only
#include "Win32LibSystemStrings.h"

#if defined(_WIN32)

#include <algorithm>
#include <cctype>
#include <cstring>
#include <string>

#include <mosaic/exec/AArch64HostCallBridge.h>

#include "Win32GuestHeap.h"
#include "Win32ProviderBridge.h"
#include "Win32ProviderMemory.h"

namespace mosaic::runtime::detail {
namespace {

std::string_view bareSymbol(std::string_view symbol) {
    if (!symbol.empty() && symbol.front() == '_') symbol.remove_prefix(1);
    return symbol;
}

core::Status invalidMemory(std::string_view operation) {
    return core::Status::error(core::StatusCode::InvalidFormat,
                               std::string(operation) + " touches unmapped guest memory");
}
core::Status readBoundedString(
    const exec::AArch64GuestServiceCallFrame& frame,
    uint64_t address, size_t limit, std::string& out,
    bool& terminated, std::string_view label) {
    out.clear();
    terminated = false;
    out.reserve((std::min)(limit, size_t{256}));
    for (size_t index = 0; index < limit; ++index) {
        const auto* byte = readableGuestBytes(frame, address + index, 1);
        if (byte == nullptr) return invalidMemory(label);
        if (*byte == 0) {
            terminated = true;
            return core::Status::ok();
        }
        out.push_back(static_cast<char>(*byte));
    }
    return core::Status::ok();
}

core::Status copyString(const exec::AArch64GuestServiceCallFrame& frame,
                        uint64_t destinationAddress,
                        std::string_view value, size_t totalBytes,
                        std::string_view label) {
    auto* destination = writableGuestBytes(frame, destinationAddress, totalBytes);
    if (destination == nullptr) return invalidMemory(label);
    const size_t copied = (std::min)(value.size(), totalBytes);
    if (copied != 0) std::memcpy(destination, value.data(), copied);
    if (totalBytes > copied) std::memset(destination + copied, 0, totalBytes - copied);
    return core::Status::ok();
}
core::Status compareBounded(
    const exec::AArch64GuestServiceCallFrame& frame,
    uint64_t leftAddress, uint64_t rightAddress, size_t limit,
    int& result) {
    result = 0;
    for (size_t index = 0; index < limit; ++index) {
        const auto* left = readableGuestBytes(frame, leftAddress + index, 1);
        const auto* right = readableGuestBytes(frame, rightAddress + index, 1);
        if (left == nullptr || right == nullptr) return invalidMemory("strncmp");
        if (*left != *right) {
            result = *left < *right ? -1 : 1;
            return core::Status::ok();
        }
        if (*left == 0) return core::Status::ok();
    }
    return core::Status::ok();
}

uint64_t signedResult(int value) {
    return static_cast<uint64_t>(static_cast<int64_t>(value));
}

core::Status bindBasicCopy(std::string_view identity,
                           exec::AArch64HostCallBridge& bridge,
                           uint64_t& guestAddress) {
    const std::string symbol(bareSymbol(identity));
    return bindWin32ProviderCall("libSystem", identity, bridge, [symbol](auto& frame) {
        const uint64_t destination = frame.generalPurpose[0];
        std::string source;
        auto status = readGuestCString(frame, frame.generalPurpose[1], source, symbol + " source");
        if (!status) return status;
        status = copyString(frame, destination, source, source.size() + 1U, symbol);
        if (!status) return status;
        frame.generalPurpose[0] = destination;
        return core::Status::ok();
    }, guestAddress);
}
core::Status bindBoundedCopy(std::string_view identity,
                             exec::AArch64HostCallBridge& bridge,
                             uint64_t& guestAddress) {
    const std::string symbol(bareSymbol(identity));
    return bindWin32ProviderCall("libSystem", identity, bridge, [symbol](auto& frame) {
        const uint64_t destination = frame.generalPurpose[0];
        const size_t limit = static_cast<size_t>(frame.generalPurpose[2]);
        if (limit == 0) { frame.generalPurpose[0] = destination; return core::Status::ok(); }
        std::string source;
        bool terminated = false;
        auto status = readBoundedString(frame, frame.generalPurpose[1], limit,
                                        source, terminated, symbol + " source");
        if (!status) return status;
        status = copyString(frame, destination, source, limit, symbol);
        if (!status) return status;
        frame.generalPurpose[0] = destination;
        return core::Status::ok();
    }, guestAddress);
}

core::Status bindCompare(std::string_view identity,
                         exec::AArch64HostCallBridge& bridge,
                         uint64_t& guestAddress) {
    return bindWin32ProviderCall("libSystem", identity, bridge, [](auto& frame) {
        int result = 0;
        auto status = compareBounded(frame, frame.generalPurpose[0], frame.generalPurpose[1],
                                     static_cast<size_t>(frame.generalPurpose[2]), result);
        if (!status) return status;
        frame.generalPurpose[0] = signedResult(result);
        return core::Status::ok();
    }, guestAddress);
}
core::Status bindSearch(std::string_view identity,
                        exec::AArch64HostCallBridge& bridge,
                        uint64_t& guestAddress) {
    const std::string symbol(bareSymbol(identity));
    return bindWin32ProviderCall("libSystem", identity, bridge, [symbol](auto& frame) {
        const uint64_t base = frame.generalPurpose[0];
        std::string haystack;
        auto status = readGuestCString(frame, base, haystack, symbol + " string");
        if (!status) return status;
        if (symbol == "strchr" || symbol == "strrchr") {
            const char needle = static_cast<char>(frame.generalPurpose[1]);
            size_t offset = std::string::npos;
            if (needle == '\0') offset = haystack.size();
            else if (symbol == "strchr") offset = haystack.find(needle);
            else offset = haystack.rfind(needle);
            frame.generalPurpose[0] = offset == std::string::npos ? 0 : base + offset;
            return core::Status::ok();
        }
        std::string needle;
        status = readGuestCString(frame, frame.generalPurpose[1], needle, "strstr needle");
        if (!status) return status;
        const size_t offset = haystack.find(needle);
        frame.generalPurpose[0] = offset == std::string::npos ? 0 : base + offset;
        return core::Status::ok();
    }, guestAddress);
}
core::Status bindLength(std::string_view identity,
                        exec::AArch64HostCallBridge& bridge,
                        uint64_t& guestAddress) {
    return bindWin32ProviderCall("libSystem", identity, bridge, [](auto& frame) {
        const size_t limit = static_cast<size_t>(frame.generalPurpose[1]);
        std::string value;
        bool terminated = false;
        auto status = readBoundedString(frame, frame.generalPurpose[0], limit,
                                        value, terminated, "strnlen string");
        if (!status) return status;
        frame.generalPurpose[0] = value.size();
        return core::Status::ok();
    }, guestAddress);
}

core::Status bindDuplicate(std::string_view identity,
                           exec::AArch64HostCallBridge& bridge,
                           Win32GuestHeap& heap,
                           uint64_t& guestAddress) {
    const std::string symbol(bareSymbol(identity));
    return bindWin32ProviderCall("libSystem", identity, bridge, [&heap, symbol](auto& frame) {
        std::string source;
        if (symbol == "strndup") {
            bool terminated = false;
            auto status = readBoundedString(frame, frame.generalPurpose[0],
                                            static_cast<size_t>(frame.generalPurpose[1]),
                                            source, terminated, symbol + " source");
            if (!status) return status;
        } else {
            auto status = readGuestCString(frame, frame.generalPurpose[0],
                                           source, symbol + " source");
            if (!status) return status;
        }
        const uint64_t destination = heap.allocate(source.size() + 1U, 1);
        if (destination == 0) {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        auto status = copyString(frame, destination, source, source.size() + 1U, symbol);
        if (!status) return status;
        frame.generalPurpose[0] = destination;
        return core::Status::ok();
    }, guestAddress);
}

core::Status bindConcatenate(std::string_view identity,
                             exec::AArch64HostCallBridge& bridge,
                             uint64_t& guestAddress) {
    const std::string symbol(bareSymbol(identity));
    return bindWin32ProviderCall("libSystem", identity, bridge, [symbol](auto& frame) {
        const uint64_t destination = frame.generalPurpose[0];
        std::string current, suffix;
        auto status = readGuestCString(frame, destination, current, symbol + " destination");
        if (!status) return status;
        if (symbol == "strncat") {
            bool terminated = false;
            status = readBoundedString(frame, frame.generalPurpose[1],
                                       static_cast<size_t>(frame.generalPurpose[2]),
                                       suffix, terminated, symbol + " source");
        } else {
            status = readGuestCString(frame, frame.generalPurpose[1], suffix, symbol + " source");
        }
        if (!status) return status;
        std::string combined = current;
        combined += suffix;
        status = copyString(frame, destination, combined, combined.size() + 1U, symbol);
        if (!status) return status;
        frame.generalPurpose[0] = destination;
        return core::Status::ok();
    }, guestAddress);
}

}  // namespace

core::Status bindWin32LibSystemString(
    std::string_view symbolName,
    exec::AArch64HostCallBridge& bridge,
    Win32GuestHeap& heap,
    uint64_t& guestAddress,
    bool& handled) {
    handled = true;
    const auto symbol = bareSymbol(symbolName);
    if (symbol == "strcpy") return bindBasicCopy(symbolName, bridge, guestAddress);
    if (symbol == "strncpy") return bindBoundedCopy(symbolName, bridge, guestAddress);
    if (symbol == "strncmp") return bindCompare(symbolName, bridge, guestAddress);
    if (symbol == "strchr" || symbol == "strrchr" || symbol == "strstr")
        return bindSearch(symbolName, bridge, guestAddress);
    if (symbol == "strdup" || symbol == "strndup")
        return bindDuplicate(symbolName, bridge, heap, guestAddress);
    if (symbol == "strnlen") return bindLength(symbolName, bridge, guestAddress);
    if (symbol == "strlcpy") {
        return bindWin32ProviderCall("libSystem", symbolName, bridge, [](auto& frame) {
            const uint64_t destination = frame.generalPurpose[0];
            std::string source;
            auto status = readGuestCString(frame, frame.generalPurpose[1], source,
                                           "strlcpy source");
            if (!status) return status;
            const auto capacity = static_cast<size_t>(frame.generalPurpose[2]);
            if (capacity != 0) {
                // BSD strlcpy always terminates a non-empty buffer and never
                // writes more than capacity bytes, even when truncating.
                const size_t copied = (std::min)(source.size(), capacity - 1U);
                status = copyString(frame, destination,
                                    std::string_view(source).substr(0, copied),
                                    copied + 1U, "strlcpy");
                if (!status) return status;
            }
            frame.generalPurpose[0] = source.size();
            return core::Status::ok();
        }, guestAddress);
    }
    if (symbol == "strsep") {
        return bindWin32ProviderCall("libSystem", symbolName, bridge, [](auto& frame) {
            auto* slot = writableGuestBytes(frame, frame.generalPurpose[0],
                                            sizeof(uint64_t));
            if (slot == nullptr) return invalidMemory("strsep");
            uint64_t current = 0;
            std::memcpy(&current, slot, sizeof(current));
            if (current == 0) {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            std::string remaining;
            auto status = readGuestCString(frame, current, remaining, "strsep subject");
            if (!status) return status;
            std::string delimiters;
            status = readGuestCString(frame, frame.generalPurpose[1], delimiters,
                                      "strsep delimiters");
            if (!status) return status;
            const auto delimiter = remaining.find_first_of(delimiters);
            uint64_t next = 0;
            if (delimiter != std::string::npos) {
                // strsep replaces the first delimiter with NUL in place and
                // advances the caller's cursor past it.
                auto* terminator = writableGuestBytes(frame, current + delimiter, 1);
                if (terminator == nullptr) return invalidMemory("strsep");
                *terminator = 0;
                if (delimiter + 1 < remaining.size()) {
                    next = current + delimiter + 1;
                }
            }
            std::memcpy(slot, &next, sizeof(next));
            frame.generalPurpose[0] = current;
            return core::Status::ok();
        }, guestAddress);
    }
    if (symbol == "strcasestr") {
        return bindWin32ProviderCall("libSystem", symbolName, bridge, [](auto& frame) {
            const uint64_t haystackAddress = frame.generalPurpose[0];
            std::string haystack;
            auto status = readGuestCString(frame, haystackAddress, haystack,
                                           "strcasestr haystack");
            if (!status) return status;
            std::string needle;
            status = readGuestCString(frame, frame.generalPurpose[1], needle,
                                      "strcasestr needle");
            if (!status) return status;
            const auto fold = [](char value) {
                return static_cast<char>(
                    std::tolower(static_cast<unsigned char>(value)));
            };
            const auto found = std::search(
                haystack.begin(), haystack.end(), needle.begin(), needle.end(),
                [&](char left, char right) { return fold(left) == fold(right); });
            frame.generalPurpose[0] = found == haystack.end()
                ? 0
                : haystackAddress + static_cast<uint64_t>(found - haystack.begin());
            return core::Status::ok();
        }, guestAddress);
    }
    if (symbol == "strcat" || symbol == "strncat")
        return bindConcatenate(symbolName, bridge, guestAddress);
    handled = false;
    return core::Status::ok();
}

}  // namespace mosaic::runtime::detail

#endif
