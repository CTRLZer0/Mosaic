/* Mosaic — adversarial permission-gate harness. */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "MosaicSandboxPermissionGate.h"
#include "MosaicSandboxRuntimeConfig.h"

#ifndef PATH_MAX
#define PATH_MAX 4096
#endif

typedef struct {
    const char* scenario;
    const char* directory;
    const char* resource;
    char firstRequestID[160];
    int failure;
} HostState;

static int request_id_from_file(const char* path, char* output, size_t capacity) {
    FILE* file = fopen(path, "r");
    if (file == NULL) return 0;
    char line[512];
    int found = 0;
    while (fgets(line, sizeof(line), file) != NULL) {
        if (strncmp(line, "request_id=", 11) != 0) continue;
        char* end = strchr(line + 11, '\n');
        if (end != NULL) *end = '\0';
        if (strlen(line + 11) + 1 <= capacity) {
            strcpy(output, line + 11);
            found = 1;
        }
        break;
    }
    fclose(file);
    return found;
}

static int find_request(const char* directory, char* path, size_t pathCapacity,
                        char* requestID, size_t idCapacity) {
    DIR* dir = opendir(directory);
    if (dir == NULL) return 0;
    struct dirent* entry;
    int found = 0;
    while ((entry = readdir(dir)) != NULL) {
        if (strncmp(entry->d_name, "permission.", 11) != 0 ||
            strstr(entry->d_name, ".request") == NULL) continue;
        if (snprintf(path, pathCapacity, "%s/%s", directory, entry->d_name) <= 0) continue;
        if (request_id_from_file(path, requestID, idCapacity)) { found = 1; break; }
    }
    closedir(dir);
    return found;
}
static int write_response(const char* directory, const char* filenameID,
                          const char* bodyID, const char* generation,
                          const char* decision) {
    char path[PATH_MAX];
    if (snprintf(path, sizeof(path), "%s/permission.%s.response", directory, filenameID) <= 0)
        return 0;
    FILE* file = fopen(path, "w");
    if (file == NULL) return 0;
    const int result = fprintf(file,
        "version=1\nrequest_id=%s\ntransport_id=security-test\n"
        "runner_slot=0\nrunner_generation=%s\ndecision=%s\nscope=once\n",
        bodyID, generation, decision);
    const int closed = fclose(file) == 0;
    return result > 0 && closed;
}

static void replace_existing_resource(const char* resource) {
    char oldPath[PATH_MAX];
    snprintf(oldPath, sizeof(oldPath), "%s.old", resource);
    unlink(oldPath);
    if (rename(resource, oldPath) != 0) return;
    int fd = open(resource, O_CREAT | O_WRONLY | O_TRUNC, 0600);
    if (fd >= 0) {
        (void)write(fd, "attacker", 8);
        close(fd);
    }
}
static void replace_parent(const char* resource) {
    char parent[PATH_MAX], oldParent[PATH_MAX];
    snprintf(parent, sizeof(parent), "%s", resource);
    char* slash = strrchr(parent, '/');
    if (slash == NULL || slash == parent) return;
    *slash = '\0';
    snprintf(oldParent, sizeof(oldParent), "%s.old", parent);
    rmdir(oldParent);
    if (rename(parent, oldParent) != 0) return;
    (void)mkdir(parent, 0700);
}


static void replace_symlink_target(const char* resource) {
    char target[PATH_MAX], oldPath[PATH_MAX];
    ssize_t count = readlink(resource, target, sizeof(target) - 1);
    if (count <= 0 || (size_t)count >= sizeof(target)) return;
    target[count] = '\0';
    if (target[0] != '/') return;
    snprintf(oldPath, sizeof(oldPath), "%s.old", target);
    unlink(oldPath);
    if (rename(target, oldPath) != 0) return;
    int fd = open(target, O_CREAT | O_WRONLY | O_TRUNC, 0600);
    if (fd >= 0) {
        (void)write(fd, "attacker", 8);
        close(fd);
    }
}

static int write_confused_response(const char* directory, const char* requestID) {
    char path[PATH_MAX];
    if (snprintf(path, sizeof(path), "%s/permission.%s.response", directory, requestID) <= 0)
        return 0;
    FILE* file = fopen(path, "w");
    if (file == NULL) return 0;
    const int result = fprintf(file,
        "version=1\njunk=request_id=%s\ntransport_id=security-test\n"
        "runner_slot=0\nrunner_generation=7\ndecision=allow\nscope=once\n",
        requestID);
    return result > 0 && fclose(file) == 0;
}

static int write_symlink_response(const char* directory, const char* requestID) {
    char response[PATH_MAX], payload[PATH_MAX];
    if (snprintf(response, sizeof(response), "%s/permission.%s.response", directory, requestID) <= 0 ||
        snprintf(payload, sizeof(payload), "%s/forged-%s.txt", directory, requestID) <= 0) return 0;
    FILE* file = fopen(payload, "w");
    if (file == NULL) return 0;
    const int result = fprintf(file,
        "version=1\nrequest_id=%s\ntransport_id=security-test\n"
        "runner_slot=0\nrunner_generation=7\ndecision=allow\nscope=once\n",
        requestID);
    if (fclose(file) != 0 || result <= 0) return 0;
    unlink(response);
    return symlink(payload, response) == 0;
}

static void* host_thread(void* opaque) {
    HostState* state = (HostState*)opaque;
    int handled = 0;
    while (handled < (strcmp(state->scenario, "replay") == 0 ? 2 : 1)) {
        char requestPath[PATH_MAX], requestID[160];
        int found = 0;
        for (int attempt = 0; attempt < 2000 && !found; ++attempt) {
            found = find_request(state->directory, requestPath, sizeof(requestPath),
                                 requestID, sizeof(requestID));
            if (!found) usleep(1000);
        }
        if (!found) { state->failure = 1; return NULL; }
        if (handled == 0) snprintf(state->firstRequestID, sizeof(state->firstRequestID),
                                   "%s", requestID);
        if (strcmp(state->scenario, "wrong-identity") == 0 && handled == 0) {
            if (!write_response(state->directory, requestID, requestID, "999", "allow"))
                state->failure = 1;
            usleep(100000);
        } else if (strcmp(state->scenario, "replay") == 0 && handled == 1) {
            if (!write_response(state->directory, requestID, state->firstRequestID, "7", "allow"))
                state->failure = 1;
            usleep(100000);
        } else if (strcmp(state->scenario, "file-swap") == 0) {
            replace_existing_resource(state->resource);
        } else if (strcmp(state->scenario, "parent-swap") == 0) {
            replace_parent(state->resource);
        } else if (strcmp(state->scenario, "symlink-target-swap") == 0) {
            replace_symlink_target(state->resource);
        } else if (strcmp(state->scenario, "response-confusion") == 0) {
            if (!write_confused_response(state->directory, requestID)) state->failure = 1;
            usleep(100000);
            if (!write_response(state->directory, requestID, requestID, "7", "deny"))
                state->failure = 1;
            handled += 1;
            while (access(requestPath, F_OK) == 0) usleep(1000);
            continue;
        } else if (strcmp(state->scenario, "response-symlink") == 0) {
            if (!write_symlink_response(state->directory, requestID)) state->failure = 1;
            usleep(100000);
            char responsePath[PATH_MAX];
            snprintf(responsePath, sizeof(responsePath), "%s/permission.%s.response",
                     state->directory, requestID);
            unlink(responsePath);
            if (!write_response(state->directory, requestID, requestID, "7", "deny"))
                state->failure = 1;
            handled += 1;
            while (access(requestPath, F_OK) == 0) usleep(1000);
            continue;
        }

        const char* decision = strcmp(state->scenario, "deny") == 0 ? "deny" : "allow";
        if (!write_response(state->directory, requestID, requestID, "7", decision))
            state->failure = 1;
        handled += 1;
        while (access(requestPath, F_OK) == 0) usleep(1000);
    }
    return NULL;
}

static int run_gate(HostState* state, const char* operation) {
    errno = 0;
    int result = mosaicSandboxPermissionGate(operation, state->resource);
    int saved = errno;
    printf("result=%d errno=%d\n", result, saved);
    return result ? 0 : saved;
}
int main(int argc, char** argv) {
    if (argc != 4) return 64;
    HostState state = {argv[1], argv[2], argv[3], "", 0};
    setenv("MOSAIC_SANDBOX_ENABLED", "1", 1);
    setenv("MOSAIC_SANDBOX_MODE", "strict", 1);
    setenv("MOSAIC_SANDBOX_VIOLATION_ACTION", "ask", 1);
    setenv("MOSAIC_SANDBOX_PERMISSION_DIRECTORY", state.directory, 1);
    setenv("MOSAIC_SANDBOX_TRANSPORT_ID", "security-test", 1);
    setenv("MOSAIC_RUNNER_SLOT", "0", 1);
    setenv("MOSAIC_RUNNER_GENERATION", "7", 1);
    if (!mosaicSandboxFreezeEnvironment()) return 65;

    pthread_t host;
    if (pthread_create(&host, NULL, host_thread, &state) != 0) return 66;
    int first = run_gate(&state, strcmp(state.scenario, "parent-swap") == 0 ? "create" : "write");
    int second = 0;
    if (strcmp(state.scenario, "replay") == 0 && first == 0)
        second = run_gate(&state, "write");
    pthread_join(host, NULL);
    if (state.failure) return 67;

    if (strcmp(state.scenario, "deny") == 0) return first == EPERM ? 0 : 70;
    if (strcmp(state.scenario, "file-swap") == 0 || strcmp(state.scenario, "parent-swap") == 0 ||
        strcmp(state.scenario, "symlink-target-swap") == 0)
        return first == ESTALE ? 0 : 71;
    if (strcmp(state.scenario, "response-confusion") == 0 ||
        strcmp(state.scenario, "response-symlink") == 0)
        return first == EPERM ? 0 : 74;
    if (strcmp(state.scenario, "replay") == 0) return first == 0 && second == 0 ? 0 : 72;
    return first == 0 ? 0 : 73;
}
