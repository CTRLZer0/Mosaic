// Mosaic — application preflight and private dependency closure planning.
// SPDX-License-Identifier: AGPL-3.0-only
#include <mosaic/runtime/FrameworkRouteResolver.h>
#include <mosaic/runtime/ApplicationRuntime.h>

#include "ApplicationRuntimeTrace.h"
#include "GuestClosurePlanner.h"

#include "SignaturePolicy.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace mosaic::runtime {
namespace {

using detail::emitInitializationTrace;

bool hasMachOMagic(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file) return false;
    unsigned char magic[4] = {};
    file.read(reinterpret_cast<char*>(magic), sizeof(magic));
    if (file.gcount() != static_cast<std::streamsize>(sizeof(magic))) {
        return false;
    }
    const bool thin64 = magic[0] == 0xCF && magic[1] == 0xFA &&
                        magic[2] == 0xED && magic[3] == 0xFE;
    const bool thin32 = magic[0] == 0xCE && magic[1] == 0xFA &&
                        magic[2] == 0xED && magic[3] == 0xFE;
    const bool fat = (magic[0] == 0xCA && magic[1] == 0xFE &&
                      magic[2] == 0xBA && magic[3] == 0xBE) ||
                     (magic[0] == 0xBE && magic[1] == 0xBA &&
                      magic[2] == 0xFE && magic[3] == 0xCA);
    return thin64 || thin32 || fat;
}

// Phase F: every Mach-O below the three dynamic-loading roots is planned as an
// extra closure root, deduplicated by canonical path. This makes dlopen-loaded
// frameworks and IDE plug-ins visible to the offline audit.
std::vector<std::string> collectAuditRoots(const std::string& bundlePath) {
    std::vector<std::string> roots;
    const std::filesystem::path contents =
        std::filesystem::path(bundlePath) / "Contents";
    for (const char* directoryName :
         {"Frameworks", "SharedFrameworks", "PlugIns"}) {
        const std::filesystem::path directory = contents / directoryName;
        std::error_code error;
        if (!std::filesystem::is_directory(directory, error) || error) {
            continue;
        }
        for (std::filesystem::recursive_directory_iterator
                 iterator(directory,
                          std::filesystem::directory_options::skip_permission_denied,
                          error),
             end;
             iterator != end; iterator.increment(error)) {
            if (error) {
                error.clear();
                continue;
            }
            std::error_code typeError;
            if (!iterator->is_regular_file(typeError) || typeError) continue;
            if (!hasMachOMagic(iterator->path())) continue;
            roots.push_back(iterator->path().string());
        }
    }
    std::sort(roots.begin(), roots.end());
    roots.erase(std::unique(roots.begin(), roots.end()), roots.end());
    return roots;
}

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
    plan.mappedImageSize = mappedImage.virtualSpanSize();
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
    const compatibility::ShimRegistry* shimRegistry = nullptr;
#if defined(_WIN32)
    shimRegistry = &shimRegistry_;
#endif
    detail::GuestClosurePlanner closurePlanner(
        plan.application, loader_, signatureVerifier_, std::move(routeLookup),
        allowUnverifiedSignatures, {}, protectedImageMaterializer_.get(),
        shimRegistry);
    status = closurePlanner.classifyDependencies(
        plan.application.executablePath, plan.mainImage, plan.dependencies);
    if (!status) return status;

    const char* auditAll = std::getenv("MOSAIC_IMPORT_AUDIT_ALL");
    if (auditAll != nullptr && auditAll[0] != '\0') {
        size_t plannedRoots = 0;
        size_t failedRoots = 0;
        for (const auto& root : collectAuditRoots(bundlePath)) {
            const auto rootStatus = closurePlanner.planRootImage(root, true);
            if (!rootStatus) {
                ++failedRoots;
                std::fprintf(stderr, "[mosaic:audit] root %s: %s\n",
                             root.c_str(), rootStatus.message.c_str());
                continue;
            }
            ++plannedRoots;
        }
        emitInitializationTrace("import-audit-roots", "@closure", {}, {},
                                plannedRoots);
        if (plannedRoots == 0 && failedRoots != 0) {
            return core::Status::error(
                core::StatusCode::Unsupported,
                "import audit could not plan any additional closure root");
        }
        std::fprintf(stderr, "[mosaic:audit] %zu roots planned, %zu failed\n",
                     plannedRoots, failedRoots);
    }

    plan.guestImages = closurePlanner.takeImages();
    out = std::move(plan);
    return core::Status::ok();
}


}  // namespace mosaic::runtime
