#include <AOT32MemoryArena.h>
#include <Legacy32SocketTable.h>

#include <cassert>
#include <cerrno>
#include <iostream>

#include <sys/socket.h>

int main() {
    using namespace mosaic::legacy32;

    AOT32MemoryArena memory;
    Legacy32SocketTable sockets(memory);
    int32_t guest = -1;
    auto status = sockets.create(AF_INET, SOCK_STREAM, 0, guest);
    assert(status);
    assert(guest >= 0 && sockets.owns(guest));

    int32_t result = 0;
    status = sockets.setOption(guest, SOL_SOCKET, SO_KEEPALIVE, 0, 0, result);
    assert(status);
    assert(result == 0 || (result == -1 && sockets.lastErrno() != 0));

    status = sockets.close(guest, result);
    assert(status && result == 0 && !sockets.owns(guest));
    std::cout << "Legacy32 socket security contracts passed\n";
    return 0;
}
