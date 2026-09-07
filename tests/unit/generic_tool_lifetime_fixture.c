#include <signal.h>
static int invocations;
static void handler(int signal) { (void)signal; }
int main(int argc, char** argv) {
    (void)argc; (void)argv;
    signal(SIGFPE, handler);
    return invocations++;
}
