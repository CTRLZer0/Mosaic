#ifdef NDEBUG
#undef NDEBUG
#endif
#define MOSAIC_GENERIC_SYNCHRONOUS_TOOLS 1
#include "../../src/runtime/providers/generic-darwin/GenericDarwinCLIProvider.cpp"
#include <cassert>
#include <iostream>
int main(int argc, char** argv) {
    assert(argc == 2);
    const auto path = std::filesystem::canonical(argv[1]);
    struct sigaction before{}, after{};
    assert(sigaction(SIGFPE, nullptr, &before) == 0);
    for (int iteration = 0; iteration < 3; ++iteration) {
        {
            ToolImage image(path);
            assert(image.handle != nullptr);
            ToolMain entry = findEntry(image.handle, path);
            assert(entry != nullptr);
            assert(entry(0, nullptr) == 0); // a fresh process-lifetime counter
        }
        assert(sigaction(SIGFPE, nullptr, &after) == 0);
        assert(after.sa_handler == before.sa_handler);
    }
    std::cout << "Synchronous tool globals and signal-handler lifetime passed\n";
}
