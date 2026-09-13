/*
 * Mosaic — legacy iOS ARM32 runtime.
 *
 * Signature-catalog concept adapted from LiveContainer/LiveExec32
 * GenerateMethodSignatures (Apache-2.0), revision
 * 467edd814ba4a52f5785e6c10518b73be26b2259.
 */
#include <ObjC32ABICatalog.h>

#include <utility>

#include <ObjCTypeEncoding.h>

namespace mosaic::legacy32 {
namespace {

core::Status invalid(const char* message) {
    return core::Status::error(core::StatusCode::InvalidFormat, message);
}

}  // namespace

std::string ObjC32ABICatalog::key(std::string_view className,
                                  std::string_view selector,
                                  bool classMethod) {
    std::string result;
    result.reserve(className.size() + selector.size() + 3);
    result.push_back(classMethod ? 'C' : 'I');
    result.push_back('\x1f');
    result.append(className);
    result.push_back('\x1f');
    result.append(selector);
    return result;
}


std::string ObjC32ABICatalog::guestKey(uint32_t classAddress,
                                       std::string_view selector,
                                       bool classMethod) {
    std::string result;
    result.reserve(selector.size() + 16);
    result.push_back(classMethod ? 'C' : 'I');
    result.push_back('\x1f');
    result.append(std::to_string(classAddress));
    result.push_back('\x1f');
    result.append(selector);
    return result;
}

core::Status ObjC32ABICatalog::add(ObjC32MethodABI descriptor) {
    if (descriptor.className.empty() || descriptor.selector.empty() ||
        descriptor.guestEncoding.empty()) {
        return invalid("Objective-C ABI descriptor is incomplete");
    }

    ObjCMethodSignature parsed;
    auto status = ObjCTypeEncoding::parseMethod(descriptor.guestEncoding, parsed);
    if (!status) return status;

    if (descriptor.guestClassAddress != 0) {
        const auto classByName = guestClassesByName_.find(descriptor.className);
        if (classByName != guestClassesByName_.end() &&
            classByName->second != descriptor.guestClassAddress) {
            return core::Status::error(core::StatusCode::IntegrityFailure,
                                       "Objective-C ABI catalog maps one class name to multiple guest classes");
        }
        guestClassesByName_[descriptor.className] = descriptor.guestClassAddress;
        guestClassNamesByAddress_[descriptor.guestClassAddress] = descriptor.className;
        if (descriptor.guestIMP != 0) {
            guestEntries_[guestKey(descriptor.guestClassAddress, descriptor.selector,
                                   descriptor.classMethod)] = descriptor;
        }
    }

    const auto mapKey = key(descriptor.className, descriptor.selector, descriptor.classMethod);
    auto existing = entries_.find(mapKey);
    if (existing != entries_.end()) {
        if (existing->second.guestEncoding != descriptor.guestEncoding) {
            return core::Status::error(core::StatusCode::IntegrityFailure,
                                       "Objective-C ABI catalog contains conflicting signatures");
        }
        if (descriptor.guestClassAddress != 0) existing->second.guestClassAddress = descriptor.guestClassAddress;
        if (descriptor.guestSelectorAddress != 0) existing->second.guestSelectorAddress = descriptor.guestSelectorAddress;
        if (descriptor.guestIMP != 0) existing->second.guestIMP = descriptor.guestIMP;
        return core::Status::ok();
    }

    entries_.emplace(mapKey, std::move(descriptor));
    return core::Status::ok();
}

std::optional<ObjC32MethodABI> ObjC32ABICatalog::lookup(std::string_view className,
                                                        std::string_view selector,
                                                        bool classMethod) const {
    auto it = entries_.find(key(className, selector, classMethod));
    if (it == entries_.end()) return std::nullopt;
    return it->second;
}

std::optional<ObjC32MethodABI> ObjC32ABICatalog::lookupGuest(
    uint32_t classAddress, std::string_view selector, bool classMethod) const {
    const auto it = guestEntries_.find(guestKey(classAddress, selector, classMethod));
    if (it == guestEntries_.end()) return std::nullopt;
    return it->second;
}

std::optional<uint32_t> ObjC32ABICatalog::guestClassAddress(
    std::string_view className) const {
    const auto it = guestClassesByName_.find(std::string(className));
    if (it == guestClassesByName_.end()) return std::nullopt;
    return it->second;
}

std::optional<std::string> ObjC32ABICatalog::guestClassName(
    uint32_t classAddress) const {
    const auto it = guestClassNamesByAddress_.find(classAddress);
    if (it == guestClassNamesByAddress_.end()) return std::nullopt;
    return it->second;
}

bool ObjC32ABICatalog::isGuestClass(uint32_t classAddress) const {
    return guestClassNamesByAddress_.contains(classAddress);
}

core::Status ObjC32ABICatalog::loadText(std::string_view text) {
    size_t cursor = 0;
    while (cursor < text.size()) {
        const size_t lineEnd = text.find('\n', cursor);
        const size_t end = lineEnd == std::string_view::npos ? text.size() : lineEnd;
        std::string_view line = text.substr(cursor, end - cursor);
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        cursor = lineEnd == std::string_view::npos ? text.size() : lineEnd + 1;

        if (line.empty() || line.front() == '#') continue;

        const size_t first = line.find('\t');
        const size_t second = first == std::string_view::npos ? first : line.find('\t', first + 1);
        const size_t third = second == std::string_view::npos ? second : line.find('\t', second + 1);
        if (first == std::string_view::npos || second == std::string_view::npos ||
            third == std::string_view::npos || first != 1) {
            return invalid("Objective-C ABI catalog line is malformed");
        }

        const char methodKind = line.front();
        if (methodKind != 'I' && methodKind != 'C') {
            return invalid("Objective-C ABI catalog method kind is invalid");
        }

        ObjC32MethodABI descriptor;
        descriptor.classMethod = methodKind == 'C';
        descriptor.className.assign(line.substr(first + 1, second - first - 1));
        descriptor.selector.assign(line.substr(second + 1, third - second - 1));
        descriptor.guestEncoding.assign(line.substr(third + 1));
        auto status = add(std::move(descriptor));
        if (!status) return status;
    }
    return core::Status::ok();
}

}  // namespace mosaic::legacy32
