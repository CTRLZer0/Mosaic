#include <mosaic/process/CommandBroker.h>
#include <filesystem>
#include <iostream>

using namespace mosaic::process;
namespace fs = std::filesystem;

static void require(bool ok, const char* msg) { if (!ok) { std::cerr << msg << '\n'; std::abort(); } }

int main() {
    std::error_code ec;
    const fs::path root = fs::temp_directory_path() / "mosaic-command-broker-test";
    fs::remove_all(root, ec);
    fs::create_directories(root / "work", ec);
    require(!ec, "create test root");

    CommandEnvironment env;
    env.root = root;
    env.cwd = root;
    env.variables = {{"HOME", "/"}, {"PATH", "/usr/bin:/bin"}};
    CommandBroker broker(CommandRuntime{}, env);
    auto abi = broker.cABI();

    const char* argv[] = {"pwd", nullptr};
    const std::string hostCwd = (root / "work").string();
    MosaicBrokerRequest request{};
    request.argc = 1;
    request.argv = argv;
    request.cwd = hostCwd.c_str();
    const int status = abi.run(abi.context, &request);
    require(status == 0, "native cwd contained by root must not be double-prefixed");

    const char* guestCwd = "/work";
    request.cwd = guestCwd;
    require(abi.run(abi.context, &request) == 0, "guest cwd must remain supported");

    fs::remove_all(root, ec);
    return 0;
}
