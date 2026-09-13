#include <Legacy32PlatformRuntime.h>

#include <cassert>
#include <cmath>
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
    static constexpr uintptr_t kClass = 0x11110000U;
    static constexpr uintptr_t kMetaClass = 0x11111000U;
    static constexpr uintptr_t kObject = 0x22220000U;
    static constexpr char kCString[] = "legacy-cstring";

    uintptr_t resolveClass(std::string_view name) override {
        return name == "Widget" ? kClass : 0;
    }
    uintptr_t resolveMetaClass(std::string_view name) override {
        return name == "Widget" ? kMetaClass : 0;
    }
    uintptr_t resolveSelector(std::string_view name) override {
        const auto [it, inserted] = selectors_.try_emplace(std::string(name), nextSelector_);
        if (inserted) ++nextSelector_;
        return it->second;
    }
    mosaic::core::Status selectorName(uintptr_t selector, std::string& out) override {
        for (const auto& [name, value] : selectors_) {
            if (value == selector) { out = name; return mosaic::core::Status::ok(); }
        }
        return mosaic::core::Status::error(mosaic::core::StatusCode::NotFound,
                                           "unknown fake selector");
    }
    mosaic::core::Status createString(std::string_view value, uintptr_t& object) override {
        const auto [it, inserted] = strings_.try_emplace(nextString_, std::string(value));
        object = it->first;
        if (inserted) nextString_ += 0x10U;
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
            (!classObject && receiver == kObject)) {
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

    mosaic::core::Status describeMethod(uintptr_t, std::string_view selector,
                                        bool classMethod, ObjC32HostMethod& out) override {
        out = {};
        out.selectorName = selector;
        out.selector = resolveSelector(selector);
        out.classMethod = classMethod;
        out.arguments = {hostType(BridgeValueKind::Object, 8, "@"),
                         hostType(BridgeValueKind::Selector, 8, ":")};
        if (selector == "sharedWidget" && classMethod) {
            out.returnType = hostType(BridgeValueKind::Object, 8, "@");
            return mosaic::core::Status::ok();
        }
        if (selector == "addNumber:" && !classMethod) {
            out.returnType = hostType(BridgeValueKind::SignedInteger, 8, "q");
            out.arguments.push_back(hostType(BridgeValueKind::SignedInteger, 8, "q"));
            return mosaic::core::Status::ok();
        }
        if (selector == "frame" && !classMethod) {
            out.returnType = hostType(BridgeValueKind::Aggregate, 32,
                                      "{CGRect={CGPoint=dd}{CGSize=dd}}");
            return mosaic::core::Status::ok();
        }
        if (selector == "nameCString" && !classMethod) {
            out.returnType = hostType(BridgeValueKind::CString, sizeof(uintptr_t), "*");
            return mosaic::core::Status::ok();
        }
        if (selector == "isEqualToString:" && !classMethod) {
            out.returnType = hostType(BridgeValueKind::Bool, 1, "B");
            out.arguments.push_back(hostType(BridgeValueKind::Object, sizeof(uintptr_t), "@"));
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
        if (method.selectorName == "sharedWidget") {
            result.bytes.resize(8);
            std::memcpy(result.bytes.data(), &kObject, 8);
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
        if (method.selectorName == "frame") {
            const double frame[4] = {1.0, 2.0, 3.0, 4.0};
            result.bytes.resize(sizeof(frame));
            std::memcpy(result.bytes.data(), frame, sizeof(frame));
            return mosaic::core::Status::ok();
        }
        if (method.selectorName == "nameCString") {
            const uintptr_t pointer = reinterpret_cast<uintptr_t>(kCString);
            result.bytes.resize(sizeof(pointer));
            std::memcpy(result.bytes.data(), &pointer, sizeof(pointer));
            return mosaic::core::Status::ok();
        }
        if (method.selectorName == "isEqualToString:") {
            assert(arguments.size() == 1 && arguments[0].bytes.size() == sizeof(uintptr_t));
            uintptr_t other = 0;
            std::memcpy(&other, arguments[0].bytes.data(), sizeof(other));
            const auto lhs = strings_.find(receiver);
            const auto rhs = strings_.find(other);
            const uint8_t equal = lhs != strings_.end() && rhs != strings_.end() &&
                                  lhs->second == rhs->second;
            result.bytes.assign(1, equal);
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

}  // namespace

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

    AOT32MemoryArena arena;
    assert(arena.populate(sparse));

    Dyld32PlatformImportRegistry imports;
    const uint32_t msgSend = bind(imports, "/usr/lib/libobjc.A.dylib", "_objc_msgSend");
    const uint32_t msgSendStret = bind(imports, "/usr/lib/libobjc.A.dylib", "_objc_msgSend_stret");
    const uint32_t widgetClass = bind(imports,
        "/System/Library/Frameworks/UIKit.framework/UIKit", "_OBJC_CLASS_$_Widget");
    const uint32_t stringFromClass = bind(imports,
        "/System/Library/Frameworks/Foundation.framework/Foundation", "_NSStringFromClass");
    const uint32_t classFromString = bind(imports,
        "/System/Library/Frameworks/Foundation.framework/Foundation", "_NSClassFromString");
    const uint32_t stringFromSelector = bind(imports,
        "/System/Library/Frameworks/Foundation.framework/Foundation", "_NSStringFromSelector");
    const uint32_t selectorFromString = bind(imports,
        "/System/Library/Frameworks/Foundation.framework/Foundation", "_NSSelectorFromString");
    const uint32_t constantStringClass = bind(imports,
        "/System/Library/Frameworks/CoreFoundation.framework/CoreFoundation",
        "___CFConstantStringClassReference");
    const uint32_t mallocToken = bind(imports, "/usr/lib/libSystem.B.dylib", "_malloc");
    const uint32_t callocToken = bind(imports, "/usr/lib/libSystem.B.dylib", "_calloc");
    const uint32_t reallocToken = bind(imports, "/usr/lib/libSystem.B.dylib", "_realloc");
    const uint32_t freeToken = bind(imports, "/usr/lib/libSystem.B.dylib", "_free");

    const std::array<uint32_t, 4> firstConstant = {constantStringClass, 0U, 0x1500U, 4U};
    const std::array<uint32_t, 4> secondConstant = {constantStringClass, 0U, 0x1510U, 4U};
    assert(arena.write(0x1600U, std::span<const uint8_t>(
        reinterpret_cast<const uint8_t*>(firstConstant.data()), sizeof(firstConstant))));
    assert(arena.write(0x1620U, std::span<const uint8_t>(
        reinterpret_cast<const uint8_t*>(secondConstant.data()), sizeof(secondConstant))));

    ObjC32ABICatalog catalog;
    assert(catalog.loadText(
        "C\tWidget\tsharedWidget\t@8@0:4\n"
        "I\tWidget\taddNumber:\ti12@0:4i8\n"
        "I\tWidget\tframe\t{CGRect={CGPoint=ff}{CGSize=ff}}8@0:4\n"
        "I\tWidget\tnameCString\t*8@0:4\n"));

    Legacy32PlatformRuntime runtime(imports, arena, std::make_unique<FakeHostRuntime>(),
                                    std::move(catalog));
    assert(runtime.ownsTarget(msgSend));

    Arm32State state;
    state.r[0] = 0x1600U;
    state.r[1] = 0x1400U;
    state.r[2] = 0x1620U;
    assert(runtime.invoke(msgSend, state));
    assert(state.r[0] == 1U);

    state = {};
    state.r[0] = widgetClass;
    state.r[1] = 0x1000U;
    assert(runtime.invoke(msgSend, state));
    const uint32_t objectProxy = state.r[0];
    assert(objectProxy >= 0xf8000000U && runtime.proxyCount() == 1);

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
    state.r[0] = objectProxy;
    state.r[1] = 0x1100U;
    state.r[2] = 41U;
    assert(runtime.invoke(msgSend, state));
    assert(state.r[0] == 42U);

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

    state = {};
    state.r[0] = objectProxy;
    state.r[1] = 0x1300U;
    assert(runtime.invoke(msgSend, state));
    assert(state.r[0] >= 0x30000000U);
    std::string copiedCString;
    assert(arena.readCString(state.r[0], 256U, copiedCString));
    assert(copiedCString == FakeHostRuntime::kCString);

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
    for (size_t index = 0; index < 64; ++index) assert(arena.base()[zeroed + index] == 0);

    state = {};
    state.r[0] = first;
    state.r[1] = 128U;
    assert(runtime.invoke(reallocToken, state));
    const uint32_t grown = state.r[0];
    for (size_t index = 0; index < 64; ++index) assert(arena.base()[grown + index] == 0x5a);

    state = {};
    state.r[0] = grown;
    assert(runtime.invoke(freeToken, state));
    state.r[0] = zeroed;
    assert(runtime.invoke(freeToken, state));

    return 0;
}
