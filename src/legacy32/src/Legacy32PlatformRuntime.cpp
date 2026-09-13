#include <Legacy32PlatformRuntime.h>

#include <AppleARM32CallLayout.h>
#include <Darwin32Syscall.h>
#include <ObjC32MetadataScanner.h>
#include <ObjCTypeEncoding.h>

#include <mosaic/core/Log.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <limits>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace mosaic::legacy32 {
namespace {

constexpr size_t kMaximumCString = 1024U * 1024U;
constexpr uint32_t kProxyEndExclusive = 0xff000000U;
// Reserved between the dependency-placement ceiling (0xf0000000) and the
// deterministic platform-import range (0xf1000000+). Never mapped as guest RAM.
constexpr uint32_t kUIKitLifecycleContinuation = 0xf0fff000U;
constexpr uint8_t kUILifecycleIdle = 0U;
constexpr uint8_t kUILifecycleDidFinish = 1U;
constexpr uint8_t kUILifecycleDidBecomeActive = 2U;
constexpr uint8_t kUILifecycleRunning = 3U;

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

bool tryGuestClassNameFromMetadata(const AOT32MemoryArena& memory,
                                       uint32_t classAddress,
                                       std::string& className) {
    className.clear();
    constexpr uint32_t kClassDataBitsOffset = 4U * sizeof(uint32_t);
    constexpr uint32_t kClassRONameOffset = 4U * sizeof(uint32_t);
    constexpr uint32_t kClassDataPointerMask = ~uint32_t{0x3U};

    if (!memory.validate(classAddress, 5U * sizeof(uint32_t), MemoryAccess::Read)) return false;
    std::array<uint8_t, 4> word{};
    if (!memory.read(classAddress + kClassDataBitsOffset, word)) return false;
    const uint32_t dataBits = static_cast<uint32_t>(decodeUnsigned(word));
    const uint32_t classRO = dataBits & kClassDataPointerMask;
    if (classRO == 0 || !memory.validate(classRO, 7U * sizeof(uint32_t), MemoryAccess::Read)) return false;

    if (!memory.read(classRO + kClassRONameOffset, word)) return false;
    const uint32_t nameAddress = static_cast<uint32_t>(decodeUnsigned(word));
    if (nameAddress == 0 || !memory.readCString(nameAddress, 16U * 1024U, className)) {
        className.clear();
        return false;
    }
    return !className.empty();
}

core::Status readGuestU32(const AOT32MemoryArena& memory, uint32_t address,
                          uint32_t& value) {
    std::array<uint8_t, 4> bytes{};
    auto status = memory.read(address, bytes);
    if (!status) return status;
    value = static_cast<uint32_t>(decodeUnsigned(bytes));
    return core::Status::ok();
}

core::Status writeGuestU32(AOT32MemoryArena& memory, uint32_t address, uint32_t value) {
    std::array<uint8_t, 4> bytes{};
    encodeUnsigned(value, bytes);
    return memory.write(address, bytes);
}

core::Status guestClassInstanceSize(const AOT32MemoryArena& memory,
                                    uint32_t classAddress, uint32_t& size) {
    constexpr uint32_t kClassDataBitsOffset = 4U * sizeof(uint32_t);
    constexpr uint32_t kClassROInstanceSizeOffset = 2U * sizeof(uint32_t);
    constexpr uint32_t kClassDataPointerMask = ~uint32_t{0x3U};
    uint32_t dataBits = 0;
    auto status = readGuestU32(memory, classAddress + kClassDataBitsOffset, dataBits);
    if (!status) return status;
    const uint32_t classRO = dataBits & kClassDataPointerMask;
    if (classRO == 0) return invalid("Legacy32 guest class has no class_ro_t");
    status = readGuestU32(memory, classRO + kClassROInstanceSizeOffset, size);
    if (!status) return status;
    if (size < sizeof(uint32_t) || size > 16U * 1024U * 1024U) {
        return invalid("Legacy32 guest class instance size is invalid");
    }
    return core::Status::ok();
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
            descriptor.guestClassAddress = method.classAddress;
            descriptor.guestSelectorAddress = method.selectorAddress;
            descriptor.guestIMP = method.imp;
            status = catalog.add(std::move(descriptor));
            if (!status) return status;
        }
    }
    return core::Status::ok();
}

Legacy32PlatformRuntime::Legacy32PlatformRuntime(
    const Dyld32PlatformImportRegistry& imports, AOT32MemoryArena& memory,
    std::unique_ptr<ObjC32HostRuntime> objcRuntime, ObjC32ABICatalog objcCatalog,
    Darwin32SyscallDispatcher* files)
    : imports_(imports), memory_(memory), objcRuntime_(std::move(objcRuntime)),
      objcCatalog_(std::move(objcCatalog)), heap_(memory) {
    if (files != nullptr) stdio_ = std::make_unique<Legacy32GuestStdio>(memory_, heap_, *files);
}

bool Legacy32PlatformRuntime::ownsTarget(uint32_t guestAddress) const {
    return imports_.ownsCallable(guestAddress) || guestAddress == kUIKitLifecycleContinuation;
}

core::Status Legacy32PlatformRuntime::ensurePlatformDataPage(uint32_t guestAddress) {
    const size_t pageSize = memory_.hostPageSize();
    if (pageSize == 0 || pageSize > std::numeric_limits<uint32_t>::max()) {
        return core::Status::error(core::StatusCode::InternalError,
                                   "Legacy32 platform data requires a populated guest arena");
    }
    const uint32_t mask = static_cast<uint32_t>(pageSize - 1U);
    const uint32_t page = guestAddress & ~mask;
    if (platformDataPages_.contains(page)) return core::Status::ok();
    auto status = memory_.mapDataRegion(
        page, static_cast<uint32_t>(pageSize), MemoryAccess::Read | MemoryAccess::Write);
    if (!status) return status;
    platformDataPages_.insert(page);
    return core::Status::ok();
}

core::Status Legacy32PlatformRuntime::initializePlatformData() {
    for (const auto& entry : imports_.entries()) {
        if (entry.kind != Dyld32PlatformImportKind::Data) continue;
        const std::string_view symbol = canonicalSymbol(entry.symbolName);
        if (symbol != "stack_chk_guard") continue;

        auto status = ensurePlatformDataPage(entry.guestAddress);
        if (!status) return status;

        const uint32_t guard = 0x6d5a0000U ^ entry.guestAddress ^
                               static_cast<uint32_t>(reinterpret_cast<uintptr_t>(this));
        std::array<uint8_t, sizeof(guard)> bytes{};
        std::memcpy(bytes.data(), &guard, sizeof(guard));
        status = memory_.write(entry.guestAddress, bytes);
        if (!status) return status;
    }
    return core::Status::ok();
}

bool Legacy32PlatformRuntime::consumeGuestTransfer(AOT32GuestTransfer& transfer) {
    transfer = {};
    if (!pendingGuestTransfer_.has_value()) return false;
    transfer = *pendingGuestTransfer_;
    pendingGuestTransfer_.reset();
    return true;
}

core::Status Legacy32PlatformRuntime::invoke(uint32_t guestAddress, Arm32State& state) {
    pendingGuestTransfer_.reset();
    if (guestAddress == kUIKitLifecycleContinuation) {
        return invokeRuntimeContinuation(guestAddress, state);
    }
    const auto* entry = imports_.find(guestAddress);
    if (entry == nullptr) return unsupported("Legacy32 external target is not a registered platform import");
    const std::string_view symbol = canonicalSymbol(entry->symbolName);
    if (const char* trace = std::getenv("MOSAIC_LEGACY32_TRACE");
        trace != nullptr && trace[0] != '\0' && trace[0] != '0') {
        std::fprintf(stderr,
                     "[legacy32] %.*s r0=%08x r1=%08x r2=%08x r3=%08x sp=%08x lr=%08x pc=%08x\n",
                     static_cast<int>(symbol.size()), symbol.data(),
                     state.r[0], state.r[1], state.r[2], state.r[3],
                     state.sp, state.lr, state.pc);
    }

    core::Status status;
    if (symbol.starts_with("objc_") || symbol.starts_with("sel_") ||
        symbol == "class_getName") {
        status = invokeObjectiveC(symbol, state);
    } else if (symbol == "NSStringFromClass" || symbol == "NSClassFromString" ||
               symbol == "NSStringFromSelector" || symbol == "NSSelectorFromString" ||
               symbol == "NSSetUncaughtExceptionHandler" ||
               symbol == "NSTemporaryDirectory" || symbol == "NSLog") {
        status = invokeFoundation(symbol, state);
    } else if (symbol == "UIApplicationMain") {
        status = invokeUIKit(symbol, state);
    } else {
        status = invokeLibSystem(symbol, state);
    }
    if (status) return status;

    std::string message = "Legacy32 platform import ";
    message.append(symbol);
    message.append(": ");
    message.append(status.message);
    return core::Status::error(status.code, message);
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
        std::string constantString;
        if (guestStringValue(guestValue, constantString)) {
            uintptr_t stringObject = 0;
            auto status = objcRuntime_->createString(constantString, stringObject);
            if (!status) return status;
            hostValue = stringObject;
            kind = ObjC32ProxyKind::Object;
            return core::Status::ok();
        }
        return unsupported("Legacy32 guest-owned Objective-C value cannot be converted to a host receiver");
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

core::Status Legacy32PlatformRuntime::guestStringValue(uint32_t guestValue,
                                                        std::string& value) {
    value.clear();
    if (guestValue == 0) return core::Status::ok();

    if (const auto proxy = proxies_.byGuest(guestValue); proxy.has_value()) {
        if (proxy->kind != ObjC32ProxyKind::Object || !objcRuntime_)
            return invalid("Legacy32 string proxy has the wrong kind");
        return objcRuntime_->stringValue(proxy->host, value);
    }

    // ARM32 __cfstring layout: isa, flags, UTF-8/byte pointer, byte length.
    if (!memory_.validate(guestValue, 4U * sizeof(uint32_t), MemoryAccess::Read))
        return invalid("Legacy32 NSString value is neither a proxy nor readable guest constant");
    std::array<uint8_t, 16> words{};
    auto status = memory_.read(guestValue, words);
    if (!status) return status;
    const uint32_t isa = static_cast<uint32_t>(decodeUnsigned(std::span<const uint8_t>(words).subspan(0,4)));
    const auto* import = imports_.find(isa);
    if (import == nullptr || canonicalSymbol(import->symbolName) != "CFConstantStringClassReference")
        return invalid("Legacy32 guest object is not a constant NSString");
    const uint32_t bytesAddress = static_cast<uint32_t>(decodeUnsigned(std::span<const uint8_t>(words).subspan(8,4)));
    const uint32_t length = static_cast<uint32_t>(decodeUnsigned(std::span<const uint8_t>(words).subspan(12,4)));
    if (length > kMaximumCString) return invalid("Legacy32 constant NSString exceeds safety limit");
    if (length == 0) return core::Status::ok();
    status = memory_.validate(bytesAddress, length, MemoryAccess::Read);
    if (!status) return status;
    std::vector<uint8_t> bytes(length);
    status = memory_.read(bytesAddress, bytes);
    if (!status) return status;
    value.assign(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    return core::Status::ok();
}

core::Status Legacy32PlatformRuntime::formatGuestVariadic(
    std::string_view format, Arm32State& state, uint32_t firstWord,
    bool allowObjectiveCObjects, std::string& output) {
    uint32_t word = firstWord;
    auto readWord = [&](uint32_t index, uint32_t& out) -> core::Status {
        if (index < 4) {
            out = state.registerValue(index);
            return core::Status::ok();
        }
        return readGuestU32(memory_, state.sp + (index - 4U) * 4U, out);
    };
    auto next32 = [&](uint32_t& out) -> core::Status {
        auto status = readWord(word, out);
        ++word;
        return status;
    };
    auto next64 = [&](uint64_t& out) -> core::Status {
        if ((word & 1U) != 0U) ++word;
        uint32_t low = 0, high = 0;
        auto status = readWord(word, low);
        if (!status) return status;
        status = readWord(word + 1U, high);
        if (!status) return status;
        word += 2U;
        out = static_cast<uint64_t>(low) | (static_cast<uint64_t>(high) << 32U);
        return core::Status::ok();
    };

    output.clear();
    output.reserve(format.size() + 64U);
    for (size_t index = 0; index < format.size();) {
        if (format[index] != '%') {
            output.push_back(format[index++]);
            continue;
        }
        ++index;
        if (index < format.size() && format[index] == '%') {
            output.push_back('%');
            ++index;
            continue;
        }

        std::string flags;
        while (index < format.size() &&
               std::string_view("-+ #0").find(format[index]) != std::string_view::npos) {
            flags.push_back(format[index++]);
        }
        std::string width;
        if (index < format.size() && format[index] == '*') {
            uint32_t raw = 0;
            auto status = next32(raw);
            if (!status) return status;
            width = std::to_string(static_cast<int32_t>(raw));
            ++index;
        } else {
            while (index < format.size() && std::isdigit(static_cast<unsigned char>(format[index])))
                width.push_back(format[index++]);
        }
        std::string precision;
        if (index < format.size() && format[index] == '.') {
            precision.push_back(format[index++]);
            if (index < format.size() && format[index] == '*') {
                uint32_t raw = 0;
                auto status = next32(raw);
                if (!status) return status;
                precision += std::to_string(static_cast<int32_t>(raw));
                ++index;
            } else {
                while (index < format.size() && std::isdigit(static_cast<unsigned char>(format[index])))
                    precision.push_back(format[index++]);
            }
        }
        std::string length;
        if (index < format.size() &&
            (format[index] == 'h' || format[index] == 'l' || format[index] == 'z' ||
             format[index] == 't' || format[index] == 'j')) {
            length.push_back(format[index++]);
            if (index < format.size() &&
                ((length[0] == 'h' && format[index] == 'h') ||
                 (length[0] == 'l' && format[index] == 'l'))) {
                length.push_back(format[index++]);
            }
        }
        if (index >= format.size()) return invalid("Legacy32 format ends inside conversion");
        const char conversion = format[index++];

        if (conversion == '@') {
            if (!allowObjectiveCObjects)
                return unsupported("Legacy32 C printf-style format does not support %@");
            uint32_t object = 0;
            auto status = next32(object);
            if (!status) return status;
            std::string text;
            status = guestStringValue(object, text);
            if (!status) return status;
            output += text;
            continue;
        }
        if (conversion == 's') {
            uint32_t pointer = 0;
            auto status = next32(pointer);
            if (!status) return status;
            if (pointer == 0) {
                output += "(null)";
                continue;
            }
            std::string text;
            status = memory_.readCString(pointer, kMaximumCString, text);
            if (!status) return status;
            output += text;
            continue;
        }
        if (conversion == 'm') {
            output += "errno";
            continue;
        }

        char buffer[256]{};
        std::string hostFormat = "%" + flags + width + precision;
        int written = 0;
        if (std::string_view("di").find(conversion) != std::string_view::npos) {
            if (length == "ll" || length == "j") {
                uint64_t raw = 0;
                auto status = next64(raw);
                if (!status) return status;
                hostFormat += "lld";
                written = std::snprintf(buffer, sizeof(buffer), hostFormat.c_str(),
                                        static_cast<long long>(raw));
            } else {
                uint32_t raw = 0;
                auto status = next32(raw);
                if (!status) return status;
                hostFormat += "lld";
                written = std::snprintf(buffer, sizeof(buffer), hostFormat.c_str(),
                                        static_cast<long long>(static_cast<int32_t>(raw)));
            }
        } else if (std::string_view("uoxX").find(conversion) != std::string_view::npos) {
            if (length == "ll" || length == "j") {
                uint64_t raw = 0;
                auto status = next64(raw);
                if (!status) return status;
                hostFormat += "ll";
                hostFormat.push_back(conversion);
                written = std::snprintf(buffer, sizeof(buffer), hostFormat.c_str(),
                                        static_cast<unsigned long long>(raw));
            } else {
                uint32_t raw = 0;
                auto status = next32(raw);
                if (!status) return status;
                hostFormat += "ll";
                hostFormat.push_back(conversion);
                written = std::snprintf(buffer, sizeof(buffer), hostFormat.c_str(),
                                        static_cast<unsigned long long>(raw));
            }
        } else if (std::string_view("fFeEgGaA").find(conversion) != std::string_view::npos) {
            uint64_t raw = 0;
            auto status = next64(raw);
            if (!status) return status;
            double value = 0;
            std::memcpy(&value, &raw, sizeof(value));
            hostFormat.push_back(conversion);
            written = std::snprintf(buffer, sizeof(buffer), hostFormat.c_str(), value);
        } else if (conversion == 'c') {
            uint32_t raw = 0;
            auto status = next32(raw);
            if (!status) return status;
            hostFormat.push_back('c');
            written = std::snprintf(buffer, sizeof(buffer), hostFormat.c_str(), static_cast<int>(raw));
        } else if (conversion == 'p') {
            uint32_t raw = 0;
            auto status = next32(raw);
            if (!status) return status;
            char pointerBuffer[32]{};
            std::snprintf(pointerBuffer, sizeof(pointerBuffer), "0x%08x", raw);
            output += pointerBuffer;
            continue;
        } else {
            return unsupported(std::string("Legacy32 format conversion is unsupported: ") + conversion);
        }
        if (written < 0) return invalid("Legacy32 format conversion failed");
        if (static_cast<size_t>(written) >= sizeof(buffer))
            return invalid("Legacy32 formatted field exceeds safety limit");
        output.append(buffer, static_cast<size_t>(written));
    }
    return core::Status::ok();
}

core::Status Legacy32PlatformRuntime::invokeNSStringFormat(Arm32State& state) {
    std::string format;
    auto status = guestStringValue(state.r[2], format);
    if (!status) return status;
    std::string output;
    status = formatGuestVariadic(format, state, 3U, true, output);
    if (!status) return status;
    uintptr_t hostString = 0;
    status = objcRuntime_->createString(output, hostString);
    if (!status) return status;
    return proxyForHost(hostString, ObjC32ProxyKind::Object, state.r[0]);
}

core::Status Legacy32PlatformRuntime::invokeObjectiveC(std::string_view symbol,
                                                       Arm32State& state) {
    if (!objcRuntime_) return unsupported("Legacy32 has no Objective-C host runtime adapter");
    if (symbol == "objc_getClass" || symbol == "objc_lookUpClass" || symbol == "objc_getMetaClass") {
        std::string className;
        auto status = memory_.readCString(state.r[0], 16U * 1024U, className);
        if (!status) return status;
        if (const auto guestClass = objcCatalog_.guestClassAddress(className);
            guestClass.has_value()) {
            if (symbol == "objc_getMetaClass") {
                uint32_t metaClass = 0;
                status = readGuestU32(memory_, *guestClass, metaClass);
                if (!status) return status;
                state.r[0] = metaClass;
            } else {
                state.r[0] = *guestClass;
            }
            return core::Status::ok();
        }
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
        symbol == "objc_autoreleaseReturnValue" ||
        symbol == "objc_retainAutorelease" ||
        symbol == "objc_retainAutoreleaseReturnValue" ||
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
    auto writeGuestPointer = [&](uint32_t destination, uint32_t value) -> core::Status {
        std::array<uint8_t, 4> bytes{};
        encodeUnsigned(value, bytes);
        return memory_.write(destination, bytes);
    };
    if (symbol == "objc_storeStrong" || symbol == "objc_initWeak" ||
        symbol == "objc_storeWeak") {
        auto status = writeGuestPointer(state.r[0], state.r[1]);
        if (!status) return status;
        if (symbol != "objc_storeStrong") state.r[0] = state.r[1];
        return core::Status::ok();
    }
    if (symbol == "objc_loadWeakRetained") {
        uint32_t value = 0;
        auto status = readGuestU32(memory_, state.r[0], value);
        if (!status) return status;
        state.r[0] = value;
        return core::Status::ok();
    }
    if (symbol == "objc_copyWeak") {
        uint32_t value = 0;
        auto status = readGuestU32(memory_, state.r[1], value);
        if (!status) return status;
        return writeGuestPointer(state.r[0], value);
    }
    if (symbol == "objc_destroyWeak") return writeGuestPointer(state.r[0], 0);
    if (symbol == "objc_getProperty") {
        const uint64_t address = static_cast<uint64_t>(state.r[0]) + state.r[2];
        if (address > std::numeric_limits<uint32_t>::max()) return invalid("Legacy32 objc_getProperty offset overflows");
        uint32_t value = 0;
        auto status = readGuestU32(memory_, static_cast<uint32_t>(address), value);
        if (!status) return status;
        state.r[0] = value;
        return core::Status::ok();
    }
    if (symbol == "objc_setProperty") {
        const uint64_t address = static_cast<uint64_t>(state.r[0]) + state.r[2];
        if (address > std::numeric_limits<uint32_t>::max()) return invalid("Legacy32 objc_setProperty offset overflows");
        return writeGuestPointer(static_cast<uint32_t>(address), state.r[3]);
    }
    if (symbol == "objc_sync_enter" || symbol == "objc_sync_exit") {
        // Dynarmic currently executes one guest thread at a time. Preserve the
        // Objective-C API result while synchronization becomes meaningful once
        // Darwin32 guest threads are scheduled concurrently.
        state.r[0] = 0;
        return core::Status::ok();
    }
    return unsupported(std::string("Legacy32 Objective-C platform import is not implemented: ") +
                       std::string(symbol));
}

core::Status Legacy32PlatformRuntime::invokeFoundation(std::string_view symbol,
                                                         Arm32State& state) {
    if (!objcRuntime_) {
        return unsupported("Legacy32 has no Foundation-capable Objective-C host adapter");
    }

    if (symbol == "NSSetUncaughtExceptionHandler") {
        const uint32_t handler = state.r[0];
        if (handler != 0) {
            const uint32_t address = handler & ~uint32_t{1U};
            if (!memory_.validate(address, 2U, MemoryAccess::Execute)) {
                return invalid("NSSetUncaughtExceptionHandler received a non-executable guest callback");
            }
        }
        guestUncaughtExceptionHandler_ = handler;
        return core::Status::ok();
    }

    if (symbol == "NSTemporaryDirectory") {
        uintptr_t hostString = 0;
        auto status = objcRuntime_->createString("/tmp", hostString);
        if (!status) return status;
        return proxyForHost(hostString, ObjC32ProxyKind::Object, state.r[0]);
    }

    if (symbol == "NSLog") {
        std::string format;
        auto status = guestStringValue(state.r[0], format);
        if (!status) return status;
        std::string message;
        status = formatGuestVariadic(format, state, 1U, true, message);
        if (!status) return status;
        core::logMessage(core::LogLevel::Info, "legacy32-foundation", message);
        return core::Status::ok();
    }

    if (symbol == "NSStringFromClass") {
        std::string className;
        if (const auto guestName = objcCatalog_.guestClassName(state.r[0]);
            guestName.has_value()) {
            className = *guestName;
        } else if (tryGuestClassNameFromMetadata(memory_, state.r[0], className)) {
            // Class metadata can exist even when the class declares no methods,
            // so it may legitimately be absent from the ABI catalog.
        } else {
            uintptr_t hostClass = 0;
            ObjC32ProxyKind kind = ObjC32ProxyKind::Object;
            auto status = resolveReceiver(state.r[0], hostClass, kind);
            if (!status) return status;
            if (hostClass == 0) { state.r[0] = 0; return core::Status::ok(); }
            if (kind != ObjC32ProxyKind::Class) {
                return invalid("NSStringFromClass received a non-Class guest value");
            }
            status = objcRuntime_->className(hostClass, true, className);
            if (!status) return status;
        }
        uintptr_t hostString = 0;
        auto status = objcRuntime_->createString(className, hostString);
        if (!status) return status;
        return proxyForHost(hostString, ObjC32ProxyKind::Object, state.r[0]);
    }

    if (symbol == "NSClassFromString" || symbol == "NSSelectorFromString") {
        uintptr_t hostString = 0;
        ObjC32ProxyKind kind = ObjC32ProxyKind::Object;
        auto status = resolveReceiver(state.r[0], hostString, kind);
        if (!status) return status;
        if (hostString == 0) { state.r[0] = 0; return core::Status::ok(); }
        std::string value;
        status = objcRuntime_->stringValue(hostString, value);
        if (!status) return status;
        if (symbol == "NSClassFromString") {
            if (const auto guestClass = objcCatalog_.guestClassAddress(value);
                guestClass.has_value()) {
                state.r[0] = *guestClass;
                return core::Status::ok();
            }
            const uintptr_t hostClass = objcRuntime_->resolveClass(value);
            if (hostClass == 0) { state.r[0] = 0; return core::Status::ok(); }
            return proxyForHost(hostClass, ObjC32ProxyKind::Class, state.r[0]);
        }
        const uintptr_t selector = objcRuntime_->resolveSelector(value);
        if (selector == 0) { state.r[0] = 0; return core::Status::ok(); }
        return proxyForHost(selector, ObjC32ProxyKind::Selector, state.r[0]);
    }

    if (symbol == "NSStringFromSelector") {
        std::string selector;
        auto status = resolveSelectorName(state.r[0], selector);
        if (!status) return status;
        uintptr_t hostString = 0;
        status = objcRuntime_->createString(selector, hostString);
        if (!status) return status;
        return proxyForHost(hostString, ObjC32ProxyKind::Object, state.r[0]);
    }

    return unsupported(std::string("Legacy32 Foundation platform import is not implemented: ") +
                       std::string(symbol));
}

core::Status Legacy32PlatformRuntime::invokeUIKit(std::string_view symbol,
                                                  Arm32State& state) {
    if (symbol != "UIApplicationMain") {
        return unsupported(std::string("Legacy32 UIKit platform import is not implemented: ") +
                           std::string(symbol));
    }
    if (!objcRuntime_) return unsupported("Legacy32 has no Objective-C host runtime adapter");
    if (uiLifecycleStage_ != kUILifecycleIdle) {
        return core::Status::error(core::StatusCode::IntegrityFailure,
                                   "Legacy32 UIApplicationMain was entered more than once");
    }
    if (state.r[3] == 0) {
        return unsupported("Legacy32 UIApplicationMain requires an explicit delegate class");
    }

    uintptr_t hostDelegateName = 0;
    ObjC32ProxyKind delegateNameKind = ObjC32ProxyKind::Object;
    auto status = resolveReceiver(state.r[3], hostDelegateName, delegateNameKind);
    if (!status) return status;
    if (hostDelegateName == 0 || delegateNameKind != ObjC32ProxyKind::Object) {
        return invalid("Legacy32 UIApplicationMain delegate class name is not an NSString object");
    }
    std::string delegateClassName;
    status = objcRuntime_->stringValue(hostDelegateName, delegateClassName);
    if (!status) return status;
    if (delegateClassName.empty()) {
        return invalid("Legacy32 UIApplicationMain delegate class name is empty");
    }

    const auto delegateClass = objcCatalog_.guestClassAddress(delegateClassName);
    if (!delegateClass.has_value()) {
        return unsupported("Legacy32 UIApplicationMain delegate class is not guest-defined");
    }
    uint32_t instanceSize = 0;
    status = guestClassInstanceSize(memory_, *delegateClass, instanceSize);
    if (!status) return status;
    uint32_t delegateObject = 0;
    status = heap_.allocateZeroed(1, instanceSize, delegateObject);
    if (!status) return status;
    status = writeGuestU32(memory_, delegateObject, *delegateClass);
    if (!status) return status;

    uiApplicationReturnAddress_ = state.lr;
    uiDelegateClass_ = *delegateClass;
    uiDelegateObject_ = delegateObject;

    constexpr std::string_view didFinish = "application:didFinishLaunchingWithOptions:";
    const auto method = objcCatalog_.lookupGuest(uiDelegateClass_, didFinish, false);
    if (!method.has_value()) {
        uiLifecycleStage_ = kUILifecycleRunning;
        state.r[0] = 0;
        return core::Status::ok();
    }
    if (method->guestIMP == 0 || method->guestSelectorAddress == 0) {
        return core::Status::error(core::StatusCode::IntegrityFailure,
                                   "Legacy32 UIApplicationMain delegate launch method is incomplete");
    }

    // UIApplication/launchOptions are nil until the synthetic UIKit object model
    // is requested by a real guest. The ABI remains exact: self/_cmd/application/
    // launchOptions occupy r0-r3, and the delegate returns to Mosaic's lifecycle
    // continuation rather than directly to the caller of UIApplicationMain.
    state.r[0] = uiDelegateObject_;
    state.r[1] = method->guestSelectorAddress;
    state.r[2] = 0;
    state.r[3] = 0;
    state.lr = kUIKitLifecycleContinuation;
    uiLifecycleStage_ = kUILifecycleDidFinish;
    pendingGuestTransfer_ = AOT32GuestTransfer{method->guestIMP};
    return core::Status::ok();
}

core::Status Legacy32PlatformRuntime::invokeRuntimeContinuation(
    uint32_t guestAddress, Arm32State& state) {
    if (guestAddress != kUIKitLifecycleContinuation) {
        return invalid("Legacy32 received an unknown private runtime continuation");
    }

    if (uiLifecycleStage_ == kUILifecycleDidFinish) {
        const bool launchAccepted = (state.r[0] & 0xffU) != 0;
        if (launchAccepted) {
            constexpr std::string_view didBecomeActive = "applicationDidBecomeActive:";
            if (const auto method = objcCatalog_.lookupGuest(
                    uiDelegateClass_, didBecomeActive, false); method.has_value()) {
                if (method->guestIMP == 0 || method->guestSelectorAddress == 0) {
                    return core::Status::error(core::StatusCode::IntegrityFailure,
                                               "Legacy32 active lifecycle method is incomplete");
                }
                state.r[0] = uiDelegateObject_;
                state.r[1] = method->guestSelectorAddress;
                state.r[2] = 0;
                state.lr = kUIKitLifecycleContinuation;
                uiLifecycleStage_ = kUILifecycleDidBecomeActive;
                pendingGuestTransfer_ = AOT32GuestTransfer{method->guestIMP};
                return core::Status::ok();
            }
        }
        uiLifecycleStage_ = kUILifecycleRunning;
    } else if (uiLifecycleStage_ == kUILifecycleDidBecomeActive) {
        uiLifecycleStage_ = kUILifecycleRunning;
    } else {
        return core::Status::error(core::StatusCode::IntegrityFailure,
                                   "Legacy32 UIKit continuation arrived in an invalid lifecycle stage");
    }

    // A full window/event loop owns this continuation in the desktop frontend.
    // Until one is attached, complete the initialization probe by returning from
    // UIApplicationMain with a successful status instead of spinning Dynarmic.
    state.r[0] = 0;
    state.lr = uiApplicationReturnAddress_;
    return core::Status::ok();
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

    std::string selectorName;
    auto status = resolveSelectorName(selectorValue, selectorName);
    if (!status) return status;

    // Guest-defined Objective-C objects stay guest-native. objc_msgSend is a
    // dispatch trampoline: once the real ARM32 IMP is known, preserve the
    // existing self/_cmd/argument ABI and transfer execution directly to it.
    if (memory_.validate(receiverValue, sizeof(uint32_t), MemoryAccess::Read)) {
        const bool classMethod = objcCatalog_.isGuestClass(receiverValue);
        uint32_t classAddress = receiverValue;
        if (!classMethod) {
            status = readGuestU32(memory_, receiverValue, classAddress);
            if (!status) return status;
        }

        // NSObject root semantics that do not require an actual guest IMP.
        // Keeping these in the guest runtime is essential for guest-defined
        // classes whose superclass crosses into a platform import.
        if (!structureReturn && selectorName == "self") {
            state.r[0] = receiverValue;
            return core::Status::ok();
        }
        if (!structureReturn && selectorName == "class") {
            state.r[0] = classMethod ? receiverValue : classAddress;
            return core::Status::ok();
        }
        if (!structureReturn && selectorName == "superclass") {
            uint32_t superclass = 0;
            status = readGuestU32(memory_, classAddress + sizeof(uint32_t), superclass);
            if (!status) return status;
            state.r[0] = superclass;
            return core::Status::ok();
        }

        constexpr size_t kMaximumSuperclassDepth = 256U;
        for (size_t depth = 0; depth < kMaximumSuperclassDepth && classAddress != 0; ++depth) {
            if (const auto method = objcCatalog_.lookupGuest(
                    classAddress, selectorName, classMethod); method.has_value()) {
                if (method->guestIMP == 0) {
                    return core::Status::error(core::StatusCode::IntegrityFailure,
                                               "Legacy32 guest Objective-C method has no IMP");
                }
                pendingGuestTransfer_ = AOT32GuestTransfer{method->guestIMP};
                return core::Status::ok();
            }
            if (!memory_.validate(classAddress, 2U * sizeof(uint32_t), MemoryAccess::Read)) break;
            uint32_t superclass = 0;
            status = readGuestU32(memory_, classAddress + sizeof(uint32_t), superclass);
            if (!status) return status;
            if (superclass == classAddress) break;
            classAddress = superclass;
        }

        std::string message = "Legacy32 guest Objective-C method is unresolved: ";
        message += selectorName;
        return unsupported(message);
    }

    uintptr_t hostReceiver = 0;
    ObjC32ProxyKind receiverKind = ObjC32ProxyKind::Object;
    status = resolveReceiver(receiverValue, hostReceiver, receiverKind);
    if (!status) return status;
    const bool classMethod = receiverKind == ObjC32ProxyKind::Class;
    std::string className;
    status = objcRuntime_->className(hostReceiver, classMethod, className);
    if (!status) return status;
    if (!structureReturn && classMethod && className == "NSString" &&
        selectorName == "stringWithFormat:") {
        return invokeNSStringFormat(state);
    }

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
    } else if (guestReturn.kind == BridgeValueKind::CString) {
        const uintptr_t hostPointer = static_cast<uintptr_t>(decodeUnsigned(hostResult.bytes));
        uint32_t guestPointer = 0;
        if (hostPointer != 0) {
            std::string value;
            status = objcRuntime_->cstringValue(hostPointer, kMaximumCString, value);
            if (!status) return status;
            status = heap_.allocate(value.size() + 1U, guestPointer);
            if (!status) return status;
            std::memcpy(memory_.base() + guestPointer, value.c_str(), value.size() + 1U);
        }
        guestResult.resize(sizeof(uint32_t));
        encodeUnsigned(guestPointer, guestResult);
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
    if (stdio_ != nullptr && stdio_->handles(symbol)) return stdio_->invoke(symbol, state);
    if (symbol == "syslog") {
        std::string format;
        auto status = memory_.readCString(state.r[1], kMaximumCString, format);
        if (!status) return status;
        std::string message;
        status = formatGuestVariadic(format, state, 2U, false, message);
        if (!status) return status;
        const uint32_t priority = state.r[0] & 7U;
        const core::LogLevel level = priority <= 3U ? core::LogLevel::Error
            : priority == 4U ? core::LogLevel::Warning
            : priority == 7U ? core::LogLevel::Debug
                             : core::LogLevel::Info;
        while (!message.empty() && (message.back() == '\n' || message.back() == '\r'))
            message.pop_back();
        core::logMessage(level, "legacy32-syslog", message);
        return core::Status::ok();
    }
    if (symbol == "Unwind_SjLj_Register") {
        if (state.r[0] == 0) return invalid("Legacy32 SjLj register received a null frame");
        auto status = memory_.validate(state.r[0], sizeof(uint32_t), MemoryAccess::Read);
        if (!status) return status;
        sjljFrames_.insert(state.r[0]);
        return core::Status::ok();
    }
    if (symbol == "Unwind_SjLj_Unregister") {
        if (state.r[0] != 0) sjljFrames_.erase(state.r[0]);
        return core::Status::ok();
    }
    if (symbol == "Unwind_SjLj_Resume") {
        return unsupported("Legacy32 SjLj exception resume is not required by the normal execution path yet");
    }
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
