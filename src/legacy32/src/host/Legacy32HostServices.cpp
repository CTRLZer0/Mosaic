#include "Legacy32HostServices.h"

#include <algorithm>
#include <cerrno>
#include <limits>
#include <span>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <TlHelp32.h>
#include <fcntl.h>
#include <io.h>
#include <process.h>
#include <sys/stat.h>
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include <sys/mman.h>
#if defined(__linux__)
#include <sys/random.h>
#endif
#endif

namespace mosaic::legacy32::host {
namespace {
core::Status ioError(const char* message) {
    return core::Status::error(core::StatusCode::InternalError, message);
}

#if defined(_WIN32)
int openFlags(const OpenOptions& options) {
    int flags = _O_BINARY | _O_NOINHERIT;
    switch (options.access) {
        case OpenAccess::ReadOnly: flags |= _O_RDONLY; break;
        case OpenAccess::WriteOnly: flags |= _O_WRONLY; break;
        case OpenAccess::ReadWrite: flags |= _O_RDWR; break;
    }
    if (options.append) flags |= _O_APPEND;
    if (options.create) flags |= _O_CREAT;
    if (options.truncate) flags |= _O_TRUNC;
    if (options.exclusive) flags |= _O_EXCL;
    return flags;
}
#else
int openFlags(const OpenOptions& options) {
    int flags = 0;
    switch (options.access) {
        case OpenAccess::ReadOnly: flags |= O_RDONLY; break;
        case OpenAccess::WriteOnly: flags |= O_WRONLY; break;
        case OpenAccess::ReadWrite: flags |= O_RDWR; break;
    }
    if (options.nonBlocking) flags |= O_NONBLOCK;
    if (options.append) flags |= O_APPEND;
    if (options.create) flags |= O_CREAT;
    if (options.truncate) flags |= O_TRUNC;
    if (options.exclusive) flags |= O_EXCL;
#ifdef O_NOFOLLOW
    if (options.noFollow) flags |= O_NOFOLLOW;
#endif
    return flags;
}
#endif
}  // namespace

int openFile(const std::filesystem::path& path, const OpenOptions& options) {
#if defined(_WIN32)
    const int permission = (options.mode & 0222U) != 0 ? _S_IREAD | _S_IWRITE : _S_IREAD;
    return _wopen(path.c_str(), openFlags(options), permission);
#else
    return ::open(path.c_str(), openFlags(options), static_cast<mode_t>(options.mode & 0777U));
#endif
}

std::ptrdiff_t readFile(int fd, void* data, size_t size) {
#if defined(_WIN32)
    const unsigned int count = static_cast<unsigned int>(
        std::min<size_t>(size, std::numeric_limits<unsigned int>::max()));
    return static_cast<std::ptrdiff_t>(_read(fd, data, count));
#else
    return static_cast<std::ptrdiff_t>(::read(fd, data, size));
#endif
}

std::ptrdiff_t writeFile(int fd, const void* data, size_t size) {
#if defined(_WIN32)
    const unsigned int count = static_cast<unsigned int>(
        std::min<size_t>(size, std::numeric_limits<unsigned int>::max()));
    return static_cast<std::ptrdiff_t>(_write(fd, data, count));
#else
    return static_cast<std::ptrdiff_t>(::write(fd, data, size));
#endif
}

std::int64_t seekFile(int fd, std::int64_t offset, int whence) noexcept {
#if defined(_WIN32)
    return static_cast<std::int64_t>(_lseeki64(fd, offset, whence));
#else
    return static_cast<std::int64_t>(::lseek(fd, static_cast<off_t>(offset), whence));
#endif
}

int closeFile(int fd) noexcept {
#if defined(_WIN32)
    return _close(fd);
#else
    return ::close(fd);
#endif
}

int accessPath(const std::filesystem::path& path, int mode) noexcept {
#if defined(_WIN32)
    return _waccess(path.c_str(), mode);
#else
    return ::access(path.c_str(), mode);
#endif
}

bool secureRandomBytes(std::span<uint8_t> out) noexcept {
    if (out.empty()) return true;
#if defined(_WIN32)
    using RtlGenRandom = BOOLEAN (APIENTRY*)(PVOID, ULONG);
    HMODULE module = GetModuleHandleW(L"advapi32.dll");
    if (module == nullptr) module = LoadLibraryW(L"advapi32.dll");
    if (module == nullptr) return false;
    const auto generate = reinterpret_cast<RtlGenRandom>(GetProcAddress(module, "SystemFunction036"));
    if (generate == nullptr) return false;
    size_t offset = 0;
    while (offset < out.size()) {
        const size_t remaining = out.size() - offset;
        const ULONG chunk = static_cast<ULONG>(
            std::min<size_t>(remaining, std::numeric_limits<ULONG>::max()));
        if (!generate(out.data() + offset, chunk)) return false;
        offset += chunk;
    }
    return true;
#elif defined(__APPLE__) || defined(__FreeBSD__) || defined(__OpenBSD__) || defined(__NetBSD__)
    ::arc4random_buf(out.data(), out.size());
    return true;
#elif defined(__linux__)
    size_t offset = 0;
    while (offset < out.size()) {
        const ssize_t count = ::getrandom(out.data() + offset, out.size() - offset, 0);
        if (count > 0) { offset += static_cast<size_t>(count); continue; }
        if (count < 0 && errno == EINTR) continue;
        return false;
    }
    return true;
#else
    const int fd = ::open("/dev/urandom", O_RDONLY
#ifdef O_CLOEXEC
                          | O_CLOEXEC
#endif
    );
    if (fd < 0) return false;
    size_t offset = 0;
    while (offset < out.size()) {
        const ssize_t count = ::read(fd, out.data() + offset, out.size() - offset);
        if (count > 0) { offset += static_cast<size_t>(count); continue; }
        if (count < 0 && errno == EINTR) continue;
        ::close(fd);
        return false;
    }
    ::close(fd);
    return true;
#endif
}

uint32_t processId() noexcept {
#if defined(_WIN32)
    return static_cast<uint32_t>(GetCurrentProcessId());
#else
    return static_cast<uint32_t>(::getpid());
#endif
}

uint32_t parentProcessId() noexcept {
#if defined(_WIN32)
    const DWORD self = GetCurrentProcessId();
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) return 0;
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    uint32_t parent = 0;
    if (Process32FirstW(snapshot, &entry)) {
        do {
            if (entry.th32ProcessID == self) {
                parent = static_cast<uint32_t>(entry.th32ParentProcessID);
                break;
            }
        } while (Process32NextW(snapshot, &entry));
    }
    CloseHandle(snapshot);
    return parent;
#else
    return static_cast<uint32_t>(::getppid());
#endif
}

std::optional<uint32_t> userId() noexcept {
#if defined(_WIN32)
    return std::nullopt;
#else
    return static_cast<uint32_t>(::getuid());
#endif
}
std::optional<uint32_t> effectiveUserId() noexcept {
#if defined(_WIN32)
    return std::nullopt;
#else
    return static_cast<uint32_t>(::geteuid());
#endif
}
std::optional<uint32_t> groupId() noexcept {
#if defined(_WIN32)
    return std::nullopt;
#else
    return static_cast<uint32_t>(::getgid());
#endif
}
std::optional<uint32_t> effectiveGroupId() noexcept {
#if defined(_WIN32)
    return std::nullopt;
#else
    return static_cast<uint32_t>(::getegid());
#endif
}

core::Status syncFile(const std::filesystem::path& path) {
    OpenOptions options;
    const int fd = openFile(path, options);
    if (fd < 0) return ioError("unable to open file for durability sync");
#if defined(_WIN32)
    const int result = _commit(fd);
#else
    const int result = ::fsync(fd);
#endif
    closeFile(fd);
    return result == 0 ? core::Status::ok() : ioError("unable to sync file data");
}

core::Status syncDirectory(const std::filesystem::path& path) {
#if defined(_WIN32)
    HANDLE directory = CreateFileW(path.c_str(), FILE_LIST_DIRECTORY,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
        OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (directory == INVALID_HANDLE_VALUE) return ioError("unable to open cache directory for durability sync");
    const BOOL flushed = FlushFileBuffers(directory);
    const DWORD error = flushed ? ERROR_SUCCESS : GetLastError();
    CloseHandle(directory);
    if (flushed || error == ERROR_INVALID_FUNCTION || error == ERROR_ACCESS_DENIED)
        return core::Status::ok();
    return ioError("unable to sync cache directory metadata");
#else
    const int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) return ioError("unable to open cache directory for durability sync");
    const int result = ::fsync(fd);
    ::close(fd);
    return result == 0 ? core::Status::ok() : ioError("unable to sync cache directory metadata");
#endif
}

core::Status atomicReplace(const std::filesystem::path& source,
                           const std::filesystem::path& destination) {
#if defined(_WIN32)
    if (!MoveFileExW(source.c_str(), destination.c_str(),
                     MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        return ioError("unable to atomically replace cache file");
    }
    return core::Status::ok();
#else
    return ::rename(source.c_str(), destination.c_str()) == 0
        ? core::Status::ok() : ioError("unable to atomically replace cache file");
#endif
}


size_t pageSize() noexcept {
#if defined(_WIN32)
    SYSTEM_INFO info{};
    GetSystemInfo(&info);
    return static_cast<size_t>(info.dwPageSize);
#else
    const long size = ::sysconf(_SC_PAGESIZE);
    return size > 0 ? static_cast<size_t>(size) : 0;
#endif
}

void* reserveVirtualMemory(size_t size) noexcept {
#if defined(_WIN32)
    return VirtualAlloc(nullptr, size, MEM_RESERVE, PAGE_NOACCESS);
#else
#if defined(MAP_ANONYMOUS)
    constexpr int anonymousFlag = MAP_ANONYMOUS;
#elif defined(MAP_ANON)
    constexpr int anonymousFlag = MAP_ANON;
#else
    return nullptr;
#endif
    void* reservation = ::mmap(nullptr, size, PROT_NONE,
                               MAP_PRIVATE | anonymousFlag, -1, 0);
    return reservation == MAP_FAILED ? nullptr : reservation;
#endif
}

core::Status setVirtualMemoryProtection(void* address, size_t size,
                                        bool readable, bool writable) {
    if (address == nullptr || size == 0) return core::Status::ok();
#if defined(_WIN32)
    DWORD protection = PAGE_NOACCESS;
    if (readable && writable) protection = PAGE_READWRITE;
    else if (readable) protection = PAGE_READONLY;
    else if (writable) protection = PAGE_READWRITE;
    if (protection != PAGE_NOACCESS &&
        VirtualAlloc(address, size, MEM_COMMIT, protection) == nullptr) {
        return ioError("unable to commit Legacy32 guest memory");
    }
    DWORD previous = 0;
    if (!VirtualProtect(address, size, protection, &previous)) {
        return ioError("unable to protect Legacy32 guest memory");
    }
    return core::Status::ok();
#else
    int protection = PROT_NONE;
    if (readable) protection |= PROT_READ;
    if (writable) protection |= PROT_WRITE;
    return ::mprotect(address, size, protection) == 0
        ? core::Status::ok()
        : ioError("unable to protect Legacy32 guest memory");
#endif
}

void releaseVirtualMemory(void* address, size_t size) noexcept {
    if (address == nullptr) return;
#if defined(_WIN32)
    (void)size;
    (void)VirtualFree(address, 0, MEM_RELEASE);
#else
    (void)::munmap(address, size);
#endif
}

core::Status restrictDirectoryToCurrentUser(const std::filesystem::path& path) {
#if defined(_WIN32)
    // Windows temp directories already inherit an ACL scoped to the current
    // user/session. Do not approximate POSIX mode bits with the read-only
    // attribute; inherited NTFS ACLs remain the authority here.
    if (!std::filesystem::exists(path))
        return ioError("Legacy32 scratch directory does not exist");
    return core::Status::ok();
#else
    return ::chmod(path.c_str(), 0700) == 0
        ? core::Status::ok()
        : ioError("unable to restrict Legacy32 scratch directory permissions");
#endif
}

}  // namespace mosaic::legacy32::host
