// Mosaic — application preflight and private dependency closure planning.
// SPDX-License-Identifier: AGPL-3.0-only
#include <mosaic/runtime/FrameworkRouteResolver.h>
#include <mosaic/runtime/ApplicationRuntime.h>

#include "ApplicationRuntimeTrace.h"
#include "GuestClosurePlanner.h"

#include "SignaturePolicy.h"

namespace mosaic::runtime {
namespace {

using detail::emitInitializationTrace;

}  // namespace

core::Status ApplicationRuntime::preflight(const std::string& bundlePath, LaunchPlan& out) const {
    return preflightImpl(bundlePath, out, false);
}

core::Status ApplicationRuntime::preflightImpl(const std::string& bundlePath, LaunchPlan& out,
                                               bool allowUnverifiedSignatures) const {
    LaunchPlan plan;
    auto status = bundleInspector_.inspect(bundlePath, plan.application);
    if (!status) {
        return status;
    }
    status = loader_.inspectImage(plan.application.executablePath, plan.mainImage);
    if (!status) {
        return status;
    }
    status = detail::validateRuntimeArchitecture(plan.mainImage);
    if (!status) {
        return status;
    }
    if (plan.mainImage.type != loader::ImageType::Executable) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "CFBundleExecutable is not a Mach-O executable");
    }
    if (!plan.mainImage.entryPointOffset.has_value()) {
        return core::Status::error(core::StatusCode::Unsupported,
                                   "Mach-O executable has no LC_MAIN entry point");
    }

    loader::CodeSignatureInfo signature;
    status = signatureVerifier_.verify(plan.application.executablePath, plan.mainImage, signature);
    if (!status) {
        const bool probeSafeFailure = detail::mayBypassUnverifiedSignatureFailure(
            allowUnverifiedSignatures, status.code);
        if (!probeSafeFailure) {
            return status;
        }
        emitInitializationTrace("signature-probe-bypass", plan.application.executablePath);
        plan.codeSignatureAccepted = true;
#if !defined(__APPLE__)
        plan.codeSignatureValid = true;
#endif
    } else {
        plan.codeSignatureValid = signature.codeSlotsValid;
        plan.codeSignatureAccepted = signature.codeSlotsValid;
        plan.mainImage.verifiedSourceDigest = signature.sourceDigest;
        if (!signature.codeDirectories.empty()) {
            const auto& directory = signature.codeDirectories.front();
            plan.cdHash = directory.cdHash;
            plan.adHocSignature = directory.adHoc;
        }
    }

    loader::MappedImage mappedImage;
    const auto* expectedDigest = plan.mainImage.verifiedSourceDigest.has_value()
        ? &*plan.mainImage.verifiedSourceDigest : nullptr;
    status = loader_.materializeImage(
        plan.application.executablePath, 0, mappedImage,
        protectedImageMaterializer_.get(), expectedDigest);
    if (!status) {
        return status;
    }
    plan.mappedImageSize = mappedImage.bytes().size();
    plan.entryPointAddress = mappedImage.entryPointAddress();

    detail::FrameworkRouteLookup routeLookup =
        [this](std::string_view installName) -> std::optional<routing::Route> {
#if defined(_WIN32)
        return resolveFrameworkRoute(router_, shimRegistry_, installName);
#else
        if (const auto route = router_.resolve(installName)) return *route;
        return std::nullopt;
#endif
    };
    detail::GuestClosurePlanner closurePlanner(
        plan.application, loader_, signatureVerifier_, std::move(routeLookup),
        allowUnverifiedSignatures, {}, protectedImageMaterializer_.get());
    status = closurePlanner.classifyDependencies(
        plan.application.executablePath, plan.mainImage, plan.dependencies);
    if (!status) return status;
    plan.guestImages = closurePlanner.takeImages();
    out = std::move(plan);
    return core::Status::ok();
}


}  // namespace mosaic::runtime
