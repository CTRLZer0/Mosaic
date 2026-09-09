#pragma once

#ifdef __cplusplus
extern "C" {
#endif

#ifndef RTLD_DEFAULT
#define RTLD_DEFAULT ((void*)0)
#endif
#ifndef RTLD_LAZY
#define RTLD_LAZY 1
#endif
#ifndef RTLD_NOW
#define RTLD_NOW 2
#endif
#ifndef RTLD_LOCAL
#define RTLD_LOCAL 4
#endif

void* dlopen(const char* path, int mode);
int dlclose(void* handle);
void* dlsym(void* handle, const char* symbol);
const char* dlerror(void);

#ifdef __cplusplus
}
#endif
