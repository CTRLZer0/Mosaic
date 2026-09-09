#pragma once

#include <unistd.h>
#include <string.h>

struct group {
    char* gr_name;
    gid_t gr_gid;
};

#ifdef __cplusplus
inline struct group* getgrgid(gid_t) {
    static char name[] = "users";
    static struct group entry{name, 0};
    return &entry;
}
#endif
