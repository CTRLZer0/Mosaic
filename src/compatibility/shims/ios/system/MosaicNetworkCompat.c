/*
 * Mosaic — libSystem network compatibility surface.
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: native BSD/DNS forwarding with per-guest IP policy enforcement.
 * Changelog:
 * - 2026-08-29: constrain DNS/reverse-DNS so restricted guests cannot leak lookups.
 * - 2026-08-29: interpose connect/bind/datagram destinations without touching data hot paths.
 */
#include <arpa/inet.h>
#include <dlfcn.h>
#include <errno.h>
#include <netdb.h>
#include <limits.h>
#include <stddef.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/uio.h>

#include <mosaic/process/NetworkPolicyC.h>
#include "MosaicSandboxRuntimeConfig.h"

typedef int (*MosaicConnectFn)(int, const struct sockaddr*, socklen_t);
typedef int (*MosaicBindFn)(int, const struct sockaddr*, socklen_t);
typedef ssize_t (*MosaicSendToFn)(int, const void*, size_t, int,
                                  const struct sockaddr*, socklen_t);
typedef ssize_t (*MosaicSendMsgFn)(int, const struct msghdr*, int);
typedef int (*MosaicGetAddrInfoFn)(const char*, const char*,
                                   const struct addrinfo*, struct addrinfo**);
typedef void (*MosaicFreeAddrInfoFn)(struct addrinfo*);
typedef int (*MosaicGetNameInfoFn)(const struct sockaddr*, socklen_t,
                                   char*, socklen_t, char*, socklen_t, int);
typedef struct hostent* (*MosaicGetHostByNameFn)(const char*);
typedef struct hostent* (*MosaicGetHostByName2Fn)(const char*, int);

static void* mosaicNetworkSymbol(const char* name) {
    return dlsym(RTLD_NEXT, name);
}

static int mosaicNetworkDenied(void) {
    errno = EACCES;
    return -1;
}

typedef struct {
    const char* start;
    size_t length;
} MosaicPathComponent;

static size_t mosaicSplitPathComponents(const char* path,
                                        MosaicPathComponent* components,
                                        size_t capacity) {
    size_t count = 0;
    const char* cursor = path;
    while (cursor != NULL && *cursor != '\0') {
        while (*cursor == '/') ++cursor;
        if (*cursor == '\0') break;
        const char* start = cursor;
        while (*cursor != '\0' && *cursor != '/') ++cursor;
        if (count < capacity) {
            components[count].start = start;
            components[count].length = (size_t)(cursor - start);
        }
        ++count;
    }
    return count;
}

static int mosaicBuildRelativeGuestPath(const char* cwdGuest,
                                        const char* targetGuest,
                                        char* output, size_t capacity) {
    MosaicPathComponent cwd[64];
    MosaicPathComponent target[64];
    const size_t cwdCount = mosaicSplitPathComponents(cwdGuest, cwd, 64);
    const size_t targetCount = mosaicSplitPathComponents(targetGuest, target, 64);
    if (cwdCount > 64 || targetCount > 64 || output == NULL || capacity < 2) {
        errno = ENAMETOOLONG;
        return 0;
    }
    size_t common = 0;
    while (common < cwdCount && common < targetCount &&
           cwd[common].length == target[common].length &&
           memcmp(cwd[common].start, target[common].start,
                  cwd[common].length) == 0) {
        ++common;
    }
    size_t used = 0;
    for (size_t index = common; index < cwdCount; ++index) {
        const char* parent = "../";
        if (used + 3 >= capacity) { errno = ENAMETOOLONG; return 0; }
        memcpy(output + used, parent, 3);
        used += 3;
    }
    for (size_t index = common; index < targetCount; ++index) {
        if (used != 0 && output[used - 1] != '/') {
            if (used + 1 >= capacity) { errno = ENAMETOOLONG; return 0; }
            output[used++] = '/';
        }
        if (used + target[index].length >= capacity) {
            errno = ENAMETOOLONG;
            return 0;
        }
        memcpy(output + used, target[index].start, target[index].length);
        used += target[index].length;
    }
    if (used == 0) output[used++] = '.';
    output[used] = '\0';
    return 1;
}

static int mosaicUnixSocketGuestPath(const char* guestPath,
                                     char* output, size_t capacity) {
    if (guestPath == NULL || output == NULL || capacity < 2) {
        errno = EINVAL;
        return 0;
    }
    if (guestPath[0] != '/') {
        const size_t length = strlen(guestPath);
        if (length + 1 > capacity) { errno = ENAMETOOLONG; return 0; }
        memcpy(output, guestPath, length + 1);
        return 1;
    }

    char normalizedGuest[PATH_MAX];
    if (!mosaicNormalizeGuestAbsolute(guestPath, normalizedGuest,
                                      sizeof(normalizedGuest))) {
        return 0;
    }
    char nativeCwd[PATH_MAX];
    MosaicGetcwdFn nativeGetcwd = mosaic_native_getcwd();
    if (nativeGetcwd != NULL && nativeGetcwd(nativeCwd, sizeof(nativeCwd)) != NULL) {
        const char* cwdGuest = mosaicGuestPathFromNative(nativeCwd);
        if (cwdGuest != nativeCwd && cwdGuest != NULL && cwdGuest[0] == '/') {
            if (mosaicBuildRelativeGuestPath(cwdGuest, normalizedGuest,
                                             output, capacity)) {
                return 1;
            }
            if (errno != ENAMETOOLONG) return 0;
        }
    }

    char nativePath[PATH_MAX];
    const char* translated = mosaicTranslatePath(
        normalizedGuest, nativePath, sizeof(nativePath));
    if (translated == NULL) return 0;
    const size_t length = strlen(translated);
    if (length + 1 > capacity) { errno = ENAMETOOLONG; return 0; }
    memcpy(output, translated, length + 1);
    return 1;
}

static const struct sockaddr* mosaicTranslateUnixSocketAddress(
    const struct sockaddr* address, socklen_t length,
    struct sockaddr_un* storage, socklen_t* translatedLength) {
    if (translatedLength != NULL) *translatedLength = length;
    if (address == NULL || address->sa_family != AF_UNIX || storage == NULL) {
        return address;
    }
    const size_t prefix = offsetof(struct sockaddr_un, sun_path);
    if ((size_t)length <= prefix) return address;
    const struct sockaddr_un* source = (const struct sockaddr_un*)address;
    const size_t available = (size_t)length - prefix;
    const size_t guestLength = strnlen(source->sun_path, available);
    if (guestLength == 0 || source->sun_path[0] == '\0') return address;
    char guestPath[sizeof(source->sun_path) + 1];
    if (guestLength >= sizeof(guestPath)) { errno = ENAMETOOLONG; return NULL; }
    memcpy(guestPath, source->sun_path, guestLength);
    guestPath[guestLength] = '\0';

    char mapped[sizeof(storage->sun_path)];
    if (!mosaicUnixSocketGuestPath(guestPath, mapped, sizeof(mapped))) return NULL;
    const size_t mappedLength = strlen(mapped);
    const size_t sockaddrLength = prefix + mappedLength + 1;
    if (mappedLength + 1 > sizeof(storage->sun_path) ||
        sockaddrLength > sizeof(*storage)) {
        errno = ENAMETOOLONG;
        return NULL;
    }
    memset(storage, 0, sizeof(*storage));
#if defined(__APPLE__)
    storage->sun_len = (uint8_t)sockaddrLength;
#endif
    storage->sun_family = AF_UNIX;
    memcpy(storage->sun_path, mapped, mappedLength + 1);
    if (translatedLength != NULL) *translatedLength = (socklen_t)sockaddrLength;
    return (const struct sockaddr*)storage;
}

static int mosaicHostnameIsLocalLiteral(const char* node, int access) {
    if (node == NULL || node[0] == '\0') return 1;
    if (strcasecmp(node, "localhost") == 0 || strcasecmp(node, "localhost.") == 0)
        return access >= MOSAIC_NETWORK_ACCESS_LOOPBACK;

    struct sockaddr_in v4 = {0};
    v4.sin_family = AF_INET;
    if (inet_pton(AF_INET, node, &v4.sin_addr) == 1) {
        return mosaic_network_sockaddr_allowed_for_access(
            access, (const struct sockaddr*)&v4, sizeof(v4), 0);
    }
    struct sockaddr_in6 v6 = {0};
    v6.sin6_family = AF_INET6;
    if (inet_pton(AF_INET6, node, &v6.sin6_addr) == 1) {
        return mosaic_network_sockaddr_allowed_for_access(
            access, (const struct sockaddr*)&v6, sizeof(v6), 0);
    }
    return -1; // hostname, not a numeric literal
}

static int mosaicHostnameResolutionAllowed(const char* node, int access) {
    if (node == NULL || node[0] == '\0') return 1; // AI_PASSIVE / wildcard construction, no lookup.
    if (access == MOSAIC_NETWORK_ACCESS_INTERNET) return 1;

    const int literal = mosaicHostnameIsLocalLiteral(node, access);
    if (literal >= 0) return literal;
    if (access == MOSAIC_NETWORK_ACCESS_NONE || access == MOSAIC_NETWORK_ACCESS_LOOPBACK)
        return 0;

    // Local-only guests may resolve Bonjour names and simple LAN hostnames, but
    // never dotted public DNS names. connect/sendto still validate the resolved
    // address, so an unusual local resolver mapping cannot escape the LAN policy.
    const size_t length = strlen(node);
    if (length >= 6 && strcasecmp(node + length - 6, ".local") == 0) return 1;
    return strchr(node, '.') == NULL;
}

__attribute__((used, visibility("default")))
int getaddrinfo(const char* node, const char* service, const struct addrinfo* hints,
                struct addrinfo** result) {
    const int access = mosaic_network_access_from_string(mosaicSandboxConfigValue("MOSAIC_NETWORK_ACCESS"));
    if (!mosaicHostnameResolutionAllowed(node, access)) {
        if (result != NULL) *result = NULL;
        return EAI_NONAME;
    }
    MosaicGetAddrInfoFn nativeGetAddrInfo =
        (MosaicGetAddrInfoFn)mosaicNetworkSymbol("getaddrinfo");
    if (nativeGetAddrInfo == NULL) {
        if (result != NULL) *result = NULL;
        return EAI_SYSTEM;
    }
    return nativeGetAddrInfo(node, service, hints, result);
}

__attribute__((used, visibility("default")))
void freeaddrinfo(struct addrinfo* result) {
    MosaicFreeAddrInfoFn nativeFreeAddrInfo =
        (MosaicFreeAddrInfoFn)mosaicNetworkSymbol("freeaddrinfo");
    if (nativeFreeAddrInfo != NULL) nativeFreeAddrInfo(result);
}

__attribute__((used, visibility("default")))
int getnameinfo(const struct sockaddr* address, socklen_t length,
                char* host, socklen_t hostLength, char* service,
                socklen_t serviceLength, int flags) {
    const int access = mosaic_network_access_from_string(mosaicSandboxConfigValue("MOSAIC_NETWORK_ACCESS"));
    if (!mosaic_network_sockaddr_allowed_for_access(access, address, length, 0)) {
        return EAI_NONAME;
    }
    // Restricted guests may format an allowed address, but must not trigger
    // reverse DNS. Internet-enabled guests retain the exact native semantics.
    if (access != MOSAIC_NETWORK_ACCESS_INTERNET) flags |= NI_NUMERICHOST;
    MosaicGetNameInfoFn nativeGetNameInfo =
        (MosaicGetNameInfoFn)mosaicNetworkSymbol("getnameinfo");
    return nativeGetNameInfo != NULL
        ? nativeGetNameInfo(address, length, host, hostLength,
                            service, serviceLength, flags)
        : EAI_SYSTEM;
}

__attribute__((used, visibility("default")))
struct hostent* gethostbyname(const char* name) {
    const int access = mosaic_network_access_from_string(mosaicSandboxConfigValue("MOSAIC_NETWORK_ACCESS"));
    if (!mosaicHostnameResolutionAllowed(name, access)) {
        h_errno = HOST_NOT_FOUND;
        return NULL;
    }
    MosaicGetHostByNameFn nativeGetHostByName =
        (MosaicGetHostByNameFn)mosaicNetworkSymbol("gethostbyname");
    if (nativeGetHostByName == NULL) {
        h_errno = NO_RECOVERY;
        return NULL;
    }
    return nativeGetHostByName(name);
}

__attribute__((used, visibility("default")))
struct hostent* gethostbyname2(const char* name, int family) {
    const int access = mosaic_network_access_from_string(mosaicSandboxConfigValue("MOSAIC_NETWORK_ACCESS"));
    if (!mosaicHostnameResolutionAllowed(name, access)) {
        h_errno = HOST_NOT_FOUND;
        return NULL;
    }
    MosaicGetHostByName2Fn nativeGetHostByName2 =
        (MosaicGetHostByName2Fn)mosaicNetworkSymbol("gethostbyname2");
    if (nativeGetHostByName2 == NULL) {
        h_errno = NO_RECOVERY;
        return NULL;
    }
    return nativeGetHostByName2(name, family);
}

__attribute__((used, visibility("default")))
int connect(int socketFD, const struct sockaddr* address, socklen_t length) {
    if (!mosaic_network_sockaddr_allowed(address, length, 0)) return mosaicNetworkDenied();
    MosaicConnectFn nativeConnect = (MosaicConnectFn)mosaicNetworkSymbol("connect");
    if (nativeConnect == NULL) { errno = ENOSYS; return -1; }
    struct sockaddr_un unixAddress;
    socklen_t actualLength = length;
    const struct sockaddr* actual = mosaicTranslateUnixSocketAddress(
        address, length, &unixAddress, &actualLength);
    return actual != NULL ? nativeConnect(socketFD, actual, actualLength) : -1;
}

__attribute__((used, visibility("default")))
int bind(int socketFD, const struct sockaddr* address, socklen_t length) {
    if (!mosaic_network_sockaddr_allowed(address, length, 1)) return mosaicNetworkDenied();
    MosaicBindFn nativeBind = (MosaicBindFn)mosaicNetworkSymbol("bind");
    if (nativeBind == NULL) { errno = ENOSYS; return -1; }
    struct sockaddr_un unixAddress;
    socklen_t actualLength = length;
    const struct sockaddr* actual = mosaicTranslateUnixSocketAddress(
        address, length, &unixAddress, &actualLength);
    return actual != NULL ? nativeBind(socketFD, actual, actualLength) : -1;
}

__attribute__((used, visibility("default")))
ssize_t sendto(int socketFD, const void* bytes, size_t length, int flags,
               const struct sockaddr* destination, socklen_t destinationLength) {
    if (destination != NULL &&
        !mosaic_network_sockaddr_allowed(destination, destinationLength, 0)) {
        errno = EACCES;
        return -1;
    }
    MosaicSendToFn nativeSendTo = (MosaicSendToFn)mosaicNetworkSymbol("sendto");
    if (nativeSendTo == NULL) { errno = ENOSYS; return -1; }
    struct sockaddr_un unixAddress;
    socklen_t actualLength = destinationLength;
    const struct sockaddr* actual = mosaicTranslateUnixSocketAddress(
        destination, destinationLength, &unixAddress, &actualLength);
    if (destination != NULL && actual == NULL) return -1;
    return nativeSendTo(socketFD, bytes, length, flags, actual, actualLength);
}

__attribute__((used, visibility("default")))
ssize_t sendmsg(int socketFD, const struct msghdr* message, int flags) {
    if (message != NULL && message->msg_name != NULL && message->msg_namelen > 0 &&
        !mosaic_network_sockaddr_allowed((const struct sockaddr*)message->msg_name,
                                         message->msg_namelen, 0)) {
        errno = EACCES;
        return -1;
    }
    MosaicSendMsgFn nativeSendMsg = (MosaicSendMsgFn)mosaicNetworkSymbol("sendmsg");
    if (nativeSendMsg == NULL) { errno = ENOSYS; return -1; }
    if (message == NULL || message->msg_name == NULL || message->msg_namelen == 0)
        return nativeSendMsg(socketFD, message, flags);
    struct sockaddr_un unixAddress;
    socklen_t actualLength = message->msg_namelen;
    const struct sockaddr* actual = mosaicTranslateUnixSocketAddress(
        (const struct sockaddr*)message->msg_name, message->msg_namelen,
        &unixAddress, &actualLength);
    if (actual == NULL) return -1;
    if (actual == (const struct sockaddr*)message->msg_name)
        return nativeSendMsg(socketFD, message, flags);
    struct msghdr translated = *message;
    translated.msg_name = (void*)actual;
    translated.msg_namelen = actualLength;
    return nativeSendMsg(socketFD, &translated, flags);
}

#if defined(__APPLE__)
typedef int (*MosaicConnectXFn)(int, const sa_endpoints_t*, sae_associd_t,
                                unsigned int, const struct iovec*, unsigned int,
                                size_t*, sae_connid_t*);

__attribute__((used, visibility("default")))
int connectx(int socketFD, const sa_endpoints_t* endpoints, sae_associd_t association,
             unsigned int flags, const struct iovec* iov, unsigned int iovCount,
             size_t* bytesWritten, sae_connid_t* connectionID) {
    if (endpoints != NULL && endpoints->sae_dstaddr != NULL &&
        !mosaic_network_sockaddr_allowed(endpoints->sae_dstaddr,
                                         endpoints->sae_dstaddrlen, 0)) {
        return mosaicNetworkDenied();
    }
    MosaicConnectXFn nativeConnectX = (MosaicConnectXFn)mosaicNetworkSymbol("connectx");
    if (nativeConnectX == NULL) {
        errno = ENOSYS;
        return -1;
    }
    return nativeConnectX(socketFD, endpoints, association, flags, iov, iovCount,
                          bytesWritten, connectionID);
}
#endif
