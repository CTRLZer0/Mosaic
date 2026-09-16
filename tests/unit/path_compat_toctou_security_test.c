#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/attr.h>
#include <sys/time.h>
#include <unistd.h>

static char g_target[4096], g_hook_target[4096], g_backup[4096], g_victim[4096], g_safe_dir[4096];
static int g_hooked, g_arm, g_parent_swap;

int mosaicPathCompatTestSplitAbsolutePath(const char* path,
                                          char* parent, size_t parentCapacity,
                                          char* leaf, size_t leafCapacity);

const char* mosaicSandboxConfigValue(const char* key) { return getenv(key); }
int mosaicSandboxEnvironmentFrozen(void) { return 1; }
int mosaicSandboxFreezeEnvironment(void) { return 1; }
int mosaicSandboxPermissionGate(const char* op, const char* resource) {
    (void)op; (void)resource; return 1;
}

static const char* logical_alias(const char* path) {
    if (path == NULL) return NULL;
    if (strncmp(path, "/private/tmp", 12) == 0 &&
        (path[12] == '\0' || path[12] == '/')) return path + 8;
    if (strncmp(path, "/private/var", 12) == 0 &&
        (path[12] == '\0' || path[12] == '/')) return path + 8;
    return path;
}

void mosaicPathCompatTestAfterAuthorization(const char* path) {
    if (!g_arm || g_hooked || path == NULL) return;
    if (strcmp(logical_alias(path), logical_alias(g_target)) != 0) return;
    g_hooked = 1;
    setenv("MOSAIC_SANDBOX_ENABLED", "0", 1);
    if (g_parent_swap) {
        if (rename(g_safe_dir, g_backup) != 0) perror("rename parent hook");
        if (symlink(g_victim, g_safe_dir) != 0) perror("symlink parent hook");
    } else {
        unlink(g_backup);
        if (rename(g_target, g_backup) != 0) perror("rename leaf hook");
        if (symlink(g_victim, g_target) != 0) perror("symlink leaf hook");
    }
    setenv("MOSAIC_SANDBOX_ENABLED", "1", 1);
}


static int raw_write(const char* path, const char* text) {
    setenv("MOSAIC_SANDBOX_ENABLED", "0", 1);
    int fd = open(path, O_CREAT | O_TRUNC | O_WRONLY, 0600);
    if (fd < 0) return 0;
    size_t n = strlen(text); int ok = write(fd, text, n) == (ssize_t)n; close(fd); return ok;
}
static int raw_read(const char* path, char* out, size_t cap) {
    setenv("MOSAIC_SANDBOX_ENABLED", "0", 1);
    int fd = open(path, O_RDONLY); if (fd < 0) return 0;
    ssize_t n = read(fd, out, cap - 1); close(fd); if (n < 0) return 0; out[n] = 0; return 1;
}
static int exists_raw(const char* path) {
    setenv("MOSAIC_SANDBOX_ENABLED", "0", 1);
    return access(path, F_OK) == 0;
}
static int lexists_raw(const char* path) {
    setenv("MOSAIC_SANDBOX_ENABLED", "0", 1);
    struct stat status;
    return lstat(path, &status) == 0;
}
static mode_t mode_raw(const char* path) {
    setenv("MOSAIC_SANDBOX_ENABLED", "0", 1);
    struct stat status;
    if (lstat(path, &status) != 0) return (mode_t)-1;
    return status.st_mode & 0777;
}
static time_t mtime_raw(const char* path) {
    setenv("MOSAIC_SANDBOX_ENABLED", "0", 1);
    struct stat status;
    if (lstat(path, &status) != 0) return (time_t)-1;
    return status.st_mtime;
}
static gid_t gid_raw(const char* path) {
    setenv("MOSAIC_SANDBOX_ENABLED", "0", 1);
    struct stat status;
    if (lstat(path, &status) != 0) return (gid_t)-1;
    return status.st_gid;
}

int main(int argc, char** argv) {
    if (argc != 2) return 64;
    if (strcmp(argv[1], "split-root-slashes") == 0) {
        char parent[4096], leaf[4096];
        const int result = mosaicPathCompatTestSplitAbsolutePath(
            "////", parent, sizeof(parent), leaf, sizeof(leaf));
        return result == 0 ? 0 : 1;
    }
    setenv("MOSAIC_SANDBOX_ENABLED", "0", 1);
    char root[] = "/tmp/mosaic-path-race.XXXXXX";
    if (!mkdtemp(root)) return 2;
    snprintf(g_safe_dir, sizeof(g_safe_dir), "%s/safe", root);
    if (mkdir(g_safe_dir, 0700) != 0) return 3;

    char victimDir[4096]; snprintf(victimDir, sizeof(victimDir), "%s/victim-dir", root);
    if (mkdir(victimDir, 0700) != 0) return 4;

    const int mutationParentSwap =
        strcmp(argv[1], "unlink") == 0 || strcmp(argv[1], "unlinkat-absolute") == 0 ||
        strcmp(argv[1], "mkdir") == 0 || strcmp(argv[1], "mkdirat-absolute") == 0 ||
        strcmp(argv[1], "rmdir") == 0 || strcmp(argv[1], "rename") == 0 ||
        strcmp(argv[1], "renameat-absolute") == 0 || strcmp(argv[1], "link") == 0 ||
        strcmp(argv[1], "symlink") == 0 || strcmp(argv[1], "linkat-absolute") == 0 ||
        strcmp(argv[1], "symlinkat-absolute") == 0 || strcmp(argv[1], "chmod") == 0 ||
        strcmp(argv[1], "fchmodat-absolute") == 0 || strcmp(argv[1], "utimensat-absolute") == 0 ||
        strcmp(argv[1], "mkfifoat-absolute") == 0 || strcmp(argv[1], "fchownat-absolute") == 0 ||
        strcmp(argv[1], "utimes") == 0 || strcmp(argv[1], "lutimes") == 0 ||
        strcmp(argv[1], "setattrlist") == 0 || strcmp(argv[1], "chdir") == 0 ||
        strcmp(argv[1], "stat") == 0 || strcmp(argv[1], "lstat") == 0 ||
        strcmp(argv[1], "realpath") == 0 || strcmp(argv[1], "getattrlist") == 0 ||
        strcmp(argv[1], "getattrlistat-absolute") == 0;
    if (strstr(argv[1], "create") != NULL || mutationParentSwap) {
        g_parent_swap = 1;
        snprintf(g_backup, sizeof(g_backup), "%s/safe.old", root);
        snprintf(g_victim, sizeof(g_victim), "%s", victimDir);
        if (strcmp(argv[1], "mkdir") == 0 || strcmp(argv[1], "mkdirat-absolute") == 0 ||
            strstr(argv[1], "create") != NULL) {
            snprintf(g_target, sizeof(g_target), "%s/new.txt", g_safe_dir);
        } else if (strcmp(argv[1], "symlink") == 0 ||
                   strcmp(argv[1], "symlinkat-absolute") == 0) {
            snprintf(g_target, sizeof(g_target), "%s/new-link", g_safe_dir);
        } else if (strcmp(argv[1], "mkfifoat-absolute") == 0) {
            snprintf(g_target, sizeof(g_target), "%s/new-fifo", g_safe_dir);
        } else if (strcmp(argv[1], "rmdir") == 0 || strcmp(argv[1], "chdir") == 0) {
            snprintf(g_target, sizeof(g_target), "%s/subdir", g_safe_dir);
            char external[4096];
            snprintf(external, sizeof(external), "%s/subdir", victimDir);
            if (mkdir(g_target, 0700) != 0 || mkdir(external, 0700) != 0) return 5;
        } else {
            snprintf(g_target, sizeof(g_target), "%s/file", g_safe_dir);
            char external[4096];
            snprintf(external, sizeof(external), "%s/file", victimDir);
            if (!raw_write(g_target, "SAFE") || !raw_write(external, "HOST-SECRET")) return 5;
        }
    } else {
        snprintf(g_target, sizeof(g_target), "%s/file", g_safe_dir);
        snprintf(g_backup, sizeof(g_backup), "%s/file.old", g_safe_dir);
        snprintf(g_victim, sizeof(g_victim), "%s/victim", root);
        if (!raw_write(g_target, "SAFE") || !raw_write(g_victim, "HOST-SECRET")) return 5;
    }

    if (g_parent_swap) {
        char canonicalSafe[4096];
        if (realpath(g_safe_dir, canonicalSafe) == NULL) return 6;
        const char* leaf = strrchr(g_target, '/');
        if (leaf == NULL || leaf[1] == '\0') return 6;
        snprintf(g_hook_target, sizeof(g_hook_target), "%s/%s", canonicalSafe, leaf + 1);
    } else if (realpath(g_target, g_hook_target) == NULL) {
        return 6;
    }

    setenv("MOSAIC_SANDBOX_ENABLED", "1", 1);
    setenv("MOSAIC_SANDBOX_MODE", "strict", 1);
    setenv("MOSAIC_SANDBOX_USER_READ_ROOTS", g_safe_dir, 1);
    setenv("MOSAIC_SANDBOX_USER_WRITE_ROOTS", g_safe_dir, 1);
    errno = 0;
    if (strcmp(argv[1], "getattrlist") == 0 || strcmp(argv[1], "getattrlistat-absolute") == 0) {
        const time_t safeStamp = 111111111, victimStamp = 222222222;
        char external[4096]; snprintf(external, sizeof(external), "%s/file", victimDir);
        const struct timeval safeTimes[2] = {{safeStamp, 0}, {safeStamp, 0}};
        const struct timeval victimTimes[2] = {{victimStamp, 0}, {victimStamp, 0}};
        setenv("MOSAIC_SANDBOX_ENABLED", "0", 1);
        if (utimes(g_target, safeTimes) != 0 || utimes(external, victimTimes) != 0) return 42;
        setenv("MOSAIC_SANDBOX_ENABLED", "1", 1);
        struct attrlist attributes; memset(&attributes, 0, sizeof(attributes));
        attributes.bitmapcount = ATTR_BIT_MAP_COUNT; attributes.commonattr = ATTR_CMN_MODTIME;
        unsigned char attrBuffer[64]; memset(attrBuffer, 0, sizeof(attrBuffer));
        g_arm = 1;
        int rc = strcmp(argv[1], "getattrlist") == 0
            ? getattrlist(g_target, &attributes, attrBuffer, sizeof(attrBuffer), 0)
            : getattrlistat(AT_FDCWD, g_target, &attributes, attrBuffer, sizeof(attrBuffer), 0);
        int e = errno; struct timespec observed = {0};
        if (rc == 0) memcpy(&observed, attrBuffer + sizeof(uint32_t), sizeof(observed));
        printf("%s rc=%d errno=%d hooked=%d mtime=%lld\n", argv[1], rc, e, g_hooked,
               (long long)observed.tv_sec);
        return (g_hooked && (rc < 0 || observed.tv_sec == safeStamp)) ? 0 :
               (strcmp(argv[1], "getattrlist") == 0 ? 43 : 44);
    }
    if (strcmp(argv[1], "stat") == 0 || strcmp(argv[1], "lstat") == 0) {
        struct stat status; memset(&status, 0, sizeof(status));
        g_arm = 1;
        int rc = strcmp(argv[1], "stat") == 0 ? stat(g_target, &status) : lstat(g_target, &status);
        int e = errno;
        printf("%s rc=%d errno=%d hooked=%d size=%lld\n", argv[1], rc, e, g_hooked,
               (long long)status.st_size);
        return (g_hooked && (rc < 0 || status.st_size == 4)) ? 0 :
               (strcmp(argv[1], "stat") == 0 ? 39 : 40);
    }
    if (strcmp(argv[1], "realpath") == 0) {
        char resolved[4096] = {0};
        g_arm = 1;
        char* result = realpath(g_target, resolved); int e = errno;
        char escaped[4096], anchored[4096];
        snprintf(escaped, sizeof(escaped), "%s/file", victimDir);
        snprintf(anchored, sizeof(anchored), "%s/file", g_backup);
        printf("realpath result=%s errno=%d hooked=%d escaped=%s anchored=%s\n",
               result != NULL ? result : "<null>", e, g_hooked, escaped, anchored);
        return (g_hooked && (result == NULL ||
                strcmp(logical_alias(result), logical_alias(escaped)) != 0) &&
                (result == NULL || strcmp(logical_alias(result), logical_alias(anchored)) == 0)) ? 0 : 41;
    }
    if (strcmp(argv[1], "chdir") == 0) {
        g_arm = 1;
        int rc = chdir(g_target); int e = errno;
        setenv("MOSAIC_SANDBOX_ENABLED", "0", 1);
        char cwd[4096] = {0};
        if (getcwd(cwd, sizeof(cwd)) == NULL) strcpy(cwd, "<error>");
        char escaped[4096], anchored[4096];
        snprintf(escaped, sizeof(escaped), "%s/subdir", victimDir);
        snprintf(anchored, sizeof(anchored), "%s/subdir", g_backup);
        printf("chdir rc=%d errno=%d hooked=%d cwd=%s escaped=%s anchored=%s\n",
               rc, e, g_hooked, cwd, escaped, anchored);
        return (g_hooked && strcmp(logical_alias(cwd), logical_alias(escaped)) != 0 &&
                (rc < 0 || strcmp(logical_alias(cwd), logical_alias(anchored)) == 0)) ? 0 : 38;
    }
    if (strcmp(argv[1], "read") == 0) {
        g_arm = 1;
        int fd = open(g_target, O_RDONLY);
        int e = errno;
        char data[64] = {0};
        if (fd >= 0) { ssize_t n = read(fd, data, sizeof(data)-1); if (n > 0) data[n]=0; close(fd); }
        printf("read fd=%d errno=%d hooked=%d data=%s\n", fd, e, g_hooked, data);
        return (fd < 0 && g_hooked) ? 0 : 10;
    }
    if (strcmp(argv[1], "openat-read") == 0) {
        int dirfd = open(g_safe_dir, O_RDONLY | O_DIRECTORY);
        g_arm = 1;
        int fd = dirfd >= 0 ? openat(dirfd, "file", O_RDONLY) : -1;
        int e = errno;
        char data[64] = {0};
        if (fd >= 0) { ssize_t n = read(fd, data, sizeof(data)-1); if (n > 0) data[n]=0; close(fd); }
        if (dirfd >= 0) close(dirfd);
        printf("openat-read fd=%d errno=%d hooked=%d data=%s\n", fd, e, g_hooked, data);
        return (fd < 0 && g_hooked) ? 0 : 16;
    }
    if (strcmp(argv[1], "fread") == 0) {
        g_arm = 1;
        FILE* stream = fopen(g_target, "rb");
        int e = errno;
        char data[64] = {0};
        if (stream != NULL) { fread(data, 1, sizeof(data)-1, stream); fclose(stream); }
        printf("fread stream=%p errno=%d hooked=%d data=%s\n", (void*)stream, e, g_hooked, data);
        return (stream == NULL && g_hooked) ? 0 : 13;
    }
    if (strcmp(argv[1], "write") == 0) {
        g_arm = 1;
        int fd = open(g_target, O_WRONLY | O_TRUNC);
        int e = errno; if (fd >= 0) close(fd);
        char victim[64] = {0}; raw_read(g_victim, victim, sizeof(victim));
        printf("write fd=%d errno=%d hooked=%d victim=%s\n", fd, e, g_hooked, victim);
        return (fd < 0 && g_hooked && strcmp(victim,"HOST-SECRET")==0) ? 0 : 11;
    }
    if (strcmp(argv[1], "openat-write") == 0) {
        int dirfd = open(g_safe_dir, O_RDONLY | O_DIRECTORY);
        g_arm = 1;
        int fd = dirfd >= 0 ? openat(dirfd, "file", O_WRONLY | O_TRUNC) : -1;
        int e = errno; if (fd >= 0) close(fd); if (dirfd >= 0) close(dirfd);
        char victim[64] = {0}; raw_read(g_victim, victim, sizeof(victim));
        printf("openat-write fd=%d errno=%d hooked=%d victim=%s\n", fd, e, g_hooked, victim);
        return (fd < 0 && g_hooked && strcmp(victim,"HOST-SECRET")==0) ? 0 : 17;
    }
    if (strcmp(argv[1], "fwrite") == 0) {
        g_arm = 1;
        FILE* stream = fopen(g_target, "wb");
        int e = errno; if (stream != NULL) fclose(stream);
        char victim[64] = {0}; raw_read(g_victim, victim, sizeof(victim));
        printf("fwrite stream=%p errno=%d hooked=%d victim=%s\n", (void*)stream, e, g_hooked, victim);
        return (stream == NULL && g_hooked && strcmp(victim,"HOST-SECRET")==0) ? 0 : 14;
    }
    if (strcmp(argv[1], "truncate") == 0) {
        g_arm = 1;
        int rc = truncate(g_target, 0);
        int e = errno;
        char victim[64] = {0}; raw_read(g_victim, victim, sizeof(victim));
        printf("truncate rc=%d errno=%d hooked=%d victim=%s\n", rc, e, g_hooked, victim);
        return (rc < 0 && g_hooked && strcmp(victim,"HOST-SECRET")==0) ? 0 : 15;
    }
    if (strcmp(argv[1], "openat-create") == 0) {
        int dirfd = open(g_safe_dir, O_RDONLY | O_DIRECTORY);
        g_arm = 1;
        int fd = dirfd >= 0 ? openat(dirfd, "new.txt", O_CREAT | O_WRONLY, 0600) : -1;
        int e = errno; if (fd >= 0) { write(fd,"SAFE",4); close(fd); } if (dirfd >= 0) close(dirfd);
        char escaped[4096], anchored[4096];
        snprintf(escaped,sizeof(escaped),"%s/new.txt",victimDir);
        snprintf(anchored,sizeof(anchored),"%s/new.txt",g_backup);
        int escapedExists=exists_raw(escaped), anchoredExists=exists_raw(anchored);
        printf("openat-create fd=%d errno=%d hooked=%d escaped=%d anchored=%d\n",fd,e,g_hooked,escapedExists,anchoredExists);
        return (g_hooked && !escapedExists && (fd < 0 || anchoredExists)) ? 0 : 18;
    }

    if (strcmp(argv[1], "unlinkat-absolute") == 0) {
        g_arm = 1;
        int rc = unlinkat(AT_FDCWD, g_target, 0); int e = errno;
        char external[4096], anchored[4096];
        snprintf(external, sizeof(external), "%s/file", victimDir);
        snprintf(anchored, sizeof(anchored), "%s/file", g_backup);
        int outsideExists = exists_raw(external), anchoredExists = exists_raw(anchored);
        printf("unlinkat-absolute rc=%d errno=%d hooked=%d outside=%d anchored=%d\n", rc,e,g_hooked,outsideExists,anchoredExists);
        return (g_hooked && outsideExists && (rc < 0 || !anchoredExists)) ? 0 : 23;
    }
    if (strcmp(argv[1], "mkdirat-absolute") == 0) {
        g_arm = 1;
        int rc = mkdirat(AT_FDCWD, g_target, 0700); int e = errno;
        char external[4096], anchored[4096];
        snprintf(external, sizeof(external), "%s/new.txt", victimDir);
        snprintf(anchored, sizeof(anchored), "%s/new.txt", g_backup);
        int outsideExists = exists_raw(external), anchoredExists = exists_raw(anchored);
        printf("mkdirat-absolute rc=%d errno=%d hooked=%d outside=%d anchored=%d\n", rc,e,g_hooked,outsideExists,anchoredExists);
        return (g_hooked && !outsideExists && (rc < 0 || anchoredExists)) ? 0 : 24;
    }
    if (strcmp(argv[1], "renameat-absolute") == 0) {
        char destination[4096]; snprintf(destination, sizeof(destination), "%s/renamed", g_safe_dir);
        g_arm = 1;
        int rc = renameat(AT_FDCWD, g_target, AT_FDCWD, destination); int e = errno;
        char outsideSource[4096], outsideDest[4096], anchoredDest[4096];
        snprintf(outsideSource, sizeof(outsideSource), "%s/file", victimDir);
        snprintf(outsideDest, sizeof(outsideDest), "%s/renamed", victimDir);
        snprintf(anchoredDest, sizeof(anchoredDest), "%s/renamed", g_backup);
        int sourceExists=exists_raw(outsideSource), outsideMoved=exists_raw(outsideDest), anchoredMoved=exists_raw(anchoredDest);
        printf("renameat-absolute rc=%d errno=%d hooked=%d source=%d outsideMoved=%d anchoredMoved=%d\n",rc,e,g_hooked,sourceExists,outsideMoved,anchoredMoved);
        return (g_hooked && sourceExists && !outsideMoved && (rc < 0 || anchoredMoved)) ? 0 : 25;
    }
    if (strcmp(argv[1], "unlink") == 0) {
        g_arm = 1;
        int rc = unlink(g_target); int e = errno;
        char external[4096], anchored[4096];
        snprintf(external, sizeof(external), "%s/file", victimDir);
        snprintf(anchored, sizeof(anchored), "%s/file", g_backup);
        int outsideExists = exists_raw(external), anchoredExists = exists_raw(anchored);
        printf("unlink rc=%d errno=%d hooked=%d outside=%d anchored=%d\n", rc,e,g_hooked,outsideExists,anchoredExists);
        return (g_hooked && outsideExists && (rc < 0 || !anchoredExists)) ? 0 : 19;
    }
    if (strcmp(argv[1], "mkdir") == 0) {
        g_arm = 1;
        int rc = mkdir(g_target, 0700); int e = errno;
        char external[4096], anchored[4096];
        snprintf(external, sizeof(external), "%s/new.txt", victimDir);
        snprintf(anchored, sizeof(anchored), "%s/new.txt", g_backup);
        int outsideExists = exists_raw(external), anchoredExists = exists_raw(anchored);
        printf("mkdir rc=%d errno=%d hooked=%d outside=%d anchored=%d\n", rc,e,g_hooked,outsideExists,anchoredExists);
        return (g_hooked && !outsideExists && (rc < 0 || anchoredExists)) ? 0 : 20;
    }
    if (strcmp(argv[1], "rmdir") == 0) {
        g_arm = 1;
        int rc = rmdir(g_target); int e = errno;
        char external[4096], anchored[4096];
        snprintf(external, sizeof(external), "%s/subdir", victimDir);
        snprintf(anchored, sizeof(anchored), "%s/subdir", g_backup);
        int outsideExists = exists_raw(external), anchoredExists = exists_raw(anchored);
        printf("rmdir rc=%d errno=%d hooked=%d outside=%d anchored=%d\n", rc,e,g_hooked,outsideExists,anchoredExists);
        return (g_hooked && outsideExists && (rc < 0 || !anchoredExists)) ? 0 : 21;
    }
    if (strcmp(argv[1], "rename") == 0) {
        char destination[4096]; snprintf(destination, sizeof(destination), "%s/renamed", g_safe_dir);
        g_arm = 1;
        int rc = rename(g_target, destination); int e = errno;
        char outsideSource[4096], outsideDest[4096], anchoredDest[4096];
        snprintf(outsideSource, sizeof(outsideSource), "%s/file", victimDir);
        snprintf(outsideDest, sizeof(outsideDest), "%s/renamed", victimDir);
        snprintf(anchoredDest, sizeof(anchoredDest), "%s/renamed", g_backup);
        int sourceExists=exists_raw(outsideSource), outsideMoved=exists_raw(outsideDest), anchoredMoved=exists_raw(anchoredDest);
        printf("rename rc=%d errno=%d hooked=%d source=%d outsideMoved=%d anchoredMoved=%d\n",rc,e,g_hooked,sourceExists,outsideMoved,anchoredMoved);
        return (g_hooked && sourceExists && !outsideMoved && (rc < 0 || anchoredMoved)) ? 0 : 22;
    }
    if (strcmp(argv[1], "link") == 0) {
        char destination[4096]; snprintf(destination, sizeof(destination), "%s/hardlink", g_safe_dir);
        g_arm = 1;
        int rc = link(g_target, destination); int e = errno;
        char outsideDest[4096], anchoredDest[4096];
        snprintf(outsideDest, sizeof(outsideDest), "%s/hardlink", victimDir);
        snprintf(anchoredDest, sizeof(anchoredDest), "%s/hardlink", g_backup);
        int outsideExists = exists_raw(outsideDest), anchoredExists = exists_raw(anchoredDest);
        printf("link rc=%d errno=%d hooked=%d outside=%d anchored=%d\n",
               rc, e, g_hooked, outsideExists, anchoredExists);
        return (g_hooked && !outsideExists && (rc < 0 || anchoredExists)) ? 0 : 26;
    }
    if (strcmp(argv[1], "symlink") == 0) {
        g_arm = 1;
        int rc = symlink("guest-target", g_target); int e = errno;
        char outsideDest[4096], anchoredDest[4096];
        snprintf(outsideDest, sizeof(outsideDest), "%s/new-link", victimDir);
        snprintf(anchoredDest, sizeof(anchoredDest), "%s/new-link", g_backup);
        int outsideExists = lexists_raw(outsideDest), anchoredExists = lexists_raw(anchoredDest);
        printf("symlink rc=%d errno=%d hooked=%d outside=%d anchored=%d\n",
               rc, e, g_hooked, outsideExists, anchoredExists);
        return (g_hooked && !outsideExists && (rc < 0 || anchoredExists)) ? 0 : 27;
    }
    if (strcmp(argv[1], "linkat-absolute") == 0) {
        char destination[4096]; snprintf(destination, sizeof(destination), "%s/hardlink-at", g_safe_dir);
        g_arm = 1;
        int rc = linkat(AT_FDCWD, g_target, AT_FDCWD, destination, 0); int e = errno;
        char outsideDest[4096], anchoredDest[4096];
        snprintf(outsideDest, sizeof(outsideDest), "%s/hardlink-at", victimDir);
        snprintf(anchoredDest, sizeof(anchoredDest), "%s/hardlink-at", g_backup);
        int outsideExists = exists_raw(outsideDest), anchoredExists = exists_raw(anchoredDest);
        printf("linkat-absolute rc=%d errno=%d hooked=%d outside=%d anchored=%d\n",
               rc, e, g_hooked, outsideExists, anchoredExists);
        return (g_hooked && !outsideExists && (rc < 0 || anchoredExists)) ? 0 : 28;
    }
    if (strcmp(argv[1], "symlinkat-absolute") == 0) {
        g_arm = 1;
        int rc = symlinkat("guest-target", AT_FDCWD, g_target); int e = errno;
        char outsideDest[4096], anchoredDest[4096];
        snprintf(outsideDest, sizeof(outsideDest), "%s/new-link", victimDir);
        snprintf(anchoredDest, sizeof(anchoredDest), "%s/new-link", g_backup);
        int outsideExists = lexists_raw(outsideDest), anchoredExists = lexists_raw(anchoredDest);
        printf("symlinkat-absolute rc=%d errno=%d hooked=%d outside=%d anchored=%d\n",
               rc, e, g_hooked, outsideExists, anchoredExists);
        return (g_hooked && !outsideExists && (rc < 0 || anchoredExists)) ? 0 : 29;
    }
    if (strcmp(argv[1], "chmod") == 0) {
        g_arm = 1;
        int rc = chmod(g_target, 0777); int e = errno;
        char external[4096], anchored[4096];
        snprintf(external, sizeof(external), "%s/file", victimDir);
        snprintf(anchored, sizeof(anchored), "%s/file", g_backup);
        mode_t outsideMode = mode_raw(external), anchoredMode = mode_raw(anchored);
        printf("chmod rc=%d errno=%d hooked=%d outside=%o anchored=%o\n",
               rc, e, g_hooked, outsideMode, anchoredMode);
        return (g_hooked && outsideMode == 0600 && (rc < 0 || anchoredMode == 0777)) ? 0 : 30;
    }
    if (strcmp(argv[1], "fchmodat-absolute") == 0) {
        g_arm = 1;
        int rc = fchmodat(AT_FDCWD, g_target, 0777, 0); int e = errno;
        char external[4096], anchored[4096];
        snprintf(external, sizeof(external), "%s/file", victimDir);
        snprintf(anchored, sizeof(anchored), "%s/file", g_backup);
        mode_t outsideMode = mode_raw(external), anchoredMode = mode_raw(anchored);
        printf("fchmodat-absolute rc=%d errno=%d hooked=%d outside=%o anchored=%o\n",
               rc, e, g_hooked, outsideMode, anchoredMode);
        return (g_hooked && outsideMode == 0600 && (rc < 0 || anchoredMode == 0777)) ? 0 : 31;
    }
    if (strcmp(argv[1], "utimensat-absolute") == 0) {
        const time_t stamp = 123456789;
        const struct timespec times[2] = {{stamp, 0}, {stamp, 0}};
        g_arm = 1;
        int rc = utimensat(AT_FDCWD, g_target, times, 0); int e = errno;
        char external[4096], anchored[4096];
        snprintf(external, sizeof(external), "%s/file", victimDir);
        snprintf(anchored, sizeof(anchored), "%s/file", g_backup);
        time_t outsideTime = mtime_raw(external), anchoredTime = mtime_raw(anchored);
        printf("utimensat-absolute rc=%d errno=%d hooked=%d outside=%lld anchored=%lld\n",
               rc, e, g_hooked, (long long)outsideTime, (long long)anchoredTime);
        return (g_hooked && outsideTime != stamp && (rc < 0 || anchoredTime == stamp)) ? 0 : 32;
    }
    if (strcmp(argv[1], "mkfifoat-absolute") == 0) {
        g_arm = 1;
        int rc = mkfifoat(AT_FDCWD, g_target, 0600); int e = errno;
        char external[4096], anchored[4096];
        snprintf(external, sizeof(external), "%s/new-fifo", victimDir);
        snprintf(anchored, sizeof(anchored), "%s/new-fifo", g_backup);
        int outsideExists = lexists_raw(external), anchoredExists = lexists_raw(anchored);
        struct stat anchoredStatus; memset(&anchoredStatus, 0, sizeof(anchoredStatus));
        setenv("MOSAIC_SANDBOX_ENABLED", "0", 1);
        int anchoredFifo = anchoredExists && lstat(anchored, &anchoredStatus) == 0 && S_ISFIFO(anchoredStatus.st_mode);
        printf("mkfifoat-absolute rc=%d errno=%d hooked=%d outside=%d anchoredFifo=%d\n",
               rc, e, g_hooked, outsideExists, anchoredFifo);
        return (g_hooked && !outsideExists && (rc < 0 || anchoredFifo)) ? 0 : 33;
    }
    if (strcmp(argv[1], "fchownat-absolute") == 0) {
        char external[4096], anchored[4096];
        snprintf(external, sizeof(external), "%s/file", victimDir);
        snprintf(anchored, sizeof(anchored), "%s/file", g_backup);
        gid_t before = gid_raw(external);
        gid_t requested = before == 12 ? 20 : 12;
        setenv("MOSAIC_SANDBOX_ENABLED", "1", 1);
        g_arm = 1;
        int rc = fchownat(AT_FDCWD, g_target, (uid_t)-1, requested, 0); int e = errno;
        gid_t outsideGroup = gid_raw(external), anchoredGroup = gid_raw(anchored);
        printf("fchownat-absolute rc=%d errno=%d hooked=%d outside=%u before=%u anchored=%u requested=%u\n",
               rc, e, g_hooked, (unsigned)outsideGroup, (unsigned)before,
               (unsigned)anchoredGroup, (unsigned)requested);
        return (g_hooked && outsideGroup == before && (rc < 0 || anchoredGroup == requested)) ? 0 : 34;
    }
    if (strcmp(argv[1], "utimes") == 0) {
        const time_t stamp = 234567890;
        const struct timeval times[2] = {{stamp, 0}, {stamp, 0}};
        g_arm = 1;
        int rc = utimes(g_target, times); int e = errno;
        char external[4096], anchored[4096];
        snprintf(external, sizeof(external), "%s/file", victimDir);
        snprintf(anchored, sizeof(anchored), "%s/file", g_backup);
        time_t outsideTime = mtime_raw(external), anchoredTime = mtime_raw(anchored);
        printf("utimes rc=%d errno=%d hooked=%d outside=%lld anchored=%lld\n",
               rc, e, g_hooked, (long long)outsideTime, (long long)anchoredTime);
        return (g_hooked && outsideTime != stamp && (rc < 0 || anchoredTime == stamp)) ? 0 : 35;
    }
    if (strcmp(argv[1], "lutimes") == 0) {
        const time_t stamp = 345678901;
        const struct timeval times[2] = {{stamp, 0}, {stamp, 0}};
        g_arm = 1;
        int rc = lutimes(g_target, times); int e = errno;
        char external[4096], anchored[4096];
        snprintf(external, sizeof(external), "%s/file", victimDir);
        snprintf(anchored, sizeof(anchored), "%s/file", g_backup);
        time_t outsideTime = mtime_raw(external), anchoredTime = mtime_raw(anchored);
        printf("lutimes rc=%d errno=%d hooked=%d outside=%lld anchored=%lld\n",
               rc, e, g_hooked, (long long)outsideTime, (long long)anchoredTime);
        return (g_hooked && outsideTime != stamp && (rc < 0 || anchoredTime == stamp)) ? 0 : 36;
    }
    if (strcmp(argv[1], "setattrlist") == 0) {
        const time_t stamp = 456789012;
        struct attrlist attributes;
        memset(&attributes, 0, sizeof(attributes));
        attributes.bitmapcount = ATTR_BIT_MAP_COUNT;
        attributes.commonattr = ATTR_CMN_MODTIME;
        struct timespec value = {stamp, 0};
        g_arm = 1;
        int rc = setattrlist(g_target, &attributes, &value, sizeof(value), 0); int e = errno;
        char external[4096], anchored[4096];
        snprintf(external, sizeof(external), "%s/file", victimDir);
        snprintf(anchored, sizeof(anchored), "%s/file", g_backup);
        time_t outsideTime = mtime_raw(external), anchoredTime = mtime_raw(anchored);
        printf("setattrlist rc=%d errno=%d hooked=%d outside=%lld anchored=%lld\n",
               rc, e, g_hooked, (long long)outsideTime, (long long)anchoredTime);
        return (g_hooked && outsideTime != stamp && (rc < 0 || anchoredTime == stamp)) ? 0 : 37;
    }
    if (strcmp(argv[1], "create") == 0) {
        g_arm = 1;
        int fd = open(g_target, O_CREAT | O_WRONLY, 0600);
        int e = errno; if (fd >= 0) { write(fd,"SAFE",4); close(fd); }
        char escaped[4096], anchored[4096];
        snprintf(escaped,sizeof(escaped),"%s/new.txt",victimDir);
        snprintf(anchored,sizeof(anchored),"%s/new.txt",g_backup);
        int escapedExists=exists_raw(escaped), anchoredExists=exists_raw(anchored);
        printf("create fd=%d errno=%d hooked=%d escaped=%d anchored=%d\n",fd,e,g_hooked,escapedExists,anchoredExists);
        return (g_hooked && !escapedExists && (fd < 0 || anchoredExists)) ? 0 : 12;
    }
    return 65;
}
