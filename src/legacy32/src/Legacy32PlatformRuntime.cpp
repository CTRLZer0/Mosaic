#include <mosaic/legacy32/Legacy32PlatformRuntime.h>

#include <mosaic/legacy32/AppleARM32CallLayout.h>
#include <mosaic/legacy32/ObjC32MetadataScanner.h>
#include <mosaic/legacy32/ObjCTypeEncoding.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <deque>
#include <limits>
#include <string>
#include <utility>
#include <vector>

namespace mosaic::legacy32 {
namespace {

constexpr size_t kMaximumCString = 1024U * 1024U;
constexpr uint32_t kProxyEndExclusive = 0xff000000U;

core::Status invalid(std::string_view message) {
    return core::Status::error(core::StatusCode::InvalidArgument, message);
}
core::Status unsupported(std::string_view message) {
    return core::Status::error(core::StatusCode::Unsupported, message);
}

std::string_view canonicalSymbol(std::string_view symbol) {
    while (!symbol.empty() && symbol.front() == '_') symbol.remove_prefix(1);
    return symbol;
}

uint64_t decodeUnsigned(std::span<const uint8_t> bytes) {
    uint64_t value = 0;
    const size_t count = std::min<size_t>(bytes.size(), sizeof(value));
    for (size_t index = 0; index < count; ++index)
        value |= static_cast<uint64_t>(bytes[index]) << (index * 8U);
    return value;
}

int64_t decodeSigned(std::span<const uint8_t> bytes) {
    if (bytes.empty()) return 0;
    uint64_t value = decodeUnsigned(bytes);
    const size_t bits = std::min<size_t>(bytes.size(), sizeof(value)) * 8U;
    if (bits < 64U && (value & (uint64_t{1} << (bits - 1U))) != 0)
        value |= (~uint64_t{0}) << bits;
    return static_cast<int64_t>(value);
}

void encodeUnsigned(uint64_t value, std::span<uint8_t> bytes) {
    for (size_t index = 0; index < bytes.size(); ++index)
        bytes[index] = static_cast<uint8_t>(value >> (index * 8U));
}

std::string aggregateName(std::string_view encoding) {
    if (encoding.size() < 3 || encoding.front() != '{') return {};
    const size_t equals = encoding.find('=');
    if (equals == std::string_view::npos || equals <= 1) return {};
    return std::string(encoding.substr(1, equals - 1));
}

size_t floatingAggregateElements(std::string_view name) {
    if (name == "CGPoint" || name == "CGSize" || name == "UIOffset") return 2;
    if (name == "CGRect" || name == "UIEdgeInsets" || name == "NSDirectionalEdgeInsets") return 4;
    if (name == "CGAffineTransform") return 6;
    return 0;
}

core::Status synthesizeGuestType(const ObjC32HostType& host, BridgeType& guest) {
    guest = {};
    guest.kind = host.kind;
    guest.encoding = host.encoding;
    switch (host.kind) {
        case BridgeValueKind::Void:
            guest.guestSize = 0; guest.guestAlignment = 1; return core::Status::ok();
        case BridgeValueKind::Object:
        case BridgeValueKind::Class:
        case BridgeValueKind::Selector:
        case BridgeValueKind::CString:
        case BridgeValueKind::Pointer:
            guest.guestSize = 4; guest.guestAlignment = 4; return core::Status::ok();
        case BridgeValueKind::Bool:
            guest.guestSize = 1; guest.guestAlignment = 1; return core::Status::ok();
        case BridgeValueKind::Float:
            guest.guestSize = 4; guest.guestAlignment = 4; return core::Status::ok();
        case BridgeValueKind::Double:
            guest.guestSize = 8; guest.guestAlignment = 4; return core::Status::ok();
        case BridgeValueKind::SignedInteger:
        case BridgeValueKind::UnsignedInteger: {
            const char code = host.encoding.empty() ? '\0' : host.encoding.front();
            if (code == 'c' || code == 'C') guest.guestSize = 1;
            else if (code == 's' || code == 'S') guest.guestSize = 2;
            else if (code == 'q' || code == 'Q') guest.guestSize = 8;
            else guest.guestSize = 4;
            guest.guestAlignment = std::min<size_t>(guest.guestSize, 4U);
            return core::Status::ok();
        }
        case BridgeValueKind::Aggregate: {
            const std::string name = aggregateName(host.encoding);
            const size_t count = floatingAggregateElements(name);
            if (count != 0) {
                guest.guestSize = count * sizeof(float);
                guest.guestAlignment = 4;
                if (name == "CGPoint") guest.encoding = "{CGPoint=ff}";
                else if (name == "CGSize") guest.encoding = "{CGSize=ff}";
                else if (name == "UIOffset") guest.encoding = "{UIOffset=ff}";
                else if (name == "CGRect") guest.encoding = "{CGRect={CGPoint=ff}{CGSize=ff}}";
                else if (name == "UIEdgeInsets") guest.encoding = "{UIEdgeInsets=ffff}";
                else if (name == "NSDirectionalEdgeInsets") guest.encoding = "{NSDirectionalEdgeInsets=ffff}";
                else guest.encoding = "{CGAffineTransform=ffffff}";
                return core::Status::ok();
            }
            if (name == "_NSRange" || name == "NSRange") {
                guest.guestSize = 8;
                guest.guestAlignment = 4;
                guest.encoding = "{_NSRange=II}";
                return core::Status::ok();
            }
            if (host.size <= 16 && host.alignment <= 4) {
                guest.guestSize = host.size;
                guest.guestAlignment = std::max<size_t>(1, host.alignment);
                return core::Status::ok();
            }
            return unsupported("Legacy32 cannot infer ARM32 layout for this host aggregate");
        }
        case BridgeValueKind::Unknown:
            break;
    }
    return unsupported("Legacy32 cannot infer ARM32 layout for host Objective-C type");
}

core::Status synthesizeGuestSignature(const ObjC32HostMethod& host,
                                      ObjCMethodSignature& guest) {
    guest = {};
    auto status = synthesizeGuestType(host.returnType, guest.returnType);
    if (!status) return status;
    guest.arguments.reserve(host.arguments.size());
    for (const auto& argument : host.arguments) {
        BridgeType type;
        status = synthesizeGuestType(argument, type);
        if (!status) return status;
        guest.arguments.push_back(std::move(type));
    }
    return core::Status::ok();
}

core::Status readArgument(const ARM32ArgumentLayout& layout, const Arm32State& state,
                          const AOT32MemoryArena& memory, std::vector<uint8_t>& bytes) {
    bytes.assign(layout.type.guestSize, 0);
    for (const auto& word : layout.words) {
        if (word.valueOffset >= bytes.size()) continue;
        const size_t count = std::min<size_t>(word.bytes, bytes.size() - word.valueOffset);
        if (word.kind == ARM32WordLocationKind::CoreRegister) {
            const uint32_t value = state.registerValue(word.indexOrOffset);
            for (size_t index = 0; index < count; ++index)
                bytes[word.valueOffset + index] = static_cast<uint8_t>(value >> (index * 8U));
        } else {
            const uint64_t address64 = static_cast<uint64_t>(state.sp) + word.indexOrOffset;
            if (address64 > std::numeric_limits<uint32_t>::max())
                return invalid("ARM32 argument stack address overflows");
            std::array<uint8_t, 4> stackWord{};
            auto status = memory.read(static_cast<uint32_t>(address64), stackWord);
            if (!status) return status;
            std::copy_n(stackWord.begin(), count, bytes.begin() + word.valueOffset);
        }
    }
    return core::Status::ok();
}

core::Status convertAggregateGuestToHost(const BridgeType& guest,
                                         const ObjC32HostType& host,
                                         std::span<const uint8_t> source,
                                         std::vector<uint8_t>& destination) {
    destination.assign(host.size, 0);
    if (source.size() == host.size) {
        std::copy(source.begin(), source.end(), destination.begin());
        return core::Status::ok();
    }
    const std::string name = aggregateName(host.encoding);
    const size_t count = floatingAggregateElements(name);
    if (count != 0 && source.size() == count * sizeof(float) &&
        host.size == count * sizeof(double)) {
        for (size_t index = 0; index < count; ++index) {
            float input = 0;
            std::memcpy(&input, source.data() + index * sizeof(float), sizeof(input));
            const double output = static_cast<double>(input);
            std::memcpy(destination.data() + index * sizeof(double), &output, sizeof(output));
        }
        return core::Status::ok();
    }
    if ((name == "_NSRange" || name == "NSRange") && source.size() == 8 && host.size == 16) {
        const uint64_t first = decodeUnsigned(source.subspan(0, 4));
        const uint64_t second = decodeUnsigned(source.subspan(4, 4));
        std::memcpy(destination.data(), &first, 8);
        std::memcpy(destination.data() + 8, &second, 8);
        return core::Status::ok();
    }
    (void)guest;
    return unsupported("Legacy32 aggregate argument requires an unsupported ABI conversion");
}

core::Status convertAggregateHostToGuest(const BridgeType& guest,
                                         const ObjC32HostType& host,
                                         std::span<const uint8_t> source,
                                         std::vector<uint8_t>& destination) {
    destination.assign(guest.guestSize, 0);
    if (source.size() == guest.guestSize) {
        std::copy(source.begin(), source.end(), destination.begin());
        return core::Status::ok();
    }
    const std::string name = aggregateName(host.encoding);
    const size_t count = floatingAggregateElements(name);
    if (count != 0 && source.size() == count * sizeof(double) &&
        guest.guestSize == count * sizeof(float)) {
        for (size_t index = 0; index < count; ++index) {
            double input = 0;
            std::memcpy(&input, source.data() + index * sizeof(double), sizeof(input));
            const float output = static_cast<float>(input);
            std::memcpy(destination.data() + index * sizeof(float), &output, sizeof(output));
        }
        return core::Status::ok();
    }
    if ((name == "_NSRange" || name == "NSRange") && source.size() == 16 && guest.guestSize == 8) {
        uint64_t first = 0, second = 0;
        std::memcpy(&first, source.data(), 8);
        std::memcpy(&second, source.data() + 8, 8);
        encodeUnsigned(first, std::span<uint8_t>(destination).subspan(0, 4));
        encodeUnsigned(second, std::span<uint8_t>(destination).subspan(4, 4));
        return core::Status::ok();
    }
    return unsupported("Legacy32 aggregate return requires an unsupported ABI conversion");
}

}  // namespace

core::Status buildLegacy32ObjCCatalog(const GuestAddressSpace& memory,
                                      const Dyld32LoadedImageSet& images,
                                      ObjC32ABICatalog& catalog) {
    catalog = {};
    if (images.images.size() != images.layouts.size()) {
        return core::Status::error(core::StatusCode::IntegrityFailure,
                                   "Legacy32 image/layout counts disagree while building Objective-C ABI catalog");
    }
    for (size_t index = 0; index < images.images.size(); ++index) {
        std::vector<ObjC32MethodMetadata> methods;
        auto status = ObjC32MetadataScanner::collectMethods(
            memory, images.images[index].image, images.layouts[index].slide, methods);
        if (!status) return status;
        for (const auto& method : methods) {
            ObjC32MethodABI descriptor;
            descriptor.className = method.className;
            descriptor.selector = method.selector;
            descriptor.guestEncoding = method.typeEncoding;
            descriptor.classMethod = method.classMethod;
            status = catalog.add(std::move(descriptor));
            if (!status) return status;
        }
    }
    return core::Status::ok();
}

Legacy32PlatformRuntime::Legacy32PlatformRuntime(
    const Dyld32PlatformImportRegistry& imports, AOT32MemoryArena& memory,
    std::unique_ptr<ObjC32HostRuntime> objcRuntime, ObjC32ABICatalog objcCatalog)
    : imports_(imports), memory_(memory), objcRuntime_(std::move(objcRuntime)),
      objcCatalog_(std::move(objcCatalog)), heap_(memory) {}

bool Legacy32PlatformRuntime::ownsTarget(uint32_t guestAddress) const {
    return imports_.owns(guestAddress);
}

core::Status Legacy32PlatformRuntime::invoke(uint32_t guestAddress, Arm32State& state) {
    const auto* entry = imports_.find(guestAddress);
    if (entry == nullptr) return unsupported("Legacy32 external target is not a registered platform import");
    const std::string_view symbol = canonicalSymbol(entry->symbolName);
    if (symbol.starts_with("objc_") || symbol.starts_with("sel_") ||
        symbol == "class_getName") {
        return invokeObjectiveC(symbol, state);
    }
    return invokeLibSystem(symbol, state);
}

core::Status Legacy32PlatformRuntime::proxyForHost(uintptr_t hostValue,
                                                   ObjC32ProxyKind kind,
                                                   uint32_t& guestValue) {
    guestValue = 0;
    if (hostValue == 0) return core::Status::ok();
    if (const auto existing = proxies_.byHost(hostValue, kind); existing.has_value()) {
        guestValue = existing->guest;
        return core::Status::ok();
    }
    if (nextProxy_ >= kProxyEndExclusive) {
        return core::Status::error(core::StatusCode::ResourceExhausted,
                                   "Legacy32 Objective-C proxy token range is exhausted");
    }
    guestValue = nextProxy_;
    nextProxy_ += 4U;
    return proxies_.bind(guestValue, hostValue, kind);
}

core::Status Legacy32PlatformRuntime::resolveReceiver(uint32_t guestValue,
                                                      uintptr_t& hostValue,
                                                      ObjC32ProxyKind& kind) {
    hostValue = 0;
    kind = ObjC32ProxyKind::Object;
    if (guestValue == 0) return core::Status::ok();
    if (const auto proxy = proxies_.byGuest(guestValue); proxy.has_value()) {
        hostValue = proxy->host;
        kind = proxy->kind;
        return core::Status::ok();
    }
    if (const auto* imported = imports_.find(guestValue); imported != nullptr && objcRuntime_) {
        constexpr std::string_view classPrefix = "_OBJC_CLASS_$_";
        constexpr std::string_view metaPrefix = "_OBJC_METACLASS_$_";
        if (imported->symbolName.starts_with(classPrefix)) {
            hostValue = objcRuntime_->resolveClass(imported->symbolName.substr(classPrefix.size()));
            kind = ObjC32ProxyKind::Class;
        } else if (imported->symbolName.starts_with(metaPrefix)) {
            hostValue = objcRuntime_->resolveMetaClass(imported->symbolName.substr(metaPrefix.size()));
            kind = ObjC32ProxyKind::Class;
        }
        if (hostValue != 0) return core::Status::ok();
    }
    if (memory_.validate(guestValue, sizeof(uint32_t), MemoryAccess::Read)) {
        return unsupported("Legacy32 guest-owned Objective-C receiver requires AOT guest-method re-entry");
    }
    return invalid("Legacy32 Objective-C receiver is neither a proxy nor a registered class import");
}

core::Status Legacy32PlatformRuntime::resolveSelectorName(uint32_t guestValue,
                                                          std::string& name) {
    name.clear();
    if (guestValue == 0) return invalid("Legacy32 Objective-C selector is null");
    if (const auto proxy = proxies_.byGuest(guestValue); proxy.has_value()) {
        if (proxy->kind != ObjC32ProxyKind::Selector || !objcRuntime_)
            return invalid("Legacy32 selector proxy has the wrong kind");
        return objcRuntime_->selectorName(proxy->host, name);
    }
    auto status = memory_.readCString(guestValue, 16U * 1024U, name);
    if (status) return status;
    std::array<uint8_t, 4> pointerBytes{};
    status = memory_.read(guestValue, pointerBytes);
    if (!status) return invalid("Legacy32 selector is not readable guest metadata");
    const uint32_t pointer = static_cast<uint32_t>(decodeUnsigned(pointerBytes));
    return memory_.readCString(pointer, 16U * 1024U, name);
}

core::Status Legacy32PlatformRuntime::invokeObjectiveC(std::string_view symbol,
                                                       Arm32State& state) {
    if (!objcRuntime_) return unsupported("Legacy32 has no Objective-C host runtime adapter");
    if (symbol == "objc_getClass" || symbol == "objc_lookUpClass" || symbol == "objc_getMetaClass") {
        std::string className;
        auto status = memory_.readCString(state.r[0], 16U * 1024U, className);
        if (!status) return status;
        const uintptr_t host = symbol == "objc_getMetaClass"
            ? objcRuntime_->resolveMetaClass(className)
            : objcRuntime_->resolveClass(className);
        if (host == 0) {
            state.r[0] = 0;
            return core::Status::ok();
        }
        return proxyForHost(host, ObjC32ProxyKind::Class, state.r[0]);
    }
    if (symbol == "sel_registerName" || symbol == "sel_getUid") {
        std::string selector;
        auto status = memory_.readCString(state.r[0], 16U * 1024U, selector);
        if (!status) return status;
        const uintptr_t host = objcRuntime_->resolveSelector(selector);
        return proxyForHost(host, ObjC32ProxyKind::Selector, state.r[0]);
    }
    if (symbol == "objc_msgSend") return invokeMessageSend(false, state);
    if (symbol == "objc_msgSend_stret") return invokeMessageSend(true, state);
    if (symbol == "objc_retain" || symbol == "objc_autorelease" ||
        symbol == "objc_retainAutoreleasedReturnValue" ||
        symbol == "objc_claimAutoreleasedReturnValue" ||
        symbol == "objc_unsafeClaimAutoreleasedReturnValue") {
        return core::Status::ok();
    }
    if (symbol == "objc_release" || symbol == "objc_autoreleasePoolPop") {
        return core::Status::ok();
    }
    if (symbol == "objc_autoreleasePoolPush") {
        state.r[0] = 0;
        return core::Status::ok();
    }
    if (symbol == "objc_storeStrong") {
        const uint32_t destination = state.r[0];
        const uint32_t value = state.r[1];
        std::array<uint8_t, 4> bytes{};
        encodeUnsigned(value, bytes);
        return memory_.write(destination, bytes);
    }
    return unsupported(std::string("Legacy32 Objective-C platform import is not implemented: ") +
                       std::string(symbol));
}

core::Status Legacy32PlatformRuntime::invokeMessageSend(bool structureReturn,
                                                        Arm32State& state) {
    const uint32_t receiverValue = structureReturn ? state.r[1] : state.r[0];
    const uint32_t selectorValue = structureReturn ? state.r[2] : state.r[1];
    if (receiverValue == 0) {
        state.r[0] = 0;
        state.r[1] = 0;
        return core::Status::ok();
    }

    uintptr_t hostReceiver = 0;
    ObjC32ProxyKind receiverKind = ObjC32ProxyKind::Object;
    auto status = resolveReceiver(receiverValue, hostReceiver, receiverKind);
    if (!status) return status;
    std::string selectorName;
    status = resolveSelectorName(selectorValue, selectorName);
    if (!status) return status;
    const bool classMethod = receiverKind == ObjC32ProxyKind::Class;
    std::string className;
    status = objcRuntime_->className(hostReceiver, classMethod, className);
    if (!status) return status;

    ObjC32HostMethod hostMethod;
    status = objcRuntime_->describeMethod(hostReceiver, selectorName, classMethod, hostMethod);
    if (!status) return status;

    ObjCMethodSignature guestSignature;
    if (const auto descriptor = objcCatalog_.lookup(className, selectorName, classMethod);
        descriptor.has_value()) {
        status = ObjCTypeEncoding::parseMethod(descriptor->guestEncoding, guestSignature);
    } else {
        status = synthesizeGuestSignature(hostMethod, guestSignature);
    }
    if (!status) return status;

    AppleARM32CallLayout layout;
    status = AppleARM32CallPlanner::plan(guestSignature, layout);
    if (!status) return status;
    if (layout.hiddenStructReturnPointer != structureReturn) {
        return core::Status::error(core::StatusCode::IntegrityFailure,
                                   "Legacy32 objc_msgSend variant disagrees with guest return ABI");
    }
    if (guestSignature.arguments.size() != hostMethod.arguments.size()) {
        return core::Status::error(core::StatusCode::IntegrityFailure,
                                   "Legacy32 guest/host Objective-C argument counts disagree");
    }

    std::vector<ObjC32HostArgument> hostArguments;
    hostArguments.reserve(guestSignature.arguments.size() - 2U);
    std::deque<std::string> stableStrings;
    for (size_t index = 2; index < layout.arguments.size(); ++index) {
        std::vector<uint8_t> guestBytes;
        status = readArgument(layout.arguments[index], state, memory_, guestBytes);
        if (!status) return status;
        const BridgeType& guestType = guestSignature.arguments[index];
        const ObjC32HostType& hostType = hostMethod.arguments[index];
        ObjC32HostArgument argument;
        argument.type = hostType;
        argument.bytes.assign(hostType.size, 0);

        if (guestType.kind == BridgeValueKind::Object || guestType.kind == BridgeValueKind::Class ||
            guestType.kind == BridgeValueKind::Selector) {
            const uint32_t guestReference = static_cast<uint32_t>(decodeUnsigned(guestBytes));
            uintptr_t hostReference = 0;
            if (guestType.kind == BridgeValueKind::Selector) {
                std::string selector;
                status = resolveSelectorName(guestReference, selector);
                if (!status) return status;
                hostReference = objcRuntime_->resolveSelector(selector);
            } else {
                ObjC32ProxyKind kind = ObjC32ProxyKind::Object;
                status = resolveReceiver(guestReference, hostReference, kind);
                if (!status) return status;
            }
            encodeUnsigned(hostReference, argument.bytes);
        } else if (guestType.kind == BridgeValueKind::SignedInteger) {
            encodeUnsigned(static_cast<uint64_t>(decodeSigned(guestBytes)), argument.bytes);
        } else if (guestType.kind == BridgeValueKind::UnsignedInteger ||
                   guestType.kind == BridgeValueKind::Bool) {
            encodeUnsigned(decodeUnsigned(guestBytes), argument.bytes);
        } else if (guestType.kind == BridgeValueKind::Float && hostType.kind == BridgeValueKind::Float) {
            std::copy_n(guestBytes.begin(), std::min(guestBytes.size(), argument.bytes.size()),
                        argument.bytes.begin());
        } else if (guestType.kind == BridgeValueKind::Double && hostType.kind == BridgeValueKind::Double) {
            std::copy_n(guestBytes.begin(), std::min(guestBytes.size(), argument.bytes.size()),
                        argument.bytes.begin());
        } else if (guestType.kind == BridgeValueKind::CString) {
            const uint32_t pointer = static_cast<uint32_t>(decodeUnsigned(guestBytes));
            if (pointer != 0) {
                stableStrings.emplace_back();
                status = memory_.readCString(pointer, kMaximumCString, stableStrings.back());
                if (!status) return status;
                encodeUnsigned(reinterpret_cast<uintptr_t>(stableStrings.back().c_str()), argument.bytes);
            }
        } else if (guestType.kind == BridgeValueKind::Pointer) {
            const uint32_t pointer = static_cast<uint32_t>(decodeUnsigned(guestBytes));
            if (pointer != 0) {
                status = memory_.validate(pointer, 1, MemoryAccess::Read);
                if (!status) return status;
                encodeUnsigned(reinterpret_cast<uintptr_t>(memory_.base() + pointer), argument.bytes);
            }
        } else if (guestType.kind == BridgeValueKind::Aggregate) {
            status = convertAggregateGuestToHost(guestType, hostType, guestBytes, argument.bytes);
            if (!status) return status;
        } else {
            return unsupported("Legacy32 Objective-C argument kind is not bridgeable");
        }
        hostArguments.push_back(std::move(argument));
    }

    ObjC32HostResult hostResult;
    status = objcRuntime_->invoke(hostReceiver, hostMethod, hostArguments, hostResult);
    if (!status) return status;
    const BridgeType& guestReturn = guestSignature.returnType;
    if (guestReturn.kind == BridgeValueKind::Void) return core::Status::ok();

    std::vector<uint8_t> guestResult;
    if (guestReturn.kind == BridgeValueKind::Object || guestReturn.kind == BridgeValueKind::Class ||
        guestReturn.kind == BridgeValueKind::Selector) {
        const uintptr_t hostValue = static_cast<uintptr_t>(decodeUnsigned(hostResult.bytes));
        uint32_t proxy = 0;
        const ObjC32ProxyKind proxyKind = guestReturn.kind == BridgeValueKind::Class
            ? ObjC32ProxyKind::Class
            : guestReturn.kind == BridgeValueKind::Selector ? ObjC32ProxyKind::Selector
                                                             : ObjC32ProxyKind::Object;
        status = proxyForHost(hostValue, proxyKind, proxy);
        if (!status) return status;
        guestResult.resize(4);
        encodeUnsigned(proxy, guestResult);
    } else if (guestReturn.kind == BridgeValueKind::SignedInteger ||
               guestReturn.kind == BridgeValueKind::UnsignedInteger ||
               guestReturn.kind == BridgeValueKind::Bool) {
        guestResult.resize(guestReturn.guestSize);
        encodeUnsigned(decodeUnsigned(hostResult.bytes), guestResult);
    } else if (guestReturn.kind == BridgeValueKind::Float ||
               guestReturn.kind == BridgeValueKind::Double) {
        guestResult.assign(hostResult.bytes.begin(), hostResult.bytes.end());
        guestResult.resize(guestReturn.guestSize);
    } else if (guestReturn.kind == BridgeValueKind::Aggregate) {
        status = convertAggregateHostToGuest(guestReturn, hostMethod.returnType,
                                             hostResult.bytes, guestResult);
        if (!status) return status;
    } else {
        return unsupported("Legacy32 Objective-C return kind is not bridgeable");
    }

    if (layout.returnConvention == ARM32ReturnConvention::Indirect) {
        const uint32_t destination = state.r[0];
        return memory_.write(destination, guestResult);
    }
    state.r[0] = static_cast<uint32_t>(decodeUnsigned(
        std::span<const uint8_t>(guestResult).first(std::min<size_t>(4, guestResult.size()))));
    if (layout.returnConvention == ARM32ReturnConvention::R0R1 && guestResult.size() > 4) {
        state.r[1] = static_cast<uint32_t>(decodeUnsigned(
            std::span<const uint8_t>(guestResult).subspan(4, std::min<size_t>(4, guestResult.size() - 4))));
    }
    return core::Status::ok();
}

core::Status Legacy32PlatformRuntime::invokeLibSystem(std::string_view symbol,
                                                      Arm32State& state) {
    if (symbol == "malloc") {
        uint32_t address = 0;
        auto status = heap_.allocate(state.r[0], address);
        state.r[0] = status ? address : 0;
        return status;
    }
    if (symbol == "calloc") {
        uint32_t address = 0;
        auto status = heap_.allocateZeroed(state.r[0], state.r[1], address);
        state.r[0] = status ? address : 0;
        return status;
    }
    if (symbol == "realloc") {
        uint32_t address = 0;
        auto status = heap_.reallocate(state.r[0], state.r[1], address);
        state.r[0] = status ? address : 0;
        return status;
    }
    if (symbol == "free") return heap_.deallocate(state.r[0]);

    if (symbol == "memcpy" || symbol == "memmove") {
        const uint32_t destination = state.r[0], source = state.r[1], size = state.r[2];
        auto status = memory_.validate(destination, size, MemoryAccess::Write);
        if (!status) return status;
        status = memory_.validate(source, size, MemoryAccess::Read);
        if (!status) return status;
        std::memmove(memory_.base() + destination, memory_.base() + source, size);
        state.r[0] = destination;
        return core::Status::ok();
    }
    if (symbol == "memset" || symbol == "bzero") {
        const uint32_t destination = state.r[0];
        const int value = symbol == "bzero" ? 0 : static_cast<int>(state.r[1] & 0xffU);
        const uint32_t size = symbol == "bzero" ? state.r[1] : state.r[2];
        auto status = memory_.validate(destination, size, MemoryAccess::Write);
        if (!status) return status;
        std::memset(memory_.base() + destination, value, size);
        state.r[0] = destination;
        return core::Status::ok();
    }
    if (symbol == "memcmp") {
        const uint32_t lhs = state.r[0], rhs = state.r[1], size = state.r[2];
        auto status = memory_.validate(lhs, size, MemoryAccess::Read);
        if (!status) return status;
        status = memory_.validate(rhs, size, MemoryAccess::Read);
        if (!status) return status;
        state.r[0] = static_cast<uint32_t>(std::memcmp(memory_.base() + lhs,
                                                       memory_.base() + rhs, size));
        return core::Status::ok();
    }
    if (symbol == "strlen") {
        std::string value;
        auto status = memory_.readCString(state.r[0], kMaximumCString, value);
        if (!status) return status;
        state.r[0] = static_cast<uint32_t>(value.size());
        return core::Status::ok();
    }
    if (symbol == "strcmp" || symbol == "strncmp") {
        std::string lhs, rhs;
        auto status = memory_.readCString(state.r[0], kMaximumCString, lhs);
        if (!status) return status;
        status = memory_.readCString(state.r[1], kMaximumCString, rhs);
        if (!status) return status;
        const size_t count = symbol == "strncmp" ? state.r[2]
                                                   : std::max(lhs.size(), rhs.size()) + 1U;
        state.r[0] = static_cast<uint32_t>(std::strncmp(lhs.c_str(), rhs.c_str(), count));
        return core::Status::ok();
    }
    if (symbol == "strdup") {
        std::string value;
        auto status = memory_.readCString(state.r[0], kMaximumCString, value);
        if (!status) return status;
        uint32_t destination = 0;
        status = heap_.allocate(value.size() + 1U, destination);
        if (!status) { state.r[0] = 0; return status; }
        std::memcpy(memory_.base() + destination, value.c_str(), value.size() + 1U);
        state.r[0] = destination;
        return core::Status::ok();
    }
    return unsupported(std::string("Legacy32 platform import is not implemented: ") +
                       std::string(symbol));
}

}  // namespace mosaic::legacy32
