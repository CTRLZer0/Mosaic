/*
 * Mosaic — installed command integration tests.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/process/CommandRuntime.h>
#include <mosaic/process/ExecutableLauncher.h>
#include <mosaic/process/ToolRegistry.h>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>

namespace fs = std::filesystem;
using namespace mosaic::process;

namespace {
void require(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "installed-command test failed: " << message << '\n';
        std::abort();
    }
}

class MockLauncher final : public ExecutableLauncher {
public:
    bool supportsExecutable(const fs::path& path) const override {
        return path.filename() == "codex";
    }

    CommandResult runExecutable(const CommandRuntime& callerRuntime,
                                const fs::path& path,
                                const std::vector<std::string>& arguments,
                                CommandEnvironment environment,
                                std::string_view standardInput) override {
        (void)callerRuntime;
        (void)environment;
        CommandResult result;
        result.stdoutText = path.filename().string() + ":" +
            std::to_string(arguments.size()) + ":" + std::string(standardInput);
        return result;
    }
};
}

int main() {
    const fs::path root = fs::temp_directory_path() / "mosaic-installed-command-test";
    std::error_code ec;
    fs::remove_all(root, ec);
    fs::create_directories(root / "home/admin/.local/bin", ec);
    require(!ec, "create sandbox bin");

    CommandEnvironment environment;
    environment.root = root;
    environment.cwd = root / "home/admin";
    environment.variables = {
        {"HOME", "/home/admin"},
        {"PATH", "/home/admin/.local/bin:/usr/bin:/bin"},
        {"PWD", "/home/admin"},
    };

    auto tools = std::make_shared<ToolRegistry>();
    require(tools->registerTool("curl", [](const auto&, auto&, auto) {
        CommandResult result;
        result.stdoutText = "export MOSAIC_INSTALL_PIPE=ok; mkdir -p $HOME/.local/bin";
        return result;
    }), "register fake curl");
    require(tools->registerTool("node", [](const auto& arguments, auto&, auto) {
        CommandResult result;
        result.stdoutText = "node:" + (arguments.size() > 1 ? arguments[1] : "missing");
        return result;
    }), "register fake node");

    auto launcher = std::make_shared<MockLauncher>();
    CommandRuntime runtime({}, tools, launcher);

    auto result = runtime.run("curl -fsSL https://example.invalid/install.sh | sh", environment);
    require(result.exitCode == 0, "piped shell installer succeeds");
    require(environment.variables["MOSAIC_INSTALL_PIPE"] == "ok", "piped script mutates shell environment");

    const fs::path nodeScript = root / "home/admin/.local/bin/example-node-cli";
    std::ofstream(nodeScript) << "#!/usr/bin/env node\nconsole.log('ignored by mock');\n";
    fs::permissions(nodeScript,
                    fs::perms::owner_read | fs::perms::owner_write | fs::perms::owner_exec,
                    fs::perm_options::replace, ec);
    require(!ec, "make installed node script executable");

    result = runtime.run("example-node-cli --help", environment);
    require(result.exitCode == 0 && result.stdoutText.find("node:/home/admin/.local/bin/example-node-cli") == 0,
            "PATH shebang dispatches into registered node runtime");

    const fs::path native = root / "home/admin/.local/bin/codex";
    std::ofstream(native, std::ios::binary) << "\xcf\xfa\xed\xfeMOSAIC-MOCK-MACHO";
    fs::permissions(native,
                    fs::perms::owner_read | fs::perms::owner_write | fs::perms::owner_exec,
                    fs::perm_options::replace, ec);
    require(!ec, "make native command executable");

    result = runtime.run("command -v codex", environment);
    require(result.exitCode == 0 && result.stdoutText == "/home/admin/.local/bin/codex\n",
            "command lookup sees installed native executable");
    result = runtime.runArgv({"codex", "--version"}, environment, "payload");
    require(result.exitCode == 0 && result.stdoutText == "codex:2:payload",
            "native PATH executable uses isolated launcher hook");

    fs::remove_all(root, ec);
    std::cout << "installed command tests passed\n";
    return 0;
}
