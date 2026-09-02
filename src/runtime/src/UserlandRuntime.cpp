/*
 * Mosaic — persistent userland runtime host implementation.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Shared runtime/tool installation plus per-session cwd/environment state.
 * Changelog:
 * - 2026-08-29: attach session command broker to child-capable runtime invocations.
 * - 2026-08-29: bind generation-aware native executable launcher to sessions.
 * - 2026-08-29: persist desktop-style HOME/PATH/XDG environment profiles.
 * - 2026-08-29: invalidate sessions/processes atomically at runner-generation teardown.
 * - 2026-08-29: initial userland host/session implementation.
 */
#include <mosaic/runtime/UserlandRuntime.h>
#include <mosaic/runtime/UserlandEnvironment.h>
#include <mosaic/process/CommandBroker.h>

#include <algorithm>
#include <atomic>
#include <utility>

namespace mosaic::runtime {

namespace {
std::string runtimeCommandName(std::string_view command) {
    const size_t slash = command.find_last_of('/');
    if (slash != std::string_view::npos) command.remove_prefix(slash + 1);
    return std::string(command);
}

process::CommandResult inactiveGenerationResult() {
    process::CommandResult result;
    result.exitCode = 125;
    result.stderrText = "mosaic: userland runner generation is no longer active\n";
    return result;
}

struct RuntimeProcessControl {
    std::mutex mutex;
    process::RuntimeProcess* process = nullptr;
};
}  // namespace

class UserlandRuntimeLifetime {
public:
    bool active() const noexcept { return active_.load(std::memory_order_acquire); }

    void registerProcess(const std::shared_ptr<RuntimeProcessControl>& control) {
        if (control == nullptr) return;
        std::lock_guard<std::mutex> lock(mutex_);
        if (!active()) return;
        processes_.push_back(control);
        if (processes_.size() > 64) {
            std::erase_if(processes_, [](const auto& entry) { return entry.expired(); });
        }
    }

    void invalidate() {
        if (!active_.exchange(false, std::memory_order_acq_rel)) return;
        std::vector<std::shared_ptr<RuntimeProcessControl>> live;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            live.reserve(processes_.size());
            for (const auto& weak : processes_) {
                if (auto control = weak.lock()) live.push_back(std::move(control));
            }
            processes_.clear();
        }
        for (const auto& control : live) {
            std::lock_guard<std::mutex> processLock(control->mutex);
            if (control->process != nullptr) control->process->requestStop();
        }
    }

private:
    std::atomic<bool> active_{true};
    std::mutex mutex_;
    std::vector<std::weak_ptr<RuntimeProcessControl>> processes_;
};

namespace {
class GenerationBoundRuntimeProcess final : public process::RuntimeProcess {
public:
    GenerationBoundRuntimeProcess(std::unique_ptr<process::RuntimeProcess> process,
                                  std::shared_ptr<UserlandRuntimeLifetime> lifetime)
        : process_(std::move(process)), lifetime_(std::move(lifetime)),
          control_(std::make_shared<RuntimeProcessControl>()) {
        control_->process = process_.get();
        lifetime_->registerProcess(control_);
    }

    ~GenerationBoundRuntimeProcess() override {
        std::lock_guard<std::mutex> lock(control_->mutex);
        control_->process = nullptr;
    }

    core::Status start(const std::shared_ptr<process::ProcessTransport>& transport) override {
        if (!lifetime_->active()) {
            return core::Status::error(core::StatusCode::IntegrityFailure,
                                       "userland runner generation expired before process start");
        }
        return process_->start(transport);
    }

    void requestStop() override {
        std::lock_guard<std::mutex> lock(control_->mutex);
        if (control_->process != nullptr) control_->process->requestStop();
    }

private:
    std::unique_ptr<process::RuntimeProcess> process_;
    std::shared_ptr<UserlandRuntimeLifetime> lifetime_;
    std::shared_ptr<RuntimeProcessControl> control_;
};
}  // namespace

UserlandSession::UserlandSession(process::CommandLimits limits,
                                 std::shared_ptr<process::ToolRegistry> registry,
                                 std::shared_ptr<process::ExecutableLauncher> executableLauncher,
                                 RuntimeAdapterMap runtimeAdapters,
                                 std::shared_ptr<UserlandRuntimeLifetime> lifetime,
                                 UserlandSessionConfig config,
                                 std::shared_ptr<UserlandEnvironmentProfile> persistentProfile)
    : runtime_(limits, std::move(registry), std::move(executableLauncher)),
      runtimeAdapters_(std::move(runtimeAdapters)),
      lifetime_(std::move(lifetime)),
      persistentProfile_(std::move(persistentProfile)) {
    environment_.root = std::move(config.root);
    environment_.cwd = config.cwd.empty() ? environment_.root : std::move(config.cwd);
    environment_.variables = std::move(config.environment);
}

void UserlandSession::persistEnvironment() {
    if (persistentProfile_ != nullptr) (void)persistentProfile_->save(environment_);
}

process::CommandResult UserlandSession::run(std::string_view commandLine) {
    if (!active()) return inactiveGenerationResult();
    auto result = runtime_.run(commandLine, environment_);
    persistEnvironment();
    return result;
}

process::CommandResult UserlandSession::runArgv(const std::vector<std::string>& arguments,
                                                std::string_view standardInput) {
    if (!active()) return inactiveGenerationResult();
    auto result = runtime_.runArgv(arguments, environment_, standardInput);
    persistEnvironment();
    return result;
}

std::unique_ptr<process::RuntimeProcess> UserlandSession::createProcess(
    std::vector<std::string> arguments, bool terminal, process::TerminalSize terminalSize) {
    if (!active() || arguments.empty()) return {};
    if (terminal && (terminalSize.columns == 0 || terminalSize.rows == 0)) return {};
    const std::string commandName = runtimeCommandName(arguments.front());
    const auto iterator = runtimeAdapters_.find(commandName);
    if (iterator == runtimeAdapters_.end() || iterator->second == nullptr) return {};

    // Providers run inside the virtual userland and must not receive the host
    // spelling of an absolute command path as argv[0]. Keep aliases intact,
    // but normalize `/usr/bin/node` to the command name used for dispatch.
    arguments.front() = commandName;

    process::RuntimeProcessSpec spec;
    spec.arguments = std::move(arguments);
    spec.environment = environment_;
    const auto descriptor = iterator->second->descriptor();
    if (process::runtimeHasCapability(descriptor.capabilities,
                                      process::RuntimeCapability::ChildTools)) {
        spec.commandBroker = std::make_shared<process::CommandBroker>(runtime_, environment_);
    }
    spec.terminal = terminal;
    spec.terminalSize = terminalSize;
    auto child = iterator->second->createProcess(std::move(spec));
    if (child == nullptr) return {};
    return std::make_unique<GenerationBoundRuntimeProcess>(std::move(child), lifetime_);
}

bool UserlandSession::supports(std::string_view command) const {
    if (!active()) return false;
    auto environment = environment_;
    return runtime_.supports(command, environment);
}

std::vector<std::string> UserlandSession::supportedCommands() const {
    return active() ? runtime_.supportedCommands() : std::vector<std::string>{};
}

bool UserlandSession::active() const {
    return lifetime_ != nullptr && lifetime_->active();
}

UserlandRuntimeHost::UserlandRuntimeHost(process::CommandLimits limits)
    : UserlandRuntimeHost(UserlandRuntimeIdentity{}, limits) {}

UserlandRuntimeHost::UserlandRuntimeHost(UserlandRuntimeIdentity identity,
                                         process::CommandLimits limits)
    : identity_(std::move(identity)), limits_(limits),
      registry_(std::make_shared<process::ToolRegistry>()),
      lifetime_(std::make_shared<UserlandRuntimeLifetime>()) {
    if (!identity_.valid()) lifetime_->invalidate();
}

UserlandRuntimeHost::~UserlandRuntimeHost() { invalidate(); }

bool UserlandRuntimeHost::installRuntime(const std::shared_ptr<process::RuntimeAdapter>& adapter) {
    if (!active() || adapter == nullptr) return false;
    const process::RuntimeDescriptor descriptor = adapter->descriptor();
    std::lock_guard<std::mutex> lock(runtimeMutex_);
    if (!active() || !process::registerRuntimeAdapter(*registry_, adapter)) return false;
    std::vector<std::string> names;
    names.reserve(1 + descriptor.aliases.size());
    names.push_back(descriptor.command);
    names.insert(names.end(), descriptor.aliases.begin(), descriptor.aliases.end());
    std::sort(names.begin(), names.end());
    names.erase(std::unique(names.begin(), names.end()), names.end());
    for (const auto& name : names) runtimeAdapters_[name] = adapter;
    return true;
}

bool UserlandRuntimeHost::installTool(std::string name,
                                      process::ToolRegistry::Handler handler,
                                      std::string description) {
    if (!active()) return false;
    return registry_->registerTool(std::move(name), std::move(handler), std::move(description));
}

void UserlandRuntimeHost::setExecutableLauncher(
    std::shared_ptr<process::ExecutableLauncher> launcher) {
    std::lock_guard<std::mutex> lock(runtimeMutex_);
    executableLauncher_ = std::move(launcher);
}

std::unique_ptr<UserlandSession> UserlandRuntimeHost::createSessionWithProfile(
    UserlandSessionConfig config,
    std::shared_ptr<UserlandEnvironmentProfile> profile) const {
    if (!active()) return {};
    RuntimeAdapterMap runtimeSnapshot;
    std::shared_ptr<process::ExecutableLauncher> launcherSnapshot;
    {
        std::lock_guard<std::mutex> lock(runtimeMutex_);
        if (!active()) return {};
        runtimeSnapshot = runtimeAdapters_;
        launcherSnapshot = executableLauncher_;
    }
    return std::unique_ptr<UserlandSession>(new UserlandSession(
        limits_, registry_, std::move(launcherSnapshot), std::move(runtimeSnapshot),
        lifetime_, std::move(config), std::move(profile)));
}

std::unique_ptr<UserlandSession> UserlandRuntimeHost::createSession(UserlandSessionConfig config) const {
    return createSessionWithProfile(std::move(config), {});
}

std::unique_ptr<UserlandSession> UserlandRuntimeHost::createPersistentSession(
    std::filesystem::path root, std::string userName) const {
    if (!active() || root.empty()) return {};
    auto profile = std::make_shared<UserlandEnvironmentProfile>(std::move(root), std::move(userName));
    if (!profile->prepare()) return {};
    process::CommandEnvironment environment;
    if (!profile->load(environment)) return {};
    UserlandSessionConfig config;
    config.root = environment.root;
    config.cwd = environment.cwd;
    config.environment = std::move(environment.variables);
    return createSessionWithProfile(std::move(config), std::move(profile));
}

void UserlandRuntimeHost::invalidate() {
    if (lifetime_ != nullptr) lifetime_->invalidate();
}

bool UserlandRuntimeHost::active() const {
    return lifetime_ != nullptr && lifetime_->active();
}

}  // namespace mosaic::runtime
