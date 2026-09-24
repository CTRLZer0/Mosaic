#include <Legacy32PlatformRuntime.h>

#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <unordered_map>

using namespace mosaic::legacy32;

namespace {

ObjC32HostType hostType(BridgeValueKind kind, size_t size, const char* encoding) {
    ObjC32HostType type;
    type.kind = kind;
    type.size = size;
    type.alignment = size == 0 ? 1 : std::min<size_t>(size, 8);
    type.encoding = encoding;
    return type;
}

class FakeHostRuntime final : public ObjC32HostRuntime {
  public:
    FakeHostRuntime() {
        for (size_t index = 0; index < fastEnumerationItems_.size(); ++index)
            fastEnumerationItems_[index] = 0x55550000U + index * 0x10U;
    }

    static constexpr uintptr_t kClass = 0x11110000U;
    static constexpr uintptr_t kMetaClass = 0x11111000U;
    static constexpr uintptr_t kObject = 0x22220000U;
    static constexpr uintptr_t kCopiedObject = 0x22220080U;
    static constexpr uintptr_t kDictionaryClass = 0x11112000U;
    static constexpr uintptr_t kDictionaryObject = 0x22221000U;
    static constexpr uintptr_t kErrorObject = 0x22222000U;
    static constexpr char kCString[] = "legacy-cstring";
    static constexpr std::array<uint8_t, 5> kBytes{{0x10U, 0x20U, 0x30U, 0x40U, 0x50U}};
    static constexpr uintptr_t kOpaquePointer = static_cast<uintptr_t>(0x1234567887654321ULL);

    uintptr_t resolveClass(std::string_view name) override {
        if (name == "Widget")
            return kClass;
        if (name == "NSDictionary")
            return kDictionaryClass;
        return 0;
    }
    uintptr_t resolveMetaClass(std::string_view name) override {
        return name == "Widget" ? kMetaClass : 0;
    }
    uintptr_t resolveSelector(std::string_view name) override {
        const auto [it, inserted] = selectors_.try_emplace(std::string(name), nextSelector_);
        if (inserted)
            ++nextSelector_;
        return it->second;
    }
    mosaic::core::Status selectorName(uintptr_t selector, std::string& out) override {
        for (const auto& [name, value] : selectors_) {
            if (value == selector) {
                out = name;
                return mosaic::core::Status::ok();
            }
        }
        return mosaic::core::Status::error(mosaic::core::StatusCode::NotFound,
                                           "unknown fake selector");
    }
    mosaic::core::Status createString(std::string_view value, uintptr_t& object) override {
        const auto [it, inserted] = strings_.try_emplace(nextString_, std::string(value));
        object = it->first;
        if (inserted)
            nextString_ += 0x10U;
        return mosaic::core::Status::ok();
    }
    mosaic::core::Status stringValue(uintptr_t object, std::string& out) override {
        const auto it = strings_.find(object);
        if (it == strings_.end()) {
            return mosaic::core::Status::error(mosaic::core::StatusCode::NotFound,
                                               "unknown fake string");
        }
        out = it->second;
        return mosaic::core::Status::ok();
    }
    mosaic::core::Status cstringValue(uintptr_t pointer, size_t maximumBytes,
                                      std::string& out) override {
        if (pointer != reinterpret_cast<uintptr_t>(kCString)) {
            return mosaic::core::Status::error(mosaic::core::StatusCode::NotFound,
                                               "unknown fake C string");
        }
        if (sizeof(kCString) > maximumBytes) {
            return mosaic::core::Status::error(mosaic::core::StatusCode::ResourceExhausted,
                                               "fake C string exceeds limit");
        }
        out = kCString;
        return mosaic::core::Status::ok();
    }
    mosaic::core::Status className(uintptr_t receiver, bool classObject,
                                   std::string& out) override {
        if ((classObject && (receiver == kClass || receiver == kMetaClass)) ||
            (!classObject && (receiver == kObject || receiver == kCopiedObject))) {
            out = "Widget";
            return mosaic::core::Status::ok();
        }
        if (!classObject && strings_.contains(receiver)) {
            out = "NSString";
            return mosaic::core::Status::ok();
        }
        return mosaic::core::Status::error(mosaic::core::StatusCode::NotFound,
                                           "unknown fake receiver");
    }

    const std::string& appended() const { return appended_; }
    size_t fastEnumerationInvocations() const { return fastEnumerationInvocations_; }

    mosaic::core::Status describeMethod(uintptr_t, std::string_view selector, bool classMethod,
                                        ObjC32HostMethod& out) override {
        out = {};
        out.selectorName = selector;
        out.selector = resolveSelector(selector);
        out.classMethod = classMethod;
        out.arguments = {hostType(BridgeValueKind::Object, 8, "@"),
                         hostType(BridgeValueKind::Selector, 8, ":")};
        if (selector == "dictionary" && classMethod) {
            out.returnType = hostType(BridgeValueKind::Object, 8, "@");
            return mosaic::core::Status::ok();
        }
        if (selector == "sharedWidget" && classMethod) {
            out.returnType = hostType(BridgeValueKind::Object, 8, "@");
            return mosaic::core::Status::ok();
        }
        if (selector == "copy" && !classMethod) {
            out.returnType = hostType(BridgeValueKind::Object, sizeof(uintptr_t), "@");
            return mosaic::core::Status::ok();
        }
        if (selector == "addNumber:" && !classMethod) {
            out.returnType = hostType(BridgeValueKind::SignedInteger, 8, "q");
            out.arguments.push_back(hostType(BridgeValueKind::SignedInteger, 8, "q"));
            return mosaic::core::Status::ok();
        }
        if (selector == "scaleValue:" && classMethod) {
            out.returnType = hostType(BridgeValueKind::Double, 8, "d");
            out.arguments.push_back(hostType(BridgeValueKind::Double, 8, "d"));
            return mosaic::core::Status::ok();
        }
        if (selector == "notFoundRange" && !classMethod) {
            out.returnType = hostType(BridgeValueKind::Aggregate, 16, "{_NSRange=QQ}");
            return mosaic::core::Status::ok();
        }
        if (selector == "acceptRange:" && !classMethod) {
            out.returnType = hostType(BridgeValueKind::Void, 0, "v");
            out.arguments.push_back(hostType(BridgeValueKind::Aggregate, 16, "{_NSRange=QQ}"));
            return mosaic::core::Status::ok();
        }
        if (selector == "frame" && !classMethod) {
            out.returnType =
                hostType(BridgeValueKind::Aggregate, 32, "{CGRect={CGPoint=dd}{CGSize=dd}}");
            return mosaic::core::Status::ok();
        }
        if (selector == "operatingSystemVersion" && !classMethod) {
            out.returnType = hostType(BridgeValueKind::Aggregate, 24, "{?=qqq}");
            return mosaic::core::Status::ok();
        }
        if (selector == "appendString:" && !classMethod) {
            out.returnType = hostType(BridgeValueKind::Void, 0, "v");
            out.arguments.push_back(hostType(BridgeValueKind::Object, sizeof(uintptr_t), "@"));
            return mosaic::core::Status::ok();
        }
        if (selector == "bytes" && !classMethod) {
            out.returnType = hostType(BridgeValueKind::Pointer, sizeof(uintptr_t), "r^v");
            return mosaic::core::Status::ok();
        }
        if (selector == "length" && !classMethod) {
            out.returnType = hostType(BridgeValueKind::UnsignedInteger, 8, "Q");
            return mosaic::core::Status::ok();
        }
        if (selector == "nameCString" && !classMethod) {
            out.returnType = hostType(BridgeValueKind::CString, sizeof(uintptr_t), "*");
            return mosaic::core::Status::ok();
        }
        if (selector == "opaqueColor" && !classMethod) {
            out.returnType = hostType(BridgeValueKind::Pointer, sizeof(uintptr_t), "^v");
            return mosaic::core::Status::ok();
        }
        if (selector == "acceptOpaque:" && !classMethod) {
            out.returnType = hostType(BridgeValueKind::Bool, 1, "B");
            out.arguments.push_back(hostType(BridgeValueKind::Pointer, sizeof(uintptr_t), "^v"));
            return mosaic::core::Status::ok();
        }
        if (selector == "isEqualToString:" && !classMethod) {
            out.returnType = hostType(BridgeValueKind::Bool, 1, "B");
            out.arguments.push_back(hostType(BridgeValueKind::Object, sizeof(uintptr_t), "@"));
            return mosaic::core::Status::ok();
        }
        if (selector == "removeItemAtPath:error:" && !classMethod) {
            out.returnType = hostType(BridgeValueKind::Bool, 1, "B");
            out.arguments.push_back(hostType(BridgeValueKind::Object, sizeof(uintptr_t), "@"));
            out.arguments.push_back(hostType(BridgeValueKind::Pointer, sizeof(uintptr_t), "^@"));
            return mosaic::core::Status::ok();
        }
        if (selector == "countByEnumeratingWithState:objects:count:" && !classMethod) {
            out.returnType = hostType(BridgeValueKind::UnsignedInteger, 8, "Q");
            out.arguments.push_back(hostType(BridgeValueKind::Pointer, sizeof(uintptr_t),
                                             "^{NSFastEnumerationState=}"));
            out.arguments.push_back(hostType(BridgeValueKind::Pointer, sizeof(uintptr_t), "^@"));
            out.arguments.push_back(hostType(BridgeValueKind::UnsignedInteger, 8, "Q"));
            return mosaic::core::Status::ok();
        }
        return mosaic::core::Status::error(mosaic::core::StatusCode::NotFound,
                                           "unknown fake method");
    }

    mosaic::core::Status invoke(uintptr_t receiver, const ObjC32HostMethod& method,
                                std::span<const ObjC32HostArgument> arguments,
                                ObjC32HostResult& result) override {
        result = {};
        result.type = method.returnType;
        if (method.selectorName == "dictionary") {
            result.bytes.resize(sizeof(uintptr_t));
            const uintptr_t object = kDictionaryObject;
            std::memcpy(result.bytes.data(), &object, sizeof(object));
            return mosaic::core::Status::ok();
        }
        if (method.selectorName == "sharedWidget") {
            result.bytes.resize(8);
            std::memcpy(result.bytes.data(), &kObject, 8);
            return mosaic::core::Status::ok();
        }
        if (method.selectorName == "copy") {
            result.bytes.resize(sizeof(uintptr_t));
            const uintptr_t object = kCopiedObject;
            std::memcpy(result.bytes.data(), &object, sizeof(object));
            return mosaic::core::Status::ok();
        }
        if (method.selectorName == "addNumber:") {
            assert(arguments.size() == 1 && arguments[0].bytes.size() == 8);
            int64_t input = 0;
            std::memcpy(&input, arguments[0].bytes.data(), 8);
            const int64_t output = input + 1;
            result.bytes.resize(8);
            std::memcpy(result.bytes.data(), &output, 8);
            return mosaic::core::Status::ok();
        }
        if (method.selectorName == "scaleValue:") {
            assert(arguments.size() == 1 && arguments[0].bytes.size() == sizeof(double));
            double input = 0.0;
            std::memcpy(&input, arguments[0].bytes.data(), sizeof(input));
            const double output = input * 2.0;
            result.bytes.resize(sizeof(output));
            std::memcpy(result.bytes.data(), &output, sizeof(output));
            return mosaic::core::Status::ok();
        }
        if (method.selectorName == "notFoundRange") {
            const uint64_t range[2] = {static_cast<uint64_t>(INT64_MAX), 0U};
            result.bytes.resize(sizeof(range));
            std::memcpy(result.bytes.data(), range, sizeof(range));
            return mosaic::core::Status::ok();
        }
        if (method.selectorName == "acceptRange:") {
            assert(arguments.size() == 1 && arguments[0].bytes.size() == 16U);
            uint64_t location = 0, length = 0;
            std::memcpy(&location, arguments[0].bytes.data(), sizeof(location));
            std::memcpy(&length, arguments[0].bytes.data() + sizeof(location), sizeof(length));
            assert(location == static_cast<uint64_t>(INT64_MAX));
            assert(length == 7U);
            return mosaic::core::Status::ok();
        }
        if (method.selectorName == "frame") {
            const double frame[4] = {1.0, 2.0, 3.0, 4.0};
            result.bytes.resize(sizeof(frame));
            std::memcpy(result.bytes.data(), frame, sizeof(frame));
            return mosaic::core::Status::ok();
        }
        if (method.selectorName == "operatingSystemVersion") {
            const int64_t version[3] = {14, 7, 2};
            result.bytes.resize(sizeof(version));
            std::memcpy(result.bytes.data(), version, sizeof(version));
            return mosaic::core::Status::ok();
        }
        if (method.selectorName == "appendString:") {
            assert(arguments.size() == 1 && arguments[0].bytes.size() == sizeof(uintptr_t));
            uintptr_t stringObject = 0;
            std::memcpy(&stringObject, arguments[0].bytes.data(), sizeof(stringObject));
            const auto found = strings_.find(stringObject);
            assert(found != strings_.end());
            appended_ += found->second;
            return mosaic::core::Status::ok();
        }
        if (method.selectorName == "bytes") {
            const uintptr_t pointer = reinterpret_cast<uintptr_t>(kBytes.data());
            result.bytes.resize(sizeof(pointer));
            std::memcpy(result.bytes.data(), &pointer, sizeof(pointer));
            return mosaic::core::Status::ok();
        }
        if (method.selectorName == "length") {
            const uint64_t length = kBytes.size();
            result.bytes.resize(sizeof(length));
            std::memcpy(result.bytes.data(), &length, sizeof(length));
            return mosaic::core::Status::ok();
        }
        if (method.selectorName == "nameCString") {
            const uintptr_t pointer = reinterpret_cast<uintptr_t>(kCString);
            result.bytes.resize(sizeof(pointer));
            std::memcpy(result.bytes.data(), &pointer, sizeof(pointer));
            return mosaic::core::Status::ok();
        }
        if (method.selectorName == "opaqueColor") {
            result.bytes.resize(sizeof(kOpaquePointer));
            std::memcpy(result.bytes.data(), &kOpaquePointer, sizeof(kOpaquePointer));
            return mosaic::core::Status::ok();
        }
        if (method.selectorName == "acceptOpaque:") {
            assert(arguments.size() == 1U && arguments[0].bytes.size() == sizeof(uintptr_t));
            uintptr_t pointer = 0U;
            std::memcpy(&pointer, arguments[0].bytes.data(), sizeof(pointer));
            assert(pointer == kOpaquePointer);
            result.bytes.assign(1U, 1U);
            return mosaic::core::Status::ok();
        }
        if (method.selectorName == "isEqualToString:") {
            assert(arguments.size() == 1 && arguments[0].bytes.size() == sizeof(uintptr_t));
            uintptr_t other = 0;
            std::memcpy(&other, arguments[0].bytes.data(), sizeof(other));
            const auto lhs = strings_.find(receiver);
            const auto rhs = strings_.find(other);
            const uint8_t equal =
                lhs != strings_.end() && rhs != strings_.end() && lhs->second == rhs->second;
            result.bytes.assign(1, equal);
            return mosaic::core::Status::ok();
        }
        if (method.selectorName == "removeItemAtPath:error:") {
            assert(arguments.size() == 2U);
            uintptr_t outputPointer = 0;
            std::memcpy(&outputPointer, arguments[1].bytes.data(), sizeof(outputPointer));
            assert(outputPointer != 0U);
            *reinterpret_cast<uintptr_t*>(outputPointer) = kErrorObject;
            result.bytes.assign(1U, 0U);
            return mosaic::core::Status::ok();
        }
        if (method.selectorName == "countByEnumeratingWithState:objects:count:") {
            assert(arguments.size() == 3U);
            uintptr_t statePointer = 0;
            std::memcpy(&statePointer, arguments[0].bytes.data(), sizeof(statePointer));
            auto* hostState = reinterpret_cast<uint64_t*>(statePointer);
            hostState[0] = 1U;
            hostState[1] = reinterpret_cast<uintptr_t>(fastEnumerationItems_.data());
            hostState[2] = reinterpret_cast<uintptr_t>(&fastEnumerationMutation_);
            const uint64_t returned =
                fastEnumerationInvocations_++ == 0U ? fastEnumerationItems_.size() : 0U;
            result.bytes.resize(sizeof(returned));
            std::memcpy(result.bytes.data(), &returned, sizeof(returned));
            return mosaic::core::Status::ok();
        }
        return mosaic::core::Status::error(mosaic::core::StatusCode::NotFound,
                                           "unknown fake invocation");
    }

  private:
    uintptr_t nextSelector_ = 0x33330000U;
    uintptr_t nextString_ = 0x44440000U;
    std::unordered_map<std::string, uintptr_t> selectors_;
    std::unordered_map<uintptr_t, std::string> strings_;
    std::string appended_;
    std::array<uintptr_t, 27> fastEnumerationItems_{};
    uint64_t fastEnumerationMutation_ = 0;
    size_t fastEnumerationInvocations_ = 0;
};

uint32_t bind(Dyld32PlatformImportRegistry& imports, std::string_view image,
              std::string_view symbol) {
    Dyld32BindRequest request;
    request.symbolName = symbol;
    uint32_t address = 0;
    const auto status = imports.resolve(image, request, address);
    assert(status);
    return address;
}

void writeCString(GuestAddressSpace& memory, uint32_t address, const char* text) {
    const auto bytes = std::span(reinterpret_cast<const uint8_t*>(text), std::strlen(text) + 1U);
    assert(memory.write(address, bytes));
}

} // namespace

int main() {
    GuestAddressSpace sparse;
    assert(sparse.map(0x1000U, 0x4000U, MemoryAccess::Read | MemoryAccess::Write));
    writeCString(sparse, 0x1000U, "sharedWidget");
    writeCString(sparse, 0x1100U, "addNumber:");
    writeCString(sparse, 0x1200U, "frame");
    writeCString(sparse, 0x1300U, "nameCString");
    writeCString(sparse, 0x1400U, "isEqualToString:");
    writeCString(sparse, 0x1500U, "dark");
    writeCString(sparse, 0x1510U, "dark");
    writeCString(sparse, 0x1700U, "scaleValue:");
    writeCString(sparse, 0x1710U, "notFoundRange");
    writeCString(sparse, 0x1720U, "acceptRange:");
    writeCString(sparse, 0x1730U, "bytes");
    writeCString(sparse, 0x1740U, "appendFormat:");
    writeCString(sparse, 0x1750U, "countByEnumeratingWithState:objects:count:");
    writeCString(sparse, 0x2300U, "operatingSystemVersion");
    writeCString(sparse, 0x1d00U, "removeItemAtPath:error:");
    writeCString(sparse, 0x1c40U, "opaqueColor");
    writeCString(sparse, 0x1c60U, "acceptOpaque:");
    writeCString(sparse, 0x1850U, "%c");
    writeCString(sparse, 0x1e80U, "init");
    const std::array<uint16_t, 5> unicodeText{{'c', 'a', 'f', 'f', 0x00e8U}};
    assert(sparse.write(
        0x1800U, std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(unicodeText.data()),
                                          sizeof(unicodeText))));

    AOT32MemoryArena arena;
    assert(arena.populate(sparse));
    const uint32_t guestInitClass = 0x1e00U;
    const uint32_t guestInitObject = 0x1e40U;
    assert(arena.write(guestInitObject, std::span<const uint8_t>(
        reinterpret_cast<const uint8_t*>(&guestInitClass), sizeof(guestInitClass))));

    Dyld32PlatformImportRegistry imports;
    const uint32_t msgSend = bind(imports, "/usr/lib/libobjc.A.dylib", "_objc_msgSend");
    const uint32_t msgSendStret = bind(imports, "/usr/lib/libobjc.A.dylib", "_objc_msgSend_stret");
    const uint32_t msgSendSuper2Stret =
        bind(imports, "/usr/lib/libobjc.A.dylib", "_objc_msgSendSuper2_stret");
    const uint32_t setPropertyNonatomicCopy =
        bind(imports, "/usr/lib/libobjc.A.dylib", "_objc_setProperty_nonatomic_copy");
    const uint32_t setPropertyAtomicCopy =
        bind(imports, "/usr/lib/libobjc.A.dylib", "_objc_setProperty_atomic_copy");
    const uint32_t setPropertyAtomic =
        bind(imports, "/usr/lib/libobjc.A.dylib", "_objc_setProperty_atomic");
    const uint32_t widgetClass =
        bind(imports, "/System/Library/Frameworks/UIKit.framework/UIKit", "_OBJC_CLASS_$_Widget");
    const uint32_t stringFromClass =
        bind(imports, "/System/Library/Frameworks/Foundation.framework/Foundation",
             "_NSStringFromClass");
    const uint32_t classFromString =
        bind(imports, "/System/Library/Frameworks/Foundation.framework/Foundation",
             "_NSClassFromString");
    const uint32_t stringFromSelector =
        bind(imports, "/System/Library/Frameworks/Foundation.framework/Foundation",
             "_NSStringFromSelector");
    const uint32_t selectorFromString =
        bind(imports, "/System/Library/Frameworks/Foundation.framework/Foundation",
             "_NSSelectorFromString");
    const uint32_t constantStringClass =
        bind(imports, "/System/Library/Frameworks/CoreFoundation.framework/CoreFoundation",
             "___CFConstantStringClassReference");
    const uint32_t mallocToken = bind(imports, "/usr/lib/libSystem.B.dylib", "_malloc");
    const uint32_t callocToken = bind(imports, "/usr/lib/libSystem.B.dylib", "_calloc");
    const uint32_t reallocToken = bind(imports, "/usr/lib/libSystem.B.dylib", "_realloc");
    const uint32_t freeToken = bind(imports, "/usr/lib/libSystem.B.dylib", "_free");
    const uint32_t proxySettingsToken =
        bind(imports, "/System/Library/Frameworks/CFNetwork.framework/CFNetwork",
             "_CFNetworkCopySystemProxySettings");
    const uint32_t cfReleaseToken =
        bind(imports, "/System/Library/Frameworks/CoreFoundation.framework/CoreFoundation",
             "_CFRelease");

    const std::array<uint32_t, 4> firstConstant = {constantStringClass, 0U, 0x1500U, 4U};
    const std::array<uint32_t, 4> secondConstant = {constantStringClass, 0U, 0x1510U, 4U};
    const std::array<uint32_t, 4> unicodeConstant = {constantStringClass, 2000U, 0x1800U, 5U};
    const std::array<uint32_t, 4> charFormatConstant = {constantStringClass, 0U, 0x1850U, 2U};
    assert(arena.write(
        0x1600U, std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(firstConstant.data()),
                                          sizeof(firstConstant))));
    assert(arena.write(
        0x1620U, std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(secondConstant.data()),
                                          sizeof(secondConstant))));
    assert(arena.write(
        0x1820U, std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(unicodeConstant.data()),
                                          sizeof(unicodeConstant))));
    assert(arena.write(
        0x1840U, std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(unicodeConstant.data()),
                                          sizeof(unicodeConstant))));
    assert(arena.write(0x1860U, std::span<const uint8_t>(
                                    reinterpret_cast<const uint8_t*>(charFormatConstant.data()),
                                    sizeof(charFormatConstant))));

    ObjC32ABICatalog catalog;
    assert(catalog.loadText("C\tWidget\tsharedWidget\t@8@0:4\n"
                            "I\tWidget\taddNumber:\ti12@0:4i8\n"
                            "C\tWidget\tscaleValue:\tf12@0:4f8\n"
                            "I\tWidget\tnotFoundRange\t{_NSRange=II}8@0:4\n"
                            "I\tWidget\tacceptRange:\tv16@0:4{_NSRange=II}8\n"
                            "I\tWidget\tframe\t{CGRect={CGPoint=ff}{CGSize=ff}}8@0:4\n"
                            "I\tWidget\tnameCString\t*8@0:4\n"
                            "I\tWidget\tbytes\tr^v8@0:4\n"
                            "I\tWidget\topaqueColor\t^{CGColor=}8@0:4\n"
                            "I\tWidget\tacceptOpaque:\tc12@0:4^{CGColor=}8\n"
                            "I\tWidget\tremoveItemAtPath:error:\tc16@0:4@8^@12\n"));
    ObjC32MethodABI guestInit;
    guestInit.className = "GuestInitProbe";
    guestInit.selector = "init";
    guestInit.guestEncoding = "@8@0:4";
    guestInit.classMethod = false;
    guestInit.guestClassAddress = guestInitClass;
    guestInit.guestSelectorAddress = 0x1e80U;
    guestInit.guestIMP = 0x6001U;
    assert(catalog.add(std::move(guestInit)));

    auto fakeHost = std::make_unique<FakeHostRuntime>();
    FakeHostRuntime* fakeHostView = fakeHost.get();
    Legacy32PlatformRuntime runtime(imports, arena, std::move(fakeHost), std::move(catalog));
    assert(runtime.ownsTarget(msgSend));

    Arm32State processReturnState{};
    runtime.installProcessEntryReturn(processReturnState);
    assert(processReturnState.lr != 0U && runtime.ownsTarget(processReturnState.lr));
    const uint32_t processReturnTarget = processReturnState.lr;
    processReturnState.r[0] = 23U;
    assert(runtime.invoke(processReturnTarget, processReturnState));
    AOT32ProcessExit processExit{};
    assert(runtime.consumeProcessExit(processExit));
    assert(processExit.exitCode == 23);
    assert(!runtime.consumeProcessExit(processExit));

    // Mach-O module initializers execute before the process entry point and each
    // returns through an owned runtime continuation. Verify ARM/Thumb identity,
    // Darwin bootstrap arguments, and exact restoration of the saved entry state.
    Arm32State initializerState{};
    initializerState.pc = 0x7000U;
    initializerState.sp = 0x1f00U;
    initializerState.lr = 0x12345678U;
    initializerState.r[0] = 0xaaaaaaaaU;
    initializerState.r[4] = 0x44444444U;
    initializerState.setThumb(true);
    const Arm32State savedProcessEntry = initializerState;
    const std::array<uint32_t, 2> moduleInitializerTargets{0x5001U, 0x6000U};
    const std::array<uint32_t, 4> initializerArguments{3U, 0x1800U, 0x1810U, 0x1820U};
    assert(runtime.beginModuleInitializers(initializerState, moduleInitializerTargets,
                                           initializerArguments));
    assert(initializerState.pc == 0x5000U && initializerState.thumb());
    assert(initializerState.r[0] == initializerArguments[0]);
    assert(initializerState.r[3] == initializerArguments[3]);
    assert(initializerState.r[4] == savedProcessEntry.r[4]);
    const uint32_t initializerContinuation = initializerState.lr;
    assert(runtime.ownsTarget(initializerContinuation));

    initializerState.r[0] = 0xfeedfaceU;
    assert(runtime.invoke(initializerContinuation, initializerState));
    AOT32GuestTransfer initializerTransfer{};
    assert(runtime.consumeGuestTransfer(initializerTransfer));
    assert(initializerTransfer.targetAddress == 0x6000U);
    assert(initializerState.r[0] == initializerArguments[0]);
    assert(initializerState.sp == savedProcessEntry.sp);
    assert(initializerState.lr == initializerContinuation);

    initializerState.r[0] = 0xbad00badU;
    assert(runtime.invoke(initializerContinuation, initializerState));
    assert(runtime.consumeGuestTransfer(initializerTransfer));
    assert(initializerTransfer.targetAddress == 0x7001U);
    assert(initializerState.pc == savedProcessEntry.pc);
    assert(initializerState.sp == savedProcessEntry.sp);
    assert(initializerState.lr == savedProcessEntry.lr);
    assert(initializerState.r[0] == savedProcessEntry.r[0]);
    assert(initializerState.r[4] == savedProcessEntry.r[4]);

    Arm32State state;
    state.r[0] = 0x1600U;
    state.r[1] = 0x1400U;
    state.r[2] = 0x1620U;
    assert(runtime.invoke(msgSend, state));
    assert(state.r[0] == 1U);

    state = {};
    state.r[0] = 0x1820U;
    state.r[1] = 0x1400U;
    state.r[2] = 0x1840U;
    assert(runtime.invoke(msgSend, state));
    assert(state.r[0] == 1U);

    state = {};
    state.r[0] = widgetClass;
    state.r[1] = 0x1000U;
    assert(runtime.invoke(msgSend, state));
    const uint32_t objectProxy = state.r[0];
    assert(objectProxy >= 0xf8000000U && runtime.proxyCount() == 1);

    // AAPCS soft-float: self/_cmd use r0/r1 and the float argument uses r2.
    state = {};
    state.r[0] = widgetClass;
    state.r[1] = 0x1700U;
    const float scaleInput = 1.5f;
    std::memcpy(&state.r[2], &scaleInput, sizeof(scaleInput));
    assert(runtime.invoke(msgSend, state));
    float scaleOutput = 0.0f;
    std::memcpy(&scaleOutput, &state.r[0], sizeof(scaleOutput));
    assert(std::fabs(scaleOutput - 3.0f) < 0.0001f);

    state = {};
    state.r[0] = 0x2040U;
    state.r[1] = objectProxy;
    state.r[2] = 0x1710U;
    assert(runtime.invoke(msgSendStret, state));
    std::array<uint32_t, 2> notFoundRange{};
    assert(arena.read(0x2040U, std::span<uint8_t>(reinterpret_cast<uint8_t*>(notFoundRange.data()),
                                                  sizeof(notFoundRange))));
    assert(notFoundRange[0] == static_cast<uint32_t>(INT32_MAX));
    assert(notFoundRange[1] == 0U);

    state = {};
    state.r[0] = objectProxy;
    state.r[1] = 0x1720U;
    state.r[2] = static_cast<uint32_t>(INT32_MAX);
    state.r[3] = 7U;
    assert(runtime.invoke(msgSend, state));

    state = {};
    state.r[0] = widgetClass;
    assert(runtime.invoke(stringFromClass, state));
    const uint32_t classNameProxy = state.r[0];
    assert(classNameProxy >= 0xf8000000U);
    state.r[0] = classNameProxy;
    assert(runtime.invoke(classFromString, state));
    assert(state.r[0] >= 0xf8000000U);

    state = {};
    state.r[0] = 0x1100U;
    const uint32_t selRegister = bind(imports, "/usr/lib/libobjc.A.dylib", "_sel_registerName");
    assert(runtime.invoke(selRegister, state));
    const uint32_t selectorProxy = state.r[0];
    state.r[0] = selectorProxy;
    assert(runtime.invoke(stringFromSelector, state));
    const uint32_t selectorNameProxy = state.r[0];
    state.r[0] = selectorNameProxy;
    assert(runtime.invoke(selectorFromString, state));
    assert(state.r[0] == selectorProxy);

    state = {};
    state.r[0] = 0x1e80U;
    assert(runtime.invoke(selRegister, state));
    const uint32_t initSelectorProxy = state.r[0];
    state = {};
    state.r[0] = guestInitObject;
    state.r[1] = initSelectorProxy;
    assert(runtime.invoke(msgSend, state));
    AOT32GuestTransfer initTransfer{};
    assert(runtime.consumeGuestTransfer(initTransfer));
    assert(initTransfer.targetAddress == 0x6001U);

    state = {};
    state.r[0] = objectProxy;
    state.r[1] = 0x1100U;
    state.r[2] = 41U;
    assert(runtime.invoke(msgSend, state));
    assert(state.r[0] == 42U);

    // Modern Clang emits four-register Objective-C property helpers:
    // self, _cmd, value, ivar offset. Copy helpers must never leak host pointers
    // back into ARM32 guest memory.
    state = {};
    state.r[0] = 0x1e00U;
    state.r[2] = objectProxy;
    state.r[3] = 4U;
    assert(runtime.invoke(setPropertyNonatomicCopy, state));
    std::array<uint8_t, 4> propertyBytes{};
    assert(arena.read(0x1e04U, propertyBytes));
    const uint32_t copiedProxy = static_cast<uint32_t>(propertyBytes[0]) |
        (static_cast<uint32_t>(propertyBytes[1]) << 8U) |
        (static_cast<uint32_t>(propertyBytes[2]) << 16U) |
        (static_cast<uint32_t>(propertyBytes[3]) << 24U);
    assert(copiedProxy >= 0xf8000000U && copiedProxy != objectProxy);

    state = {};
    state.r[0] = 0x1e00U;
    state.r[2] = objectProxy;
    state.r[3] = 8U;
    assert(runtime.invoke(setPropertyAtomicCopy, state));
    assert(arena.read(0x1e08U, propertyBytes));
    const uint32_t atomicCopiedProxy = static_cast<uint32_t>(propertyBytes[0]) |
        (static_cast<uint32_t>(propertyBytes[1]) << 8U) |
        (static_cast<uint32_t>(propertyBytes[2]) << 16U) |
        (static_cast<uint32_t>(propertyBytes[3]) << 24U);
    assert(atomicCopiedProxy == copiedProxy);

    state = {};
    state.r[0] = 0x1e00U;
    state.r[2] = objectProxy;
    state.r[3] = 12U;
    assert(runtime.invoke(setPropertyAtomic, state));
    assert(arena.read(0x1e0cU, propertyBytes));
    const uint32_t atomicStoredProxy = static_cast<uint32_t>(propertyBytes[0]) |
        (static_cast<uint32_t>(propertyBytes[1]) << 8U) |
        (static_cast<uint32_t>(propertyBytes[2]) << 16U) |
        (static_cast<uint32_t>(propertyBytes[3]) << 24U);
    assert(atomicStoredProxy == objectProxy);

    state = {};
    state.r[0] = 0x2000U;
    state.r[1] = objectProxy;
    state.r[2] = 0x1200U;
    assert(runtime.invoke(msgSendStret, state));
    std::array<uint8_t, 16> frameBytes{};
    assert(arena.read(0x2000U, frameBytes));
    float frame[4]{};
    std::memcpy(frame, frameBytes.data(), sizeof(frame));
    assert(std::fabs(frame[0] - 1.0f) < 0.001f && std::fabs(frame[3] - 4.0f) < 0.001f);

    // NSOperatingSystemVersion is three NSInteger fields: 24 bytes on the
    // arm64 host and 12 bytes on an ARMv7 guest. The selector-aware bridge must
    // narrow each field rather than copying the anonymous host { ?=qqq } layout.
    state = {};
    state.r[0] = 0x2020U;
    state.r[1] = objectProxy;
    state.r[2] = 0x2300U;
    assert(runtime.invoke(msgSendStret, state));
    std::array<int32_t, 3> operatingSystemVersion{};
    assert(arena.read(
        0x2020U,
        std::span<uint8_t>(reinterpret_cast<uint8_t*>(operatingSystemVersion.data()),
                           sizeof(operatingSystemVersion))));
    assert((operatingSystemVersion == std::array<int32_t, 3>{14, 7, 2}));

    // ARM32 objc_msgSendSuper2_stret carries the hidden result pointer in r0,
    // objc_super* in r1 and _cmd in r2. Once lookup reaches a platform class,
    // Legacy32 must bridge the host aggregate and write it back to the guest
    // result buffer without disturbing the remaining argument ABI.
    constexpr uint32_t superProbeClass = 0x2100U;
    constexpr uint32_t superProbe = 0x2120U;
    constexpr uint32_t superFrameResult = 0x2140U;
    const std::array<uint32_t, 2> superProbeClassWords{0U, widgetClass};
    const std::array<uint32_t, 2> superProbeWords{objectProxy, superProbeClass};
    assert(arena.write(
        superProbeClass,
        std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(superProbeClassWords.data()),
                                 sizeof(superProbeClassWords))));
    assert(arena.write(
        superProbe,
        std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(superProbeWords.data()),
                                 sizeof(superProbeWords))));
    state = {};
    state.r[0] = superFrameResult;
    state.r[1] = superProbe;
    state.r[2] = 0x1200U;
    assert(runtime.invoke(msgSendSuper2Stret, state));
    std::array<uint8_t, 16> superFrameBytes{};
    assert(arena.read(superFrameResult, superFrameBytes));
    float superFrame[4]{};
    std::memcpy(superFrame, superFrameBytes.data(), sizeof(superFrame));
    assert(std::fabs(superFrame[0] - 1.0f) < 0.001f &&
           std::fabs(superFrame[3] - 4.0f) < 0.001f);

    state = {};
    state.r[0] = objectProxy;
    state.r[1] = 0x1300U;
    assert(runtime.invoke(msgSend, state));
    assert(state.r[0] >= 0x30000000U);
    std::string copiedCString;
    assert(arena.readCString(state.r[0], 256U, copiedCString));
    assert(copiedCString == FakeHostRuntime::kCString);

    state = {};
    state.r[0] = objectProxy;
    state.r[1] = 0x1c40U;
    assert(runtime.invoke(msgSend, state));
    const uint32_t opaquePointer = state.r[0];
    assert(opaquePointer >= 0xf7000000U && opaquePointer < 0xf8000000U);
    state = {};
    state.r[0] = objectProxy;
    state.r[1] = 0x1c60U;
    state.r[2] = opaquePointer;
    assert(runtime.invoke(msgSend, state));
    assert(state.r[0] == 1U);

    state = {};
    state.r[0] = objectProxy;
    state.r[1] = 0x1730U;
    assert(runtime.invoke(msgSend, state));
    assert(state.r[0] >= 0x30000000U);
    std::array<uint8_t, FakeHostRuntime::kBytes.size()> mirroredBytes{};
    assert(arena.read(state.r[0], mirroredBytes));
    assert(mirroredBytes == FakeHostRuntime::kBytes);

    state = {};
    state.r[0] = objectProxy;
    state.r[1] = 0x1740U;
    state.r[2] = 0x1860U;
    state.r[3] = static_cast<uint32_t>('Z');
    assert(runtime.invoke(msgSend, state));
    assert(fakeHostView->appended() == "Z");

    constexpr uint32_t errorSlot = 0x1c00U;
    constexpr uint32_t errorSentinelSlot = errorSlot + sizeof(uint32_t);
    const uint32_t sentinel = 0xa5a55a5aU;
    assert(arena.write(
        errorSentinelSlot,
        std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(&sentinel), sizeof(sentinel))));
    state = {};
    state.r[0] = objectProxy;
    state.r[1] = 0x1d00U;
    state.r[2] = objectProxy;
    state.r[3] = errorSlot;
    assert(runtime.invoke(msgSend, state));
    assert(state.r[0] == 0U);
    uint32_t guestError = 0, sentinelAfter = 0;
    assert(arena.read(errorSlot, std::span<uint8_t>(reinterpret_cast<uint8_t*>(&guestError),
                                                    sizeof(guestError))));
    assert(
        arena.read(errorSentinelSlot, std::span<uint8_t>(reinterpret_cast<uint8_t*>(&sentinelAfter),
                                                         sizeof(sentinelAfter))));
    assert(guestError >= 0xf8000000U);
    assert(sentinelAfter == sentinel);

    constexpr uint32_t enumerationState = 0x1900U;
    constexpr uint32_t enumerationObjects = 0x1a00U;
    constexpr uint32_t enumerationCapacitySlot = 0x1b00U;
    const uint32_t enumerationCapacity = 16U;
    assert(
        arena.write(enumerationCapacitySlot,
                    std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(&enumerationCapacity),
                                             sizeof(enumerationCapacity))));
    auto enumerate = [&]() {
        Arm32State enumerationCall{};
        enumerationCall.r[0] = objectProxy;
        enumerationCall.r[1] = 0x1750U;
        enumerationCall.r[2] = enumerationState;
        enumerationCall.r[3] = enumerationObjects;
        enumerationCall.sp = enumerationCapacitySlot;
        const auto enumerationStatus = runtime.invoke(msgSend, enumerationCall);
        if (!enumerationStatus)
            std::fprintf(stderr, "enumeration failed: %s\n", enumerationStatus.message.c_str());
        assert(enumerationStatus);
        return enumerationCall.r[0];
    };
    assert(enumerate() == 16U);
    assert(fakeHostView->fastEnumerationInvocations() == 1U);
    assert(enumerate() == 11U);
    assert(fakeHostView->fastEnumerationInvocations() == 1U);
    assert(enumerate() == 0U);
    assert(fakeHostView->fastEnumerationInvocations() == 2U);

    state = {};
    assert(runtime.invoke(proxySettingsToken, state));
    const uint32_t proxySettings = state.r[0];
    assert(proxySettings >= 0xf8000000U);
    state.r[0] = proxySettings;
    assert(runtime.invoke(cfReleaseToken, state));

    state = {};
    state.r[0] = 64U;
    assert(runtime.invoke(mallocToken, state));
    const uint32_t first = state.r[0];
    assert(first >= 0x30000000U && arena.validate(first, 64, MemoryAccess::Write));
    std::memset(arena.base() + first, 0x5a, 64);

    state = {};
    state.r[0] = 4U;
    state.r[1] = 16U;
    assert(runtime.invoke(callocToken, state));
    const uint32_t zeroed = state.r[0];
    for (size_t index = 0; index < 64; ++index)
        assert(arena.base()[zeroed + index] == 0);

    state = {};
    state.r[0] = first;
    state.r[1] = 128U;
    assert(runtime.invoke(reallocToken, state));
    const uint32_t grown = state.r[0];
    for (size_t index = 0; index < 64; ++index)
        assert(arena.base()[grown + index] == 0x5a);

    state = {};
    state.r[0] = grown;
    assert(runtime.invoke(freeToken, state));
    state.r[0] = zeroed;
    assert(runtime.invoke(freeToken, state));

    return 0;
}
