#include <mosaic/runtime/ApplicationRuntime.h>

#include <iostream>

namespace {

int failures = 0;

void check(bool condition, const char* message) {
    if (condition) return;
    std::cerr << "FAIL: " << message << '\n';
    ++failures;
}

mosaic::runtime::LaunchPlan readyPlan() {
    mosaic::runtime::LaunchPlan plan;
    plan.mainImage.type = mosaic::loader::ImageType::Executable;
    plan.mainImage.entryPointOffset = 0;
    plan.codeSignatureValid = true;
    plan.mappedImageSize = 4096;
    plan.entryPointAddress = 0x100000000ULL;
    return plan;
}

}  // namespace

int main() {
    using namespace mosaic::runtime;

    LaunchPlan empty;
    check(!empty.isReady(), "default launch plan must fail closed");

    auto plan = readyPlan();
    check(plan.isReady(), "minimal verified executable plan should be ready");

    DependencyPlan unresolved;
    unresolved.installName = "Missing.framework/Missing";
    unresolved.disposition = DependencyDisposition::Unresolved;
    plan.dependencies.push_back(unresolved);
    check(!plan.isReady(), "strong unresolved dependency must block launch");

    plan.dependencies.back().disposition = DependencyDisposition::WeakMissing;
    check(plan.isReady(), "weak missing dependency must not block launch");

    GuestImagePlan guest;
    guest.path = "/tmp/Guest.dylib";
    guest.image.type = mosaic::loader::ImageType::DynamicLibrary;
    guest.codeSignatureValid = true;
    guest.mappedImageSize = 8192;
    plan.guestImages.push_back(guest);
    check(plan.isReady(), "verified private dylib should preserve readiness");

    plan.guestImages.back().dependencies.push_back(unresolved);
    check(!plan.isReady(), "unresolved dependency in private dylib must block launch");
    plan.guestImages.back().dependencies.back().disposition = DependencyDisposition::HostForward;
    check(plan.isReady(), "resolved private dylib dependency should restore readiness");

    PreparedApplication prepared;
    prepared.plan = plan;
    check(!prepared.isReadyForExecution(), "fixups are required before execution");
    prepared.fixups.present = true;
    prepared.fixups.applied = true;
    check(prepared.isReadyForExecution(), "main fixups make a guest-free preparation executable");

    PreparedGuestImage preparedGuest;
    preparedGuest.plan = plan.guestImages.front();
    prepared.guestImages.push_back(preparedGuest);
    check(!prepared.isReadyForExecution(), "every private image requires applied fixups");
    prepared.guestImages.back().fixups.present = true;
    prepared.guestImages.back().fixups.applied = true;
    check(prepared.isReadyForExecution(), "all applied fixups should make preparation ready");

    return failures == 0 ? 0 : 1;
}
