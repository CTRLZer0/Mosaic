/* Mosaic runtime socket compatibility probe. */
#include <arpa/inet.h>
#include <errno.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <sys/event.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

static int fail(const char* stage) {
    fprintf(stderr, "SOCKET_PROBE_FAIL %s errno=%d %s\n", stage, errno, strerror(errno));
    return 1;
}

static int exchange(int left, int right) {
    const char ping[] = "ping";
    char buffer[8] = {0};
    if (write(left, ping, sizeof(ping)) != (ssize_t)sizeof(ping)) return fail("write");
    if (read(right, buffer, sizeof(ping)) != (ssize_t)sizeof(ping)) return fail("read");
    if (memcmp(buffer, ping, sizeof(ping)) != 0) return fail("payload");
    return 0;
}
static int test_socketpair(void) {
    int pair[2] = {-1, -1};
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, pair) != 0) return fail("socketpair");
    int rc = exchange(pair[0], pair[1]);
    close(pair[0]); close(pair[1]);
    if (rc == 0) puts("SOCKETPAIR_OK");
    return rc;
}

static int test_kqueue(void) {
    int pair[2] = {-1, -1};
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, pair) != 0) return fail("kqueue-socketpair");
    int queue = kqueue();
    if (queue < 0) return fail("kqueue");
    struct kevent change;
    EV_SET(&change, pair[1], EVFILT_READ, EV_ADD | EV_ENABLE, 0, 0, NULL);
    if (kevent(queue, &change, 1, NULL, 0, NULL) != 0) return fail("kevent-add");
    if (write(pair[0], "x", 1) != 1) return fail("kevent-write");
    struct timespec timeout = {1, 0};
    struct kevent event;
    int count = kevent(queue, NULL, 0, &event, 1, &timeout);
    close(queue); close(pair[0]); close(pair[1]);
    if (count != 1 || event.filter != EVFILT_READ) return fail("kevent-wait");
    puts("KQUEUE_OK");
    return 0;
}
static int test_unix_path(void) {
    const char* path = "/tmp/mosaic-socket-probe.sock";
    unlink(path);
    int server = socket(AF_UNIX, SOCK_STREAM, 0);
    if (server < 0) return fail("unix-socket-server");
    struct sockaddr_un address;
    memset(&address, 0, sizeof(address));
    address.sun_family = AF_UNIX;
    snprintf(address.sun_path, sizeof(address.sun_path), "%s", path);
#if defined(__APPLE__)
    address.sun_len = SUN_LEN(&address);
#endif
    socklen_t length = (socklen_t)SUN_LEN(&address);
    if (bind(server, (struct sockaddr*)&address, length) != 0) return fail("unix-bind");
    if (listen(server, 2) != 0) return fail("unix-listen");
    int client = socket(AF_UNIX, SOCK_STREAM, 0);
    if (client < 0) return fail("unix-socket-client");
    if (connect(client, (struct sockaddr*)&address, length) != 0) return fail("unix-connect");
    int accepted = accept(server, NULL, NULL);
    if (accepted < 0) return fail("unix-accept");
    int rc = exchange(client, accepted);
    close(accepted); close(client); close(server); unlink(path);
    if (rc == 0) puts("AF_UNIX_PATH_OK");
    return rc;
}
static int test_loopback(void) {
    int server = socket(AF_INET, SOCK_STREAM, 0);
    if (server < 0) return fail("tcp-server");
    struct sockaddr_in address;
    memset(&address, 0, sizeof(address));
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    address.sin_port = 0;
    if (bind(server, (struct sockaddr*)&address, sizeof(address)) != 0) return fail("tcp-bind");
    if (listen(server, 2) != 0) return fail("tcp-listen");
    socklen_t length = sizeof(address);
    if (getsockname(server, (struct sockaddr*)&address, &length) != 0) return fail("tcp-getsockname");
    int client = socket(AF_INET, SOCK_STREAM, 0);
    if (client < 0) return fail("tcp-client");
    if (connect(client, (struct sockaddr*)&address, sizeof(address)) != 0) return fail("tcp-connect");
    int accepted = accept(server, NULL, NULL);
    if (accepted < 0) return fail("tcp-accept");
    struct pollfd descriptor = {accepted, POLLIN, 0};
    if (write(client, "p", 1) != 1) return fail("tcp-write");
    if (poll(&descriptor, 1, 1000) != 1 || !(descriptor.revents & POLLIN)) return fail("tcp-poll");
    char byte = 0;
    if (read(accepted, &byte, 1) != 1 || byte != 'p') return fail("tcp-read");
    close(accepted); close(client); close(server);
    puts("LOOPBACK_TCP_OK");
    return 0;
}
int main(void) {
    if (test_socketpair() != 0) return 1;
    if (test_kqueue() != 0) return 1;
    if (test_unix_path() != 0) return 1;
    if (test_loopback() != 0) return 1;
    puts("SOCKET_COMPAT_OK");
    return 0;
}
