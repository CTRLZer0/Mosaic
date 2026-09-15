#include <Legacy32CoreFoundationRuntime.h>

#include <ObjC32HostRuntime.h>

#include <algorithm>
#include <cstring>

namespace mosaic::legacy32 {
namespace {

uintptr_t decodePointer(const std::vector<uint8_t>& bytes) {
    uintptr_t value = 0;
    if (!bytes.empty())
        std::memcpy(&value, bytes.data(), std::min(bytes.size(), sizeof(value)));
    return value;
}

core::Status requireObjectResult(const ObjC32HostMethod& method, std::string_view operation) {
    if (method.arguments.size() != 2U || method.returnType.kind != BridgeValueKind::Object) {
        return core::Status::error(core::StatusCode::IntegrityFailure,
                                   std::string(operation) + " host signature is unexpected");
    }
    return core::Status::ok();
}

} // namespace

core::Status Legacy32CoreFoundationRuntime::createUUID(uintptr_t& object) const {
    object = 0;
    const uintptr_t uuidClass = objcRuntime_.resolveClass("NSUUID");
    if (uuidClass == 0U) {
        return core::Status::error(core::StatusCode::Unsupported,
                                   "host Foundation does not provide NSUUID");
    }
    ObjC32HostMethod method;
    auto status = objcRuntime_.describeMethod(uuidClass, "UUID", true, method);
    if (!status)
        return status;
    status = requireObjectResult(method, "NSUUID UUID");
    if (!status)
        return status;
    ObjC32HostResult result;
    status = objcRuntime_.invoke(uuidClass, method, {}, result);
    if (!status)
        return status;
    object = decodePointer(result.bytes);
    if (object == 0U) {
        return core::Status::error(core::StatusCode::IntegrityFailure,
                                   "host NSUUID UUID returned nil");
    }
    return core::Status::ok();
}

core::Status Legacy32CoreFoundationRuntime::createUUIDString(uintptr_t uuidObject,
                                                             uintptr_t& stringObject) const {
    stringObject = 0;
    if (uuidObject == 0U) {
        return core::Status::error(core::StatusCode::InvalidArgument,
                                   "CFUUIDCreateString received a null UUID");
    }
    ObjC32HostMethod method;
    auto status = objcRuntime_.describeMethod(uuidObject, "UUIDString", false, method);
    if (!status)
        return status;
    status = requireObjectResult(method, "NSUUID UUIDString");
    if (!status)
        return status;
    ObjC32HostResult result;
    status = objcRuntime_.invoke(uuidObject, method, {}, result);
    if (!status)
        return status;
    stringObject = decodePointer(result.bytes);
    if (stringObject == 0U) {
        return core::Status::error(core::StatusCode::IntegrityFailure,
                                   "host NSUUID UUIDString returned nil");
    }
    return core::Status::ok();
}

} // namespace mosaic::legacy32
