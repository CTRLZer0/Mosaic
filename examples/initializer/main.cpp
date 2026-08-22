#include <iostream>

#include <unistd.h>

namespace {

int initializedValue = 0;

class GlobalInitializer {
public:
    GlobalInitializer() { initializedValue = getpid() > 0 ? 42 : -1; }
    ~GlobalInitializer() {
        constexpr char message[] = "global destructor ran after guest main\n";
        static_cast<void>(write(STDOUT_FILENO, message, sizeof(message) - 1));
    }
};

GlobalInitializer initializer;

void legacyTerminator() {
    constexpr char message[] = "Mach-O terminator ran after guest main\n";
    static_cast<void>(write(STDOUT_FILENO, message, sizeof(message) - 1));
}

using Terminator = void (*)();
__attribute__((used, section("__DATA,__mod_term_func")))
Terminator legacyTerminatorPointer = legacyTerminator;

}  // namespace

int main() {
    if (initializedValue != 42) {
        std::cerr << "global constructor was not called\n";
        return 7;
    }
    std::cout << "global constructor ran inside Mosaic\n";
    return 0;
}
