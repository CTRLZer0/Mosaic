#pragma once

#include <unistd.h>

struct passwd {
    char* pw_name;
    uid_t pw_uid;
    gid_t pw_gid;
};

#ifdef __cplusplus
inline struct passwd* getpwuid(uid_t) {
    static char name[] = "user";
    static struct passwd entry{name, 0, 0};
    return &entry;
}
#endif
