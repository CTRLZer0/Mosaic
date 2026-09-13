/*
 * Mosaic — legacy iOS ARM32 runtime.
 *
 * Catalog design adapted from LiveContainer/LiveExec32's
 * Generator/GenerateMethodSignatures, revision
 * 467edd814ba4a52f5785e6c10518b73be26b2259, licensed under Apache-2.0.
 * Mosaic stores signatures as data and never generates shim frameworks.
 *
 * Mosaic modifications Copyright (C) 2026 Mosaic contributors.
 */
#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>

#include <mosaic/core/Status.h>

namespace mosaic::legacy32 {

struct ObjC32MethodABI {
    std::string className;
    std::string selector;
    std::string guestEncoding;
    bool classMethod = false;
    uint32_t guestClassAddress = 0;
    uint32_t guestSelectorAddress = 0;
    uint32_t guestIMP = 0;
};

class ObjC32ABICatalog {
public:
    core::Status add(ObjC32MethodABI descriptor);
    std::optional<ObjC32MethodABI> lookup(std::string_view className,
                                          std::string_view selector,
                                          bool classMethod) const;
    std::optional<ObjC32MethodABI> lookupGuest(uint32_t classAddress,
                                               std::string_view selector,
                                               bool classMethod) const;
    std::optional<uint32_t> guestClassAddress(std::string_view className) const;
    std::optional<std::string> guestClassName(uint32_t classAddress) const;
    bool isGuestClass(uint32_t classAddress) const;

    /// Loads the compact Mosaic text format:
    ///   I<TAB>Class<TAB>selector:<TAB>encoding
    ///   C<TAB>Class<TAB>selector:<TAB>encoding
    /// Lines beginning with '#' are comments.
    core::Status loadText(std::string_view text);

    size_t size() const { return entries_.size(); }

private:
    static std::string key(std::string_view className, std::string_view selector,
                           bool classMethod);
    static std::string guestKey(uint32_t classAddress, std::string_view selector,
                                bool classMethod);

    std::unordered_map<std::string, ObjC32MethodABI> entries_;
    std::unordered_map<std::string, ObjC32MethodABI> guestEntries_;
    std::unordered_map<std::string, uint32_t> guestClassesByName_;
    std::unordered_map<uint32_t, std::string> guestClassNamesByAddress_;
};

}  // namespace mosaic::legacy32
