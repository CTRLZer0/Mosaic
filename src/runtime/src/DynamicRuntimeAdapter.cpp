/*
 * Mosaic — dynamic runtime provider adapter implementation.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: dlopen-backed provider bridge with bounded transport and cooperative stop.
 * Changelog:
 * - 2026-08-30: keep libc exit inside a provider invocation from killing the host.
 * - 2026-08-29: drain synchronous provider output while running and preserve bounded stdin.
 * - 2026-08-29: attach caller-runtime brokers to synchronous provider invocations.
 * - 2026-08-29: classify compiler/toolchain packages as custom runtime adapters.
 * - 2026-08-29: inject host root/cwd as non-persistent runtime capabilities.
 * - 2026-08-29: expose session-scoped external command broker to providers.
 * - 2026-08-29: publish live invocation context and use component-wise root validation.
 */
#include <mosaic/runtime/DynamicRuntimeAdapter.h>
#include <mosaic/runtime/RuntimeProviderABI.h>
#include <mosaic/process/CommandBroker.h>
#include <mosaic/platform/DynamicLoader.h>

#if defined(__APPLE__)
extern "C" int mosaic_embedded_exit_run(int (*fn)(void* context), void* context)
    __attribute__((weak_import));
#endif

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstring>
#include <fstream>
#include <sstream>
#include <thread>
#include <utility>

namespace mosaic::runtime {
namespace {

using mosaic::core::Status;
using mosaic::core::StatusCode;
using mosaic::process::CommandEnvironment;
using mosaic::process::CommandResult;
using mosaic::process::ProcessIOStatus;
using mosaic::process::ProcessSignal;
using mosaic::process::ProcessStream;
using mosaic::process::ProcessTransport;
using mosaic::process::ProcessTransportLimits;
using mosaic::process::RuntimeDescriptor;
using mosaic::process::RuntimeKind;
using mosaic::process::RuntimeProcess;
using mosaic::process::RuntimeProcessSpec;

RuntimeKind runtimeKind(RuntimePackageKind kind) {
    switch (kind) {
        case RuntimePackageKind::NodeJS: return RuntimeKind::NodeJS;
        case RuntimePackageKind::Python: return RuntimeKind::Python;
        case RuntimePackageKind::Bun: return RuntimeKind::Bun;
        case RuntimePackageKind::Curl:
        case RuntimePackageKind::Clang:
        case RuntimePackageKind::Rustup:
        case RuntimePackageKind::GenericTool:
        case RuntimePackageKind::Custom:
            return RuntimeKind::Custom;
    }
    return RuntimeKind::Custom;
}

bool pathWithin(const std::filesystem::path& root, const std::filesystem::path& child) {
    auto left = root.begin();
    auto right = child.begin();
    for (; left != root.end(); ++left, ++right) {
        if (right == child.end() || *left != *right) return false;
    }
    return true;
}

std::vector<std::string> makeEnvironment(const CommandEnvironment& environment) {
    std::vector<std::string> result;
    result.reserve(environment.variables.size() + 2);
    for (const auto& [key, value] : environment.variables) {
        if (key == "MOSAIC_CLI_ROOT" || key == "MOSAIC_CLI_CWD") continue;
        result.push_back(key + "=" + value);
    }
    result.push_back("MOSAIC_CLI_ROOT=" + environment.root.string());
    result.push_back("MOSAIC_CLI_CWD=" + environment.cwd.string());
    return result;
}

MosaicProviderSignalV1 toProviderSignal(ProcessSignal signal) {
    switch (signal) {
        case ProcessSignal::Interrupt: return MOSAIC_PROVIDER_INTERRUPT_V1;
        case ProcessSignal::Terminate: return MOSAIC_PROVIDER_TERMINATE_V1;
        case ProcessSignal::Quit: return MOSAIC_PROVIDER_QUIT_V1;
        case ProcessSignal::Hangup: return MOSAIC_PROVIDER_HANGUP_V1;
    }
    return MOSAIC_PROVIDER_TERMINATE_V1;
}

struct HostContext {
    std::shared_ptr<ProcessTransport> transport;
    std::atomic<void*>* invocationContext = nullptr;
    MosaicCommandBrokerV1 brokerABI{};
    bool hasBroker = false;
};

size_t hostReadStdin(void* opaque, void* buffer, size_t capacity) {
    auto* context = static_cast<HostContext*>(opaque);
    if (context == nullptr || buffer == nullptr || capacity == 0) return 0;
    const std::string data = context->transport->takeStdin(capacity);
    if (!data.empty()) std::memcpy(buffer, data.data(), data.size());
    return data.size();
}

int hostStdinClosed(void* opaque) {
    auto* context = static_cast<HostContext*>(opaque);
    return context != nullptr && context->transport->stdinClosed() ? 1 : 0;
}

int hostWriteOutput(void* opaque, MosaicProviderStreamV1 stream,
                    const void* bytes, size_t length) {
    auto* context = static_cast<HostContext*>(opaque);
    if (context == nullptr || (length != 0 && bytes == nullptr)) return -1;
    const ProcessStream converted = stream == MOSAIC_PROVIDER_STDERR_V1
        ? ProcessStream::Stderr : ProcessStream::Stdout;
    const auto status = context->transport->writeOutput(converted, std::string_view(
        static_cast<const char*>(bytes), length));
    return status == ProcessIOStatus::Accepted ? 0 :
           status == ProcessIOStatus::WouldBlock ? 1 : -1;
}

size_t hostTakeSignals(void* opaque, MosaicProviderSignalV1* signals, size_t capacity) {
    auto* context = static_cast<HostContext*>(opaque);
    if (context == nullptr || signals == nullptr || capacity == 0) return 0;
    const auto drained = context->transport->takeSignals(capacity);
    for (size_t index = 0; index < drained.size(); ++index) signals[index] = toProviderSignal(drained[index]);
    return drained.size();
}

int hostTerminalSize(void* opaque, uint16_t* columns, uint16_t* rows,
                     uint16_t* pixelWidth, uint16_t* pixelHeight, uint64_t* generation) {
    auto* context = static_cast<HostContext*>(opaque);
    if (context == nullptr || columns == nullptr || rows == nullptr || generation == nullptr) return -1;
    const auto size = context->transport->terminalSize();
    *columns = size.columns;
    *rows = size.rows;
    if (pixelWidth != nullptr) *pixelWidth = size.pixelWidth;
    if (pixelHeight != nullptr) *pixelHeight = size.pixelHeight;
    *generation = context->transport->resizeGeneration();
    return 0;
}

void hostSetInvocationContext(void* opaque, void* invocationContext) {
    auto* context = static_cast<HostContext*>(opaque);
    if (context != nullptr && context->invocationContext != nullptr) {
        context->invocationContext->store(invocationContext, std::memory_order_release);
    }
}

MosaicRuntimeHostV1 makeHost(HostContext& context) {
    return MosaicRuntimeHostV1{
        MOSAIC_RUNTIME_PROVIDER_ABI_V1, &context, hostReadStdin, hostStdinClosed,
        hostWriteOutput, hostTakeSignals, hostTerminalSize, hostSetInvocationContext,
        context.hasBroker ? &context.brokerABI : nullptr,
    };
}

class ProviderProcess final : public RuntimeProcess {
public:
    ProviderProcess(std::shared_ptr<DynamicRuntimeAdapter::ProviderLibrary> provider,
                    RuntimeProcessSpec spec)
        : provider_(std::move(provider)), spec_(std::move(spec)) {}
    ~ProviderProcess() override {
        requestStop();
        if (worker_.joinable()) worker_.join();
    }
    Status start(const std::shared_ptr<ProcessTransport>& transport) override;
    void requestStop() override;
private:
    std::shared_ptr<DynamicRuntimeAdapter::ProviderLibrary> provider_;
    RuntimeProcessSpec spec_;
    std::shared_ptr<ProcessTransport> transport_;
    std::thread worker_;
    std::atomic<void*> invocationContext_{nullptr};
    std::atomic<bool> started_{false};
};

}  // namespace

struct DynamicRuntimeAdapter::ProviderLibrary {
    void* handle = nullptr;
    const MosaicRuntimeProviderV1* provider = nullptr;
    ~ProviderLibrary() { if (handle != nullptr) platform::closeLibrary(handle); }
};

namespace {

Status ProviderProcess::start(const std::shared_ptr<ProcessTransport>& transport) {
    if (transport == nullptr) return Status::error(StatusCode::InvalidFormat, "missing process transport");
    bool expected = false;
    if (!started_.compare_exchange_strong(expected, true)) {
        return Status::error(StatusCode::InvalidFormat, "runtime process already started");
    }
    transport_ = transport;
    if (spec_.terminal) {
        const auto resizeStatus = transport_->resize(spec_.terminalSize);
        if (resizeStatus != ProcessIOStatus::Accepted) {
            return Status::error(StatusCode::InvalidFormat, "invalid terminal dimensions");
        }
    }

    worker_ = std::thread([this] {
        std::vector<std::string> argvStorage = spec_.arguments;
        std::vector<const char*> argv;
        argv.reserve(argvStorage.size());
        for (const auto& value : argvStorage) argv.push_back(value.c_str());

        auto envStorage = makeEnvironment(spec_.environment);
        std::vector<const char*> envp;
        envp.reserve(envStorage.size() + 1);
        for (const auto& value : envStorage) envp.push_back(value.c_str());
        envp.push_back(nullptr);

        const std::string cwd = spec_.environment.cwd.string();
        MosaicRuntimeRequestV1 request{
            static_cast<int>(argv.size()), argv.data(), cwd.c_str(), envp.data(), spec_.terminal ? 1 : 0
        };
        HostContext hostContext{transport_, &invocationContext_, {}, false};
        if (spec_.commandBroker != nullptr) {
            hostContext.brokerABI = spec_.commandBroker->cABI();
            hostContext.hasBroker = true;
        }
        const auto host = makeHost(hostContext);
        struct ProviderCall {
            const MosaicRuntimeProviderV1* provider;
            const MosaicRuntimeRequestV1* request;
            const MosaicRuntimeHostV1* host;
        } call{provider_->provider, &request, &host};
        const int exitCode =
#if defined(__APPLE__)
            mosaic_embedded_exit_run != nullptr
            ? mosaic_embedded_exit_run([](void* context) -> int {
                  auto* invocation = static_cast<ProviderCall*>(context);
                  return invocation->provider->run(invocation->request, invocation->host);
              }, &call)
            :
#endif
            provider_->provider->run(&request, &host);
        invocationContext_.store(nullptr, std::memory_order_release);
        transport_->complete(exitCode);
    });
    return Status::ok();
}

void ProviderProcess::requestStop() {
    if (provider_ == nullptr || provider_->provider == nullptr || provider_->provider->request_stop == nullptr) return;
    void* invocation = invocationContext_.load(std::memory_order_acquire);
    if (invocation != nullptr) provider_->provider->request_stop(invocation);
}

}  // namespace

DynamicRuntimeAdapter::DynamicRuntimeAdapter(RuntimePackageManifest manifest,
                                             std::shared_ptr<ProviderLibrary> provider)
    : manifest_(std::move(manifest)), provider_(std::move(provider)) {}

DynamicRuntimeAdapter::~DynamicRuntimeAdapter() = default;

core::Status DynamicRuntimeAdapter::load(const RuntimePackageManifest& manifest,
                                         const RuntimePackageArtifact& artifact,
                                         const std::filesystem::path& packageRoot,
                                         std::shared_ptr<DynamicRuntimeAdapter>& out) {
    const auto validation = validateRuntimePackageManifest(manifest);
    if (!validation) return validation;
    std::error_code ec;
    const auto root = std::filesystem::weakly_canonical(packageRoot, ec);
    if (ec || root.empty()) return core::Status::error(core::StatusCode::NotFound, "runtime package root missing");
    const auto libraryPath = std::filesystem::weakly_canonical(root / artifact.entryLibrary, ec);
    if (ec || libraryPath.empty() || !pathWithin(root, libraryPath)) {
        return core::Status::error(core::StatusCode::IntegrityFailure, "provider entry escapes package root");
    }
    const std::string libraryPathString = libraryPath.string();
    void* handle = platform::openLibrary(libraryPathString.c_str());
    RuntimePackageManifest effectiveManifest = manifest;
    bool usedEmbeddedFallback = false;
    std::filesystem::path embeddedRoot;
    // iOS AMFI does not permit loading a newly downloaded native dylib from
    // Application Support, even when its CMS is signed with the app's team
    // certificate. The mobile host embeds the trusted baseline providers in
    // its signed bundle. If an ACTIVE package advances beyond that baseline,
    // the signed embedded manifest is authoritative for the executable runtime
    // actually being loaded; otherwise a metadata update could disable every
    // command in the older, still-valid provider via a version mismatch.
    if (handle == nullptr) {
        const char* bundleRoot = std::getenv("MOSAIC_RUNTIME_PROVIDER_BUNDLE_ROOT");
        if (bundleRoot != nullptr && bundleRoot[0] != '\0') {
            std::error_code bundleEc;
            embeddedRoot = std::filesystem::weakly_canonical(
                std::filesystem::path(bundleRoot) / manifest.packageID, bundleEc);
            const auto embeddedPath = std::filesystem::weakly_canonical(
                embeddedRoot / artifact.entryLibrary, bundleEc);
            if (!bundleEc && !embeddedPath.empty() &&
                std::filesystem::exists(embeddedPath, bundleEc) && !bundleEc) {
                const std::string embeddedPathString = embeddedPath.string();
                handle = platform::openLibrary(embeddedPathString.c_str());
                usedEmbeddedFallback = handle != nullptr;
            }
        }
    }
    if (handle == nullptr) {
        const char* reason = platform::lastLoaderError();
        return core::Status::error(core::StatusCode::NotFound, reason != nullptr ? reason : "dlopen failed");
    }
    auto query = reinterpret_cast<MosaicRuntimeProviderQueryV1>(
        platform::lookupSymbol(handle, artifact.providerSymbol.c_str()));
    if (query == nullptr) {
        platform::closeLibrary(handle);
        return core::Status::error(core::StatusCode::InvalidFormat, "runtime provider query symbol missing");
    }
    const MosaicRuntimeProviderV1* provider = query();
    if (provider == nullptr || provider->abi_version != MOSAIC_RUNTIME_PROVIDER_ABI_V1 ||
        provider->provider_id == nullptr || provider->runtime_version == nullptr || provider->run == nullptr) {
        platform::closeLibrary(handle);
        return core::Status::error(core::StatusCode::Unsupported, "runtime provider ABI mismatch");
    }
    if (usedEmbeddedFallback) {
        const auto embeddedManifestPath = embeddedRoot / "manifest.txt";
        std::ifstream manifestStream(embeddedManifestPath, std::ios::binary);
        std::ostringstream manifestBuffer;
        if (!manifestStream || !(manifestBuffer << manifestStream.rdbuf())) {
            platform::closeLibrary(handle);
            return core::Status::error(core::StatusCode::IntegrityFailure,
                                       "embedded runtime manifest missing");
        }
        RuntimePackageManifest embeddedManifest;
        const auto embeddedStatus = parseRuntimePackageManifest(manifestBuffer.str(), embeddedManifest);
        if (!embeddedStatus || embeddedManifest.packageID != manifest.packageID) {
            platform::closeLibrary(handle);
            return core::Status::error(core::StatusCode::IntegrityFailure,
                                       "embedded runtime manifest identity mismatch");
        }
        effectiveManifest = std::move(embeddedManifest);
    }
    if (effectiveManifest.packageID != provider->provider_id ||
        effectiveManifest.version != provider->runtime_version) {
        platform::closeLibrary(handle);
        return core::Status::error(core::StatusCode::IntegrityFailure,
                                   "runtime provider identity/version mismatch");
    }
    auto library = std::make_shared<ProviderLibrary>();
    library->handle = handle;
    library->provider = provider;
    out = std::shared_ptr<DynamicRuntimeAdapter>(
        new DynamicRuntimeAdapter(std::move(effectiveManifest), std::move(library)));
    return core::Status::ok();
}

RuntimeDescriptor DynamicRuntimeAdapter::descriptor() const {
    RuntimeDescriptor descriptor;
    descriptor.kind = runtimeKind(manifest_.kind);
    descriptor.command = manifest_.commands.front();
    descriptor.aliases.assign(manifest_.commands.begin() + 1, manifest_.commands.end());
    descriptor.displayName = manifest_.packageID;
    descriptor.version = manifest_.version;
    descriptor.capabilities = provider_->provider->capabilities;
    return descriptor;
}

CommandResult DynamicRuntimeAdapter::invoke(const std::vector<std::string>& arguments,
                                            CommandEnvironment& environment,
                                            std::string_view standardInput) {
    return invokeInternal(nullptr, arguments, environment, standardInput);
}

CommandResult DynamicRuntimeAdapter::invokeWithRuntime(
    const process::CommandRuntime* callerRuntime,
    const std::vector<std::string>& arguments,
    CommandEnvironment& environment,
    std::string_view standardInput) {
    return invokeInternal(callerRuntime, arguments, environment, standardInput);
}

CommandResult DynamicRuntimeAdapter::invokeInternal(
    const process::CommandRuntime* callerRuntime,
    const std::vector<std::string>& arguments,
    CommandEnvironment& environment,
    std::string_view standardInput) {
    CommandResult result;
    RuntimeProcessSpec spec;
    spec.arguments = arguments;
    spec.environment = environment;

    // Synchronous ToolRegistry invocations previously lost the broker that was
    // already attached to long-lived UserlandSession processes. Build the same
    // session-scoped broker from the exact caller runtime so POSIX sh, Node
    // child_process, Python subprocess and compiler drivers can execute child
    // tools through Mosaic rather than host fork/exec.
    const RuntimeDescriptor runtimeDescriptor = descriptor();
    if (callerRuntime != nullptr &&
        process::runtimeHasCapability(runtimeDescriptor.capabilities,
                                      process::RuntimeCapability::ChildTools)) {
        spec.commandBroker = std::make_shared<process::CommandBroker>(
            *callerRuntime, environment);
    }

    auto process = createProcess(std::move(spec));
    if (process == nullptr) {
        result.exitCode = 126;
        result.stderrText = "runtime provider could not create process\n";
        return result;
    }

    ProcessTransportLimits transportLimits;
    transportLimits.maxStdinBytes = std::max(transportLimits.maxStdinBytes, standardInput.size());
    auto transport = std::make_shared<ProcessTransport>(transportLimits);
    if (!standardInput.empty() &&
        transport->writeStdin(standardInput) != ProcessIOStatus::Accepted) {
        result.exitCode = 75;
        result.stderrText = "runtime provider stdin exceeds transport capacity\n";
        return result;
    }
    transport->closeStdin();
    const auto status = process->start(transport);
    if (!status) {
        result.exitCode = 126;
        result.stderrText = status.message + "\n";
        return result;
    }

    auto drainOutput = [&] {
        for (const auto& chunk : transport->takeOutput(static_cast<size_t>(-1))) {
            if (chunk.stream == ProcessStream::Stderr) result.stderrText += chunk.data;
            else result.stdoutText += chunk.data;
        }
    };

    // Providers must observe real backpressure: if we wait for completion before
    // reading, a producer that fills ProcessTransport's bounded output queue can
    // never reach complete(). Drain continuously and perform one final pass after
    // the terminal state to preserve every queued byte.
    while (!transport->completed()) {
        drainOutput();
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    drainOutput();
    result.exitCode = transport->exitCode().value_or(126);
    return result;
}

std::unique_ptr<RuntimeProcess> DynamicRuntimeAdapter::createProcess(RuntimeProcessSpec spec) {
    if (provider_ == nullptr || provider_->provider == nullptr) return {};
    return std::make_unique<ProviderProcess>(provider_, std::move(spec));
}

}  // namespace mosaic::runtime
