#include <iostream>
#include <string>
#include <string_view>
#include <vector>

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
        case mosaic::runtime::DependencyDisposition::GuestImage:
            return "guest";
        case mosaic::runtime::DependencyDisposition::Unresolved:
            return "unresolved";
    }
    return "unresolved";
}

std::string_view fixupEncodingName(mosaic::loader::FixupEncoding encoding) {
    switch (encoding) {
        case mosaic::loader::FixupEncoding::None:
            return "none";
        case mosaic::loader::FixupEncoding::Chained:
            return "chained";
        case mosaic::loader::FixupEncoding::LegacyDyldInfo:
            return "legacy-dyld-info";
    }
    return "unknown";
}

void printUsage(std::ostream& stream) {
    stream << "Usage: mosaic-run [--prepare|--execute] <application.app> [arguments...]\n"
              "\n"
              "Validate a macOS application bundle and print Mosaic's launch preflight.\n"
              "With --prepare, resolve native symbols and apply Mach-O fixups.\n"
              "With --execute, invoke LC_MAIN from a protected guest mapping.\n";
}

}  // namespace

int main(int argc, char** argv) {
    const bool help = argc == 2 && std::string_view(argv[1]) == "--help";
    const bool prepare = argc == 3 && std::string_view(argv[1]) == "--prepare";
    const bool execute = argc >= 3 && std::string_view(argv[1]) == "--execute";
    if (help || (argc != 2 && !prepare && !execute)) {
        printUsage(help ? std::cout : std::cerr);
        return help ? 0 : 64;
    }

    mosaic::runtime::ApplicationRuntime runtime;
    mosaic::runtime::PreparedApplication prepared;
    mosaic::runtime::ExecutionResult execution;
    mosaic::runtime::LaunchPlan preflightPlan;
    const std::string_view bundlePath = prepare || execute ? argv[2] : argv[1];
    mosaic::core::Status status;
    if (execute) {
        std::vector<std::string> arguments;
        for (int index = 3; index < argc; ++index) {
            arguments.emplace_back(argv[index]);
        }
        status = runtime.executeMain(std::string(bundlePath), arguments, execution);
    } else if (prepare) {
        status = runtime.prepare(std::string(bundlePath), 0, prepared);
    } else {
        status = runtime.preflight(std::string(bundlePath), preflightPlan);
    }
    if (!status) {
        std::cerr << "mosaic-run: " << status.message << '\n';
        return 1;
    }
    const auto& plan = execute ? execution.plan : (prepare ? prepared.plan : preflightPlan);

    std::cout << "Application: " << plan.application.displayName << '\n'
              << "Bundle ID:   " << plan.application.bundleIdentifier << '\n'
              << "Executable:  " << plan.application.executablePath << '\n'
              << "Architecture:" << ' ' << architectureName(plan.mainImage.architecture) << '\n'
              << "Segments:    " << plan.mainImage.segments.size() << '\n'
              << "Guest images:" << ' ' << plan.guestImages.size() << '\n'
              << "Mapped size: " << plan.mappedImageSize << " bytes\n"
              << "Signature:   " << (plan.codeSignatureValid ? "valid" : "invalid")
              << (plan.adHocSignature ? " (ad-hoc)" : "") << '\n'
              << "CDHash:      " << plan.cdHash << '\n'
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
    if (prepare) {
        std::cout << "Fixup format:" << ' '
                  << fixupEncodingName(prepared.fixups.encoding) << '\n'
                  << "Fixups:     " << prepared.fixups.fixups.size() << " ("
                  << prepared.fixups.rebaseCount() << " rebases, "
                  << prepared.fixups.bindCount() << " binds)\n"
                  << "Preparation:" << ' '
                  << (prepared.isReadyForExecution() ? "READY" : "BLOCKED") << '\n';
    }
    if (execute) {
        std::cout << "Fixups:     " << execution.fixupCount << '\n'
                  << "Guest images:" << ' ' << execution.guestImageCount << '\n'
                  << "Initializers:" << ' ' << execution.initializerCount << '\n'
                  << "TLV images:  " << ' ' << execution.threadLocalImageCount << '\n'
                  << "Unwind images:" << ' ' << execution.unwindImageCount << '\n'
                  << "Selectors:   " << execution.selectorCount << '\n'
                  << "ObjC classes:" << ' ' << execution.objectiveCClassCount << '\n'
                  << "ObjC categories:" << ' ' << execution.objectiveCCategoryCount << '\n'
                  << "ObjC protocols:" << ' ' << execution.objectiveCProtocolCount << " ("
                  << execution.objectiveCProtocolMethodCount << " methods)\n"
                  << "ObjC methods:" << ' ' << execution.objectiveCMethodCount << '\n'
                  << "ObjC ivars:  " << execution.objectiveCIvarCount << '\n'
                  << "ObjC +load:  " << execution.objectiveCLoadMethodCount << '\n'
                  << "Image life:  "
                  << (execution.imageRetainedForProcessLifetime ? "process" : "temporary")
                  << '\n'
                  << "Execution:  EXITED (" << execution.exitCode << ")\n";
    }
    if (!plan.isReady() || (prepare && !prepared.isReadyForExecution())) {
        return 2;
    }
    return execute ? execution.exitCode : 0;
}
