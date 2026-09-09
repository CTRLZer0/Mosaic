#pragma once

#include <direct.h>
#include <io.h>
#include <process.h>
#include <stdlib.h>

#ifndef MOSAIC_PID_T_DEFINED
#define MOSAIC_PID_T_DEFINED
typedef int pid_t;
#endif
typedef int uid_t;
typedef int gid_t;

#ifdef __cplusplus
inline uid_t getuid() {
    return 0;
}
inline gid_t getgid() {
    return 0;
}
inline int setenv(const char* name, const char* value, int) {
    if (name == nullptr) return -1;
    return _putenv_s(name, value != nullptr ? value : "") == 0 ? 0 : -1;
}
inline int unsetenv(const char* name) {
    if (name == nullptr) return -1;
    return _putenv_s(name, "") == 0 ? 0 : -1;
}
inline int chdir(const char* path) {
    return _chdir(path);
}
#else
#define getpid _getpid
#define getuid() 0
#define getgid() 0
#define chdir _chdir
#endif
