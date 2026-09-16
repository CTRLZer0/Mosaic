#include <Legacy32FoundationFileBridge.h>

#include <Darwin32Syscall.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <optional>
#include <string>

namespace mosaic::legacy32 {
namespace {

struct PathArgumentSet {
    std::array<size_t, 2> indices{};
    size_t count = 0;
};

std::optional<PathArgumentSet> pathArgumentsForSelector(std::string_view className,
                                                        std::string_view selector) {
    PathArgumentSet one{{0U, 0U}, 1U};
    if (className == "UIImage" &&
        (selector == "imageWithContentsOfFile:" || selector == "initWithContentsOfFile:"))
        return one;
    if (className == "NSBundle" && selector == "bundleWithPath:")
        return one;
    if (className != "NSFileManager")
        return std::nullopt;
    if (selector == "fileExistsAtPath:" || selector == "fileExistsAtPath:isDirectory:" ||
        selector == "attributesOfItemAtPath:error:" ||
        selector == "attributesOfFileSystemForPath:error:" ||
        selector == "contentsOfDirectoryAtPath:error:" ||
        selector == "subpathsOfDirectoryAtPath:error:" || selector == "subpathsAtPath:" ||
        selector == "contentsAtPath:" || selector == "isReadableFileAtPath:" ||
        selector == "isWritableFileAtPath:" || selector == "isExecutableFileAtPath:" ||
        selector == "isDeletableFileAtPath:" || selector == "enumeratorAtPath:" ||
        selector == "createDirectoryAtPath:withIntermediateDirectories:attributes:error:" ||
        selector == "createFileAtPath:contents:attributes:" ||
        selector == "removeItemAtPath:error:" || selector == "fileAttributesAtPath:traverseLink:") {
        return one;
    }
    if (selector == "setAttributes:ofItemAtPath:error:")
        return PathArgumentSet{{1U, 0U}, 1U};
    if (selector == "moveItemAtPath:toPath:error:" || selector == "copyItemAtPath:toPath:error:" ||
        selector == "linkItemAtPath:toPath:error:" || selector == "contentsEqualAtPath:andPath:") {
        return PathArgumentSet{{0U, 1U}, 2U};
    }
    return std::nullopt;
}

uintptr_t decodePointer(const std::vector<uint8_t>& bytes) {
    uintptr_t value = 0;
    std::memcpy(&value, bytes.data(), std::min(bytes.size(), sizeof(value)));
    return value;
}

void encodePointer(uintptr_t value, std::vector<uint8_t>& bytes) {
    std::fill(bytes.begin(), bytes.end(), 0U);
    std::memcpy(bytes.data(), &value, std::min(bytes.size(), sizeof(value)));
}

} // namespace

core::Status Legacy32FoundationFileBridge::rewritePathArguments(
    std::string_view className, std::string_view selectorName,
    std::vector<ObjC32HostArgument>& arguments) const {
    const auto pathArguments = pathArgumentsForSelector(className, selectorName);
    if (!pathArguments.has_value())
        return core::Status::ok();
    if (files_ == nullptr || objcRuntime_ == nullptr) {
        return core::Status::error(core::StatusCode::Unsupported,
                                   "Legacy32 Objective-C file bridge has no VFS service");
    }

    for (size_t position = 0; position < pathArguments->count; ++position) {
        const size_t index = pathArguments->indices[position];
        if (index >= arguments.size()) {
            return core::Status::error(core::StatusCode::IntegrityFailure,
                                       "Legacy32 Objective-C file path argument index is invalid");
        }
        auto& argument = arguments[index];
        if (argument.type.kind != BridgeValueKind::Object || argument.bytes.empty()) {
            return core::Status::error(core::StatusCode::IntegrityFailure,
                                       "Legacy32 Objective-C file path argument is not an object");
        }
        const uintptr_t pathObject = decodePointer(argument.bytes);
        if (pathObject == 0U)
            continue;

        std::string guestPath;
        auto status = objcRuntime_->stringValue(pathObject, guestPath);
        if (!status)
            return status;
        const auto hostPath = files_->resolveGuestPath(guestPath);
        if (!hostPath.has_value()) {
            return core::Status::error(core::StatusCode::NotFound,
                                       "Legacy32 Objective-C file path is outside mounted VFS: " +
                                           guestPath);
        }
        uintptr_t hostPathObject = 0;
        status = objcRuntime_->createString(*hostPath, hostPathObject);
        if (!status)
            return status;
        encodePointer(hostPathObject, argument.bytes);
    }
    return core::Status::ok();
}

} // namespace mosaic::legacy32
