#include <iostream>
#include <string_view>

#include <mosaic/runtime/ApplicationRuntime.h>

namespace {

std::string_view architectureName(mosaic::loader::Architecture architecture) {
    return architecture == mosaic::loader::Architecture::Arm64e ? "arm64e" : "arm64";
}

std::string_view dispositionName(mosaic::runtime::DependencyDisposition disposition) {
    switch (disposition) {
        case mosaic::runtime::DependencyDisposition::HostForward:
            return "forward";
        case mosaic::runtime::DependencyDisposition::CompatibilityLayer:
            return "compat";
        case mosaic::runtime::DependencyDisposition::Unresolved:
            return "unresolved";
    }
    return "unresolved";
}

void printUsage(std::ostream& stream) {
    stream << "Usage: mosaic-run <application.app>\n"
              "\n"
              "Validate a macOS application bundle and print Mosaic's launch preflight.\n";
}

}  // namespace

int main(int argc, char** argv) {
    if (argc != 2 || std::string_view(argv[1]) == "--help") {
        printUsage(argc == 2 ? std::cout : std::cerr);
        return argc == 2 ? 0 : 64;
    }

    mosaic::runtime::ApplicationRuntime runtime;
    mosaic::runtime::LaunchPlan plan;
    const auto status = runtime.preflight(argv[1], plan);
    if (!status) {
        std::cerr << "mosaic-run: " << status.message << '\n';
        return 1;
    }

    std::cout << "Application: " << plan.application.displayName << '\n'
              << "Bundle ID:   " << plan.application.bundleIdentifier << '\n'
              << "Executable:  " << plan.application.executablePath << '\n'
              << "Architecture:" << ' ' << architectureName(plan.mainImage.architecture) << '\n'
              << "Segments:    " << plan.mainImage.segments.size() << '\n'
              << "Dependencies:\n";
    if (plan.dependencies.empty()) {
        std::cout << "  (none)\n";
    }
    for (const auto& dependency : plan.dependencies) {
        std::cout << "  [" << dispositionName(dependency.disposition) << "] "
                  << dependency.installName;
        if (!dependency.targetInstallName.empty() &&
            dependency.targetInstallName != dependency.installName) {
            std::cout << " -> " << dependency.targetInstallName;
        }
        std::cout << '\n';
    }
    std::cout << "Preflight:   " << (plan.isReady() ? "READY" : "BLOCKED") << '\n';
    return plan.isReady() ? 0 : 2;
}
