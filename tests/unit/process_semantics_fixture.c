#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

extern char **environ;

int main(int argc, char **argv) {
#if defined(MOSAIC_PROCESS_FIXTURE_BROKER)
    if (argc == 1234) {
        pid_t pid = 0;
        char *child_argv[] = {"true", NULL};
        if (posix_spawnp(&pid, "true", NULL, NULL, child_argv, environ) == 0) {
            (void)waitpid(pid, NULL, 0);
        }
        FILE *pipe = popen("true", "r");
        if (pipe != NULL) (void)pclose(pipe);
        return system("true");
    }
#elif defined(MOSAIC_PROCESS_FIXTURE_FORK_EXEC)
    if (argc == 1234) {
        pid_t pid = fork();
        if (pid == 0) {
            char *child_argv[] = {"true", NULL};
            execve("/usr/bin/true", child_argv, environ);
            _exit(127);
        }
        if (pid > 0) (void)waitpid(pid, NULL, 0);
    }
#elif defined(MOSAIC_PROCESS_FIXTURE_CLONE)
    if (argc == 1234) {
        pid_t pid = fork();
        if (pid == 0) _exit(0);
        return pid < 0 ? 1 : 0;
    }
#endif
    (void)argv;
    return 0;
}
