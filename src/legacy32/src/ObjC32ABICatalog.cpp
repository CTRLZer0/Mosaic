/*
 * Mosaic — legacy iOS ARM32 runtime.
 *
 * Signature-catalog concept adapted from LiveContainer/LiveExec32
 * GenerateMethodSignatures (Apache-2.0), revision
 * 467edd814ba4a52f5785e6c10518b73be26b2259.
 */
#include <ObjC32ABICatalog.h>

#include <utility>
#include <vector>

#include <mosaic/objc/ObjCABICatalogCodec.h>

#include <ObjCTypeEncoding.h>

namespace mosaic::legacy32 {
namespace {

core::Status invalid(const char* message) {
    return core::Status::error(core::StatusCode::InvalidFormat, message);
}

bool imageLocalRuntimeClass(std::string_view className) {
    // clang's legacy ARC support emits a private __ARCLite__ class into each
    // Mach-O image. It is intentionally image-local despite sharing a name, so
    // dispatch must key it by guest class address instead of global class name.
    return className == "__ARCLite__";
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
        const bool imageLocal = imageLocalRuntimeClass(descriptor.className);
        if (!imageLocal) {
            const auto classByName = guestClassesByName_.find(descriptor.className);
            if (classByName != guestClassesByName_.end() &&
                classByName->second != descriptor.guestClassAddress) {
                return core::Status::error(
                    core::StatusCode::IntegrityFailure,
                    "Objective-C ABI catalog maps class '" + descriptor.className +
                        "' to multiple guest classes (existing=" +
                        std::to_string(classByName->second) + ", new=" +
                        std::to_string(descriptor.guestClassAddress) + ")");
            }
            guestClassesByName_[descriptor.className] = descriptor.guestClassAddress;
        }
        guestClassNamesByAddress_[descriptor.guestClassAddress] = descriptor.className;
        if (descriptor.guestIMP != 0) {
            guestEntries_[guestKey(descriptor.guestClassAddress, descriptor.selector,
                                   descriptor.classMethod)] = descriptor;
        }
        if (imageLocal)
            return core::Status::ok();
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
    std::vector<mosaic::objc::ObjCABIMethodRecord> records;
    mosaic::objc::ObjCABICatalogParseOptions options;
    options.allowLegacyHeaderless = true;
    auto status = mosaic::objc::ObjCABICatalogCodec::parse(text, records, options);
    if (!status)
        return status;

    ObjC32ABICatalog updated = *this;
    for (auto& record : records) {
        ObjC32MethodABI descriptor;
        descriptor.classMethod = record.classMethod;
        descriptor.className = std::move(record.className);
        descriptor.selector = std::move(record.selector);
        descriptor.guestEncoding = std::move(record.encoding);
        status = updated.add(std::move(descriptor));
        if (!status) return status;
    }

    *this = std::move(updated);
    return core::Status::ok();
}

}  // namespace mosaic::legacy32
