#ifdef NDEBUG
#undef NDEBUG
#endif
#include "../../src/runtime/providers/common/MosaicProviderStdio.h"
#include <cassert>
#include <mutex>
#include <sys/wait.h>
#include <iostream>

using namespace mosaic::runtime::provider;
struct Host {
    std::string output;
    std::mutex mutex;
    bool feed = false;
    bool reject = false;
    bool oversizedRead = false;
    bool oversizedSignals = false;
    std::atomic<bool> signalPending{false};
};
static void scenario(int mode) {
    signal(SIGPIPE, SIG_DFL);
    Host context;
    context.feed = mode == 1 || mode == 2;
    context.reject = mode == 3;
    context.signalPending.store(mode == 5);
    context.oversizedRead = mode == 7;
    context.oversizedSignals = mode == 8;
    MosaicRuntimeHostV1 host{};
    host.context = &context;
    host.read_stdin = [](void* p, void* bytes, size_t count) -> size_t {
        auto& host = *static_cast<Host*>(p);
        if (host.oversizedRead) return count + 1;
        if (!host.feed) return 0;
        memset(bytes, 'a', count); return count;
    };
    host.stdin_closed = [](void* p) { return static_cast<Host*>(p)->feed ? 0 : 1; };
    host.write_output = [](void* p, MosaicProviderStreamV1, const void* bytes, size_t count) {
        auto& h = *static_cast<Host*>(p);
        if (h.reject) return -1;
        std::lock_guard lock(h.mutex);
        h.output.append(static_cast<const char*>(bytes), count); return 0;
    };
    host.take_signals = [](void* p, MosaicProviderSignalV1* signals, size_t capacity) -> size_t {
        auto& host = *static_cast<Host*>(p);
        if (host.oversizedSignals) return capacity + 1;
        if (!host.signalPending.exchange(false)) return 0;
        signals[0] = MOSAIC_PROVIDER_TERMINATE_V1;
        return 1;
    };
    if (mode == 4 || mode == 6) {
        int empty[2]; assert(pipe(empty) == 0);
        int saved = dup(STDIN_FILENO); assert(saved >= 0);
        if (mode == 6) assert(write(empty[1], "old\nstale\n", 10) == 10);
        close(empty[1]); assert(dup2(empty[0], STDIN_FILENO) >= 0); close(empty[0]);
        if (mode == 4) assert(getchar() == EOF && feof(stdin));
        else { char line[8]; assert(fgets(line, sizeof(line), stdin) != nullptr); }
        assert(dup2(saved, STDIN_FILENO) >= 0); close(saved);
    }
    InvocationState state;
    StdioBridge bridge(&host, mode == 5);
    assert(bridge.start(&state));
    if (mode == 4) assert(!feof(stdin) && !ferror(stdin));
#ifdef __APPLE__
    if (mode == 6) assert(getchar() == EOF); // no read-ahead from the old pipe
#endif
    if (mode == 0) {
        std::string data(32768, 'z');
        assert(write(STDOUT_FILENO, data.data(), data.size()) == static_cast<ssize_t>(data.size()));
    } else if (mode == 1) {
        close(STDIN_FILENO); // early pipeline consumer exit
    } else if (mode == 3) {
        assert(write(STDOUT_FILENO, "x", 1) == 1);
        // The transport rejected output; further writes must report EPIPE.
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
#ifdef F_SETNOSIGPIPE
        bool closed = false;
        for (int attempt = 0; attempt < 100 && !closed; ++attempt) {
            closed = write(STDOUT_FILENO, "y", 1) == -1 && errno == EPIPE;
            if (!closed) std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        assert(closed);
#endif
    }
    // mode 2 leaves an unread, full input pipe. stop() must unblock its pump.
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    if (mode == 5) assert(state.pendingSignals.load() == (1u << SIGTERM));
    if (mode == 7 || mode == 8) assert(state.stopRequested.load());
    bridge.stop();
    bridge.stop(); // teardown is idempotent
    if (mode == 0) assert(context.output == std::string(32768, 'z'));
}

static void requestValidationContracts() {
    const char* argv[] = {"tool", "arg", nullptr};
    const char* envp[] = {"A=B", nullptr};
    MosaicRuntimeRequestV1 request{2, argv, "/", envp, 0};
    ValidatedRequest validated;
    assert(validateRequest(&request, validated));
    assert(validated.arguments.size() == 2 && validated.arguments[1] == "arg");
    assert(validated.environment.size() == 1 && validated.environment[0] == "A=B");

    std::vector<const char*> saturatedEnvironment(kMaximumProviderEnvironmentEntries, "A=B");
    request.envp = saturatedEnvironment.data();
    assert(!validateRequest(&request, validated));
    request.envp = envp;

    request.argc = kMaximumProviderArguments + 1;
    assert(!validateRequest(&request, validated));
    request.argc = 2;

    std::string oversized(kMaximumProviderEntryBytes + 1, 'x');
    const char* oversizedArgv[] = {oversized.c_str(), nullptr};
    request.argc = 1;
    request.argv = oversizedArgv;
    assert(!validateRequest(&request, validated));
}

int main() {
    requestValidationContracts();
    for (int mode = 0; mode < 9; ++mode) {
        const auto pid = fork();
        assert(pid >= 0);
        if (pid == 0) { alarm(5); scenario(mode); _exit(0); }
        int status = 0;
        assert(waitpid(pid, &status, 0) == pid);
        if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
            std::cerr << "stdio scenario " << mode << " failed: " << status << '\n';
            return 1;
        }
    }
    std::cout << "Provider stdio: early close, full input, output drain and transport failure passed\n";
}
