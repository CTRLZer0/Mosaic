#include <mosaic/process/CommandBroker.h>
#include <filesystem>
#include <iostream>
#include <string>
#include <vector>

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

    request.cwd = nullptr;
    std::vector<const char*> saturatedEnvironment(4096, "A=B");
    request.envp = saturatedEnvironment.data();
    require(abi.run(abi.context, &request) == 126,
            "unterminated saturated environment must fail within the bounded ABI view");
    request.envp = nullptr;

    request.argc = 4097;
    require(abi.run(abi.context, &request) == 126,
            "oversized argc must be rejected before reading argv");
    request.argc = 1;

    char inputByte = 'x';
    request.stdin_bytes = &inputByte;
    request.stdin_length = 16u * 1024u * 1024u + 1u;
    require(abi.run(abi.context, &request) == 126,
            "oversized broker stdin must be rejected before constructing a view");
    request.stdin_bytes = nullptr;
    request.stdin_length = 1;
    require(abi.run(abi.context, &request) == 126,
            "non-empty stdin length requires a backing pointer");
    request.stdin_length = 0;

    std::string oversizedArgument(1024u * 1024u + 1u, 'x');
    const char* oversizedArgv[] = {oversizedArgument.c_str(), nullptr};
    request.argv = oversizedArgv;
    require(abi.run(abi.context, &request) == 126,
            "oversized argv entries must be rejected without unbounded allocation");
    request.argv = argv;

    fs::remove_all(root, ec);
    return 0;
}
