#include <Legacy32PlatformRuntime.h>

#include <Legacy32CoreFoundationRuntime.h>
#include <Legacy32FoundationBundleBridge.h>
#include <Legacy32FoundationFileBridge.h>

#include <AppleARM32CallLayout.h>
#include <Darwin32Syscall.h>
#include <ObjC32MetadataScanner.h>
#include <ObjCTypeEncoding.h>

#include <mosaic/core/Log.h>
#include <mosaic/appkit/UIKitPresenter.h>
#include <mosaic/nib/NibLoader.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <limits>
#include <sstream>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <zlib.h>

namespace mosaic::legacy32 {
namespace {

constexpr size_t kMaximumCString = 1024U * 1024U;
constexpr size_t kMaximumHostBufferMirror = 256U * 1024U * 1024U;
constexpr uint32_t kProxyEndExclusive = 0xff000000U;
constexpr uint32_t kOpaquePointerEndExclusive = 0xf8000000U;
// Reserved between the dependency-placement ceiling (0xf0000000) and the
// deterministic platform-import range (0xf1000000+). Never mapped as guest RAM.
constexpr uint32_t kUIKitLifecycleContinuation = 0xf0fff000U;
constexpr uint32_t kDispatchOnceContinuation = 0xf0fff004U;
constexpr uint32_t kDispatchBlockContinuation = 0xf0fff008U;
constexpr uint32_t kUIKitHostLifecycleContinuation = 0xf0fff00cU;
constexpr uint32_t kUIKitTableContinuation = 0xf0fff010U;
constexpr uint32_t kPthreadThreadExitContinuation = 0xf0fff014U;
constexpr uint32_t kModuleInitializerContinuation = 0xf0fff018U;
constexpr uint32_t kExitCallbackContinuation = 0xf0fff01cU;
constexpr uint32_t kStdlibComparatorContinuation = 0xf0fff020U;
constexpr uint32_t kAudioQueueCallbackContinuation = 0xf0fff024U;
constexpr uint32_t kUIKitLayerContinuation = 0xf0fff028U;
constexpr uint32_t kUIKitStoryboardContinuation = 0xf0fff02cU;
constexpr uint32_t kUIKitMainLoopContinuation = 0xf0fff030U;
constexpr uint32_t kDeferredObjCCallbackContinuation = 0xf0fff034U;
constexpr uint32_t kUIKitBlockContinuation = 0xf0fff038U;
constexpr uint32_t kProcessEntryContinuation = 0xf0fff03cU;
constexpr uint32_t kDispatchMainQueueHandle = 0xf0ffe100U;
constexpr uint32_t kDispatchGlobalQueueHandle = 0xf0ffe104U;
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

uint64_t monotonicMicros() {
    return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count());
}

bool noUIKitMainLoopRequested() {
    const char* value = std::getenv("MOSAIC_LEGACY32_NO_UI_LOOP");
    return value != nullptr && value[0] != '\0' && value[0] != '0';
}

std::string_view canonicalSymbol(std::string_view symbol) {
    while (!symbol.empty() && symbol.front() == '_')
        symbol.remove_prefix(1);
    return symbol;
}

bool isObjectOutPointer(const BridgeType& guestType, const ObjC32HostType& hostType,
                        std::string_view selectorName, size_t argumentIndex, size_t argumentCount) {
    return guestType.kind == BridgeValueKind::Pointer &&
           hostType.kind == BridgeValueKind::Pointer && guestType.encoding == "^@" &&
           hostType.encoding.find("^@") != std::string::npos && selectorName.ends_with("error:") &&
           argumentIndex + 1U == argumentCount;
}

uint64_t decodeUnsigned(std::span<const uint8_t> bytes) {
    uint64_t value = 0;
    const size_t count = std::min<size_t>(bytes.size(), sizeof(value));
    for (size_t index = 0; index < count; ++index)
        value |= static_cast<uint64_t>(bytes[index]) << (index * 8U);
    return value;
}

int64_t decodeSigned(std::span<const uint8_t> bytes) {
    if (bytes.empty())
        return 0;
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

core::Status appendUTF8(uint32_t codePoint, std::string& output) {
    if (codePoint <= 0x7fU) {
        output.push_back(static_cast<char>(codePoint));
    } else if (codePoint <= 0x7ffU) {
        output.push_back(static_cast<char>(0xc0U | (codePoint >> 6U)));
        output.push_back(static_cast<char>(0x80U | (codePoint & 0x3fU)));
    } else if (codePoint <= 0xffffU) {
        if (codePoint >= 0xd800U && codePoint <= 0xdfffU)
            return invalid("Legacy32 UTF-16 string contains an unpaired surrogate");
        output.push_back(static_cast<char>(0xe0U | (codePoint >> 12U)));
        output.push_back(static_cast<char>(0x80U | ((codePoint >> 6U) & 0x3fU)));
        output.push_back(static_cast<char>(0x80U | (codePoint & 0x3fU)));
    } else if (codePoint <= 0x10ffffU) {
        output.push_back(static_cast<char>(0xf0U | (codePoint >> 18U)));
        output.push_back(static_cast<char>(0x80U | ((codePoint >> 12U) & 0x3fU)));
        output.push_back(static_cast<char>(0x80U | ((codePoint >> 6U) & 0x3fU)));
        output.push_back(static_cast<char>(0x80U | (codePoint & 0x3fU)));
    } else {
        return invalid("Legacy32 UTF-16 string contains an invalid code point");
    }
    return core::Status::ok();
}

bool tryGuestClassNameFromMetadata(const AOT32MemoryArena& memory, uint32_t classAddress,
                                   std::string& className) {
    className.clear();
    constexpr uint32_t kClassDataBitsOffset = 4U * sizeof(uint32_t);
    constexpr uint32_t kClassRONameOffset = 4U * sizeof(uint32_t);
    constexpr uint32_t kClassDataPointerMask = ~uint32_t{0x3U};

    if (!memory.validate(classAddress, 5U * sizeof(uint32_t), MemoryAccess::Read))
        return false;
    std::array<uint8_t, 4> word{};
    if (!memory.read(classAddress + kClassDataBitsOffset, word))
        return false;
    const uint32_t dataBits = static_cast<uint32_t>(decodeUnsigned(word));
    const uint32_t classRO = dataBits & kClassDataPointerMask;
    if (classRO == 0 || !memory.validate(classRO, 7U * sizeof(uint32_t), MemoryAccess::Read))
        return false;

    if (!memory.read(classRO + kClassRONameOffset, word))
        return false;
    const uint32_t nameAddress = static_cast<uint32_t>(decodeUnsigned(word));
    if (nameAddress == 0 || !memory.readCString(nameAddress, 16U * 1024U, className)) {
        className.clear();
        return false;
    }
    return !className.empty();
}

core::Status readGuestU32(const AOT32MemoryArena& memory, uint32_t address, uint32_t& value) {
    std::array<uint8_t, 4> bytes{};
    auto status = memory.read(address, bytes);
    if (!status)
        return status;
    value = static_cast<uint32_t>(decodeUnsigned(bytes));
    return core::Status::ok();
}

core::Status writeGuestU32(AOT32MemoryArena& memory, uint32_t address, uint32_t value) {
    std::array<uint8_t, 4> bytes{};
    encodeUnsigned(value, bytes);
    return memory.write(address, bytes);
}

core::Status guestClassInstanceSize(const AOT32MemoryArena& memory, uint32_t classAddress,
                                    uint32_t& size) {
    constexpr uint32_t kClassDataBitsOffset = 4U * sizeof(uint32_t);
    constexpr uint32_t kClassROInstanceSizeOffset = 2U * sizeof(uint32_t);
    constexpr uint32_t kClassDataPointerMask = ~uint32_t{0x3U};
    uint32_t dataBits = 0;
    auto status = readGuestU32(memory, classAddress + kClassDataBitsOffset, dataBits);
    if (!status)
        return status;
    const uint32_t classRO = dataBits & kClassDataPointerMask;
    if (classRO == 0)
        return invalid("Legacy32 guest class has no class_ro_t");
    status = readGuestU32(memory, classRO + kClassROInstanceSizeOffset, size);
    if (!status)
        return status;
    if (size < sizeof(uint32_t) || size > 16U * 1024U * 1024U) {
        return invalid("Legacy32 guest class instance size is invalid");
    }
    return core::Status::ok();
}

std::string aggregateName(std::string_view encoding) {
    if (encoding.size() < 3 || encoding.front() != '{')
        return {};
    const size_t equals = encoding.find('=');
    if (equals == std::string_view::npos || equals <= 1)
        return {};
    return std::string(encoding.substr(1, equals - 1));
}

size_t floatingAggregateElements(std::string_view name) {
    if (name == "CGPoint" || name == "CGSize" || name == "UIOffset")
        return 2;
    if (name == "CGRect" || name == "UIEdgeInsets" || name == "NSDirectionalEdgeInsets")
        return 4;
    if (name == "CGAffineTransform")
        return 6;
    return 0;
}

core::Status synthesizeGuestType(const ObjC32HostType& host, BridgeType& guest) {
    guest = {};
    guest.kind = host.kind;
    guest.encoding = host.encoding;
    switch (host.kind) {
    case BridgeValueKind::Void:
        guest.guestSize = 0;
        guest.guestAlignment = 1;
        return core::Status::ok();
    case BridgeValueKind::Object:
    case BridgeValueKind::Class:
    case BridgeValueKind::Selector:
    case BridgeValueKind::CString:
    case BridgeValueKind::Pointer:
        guest.guestSize = 4;
        guest.guestAlignment = 4;
        return core::Status::ok();
    case BridgeValueKind::Bool:
        guest.guestSize = 1;
        guest.guestAlignment = 1;
        return core::Status::ok();
    case BridgeValueKind::Float:
        guest.guestSize = 4;
        guest.guestAlignment = 4;
        return core::Status::ok();
    case BridgeValueKind::Double:
        guest.guestSize = 8;
        guest.guestAlignment = 4;
        return core::Status::ok();
    case BridgeValueKind::SignedInteger:
    case BridgeValueKind::UnsignedInteger: {
        const char code = host.encoding.empty() ? '\0' : host.encoding.front();
        if (code == 'c' || code == 'C')
            guest.guestSize = 1;
        else if (code == 's' || code == 'S')
            guest.guestSize = 2;
        else if (code == 'q' || code == 'Q')
            guest.guestSize = 8;
        else
            guest.guestSize = 4;
        guest.guestAlignment = std::min<size_t>(guest.guestSize, 4U);
        return core::Status::ok();
    }
    case BridgeValueKind::Aggregate: {
        const std::string name = aggregateName(host.encoding);
        const size_t count = floatingAggregateElements(name);
        if (count != 0) {
            guest.guestSize = count * sizeof(float);
            guest.guestAlignment = 4;
            if (name == "CGPoint")
                guest.encoding = "{CGPoint=ff}";
            else if (name == "CGSize")
                guest.encoding = "{CGSize=ff}";
            else if (name == "UIOffset")
                guest.encoding = "{UIOffset=ff}";
            else if (name == "CGRect")
                guest.encoding = "{CGRect={CGPoint=ff}{CGSize=ff}}";
            else if (name == "UIEdgeInsets")
                guest.encoding = "{UIEdgeInsets=ffff}";
            else if (name == "NSDirectionalEdgeInsets")
                guest.encoding = "{NSDirectionalEdgeInsets=ffff}";
            else
                guest.encoding = "{CGAffineTransform=ffffff}";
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

bool legacy32SelectorUsesExplicit64BitInteger(std::string_view selector) {
    // Objective-C encodes both NSUInteger/NSInteger (pointer-sized) and true
    // long long values as Q/q on a 64-bit host. Preserve the small family of
    // selectors whose API contract is explicitly 64-bit; the remaining Apple
    // object APIs use Darwin32 pointer-sized integer width for an ARMv7 guest.
    return selector == "longLongValue" || selector == "unsignedLongLongValue" ||
           selector == "longLongForKey:" || selector == "setLongLong:forKey:" ||
           selector == "numberWithLongLong:" || selector == "numberWithUnsignedLongLong:" ||
           selector == "initWithLongLong:" || selector == "initWithUnsignedLongLong:";
}

void narrowLegacy32PointerSizedInteger(const ObjC32HostType& host, BridgeType& guest) {
    if ((guest.kind != BridgeValueKind::SignedInteger &&
         guest.kind != BridgeValueKind::UnsignedInteger) ||
        host.size != 8U) {
        return;
    }
    guest.guestSize = 4U;
    guest.guestAlignment = 4U;
    guest.encoding = guest.kind == BridgeValueKind::SignedInteger ? "i" : "I";
}

core::Status synthesizeGuestSignature(const ObjC32HostMethod& host, ObjCMethodSignature& guest) {
    guest = {};
    core::Status status;
    if (host.selectorName == "operatingSystemVersion" &&
        host.returnType.kind == BridgeValueKind::Aggregate &&
        host.returnType.size == 3U * sizeof(int64_t) &&
        host.returnType.encoding == "{?=qqq}") {
        guest.returnType.kind = BridgeValueKind::Aggregate;
        guest.returnType.guestSize = 3U * sizeof(int32_t);
        guest.returnType.guestAlignment = alignof(int32_t);
        guest.returnType.encoding = "{NSOperatingSystemVersion=iii}";
        status = core::Status::ok();
    } else {
        status = synthesizeGuestType(host.returnType, guest.returnType);
    }
    if (!status)
        return status;
    guest.arguments.reserve(host.arguments.size());
    for (const auto& argument : host.arguments) {
        BridgeType type;
        status = synthesizeGuestType(argument, type);
        if (!status)
            return status;
        guest.arguments.push_back(std::move(type));
    }
    if (!legacy32SelectorUsesExplicit64BitInteger(host.selectorName)) {
        narrowLegacy32PointerSizedInteger(host.returnType, guest.returnType);
        for (size_t index = 2; index < guest.arguments.size(); ++index) {
            narrowLegacy32PointerSizedInteger(host.arguments[index], guest.arguments[index]);
        }
    }
    return core::Status::ok();
}

core::Status readArgument(const ARM32ArgumentLayout& layout, const Arm32State& state,
                          const AOT32MemoryArena& memory, std::vector<uint8_t>& bytes) {
    bytes.assign(layout.type.guestSize, 0);
    for (const auto& word : layout.words) {
        if (word.valueOffset >= bytes.size())
            continue;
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
            if (!status)
                return status;
            std::copy_n(stackWord.begin(), count, bytes.begin() + word.valueOffset);
        }
    }
    return core::Status::ok();
}

core::Status convertAggregateGuestToHost(const BridgeType& guest, const ObjC32HostType& host,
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
    if (aggregateName(guest.encoding) == "NSOperatingSystemVersion" &&
        source.size() == 3U * sizeof(int32_t) && host.size == 3U * sizeof(int64_t)) {
        for (size_t index = 0; index < 3U; ++index) {
            int32_t guestValue = 0;
            std::memcpy(&guestValue, source.data() + index * sizeof(int32_t), sizeof(guestValue));
            const int64_t hostValue = guestValue;
            std::memcpy(destination.data() + index * sizeof(int64_t), &hostValue, sizeof(hostValue));
        }
        return core::Status::ok();
    }
    if ((name == "_NSRange" || name == "NSRange") && source.size() == 8 && host.size == 16) {
        const uint32_t guestLocation = static_cast<uint32_t>(decodeUnsigned(source.subspan(0, 4)));
        const uint32_t guestLength = static_cast<uint32_t>(decodeUnsigned(source.subspan(4, 4)));
        const uint64_t hostLocation = guestLocation == static_cast<uint32_t>(INT32_MAX)
                                          ? static_cast<uint64_t>(INT64_MAX)
                                          : static_cast<uint64_t>(guestLocation);
        const uint64_t hostLength = guestLength;
        std::memcpy(destination.data(), &hostLocation, sizeof(hostLocation));
        std::memcpy(destination.data() + sizeof(hostLocation), &hostLength, sizeof(hostLength));
        return core::Status::ok();
    }
    (void)guest;
    return unsupported("Legacy32 aggregate argument requires an unsupported ABI conversion");
}

core::Status convertAggregateHostToGuest(const BridgeType& guest, const ObjC32HostType& host,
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
    if (aggregateName(guest.encoding) == "NSOperatingSystemVersion" &&
        source.size() == 3U * sizeof(int64_t) && guest.guestSize == 3U * sizeof(int32_t)) {
        for (size_t index = 0; index < 3U; ++index) {
            int64_t hostValue = 0;
            std::memcpy(&hostValue, source.data() + index * sizeof(int64_t), sizeof(hostValue));
            if (hostValue < std::numeric_limits<int32_t>::min() ||
                hostValue > std::numeric_limits<int32_t>::max()) {
                return invalid("Legacy32 NSOperatingSystemVersion component exceeds NSInteger range");
            }
            const int32_t guestValue = static_cast<int32_t>(hostValue);
            std::memcpy(destination.data() + index * sizeof(int32_t), &guestValue, sizeof(guestValue));
        }
        return core::Status::ok();
    }
    if ((name == "_NSRange" || name == "NSRange") && source.size() == 16 && guest.guestSize == 8) {
        uint64_t hostLocation = 0, hostLength = 0;
        std::memcpy(&hostLocation, source.data(), sizeof(hostLocation));
        std::memcpy(&hostLength, source.data() + sizeof(hostLocation), sizeof(hostLength));
        const uint32_t guestLocation = hostLocation == static_cast<uint64_t>(INT64_MAX)
                                           ? static_cast<uint32_t>(INT32_MAX)
                                           : static_cast<uint32_t>(hostLocation);
        encodeUnsigned(guestLocation, std::span<uint8_t>(destination).subspan(0, 4));
        encodeUnsigned(hostLength, std::span<uint8_t>(destination).subspan(4, 4));
        return core::Status::ok();
    }
    return unsupported("Legacy32 aggregate return requires an unsupported ABI conversion");
}

} // namespace

core::Status buildLegacy32ObjCCatalog(const GuestAddressSpace& memory,
                                      const Dyld32LoadedImageSet& images,
                                      ObjC32ABICatalog& catalog) {
    catalog = {};
    if (images.images.size() != images.layouts.size()) {
        return core::Status::error(
            core::StatusCode::IntegrityFailure,
            "Legacy32 image/layout counts disagree while building Objective-C ABI catalog");
    }
    for (size_t index = 0; index < images.images.size(); ++index) {
        std::vector<ObjC32MethodMetadata> methods;
        auto status = ObjC32MetadataScanner::collectMethods(
            memory, images.images[index].image, images.layouts[index].slide, methods, nullptr,
            [&](uint32_t token) -> std::optional<std::string> {
                constexpr std::string_view prefix = "_OBJC_CLASS_$_";
                const auto* imported = images.platformImports.find(token);
                if (imported == nullptr || !imported->symbolName.starts_with(prefix))
                    return std::nullopt;
                return imported->symbolName.substr(prefix.size());
            });
        if (!status)
            return status;
        for (const auto& method : methods) {
            ObjC32MethodABI descriptor;
            descriptor.className = method.className;
            descriptor.selector = method.selector;
            descriptor.guestEncoding = method.typeEncoding;
            descriptor.classMethod = method.classMethod;
            // Category methods on platform classes are guest implementations,
            // but their target token must never turn the platform class into a
            // guest class in ObjC32ABICatalog. They remain name-addressable.
            descriptor.guestClassAddress =
                images.platformImports.find(method.classAddress) == nullptr ? method.classAddress
                                                                            : 0U;
            descriptor.guestSelectorAddress = method.selectorAddress;
            descriptor.guestIMP = method.imp;
            status = catalog.add(std::move(descriptor));
            if (!status)
                return status;
        }
    }
    return core::Status::ok();
}

Legacy32PlatformRuntime::Legacy32PlatformRuntime(
    const Dyld32PlatformImportRegistry& imports, AOT32MemoryArena& memory,
    std::unique_ptr<ObjC32HostRuntime> objcRuntime, ObjC32ABICatalog objcCatalog,
    Darwin32SyscallDispatcher* files, CAbi32Catalog cAbiCatalog, std::string guestBundlePath,
    std::string mainStoryboardName)
    : imports_(imports), memory_(memory), objcRuntime_(std::move(objcRuntime)),
      objcCatalog_(std::move(objcCatalog)), cAbiCatalog_(std::move(cAbiCatalog)), heap_(memory),
      audio_(memory, heap_), locale_(memory, heap_), cxxAbi_(memory, imports), stdlib_(memory),
      cAbiRecipes_(memory, heap_, files), coreGraphics_(memory), files_(files),
      guestBundlePath_(std::move(guestBundlePath)),
      mainStoryboardName_(std::move(mainStoryboardName)) {
    if (files_ != nullptr)
        stdio_ = std::make_unique<Legacy32GuestStdio>(memory_, heap_, *files_);
}

Legacy32PlatformRuntime::~Legacy32PlatformRuntime() {
    for (const auto& [handle, stream] : gzipStreams_) {
        (void)handle;
        if (stream != nullptr)
            ::gzclose(static_cast<gzFile>(stream));
    }
}

bool Legacy32PlatformRuntime::ownsTarget(uint32_t guestAddress) const {
    return imports_.ownsCallable(guestAddress) || guestAddress == kUIKitLifecycleContinuation ||
           guestAddress == kDispatchOnceContinuation ||
           guestAddress == kDispatchBlockContinuation ||
           guestAddress == kUIKitHostLifecycleContinuation ||
           guestAddress == kUIKitTableContinuation ||
           guestAddress == kPthreadThreadExitContinuation ||
           guestAddress == kModuleInitializerContinuation ||
           guestAddress == kExitCallbackContinuation ||
           guestAddress == kStdlibComparatorContinuation ||
           guestAddress == kAudioQueueCallbackContinuation ||
           guestAddress == kUIKitLayerContinuation ||
           guestAddress == kUIKitStoryboardContinuation ||
           guestAddress == kUIKitMainLoopContinuation ||
           guestAddress == kDeferredObjCCallbackContinuation ||
           guestAddress == kUIKitBlockContinuation ||
           guestAddress == kProcessEntryContinuation;
}

core::Status Legacy32PlatformRuntime::ensurePlatformDataPage(uint32_t guestAddress) {
    const size_t pageSize = memory_.hostPageSize();
    if (pageSize == 0 || pageSize > std::numeric_limits<uint32_t>::max()) {
        return core::Status::error(core::StatusCode::InternalError,
                                   "Legacy32 platform data requires a populated guest arena");
    }
    const uint32_t mask = static_cast<uint32_t>(pageSize - 1U);
    const uint32_t page = guestAddress & ~mask;
    if (platformDataPages_.contains(page))
        return core::Status::ok();
    auto status = memory_.mapDataRegion(page, static_cast<uint32_t>(pageSize),
                                        MemoryAccess::Read | MemoryAccess::Write);
    if (!status)
        return status;
    platformDataPages_.insert(page);
    return core::Status::ok();
}

std::optional<ObjC32MethodABI>
Legacy32PlatformRuntime::guestInstanceMethod(uint32_t guestObject, std::string_view selector) {
    if (guestObject == 0 || selector.empty() ||
        !memory_.validate(guestObject, sizeof(uint32_t), MemoryAccess::Read)) {
        return std::nullopt;
    }
    uint32_t classAddress = 0;
    if (!readGuestU32(memory_, guestObject, classAddress) || classAddress == 0) {
        return std::nullopt;
    }
    constexpr size_t kMaximumSuperclassDepth = 256U;
    for (size_t depth = 0; depth < kMaximumSuperclassDepth && classAddress != 0; ++depth) {
        if (const auto method = objcCatalog_.lookupGuest(classAddress, selector, false);
            method.has_value()) {
            return method;
        }
        if (imports_.find(classAddress) != nullptr ||
            !memory_.validate(classAddress, 2U * sizeof(uint32_t), MemoryAccess::Read)) {
            break;
        }
        uint32_t superclass = 0;
        if (!readGuestU32(memory_, classAddress + sizeof(uint32_t), superclass) ||
            superclass == classAddress) {
            break;
        }
        classAddress = superclass;
    }
    return std::nullopt;
}


std::optional<ObjC32MethodABI>
Legacy32PlatformRuntime::guestClassMethod(uint32_t guestClass, std::string_view selector) {
    if (guestClass == 0U || selector.empty())
        return std::nullopt;
    constexpr size_t kMaximumSuperclassDepth = 256U;
    uint32_t classAddress = guestClass;
    for (size_t depth = 0; depth < kMaximumSuperclassDepth && classAddress != 0U; ++depth) {
        if (const auto method = objcCatalog_.lookupGuest(classAddress, selector, true);
            method.has_value()) {
            return method;
        }
        if (imports_.find(classAddress) != nullptr ||
            !memory_.validate(classAddress, 2U * sizeof(uint32_t), MemoryAccess::Read)) {
            break;
        }
        uint32_t superclass = 0U;
        if (!readGuestU32(memory_, classAddress + sizeof(uint32_t), superclass) ||
            superclass == classAddress) {
            break;
        }
        classAddress = superclass;
    }
    return std::nullopt;
}

core::Status Legacy32PlatformRuntime::beginUIKitLayerOperation(uint32_t guestView, bool display,
                                                               Arm32State& state, bool& handled) {
    handled = false;
    const bool traceLayer = [] {
        const char* value = std::getenv("MOSAIC_UIKIT_TRACE");
        return value != nullptr && value[0] != '\0' && value[0] != '0';
    }();
    if (guestView == 0U || !memory_.validate(guestView, sizeof(uint32_t), MemoryAccess::Read))
        return core::Status::ok();

    if (const auto existing = guestViewLayers_.find(guestView); existing != guestViewLayers_.end()) {
        handled = true;
        if (!display) {
            state.r[0] = existing->second;
            return core::Status::ok();
        }
        UIKitLayerContext context;
        context.returnState = state;
        context.viewObject = guestView;
        context.layerObject = existing->second;
        context.display = true;
        context.stage = UIKitLayerContext::Stage::Display;
        uikitLayerStack_.push_back(context);
        return scheduleUIKitLayerDisplay(state);
    }

    uint32_t guestClass = 0U;
    auto status = readGuestU32(memory_, guestView, guestClass);
    if (!status || guestClass == 0U)
        return status;
    const auto layerClass = guestClassMethod(guestClass, "layerClass");
    if (traceLayer) {
        const auto className = objcCatalog_.guestClassName(guestClass);
        std::fprintf(stderr, "[legacy32-uikit-layer] view=%08x class=%08x name=%s display=%d layerClass=%s\n",
                     guestView, guestClass, className.has_value() ? className->c_str() : "?",
                     display ? 1 : 0, layerClass.has_value() ? "guest" : "default");
    }
    if (!layerClass.has_value())
        return core::Status::ok();
    if (layerClass->guestIMP == 0U || layerClass->guestSelectorAddress == 0U) {
        return core::Status::error(core::StatusCode::IntegrityFailure,
                                   "Legacy32 UIKit +layerClass method is incomplete");
    }

    UIKitLayerContext context;
    context.returnState = state;
    context.viewObject = guestView;
    context.display = display;
    context.stage = UIKitLayerContext::Stage::LayerClass;
    uikitLayerStack_.push_back(context);

    state.r[0] = guestClass;
    state.r[1] = layerClass->guestSelectorAddress;
    state.r[2] = state.r[3] = 0U;
    state.lr = kUIKitLayerContinuation;
    pendingGuestTransfer_ = AOT32GuestTransfer{layerClass->guestIMP};
    if (traceLayer)
        std::fprintf(stderr, "[legacy32-uikit-layer] schedule +layerClass imp=%08x sel=%08x cont=%08x\n",
                     layerClass->guestIMP, layerClass->guestSelectorAddress,
                     kUIKitLayerContinuation);
    handled = true;
    return core::Status::ok();
}

core::Status Legacy32PlatformRuntime::scheduleUIKitLayerDisplay(Arm32State& state) {
    if (uikitLayerStack_.empty()) {
        return core::Status::error(core::StatusCode::IntegrityFailure,
                                   "Legacy32 UIKit layer display has no active context");
    }
    auto& context = uikitLayerStack_.back();
    const auto displayMethod = guestInstanceMethod(context.layerObject, "display");
    if (!displayMethod.has_value()) {
        const Arm32State returnState = context.returnState;
        const bool returnsLayer = !context.display;
        const uint32_t layer = context.layerObject;
        uikitLayerStack_.pop_back();
        state = returnState;
        if (returnsLayer)
            state.r[0] = layer;
        return core::Status::ok();
    }
    if (displayMethod->guestIMP == 0U || displayMethod->guestSelectorAddress == 0U) {
        return core::Status::error(core::StatusCode::IntegrityFailure,
                                   "Legacy32 UIKit layer -display method is incomplete");
    }
    context.stage = UIKitLayerContext::Stage::Display;
    state.r[0] = context.layerObject;
    state.r[1] = displayMethod->guestSelectorAddress;
    state.r[2] = state.r[3] = 0U;
    state.lr = kUIKitLayerContinuation;
    pendingGuestTransfer_ = AOT32GuestTransfer{displayMethod->guestIMP};
    return core::Status::ok();
}

core::Status Legacy32PlatformRuntime::continueUIKitLayerOperation(Arm32State& state) {
    if (uikitLayerStack_.empty()) {
        return core::Status::error(core::StatusCode::IntegrityFailure,
                                   "Legacy32 UIKit layer continuation has no active context");
    }
    auto& context = uikitLayerStack_.back();
    if (context.stage == UIKitLayerContext::Stage::LayerClass) {
        const uint32_t layerClass = state.r[0];
        if (const char* trace = std::getenv("MOSAIC_UIKIT_TRACE"); trace && trace[0] && trace[0] != '0')
            std::fprintf(stderr, "[legacy32-uikit-layer] +layerClass returned %08x\n", layerClass);
        if (!objcCatalog_.isGuestClass(layerClass)) {
            return unsupported("Legacy32 UIKit +layerClass returned a non-guest layer class");
        }
        uint32_t instanceSize = 0U;
        auto status = guestClassInstanceSize(memory_, layerClass, instanceSize);
        if (!status)
            return status;
        uint32_t layerObject = 0U;
        status = heap_.allocateZeroed(1U, instanceSize, layerObject);
        if (!status)
            return status;
        status = writeGuestU32(memory_, layerObject, layerClass);
        if (!status)
            return status;
        context.layerObject = layerObject;
        const auto initMethod = guestInstanceMethod(layerObject, "init");
        if (initMethod.has_value()) {
            if (initMethod->guestIMP == 0U || initMethod->guestSelectorAddress == 0U) {
                return core::Status::error(core::StatusCode::IntegrityFailure,
                                           "Legacy32 UIKit custom layer -init is incomplete");
            }
            context.stage = UIKitLayerContext::Stage::Init;
            state.r[0] = layerObject;
            state.r[1] = initMethod->guestSelectorAddress;
            state.r[2] = state.r[3] = 0U;
            state.lr = kUIKitLayerContinuation;
            pendingGuestTransfer_ = AOT32GuestTransfer{initMethod->guestIMP};
            return core::Status::ok();
        }
        guestViewLayers_[context.viewObject] = layerObject;
        guestLayerViews_[layerObject] = context.viewObject;
    } else if (context.stage == UIKitLayerContext::Stage::Init) {
        if (const char* trace = std::getenv("MOSAIC_UIKIT_TRACE"); trace && trace[0] && trace[0] != '0')
            std::fprintf(stderr, "[legacy32-uikit-layer] -init returned %08x\n", state.r[0]);
        if (state.r[0] != 0U)
            context.layerObject = state.r[0];
        guestViewLayers_[context.viewObject] = context.layerObject;
        guestLayerViews_[context.layerObject] = context.viewObject;
    } else {
        const Arm32State returnState = context.returnState;
        uikitLayerStack_.pop_back();
        state = returnState;
        return core::Status::ok();
    }

    if (context.display)
        return scheduleUIKitLayerDisplay(state);
    const Arm32State returnState = context.returnState;
    const uint32_t layer = context.layerObject;
    uikitLayerStack_.pop_back();
    state = returnState;
    state.r[0] = layer;
    return core::Status::ok();
}

core::Status Legacy32PlatformRuntime::presentGuestLayerContents(uint32_t guestLayer,
                                                                uint32_t guestImage) {
    if (const char* trace = std::getenv("MOSAIC_UIKIT_TRACE"); trace && trace[0] && trace[0] != '0')
        std::fprintf(stderr, "[legacy32-uikit-layer] setContents layer=%08x image=%08x\n", guestLayer, guestImage);
    const auto viewIt = guestLayerViews_.find(guestLayer);
    if (viewIt == guestLayerViews_.end())
        return unsupported("Legacy32 CALayer contents has no owning guest view");

    Legacy32CoreGraphicsSurface surface;
    auto status = coreGraphics_.snapshotImage(guestImage, surface);
    if (!status) return status;
    if (surface.bytes.empty() || surface.width == 0U || surface.height == 0U)
        return invalid("Legacy32 CoreGraphics produced an empty layer surface");

    if (const char* trace = std::getenv("MOSAIC_UIKIT_TRACE");
        trace != nullptr && trace[0] != '\0' && trace[0] != '0') {
        uint32_t checksum = 2166136261u;
        for (const uint8_t byte : surface.bytes) checksum = (checksum ^ byte) * 16777619u;
        std::fprintf(stderr,
                     "[legacy32-uikit-layer] surface size=%ux%u row=%u bytes=%zu format=%u crc=%08x\n",
                     surface.width, surface.height, surface.bytesPerRow, surface.bytes.size(),
                     static_cast<unsigned>(surface.format), checksum);
    }

    uintptr_t hostView = 0U;
    ObjC32ProxyKind kind = ObjC32ProxyKind::Object;
    status = resolveReceiver(viewIt->second, hostView, kind);
    if (!status) return status;
    if (kind != ObjC32ProxyKind::Object || hostView == 0U || !objcRuntime_)
        return unsupported("Legacy32 bitmap owner has no host UIKit shadow");
    const auto format = surface.format == Legacy32CoreGraphicsPixelFormat::XRGB1555LE
                            ? ObjC32HostPixelFormat::XRGB1555LE
                            : ObjC32HostPixelFormat::RGBA8888;
    return objcRuntime_->presentBitmap(hostView, surface.bytes, surface.width, surface.height,
                                       surface.bytesPerRow, format);
}

core::Status Legacy32PlatformRuntime::schedulePendingUIKitLifecycle(Arm32State& state,
                                                                    bool createContext,
                                                                    bool& scheduled) {
    scheduled = false;
    if (!objcRuntime_)
        return core::Status::ok();

    ObjC32HostLifecycleRequest request;
    while (objcRuntime_->consumeLifecycleRequest(request)) {
        const auto releaseRequestArguments = [&]() {
            if (request.hostArgument != 0U) {
                objcRuntime_->releaseLifecycleArgument(request.hostArgument);
                request.hostArgument = 0U;
            }
            if (request.hostArgument2 != 0U) {
                objcRuntime_->releaseLifecycleArgument(request.hostArgument2);
                request.hostArgument2 = 0U;
            }
        };
        const auto method = guestInstanceMethod(request.guestObject, request.selector);
        if (!method.has_value()) {
            releaseRequestArguments();
            continue;
        }
        if (method->guestIMP == 0 || method->guestSelectorAddress == 0) {
            releaseRequestArguments();
            return core::Status::error(core::StatusCode::IntegrityFailure,
                                       "Legacy32 UIKit lifecycle method is incomplete");
        }
        if (createContext) {
            uikitLifecycleCallbackStack_.push_back(
                {state.lr, state.r[0], state.r[1], state.r[2], state.r[3], 0U, 0U});
        } else if (uikitLifecycleCallbackStack_.empty()) {
            releaseRequestArguments();
            return core::Status::error(core::StatusCode::IntegrityFailure,
                                       "Legacy32 UIKit lifecycle continuation has no context");
        }
        state.r[0] = request.guestObject;
        state.r[1] = method->guestSelectorAddress;
        state.r[2] = 0U;
        if (request.hostArgument != 0U) {
            auto argumentStatus =
                proxyForHost(request.hostArgument, ObjC32ProxyKind::Object, state.r[2]);
            if (!argumentStatus) {
                releaseRequestArguments();
                return argumentStatus;
            }
            uikitLifecycleCallbackStack_.back().retainedHostArgument = request.hostArgument;
            request.hostArgument = 0U;
        }
        state.r[3] = 0U;
        if (request.hostArgument2 != 0U) {
            auto argumentStatus =
                proxyForHost(request.hostArgument2, ObjC32ProxyKind::Object, state.r[3]);
            if (!argumentStatus) {
                releaseRequestArguments();
                return argumentStatus;
            }
            uikitLifecycleCallbackStack_.back().retainedHostArgument2 = request.hostArgument2;
            request.hostArgument2 = 0U;
        }
        state.lr = kUIKitHostLifecycleContinuation;
        pendingGuestTransfer_ = AOT32GuestTransfer{method->guestIMP};
        scheduled = true;
        return core::Status::ok();
    }
    return core::Status::ok();
}

core::Status Legacy32PlatformRuntime::schedulePendingUIKitBlock(Arm32State& state,
                                                                  bool createContext,
                                                                  bool& scheduled) {
    scheduled = false;
    if (!objcRuntime_)
        return core::Status::ok();

    ObjC32HostBlockRequest request;
    if (!objcRuntime_->consumeBlockRequest(request))
        return core::Status::ok();
    if (request.guestBlock == 0U)
        return invalid("Legacy32 UIKit block callback has a null block");
    auto status = memory_.validate(request.guestBlock, 5U * sizeof(uint32_t), MemoryAccess::Read);
    if (!status)
        return invalid("Legacy32 UIKit block callback references stale block storage");
    uint32_t invoke = 0U;
    status = readGuestU32(memory_, request.guestBlock + 3U * sizeof(uint32_t), invoke);
    if (!status)
        return status;
    if (invoke == 0U || !memory_.validate(invoke & ~uint32_t{1U}, 2U, MemoryAccess::Execute))
        return invalid("Legacy32 UIKit block callback has no executable invoke target");

    if (createContext) {
        uikitBlockCallbackStack_.push_back(
            {state.lr, state.r[0], state.r[1], state.r[2], state.r[3]});
    } else if (uikitBlockCallbackStack_.empty()) {
        return core::Status::error(core::StatusCode::IntegrityFailure,
                                   "Legacy32 UIKit block callback has no active context");
    }

    state.r[0] = request.guestBlock;
    state.r[1] = request.guestArgument;
    state.r[2] = state.r[3] = 0U;
    state.lr = kUIKitBlockContinuation;
    pendingGuestTransfer_ = AOT32GuestTransfer{invoke};
    scheduled = true;
    if (const char* trace = std::getenv("MOSAIC_UIKIT_TRACE");
        trace != nullptr && trace[0] != '\0' && trace[0] != '0') {
        std::fprintf(stderr,
                     "[legacy32-uikit-input] schedule block=%08x arg=%08x invoke=%08x\n",
                     request.guestBlock, request.guestArgument, invoke);
    }
    return core::Status::ok();
}

core::Status Legacy32PlatformRuntime::scheduleUIKitTableCallback(Arm32State& state) {
    if (uikitTableReloadStack_.empty())
        return core::Status::error(core::StatusCode::IntegrityFailure,
                                   "Legacy32 UIKit table callback has no active context");
    auto& context = uikitTableReloadStack_.back();
    constexpr std::string_view sectionsSelector = "numberOfSectionsInTableView:";
    constexpr std::string_view rowsSelector = "tableView:numberOfRowsInSection:";
    constexpr std::string_view cellSelector = "tableView:cellForRowAtIndexPath:";

    std::string_view selector;
    switch (context.stage) {
    case UIKitTableReloadContext::Stage::Sections:
        selector = sectionsSelector;
        break;
    case UIKitTableReloadContext::Stage::Rows:
        selector = rowsSelector;
        break;
    case UIKitTableReloadContext::Stage::Cell:
        selector = cellSelector;
        break;
    }

    auto method = guestInstanceMethod(context.dataSourceGuestObject, selector);
    if (!method.has_value()) {
        if (context.stage == UIKitTableReloadContext::Stage::Sections) {
            context.sectionCount = 1;
            context.section = 0;
            context.stage = UIKitTableReloadContext::Stage::Rows;
            return scheduleUIKitTableCallback(state);
        }
        return core::Status::error(core::StatusCode::IntegrityFailure,
                                   std::string("Legacy32 UITableView data source is missing ") +
                                       std::string(selector));
    }
    if (method->guestIMP == 0 || method->guestSelectorAddress == 0) {
        return core::Status::error(core::StatusCode::IntegrityFailure,
                                   "Legacy32 UITableView data-source method is incomplete");
    }

    state.r[0] = context.dataSourceGuestObject;
    state.r[1] = method->guestSelectorAddress;
    state.r[2] = context.tableGuestObject;
    if (context.stage == UIKitTableReloadContext::Stage::Rows) {
        state.r[3] = context.section;
    } else if (context.stage == UIKitTableReloadContext::Stage::Cell) {
        if (!objcRuntime_)
            return unsupported("Legacy32 UITableView callback requires Objective-C runtime");
        uintptr_t hostIndexPath = 0;
        auto status =
            objcRuntime_->createTableIndexPath(context.row, context.section, hostIndexPath);
        if (!status)
            return status;
        uint32_t guestIndexPath = 0;
        status = proxyForHost(hostIndexPath, ObjC32ProxyKind::Object, guestIndexPath);
        if (!status)
            return status;
        state.r[3] = guestIndexPath;
    }
    state.lr = kUIKitTableContinuation;
    pendingGuestTransfer_ = AOT32GuestTransfer{method->guestIMP};
    return core::Status::ok();
}

core::Status Legacy32PlatformRuntime::schedulePendingUIKitTableReload(Arm32State& state,
                                                                      bool createContext,
                                                                      bool& scheduled) {
    scheduled = false;
    if (!objcRuntime_)
        return core::Status::ok();
    ObjC32HostTableReloadRequest request;
    if (!objcRuntime_->consumeTableReloadRequest(request))
        return core::Status::ok();
    if (request.tableGuestObject == 0 || request.dataSourceGuestObject == 0) {
        return core::Status::error(core::StatusCode::IntegrityFailure,
                                   "Legacy32 UITableView reload request is incomplete");
    }
    if (!createContext) {
        return core::Status::error(core::StatusCode::IntegrityFailure,
                                   "Legacy32 UITableView reload cannot reuse callback context");
    }
    UIKitTableReloadContext context;
    context.returnAddress = state.lr;
    context.resultR0 = state.r[0];
    context.resultR1 = state.r[1];
    context.tableGuestObject = request.tableGuestObject;
    context.dataSourceGuestObject = request.dataSourceGuestObject;
    context.stage = UIKitTableReloadContext::Stage::Sections;
    uikitTableReloadStack_.push_back(context);
    auto status = scheduleUIKitTableCallback(state);
    if (!status) {
        uikitTableReloadStack_.pop_back();
        return status;
    }
    scheduled = true;
    return core::Status::ok();
}

core::Status Legacy32PlatformRuntime::initializePlatformData() {
    for (const auto& entry : imports_.entries()) {
        if (entry.kind != Dyld32PlatformImportKind::Data)
            continue;
        const std::string_view symbol = canonicalSymbol(entry.symbolName);
        auto status = ensurePlatformDataPage(entry.guestAddress);
        if (!status)
            return status;

        if (symbol == "stack_chk_guard") {
            const uint32_t guard = 0x6d5a0000U ^ entry.guestAddress ^
                                   static_cast<uint32_t>(reinterpret_cast<uintptr_t>(this));
            status = writeGuestU32(memory_, entry.guestAddress, guard);
            if (!status)
                return status;
            continue;
        }
        if (symbol == "UIBackgroundTaskInvalid") {
            status = writeGuestU32(memory_, entry.guestAddress, 0xffffffffU);
            if (!status)
                return status;
            continue;
        }
        if (symbol == "stdinp" || symbol == "stdoutp" || symbol == "stderrp") {
            if (stdio_ == nullptr)
                return unsupported("Legacy32 standard FILE globals require the guest stdio runtime");
            const int guestFd = symbol == "stdinp" ? 0 : (symbol == "stdoutp" ? 1 : 2);
            uint32_t streamHandle = 0U;
            status = stdio_->ensureStandardStream(guestFd, streamHandle);
            if (!status)
                return status;
            status = writeGuestU32(memory_, entry.guestAddress, streamHandle);
            if (!status)
                return status;
            continue;
        }
        if (symbol == "UITableViewAutomaticDimension") {
            const float automatic = -1.0f;
            std::array<uint8_t, sizeof(automatic)> bytes{};
            std::memcpy(bytes.data(), &automatic, sizeof(automatic));
            status = memory_.write(entry.guestAddress, bytes);
            if (!status)
                return status;
            continue;
        }
        if (symbol == "CGRectZero" || symbol == "CGSizeZero" || symbol == "UIEdgeInsetsZero") {
            const size_t bytesToClear = symbol == "CGSizeZero" ? 8U : 16U;
            std::array<uint8_t, 16> zero{};
            status = memory_.write(entry.guestAddress,
                                   std::span<const uint8_t>(zero).first(bytesToClear));
            if (!status)
                return status;
            continue;
        }

        if (Legacy32BlockRuntime::isConcreteIdentity(symbol)) {
            // The symbol address itself is the Blocks ABI identity. Keep its
            // backing storage opaque instead of synthesizing a Foundation object.
            continue;
        }

        // NSString-valued framework constants conventionally use the exported
        // symbol name as their value. Expose a normal host NSString through the
        // existing generation-local guest proxy registry.
        uintptr_t hostString = 0;
        status = objcRuntime_->createString(symbol, hostString);
        if (!status)
            return status;
        uint32_t guestString = 0;
        status = proxyForHost(hostString, ObjC32ProxyKind::Object, guestString);
        if (!status)
            return status;
        status = writeGuestU32(memory_, entry.guestAddress, guestString);
        if (!status)
            return status;
    }
    return core::Status::ok();
}

bool Legacy32PlatformRuntime::consumeGuestTransfer(AOT32GuestTransfer& transfer) {
    transfer = {};
    if (!pendingGuestTransfer_.has_value())
        return false;
    transfer = *pendingGuestTransfer_;
    if (const char* trace = std::getenv("MOSAIC_UIKIT_TRACE"); trace && trace[0] && trace[0] != '0') {
        if (!uikitLayerStack_.empty())
            std::fprintf(stderr, "[legacy32-uikit-layer] consume transfer target=%08x stage=%u\n",
                         transfer.targetAddress,
                         static_cast<unsigned>(uikitLayerStack_.back().stage));
    }
    pendingGuestTransfer_.reset();
    return true;
}

bool Legacy32PlatformRuntime::consumeProcessExit(AOT32ProcessExit& processExit) {
    processExit = {};
    if (!pendingProcessExit_.has_value())
        return false;
    processExit.exitCode = *pendingProcessExit_;
    pendingProcessExit_.reset();
    return true;
}

void Legacy32PlatformRuntime::installProcessEntryReturn(Arm32State& state) const noexcept {
    state.lr = kProcessEntryContinuation;
}

core::Status Legacy32PlatformRuntime::beginModuleInitializers(
    Arm32State& state, std::span<const uint32_t> encodedTargets,
    const std::array<uint32_t, 4>& arguments) {
    if (moduleInitializerContext_.has_value()) {
        return core::Status::error(core::StatusCode::IntegrityFailure,
                                   "Legacy32 module initializer sequence is already active");
    }
    if (encodedTargets.empty()) return core::Status::ok();
    for (const uint32_t target : encodedTargets) {
        if ((target & ~uint32_t{1U}) == 0U) {
            return invalid("Legacy32 module initializer sequence contains a null target");
        }
    }

    ModuleInitializerContext context;
    context.processEntryState = state;
    context.arguments = arguments;
    context.encodedTargets.assign(encodedTargets.begin(), encodedTargets.end());
    context.nextIndex = 1U;
    moduleInitializerContext_ = std::move(context);

    const uint32_t first = moduleInitializerContext_->encodedTargets.front();
    state = moduleInitializerContext_->processEntryState;
    for (size_t index = 0; index < arguments.size(); ++index)
        state.r[index] = arguments[index];
    state.lr = kModuleInitializerContinuation;
    state.pc = first & ~uint32_t{1U};
    state.setThumb((first & 1U) != 0U);
    return core::Status::ok();
}

core::Status Legacy32PlatformRuntime::invoke(uint32_t guestAddress, Arm32State& state) {
    pendingGuestTransfer_.reset();
    if (guestAddress == kUIKitLifecycleContinuation || guestAddress == kDispatchOnceContinuation ||
        guestAddress == kDispatchBlockContinuation ||
        guestAddress == kUIKitHostLifecycleContinuation ||
        guestAddress == kUIKitTableContinuation ||
        guestAddress == kPthreadThreadExitContinuation ||
        guestAddress == kModuleInitializerContinuation ||
        guestAddress == kExitCallbackContinuation ||
        guestAddress == kStdlibComparatorContinuation ||
        guestAddress == kAudioQueueCallbackContinuation ||
        guestAddress == kUIKitLayerContinuation ||
        guestAddress == kUIKitStoryboardContinuation ||
        guestAddress == kUIKitMainLoopContinuation ||
        guestAddress == kDeferredObjCCallbackContinuation ||
        guestAddress == kUIKitBlockContinuation ||
        guestAddress == kProcessEntryContinuation) {
        return invokeRuntimeContinuation(guestAddress, state);
    }
    const auto* entry = imports_.find(guestAddress);
    if (entry == nullptr)
        return unsupported("Legacy32 external target is not a registered platform import");
    const std::string_view symbol = canonicalSymbol(entry->symbolName);
    if (!uikitLayerStack_.empty()) {
        if (const char* trace = std::getenv("MOSAIC_UIKIT_TRACE");
            trace != nullptr && trace[0] != '\0' && trace[0] != '0') {
            std::fprintf(stderr, "[legacy32-uikit-layer] import=%.*s stage=%u lr=%08x\n",
                         static_cast<int>(symbol.size()), symbol.data(),
                         static_cast<unsigned>(uikitLayerStack_.back().stage), state.lr);
        }
    }
    if (const char* trace = std::getenv("MOSAIC_LEGACY32_TRACE");
        trace != nullptr && trace[0] != '\0' && trace[0] != '0') {
        std::fprintf(stderr,
                     "[legacy32] %.*s r0=%08x r1=%08x r2=%08x r3=%08x sp=%08x lr=%08x pc=%08x\n",
                     static_cast<int>(symbol.size()), symbol.data(), state.r[0], state.r[1],
                     state.r[2], state.r[3], state.sp, state.lr, state.pc);
    }

    core::Status status;
    if (symbol.starts_with("objc_") || symbol.starts_with("sel_") || symbol == "class_getName") {
        status = invokeObjectiveC(symbol, state);
    } else if (symbol == "NSStringFromClass" || symbol == "NSClassFromString" ||
               symbol == "NSStringFromSelector" || symbol == "NSSelectorFromString" ||
               symbol == "NSSetUncaughtExceptionHandler" || symbol == "NSTemporaryDirectory" ||
               symbol == "NSSearchPathForDirectoriesInDomains" || symbol == "NSLog") {
        status = invokeFoundation(symbol, state);
    } else if (symbol == "UIApplicationMain" || symbol.starts_with("UIGraphics") ||
               symbol == "UIImagePNGRepresentation" || symbol == "UIImageJPEGRepresentation" ||
               symbol == "UIRectFill") {
        status = invokeUIKit(symbol, state);
    } else {
        status = invokeLibSystem(symbol, state);
    }
    if (status) {
        // Keep host presentation responsive while long-running guests remain inside
        // the cooperative runtime. Pumping is bounded and rate-limited so UI work
        // cannot starve the emulated CPU or turn every import into an AppKit call.
        const uint64_t now = monotonicMicros();
        if (now >= nextHostUIPumpMicros_) {
            MosaicUIKitPresenterPumpEvents();
            nextHostUIPumpMicros_ = now + 8000U;
        }

        // Host asynchronous services never execute ARM32 directly. Opportunistically
        // deliver completed work only at an already-safe guest/runtime boundary.
        if (!pendingGuestTransfer_.has_value() && uikitLayerStack_.empty()) {
            bool scheduled = false;
            auto callbackStatus = schedulePendingUIKitLifecycle(state, true, scheduled);
            if (!callbackStatus) return callbackStatus;
            if (!scheduled) {
                callbackStatus = schedulePendingUIKitTableReload(state, true, scheduled);
                if (!callbackStatus) return callbackStatus;
            }
            if (!scheduled) {
                callbackStatus = schedulePendingUIKitBlock(state, true, scheduled);
                if (!callbackStatus) return callbackStatus;
            }
            if (!scheduled) {
                callbackStatus = schedulePendingAudioQueueCallback(state);
                if (!callbackStatus) return callbackStatus;
            }
        }
        return status;
    }

    std::string message = "Legacy32 platform import ";
    message.append(symbol);
    message.append(": ");
    message.append(status.message);
    return core::Status::error(status.code, message);
}

core::Status Legacy32PlatformRuntime::proxyForHost(uintptr_t hostValue, ObjC32ProxyKind kind,
                                                   uint32_t& guestValue) {
    guestValue = 0;
    if (hostValue == 0)
        return core::Status::ok();
    if (const auto existing = proxies_.byHost(hostValue, kind); existing.has_value()) {
        guestValue = existing->guest;
        if (kind == ObjC32ProxyKind::Object && objcRuntime_)
            objcRuntime_->bindGuestObject(hostValue, guestValue);
        return core::Status::ok();
    }
    if (nextProxy_ >= kProxyEndExclusive) {
        return core::Status::error(core::StatusCode::ResourceExhausted,
                                   "Legacy32 Objective-C proxy token range is exhausted");
    }
    guestValue = nextProxy_;
    nextProxy_ += 4U;
    auto status = proxies_.bind(guestValue, hostValue, kind);
    if (!status)
        return status;
    if (kind == ObjC32ProxyKind::Object && objcRuntime_)
        objcRuntime_->bindGuestObject(hostValue, guestValue);
    return core::Status::ok();
}

core::Status Legacy32PlatformRuntime::proxyOpaquePointer(uintptr_t hostValue,
                                                               uint32_t& guestValue) {
    guestValue = 0U;
    if (hostValue == 0U)
        return core::Status::ok();
    if (const auto existing = opaquePointersByHost_.find(hostValue);
        existing != opaquePointersByHost_.end()) {
        guestValue = existing->second;
        return core::Status::ok();
    }
    if (nextOpaquePointer_ >= kOpaquePointerEndExclusive) {
        return core::Status::error(core::StatusCode::ResourceExhausted,
                                   "Legacy32 opaque-pointer token range is exhausted");
    }
    guestValue = nextOpaquePointer_;
    nextOpaquePointer_ += 4U;
    opaquePointersByGuest_.emplace(guestValue, hostValue);
    opaquePointersByHost_.emplace(hostValue, guestValue);
    return core::Status::ok();
}

std::optional<uintptr_t> Legacy32PlatformRuntime::resolveOpaquePointer(uint32_t guestValue) const {
    const auto found = opaquePointersByGuest_.find(guestValue);
    if (found == opaquePointersByGuest_.end())
        return std::nullopt;
    return found->second;
}

core::Status Legacy32PlatformRuntime::resolveReceiver(uint32_t guestValue, uintptr_t& hostValue,
                                                      ObjC32ProxyKind& kind) {
    hostValue = 0;
    kind = ObjC32ProxyKind::Object;
    if (guestValue == 0)
        return core::Status::ok();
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
            hostValue =
                objcRuntime_->resolveMetaClass(imported->symbolName.substr(metaPrefix.size()));
            kind = ObjC32ProxyKind::Class;
        }
        if (hostValue != 0)
            return core::Status::ok();
        if (imported->symbolName.starts_with(classPrefix) ||
            imported->symbolName.starts_with(metaPrefix)) {
            return unsupported(
                std::string("Legacy32 host has no compatibility Objective-C class for ") +
                imported->symbolName);
        }
    }
    if (memory_.validate(guestValue, sizeof(uint32_t), MemoryAccess::Read)) {
        std::string constantString;
        if (guestStringValue(guestValue, constantString)) {
            uintptr_t stringObject = 0;
            auto status = objcRuntime_->createString(constantString, stringObject);
            if (!status)
                return status;
            hostValue = stringObject;
            kind = ObjC32ProxyKind::Object;
            return core::Status::ok();
        }

        const bool guestClassObject = objcCatalog_.isGuestClass(guestValue);
        uint32_t classAddress = guestValue;
        if (!guestClassObject) {
            auto status = readGuestU32(memory_, guestValue, classAddress);
            if (!status)
                return status;
        }

        constexpr std::string_view classPrefix = "_OBJC_CLASS_$_";
        constexpr size_t kMaximumSuperclassDepth = 256U;
        for (size_t depth = 0; depth < kMaximumSuperclassDepth && classAddress != 0; ++depth) {
            if (const auto* imported = imports_.find(classAddress);
                imported != nullptr && imported->symbolName.starts_with(classPrefix)) {
                const std::string platformClassName =
                    imported->symbolName.substr(classPrefix.size());
                const uintptr_t hostClass = objcRuntime_->resolveClass(platformClassName);
                if (hostClass == 0) {
                    return unsupported(
                        std::string("Legacy32 host has no compatibility Objective-C class for ") +
                        imported->symbolName);
                }
                if (guestClassObject) {
                    hostValue = hostClass;
                    kind = ObjC32ProxyKind::Class;
                    return core::Status::ok();
                }

                ObjC32HostMethod allocMethod;
                auto status = objcRuntime_->describeMethod(hostClass, "alloc", true, allocMethod);
                if (!status)
                    return status;
                ObjC32HostResult allocated;
                status = objcRuntime_->invoke(hostClass, allocMethod, {}, allocated);
                if (!status)
                    return status;
                uintptr_t object = static_cast<uintptr_t>(decodeUnsigned(allocated.bytes));
                if (object == 0)
                    return unsupported("Legacy32 UIKit host shadow allocation returned nil");

                ObjC32HostMethod initMethod;
                status = objcRuntime_->describeMethod(object, "init", false, initMethod);
                if (status) {
                    ObjC32HostResult initialized;
                    status = objcRuntime_->invoke(object, initMethod, {}, initialized);
                    if (!status)
                        return status;
                    const uintptr_t initializedObject =
                        static_cast<uintptr_t>(decodeUnsigned(initialized.bytes));
                    if (initializedObject != 0)
                        object = initializedObject;
                }

                status = proxies_.bind(guestValue, object, ObjC32ProxyKind::Object);
                if (!status)
                    return status;
                objcRuntime_->bindGuestObject(object, guestValue);
                hostValue = object;
                kind = ObjC32ProxyKind::Object;
                return core::Status::ok();
            }
            if (!memory_.validate(classAddress, 2U * sizeof(uint32_t), MemoryAccess::Read))
                break;
            uint32_t superclass = 0;
            auto status = readGuestU32(memory_, classAddress + sizeof(uint32_t), superclass);
            if (!status)
                return status;
            if (superclass == classAddress)
                break;
            classAddress = superclass;
        }
        return unsupported(
            "Legacy32 guest-owned Objective-C value has no bridgeable platform superclass");
    }
    return invalid(
        "Legacy32 Objective-C receiver is neither a proxy nor a registered class import");
}

core::Status Legacy32PlatformRuntime::resolveSelectorName(uint32_t guestValue, std::string& name) {
    name.clear();
    if (guestValue == 0)
        return invalid("Legacy32 Objective-C selector is null");
    if (const auto proxy = proxies_.byGuest(guestValue); proxy.has_value()) {
        if (proxy->kind != ObjC32ProxyKind::Selector || !objcRuntime_)
            return invalid("Legacy32 selector proxy has the wrong kind");
        return objcRuntime_->selectorName(proxy->host, name);
    }
    auto status = memory_.readCString(guestValue, 16U * 1024U, name);
    if (status)
        return status;
    std::array<uint8_t, 4> pointerBytes{};
    status = memory_.read(guestValue, pointerBytes);
    if (!status)
        return invalid("Legacy32 selector is not readable guest metadata");
    const uint32_t pointer = static_cast<uint32_t>(decodeUnsigned(pointerBytes));
    return memory_.readCString(pointer, 16U * 1024U, name);
}

core::Status Legacy32PlatformRuntime::guestStringValue(uint32_t guestValue, std::string& value) {
    value.clear();
    if (guestValue == 0)
        return core::Status::ok();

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
    if (!status)
        return status;
    const uint32_t isa =
        static_cast<uint32_t>(decodeUnsigned(std::span<const uint8_t>(words).subspan(0, 4)));
    const auto* import = imports_.find(isa);
    if (import == nullptr ||
        canonicalSymbol(import->symbolName) != "CFConstantStringClassReference")
        return invalid("Legacy32 guest object is not a constant NSString");
    const uint32_t flags =
        static_cast<uint32_t>(decodeUnsigned(std::span<const uint8_t>(words).subspan(4, 4)));
    const uint32_t bytesAddress =
        static_cast<uint32_t>(decodeUnsigned(std::span<const uint8_t>(words).subspan(8, 4)));
    const uint32_t length =
        static_cast<uint32_t>(decodeUnsigned(std::span<const uint8_t>(words).subspan(12, 4)));
    if (length > kMaximumCString)
        return invalid("Legacy32 constant NSString exceeds safety limit");
    if (length == 0)
        return core::Status::ok();

    constexpr uint32_t kUnicodeFlag = 0x10U;
    if ((flags & kUnicodeFlag) == 0U) {
        status = memory_.validate(bytesAddress, length, MemoryAccess::Read);
        if (!status)
            return status;
        std::vector<uint8_t> bytes(length);
        status = memory_.read(bytesAddress, bytes);
        if (!status)
            return status;
        value.assign(reinterpret_cast<const char*>(bytes.data()), bytes.size());
        return core::Status::ok();
    }

    const uint64_t byteCount64 = static_cast<uint64_t>(length) * sizeof(uint16_t);
    if (byteCount64 > kMaximumCString || byteCount64 > std::numeric_limits<size_t>::max())
        return invalid("Legacy32 Unicode constant NSString exceeds safety limit");
    const size_t byteCount = static_cast<size_t>(byteCount64);
    status = memory_.validate(bytesAddress, byteCount, MemoryAccess::Read);
    if (!status)
        return status;
    std::vector<uint8_t> bytes(byteCount);
    status = memory_.read(bytesAddress, bytes);
    if (!status)
        return status;
    value.reserve(length);
    for (size_t index = 0; index < length; ++index) {
        const uint16_t first =
            static_cast<uint16_t>(bytes[index * 2U]) |
            static_cast<uint16_t>(static_cast<uint16_t>(bytes[index * 2U + 1U]) << 8U);
        uint32_t codePoint = first;
        if (first >= 0xd800U && first <= 0xdbffU) {
            if (++index >= length)
                return invalid("Legacy32 UTF-16 string ends with a high surrogate");
            const uint16_t second =
                static_cast<uint16_t>(bytes[index * 2U]) |
                static_cast<uint16_t>(static_cast<uint16_t>(bytes[index * 2U + 1U]) << 8U);
            if (second < 0xdc00U || second > 0xdfffU)
                return invalid("Legacy32 UTF-16 string has an invalid surrogate pair");
            codePoint = 0x10000U + ((static_cast<uint32_t>(first) - 0xd800U) << 10U) +
                        (static_cast<uint32_t>(second) - 0xdc00U);
        } else if (first >= 0xdc00U && first <= 0xdfffU) {
            return invalid("Legacy32 UTF-16 string contains an unpaired low surrogate");
        }
        status = appendUTF8(codePoint, value);
        if (!status)
            return status;
    }
    return core::Status::ok();
}

core::Status Legacy32PlatformRuntime::formatGuestVariadic(std::string_view format,
                                                          Arm32State& state, uint32_t firstWord,
                                                          bool allowObjectiveCObjects,
                                                          std::string& output) {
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
        if ((word & 1U) != 0U)
            ++word;
        uint32_t low = 0, high = 0;
        auto status = readWord(word, low);
        if (!status)
            return status;
        status = readWord(word + 1U, high);
        if (!status)
            return status;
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
            if (!status)
                return status;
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
                if (!status)
                    return status;
                precision += std::to_string(static_cast<int32_t>(raw));
                ++index;
            } else {
                while (index < format.size() &&
                       std::isdigit(static_cast<unsigned char>(format[index])))
                    precision.push_back(format[index++]);
            }
        }
        std::string length;
        if (index < format.size() &&
            (format[index] == 'h' || format[index] == 'l' || format[index] == 'z' ||
             format[index] == 't' || format[index] == 'j')) {
            length.push_back(format[index++]);
            if (index < format.size() && ((length[0] == 'h' && format[index] == 'h') ||
                                          (length[0] == 'l' && format[index] == 'l'))) {
                length.push_back(format[index++]);
            }
        }
        if (index >= format.size())
            return invalid("Legacy32 format ends inside conversion");
        const char conversion = format[index++];

        if (conversion == '@') {
            if (!allowObjectiveCObjects)
                return unsupported("Legacy32 C printf-style format does not support %@");
            uint32_t object = 0;
            auto status = next32(object);
            if (!status)
                return status;
            std::string text;
            status = guestStringValue(object, text);
            if (!status)
                return status;
            if (const char* trace = std::getenv("MOSAIC_LEGACY32_TRACE");
                trace != nullptr && trace[0] != '\0' && trace[0] != '0') {
                std::fprintf(stderr, "[legacy32-format-arg] object=%08x bytes=", object);
                for (const unsigned char byte : text)
                    std::fprintf(stderr, "%02x", byte);
                std::fprintf(stderr, "\n");
            }
            output += text;
            continue;
        }
        if (conversion == 's') {
            uint32_t pointer = 0;
            auto status = next32(pointer);
            if (!status)
                return status;
            if (pointer == 0) {
                output += "(null)";
                continue;
            }
            std::string text;
            status = memory_.readCString(pointer, kMaximumCString, text);
            if (!status)
                return status;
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
                if (!status)
                    return status;
                hostFormat += "lld";
                written = std::snprintf(buffer, sizeof(buffer), hostFormat.c_str(),
                                        static_cast<long long>(raw));
            } else {
                uint32_t raw = 0;
                auto status = next32(raw);
                if (!status)
                    return status;
                hostFormat += "lld";
                written = std::snprintf(buffer, sizeof(buffer), hostFormat.c_str(),
                                        static_cast<long long>(static_cast<int32_t>(raw)));
            }
        } else if (std::string_view("uoxX").find(conversion) != std::string_view::npos) {
            if (length == "ll" || length == "j") {
                uint64_t raw = 0;
                auto status = next64(raw);
                if (!status)
                    return status;
                hostFormat += "ll";
                hostFormat.push_back(conversion);
                written = std::snprintf(buffer, sizeof(buffer), hostFormat.c_str(),
                                        static_cast<unsigned long long>(raw));
            } else {
                uint32_t raw = 0;
                auto status = next32(raw);
                if (!status)
                    return status;
                hostFormat += "ll";
                hostFormat.push_back(conversion);
                written = std::snprintf(buffer, sizeof(buffer), hostFormat.c_str(),
                                        static_cast<unsigned long long>(raw));
            }
        } else if (std::string_view("fFeEgGaA").find(conversion) != std::string_view::npos) {
            uint64_t raw = 0;
            auto status = next64(raw);
            if (!status)
                return status;
            double value = 0;
            std::memcpy(&value, &raw, sizeof(value));
            hostFormat.push_back(conversion);
            written = std::snprintf(buffer, sizeof(buffer), hostFormat.c_str(), value);
        } else if (conversion == 'c') {
            uint32_t raw = 0;
            auto status = next32(raw);
            if (!status)
                return status;
            hostFormat.push_back('c');
            written =
                std::snprintf(buffer, sizeof(buffer), hostFormat.c_str(), static_cast<int>(raw));
        } else if (conversion == 'p') {
            uint32_t raw = 0;
            auto status = next32(raw);
            if (!status)
                return status;
            char pointerBuffer[32]{};
            std::snprintf(pointerBuffer, sizeof(pointerBuffer), "0x%08x", raw);
            output += pointerBuffer;
            continue;
        } else {
            return unsupported(std::string("Legacy32 format conversion is unsupported: ") +
                               conversion);
        }
        if (written < 0)
            return invalid("Legacy32 format conversion failed");
        if (static_cast<size_t>(written) >= sizeof(buffer))
            return invalid("Legacy32 formatted field exceeds safety limit");
        output.append(buffer, static_cast<size_t>(written));
    }
    return core::Status::ok();
}

core::Status Legacy32PlatformRuntime::invokeNSStringFormat(Arm32State& state) {
    std::string format;
    auto status = guestStringValue(state.r[2], format);
    if (!status)
        return status;
    std::string output;
    status = formatGuestVariadic(format, state, 3U, true, output);
    if (!status)
        return status;
    uintptr_t hostString = 0;
    status = objcRuntime_->createString(output, hostString);
    if (!status) {
        if (const char* trace = std::getenv("MOSAIC_LEGACY32_TRACE");
            trace != nullptr && trace[0] != '\0' && trace[0] != '0') {
            std::fprintf(stderr, "[legacy32-format] format=%s output-bytes=", format.c_str());
            for (const unsigned char byte : output)
                std::fprintf(stderr, "%02x", byte);
            std::fprintf(stderr, "\n");
        }
        return status;
    }
    return proxyForHost(hostString, ObjC32ProxyKind::Object, state.r[0]);
}

core::Status Legacy32PlatformRuntime::invokeNSStringAppendFormat(uintptr_t hostReceiver,
                                                                 Arm32State& state) {
    std::string format;
    auto status = guestStringValue(state.r[2], format);
    if (!status)
        return status;
    std::string output;
    status = formatGuestVariadic(format, state, 3U, true, output);
    if (!status)
        return status;

    uintptr_t hostString = 0;
    status = objcRuntime_->createString(output, hostString);
    if (!status)
        return status;

    ObjC32HostMethod appendMethod;
    status = objcRuntime_->describeMethod(hostReceiver, "appendString:", false, appendMethod);
    if (!status)
        return status;
    if (appendMethod.arguments.size() != 3U ||
        appendMethod.arguments[2].kind != BridgeValueKind::Object) {
        return core::Status::error(core::StatusCode::IntegrityFailure,
                                   "Legacy32 appendString: host signature is unexpected");
    }
    ObjC32HostArgument argument;
    argument.type = appendMethod.arguments[2];
    argument.bytes.assign(argument.type.size, 0);
    encodeUnsigned(hostString, argument.bytes);
    ObjC32HostResult result;
    status = objcRuntime_->invoke(hostReceiver, appendMethod,
                                  std::span<const ObjC32HostArgument>(&argument, 1), result);
    if (!status)
        return status;
    state.r[0] = 0;
    return core::Status::ok();
}

core::Status Legacy32PlatformRuntime::invokeObjectiveC(std::string_view symbol, Arm32State& state) {
    if (!objcRuntime_)
        return unsupported("Legacy32 has no Objective-C host runtime adapter");
    if (symbol == "objc_getClass" || symbol == "objc_lookUpClass" ||
        symbol == "objc_getMetaClass") {
        std::string className;
        auto status = memory_.readCString(state.r[0], 16U * 1024U, className);
        if (!status)
            return status;
        if (const auto guestClass = objcCatalog_.guestClassAddress(className);
            guestClass.has_value()) {
            if (symbol == "objc_getMetaClass") {
                uint32_t metaClass = 0;
                status = readGuestU32(memory_, *guestClass, metaClass);
                if (!status)
                    return status;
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
        if (!status)
            return status;
        const uintptr_t host = objcRuntime_->resolveSelector(selector);
        return proxyForHost(host, ObjC32ProxyKind::Selector, state.r[0]);
    }
    if (symbol == "objc_msgSend")
        return invokeMessageSend(false, state);
    if (symbol == "objc_msgSend_stret")
        return invokeMessageSend(true, state);
    if (symbol == "objc_msgSendSuper2")
        return invokeMessageSendSuper2(false, state);
    if (symbol == "objc_msgSendSuper2_stret")
        return invokeMessageSendSuper2(true, state);
    if (symbol == "objc_retain" || symbol == "objc_autorelease" ||
        symbol == "objc_autoreleaseReturnValue" || symbol == "objc_retainAutorelease" ||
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
    if (symbol == "objc_storeStrong" || symbol == "objc_initWeak" || symbol == "objc_storeWeak") {
        auto status = writeGuestPointer(state.r[0], state.r[1]);
        if (!status)
            return status;
        if (symbol != "objc_storeStrong")
            state.r[0] = state.r[1];
        return core::Status::ok();
    }
    if (symbol == "objc_loadWeakRetained") {
        uint32_t value = 0;
        auto status = readGuestU32(memory_, state.r[0], value);
        if (!status)
            return status;
        state.r[0] = value;
        return core::Status::ok();
    }
    if (symbol == "objc_copyWeak") {
        uint32_t value = 0;
        auto status = readGuestU32(memory_, state.r[1], value);
        if (!status)
            return status;
        return writeGuestPointer(state.r[0], value);
    }
    if (symbol == "objc_destroyWeak")
        return writeGuestPointer(state.r[0], 0);
    if (symbol == "objc_getProperty") {
        const uint64_t address = static_cast<uint64_t>(state.r[0]) + state.r[2];
        if (address > std::numeric_limits<uint32_t>::max())
            return invalid("Legacy32 objc_getProperty offset overflows");
        uint32_t value = 0;
        auto status = readGuestU32(memory_, static_cast<uint32_t>(address), value);
        if (!status)
            return status;
        state.r[0] = value;
        return core::Status::ok();
    }
    if (symbol == "objc_setProperty_nonatomic_copy" ||
        symbol == "objc_setProperty_atomic_copy" || symbol == "objc_setProperty_atomic") {
        const uint64_t address = static_cast<uint64_t>(state.r[0]) + state.r[3];
        if (address > std::numeric_limits<uint32_t>::max())
            return invalid("Legacy32 Objective-C property offset overflows");

        uint32_t storedValue = state.r[2];
        const bool copyValue = symbol != "objc_setProperty_atomic";
        if (copyValue && storedValue != 0U) {
            uintptr_t hostValue = 0;
            ObjC32ProxyKind kind = ObjC32ProxyKind::Object;
            auto status = resolveReceiver(storedValue, hostValue, kind);
            if (!status)
                return status;
            if (kind != ObjC32ProxyKind::Object || hostValue == 0U)
                return unsupported("Legacy32 copy property value is not a bridgeable object");

            ObjC32HostMethod copyMethod;
            status = objcRuntime_->describeMethod(hostValue, "copy", false, copyMethod);
            if (!status)
                return status;
            ObjC32HostResult copied;
            status = objcRuntime_->invoke(hostValue, copyMethod, {}, copied);
            if (!status)
                return status;
            if (copied.type.kind != BridgeValueKind::Object || copied.bytes.empty())
                return invalid("Legacy32 Objective-C copy property returned an invalid object");
            const uintptr_t copiedHost = static_cast<uintptr_t>(decodeUnsigned(copied.bytes));
            status = proxyForHost(copiedHost, ObjC32ProxyKind::Object, storedValue);
            if (!status)
                return status;
        }

        // Guest execution is currently serialized, so atomic and nonatomic
        // stores share the same memory operation. The ABI distinction remains
        // explicit here so true guest threading can add synchronization later.
        return writeGuestPointer(static_cast<uint32_t>(address), storedValue);
    }
    if (symbol == "objc_setProperty") {
        const uint64_t address = static_cast<uint64_t>(state.r[0]) + state.r[2];
        if (address > std::numeric_limits<uint32_t>::max())
            return invalid("Legacy32 objc_setProperty offset overflows");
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

core::Status Legacy32PlatformRuntime::invokeFoundation(std::string_view symbol, Arm32State& state) {
    if (!objcRuntime_) {
        return unsupported("Legacy32 has no Foundation-capable Objective-C host adapter");
    }

    if (symbol == "NSSetUncaughtExceptionHandler") {
        const uint32_t handler = state.r[0];
        if (handler != 0) {
            const uint32_t address = handler & ~uint32_t{1U};
            if (!memory_.validate(address, 2U, MemoryAccess::Execute)) {
                return invalid(
                    "NSSetUncaughtExceptionHandler received a non-executable guest callback");
            }
        }
        guestUncaughtExceptionHandler_ = handler;
        return core::Status::ok();
    }

    if (symbol == "NSTemporaryDirectory") {
        uintptr_t hostString = 0;
        auto status = objcRuntime_->createString("/tmp", hostString);
        if (!status)
            return status;
        return proxyForHost(hostString, ObjC32ProxyKind::Object, state.r[0]);
    }

    if (symbol == "NSSearchPathForDirectoriesInDomains") {
        // Foundation directory constants are NSInteger on ARM32. Keep the
        // guest namespace aligned with Mosaic's application-container layout.
        const uint32_t directory = state.r[0];
        std::string path;
        switch (directory) {
        case 5:
            path = "/Users/mosaic/Library";
            break; // NSLibraryDirectory
        case 9:
            path = "/Users/mosaic/Documents";
            break; // NSDocumentDirectory
        case 13:
            path = "/Users/mosaic/Library/Caches";
            break; // NSCachesDirectory
        default:
            path = "/Users/mosaic";
            break;
        }

        uintptr_t hostString = 0;
        auto status = objcRuntime_->createString(path, hostString);
        if (!status)
            return status;
        const uintptr_t arrayClass = objcRuntime_->resolveClass("NSArray");
        if (arrayClass == 0)
            return unsupported("Legacy32 Foundation cannot resolve NSArray");
        ObjC32HostMethod factory;
        status = objcRuntime_->describeMethod(arrayClass, "arrayWithObject:", true, factory);
        if (!status)
            return status;
        if (factory.arguments.size() != 3)
            return invalid("Legacy32 NSArray arrayWithObject: host ABI is unexpected");
        ObjC32HostArgument argument;
        argument.type = factory.arguments[2];
        argument.bytes.assign(argument.type.size, 0);
        encodeUnsigned(hostString, argument.bytes);
        ObjC32HostResult result;
        const std::array<ObjC32HostArgument, 1> arguments{std::move(argument)};
        status = objcRuntime_->invoke(arrayClass, factory, arguments, result);
        if (!status)
            return status;
        const uintptr_t hostArray = static_cast<uintptr_t>(decodeUnsigned(result.bytes));
        return proxyForHost(hostArray, ObjC32ProxyKind::Object, state.r[0]);
    }

    if (symbol == "NSLog") {
        std::string format;
        auto status = guestStringValue(state.r[0], format);
        if (!status)
            return status;
        std::string message;
        status = formatGuestVariadic(format, state, 1U, true, message);
        if (!status)
            return status;
        core::logMessage(core::LogLevel::Info, "legacy32-foundation", message);
        return core::Status::ok();
    }

    if (symbol == "NSStringFromClass") {
        std::string className;
        if (const auto guestName = objcCatalog_.guestClassName(state.r[0]); guestName.has_value()) {
            className = *guestName;
        } else if (tryGuestClassNameFromMetadata(memory_, state.r[0], className)) {
            // Class metadata can exist even when the class declares no methods,
            // so it may legitimately be absent from the ABI catalog.
        } else {
            uintptr_t hostClass = 0;
            ObjC32ProxyKind kind = ObjC32ProxyKind::Object;
            auto status = resolveReceiver(state.r[0], hostClass, kind);
            if (!status)
                return status;
            if (hostClass == 0) {
                state.r[0] = 0;
                return core::Status::ok();
            }
            if (kind != ObjC32ProxyKind::Class) {
                return invalid("NSStringFromClass received a non-Class guest value");
            }
            status = objcRuntime_->className(hostClass, true, className);
            if (!status)
                return status;
        }
        uintptr_t hostString = 0;
        auto status = objcRuntime_->createString(className, hostString);
        if (!status)
            return status;
        return proxyForHost(hostString, ObjC32ProxyKind::Object, state.r[0]);
    }

    if (symbol == "NSClassFromString" || symbol == "NSSelectorFromString") {
        uintptr_t hostString = 0;
        ObjC32ProxyKind kind = ObjC32ProxyKind::Object;
        auto status = resolveReceiver(state.r[0], hostString, kind);
        if (!status)
            return status;
        if (hostString == 0) {
            state.r[0] = 0;
            return core::Status::ok();
        }
        std::string value;
        status = objcRuntime_->stringValue(hostString, value);
        if (!status)
            return status;
        if (symbol == "NSClassFromString") {
            if (const auto guestClass = objcCatalog_.guestClassAddress(value);
                guestClass.has_value()) {
                state.r[0] = *guestClass;
                return core::Status::ok();
            }
            const uintptr_t hostClass = objcRuntime_->resolveClass(value);
            if (hostClass == 0) {
                state.r[0] = 0;
                return core::Status::ok();
            }
            return proxyForHost(hostClass, ObjC32ProxyKind::Class, state.r[0]);
        }
        const uintptr_t selector = objcRuntime_->resolveSelector(value);
        if (selector == 0) {
            state.r[0] = 0;
            return core::Status::ok();
        }
        return proxyForHost(selector, ObjC32ProxyKind::Selector, state.r[0]);
    }

    if (symbol == "NSStringFromSelector") {
        std::string selector;
        auto status = resolveSelectorName(state.r[0], selector);
        if (!status)
            return status;
        uintptr_t hostString = 0;
        status = objcRuntime_->createString(selector, hostString);
        if (!status)
            return status;
        return proxyForHost(hostString, ObjC32ProxyKind::Object, state.r[0]);
    }

    return unsupported(std::string("Legacy32 Foundation platform import is not implemented: ") +
                       std::string(symbol));
}

core::Status Legacy32PlatformRuntime::invokeUIKit(std::string_view symbol, Arm32State& state) {
    if (!objcRuntime_)
        return unsupported("Legacy32 has no Objective-C host runtime adapter");

    if (symbol == "UIGraphicsBeginImageContext" ||
        symbol == "UIGraphicsBeginImageContextWithOptions" ||
        symbol == "UIGraphicsEndImageContext" || symbol == "UIRectFill") {
        return core::Status::ok();
    }
    if (symbol == "UIGraphicsGetCurrentContext") {
        // Opaque non-null drawing-context token. CoreGraphics drawing calls are
        // consumed by the Legacy32 graphics bridge and never dereference it.
        state.r[0] = 1U;
        return core::Status::ok();
    }
    if (symbol == "UIGraphicsGetImageFromCurrentImageContext") {
        const uintptr_t imageClass = objcRuntime_->resolveClass("UIImage");
        if (imageClass == 0)
            return unsupported("Legacy32 UIKit image compatibility class is unavailable");
        ObjC32HostMethod method;
        auto status = objcRuntime_->describeMethod(imageClass, "new", true, method);
        if (!status)
            return status;
        ObjC32HostResult result;
        status = objcRuntime_->invoke(imageClass, method, {}, result);
        if (!status)
            return status;
        const uintptr_t image = static_cast<uintptr_t>(decodeUnsigned(result.bytes));
        return proxyForHost(image, ObjC32ProxyKind::Object, state.r[0]);
    }
    if (symbol == "UIImagePNGRepresentation" || symbol == "UIImageJPEGRepresentation") {
        state.r[0] = 0;
        return core::Status::ok();
    }
    if (symbol != "UIApplicationMain") {
        return unsupported(std::string("Legacy32 UIKit platform import is not implemented: ") +
                           std::string(symbol));
    }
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
    if (!status)
        return status;
    if (hostDelegateName == 0 || delegateNameKind != ObjC32ProxyKind::Object) {
        return invalid("Legacy32 UIApplicationMain delegate class name is not an NSString object");
    }
    std::string delegateClassName;
    status = objcRuntime_->stringValue(hostDelegateName, delegateClassName);
    if (!status)
        return status;
    if (delegateClassName.empty()) {
        return invalid("Legacy32 UIApplicationMain delegate class name is empty");
    }

    const auto delegateClass = objcCatalog_.guestClassAddress(delegateClassName);
    if (!delegateClass.has_value()) {
        return unsupported("Legacy32 UIApplicationMain delegate class is not guest-defined");
    }
    uint32_t instanceSize = 0;
    status = guestClassInstanceSize(memory_, *delegateClass, instanceSize);
    if (!status)
        return status;
    uint32_t delegateObject = 0;
    status = heap_.allocateZeroed(1, instanceSize, delegateObject);
    if (!status)
        return status;
    status = writeGuestU32(memory_, delegateObject, *delegateClass);
    if (!status)
        return status;

    uiApplicationReturnAddress_ = state.lr;
    uiDelegateClass_ = *delegateClass;
    uiDelegateObject_ = delegateObject;

    bool storyboardScheduled = false;
    status = beginUIKitStoryboardBootstrap(state, storyboardScheduled);
    if (!status)
        return status;
    if (storyboardScheduled)
        return core::Status::ok();
    return scheduleUIApplicationLaunch(state);
}

core::Status Legacy32PlatformRuntime::invokeRuntimeContinuation(uint32_t guestAddress,
                                                                Arm32State& state) {
    if (guestAddress == kProcessEntryContinuation) {
        pendingProcessExit_ = static_cast<int32_t>(state.r[0]);
        return core::Status::ok();
    }
    if (guestAddress == kExitCallbackContinuation) {
        if (!exitSequenceCode_.has_value()) {
            return core::Status::error(core::StatusCode::IntegrityFailure,
                                       "Legacy32 exit callback continuation has no active sequence");
        }
        if (!exitCallbacks_.empty()) {
            const ExitCallback callback = exitCallbacks_.back();
            exitCallbacks_.pop_back();
            state.r[0] = callback.argument;
            state.r[1] = state.r[2] = state.r[3] = 0U;
            state.lr = kExitCallbackContinuation;
            pendingGuestTransfer_ = AOT32GuestTransfer{callback.function};
            return core::Status::ok();
        }
        pendingProcessExit_ = *exitSequenceCode_;
        exitSequenceCode_.reset();
        state.r[0] = 0U;
        return core::Status::ok();
    }
    if (guestAddress == kModuleInitializerContinuation) {
        if (!moduleInitializerContext_.has_value()) {
            return core::Status::error(
                core::StatusCode::IntegrityFailure,
                "Legacy32 module initializer continuation has no active context");
        }
        auto& context = *moduleInitializerContext_;
        if (context.nextIndex < context.encodedTargets.size()) {
            const uint32_t target = context.encodedTargets[context.nextIndex++];
            state = context.processEntryState;
            for (size_t index = 0; index < context.arguments.size(); ++index)
                state.r[index] = context.arguments[index];
            state.lr = kModuleInitializerContinuation;
            pendingGuestTransfer_ = AOT32GuestTransfer{target};
            return core::Status::ok();
        }

        const Arm32State processEntryState = context.processEntryState;
        const uint32_t encodedEntry = processEntryState.pc |
            (processEntryState.thumb() ? uint32_t{1U} : uint32_t{0U});
        moduleInitializerContext_.reset();
        state = processEntryState;
        pendingGuestTransfer_ = AOT32GuestTransfer{encodedEntry};
        return core::Status::ok();
    }
    if (guestAddress == kStdlibComparatorContinuation) {
        Legacy32StdlibRuntime::CallbackRequest request;
        auto status = stdlib_.resumeComparator(state, request);
        if (!status) return status;
        return scheduleStdlibComparator(request, state);
    }
    if (guestAddress == kAudioQueueCallbackContinuation) {
        if (!audioQueueCallbackContext_.has_value()) {
            return core::Status::error(core::StatusCode::IntegrityFailure,
                                       "Legacy32 AudioQueue continuation has no active context");
        }
        const Arm32State returnState = audioQueueCallbackContext_->returnState;
        audioQueueCallbackContext_.reset();
        state = returnState;
        return schedulePendingAudioQueueCallback(state);
    }
    if (guestAddress == kUIKitLayerContinuation)
        return continueUIKitLayerOperation(state);
    if (guestAddress == kUIKitStoryboardContinuation)
        return continueUIKitStoryboardBootstrap(state);
    if (guestAddress == kUIKitMainLoopContinuation)
        return runUIKitMainLoopSlice(state);
    if (guestAddress == kDeferredObjCCallbackContinuation) {
        if (deferredObjCCallbackStack_.empty()) {
            return core::Status::error(core::StatusCode::IntegrityFailure,
                                       "Legacy32 deferred Objective-C callback has no context");
        }
        const auto context = deferredObjCCallbackStack_.back();
        deferredObjCCallbackStack_.pop_back();
        state.r[0] = 0U;
        state.lr = context.returnAddress;
        return core::Status::ok();
    }
    if (guestAddress == kPthreadThreadExitContinuation)
        return finishCurrentGuestThread(state);
    if (guestAddress == kUIKitTableContinuation) {
        if (uikitTableReloadStack_.empty()) {
            return core::Status::error(core::StatusCode::IntegrityFailure,
                                       "Legacy32 UITableView continuation has no active context");
        }
        constexpr uint32_t kMaximumSections = 1024U;
        constexpr uint32_t kMaximumRowsPerSection = 100000U;
        constexpr uint32_t kMaximumVisibleRows = 250000U;
        auto& context = uikitTableReloadStack_.back();

        if (context.stage == UIKitTableReloadContext::Stage::Sections) {
            if (state.r[0] > kMaximumSections) {
                return core::Status::error(core::StatusCode::ResourceExhausted,
                                           "Legacy32 UITableView section count exceeds limit");
            }
            context.sectionCount = state.r[0];
            context.section = 0;
            context.row = 0;
            context.rowCount = 0;
            context.stage = UIKitTableReloadContext::Stage::Rows;
        } else if (context.stage == UIKitTableReloadContext::Stage::Rows) {
            if (state.r[0] > kMaximumRowsPerSection ||
                context.visualRow >
                    kMaximumVisibleRows - std::min(state.r[0], kMaximumVisibleRows)) {
                return core::Status::error(core::StatusCode::ResourceExhausted,
                                           "Legacy32 UITableView row count exceeds limit");
            }
            context.rowCount = state.r[0];
            context.row = 0;
            context.stage = UIKitTableReloadContext::Stage::Cell;
        } else {
            const uint32_t guestCell = state.r[0];
            if (guestCell == 0) {
                return core::Status::error(core::StatusCode::IntegrityFailure,
                                           "Legacy32 UITableView data source returned a null cell");
            }
            uintptr_t hostTable = 0;
            uintptr_t hostCell = 0;
            ObjC32ProxyKind tableKind = ObjC32ProxyKind::Object;
            ObjC32ProxyKind cellKind = ObjC32ProxyKind::Object;
            auto status = resolveReceiver(context.tableGuestObject, hostTable, tableKind);
            if (!status)
                return status;
            status = resolveReceiver(guestCell, hostCell, cellKind);
            if (!status)
                return status;
            if (tableKind != ObjC32ProxyKind::Object || cellKind != ObjC32ProxyKind::Object ||
                hostTable == 0 || hostCell == 0) {
                return core::Status::error(
                    core::StatusCode::IntegrityFailure,
                    "Legacy32 UITableView callback returned invalid host objects");
            }
            status = objcRuntime_->attachTableCell(hostTable, hostCell, context.visualRow,
                                                   context.section);
            if (!status)
                return status;
            ++context.row;
            ++context.visualRow;
        }

        while (true) {
            if (context.sectionCount == 0 || context.section >= context.sectionCount) {
                const UIKitTableReloadContext completed = context;
                uikitTableReloadStack_.pop_back();
                state.r[0] = completed.resultR0;
                state.r[1] = completed.resultR1;
                state.lr = completed.returnAddress;
                bool scheduled = false;
                auto status = schedulePendingUIKitTableReload(state, true, scheduled);
                return status;
            }
            if (context.stage == UIKitTableReloadContext::Stage::Rows)
                return scheduleUIKitTableCallback(state);
            if (context.stage == UIKitTableReloadContext::Stage::Cell &&
                context.row < context.rowCount) {
                return scheduleUIKitTableCallback(state);
            }
            if (context.stage == UIKitTableReloadContext::Stage::Cell) {
                ++context.section;
                context.row = 0;
                context.rowCount = 0;
                context.stage = UIKitTableReloadContext::Stage::Rows;
                continue;
            }
            return scheduleUIKitTableCallback(state);
        }
    }
    if (guestAddress == kUIKitHostLifecycleContinuation) {
        if (uikitLifecycleCallbackStack_.empty()) {
            return core::Status::error(
                core::StatusCode::IntegrityFailure,
                "Legacy32 UIKit lifecycle continuation has no active context");
        }
        auto& activeContext = uikitLifecycleCallbackStack_.back();
        if (activeContext.retainedHostArgument != 0U && objcRuntime_) {
            objcRuntime_->releaseLifecycleArgument(activeContext.retainedHostArgument);
            activeContext.retainedHostArgument = 0U;
        }
        if (activeContext.retainedHostArgument2 != 0U && objcRuntime_) {
            objcRuntime_->releaseLifecycleArgument(activeContext.retainedHostArgument2);
            activeContext.retainedHostArgument2 = 0U;
        }
        bool scheduled = false;
        auto status = schedulePendingUIKitLifecycle(state, false, scheduled);
        if (!status || scheduled)
            return status;
        const UIKitLifecycleCallbackContext context = uikitLifecycleCallbackStack_.back();
        uikitLifecycleCallbackStack_.pop_back();
        state.r[0] = context.resultR0;
        state.r[1] = context.resultR1;
        state.r[2] = context.resultR2;
        state.r[3] = context.resultR3;
        state.lr = context.returnAddress;
        bool tableScheduled = false;
        return schedulePendingUIKitTableReload(state, true, tableScheduled);
    }
    if (guestAddress == kUIKitBlockContinuation) {
        if (uikitBlockCallbackStack_.empty()) {
            return core::Status::error(core::StatusCode::IntegrityFailure,
                                       "Legacy32 UIKit block continuation has no active context");
        }
        bool scheduled = false;
        auto status = schedulePendingUIKitBlock(state, false, scheduled);
        if (!status || scheduled)
            return status;
        const UIKitBlockCallbackContext context = uikitBlockCallbackStack_.back();
        uikitBlockCallbackStack_.pop_back();
        state.r[0] = context.resultR0;
        state.r[1] = context.resultR1;
        state.r[2] = context.resultR2;
        state.r[3] = context.resultR3;
        state.lr = context.returnAddress;
        return core::Status::ok();
    }
    if (guestAddress == kDispatchBlockContinuation) {
        if (dispatchCallbackStack_.empty()) {
            return core::Status::error(
                core::StatusCode::IntegrityFailure,
                "Legacy32 dispatch callback continuation has no active context");
        }
        const DispatchCallbackContext context = dispatchCallbackStack_.back();
        dispatchCallbackStack_.pop_back();
        state.r[0] = 0;
        state.lr = context.returnAddress;
        return core::Status::ok();
    }
    if (guestAddress == kDispatchOnceContinuation) {
        if (dispatchOnceStack_.empty()) {
            return core::Status::error(core::StatusCode::IntegrityFailure,
                                       "Legacy32 dispatch_once continuation has no active context");
        }
        const DispatchOnceContext context = dispatchOnceStack_.back();
        dispatchOnceStack_.pop_back();
        state.r[0] = 0;
        state.lr = context.returnAddress;
        return core::Status::ok();
    }
    if (guestAddress != kUIKitLifecycleContinuation) {
        return invalid("Legacy32 received an unknown private runtime continuation");
    }

    if (uiLifecycleStage_ == kUILifecycleDidFinish) {
        const bool launchAccepted = (state.r[0] & 0xffU) != 0;
        if (launchAccepted) {
            constexpr std::string_view didBecomeActive = "applicationDidBecomeActive:";
            if (const auto method =
                    objcCatalog_.lookupGuest(uiDelegateClass_, didBecomeActive, false);
                method.has_value()) {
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
        return core::Status::error(
            core::StatusCode::IntegrityFailure,
            "Legacy32 UIKit continuation arrived in an invalid lifecycle stage");
    }

    // UIApplicationMain is a process-lifetime main loop.  If the application
    // created guest pthreads during launch, returning here would let guest main()
    // immediately run its teardown/exit path and strand otherwise healthy worker
    // threads.  Park the UIKit main context and keep scheduling those workers.
    if (currentGuestThread_.has_value() && *currentGuestThread_ < guestThreads_.size()) {
        const size_t currentIndex = *currentGuestThread_;
        const bool hasLiveWorker = std::any_of(
            guestThreads_.begin(), guestThreads_.end(), [&](const GuestThreadContext& thread) {
                const size_t index = static_cast<size_t>(&thread - guestThreads_.data());
                return index != currentIndex && thread.runState != GuestThreadRunState::Exited &&
                       thread.runState != GuestThreadRunState::WaitingUIKitMain;
            });
        if (hasLiveWorker) {
            auto& mainThread = guestThreads_[currentIndex];
            Arm32State parked = state;
            parked.r[0] = 0U;
            parked.pc = uiApplicationReturnAddress_ & ~uint32_t{1U};
            parked.setThumb((uiApplicationReturnAddress_ & 1U) != 0U);
            mainThread.state = parked;
            mainThread.runState = GuestThreadRunState::WaitingUIKitMain;
            bool switched = false;
            auto status = switchToNextGuestThread(state, switched);
            if (!status)
                return status;
            if (!switched)
                return core::Status::error(core::StatusCode::IntegrityFailure,
                                           "Legacy32 UIKit main loop could not schedule a worker");
            return core::Status::ok();
        }
    }

    if (noUIKitMainLoopRequested()) {
        state.r[0] = 0U;
        state.lr = uiApplicationReturnAddress_;
        return core::Status::ok();
    }

    // UIApplicationMain owns the process-lifetime event loop for both storyboard
    // and programmatic applications. Keeping this continuation inside the ARM32
    // runtime lets host pointer/table/block events safely re-enter guest callbacks
    // after launch instead of outliving a destroyed runtime instance.
    return runUIKitMainLoopSlice(state);
}

core::Status Legacy32PlatformRuntime::invokeMessageSendSuper2(bool structureReturn,
                                                                  Arm32State& state) {
    const uint32_t superAddress = structureReturn ? state.r[1] : state.r[0];
    const uint32_t selectorAddress = structureReturn ? state.r[2] : state.r[1];
    if (superAddress == 0)
        return invalid(structureReturn
                           ? "objc_msgSendSuper2_stret received a null objc_super"
                           : "objc_msgSendSuper2 received a null objc_super");
    uint32_t receiver = 0;
    uint32_t currentClass = 0;
    auto status = readGuestU32(memory_, superAddress, receiver);
    if (!status)
        return status;
    status = readGuestU32(memory_, superAddress + sizeof(uint32_t), currentClass);
    if (!status)
        return status;
    if (receiver == 0 || currentClass == 0)
        return invalid("objc_msgSendSuper2 received an incomplete objc_super");

    std::string selectorName;
    status = resolveSelectorName(selectorAddress, selectorName);
    if (!status)
        return status;

    uint32_t searchClass = 0;
    status = readGuestU32(memory_, currentClass + sizeof(uint32_t), searchClass);
    if (!status)
        return status;
    const bool classMethod = objcCatalog_.isGuestClass(receiver);
    constexpr size_t kMaximumSuperclassDepth = 256U;
    constexpr std::string_view classPrefix = "_OBJC_CLASS_$_";
    for (size_t depth = 0; depth < kMaximumSuperclassDepth && searchClass != 0; ++depth) {
        if (const auto method = objcCatalog_.lookupGuest(searchClass, selectorName, classMethod);
            method.has_value()) {
            if (method->guestIMP == 0) {
                return core::Status::error(core::StatusCode::IntegrityFailure,
                                           "Legacy32 super method has no guest IMP");
            }
            if (structureReturn)
                state.r[1] = receiver;
            else
                state.r[0] = receiver;
            pendingGuestTransfer_ = AOT32GuestTransfer{method->guestIMP};
            return core::Status::ok();
        }
        if (const auto* imported = imports_.find(searchClass);
            imported != nullptr && imported->symbolName.starts_with(classPrefix)) {
            // The guest subclass has reached its UIKit/Foundation boundary. Root
            // initializers preserve guest identity; the host shadow is created
            // lazily when a platform method actually needs presentation state.
            if (!structureReturn &&
                (selectorName == "init" || selectorName.starts_with("initWith"))) {
                uintptr_t shadow = 0;
                ObjC32ProxyKind shadowKind = ObjC32ProxyKind::Object;
                status = resolveReceiver(receiver, shadow, shadowKind);
                if (!status)
                    return status;

                // Guest UIKit subclasses keep their 32-bit identity, but their host
                // shadow still needs presentation-critical initializer state.  In
                // particular, UIView -initWithFrame: carries a CGRect using the
                // ARM32 aggregate ABI.  Reuse the normal Objective-C marshaller and
                // apply that frame to the already materialized host shadow instead
                // of silently falling back to the neutral 0x0 -init geometry.
                if (shadow != 0U && shadowKind == ObjC32ProxyKind::Object &&
                    selectorName == "initWithFrame:") {
                    ObjC32HostMethod setFrameMethod;
                    status = objcRuntime_->describeMethod(shadow, "setFrame:", false,
                                                          setFrameMethod);
                    if (!status)
                        return status;

                    ObjCMethodSignature guestSignature;
                    status = synthesizeGuestSignature(setFrameMethod, guestSignature);
                    if (!status)
                        return status;
                    AppleARM32CallLayout layout;
                    status = AppleARM32CallPlanner::plan(guestSignature, layout);
                    if (!status)
                        return status;
                    if (layout.arguments.size() < 3U || guestSignature.arguments.size() < 3U ||
                        setFrameMethod.arguments.size() < 3U) {
                        return core::Status::error(core::StatusCode::IntegrityFailure,
                                                   "Legacy32 initWithFrame ABI is incomplete");
                    }

                    std::vector<uint8_t> guestFrame;
                    status = readArgument(layout.arguments[2], state, memory_, guestFrame);
                    if (!status)
                        return status;
                    ObjC32HostArgument hostFrame;
                    hostFrame.type = setFrameMethod.arguments[2];
                    status = convertAggregateGuestToHost(guestSignature.arguments[2], hostFrame.type,
                                                         guestFrame, hostFrame.bytes);
                    if (!status)
                        return status;
                    ObjC32HostResult ignored;
                    const std::array<ObjC32HostArgument, 1> args{std::move(hostFrame)};
                    status = objcRuntime_->invoke(shadow, setFrameMethod, args, ignored);
                    if (!status)
                        return status;
                }
                state.r[0] = receiver;
                return core::Status::ok();
            }

            // objc_msgSendSuper2_stret uses the same hidden-result-pointer ABI as
            // objc_msgSend_stret, except r1 carries objc_super instead of self.
            // Once superclass lookup reaches a platform class, the host shadow is
            // already that imported superclass. Replace only objc_super with the
            // guest receiver and reuse the normal structure-return marshaller.
            if (structureReturn) {
                state.r[1] = receiver;
                return invokeMessageSend(true, state);
            }

            // UIKit lifecycle super-calls are side-effect free for the semantic
            // presenter until the corresponding view/window is materialized.
            static constexpr std::string_view kLifecycle[] = {
                "viewDidLoad",        "viewWillAppear:",   "viewDidAppear:",
                "viewWillDisappear:", "viewDidDisappear:", "didReceiveMemoryWarning"};
            for (const auto lifecycle : kLifecycle) {
                if (selectorName == lifecycle) {
                    state.r[0] = 0;
                    return core::Status::ok();
                }
            }
            std::string message =
                "Legacy32 objc_msgSendSuper2 reached unsupported platform selector ";
            message += selectorName;
            message += " via ";
            message += imported->symbolName;
            return unsupported(message);
        }
        if (!memory_.validate(searchClass, 2U * sizeof(uint32_t), MemoryAccess::Read))
            break;
        uint32_t next = 0;
        status = readGuestU32(memory_, searchClass + sizeof(uint32_t), next);
        if (!status)
            return status;
        if (next == searchClass)
            break;
        searchClass = next;
    }
    return unsupported(std::string("Legacy32 objc_msgSendSuper2 could not resolve ") +
                       selectorName);
}

core::Status Legacy32PlatformRuntime::invokeMessageSend(bool structureReturn, Arm32State& state) {
    const uint32_t receiverValue = structureReturn ? state.r[1] : state.r[0];
    const uint32_t selectorValue = structureReturn ? state.r[2] : state.r[1];
    if (receiverValue == 0) {
        state.r[0] = 0;
        state.r[1] = 0;
        return core::Status::ok();
    }

    std::string selectorName;
    auto status = resolveSelectorName(selectorValue, selectorName);
    if (!status)
        return status;
    if (const char* trace = std::getenv("MOSAIC_LEGACY32_TRACE");
        trace != nullptr && trace[0] != '\0' && trace[0] != '0') {
        std::fprintf(stderr, "[legacy32-objc] receiver=%08x selector=%s%s\n", receiverValue,
                     selectorName.c_str(), structureReturn ? " [stret]" : "");
    }
    if (!uikitLayerStack_.empty()) {
        if (const char* trace = std::getenv("MOSAIC_UIKIT_TRACE");
            trace != nullptr && trace[0] != '\0' && trace[0] != '0') {
            std::fprintf(stderr, "[legacy32-uikit-layer] objc receiver=%08x selector=%s stage=%u lr=%08x\n",
                         receiverValue, selectorName.c_str(),
                         static_cast<unsigned>(uikitLayerStack_.back().stage), state.lr);
        }
    }

    // Guest constant NSString objects live in guest memory but their class is a
    // platform import. Route them through the host Foundation bridge before the
    // normal guest-defined-object dispatch path.
    const bool guestReadable =
        static_cast<bool>(memory_.validate(receiverValue, sizeof(uint32_t), MemoryAccess::Read));
    uintptr_t hostReceiver = 0;
    ObjC32ProxyKind receiverKind = ObjC32ProxyKind::Object;
    bool bridgedGuestConstantString = false;
    if (guestReadable) {
        uint32_t possibleIsa = 0;
        status = readGuestU32(memory_, receiverValue, possibleIsa);
        if (!status)
            return status;
        if (const auto* imported = imports_.find(possibleIsa);
            imported != nullptr &&
            canonicalSymbol(imported->symbolName) == "CFConstantStringClassReference") {
            status = resolveReceiver(receiverValue, hostReceiver, receiverKind);
            if (!status)
                return status;
            bridgedGuestConstantString = true;
        }
    }

    // Guest-defined Objective-C objects stay guest-native. objc_msgSend is a
    // dispatch trampoline: once the real ARM32 IMP is known, preserve the
    // existing self/_cmd/argument ABI and transfer execution directly to it.
    if (guestReadable && !bridgedGuestConstantString) {
        const bool classMethod = objcCatalog_.isGuestClass(receiverValue);
        uint32_t classAddress = receiverValue;
        if (!classMethod) {
            status = readGuestU32(memory_, receiverValue, classAddress);
            if (!status)
                return status;
            if (!uikitLayerStack_.empty()) {
                if (const char* trace = std::getenv("MOSAIC_UIKIT_TRACE");
                    trace != nullptr && trace[0] != '\0' && trace[0] != '0') {
                    const auto name = objcCatalog_.guestClassName(classAddress);
                    const auto* importedClass = imports_.find(classAddress);
                    std::fprintf(stderr,
                                 "[legacy32-uikit-layer] receiver=%08x isa=%08x class=%s imported=%s\n",
                                 receiverValue, classAddress,
                                 name.has_value() ? name->c_str() : "-",
                                 importedClass != nullptr ? importedClass->symbolName.c_str() : "-");
                }
            }

            if (!structureReturn && selectorName == "layer") {
                bool handled = false;
                status = beginUIKitLayerOperation(receiverValue, false, state, handled);
                if (!status || handled)
                    return status;
            }
            if (!structureReturn &&
                (selectorName == "setNeedsDisplay" || selectorName == "setNeedsDisplayInRect:")) {
                bool handled = false;
                status = beginUIKitLayerOperation(receiverValue, true, state, handled);
                if (!status || handled)
                    return status;
            }
            if (!structureReturn && selectorName == "setContents:" &&
                guestLayerViews_.contains(receiverValue) && coreGraphics_.ownsHandle(state.r[2])) {
                status = presentGuestLayerContents(receiverValue, state.r[2]);
                if (!status)
                    return status;
                state.r[0] = receiverValue;
                return core::Status::ok();
            }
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
            if (!status)
                return status;
            state.r[0] = superclass;
            return core::Status::ok();
        }
        if (!structureReturn && classMethod &&
            (selectorName == "alloc" || selectorName == "allocWithZone:" ||
             selectorName == "new")) {
            uint32_t instanceSize = 0;
            status = guestClassInstanceSize(memory_, receiverValue, instanceSize);
            if (!status)
                return status;
            uint32_t object = 0;
            status = heap_.allocateZeroed(1, instanceSize, object);
            if (!status)
                return status;
            status = writeGuestU32(memory_, object, receiverValue);
            if (!status)
                return status;
            state.r[0] = object;
            return core::Status::ok();
        }

        const uint32_t dispatchClassAddress = classAddress;
        constexpr size_t kMaximumSuperclassDepth = 256U;
        for (size_t depth = 0; depth < kMaximumSuperclassDepth && classAddress != 0; ++depth) {
            if (const auto method =
                    objcCatalog_.lookupGuest(classAddress, selectorName, classMethod);
                method.has_value()) {
                if (method->guestIMP == 0) {
                    return core::Status::error(core::StatusCode::IntegrityFailure,
                                               "Legacy32 guest Objective-C method has no IMP");
                }
                pendingGuestTransfer_ = AOT32GuestTransfer{method->guestIMP};
                return core::Status::ok();
            }
            if (!memory_.validate(classAddress, 2U * sizeof(uint32_t), MemoryAccess::Read))
                break;
            uint32_t superclass = 0;
            status = readGuestU32(memory_, classAddress + sizeof(uint32_t), superclass);
            if (!status)
                return status;
            if (superclass == classAddress)
                break;
            classAddress = superclass;
        }

        constexpr std::string_view kObjCClassPrefix = "_OBJC_CLASS_$_";
        const auto* importedSuperclass = imports_.find(classAddress);
        if (importedSuperclass != nullptr &&
            importedSuperclass->symbolName.starts_with(kObjCClassPrefix)) {
            status = resolveReceiver(receiverValue, hostReceiver, receiverKind);
            if (!status) {
                return core::Status::error(status.code, status.message +
                                                            " while bridging inherited selector " +
                                                            selectorName);
            }
        } else {
            std::string message = "Legacy32 guest Objective-C method is unresolved: ";
            message += selectorName;
            if (const auto className = objcCatalog_.guestClassName(dispatchClassAddress);
                className.has_value()) {
                message += " on ";
                message += *className;
            }
            if (importedSuperclass != nullptr) {
                message += " (platform superclass ";
                message += importedSuperclass->symbolName;
                message += ")";
            }
            return unsupported(message);
        }
    }

    if (!bridgedGuestConstantString) {
        status = resolveReceiver(receiverValue, hostReceiver, receiverKind);
        if (!status) {
            return core::Status::error(status.code,
                                       status.message + " while sending selector " + selectorName);
        }
    }
    const bool classMethod = receiverKind == ObjC32ProxyKind::Class;
    std::string className;
    status = objcRuntime_->className(hostReceiver, classMethod, className);
    if (!status)
        return status;

    // A guest category attached to a platform class participates in normal
    // Objective-C dispatch before the host implementation. `self` remains the
    // guest object/proxy, so category code can freely message UIKit/Foundation.
    if (const auto category = objcCatalog_.lookup(className, selectorName, classMethod);
        category.has_value() && category->guestClassAddress == 0 && category->guestIMP != 0) {
        pendingGuestTransfer_ = AOT32GuestTransfer{category->guestIMP};
        return core::Status::ok();
    }

    if (!structureReturn && classMethod && className == "NSBundle" &&
        selectorName == "mainBundle") {
        Legacy32FoundationBundleBridge bundleBridge(files_, objcRuntime_.get(), guestBundlePath_);
        uintptr_t bundleObject = 0;
        status = bundleBridge.createMainBundle(hostReceiver, bundleObject);
        if (!status)
            return status;
        return proxyForHost(bundleObject, ObjC32ProxyKind::Object, state.r[0]);
    }

    if (!structureReturn && !classMethod && className == "NSBundle" &&
        (selectorName == "load" || selectorName == "principalClass")) {
        Legacy32FoundationBundleBridge bundleBridge(files_, objcRuntime_.get(), guestBundlePath_);
        std::string principalName;
        status = bundleBridge.principalClassName(hostReceiver, principalName);
        if (!status) return status;
        const auto guestClass = principalName.empty()
            ? std::optional<uint32_t>{}
            : objcCatalog_.guestClassAddress(principalName);
        if (selectorName == "load") {
            state.r[0] = guestClass.has_value() ? 1U : 0U;
            return core::Status::ok();
        }
        state.r[0] = guestClass.value_or(0U);
        return core::Status::ok();
    }

    if (!structureReturn && classMethod && className == "NSString" &&
        selectorName == "stringWithFormat:") {
        return invokeNSStringFormat(state);
    }

    if (!structureReturn && !classMethod && selectorName == "appendFormat:") {
        return invokeNSStringAppendFormat(hostReceiver, state);
    }

    // Foundation's nil-terminated collection initializers are true Objective-C
    // varargs. A 32-bit guest cannot expose that va_list directly to the 64-bit
    // host ABI, so collect the guest object words and invoke the equivalent
    // non-variadic pointer+count initializer instead.
    if (!structureReturn && !classMethod && selectorName == "initWithObjects:") {
        constexpr size_t kMaximumVariadicObjects = 4096U;
        std::vector<uintptr_t> hostObjects;
        hostObjects.reserve(8U);
        for (size_t index = 0; index < kMaximumVariadicObjects; ++index) {
            uint32_t guestObject = 0U;
            if (index == 0U) {
                guestObject = state.r[2];
            } else if (index == 1U) {
                guestObject = state.r[3];
            } else {
                const uint64_t stackOffset =
                    static_cast<uint64_t>(index - 2U) * sizeof(uint32_t);
                if (stackOffset > std::numeric_limits<uint32_t>::max())
                    return invalid("Legacy32 variadic collection stack offset overflows");
                status = readGuestU32(memory_,
                                      state.sp + static_cast<uint32_t>(stackOffset),
                                      guestObject);
                if (!status)
                    return status;
            }
            if (guestObject == 0U)
                break;

            uintptr_t hostObject = 0U;
            ObjC32ProxyKind kind = ObjC32ProxyKind::Object;
            status = resolveReceiver(guestObject, hostObject, kind);
            if (!status) {
                return core::Status::error(
                    status.code,
                    status.message + " while bridging initWithObjects: argument " +
                        std::to_string(index));
            }
            hostObjects.push_back(hostObject);
            if (index + 1U == kMaximumVariadicObjects) {
                return invalid("Legacy32 initWithObjects: is missing its nil terminator");
            }
        }

        ObjC32HostMethod countedMethod;
        status = objcRuntime_->describeMethod(
            hostReceiver, "initWithObjects:count:", false, countedMethod);
        if (!status)
            return status;
        if (countedMethod.arguments.size() != 4U) {
            return core::Status::error(
                core::StatusCode::IntegrityFailure,
                "Legacy32 initWithObjects:count: host signature is unexpected");
        }

        std::array<ObjC32HostArgument, 2> args;
        args[0].type = countedMethod.arguments[2];
        args[0].bytes.assign(args[0].type.size, 0U);
        args[1].type = countedMethod.arguments[3];
        args[1].bytes.assign(args[1].type.size, 0U);
        encodeUnsigned(reinterpret_cast<uintptr_t>(hostObjects.data()), args[0].bytes);
        encodeUnsigned(hostObjects.size(), args[1].bytes);

        ObjC32HostResult result;
        status = objcRuntime_->invoke(hostReceiver, countedMethod, args, result);
        if (!status)
            return status;
        const uintptr_t hostValue =
            static_cast<uintptr_t>(decodeUnsigned(result.bytes));
        return proxyForHost(hostValue, ObjC32ProxyKind::Object, state.r[0]);
    }

    // Comparator blocks are guest ARM32 closures. Until the generic host->guest
    // block callback bridge can re-enter Dynarmic safely, preserve collection
    // contents in their existing deterministic order instead of exposing a
    // 32-bit block literal to the 64-bit Foundation runtime.
    if (!structureReturn && !classMethod && selectorName == "sortUsingComparator:") {
        return core::Status::ok();
    }
    if (!structureReturn && !classMethod && selectorName == "sortedArrayUsingComparator:") {
        state.r[0] = receiverValue;
        return core::Status::ok();
    }

    ObjC32HostMethod hostMethod;
    status = objcRuntime_->describeMethod(hostReceiver, selectorName, classMethod, hostMethod);
    if (!status)
        return status;

    // Objective-C collection constructors take C arrays of id. ARM32 stores
    // each reference in four bytes while the host runtime consumes eight-byte
    // pointers, so those arrays must be widened element-by-element.
    if (!structureReturn && classMethod &&
        (selectorName == "arrayWithObjects:count:" || selectorName == "setWithObjects:count:")) {
        if (hostMethod.arguments.size() != 4U) {
            return core::Status::error(core::StatusCode::IntegrityFailure,
                                       "Legacy32 collection constructor signature is unexpected");
        }
        const uint32_t guestObjects = state.r[2];
        const uint32_t count = state.r[3];
        if (count > 65536U || (count != 0 && guestObjects == 0)) {
            return invalid("Legacy32 collection constructor arguments are invalid");
        }
        std::vector<uintptr_t> hostObjects(count, 0);
        for (uint32_t index = 0; index < count; ++index) {
            uint32_t guestObject = 0;
            status = readGuestU32(memory_, guestObjects + index * sizeof(uint32_t), guestObject);
            if (!status)
                return status;
            ObjC32ProxyKind kind = ObjC32ProxyKind::Object;
            status = resolveReceiver(guestObject, hostObjects[index], kind);
            if (!status)
                return core::Status::error(
                    status.code, status.message + " while widening collection object index " +
                                     std::to_string(index));
        }
        ObjC32HostArgument objectsArg;
        objectsArg.type = hostMethod.arguments[2];
        objectsArg.bytes.assign(objectsArg.type.size, 0);
        encodeUnsigned(reinterpret_cast<uintptr_t>(hostObjects.data()), objectsArg.bytes);
        ObjC32HostArgument countArg;
        countArg.type = hostMethod.arguments[3];
        countArg.bytes.assign(countArg.type.size, 0);
        encodeUnsigned(count, countArg.bytes);
        const std::array<ObjC32HostArgument, 2> args = {std::move(objectsArg), std::move(countArg)};
        ObjC32HostResult result;
        status = objcRuntime_->invoke(hostReceiver, hostMethod, args, result);
        if (!status)
            return status;
        const uintptr_t hostValue = static_cast<uintptr_t>(decodeUnsigned(result.bytes));
        return proxyForHost(hostValue, ObjC32ProxyKind::Object, state.r[0]);
    }

    if (!structureReturn && classMethod && selectorName == "dictionaryWithObjects:forKeys:count:") {
        if (hostMethod.arguments.size() != 5U) {
            return core::Status::error(core::StatusCode::IntegrityFailure,
                                       "Legacy32 dictionary constructor signature is unexpected");
        }
        const uint32_t guestObjects = state.r[2];
        const uint32_t guestKeys = state.r[3];
        uint32_t count = 0;
        status = readGuestU32(memory_, state.sp, count);
        if (!status)
            return status;
        if (count > 65536U || (count != 0 && (guestObjects == 0 || guestKeys == 0))) {
            return invalid("Legacy32 dictionary constructor arguments are invalid");
        }
        std::vector<uintptr_t> hostObjects(count, 0), hostKeys(count, 0);
        for (uint32_t index = 0; index < count; ++index) {
            uint32_t guestObject = 0, guestKey = 0;
            status = readGuestU32(memory_, guestObjects + index * sizeof(uint32_t), guestObject);
            if (!status)
                return status;
            status = readGuestU32(memory_, guestKeys + index * sizeof(uint32_t), guestKey);
            if (!status)
                return status;
            ObjC32ProxyKind kind = ObjC32ProxyKind::Object;
            status = resolveReceiver(guestObject, hostObjects[index], kind);
            if (!status)
                return core::Status::error(
                    status.code, status.message + " while widening dictionary object index " +
                                     std::to_string(index));
            status = resolveReceiver(guestKey, hostKeys[index], kind);
            if (!status)
                return core::Status::error(
                    status.code, status.message + " while widening dictionary key index " +
                                     std::to_string(index));
        }
        std::array<ObjC32HostArgument, 3> args;
        args[0].type = hostMethod.arguments[2];
        args[0].bytes.assign(args[0].type.size, 0);
        args[1].type = hostMethod.arguments[3];
        args[1].bytes.assign(args[1].type.size, 0);
        args[2].type = hostMethod.arguments[4];
        args[2].bytes.assign(args[2].type.size, 0);
        encodeUnsigned(reinterpret_cast<uintptr_t>(hostObjects.data()), args[0].bytes);
        encodeUnsigned(reinterpret_cast<uintptr_t>(hostKeys.data()), args[1].bytes);
        encodeUnsigned(count, args[2].bytes);
        ObjC32HostResult result;
        status = objcRuntime_->invoke(hostReceiver, hostMethod, args, result);
        if (!status)
            return status;
        const uintptr_t hostValue = static_cast<uintptr_t>(decodeUnsigned(result.bytes));
        return proxyForHost(hostValue, ObjC32ProxyKind::Object, state.r[0]);
    }

    if (!structureReturn && !classMethod &&
        selectorName == "countByEnumeratingWithState:objects:count:") {
        if (hostMethod.arguments.size() != 5U) {
            return core::Status::error(core::StatusCode::IntegrityFailure,
                                       "Legacy32 fast-enumeration host signature is unexpected");
        }
        const uint32_t guestStateAddress = state.r[2];
        const uint32_t guestObjectsAddress = state.r[3];
        uint32_t guestCapacity = 0;
        status = readGuestU32(memory_, state.sp, guestCapacity);
        if (!status)
            return status;
        if (guestStateAddress == 0 || guestObjectsAddress == 0 || guestCapacity == 0 ||
            guestCapacity > 4096U) {
            return invalid("Legacy32 fast-enumeration arguments are invalid");
        }
        status = memory_.validate(guestStateAddress, 8U * sizeof(uint32_t),
                                  MemoryAccess::Read | MemoryAccess::Write);
        if (!status)
            return status;
        const uint64_t objectsEnd = static_cast<uint64_t>(guestObjectsAddress) +
                                    static_cast<uint64_t>(guestCapacity) * sizeof(uint32_t);
        if (objectsEnd > std::numeric_limits<uint32_t>::max()) {
            return invalid("Legacy32 fast-enumeration object buffer overflows");
        }
        status = memory_.validate(guestObjectsAddress,
                                  static_cast<size_t>(guestCapacity) * sizeof(uint32_t),
                                  MemoryAccess::Write);
        if (!status)
            return status;

        constexpr uint64_t kMaximumHostEnumerationBatch = 65'536U;
        auto& bridgeState = fastEnumerationStates_[guestStateAddress];

        auto publishBatch = [&](std::span<const uintptr_t> items) -> core::Status {
            if (items.size() > guestCapacity) {
                return core::Status::error(
                    core::StatusCode::IntegrityFailure,
                    "Legacy32 fast-enumeration chunk exceeds guest capacity");
            }
            for (size_t index = 0; index < items.size(); ++index) {
                uint32_t guestObject = 0;
                auto itemStatus = proxyForHost(items[index], ObjC32ProxyKind::Object, guestObject);
                if (!itemStatus)
                    return itemStatus;
                itemStatus = writeGuestU32(
                    memory_, guestObjectsAddress + static_cast<uint32_t>(index * sizeof(uint32_t)),
                    guestObject);
                if (!itemStatus)
                    return itemStatus;
            }
            auto itemStatus = writeGuestU32(memory_, guestStateAddress,
                                            static_cast<uint32_t>(bridgeState.hostState[0]));
            if (!itemStatus)
                return itemStatus;
            itemStatus = writeGuestU32(memory_, guestStateAddress + 4U, guestObjectsAddress);
            if (!itemStatus)
                return itemStatus;
            const uint32_t guestMutationSlot = guestStateAddress + 12U;
            itemStatus = writeGuestU32(memory_, guestStateAddress + 8U, guestMutationSlot);
            if (!itemStatus)
                return itemStatus;
            itemStatus = writeGuestU32(memory_, guestMutationSlot, 0U);
            if (!itemStatus)
                return itemStatus;
            state.r[0] = static_cast<uint32_t>(items.size());
            return core::Status::ok();
        };

        if (bridgeState.pendingOffset < bridgeState.pendingItems.size()) {
            const size_t remaining = bridgeState.pendingItems.size() - bridgeState.pendingOffset;
            const size_t chunkSize = std::min<size_t>(guestCapacity, remaining);
            status = publishBatch(std::span<const uintptr_t>(bridgeState.pendingItems)
                                      .subspan(bridgeState.pendingOffset, chunkSize));
            if (!status)
                return status;
            bridgeState.pendingOffset += chunkSize;
            if (bridgeState.pendingOffset == bridgeState.pendingItems.size()) {
                bridgeState.pendingItems.clear();
                bridgeState.pendingOffset = 0;
            }
            return core::Status::ok();
        }

        std::vector<uintptr_t> hostItems(guestCapacity, 0);
        std::vector<ObjC32HostArgument> arguments;
        arguments.reserve(3);
        auto pointerArgument = [&](const ObjC32HostType& type, uintptr_t value) {
            ObjC32HostArgument argument;
            argument.type = type;
            argument.bytes.assign(type.size, 0);
            encodeUnsigned(value, argument.bytes);
            arguments.push_back(std::move(argument));
        };
        pointerArgument(hostMethod.arguments[2],
                        reinterpret_cast<uintptr_t>(bridgeState.hostState.data()));
        pointerArgument(hostMethod.arguments[3], reinterpret_cast<uintptr_t>(hostItems.data()));
        ObjC32HostArgument capacityArgument;
        capacityArgument.type = hostMethod.arguments[4];
        capacityArgument.bytes.assign(capacityArgument.type.size, 0);
        encodeUnsigned(guestCapacity, capacityArgument.bytes);
        arguments.push_back(std::move(capacityArgument));

        ObjC32HostResult hostResult;
        status = objcRuntime_->invoke(hostReceiver, hostMethod, arguments, hostResult);
        if (!status)
            return status;
        const uint64_t returned64 = decodeUnsigned(hostResult.bytes);
        if (returned64 > kMaximumHostEnumerationBatch) {
            return core::Status::error(core::StatusCode::ResourceExhausted,
                                       "Legacy32 fast-enumeration host batch exceeds safety limit");
        }
        const size_t returned = static_cast<size_t>(returned64);
        const uintptr_t hostItemsPointer = static_cast<uintptr_t>(bridgeState.hostState[1]);
        const uintptr_t suppliedItemsPointer = reinterpret_cast<uintptr_t>(hostItems.data());
        const uintptr_t* enumerated = hostItemsPointer != 0U
                                          ? reinterpret_cast<const uintptr_t*>(hostItemsPointer)
                                          : hostItems.data();
        if (returned > guestCapacity &&
            (hostItemsPointer == 0U || hostItemsPointer == suppliedItemsPointer)) {
            return core::Status::error(
                core::StatusCode::IntegrityFailure,
                "Legacy32 fast-enumeration host overflowed the supplied object buffer");
        }
        if (returned == 0U) {
            state.r[0] = 0U;
            fastEnumerationStates_.erase(guestStateAddress);
            return core::Status::ok();
        }
        if (returned <= guestCapacity) {
            return publishBatch(std::span<const uintptr_t>(enumerated, returned));
        }

        bridgeState.pendingItems.assign(enumerated, enumerated + returned);
        bridgeState.pendingOffset = 0;
        const size_t chunkSize = std::min<size_t>(guestCapacity, bridgeState.pendingItems.size());
        status =
            publishBatch(std::span<const uintptr_t>(bridgeState.pendingItems).first(chunkSize));
        if (!status)
            return status;
        bridgeState.pendingOffset = chunkSize;
        return core::Status::ok();
        return core::Status::ok();
    }

    ObjCMethodSignature guestSignature;
    if (const auto descriptor = objcCatalog_.lookup(className, selectorName, classMethod);
        descriptor.has_value()) {
        status = ObjCTypeEncoding::parseMethod(descriptor->guestEncoding, guestSignature);
    } else {
        status = synthesizeGuestSignature(hostMethod, guestSignature);
    }
    if (!status)
        return status;

    AppleARM32CallLayout layout;
    status = AppleARM32CallPlanner::plan(guestSignature, layout);
    if (!status)
        return status;
    if (layout.hiddenStructReturnPointer != structureReturn) {
        return core::Status::error(core::StatusCode::IntegrityFailure,
                                   "Legacy32 objc_msgSend variant disagrees with guest return ABI");
    }
    if (guestSignature.arguments.size() != hostMethod.arguments.size()) {
        return core::Status::error(core::StatusCode::IntegrityFailure,
                                   "Legacy32 guest/host Objective-C argument counts disagree");
    }

    struct ObjectOutBridge {
        uint32_t guestAddress = 0;
        uintptr_t hostObject = 0;
    };
    std::vector<ObjC32HostArgument> hostArguments;
    hostArguments.reserve(guestSignature.arguments.size() - 2U);
    std::deque<std::string> stableStrings;
    std::deque<ObjectOutBridge> objectOutBridges;
    for (size_t index = 2; index < layout.arguments.size(); ++index) {
        std::vector<uint8_t> guestBytes;
        status = readArgument(layout.arguments[index], state, memory_, guestBytes);
        if (!status)
            return status;
        const BridgeType& guestType = guestSignature.arguments[index];
        const ObjC32HostType& hostType = hostMethod.arguments[index];
        ObjC32HostArgument argument;
        argument.type = hostType;
        argument.bytes.assign(hostType.size, 0);

        if (guestType.encoding == "@?" && hostType.kind == BridgeValueKind::Pointer) {
            // Compatibility shims may explicitly request the raw ARM32 block pointer
            // instead of a host block object. This preserves callback identity without
            // pretending guest block storage is ABI-compatible with arm64 blocks.
            encodeUnsigned(decodeUnsigned(guestBytes), argument.bytes);
        } else if (guestType.kind == BridgeValueKind::Object ||
                   guestType.kind == BridgeValueKind::Class ||
                   guestType.kind == BridgeValueKind::Selector) {
            const uint32_t guestReference = static_cast<uint32_t>(decodeUnsigned(guestBytes));
            uintptr_t hostReference = 0;
            if (guestType.kind == BridgeValueKind::Selector) {
                std::string selector;
                status = resolveSelectorName(guestReference, selector);
                if (!status)
                    return status;
                hostReference = objcRuntime_->resolveSelector(selector);
            } else {
                ObjC32ProxyKind kind = ObjC32ProxyKind::Object;
                status = resolveReceiver(guestReference, hostReference, kind);
                if (!status) {
                    return core::Status::error(status.code,
                                               status.message + " while bridging argument " +
                                                   std::to_string(index - 2U) + " for " +
                                                   className + " " + selectorName);
                }
            }
            encodeUnsigned(hostReference, argument.bytes);
        } else if (guestType.kind == BridgeValueKind::SignedInteger) {
            encodeUnsigned(static_cast<uint64_t>(decodeSigned(guestBytes)), argument.bytes);
        } else if (guestType.kind == BridgeValueKind::UnsignedInteger ||
                   guestType.kind == BridgeValueKind::Bool) {
            encodeUnsigned(decodeUnsigned(guestBytes), argument.bytes);
        } else if (guestType.kind == BridgeValueKind::Float &&
                   hostType.kind == BridgeValueKind::Float) {
            std::copy_n(guestBytes.begin(), std::min(guestBytes.size(), argument.bytes.size()),
                        argument.bytes.begin());
        } else if (guestType.kind == BridgeValueKind::Float &&
                   hostType.kind == BridgeValueKind::Double) {
            float guestValue = 0.0f;
            std::memcpy(&guestValue, guestBytes.data(), sizeof(guestValue));
            const double hostValue = static_cast<double>(guestValue);
            std::memcpy(argument.bytes.data(), &hostValue, sizeof(hostValue));
        } else if (guestType.kind == BridgeValueKind::Double &&
                   hostType.kind == BridgeValueKind::Float) {
            double guestValue = 0.0;
            std::memcpy(&guestValue, guestBytes.data(), sizeof(guestValue));
            const float hostValue = static_cast<float>(guestValue);
            std::memcpy(argument.bytes.data(), &hostValue, sizeof(hostValue));
        } else if (guestType.kind == BridgeValueKind::Double &&
                   hostType.kind == BridgeValueKind::Double) {
            std::copy_n(guestBytes.begin(), std::min(guestBytes.size(), argument.bytes.size()),
                        argument.bytes.begin());
        } else if (guestType.kind == BridgeValueKind::CString) {
            const uint32_t pointer = static_cast<uint32_t>(decodeUnsigned(guestBytes));
            if (pointer != 0) {
                stableStrings.emplace_back();
                status = memory_.readCString(pointer, kMaximumCString, stableStrings.back());
                if (!status)
                    return status;
                encodeUnsigned(reinterpret_cast<uintptr_t>(stableStrings.back().c_str()),
                               argument.bytes);
            }
        } else if (isObjectOutPointer(guestType, hostType, selectorName, index - 2U,
                                      guestSignature.arguments.size() - 2U)) {
            const uint32_t pointer = static_cast<uint32_t>(decodeUnsigned(guestBytes));
            if (pointer != 0U) {
                status = memory_.validate(pointer, sizeof(uint32_t), MemoryAccess::Write);
                if (!status)
                    return status;
                objectOutBridges.push_back(ObjectOutBridge{pointer, 0U});
                encodeUnsigned(reinterpret_cast<uintptr_t>(&objectOutBridges.back().hostObject),
                               argument.bytes);
            }
        } else if (guestType.kind == BridgeValueKind::Pointer) {
            const uint32_t pointer = static_cast<uint32_t>(decodeUnsigned(guestBytes));
            if (pointer != 0U) {
                if (const auto opaque = resolveOpaquePointer(pointer); opaque.has_value()) {
                    encodeUnsigned(*opaque, argument.bytes);
                } else {
                    status = memory_.validate(pointer, 1, MemoryAccess::Read);
                    if (!status)
                        return status;
                    encodeUnsigned(reinterpret_cast<uintptr_t>(memory_.base() + pointer),
                                   argument.bytes);
                }
            }
        } else if (guestType.kind == BridgeValueKind::Aggregate) {
            status = convertAggregateGuestToHost(guestType, hostType, guestBytes, argument.bytes);
            if (!status)
                return status;
        } else {
            return unsupported("Legacy32 Objective-C argument kind is not bridgeable for " +
                               className + " " + selectorName + " argument " +
                               std::to_string(index - 2U) + " guest=" + guestType.encoding +
                               " host=" + hostType.encoding);
        }
        hostArguments.push_back(std::move(argument));
    }

    Legacy32FoundationFileBridge foundationFiles(files_, objcRuntime_.get());
    status = foundationFiles.rewritePathArguments(className, selectorName, hostArguments);
    if (!status)
        return status;

    auto installTargetSelectorCallback = [&](size_t targetIndex, size_t selectorIndex,
                                             std::string_view source) -> core::Status {
        if (targetIndex >= hostArguments.size() || selectorIndex >= hostArguments.size())
            return core::Status::error(core::StatusCode::IntegrityFailure,
                                       std::string(source) + " callback ABI is incomplete");
        const uintptr_t target =
            static_cast<uintptr_t>(decodeUnsigned(hostArguments[targetIndex].bytes));
        const uintptr_t callbackSelector =
            static_cast<uintptr_t>(decodeUnsigned(hostArguments[selectorIndex].bytes));
        if (target == 0U || callbackSelector == 0U)
            return core::Status::ok();
        std::string callbackName;
        auto callbackStatus = objcRuntime_->selectorName(callbackSelector, callbackName);
        if (!callbackStatus)
            return callbackStatus;
        const size_t objectArguments =
            static_cast<size_t>(std::count(callbackName.begin(), callbackName.end(), ':'));
        if (objectArguments > 1U) {
            return unsupported(std::string(source) +
                               " callback has more than one object argument: " + callbackName);
        }
        return objcRuntime_->installGuestCallback(target, callbackName, objectArguments);
    };

    if (!classMethod && selectorName == "performSelector:withObject:afterDelay:") {
        if (hostArguments.size() != 3U || hostArguments[2].bytes.size() < sizeof(double)) {
            return core::Status::error(core::StatusCode::IntegrityFailure,
                                       "delayed performSelector callback ABI is incomplete");
        }
        const uintptr_t callbackSelector =
            static_cast<uintptr_t>(decodeUnsigned(hostArguments[0].bytes));
        if (callbackSelector != 0U) {
            std::string callbackName;
            status = objcRuntime_->selectorName(callbackSelector, callbackName);
            if (!status) return status;
            const size_t objectArguments =
                static_cast<size_t>(std::count(callbackName.begin(), callbackName.end(), ':'));
            if (objectArguments > 1U) {
                return unsupported("delayed performSelector callback has more than one object argument: " +
                                   callbackName);
            }
            if (const auto method = guestInstanceMethod(receiverValue, callbackName);
                method.has_value()) {
                double delaySeconds = 0.0;
                std::memcpy(&delaySeconds, hostArguments[2].bytes.data(), sizeof(delaySeconds));
                if (!std::isfinite(delaySeconds))
                    return invalid("delayed performSelector received a non-finite delay");
                constexpr double kMaximumDelaySeconds = 7.0 * 24.0 * 60.0 * 60.0;
                delaySeconds = std::clamp(delaySeconds, 0.0, kMaximumDelaySeconds);
                const uint64_t delayMicros = static_cast<uint64_t>(delaySeconds * 1'000'000.0);
                const uint64_t now = monotonicMicros();
                const uint64_t due = delayMicros > std::numeric_limits<uint64_t>::max() - now
                    ? std::numeric_limits<uint64_t>::max()
                    : now + delayMicros;
                const uint32_t argument = objectArguments == 1U ? state.r[3] : 0U;
                deferredObjCCallbacks_.push_back(
                    DeferredObjCCallback{due, receiverValue, *method, argument, objectArguments == 1U});
                state.r[0] = 0U;
                return core::Status::ok();
            }
        }
    }

    if (!classMethod && className == "NSNotificationCenter" &&
        selectorName == "addObserver:selector:name:object:") {
        status = installTargetSelectorCallback(0U, 1U, "NSNotificationCenter");
        if (!status)
            return status;
    } else if (classMethod && className == "NSTimer" &&
               (selectorName == "scheduledTimerWithTimeInterval:target:selector:userInfo:repeats:" ||
                selectorName == "timerWithTimeInterval:target:selector:userInfo:repeats:")) {
        status = installTargetSelectorCallback(1U, 2U, "NSTimer");
        if (!status)
            return status;
    } else if (selectorName == "performSelector:" ||
               selectorName == "performSelector:withObject:" ||
               selectorName == "performSelector:withObject:withObject:" ||
               selectorName == "performSelector:withObject:afterDelay:" ||
               selectorName == "performSelectorOnMainThread:withObject:waitUntilDone:") {
        if (hostArguments.empty()) {
            return core::Status::error(core::StatusCode::IntegrityFailure,
                                       "performSelector callback ABI is incomplete");
        }
        const uintptr_t callbackSelector =
            static_cast<uintptr_t>(decodeUnsigned(hostArguments[0].bytes));
        if (callbackSelector != 0U) {
            std::string callbackName;
            status = objcRuntime_->selectorName(callbackSelector, callbackName);
            if (!status)
                return status;
            const size_t objectArguments =
                static_cast<size_t>(std::count(callbackName.begin(), callbackName.end(), ':'));
            if (objectArguments > 1U) {
                return unsupported("performSelector callback has more than one object argument: " +
                                   callbackName);
            }

            // UIKit-owned selectors already exist on the host compatibility shadow, so
            // installing a host-to-guest trampoline would leave the inherited host method
            // in place. Route visual invalidation through the guest object's semantic layer
            // machinery instead; this mirrors UIKit's deferred display pass without ever
            // executing ARM32 from the AppKit/Foundation call stack.
            if (!classMethod &&
                (callbackName == "setNeedsDisplay" || callbackName == "setNeedsDisplayInRect:")) {
                bool handled = false;
                status = beginUIKitLayerOperation(receiverValue, true, state, handled);
                if (!status || handled)
                    return status;
            }

            status = objcRuntime_->installGuestCallback(hostReceiver, callbackName, objectArguments);
            if (!status)
                return status;
        }
    }

    ObjC32HostResult hostResult;
    status = objcRuntime_->invoke(hostReceiver, hostMethod, hostArguments, hostResult);
    if (!status)
        return status;
    for (const auto& output : objectOutBridges) {
        uint32_t guestObject = 0;
        status = proxyForHost(output.hostObject, ObjC32ProxyKind::Object, guestObject);
        if (!status)
            return status;
        status = writeGuestU32(memory_, output.guestAddress, guestObject);
        if (!status)
            return status;
    }
    auto scheduleUIKitCallbacks = [&]() -> core::Status {
        // A synchronous guest UIKit continuation (for example +layerClass,
        // CALayer -init or -display) must run to completion before unrelated
        // host->guest lifecycle/table callbacks are injected. Otherwise a
        // queued main-thread callback can overwrite the continuation return
        // path and strand the active layer operation.
        if (!uikitLayerStack_.empty())
            return core::Status::ok();
        bool scheduled = false;
        auto callbackStatus = schedulePendingUIKitLifecycle(state, true, scheduled);
        if (!callbackStatus || scheduled)
            return callbackStatus;
        return schedulePendingUIKitTableReload(state, true, scheduled);
    };
    const BridgeType& guestReturn = guestSignature.returnType;
    if (guestReturn.kind == BridgeValueKind::Void)
        return scheduleUIKitCallbacks();

    std::vector<uint8_t> guestResult;
    if (guestReturn.kind == BridgeValueKind::Object || guestReturn.kind == BridgeValueKind::Class ||
        guestReturn.kind == BridgeValueKind::Selector) {
        uintptr_t hostValue = static_cast<uintptr_t>(decodeUnsigned(hostResult.bytes));
        if (guestReturn.kind == BridgeValueKind::Object) {
            Legacy32FoundationBundleBridge bundleBridge(files_, objcRuntime_.get(),
                                                        guestBundlePath_);
            status = bundleBridge.rewriteReturnedPath(className, selectorName, hostValue);
            if (!status)
                return status;
        }
        uint32_t proxy = 0;
        const ObjC32ProxyKind proxyKind =
            guestReturn.kind == BridgeValueKind::Class      ? ObjC32ProxyKind::Class
            : guestReturn.kind == BridgeValueKind::Selector ? ObjC32ProxyKind::Selector
                                                            : ObjC32ProxyKind::Object;
        status = proxyForHost(hostValue, proxyKind, proxy);
        if (!status)
            return status;
        guestResult.resize(4);
        encodeUnsigned(proxy, guestResult);
    } else if (guestReturn.kind == BridgeValueKind::SignedInteger ||
               guestReturn.kind == BridgeValueKind::UnsignedInteger ||
               guestReturn.kind == BridgeValueKind::Bool) {
        guestResult.resize(guestReturn.guestSize);
        encodeUnsigned(decodeUnsigned(hostResult.bytes), guestResult);
    } else if (guestReturn.kind == BridgeValueKind::Float &&
               hostMethod.returnType.kind == BridgeValueKind::Double) {
        double hostValue = 0.0;
        std::memcpy(&hostValue, hostResult.bytes.data(), sizeof(hostValue));
        const float guestValue = static_cast<float>(hostValue);
        guestResult.resize(sizeof(guestValue));
        std::memcpy(guestResult.data(), &guestValue, sizeof(guestValue));
    } else if (guestReturn.kind == BridgeValueKind::Double &&
               hostMethod.returnType.kind == BridgeValueKind::Float) {
        float hostValue = 0.0f;
        std::memcpy(&hostValue, hostResult.bytes.data(), sizeof(hostValue));
        const double guestValue = static_cast<double>(hostValue);
        guestResult.resize(sizeof(guestValue));
        std::memcpy(guestResult.data(), &guestValue, sizeof(guestValue));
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
            if (!status)
                return status;
            status = heap_.allocate(value.size() + 1U, guestPointer);
            if (!status)
                return status;
            std::memcpy(memory_.base() + guestPointer, value.c_str(), value.size() + 1U);
        }
        guestResult.resize(sizeof(uint32_t));
        encodeUnsigned(guestPointer, guestResult);
    } else if (guestReturn.kind == BridgeValueKind::Pointer && !classMethod &&
               (selectorName == "bytes" || selectorName == "mutableBytes")) {
        const uintptr_t hostPointer = static_cast<uintptr_t>(decodeUnsigned(hostResult.bytes));
        ObjC32HostMethod lengthMethod;
        status = objcRuntime_->describeMethod(hostReceiver, "length", false, lengthMethod);
        if (!status)
            return status;
        if (lengthMethod.arguments.size() != 2U ||
            (lengthMethod.returnType.kind != BridgeValueKind::UnsignedInteger &&
             lengthMethod.returnType.kind != BridgeValueKind::SignedInteger)) {
            return core::Status::error(core::StatusCode::IntegrityFailure,
                                       "Legacy32 bytes bridge requires an integer length method");
        }
        ObjC32HostResult lengthResult;
        status = objcRuntime_->invoke(hostReceiver, lengthMethod, {}, lengthResult);
        if (!status)
            return status;
        const uint64_t length64 = decodeUnsigned(lengthResult.bytes);
        if (length64 > kMaximumHostBufferMirror) {
            return core::Status::error(core::StatusCode::ResourceExhausted,
                                       "Legacy32 host buffer mirror exceeds safety limit");
        }
        const size_t length = static_cast<size_t>(length64);
        if (length != 0U && hostPointer == 0U) {
            return core::Status::error(
                core::StatusCode::IntegrityFailure,
                "Legacy32 host buffer returned null bytes with non-zero length");
        }
        uint32_t guestPointer = 0;
        if (length != 0U) {
            status = heap_.allocate(length, guestPointer);
            if (!status)
                return status;
            std::memcpy(memory_.base() + guestPointer, reinterpret_cast<const void*>(hostPointer),
                        length);
        }
        guestResult.resize(sizeof(uint32_t));
        encodeUnsigned(guestPointer, guestResult);
    } else if (guestReturn.kind == BridgeValueKind::Pointer) {
        const uintptr_t hostPointer = static_cast<uintptr_t>(decodeUnsigned(hostResult.bytes));
        uint32_t guestPointer = 0U;
        status = proxyOpaquePointer(hostPointer, guestPointer);
        if (!status)
            return status;
        guestResult.resize(sizeof(uint32_t));
        encodeUnsigned(guestPointer, guestResult);
    } else if (guestReturn.kind == BridgeValueKind::Aggregate) {
        status = convertAggregateHostToGuest(guestReturn, hostMethod.returnType, hostResult.bytes,
                                             guestResult);
        if (!status)
            return status;
    } else {
        return unsupported("Legacy32 Objective-C return kind is not bridgeable for " + className +
                           " " + selectorName + " guest=" + guestReturn.encoding +
                           " host=" + hostMethod.returnType.encoding);
    }

    if (layout.returnConvention == ARM32ReturnConvention::Indirect) {
        const uint32_t destination = state.r[0];
        status = memory_.write(destination, guestResult);
        if (!status)
            return status;
        return scheduleUIKitCallbacks();
    }
    state.r[0] = static_cast<uint32_t>(decodeUnsigned(
        std::span<const uint8_t>(guestResult).first(std::min<size_t>(4, guestResult.size()))));
    if (layout.returnConvention == ARM32ReturnConvention::R0R1 && guestResult.size() > 4) {
        state.r[1] = static_cast<uint32_t>(
            decodeUnsigned(std::span<const uint8_t>(guestResult)
                               .subspan(4, std::min<size_t>(4, guestResult.size() - 4))));
    }
    return scheduleUIKitCallbacks();
}

core::Status Legacy32PlatformRuntime::switchToNextGuestThread(Arm32State& state,
                                                                   bool& switched) {
    switched = false;
    auto makeReady = [&](size_t index) {
        auto& thread = guestThreads_[index];
        if (thread.runState == GuestThreadRunState::Ready ||
            thread.runState == GuestThreadRunState::Running ||
            thread.runState == GuestThreadRunState::Exited)
            return;
        thread.runState = GuestThreadRunState::Ready;
        readyGuestThreads_.push_back(index);
    };
    auto wakeSleeping = [&] {
        const uint64_t now = monotonicMicros();
        for (size_t index = 0; index < guestThreads_.size(); ++index) {
            auto& thread = guestThreads_[index];
            if (thread.runState == GuestThreadRunState::Sleeping &&
                thread.wakeDeadlineMicros <= now)
                makeReady(index);
        }
    };

    wakeSleeping();
    while (readyGuestThreads_.empty()) {
        uint64_t earliest = std::numeric_limits<uint64_t>::max();
        for (const auto& thread : guestThreads_) {
            if (thread.runState == GuestThreadRunState::Sleeping)
                earliest = std::min(earliest, thread.wakeDeadlineMicros);
        }
        if (earliest == std::numeric_limits<uint64_t>::max())
            return unsupported("Legacy32 guest threads are deadlocked with no runnable context");
        const uint64_t now = monotonicMicros();
        if (earliest > now)
            std::this_thread::sleep_for(std::chrono::microseconds(earliest - now));
        wakeSleeping();
    }

    size_t next = std::numeric_limits<size_t>::max();
    while (!readyGuestThreads_.empty()) {
        const size_t candidate = readyGuestThreads_.front();
        readyGuestThreads_.pop_front();
        if (candidate < guestThreads_.size() &&
            guestThreads_[candidate].runState == GuestThreadRunState::Ready) {
            next = candidate;
            break;
        }
    }
    if (next == std::numeric_limits<size_t>::max())
        return switchToNextGuestThread(state, switched);

    auto& thread = guestThreads_[next];
    thread.runState = GuestThreadRunState::Running;
    currentGuestThread_ = next;
    state = thread.state;
    const uint32_t target = state.pc | (state.thumb() ? 1U : 0U);
    if (target == 0U)
        return core::Status::error(core::StatusCode::IntegrityFailure,
                                   "Legacy32 scheduler selected a null guest PC");
    pendingGuestTransfer_ = AOT32GuestTransfer{target};
    switched = true;
    if (const char* trace = std::getenv("MOSAIC_LEGACY32_TRACE");
        trace != nullptr && trace[0] != '\0' && trace[0] != '0') {
        std::fprintf(stderr, "[legacy32-thread] switch handle=%08x pc=%08x sp=%08x\n",
                     thread.handle, target, state.sp);
    }
    return core::Status::ok();
}

void Legacy32PlatformRuntime::wakeGuestThreadWaiters(uint32_t mutex) {
    if (cAbiRecipes_.pthreadRuntime().mutexLocked(mutex))
        return;
    for (size_t index = 0; index < guestThreads_.size(); ++index) {
        auto& thread = guestThreads_[index];
        const bool mutexWait = thread.runState == GuestThreadRunState::WaitingMutex &&
                               thread.waitObject == mutex;
        const bool conditionWait = thread.runState == GuestThreadRunState::WaitingCondition &&
                                   thread.conditionSignaled && thread.waitMutex == mutex;
        if (!mutexWait && !conditionWait)
            continue;
        int32_t result = 0;
        auto status = cAbiRecipes_.pthreadRuntime().lockMutex(mutex, result, thread.handle);
        if (!status || result != 0)
            return;
        thread.state.r[0] = 0U;
        thread.waitObject = 0U;
        thread.waitMutex = 0U;
        thread.conditionSignaled = false;
        thread.runState = GuestThreadRunState::Ready;
        readyGuestThreads_.push_back(index);
        return;
    }
}

core::Status Legacy32PlatformRuntime::wakeCxxGuardWaiters(uint32_t guardAddress,
                                                          bool initialized) {
    if (initialized) {
        for (size_t index = 0; index < guestThreads_.size(); ++index) {
            auto& thread = guestThreads_[index];
            if (thread.runState != GuestThreadRunState::WaitingCxxGuard ||
                thread.waitObject != guardAddress) {
                continue;
            }
            thread.state.r[0] = 0U;
            thread.waitObject = 0U;
            thread.runState = GuestThreadRunState::Ready;
            readyGuestThreads_.push_back(index);
        }
        return core::Status::ok();
    }

    for (size_t index = 0; index < guestThreads_.size(); ++index) {
        auto& thread = guestThreads_[index];
        if (thread.runState != GuestThreadRunState::WaitingCxxGuard ||
            thread.waitObject != guardAddress) {
            continue;
        }
        Legacy32CxxAbiRuntime::GuardAcquireResult acquireResult;
        auto status = cxxAbi_.guardAcquire(guardAddress, thread.handle, acquireResult);
        if (!status)
            return status;
        if (acquireResult != Legacy32CxxAbiRuntime::GuardAcquireResult::Acquired) {
            return core::Status::error(
                core::StatusCode::IntegrityFailure,
                "Legacy32 aborted C++ guard could not transfer initialization ownership");
        }
        thread.state.r[0] = 1U;
        thread.waitObject = 0U;
        thread.runState = GuestThreadRunState::Ready;
        readyGuestThreads_.push_back(index);
        return core::Status::ok();
    }
    return core::Status::ok();
}

core::Status Legacy32PlatformRuntime::scheduleStdlibComparator(
    const Legacy32StdlibRuntime::CallbackRequest& request, Arm32State& state) {
    if (!request) return core::Status::ok();
    const uint32_t target = request.target;
    const uint32_t pc = target & ~uint32_t{1U};
    auto executable = memory_.validate(pc, 2U, MemoryAccess::Execute);
    if (!executable && !imports_.ownsCallable(pc))
        return invalid("Legacy32 stdlib comparator target is not executable");
    state.r[0] = request.first;
    state.r[1] = request.second;
    state.r[2] = 0U;
    state.r[3] = 0U;
    state.lr = kStdlibComparatorContinuation;
    pendingGuestTransfer_ = AOT32GuestTransfer{target};
    return core::Status::ok();
}

core::Status Legacy32PlatformRuntime::schedulePendingAudioQueueCallback(Arm32State& state) {
    if (audioQueueCallbackContext_.has_value()) return core::Status::ok();

    Legacy32AudioRuntime::CallbackRequest request;
    if (!audio_.pollCallback(request) || !request) return core::Status::ok();

    const uint32_t pc = request.target & ~uint32_t{1U};
    if (!memory_.validate(pc, 2U, MemoryAccess::Execute) && !imports_.ownsCallable(pc)) {
        return invalid("Legacy32 AudioQueue callback target is not executable");
    }

    AudioQueueCallbackContext context;
    context.returnState = state;
    audioQueueCallbackContext_ = context;
    state.r[0] = request.userData;
    state.r[1] = request.queue;
    state.r[2] = request.buffer;
    state.r[3] = 0U;
    state.lr = kAudioQueueCallbackContinuation;
    pendingGuestTransfer_ = AOT32GuestTransfer{request.target};
    return core::Status::ok();
}

core::Status Legacy32PlatformRuntime::invokePthreadCreate(Arm32State& state) {
    constexpr uint32_t kThreadStackSize = 1024U * 1024U;
    constexpr size_t kMaximumGuestThreads = 64U;
    const uint32_t threadOut = state.r[0];
    const uint32_t startRoutine = state.r[2];
    const uint32_t argument = state.r[3];
    if (startRoutine == 0U ||
        !memory_.validate(startRoutine & ~uint32_t{1U}, 2U, MemoryAccess::Execute)) {
        state.r[0] = EINVAL;
        return core::Status::ok();
    }
    if (guestThreads_.size() >= kMaximumGuestThreads || nextGuestThreadHandle_ < 0xf0ff5000U) {
        state.r[0] = EAGAIN;
        return core::Status::ok();
    }

    if (!currentGuestThread_.has_value()) {
        GuestThreadContext mainThread;
        mainThread.handle = nextGuestThreadHandle_;
        nextGuestThreadHandle_ -= 4U;
        mainThread.state = state;
        mainThread.runState = GuestThreadRunState::Running;
        guestThreads_.push_back(mainThread);
        currentGuestThread_ = 0U;
    }

    uint32_t stackBase = 0U;
    auto status = heap_.allocateZeroed(1U, kThreadStackSize, stackBase);
    if (!status) {
        state.r[0] = EAGAIN;
        return core::Status::ok();
    }
    const uint32_t handle = nextGuestThreadHandle_;
    nextGuestThreadHandle_ -= 4U;
    if (threadOut != 0U) {
        status = writeGuestU32(memory_, threadOut, handle);
        if (!status) {
            (void)heap_.deallocate(stackBase);
            return status;
        }
    }

    const size_t parentIndex = *currentGuestThread_;
    state.r[0] = 0U;
    Arm32State parentState = state;
    const uint32_t parentReturn = state.lr;
    parentState.pc = parentReturn & ~uint32_t{1U};
    parentState.setThumb((parentReturn & 1U) != 0U);
    auto& parent = guestThreads_[parentIndex];
    parent.state = parentState;
    parent.runState = GuestThreadRunState::Ready;
    // Run the newly created context immediately, but keep its direct creator at
    // the front of the queue. Nested pthread_create therefore returns to the
    // creating guest thread before unrelated older contexts.
    readyGuestThreads_.push_front(parentIndex);

    GuestThreadContext child;
    child.handle = handle;
    child.stackBase = stackBase;
    child.stackSize = kThreadStackSize;
    child.runState = GuestThreadRunState::Running;
    child.state = state;
    child.state.r.fill(0U);
    child.state.ext.fill(0U);
    child.state.r[0] = argument;
    child.state.sp = (stackBase + kThreadStackSize - 16U) & ~uint32_t{0xfU};
    child.state.lr = kPthreadThreadExitContinuation;
    child.state.pc = startRoutine & ~uint32_t{1U};
    child.state.setThumb((startRoutine & 1U) != 0U);
    child.state.fpscr = 0U;
    guestThreads_.push_back(child);
    currentGuestThread_ = guestThreads_.size() - 1U;
    state = child.state;
    pendingGuestTransfer_ = AOT32GuestTransfer{startRoutine};

    if (const char* trace = std::getenv("MOSAIC_LEGACY32_TRACE");
        trace != nullptr && trace[0] != '\0' && trace[0] != '0') {
        std::fprintf(stderr,
                     "[legacy32-thread] create handle=%08x start=%08x arg=%08x stack=%08x-%08x\n",
                     handle, startRoutine, argument, stackBase, stackBase + kThreadStackSize);
    }
    return core::Status::ok();
}

core::Status Legacy32PlatformRuntime::invokePthreadSetSchedParam(Arm32State& state) {
    const uint32_t handle = state.r[0];
    const bool known = std::any_of(guestThreads_.begin(), guestThreads_.end(),
                                   [&](const GuestThreadContext& thread) {
                                       return thread.handle == handle &&
                                              thread.runState != GuestThreadRunState::Exited;
                                   });
    state.r[0] = known || guestThreads_.empty() ? 0U : static_cast<uint32_t>(ESRCH);
    return core::Status::ok();
}

core::Status Legacy32PlatformRuntime::finishCurrentGuestThread(Arm32State& state) {
    if (!currentGuestThread_.has_value() || *currentGuestThread_ >= guestThreads_.size())
        return core::Status::error(core::StatusCode::IntegrityFailure,
                                   "Legacy32 pthread exit has no current guest thread");
    auto& current = guestThreads_[*currentGuestThread_];
    current.runState = GuestThreadRunState::Exited;
    if (current.stackBase != 0U) {
        (void)heap_.deallocate(current.stackBase);
        current.stackBase = 0U;
    }
    bool switched = false;
    auto status = switchToNextGuestThread(state, switched);
    if (!status)
        return status;
    if (!switched)
        return core::Status::error(core::StatusCode::IntegrityFailure,
                                   "Legacy32 pthread exit did not select a runnable thread");
    return core::Status::ok();
}

core::Status Legacy32PlatformRuntime::invokeScheduledPthread(std::string_view symbol,
                                                             Arm32State& state,
                                                             bool& handled) {
    handled = true;
    if (symbol == "pthread_create")
        return invokePthreadCreate(state);
    if (symbol == "pthread_setschedparam")
        return invokePthreadSetSchedParam(state);

    auto saveCurrentReturn = [&](GuestThreadRunState runState, uint32_t waitObject,
                                 uint32_t waitMutex, uint64_t wakeDeadline) -> core::Status {
        if (!currentGuestThread_.has_value() || *currentGuestThread_ >= guestThreads_.size())
            return core::Status::error(core::StatusCode::IntegrityFailure,
                                       "Legacy32 scheduler lost the current guest thread");
        Arm32State saved = state;
        const uint32_t rawReturn = state.lr;
        saved.pc = rawReturn & ~uint32_t{1U};
        saved.setThumb((rawReturn & 1U) != 0U);
        auto& thread = guestThreads_[*currentGuestThread_];
        thread.state = saved;
        thread.runState = runState;
        thread.waitObject = waitObject;
        thread.waitMutex = waitMutex;
        thread.wakeDeadlineMicros = wakeDeadline;
        return core::Status::ok();
    };

    if (symbol == "usleep") {
        if (guestThreads_.size() <= 1U) {
            handled = false;
            return core::Status::ok();
        }
        const uint32_t delay = std::min(state.r[0], 999999U);
        state.r[0] = 0U;
        auto status = saveCurrentReturn(GuestThreadRunState::Sleeping, 0U, 0U,
                                        monotonicMicros() + delay);
        if (!status) return status;
        bool switched = false;
        return switchToNextGuestThread(state, switched);
    }

    if (symbol == "pthread_cond_init" || symbol == "pthread_cond_destroy") {
        int32_t result = 0;
        auto status = symbol == "pthread_cond_init"
            ? cAbiRecipes_.pthreadRuntime().initializeCondition(state.r[0], state.r[1], result)
            : cAbiRecipes_.pthreadRuntime().destroyCondition(state.r[0], result);
        state.r[0] = static_cast<uint32_t>(result);
        return status;
    }

    if (symbol == "pthread_cond_signal") {
        const uint32_t condition = state.r[0];
        int32_t result = 0;
        auto status = cAbiRecipes_.pthreadRuntime().signalCondition(condition, result);
        state.r[0] = static_cast<uint32_t>(result);
        if (!status) return status;
        for (auto& thread : guestThreads_) {
            if (thread.runState == GuestThreadRunState::WaitingCondition &&
                thread.waitObject == condition) {
                thread.conditionSignaled = true;
                wakeGuestThreadWaiters(thread.waitMutex);
                break;
            }
        }
        return core::Status::ok();
    }

    if (symbol == "pthread_cond_broadcast") {
        const uint32_t condition = state.r[0];
        int32_t result = 0;
        auto status = cAbiRecipes_.pthreadRuntime().broadcastCondition(condition, result);
        state.r[0] = static_cast<uint32_t>(result);
        if (!status) return status;

        std::vector<uint32_t> mutexes;
        for (auto& thread : guestThreads_) {
            if (thread.runState != GuestThreadRunState::WaitingCondition ||
                thread.waitObject != condition) {
                continue;
            }
            thread.conditionSignaled = true;
            if (std::find(mutexes.begin(), mutexes.end(), thread.waitMutex) == mutexes.end())
                mutexes.push_back(thread.waitMutex);
        }
        for (const uint32_t mutex : mutexes)
            wakeGuestThreadWaiters(mutex);
        return core::Status::ok();
    }

    if (symbol == "pthread_cond_wait") {
        if (guestThreads_.size() <= 1U) {
            handled = false;
            return core::Status::ok();
        }
        const uint32_t condition = state.r[0];
        const uint32_t mutex = state.r[1];
        int32_t result = 0;
        const uint32_t owner = currentGuestThread_.has_value()
            ? guestThreads_[*currentGuestThread_].handle : 1U;
        auto status = cAbiRecipes_.pthreadRuntime().beginConditionWait(condition, mutex, result, owner);
        if (!status) return status;
        state.r[0] = static_cast<uint32_t>(result);
        status = saveCurrentReturn(GuestThreadRunState::WaitingCondition, condition, mutex, 0U);
        if (!status) return status;
        bool switched = false;
        return switchToNextGuestThread(state, switched);
    }

    if (symbol == "pthread_mutex_lock") {
        const uint32_t mutex = state.r[0];
        int32_t result = 0;
        const uint32_t owner = currentGuestThread_.has_value()
            ? guestThreads_[*currentGuestThread_].handle : 1U;
        auto status = cAbiRecipes_.pthreadRuntime().lockMutex(mutex, result, owner);
        if (status) {
            state.r[0] = static_cast<uint32_t>(result);
            return status;
        }
        if (status.code != core::StatusCode::Unsupported || guestThreads_.size() <= 1U)
            return status;
        state.r[0] = 0U;
        status = saveCurrentReturn(GuestThreadRunState::WaitingMutex, mutex, 0U, 0U);
        if (!status) return status;
        bool switched = false;
        return switchToNextGuestThread(state, switched);
    }

    if (symbol == "pthread_mutex_unlock") {
        const uint32_t mutex = state.r[0];
        int32_t result = 0;
        const uint32_t owner = currentGuestThread_.has_value()
            ? guestThreads_[*currentGuestThread_].handle : 1U;
        auto status = cAbiRecipes_.pthreadRuntime().unlockMutex(mutex, result, owner);
        state.r[0] = static_cast<uint32_t>(result);
        if (!status) return status;
        wakeGuestThreadWaiters(mutex);
        return core::Status::ok();
    }

    handled = false;
    return core::Status::ok();
}

core::Status Legacy32PlatformRuntime::invokeLibSystem(std::string_view symbol, Arm32State& state) {
    bool pthreadHandled = false;
    auto pthreadStatus = invokeScheduledPthread(symbol, state, pthreadHandled);
    if (pthreadHandled)
        return pthreadStatus;

    if (symbol == "cxa_guard_acquire") {
        const uint32_t guardAddress = state.r[0];
        const uint32_t owner = currentGuestThread_.has_value()
            ? guestThreads_[*currentGuestThread_].handle : 1U;
        Legacy32CxxAbiRuntime::GuardAcquireResult acquireResult;
        auto status = cxxAbi_.guardAcquire(guardAddress, owner, acquireResult);
        if (!status)
            return status;
        if (acquireResult == Legacy32CxxAbiRuntime::GuardAcquireResult::Initialized) {
            state.r[0] = 0U;
            return core::Status::ok();
        }
        if (acquireResult == Legacy32CxxAbiRuntime::GuardAcquireResult::Acquired) {
            state.r[0] = 1U;
            return core::Status::ok();
        }
        if (!currentGuestThread_.has_value() || guestThreads_.size() <= 1U) {
            return core::Status::error(
                core::StatusCode::IntegrityFailure,
                "Legacy32 C++ guard is pending without another runnable guest thread");
        }

        Arm32State saved = state;
        const uint32_t rawReturn = state.lr;
        saved.pc = rawReturn & ~uint32_t{1U};
        saved.setThumb((rawReturn & 1U) != 0U);
        auto& thread = guestThreads_[*currentGuestThread_];
        thread.state = saved;
        thread.runState = GuestThreadRunState::WaitingCxxGuard;
        thread.waitObject = guardAddress;
        thread.waitMutex = 0U;
        bool switched = false;
        return switchToNextGuestThread(state, switched);
    }
    if (symbol == "cxa_guard_release" || symbol == "cxa_guard_abort") {
        const uint32_t guardAddress = state.r[0];
        auto status = symbol == "cxa_guard_release"
            ? cxxAbi_.guardRelease(guardAddress)
            : cxxAbi_.guardAbort(guardAddress);
        if (!status)
            return status;
        return wakeCxxGuardWaiters(guardAddress, symbol == "cxa_guard_release");
    }

    if (const auto* contract = cAbiCatalog_.find(symbol);
        contract != nullptr && !contract->recipe.empty()) {
        if (audio_.handlesRecipe(contract->recipe))
            return audio_.invokeRecipe(contract->recipe, state);
        if (contract->recipe == "stdlib-qsort" || contract->recipe == "stdlib-bsearch") {
            Legacy32StdlibRuntime::CallbackRequest request;
            auto status = contract->recipe == "stdlib-qsort"
                ? stdlib_.beginQsort(state, request)
                : stdlib_.beginBsearch(state, request);
            if (!status) return status;
            return scheduleStdlibComparator(request, state);
        }
        if (contract->recipe == "cxx-dynamic-cast")
            return cxxAbi_.dynamicCast(state);
        if (contract->recipe == "cxx-atexit-register" ||
            contract->recipe == "c-atexit-register") {
            const uint32_t function = state.r[0];
            if (function == 0U) {
                state.r[0] = static_cast<uint32_t>(EINVAL);
                return core::Status::ok();
            }
            const uint32_t pc = function & ~uint32_t{1U};
            if (!memory_.validate(pc, 2U, MemoryAccess::Execute) &&
                !imports_.ownsCallable(pc)) {
                return invalid("Legacy32 atexit registered a non-executable guest callback");
            }
            ExitCallback callback;
            callback.function = function;
            callback.argument = contract->recipe == "cxx-atexit-register" ? state.r[1] : 0U;
            exitCallbacks_.push_back(callback);
            state.r[0] = 0U;
            return core::Status::ok();
        }
        if (contract->recipe == "printf-stream" || contract->recipe == "printf-va-stream") {
            if (stdio_ == nullptr)
                return unsupported("Legacy32 formatted FILE output requires stdio runtime");
            const uint32_t streamHandle = state.r[0];
            std::string format;
            auto status = memory_.readCString(state.r[1], kMaximumCString, format);
            if (!status) return status;
            Arm32State args = state;
            uint32_t firstWord = 2U;
            if (contract->recipe == "printf-va-stream") {
                const uint32_t vaList = state.r[2];
                if ((vaList & 3U) != 0U)
                    return invalid("Legacy32 ARM32 va_list is not word aligned");
                args.sp = vaList & ~uint32_t{7U};
                firstWord = 4U + ((vaList & 7U) / 4U);
            }
            std::string output;
            status = formatGuestVariadic(format, args, firstWord, false, output);
            if (!status) return status;
            size_t transferred = 0U;
            int errorNumber = 0;
            status = stdio_->writeText(streamHandle, output, transferred, errorNumber);
            if (!status) return status;
            if (errorNumber != 0 || transferred > static_cast<size_t>(std::numeric_limits<int32_t>::max()))
                state.r[0] = std::numeric_limits<uint32_t>::max();
            else
                state.r[0] = static_cast<uint32_t>(transferred);
            return core::Status::ok();
        }
        if (contract->recipe == "cf-uuid-create" || contract->recipe == "cf-uuid-create-string") {
            if (!objcRuntime_)
                return unsupported("Legacy32 CoreFoundation UUID bridge requires Foundation");
            if (state.r[0] != 0U)
                return unsupported(
                    "Legacy32 CoreFoundation UUID custom allocators are unsupported");
            Legacy32CoreFoundationRuntime coreFoundation(*objcRuntime_);
            uintptr_t hostObject = 0;
            if (contract->recipe == "cf-uuid-create") {
                auto status = coreFoundation.createUUID(hostObject);
                if (!status)
                    return status;
            } else {
                uintptr_t hostUUID = 0;
                ObjC32ProxyKind uuidKind = ObjC32ProxyKind::Object;
                auto status = resolveReceiver(state.r[1], hostUUID, uuidKind);
                if (!status)
                    return status;
                if (uuidKind != ObjC32ProxyKind::Object || hostUUID == 0U)
                    return invalid("CFUUIDCreateString received an invalid guest UUID");
                status = coreFoundation.createUUIDString(hostUUID, hostObject);
                if (!status)
                    return status;
            }
            return proxyForHost(hostObject, ObjC32ProxyKind::Object, state.r[0]);
        }
        auto recipeStatus = cAbiRecipes_.invoke(
            *contract, state,
            [this](std::string_view format, Arm32State& guestState, uint32_t firstWord,
                   bool allowObjectiveCObjects, std::string& output) {
                return formatGuestVariadic(format, guestState, firstWord, allowObjectiveCObjects,
                                           output);
            });
        if (recipeStatus || recipeStatus.code != core::StatusCode::Unsupported)
            return recipeStatus;
    }
    if (symbol == "cxa_atexit" || symbol == "atexit") {
        const uint32_t function = state.r[0];
        if (function == 0U) {
            state.r[0] = static_cast<uint32_t>(EINVAL);
            return core::Status::ok();
        }
        const uint32_t pc = function & ~uint32_t{1U};
        if (!memory_.validate(pc, 2U, MemoryAccess::Execute) &&
            !imports_.ownsCallable(pc)) {
            return invalid("Legacy32 atexit registered a non-executable guest callback");
        }
        exitCallbacks_.push_back({function, symbol == "cxa_atexit" ? state.r[1] : 0U});
        state.r[0] = 0U;
        return core::Status::ok();
    }
    if (coreGraphics_.handles(symbol))
        return coreGraphics_.invoke(symbol, state);
    if (audio_.handlesSymbol(symbol))
        return audio_.invokeSymbol(symbol, state);
    if (symbol == "CFNetworkCopySystemProxySettings") {
        if (!objcRuntime_)
            return unsupported("Legacy32 CFNetwork bridge requires Objective-C runtime");
        const uintptr_t dictionaryClass = objcRuntime_->resolveClass("NSDictionary");
        if (dictionaryClass == 0)
            return unsupported("Legacy32 CFNetwork bridge cannot resolve NSDictionary");
        ObjC32HostMethod method;
        auto status = objcRuntime_->describeMethod(dictionaryClass, "dictionary", true, method);
        if (!status)
            return status;
        if (method.arguments.size() != 2U || method.returnType.kind != BridgeValueKind::Object) {
            return core::Status::error(core::StatusCode::IntegrityFailure,
                                       "Legacy32 NSDictionary dictionary signature is unexpected");
        }
        ObjC32HostResult result;
        status = objcRuntime_->invoke(dictionaryClass, method, {}, result);
        if (!status)
            return status;
        const uintptr_t dictionary = static_cast<uintptr_t>(decodeUnsigned(result.bytes));
        return proxyForHost(dictionary, ObjC32ProxyKind::Object, state.r[0]);
    }
    if (symbol == "CFRelease") {
        if (coreGraphics_.release(state.r[0]))
            return core::Status::ok();
        // Host Objective-C proxies are generation-owned by Mosaic. CFRelease must
        // not expose host retain-counting details to the 32-bit guest.
        return core::Status::ok();
    }
    if (symbol == "exit" || symbol == "_exit") {
        const int32_t exitCode = static_cast<int32_t>(state.r[0]);
        // _exit is the immediate POSIX termination primitive; exit runs registered
        // C/C++ callbacks in reverse registration order before terminating.
        if (symbol == "_exit" || exitCallbacks_.empty()) {
            pendingProcessExit_ = exitCode;
            return core::Status::ok();
        }
        exitSequenceCode_ = exitCode;
        const ExitCallback callback = exitCallbacks_.back();
        exitCallbacks_.pop_back();
        state.r[0] = callback.argument;
        state.r[1] = state.r[2] = state.r[3] = 0U;
        state.lr = kExitCallbackContinuation;
        pendingGuestTransfer_ = AOT32GuestTransfer{callback.function};
        return core::Status::ok();
    }
    if (symbol.starts_with("CGContext")) {
        // The UIKit semantic presenter owns presentation. Legacy drawing calls
        // are accepted here until a raster backend consumes the command stream.
        return core::Status::ok();
    }
    auto finishFloatMath = [&](float value) {
        std::memcpy(&state.ext[0], &value, sizeof(value));
        std::memcpy(&state.r[0], &value, sizeof(value));
        return core::Status::ok();
    };
    auto finishDoubleMath = [&](double value) {
        std::memcpy(state.ext.data(), &value, sizeof(value));
        uint64_t bits = 0U;
        std::memcpy(&bits, &value, sizeof(bits));
        state.r[0] = static_cast<uint32_t>(bits);
        state.r[1] = static_cast<uint32_t>(bits >> 32U);
        return core::Status::ok();
    };
    auto readFloatArg = [&](size_t index) {
        float value = 0.0f;
        std::memcpy(&value, &state.ext[index], sizeof(value));
        return value;
    };
    auto readDoubleArg = [&](size_t index) {
        double value = 0.0;
        std::memcpy(&value, state.ext.data() + index * 2U, sizeof(value));
        return value;
    };

    if (symbol == "acosf" || symbol == "asinf" || symbol == "atanf" ||
        symbol == "ceilf" || symbol == "cosf" || symbol == "expf" ||
        symbol == "floorf" || symbol == "logf" || symbol == "roundf" ||
        symbol == "sinf" || symbol == "sqrtf" || symbol == "tanf" ||
        symbol == "truncf") {
        const float input = readFloatArg(0U);
        float output = input;
        if (symbol == "acosf") output = std::acos(input);
        else if (symbol == "asinf") output = std::asin(input);
        else if (symbol == "atanf") output = std::atan(input);
        else if (symbol == "ceilf") output = std::ceil(input);
        else if (symbol == "cosf") output = std::cos(input);
        else if (symbol == "expf") output = std::exp(input);
        else if (symbol == "floorf") output = std::floor(input);
        else if (symbol == "logf") output = std::log(input);
        else if (symbol == "roundf") output = std::round(input);
        else if (symbol == "sinf") output = std::sin(input);
        else if (symbol == "sqrtf") output = std::sqrt(input);
        else if (symbol == "tanf") output = std::tan(input);
        else output = std::trunc(input);
        return finishFloatMath(output);
    }
    if (symbol == "atan2f" || symbol == "fmodf" || symbol == "powf") {
        const float lhs = readFloatArg(0U);
        const float rhs = readFloatArg(1U);
        const float output = symbol == "atan2f" ? std::atan2(lhs, rhs)
                           : symbol == "fmodf" ? std::fmod(lhs, rhs)
                                              : std::pow(lhs, rhs);
        return finishFloatMath(output);
    }
    if (symbol == "acos" || symbol == "asin" || symbol == "atan" ||
        symbol == "ceil" || symbol == "cos" || symbol == "exp" ||
        symbol == "fabs" || symbol == "floor" || symbol == "log" ||
        symbol == "round" || symbol == "sin" || symbol == "sqrt" ||
        symbol == "tan" || symbol == "trunc") {
        const double input = readDoubleArg(0U);
        double output = input;
        if (symbol == "acos") output = std::acos(input);
        else if (symbol == "asin") output = std::asin(input);
        else if (symbol == "atan") output = std::atan(input);
        else if (symbol == "ceil") output = std::ceil(input);
        else if (symbol == "cos") output = std::cos(input);
        else if (symbol == "exp") output = std::exp(input);
        else if (symbol == "fabs") output = std::fabs(input);
        else if (symbol == "floor") output = std::floor(input);
        else if (symbol == "log") output = std::log(input);
        else if (symbol == "round") output = std::round(input);
        else if (symbol == "sin") output = std::sin(input);
        else if (symbol == "sqrt") output = std::sqrt(input);
        else if (symbol == "tan") output = std::tan(input);
        else output = std::trunc(input);
        return finishDoubleMath(output);
    }
    if (symbol == "atan2" || symbol == "fmod" || symbol == "pow") {
        const double lhs = readDoubleArg(0U);
        const double rhs = readDoubleArg(1U);
        const double output = symbol == "atan2" ? std::atan2(lhs, rhs)
                            : symbol == "fmod" ? std::fmod(lhs, rhs)
                                               : std::pow(lhs, rhs);
        return finishDoubleMath(output);
    }
    auto beginDispatchBlock = [&](uint32_t block, uint32_t continuation) -> core::Status {
        if (block == 0)
            return invalid("dispatch received a null ARM32 block");
        auto status = memory_.validate(block, 5U * sizeof(uint32_t), MemoryAccess::Read);
        if (!status)
            return invalid("dispatch received an unreadable ARM32 block literal");
        uint32_t invoke = 0;
        status = readGuestU32(memory_, block + 3U * sizeof(uint32_t), invoke);
        if (!status)
            return status;
        if (invoke == 0 || !memory_.validate(invoke & ~uint32_t{1U}, 2U, MemoryAccess::Execute)) {
            return invalid("dispatch ARM32 block has no executable invoke target");
        }
        dispatchCallbackStack_.push_back({state.lr});
        state.r[0] = block;
        state.lr = continuation;
        pendingGuestTransfer_ = AOT32GuestTransfer{invoke};
        return core::Status::ok();
    };
    if (symbol == "dispatch_time") {
        const uint64_t when =
            static_cast<uint64_t>(state.r[0]) | (static_cast<uint64_t>(state.r[1]) << 32U);
        const int64_t delta = static_cast<int64_t>(static_cast<uint64_t>(state.r[2]) |
                                                   (static_cast<uint64_t>(state.r[3]) << 32U));
        uint64_t result = when;
        if (delta >= 0) {
            const uint64_t amount = static_cast<uint64_t>(delta);
            result = amount > std::numeric_limits<uint64_t>::max() - result
                         ? std::numeric_limits<uint64_t>::max()
                         : result + amount;
        } else {
            const uint64_t amount = static_cast<uint64_t>(-(delta + 1)) + 1U;
            result = amount > result ? 0 : result - amount;
        }
        state.r[0] = static_cast<uint32_t>(result);
        state.r[1] = static_cast<uint32_t>(result >> 32U);
        return core::Status::ok();
    }
    if (symbol == "dispatch_semaphore_create") {
        const int32_t initial = static_cast<int32_t>(state.r[0]);
        if (initial < 0)
            return invalid("dispatch_semaphore_create received a negative count");
        if (nextDispatchSemaphoreHandle_ < 0xf0ffc000U)
            return core::Status::error(core::StatusCode::ResourceExhausted,
                                       "Legacy32 dispatch semaphore handle range exhausted");
        const uint32_t handle = nextDispatchSemaphoreHandle_;
        nextDispatchSemaphoreHandle_ -= 4U;
        dispatchSemaphores_[handle] = initial;
        state.r[0] = handle;
        return core::Status::ok();
    }
    if (symbol == "dispatch_semaphore_signal") {
        const auto it = dispatchSemaphores_.find(state.r[0]);
        if (it == dispatchSemaphores_.end())
            return invalid("dispatch_semaphore_signal received an unknown semaphore");
        if (it->second < std::numeric_limits<int64_t>::max())
            ++it->second;
        state.r[0] = 0;
        return core::Status::ok();
    }
    if (symbol == "dispatch_semaphore_wait") {
        const auto it = dispatchSemaphores_.find(state.r[0]);
        if (it == dispatchSemaphores_.end())
            return invalid("dispatch_semaphore_wait received an unknown semaphore");
        if (it->second > 0) {
            --it->second;
            state.r[0] = 0;
        } else {
            // Legacy32 currently has a single cooperative guest thread. Never
            // block the host thread waiting for work that can only run when
            // Dynarmic regains control; report timeout instead.
            state.r[0] = 1;
        }
        return core::Status::ok();
    }
    if (symbol == "dispatch_get_main_queue") {
        state.r[0] = kDispatchMainQueueHandle;
        return core::Status::ok();
    }
    if (symbol == "dispatch_get_global_queue") {
        state.r[0] = kDispatchGlobalQueueHandle;
        return core::Status::ok();
    }
    if (symbol == "dispatch_async") {
        return beginDispatchBlock(state.r[1], kDispatchBlockContinuation);
    }
    if (symbol == "dispatch_after") {
        const uint64_t dueTime =
            static_cast<uint64_t>(state.r[0]) | (static_cast<uint64_t>(state.r[1]) << 32U);
        const uint32_t queue = state.r[2];
        const uint32_t block = state.r[3];
        if (queue == 0 || block == 0)
            return invalid("dispatch_after received a null queue or block");
        auto status = memory_.validate(block, 5U * sizeof(uint32_t), MemoryAccess::Read);
        if (!status)
            return invalid("dispatch_after received an unreadable ARM32 block literal");
        deferredDispatchBlocks_.push_back({dueTime, queue, block});
        return core::Status::ok();
    }
    if (symbol == "dispatch_once") {
        const uint32_t predicate = state.r[0];
        const uint32_t block = state.r[1];
        if (predicate == 0 || block == 0) {
            return invalid("dispatch_once received a null guest argument");
        }
        uint32_t onceValue = 0;
        auto status = readGuestU32(memory_, predicate, onceValue);
        if (!status)
            return status;
        if (onceValue != 0)
            return core::Status::ok();
        status = memory_.validate(block, 5U * sizeof(uint32_t), MemoryAccess::Read);
        if (!status)
            return invalid("dispatch_once received an unreadable ARM32 block literal");
        uint32_t invoke = 0;
        status = readGuestU32(memory_, block + 3U * sizeof(uint32_t), invoke);
        if (!status)
            return status;
        if (invoke == 0 || !memory_.validate(invoke & ~uint32_t{1U}, 2U, MemoryAccess::Execute)) {
            return invalid("dispatch_once ARM32 block has no executable invoke target");
        }
        status = writeGuestU32(memory_, predicate, 1U);
        if (!status)
            return status;
        dispatchOnceStack_.push_back({state.lr, predicate});
        state.r[0] = block;
        state.lr = kDispatchOnceContinuation;
        pendingGuestTransfer_ = AOT32GuestTransfer{invoke};
        return core::Status::ok();
    }
    if (symbol == "gzopen") {
        if (files_ == nullptr)
            return unsupported("Legacy32 gzopen requires the guest file service");
        std::string guestPath;
        auto status = memory_.readCString(state.r[0], kMaximumCString, guestPath);
        if (!status)
            return status;
        std::string mode;
        status = memory_.readCString(state.r[1], 32U, mode);
        if (!status)
            return status;
        const auto hostPath = files_->resolveGuestPath(guestPath);
        if (!hostPath.has_value()) {
            state.r[0] = 0;
            return core::Status::ok();
        }
        gzFile stream = ::gzopen(hostPath->c_str(), mode.c_str());
        if (stream == nullptr) {
            state.r[0] = 0;
            return core::Status::ok();
        }
        if (nextGzipHandle_ < 0xf0ff8000U) {
            ::gzclose(stream);
            return core::Status::error(core::StatusCode::ResourceExhausted,
                                       "Legacy32 gzip handle range exhausted");
        }
        const uint32_t handle = nextGzipHandle_;
        nextGzipHandle_ -= 4U;
        gzipStreams_.emplace(handle, static_cast<void*>(stream));
        state.r[0] = handle;
        return core::Status::ok();
    }
    if (symbol == "gzread") {
        const auto it = gzipStreams_.find(state.r[0]);
        if (it == gzipStreams_.end()) {
            state.r[0] = static_cast<uint32_t>(-1);
            return core::Status::ok();
        }
        const uint32_t destination = state.r[1];
        const uint32_t length = state.r[2];
        auto status = memory_.validate(destination, length, MemoryAccess::Write);
        if (!status)
            return status;
        const int count =
            ::gzread(static_cast<gzFile>(it->second), memory_.base() + destination, length);
        state.r[0] = static_cast<uint32_t>(count);
        return core::Status::ok();
    }
    if (symbol == "gzclose") {
        const auto it = gzipStreams_.find(state.r[0]);
        if (it == gzipStreams_.end()) {
            state.r[0] = static_cast<uint32_t>(Z_STREAM_ERROR);
            return core::Status::ok();
        }
        const int result = ::gzclose(static_cast<gzFile>(it->second));
        gzipStreams_.erase(it);
        state.r[0] = static_cast<uint32_t>(result);
        return core::Status::ok();
    }
    if (stdio_ != nullptr && stdio_->handles(symbol))
        return stdio_->invoke(symbol, state);
    if (locale_.handles(symbol))
        return locale_.invoke(symbol, state);
    if (symbol == "syslog") {
        std::string format;
        auto status = memory_.readCString(state.r[1], kMaximumCString, format);
        if (!status)
            return status;
        std::string message;
        status = formatGuestVariadic(format, state, 2U, false, message);
        if (!status)
            return status;
        const uint32_t priority = state.r[0] & 7U;
        const core::LogLevel level = priority <= 3U   ? core::LogLevel::Error
                                     : priority == 4U ? core::LogLevel::Warning
                                     : priority == 7U ? core::LogLevel::Debug
                                                      : core::LogLevel::Info;
        while (!message.empty() && (message.back() == '\n' || message.back() == '\r'))
            message.pop_back();
        core::logMessage(level, "legacy32-syslog", message);
        return core::Status::ok();
    }
    if (symbol == "Unwind_SjLj_Register") {
        if (state.r[0] == 0)
            return invalid("Legacy32 SjLj register received a null frame");
        auto status = memory_.validate(state.r[0], sizeof(uint32_t), MemoryAccess::Read);
        if (!status)
            return status;
        sjljFrames_.insert(state.r[0]);
        return core::Status::ok();
    }
    if (symbol == "Unwind_SjLj_Unregister") {
        if (state.r[0] != 0)
            sjljFrames_.erase(state.r[0]);
        return core::Status::ok();
    }
    if (symbol == "Unwind_SjLj_Resume") {
        return unsupported(
            "Legacy32 SjLj exception resume is not required by the normal execution path yet");
    }
    if (symbol == "isalnum" || symbol == "isalpha" || symbol == "isblank" ||
        symbol == "iscntrl" || symbol == "isdigit" || symbol == "isgraph" ||
        symbol == "islower" || symbol == "isprint" || symbol == "ispunct" ||
        symbol == "isspace" || symbol == "isupper" || symbol == "isxdigit" ||
        symbol == "tolower" || symbol == "toupper") {
        const int raw = static_cast<int32_t>(state.r[0]);
        if (raw == EOF) {
            state.r[0] = static_cast<uint32_t>(raw);
            return core::Status::ok();
        }
        if (raw < 0 || raw > 255) {
            state.r[0] = 0U;
            return core::Status::ok();
        }
        const unsigned char ch = static_cast<unsigned char>(raw);
        int result = 0;
        if (symbol == "isalnum") result = std::isalnum(ch);
        else if (symbol == "isalpha") result = std::isalpha(ch);
        else if (symbol == "isblank") result = std::isblank(ch);
        else if (symbol == "iscntrl") result = std::iscntrl(ch);
        else if (symbol == "isdigit") result = std::isdigit(ch);
        else if (symbol == "isgraph") result = std::isgraph(ch);
        else if (symbol == "islower") result = std::islower(ch);
        else if (symbol == "isprint") result = std::isprint(ch);
        else if (symbol == "ispunct") result = std::ispunct(ch);
        else if (symbol == "isspace") result = std::isspace(ch);
        else if (symbol == "isupper") result = std::isupper(ch);
        else if (symbol == "isxdigit") result = std::isxdigit(ch);
        else if (symbol == "tolower") result = std::tolower(ch);
        else result = std::toupper(ch);
        state.r[0] = static_cast<uint32_t>(result);
        return core::Status::ok();
    }
    if (symbol == "Znwm" || symbol == "Znam" ||
        symbol == "ZnwmRKSt9nothrow_t" || symbol == "ZnamRKSt9nothrow_t") {
        uint32_t address = 0U;
        auto status = heap_.allocate(std::max<uint32_t>(state.r[0], 1U), address);
        state.r[0] = status ? address : 0U;
        return status;
    }
    if (symbol == "ZdlPv" || symbol == "ZdaPv" ||
        symbol == "ZdlPvRKSt9nothrow_t" || symbol == "ZdaPvRKSt9nothrow_t" ||
        symbol == "ZdlPvm" || symbol == "ZdaPvm") {
        return heap_.deallocate(state.r[0]);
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
    if (symbol == "free")
        return heap_.deallocate(state.r[0]);

    if (symbol == "memcpy" || symbol == "memmove") {
        const uint32_t destination = state.r[0], source = state.r[1], size = state.r[2];
        auto status = memory_.validate(destination, size, MemoryAccess::Write);
        if (!status)
            return status;
        status = memory_.validate(source, size, MemoryAccess::Read);
        if (!status)
            return status;
        std::memmove(memory_.base() + destination, memory_.base() + source, size);
        state.r[0] = destination;
        return core::Status::ok();
    }
    if (symbol == "memset" || symbol == "bzero") {
        const uint32_t destination = state.r[0];
        const int value = symbol == "bzero" ? 0 : static_cast<int>(state.r[1] & 0xffU);
        const uint32_t size = symbol == "bzero" ? state.r[1] : state.r[2];
        auto status = memory_.validate(destination, size, MemoryAccess::Write);
        if (!status)
            return status;
        std::memset(memory_.base() + destination, value, size);
        state.r[0] = destination;
        return core::Status::ok();
    }
    if (symbol == "memcmp") {
        const uint32_t lhs = state.r[0], rhs = state.r[1], size = state.r[2];
        auto status = memory_.validate(lhs, size, MemoryAccess::Read);
        if (!status)
            return status;
        status = memory_.validate(rhs, size, MemoryAccess::Read);
        if (!status)
            return status;
        state.r[0] =
            static_cast<uint32_t>(std::memcmp(memory_.base() + lhs, memory_.base() + rhs, size));
        return core::Status::ok();
    }
    if (symbol == "strlen") {
        std::string value;
        auto status = memory_.readCString(state.r[0], kMaximumCString, value);
        if (!status)
            return status;
        state.r[0] = static_cast<uint32_t>(value.size());
        return core::Status::ok();
    }
    if (symbol == "strcmp" || symbol == "strncmp") {
        std::string lhs, rhs;
        auto status = memory_.readCString(state.r[0], kMaximumCString, lhs);
        if (!status)
            return status;
        status = memory_.readCString(state.r[1], kMaximumCString, rhs);
        if (!status)
            return status;
        const size_t count =
            symbol == "strncmp" ? state.r[2] : std::max(lhs.size(), rhs.size()) + 1U;
        state.r[0] = static_cast<uint32_t>(std::strncmp(lhs.c_str(), rhs.c_str(), count));
        return core::Status::ok();
    }
    if (symbol == "strdup") {
        std::string value;
        auto status = memory_.readCString(state.r[0], kMaximumCString, value);
        if (!status)
            return status;
        uint32_t destination = 0;
        status = heap_.allocate(value.size() + 1U, destination);
        if (!status) {
            state.r[0] = 0;
            return status;
        }
        std::memcpy(memory_.base() + destination, value.c_str(), value.size() + 1U);
        state.r[0] = destination;
        return core::Status::ok();
    }
    return unsupported(std::string("Legacy32 platform import is not implemented: ") +
                       std::string(symbol));
}

} // namespace mosaic::legacy32
