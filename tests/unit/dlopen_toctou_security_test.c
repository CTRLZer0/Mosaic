#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static char g_guest_root[PATH_MAX];
static char g_target[PATH_MAX], g_backup[PATH_MAX], g_evil[PATH_MAX];
static int g_hooked;

const char* mosaicSandboxConfigValue(const char* key) {
    if (strcmp(key, "MOSAIC_GUEST_BUNDLE_PATH") == 0) return g_guest_root;
    if (strcmp(key, "MOSAIC_SANDBOX_MODE") == 0) return "strict";
    if (strcmp(key, "MOSAIC_SANDBOX_ENABLED") == 0) return "1";
    return getenv(key);
}
int mosaicSandboxEnvironmentFrozen(void) { return 1; }
int mosaicSandboxFreezeEnvironment(void) { return 1; }
int mosaicRuntimeCopyGuestExecutablePath(char* buffer, size_t bufferSize) { (void)buffer; (void)bufferSize; return 0; }
int mosaicSandboxPermissionGate(const char* operation, const char* resource) {
    (void)operation; (void)resource; return 0;
}

void mosaicDlopenCompatTestAfterAuthorization(const char* path) {
    if (g_hooked || path == NULL) return;
    char targetCanonical[PATH_MAX], authorizedCanonical[PATH_MAX];
    if (realpath(g_target, targetCanonical) == NULL) return;
    if (realpath(path, authorizedCanonical) == NULL) return;
    if (strcmp(authorizedCanonical, targetCanonical) != 0) return;
    g_hooked = 1;
    if (rename(g_target, g_backup) != 0) perror("rename safe");
    if (rename(g_evil, g_target) != 0) perror("rename evil");
}

static int copy_file(const char* source, const char* destination) {
    int in = open(source, O_RDONLY);
    if (in < 0) return 0;
    int out = open(destination, O_CREAT | O_EXCL | O_WRONLY, 0700);
    if (out < 0) { close(in); return 0; }
    char buffer[16384];
    int ok = 1;
    for (;;) {
        ssize_t n = read(in, buffer, sizeof(buffer));
        if (n == 0) break;
        if (n < 0) { ok = 0; break; }
        ssize_t offset = 0;
        while (offset < n) {
            ssize_t written = write(out, buffer + offset, (size_t)(n - offset));
            if (written <= 0) { ok = 0; break; }
            offset += written;
        }
        if (!ok) break;
    }
    close(in); close(out); return ok;
}

int main(int argc, char** argv) {
    if (argc != 3) return 64;
    char root[] = "/tmp/mosaic-dlopen-race.XXXXXX";
    if (mkdtemp(root) == NULL) return 2;
    snprintf(g_guest_root, sizeof(g_guest_root), "%s", root);
    snprintf(g_target, sizeof(g_target), "%s/plugin.dylib", root);
    snprintf(g_backup, sizeof(g_backup), "%s/plugin.safe.dylib", root);
    snprintf(g_evil, sizeof(g_evil), "%s/plugin.evil.dylib", root);
    char marker[PATH_MAX]; snprintf(marker, sizeof(marker), "%s/marker", root);
    if (!copy_file(argv[1], g_target) || !copy_file(argv[2], g_evil)) return 3;
    setenv("MOSAIC_DLOPEN_MARKER", marker, 1);

    void* handle = dlopen(g_target, RTLD_NOW | RTLD_LOCAL);
    if (handle == NULL) {
        fprintf(stderr, "dlopen failed: %s\n", dlerror());
        return 4;
    }
    int (*value)(void) = (int (*)(void))dlsym(handle, "mosaic_dlopen_fixture_value");
    if (value == NULL) return 5;
    char observed[16] = {0};
    int fd = open(marker, O_RDONLY);
    if (fd >= 0) { ssize_t n = read(fd, observed, sizeof(observed)-1); if (n > 0) observed[n] = 0; close(fd); }
    const int result = value();
    printf("hooked=%d marker=%s value=%d\n", g_hooked, observed, result);
    dlclose(handle);
    return (g_hooked && strcmp(observed, "SAFE") == 0 && result == 1) ? 0 : 10;
}
