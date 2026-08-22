#include <iostream>
#include <string_view>

#include <unistd.h>

namespace {

int initializedValue = 0;
int processInitializerValue = 0;

struct ProgramVariables {
    const void* machHeader;
    int* argumentCount;
    const char*** argumentValues;
    const char*** environment;
    const char** programName;
};

void processInitializer(int argc, const char* const argv[],
                        const char* const envp[], const char* const apple[],
                        const ProgramVariables* variables) {
    processInitializerValue =
        argc == 2 && argv != nullptr &&
                std::string_view(argv[1]) == "initializer-argument" &&
                envp != nullptr && apple != nullptr && apple[0] != nullptr &&
                variables != nullptr && variables->machHeader != nullptr &&
                variables->argumentCount != nullptr &&
                *variables->argumentCount == argc
            ? 84
            : -2;
}

using Initializer = void (*)(int, const char* const[], const char* const[],
                             const char* const[], const ProgramVariables*);
__attribute__((used, section("__DATA,__mod_init_func")))
Initializer processInitializerPointer = processInitializer;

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

int main(int argc, char** argv) {
    if (initializedValue != 42 || processInitializerValue != 84 || argc != 2 ||
        std::string_view(argv[1]) != "initializer-argument") {
        std::cerr << "global constructor was not called\n";
        return 7;
    }
    std::cout << "global constructor ran inside Mosaic\n";
    return 0;
}
