/*
 * Mosaic — ARM32 guest stdio bridge.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <Legacy32GuestStdio.h>

#include <AOT32MemoryArena.h>
#include <Darwin32Syscall.h>
#include <Legacy32GuestHeap.h>

#include <array>
#include <cerrno>
#include <cstring>
#include <limits>
#include <string>
#include <vector>

namespace mosaic::legacy32 {
namespace {
constexpr size_t kMaxIO = 16U * 1024U * 1024U;
constexpr size_t kMaxPath = 4096U;
constexpr size_t kMaxString = 1024U * 1024U;

core::Status invalid(std::string_view m) {
    return core::Status::error(core::StatusCode::InvalidArgument, m);
}

bool modeFlags(std::string_view mode, uint32_t& flags) {
    flags = 0;
    if (mode.empty()) return false;
    const bool plus = mode.find('+') != std::string_view::npos;
    switch (mode.front()) {
        case 'r': flags = plus ? 2U : 0U; break;
        case 'w': flags = (plus ? 2U : 1U) | 0x200U | 0x400U; break;
        case 'a': flags = (plus ? 2U : 1U) | 0x200U | 0x8U; break;
        default: return false;
    }
    return true;
}
}

Legacy32GuestStdio::~Legacy32GuestStdio() {
    for (const auto& [handle, stream] : streams_) {
        (void)handle;
        int ignored = 0;
        (void)files_.closeFile(stream.guestFd, ignored);
    }
}

bool Legacy32GuestStdio::handles(std::string_view symbol) const {
    return symbol == "fopen" || symbol == "fclose" || symbol == "fread" ||
           symbol == "fwrite" || symbol == "fflush" || symbol == "fileno" ||
           symbol == "fputs" || symbol == "fputc" || symbol == "feof" ||
           symbol == "ferror" || symbol == "clearerr" || symbol == "setbuf" ||
           symbol == "setvbuf" || symbol == "fgets" || symbol == "fseek" ||
           symbol == "ftell";
}

Legacy32GuestStdio::Stream* Legacy32GuestStdio::stream(uint32_t handle) {
    auto it = streams_.find(handle);
    return it == streams_.end() ? nullptr : &it->second;
}

core::Status Legacy32GuestStdio::writeText(uint32_t handle, std::string_view text,
                                            size_t& transferred, int& errorNumber) {
    transferred = 0U;
    errorNumber = 0;
    Stream* current = stream(handle);
    if (current == nullptr) {
        errorNumber = EBADF;
        return core::Status::ok();
    }
    if (text.size() > kMaxIO)
        return invalid("Legacy32 formatted stream write exceeds limit");
    const auto bytes = std::span<const uint8_t>(
        reinterpret_cast<const uint8_t*>(text.data()), text.size());
    auto status = files_.writeFile(current->guestFd, bytes, transferred, errorNumber);
    if (!status) return status;
    if (errorNumber != 0) current->error = true;
    return core::Status::ok();
}

core::Status Legacy32GuestStdio::ensureStandardStream(int guestFd, uint32_t& handle) {
    handle = 0U;
    if (guestFd < 0 || guestFd > 2)
        return invalid("Legacy32 standard stream requires guest fd 0, 1, or 2");

    for (const auto& [existingHandle, current] : streams_) {
        if (current.guestFd == guestFd) {
            handle = existingHandle;
            return core::Status::ok();
        }
    }

    auto status = heap_.allocate(16U, handle);
    if (!status)
        return status;
    std::array<uint8_t, 16> zero{};
    status = memory_.write(handle, zero);
    if (!status) {
        (void)heap_.deallocate(handle);
        handle = 0U;
        return status;
    }
    streams_.emplace(handle, Stream{guestFd, false, false});
    return core::Status::ok();
}

core::Status Legacy32GuestStdio::open(Arm32State& state) {
    std::string path, mode;
    auto status = memory_.readCString(state.r[0], kMaxPath, path);
    if (!status) { state.r[0] = 0; return status; }
    status = memory_.readCString(state.r[1], 32, mode);
    if (!status) { state.r[0] = 0; return status; }
    uint32_t flags = 0;
    if (!modeFlags(mode, flags)) { state.r[0] = 0; return core::Status::ok(); }
    int fd = -1, error = 0;
    status = files_.openFile(path, flags, 0666U, fd, error);
    if (!status || error != 0) { state.r[0] = 0; return status; }
    uint32_t handle = 0;
    status = heap_.allocate(16, handle);
    if (!status) { int ignored=0; (void)files_.closeFile(fd, ignored); state.r[0]=0; return status; }
    std::array<uint8_t,16> zero{};
    status = memory_.write(handle, zero);
    if (!status) { int ignored=0; (void)files_.closeFile(fd, ignored); (void)heap_.deallocate(handle); state.r[0]=0; return status; }
    streams_.emplace(handle, Stream{fd,false,false});
    state.r[0] = handle;
    return core::Status::ok();
}

core::Status Legacy32GuestStdio::close(Arm32State& state) {
    const uint32_t handle = state.r[0];
    auto it = streams_.find(handle);
    if (it == streams_.end()) { state.r[0] = static_cast<uint32_t>(-1); return core::Status::ok(); }
    int error = 0;
    auto status = files_.closeFile(it->second.guestFd, error);
    streams_.erase(it);
    (void)heap_.deallocate(handle);
    state.r[0] = error == 0 ? 0U : static_cast<uint32_t>(-1);
    return status;
}

core::Status Legacy32GuestStdio::read(Arm32State& state) {
    const uint32_t ptr=state.r[0], size=state.r[1], count=state.r[2];
    Stream* s=stream(state.r[3]);
    if (!s) { state.r[0]=0; return core::Status::ok(); }
    const uint64_t total=uint64_t(size)*count;
    if ((size != 0 && total / size != count) || total > kMaxIO) return invalid("Legacy32 fread size exceeds limit");
    if (total==0) { state.r[0]=0; return core::Status::ok(); }
    auto status=memory_.validate(ptr, static_cast<size_t>(total), MemoryAccess::Write);
    if (!status) return status;
    std::vector<uint8_t> bytes(static_cast<size_t>(total)); size_t transferred=0; int error=0;
    status=files_.readFile(s->guestFd, bytes, transferred, error); if(!status) return status;
    if(error){s->error=true; state.r[0]=0; return core::Status::ok();}
    if(transferred<total)s->eof=true;
    if(transferred){ status=memory_.write(ptr,std::span<const uint8_t>(bytes.data(),transferred)); if(!status)return status; }
    state.r[0]=size==0?0:static_cast<uint32_t>(transferred/size); return core::Status::ok();
}

core::Status Legacy32GuestStdio::readLine(Arm32State& state) {
    const uint32_t destination = state.r[0];
    const int32_t requested = static_cast<int32_t>(state.r[1]);
    Stream* current = stream(state.r[2]);
    if (current == nullptr || requested <= 0) {
        state.r[0] = 0U;
        return core::Status::ok();
    }
    if (static_cast<uint32_t>(requested) > kMaxIO)
        return invalid("Legacy32 fgets size exceeds limit");
    std::vector<uint8_t> bytes;
    bytes.reserve(static_cast<size_t>(requested));
    while (bytes.size() + 1U < static_cast<size_t>(requested)) {
        uint8_t byte = 0U;
        size_t transferred = 0U;
        int error = 0;
        auto status = files_.readFile(current->guestFd, std::span<uint8_t>(&byte, 1U),
                                      transferred, error);
        if (!status) return status;
        if (error != 0) {
            current->error = true;
            if (bytes.empty()) state.r[0] = 0U;
            break;
        }
        if (transferred == 0U) {
            current->eof = true;
            break;
        }
        bytes.push_back(byte);
        if (byte == '\n') break;
    }
    if (bytes.empty() && current->eof) {
        state.r[0] = 0U;
        return core::Status::ok();
    }
    bytes.push_back(0U);
    auto status = memory_.validate(destination, bytes.size(), MemoryAccess::Write);
    if (!status) return status;
    status = memory_.write(destination, bytes);
    if (!status) return status;
    state.r[0] = destination;
    return core::Status::ok();
}

core::Status Legacy32GuestStdio::write(Arm32State& state) {
    const uint32_t ptr=state.r[0], size=state.r[1], count=state.r[2];
    Stream* s=stream(state.r[3]);
    if (!s) { state.r[0]=0; return core::Status::ok(); }
    const uint64_t total=uint64_t(size)*count;
    if ((size != 0 && total / size != count) || total > kMaxIO) return invalid("Legacy32 fwrite size exceeds limit");
    if(total==0){state.r[0]=0;return core::Status::ok();}
    auto status=memory_.validate(ptr,static_cast<size_t>(total),MemoryAccess::Read); if(!status)return status;
    std::vector<uint8_t> bytes(static_cast<size_t>(total)); status=memory_.read(ptr,bytes); if(!status)return status;
    size_t transferred=0;int error=0;status=files_.writeFile(s->guestFd,bytes,transferred,error);if(!status)return status;
    if(error){s->error=true;state.r[0]=0;return core::Status::ok();}
    state.r[0]=size==0?0:static_cast<uint32_t>(transferred/size);return core::Status::ok();
}

core::Status Legacy32GuestStdio::seek(Arm32State& state) {
    Stream* current = stream(state.r[0]);
    if (current == nullptr) {
        state.r[0] = static_cast<uint32_t>(-1);
        return core::Status::ok();
    }
    int64_t position = -1;
    int error = 0;
    auto status = files_.seekFile(current->guestFd, static_cast<int32_t>(state.r[1]),
                                  static_cast<int32_t>(state.r[2]), position, error);
    if (!status) return status;
    if (error != 0) {
        current->error = true;
        state.r[0] = static_cast<uint32_t>(-1);
    } else {
        current->eof = false;
        state.r[0] = 0U;
    }
    return core::Status::ok();
}

core::Status Legacy32GuestStdio::tell(Arm32State& state) {
    Stream* current = stream(state.r[0]);
    if (current == nullptr) {
        state.r[0] = static_cast<uint32_t>(-1);
        return core::Status::ok();
    }
    int64_t position = -1;
    int error = 0;
    auto status = files_.seekFile(current->guestFd, 0, SEEK_CUR, position, error);
    if (!status) return status;
    if (error != 0 || position < 0 || position > std::numeric_limits<int32_t>::max()) {
        if (error != 0) current->error = true;
        state.r[0] = static_cast<uint32_t>(-1);
    } else {
        state.r[0] = static_cast<uint32_t>(position);
    }
    return core::Status::ok();
}

core::Status Legacy32GuestStdio::putString(Arm32State& state) {
    std::string text; auto status=memory_.readCString(state.r[0],kMaxString,text); if(!status)return status;
    Stream* s=stream(state.r[1]); if(!s){state.r[0]=static_cast<uint32_t>(-1);return core::Status::ok();}
    size_t n=0;int e=0;status=files_.writeFile(s->guestFd,std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(text.data()),text.size()),n,e);
    if(e||n!=text.size()){s->error=true;state.r[0]=static_cast<uint32_t>(-1);}else state.r[0]=0;return status;
}

core::Status Legacy32GuestStdio::putCharacter(Arm32State& state) {
    Stream* s=stream(state.r[1]); if(!s){state.r[0]=static_cast<uint32_t>(-1);return core::Status::ok();}
    const uint8_t c=static_cast<uint8_t>(state.r[0]);size_t n=0;int e=0;auto status=files_.writeFile(s->guestFd,std::span<const uint8_t>(&c,1),n,e);
    if(e||n!=1){s->error=true;state.r[0]=static_cast<uint32_t>(-1);}else state.r[0]=c;return status;
}

core::Status Legacy32GuestStdio::invoke(std::string_view symbol, Arm32State& state) {
    if (symbol == "fopen") return open(state);
    if (symbol == "fclose") return close(state);
    if (symbol == "fread") return read(state);
    if (symbol == "fgets") return readLine(state);
    if (symbol == "fwrite") return write(state);
    if (symbol == "fseek") return seek(state);
    if (symbol == "ftell") return tell(state);
    if (symbol == "fputs") return putString(state);
    if (symbol == "fputc") return putCharacter(state);

    Stream* current = stream(state.r[0]);
    if (symbol == "fflush") {
        state.r[0] = current != nullptr || state.r[0] == 0U ? 0U : static_cast<uint32_t>(-1);
        return core::Status::ok();
    }
    if (symbol == "fileno") {
        state.r[0] = current != nullptr ? static_cast<uint32_t>(current->guestFd)
                                         : static_cast<uint32_t>(-1);
        return core::Status::ok();
    }
    if (symbol == "feof") {
        state.r[0] = current != nullptr && current->eof ? 1U : 0U;
        return core::Status::ok();
    }
    if (symbol == "ferror") {
        state.r[0] = current != nullptr && current->error ? 1U : 0U;
        return core::Status::ok();
    }
    if (symbol == "clearerr") {
        if (current != nullptr) {
            current->eof = false;
            current->error = false;
        }
        return core::Status::ok();
    }
    if (symbol == "setbuf") {
        // Mosaic streams are intentionally unbuffered: reads and writes already
        // pass through the guest descriptor service. Buffer selection therefore
        // has no observable effect on data ordering or flush semantics.
        return current != nullptr ? core::Status::ok()
                                  : invalid("setbuf received an unknown guest stream");
    }
    if (symbol == "setvbuf") {
        // setvbuf returns zero on success. The requested buffering policy is a
        // performance hint; Mosaic preserves stream semantics without adopting
        // a host FILE* or exposing host buffering state.
        state.r[0] = current != nullptr ? 0U : static_cast<uint32_t>(-1);
        return core::Status::ok();
    }
    return invalid("Legacy32 stdio received an unknown operation");
}
}  // namespace mosaic::legacy32
