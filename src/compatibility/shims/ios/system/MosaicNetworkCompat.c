/*
 * Mosaic — libSystem network compatibility surface.
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: native BSD socket forwarding with per-guest IP policy enforcement.
 * Changelog:
 * - 2026-08-29: interpose connect/bind/datagram destinations without touching data hot paths.
 */
#include <dlfcn.h>
#include <errno.h>
#include <stddef.h>
#include <sys/socket.h>
#include <sys/uio.h>

#include <mosaic/process/NetworkPolicyC.h>

typedef int (*MosaicConnectFn)(int, const struct sockaddr*, socklen_t);
typedef int (*MosaicBindFn)(int, const struct sockaddr*, socklen_t);
typedef ssize_t (*MosaicSendToFn)(int, const void*, size_t, int,
                                  const struct sockaddr*, socklen_t);
typedef ssize_t (*MosaicSendMsgFn)(int, const struct msghdr*, int);

static void* mosaicNetworkSymbol(const char* name) {
    return dlsym(RTLD_NEXT, name);
}

static int mosaicNetworkDenied(void) {
    errno = EACCES;
    return -1;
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
