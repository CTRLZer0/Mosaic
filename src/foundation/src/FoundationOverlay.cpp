#include <mosaic/foundation/FoundationOverlay.h>
#include <mosaic/foundation/GuestProcessContext.h>

#include <string>
#include <vector>

#include <mosaic/core/Log.h>
#include <mosaic/objc/RuntimeBridge.h>

#if defined(__APPLE__)

namespace mosaic::foundation {
namespace {

core::Status contextStatus(MOSAICGuestProcessContextResult result,
                           std::string_view operation) {
    if (result == MOSAICGuestProcessContextOK) return core::Status::ok();
    std::string detail;
    switch (result) {
        case MOSAICGuestProcessContextInvalidArgument: detail = "invalid argument"; break;
        case MOSAICGuestProcessContextFoundationUnavailable: detail = "Foundation unavailable"; break;
        case MOSAICGuestProcessContextInvalidBundle: detail = "invalid guest bundle"; break;
        case MOSAICGuestProcessContextInvalidUTF8: detail = "invalid UTF-8"; break;
        default: detail = "unknown process-context error"; break;
    }
    return core::Status::error(core::StatusCode::InvalidFormat,
        std::string(operation) + ": " + detail);
}

}  // namespace

void FoundationOverlay::apply() {
    core::logMessage(core::LogLevel::Info, "foundation",
                     "guest process identity overlay available on native Foundation");
}

bool FoundationOverlay::hasOverride(std::string_view className) {
    if (!objc::hasNativeClass(className)) return false;
    if (!MOSAICGuestProcessContextIsInstalled()) return false;
    return className == "NSBundle" || className == "NSProcessInfo";
}

core::Status FoundationOverlay::setGuestMainBundle(std::string_view bundlePath) {
    const std::string terminatedPath(bundlePath);
    return contextStatus(
        MOSAICGuestProcessContextSetBundlePath(terminatedPath.c_str()),
        "unable to virtualize NSBundle.mainBundle");
}

core::Status FoundationOverlay::setGuestProcessArguments(
    const std::vector<std::string>& arguments) {
    std::vector<const char*> values;
    values.reserve(arguments.size());
    for (const auto& argument : arguments) values.push_back(argument.c_str());
    return contextStatus(
        MOSAICGuestProcessContextSetArguments(static_cast<int>(values.size()), values.data()),
        "unable to virtualize NSProcessInfo arguments");
}

}  // namespace mosaic::foundation

#else

namespace mosaic::foundation {

void FoundationOverlay::apply() {}

bool FoundationOverlay::hasOverride(std::string_view) {
    return false;
}

core::Status FoundationOverlay::setGuestMainBundle(std::string_view) {
    return core::Status::ok();
}

core::Status FoundationOverlay::setGuestProcessArguments(const std::vector<std::string>&) {
    return core::Status::ok();
}

}  // namespace mosaic::foundation

#endif
