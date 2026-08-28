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
#include <stddef.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/uio.h>

#include <mosaic/process/NetworkPolicyC.h>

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
    const int access = mosaic_network_access_from_string(getenv("MOSAIC_NETWORK_ACCESS"));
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
    const int access = mosaic_network_access_from_string(getenv("MOSAIC_NETWORK_ACCESS"));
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
    const int access = mosaic_network_access_from_string(getenv("MOSAIC_NETWORK_ACCESS"));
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
    const int access = mosaic_network_access_from_string(getenv("MOSAIC_NETWORK_ACCESS"));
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
    if (!mosaic_network_sockaddr_allowed(address, length, 0)) {
        return mosaicNetworkDenied();
    }
    MosaicConnectFn nativeConnect = (MosaicConnectFn)mosaicNetworkSymbol("connect");
    if (nativeConnect == NULL) {
        errno = ENOSYS;
        return -1;
    }
    return nativeConnect(socketFD, address, length);
}

__attribute__((used, visibility("default")))
int bind(int socketFD, const struct sockaddr* address, socklen_t length) {
    if (!mosaic_network_sockaddr_allowed(address, length, 1)) {
        return mosaicNetworkDenied();
    }
    MosaicBindFn nativeBind = (MosaicBindFn)mosaicNetworkSymbol("bind");
    if (nativeBind == NULL) {
        errno = ENOSYS;
        return -1;
    }
    return nativeBind(socketFD, address, length);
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
    if (nativeSendTo == NULL) {
        errno = ENOSYS;
        return -1;
    }
    return nativeSendTo(socketFD, bytes, length, flags, destination, destinationLength);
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
    if (nativeSendMsg == NULL) {
        errno = ENOSYS;
        return -1;
    }
    return nativeSendMsg(socketFD, message, flags);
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
