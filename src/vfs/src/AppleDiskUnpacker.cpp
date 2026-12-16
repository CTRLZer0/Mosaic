/*
 * Mosaic — Apple disk image and filesystem unpacker
 * Copyright (C) 2026 seregonwar and Mosaic contributors
 *
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Dependency-free read-only UDIF, HFS+/HFSX and APFS unpacker. All offsets and
 * sizes read from disk pass subtraction-form range checks before use; this is
 * intentionally more verbose than unchecked packed-struct casts because image
 * parsers sit directly on an attacker-controlled byte stream.
 *
 * Changelog:
 *   2026-08-27: Initial implementation with UDIF RAW/ZERO/ADC/ZLIB support,
 *               HFS+ catalog extraction and unencrypted APFS fs-tree extraction.
 *   2026-08-27: Skip HFS+ private metadata directories exposed by raw catalogs.
 *   2026-08-28: Add bzip2-compressed UDBZ support used by current macOS DMGs.
 *   2026-12-16: Skip HFS+ symlinks whose targets escape the output root.
 */

#include <mosaic/core/Deflate.h>
#include <mosaic/vfs/applefs/AppleDiskUnpacker.h>

#if defined(MOSAIC_HAS_BZIP2)
#include <bzlib.h>
#endif

#include <algorithm>
#include <array>
#include <bit>
#include <cerrno>
#include <cstring>
#include <fstream>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string_view>
#include <unordered_map>
#include <utility>

#if !defined(_WIN32)
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace mosaic::vfs::applefs {
namespace {

constexpr std::uint32_t kKoly = 0x6b6f6c79u; // "koly" (big-endian on disk)
constexpr std::uint32_t kMish = 0x6d697368u; // "mish"
constexpr std::uint32_t kNXSB = 0x4253584eu; // "NXSB" as little-endian u32
constexpr std::uint32_t kAPSB = 0x42535041u; // "APSB" as little-endian u32
constexpr std::size_t kSector = 512;
constexpr std::uint64_t kApfsOidMask = 0x0fffffffffffffffull;
constexpr std::uint64_t kApfsTypeShift = 60;

[[nodiscard]] Status fail(ErrorCode code, std::string message) {
    return Status{code, std::move(message)};
}

[[nodiscard]] bool checkedAdd(std::uint64_t a, std::uint64_t b, std::uint64_t& out) noexcept {
    if (b > std::numeric_limits<std::uint64_t>::max() - a)
        return false;
    out = a + b;
    return true;
}

[[nodiscard]] bool checkedMul(std::uint64_t a, std::uint64_t b, std::uint64_t& out) noexcept {
    if (a != 0 && b > std::numeric_limits<std::uint64_t>::max() / a)
        return false;
    out = a * b;
    return true;
}

template <typename T>
[[nodiscard]] T loadLE(std::span<const std::byte> s, std::size_t off) noexcept {
    using U = std::make_unsigned_t<T>;
    if (off > s.size() || sizeof(T) > s.size() - off)
        return T{};
    U v = 0;
    for (std::size_t i = 0; i < sizeof(T); ++i)
        v |= static_cast<U>(std::to_integer<unsigned char>(s[off + i])) << (8u * i);
    return static_cast<T>(v);
}

template <typename T>
[[nodiscard]] T loadBE(std::span<const std::byte> s, std::size_t off) noexcept {
    using U = std::make_unsigned_t<T>;
    if (off > s.size() || sizeof(T) > s.size() - off)
        return T{};
    U v = 0;
    for (std::size_t i = 0; i < sizeof(T); ++i)
        v = static_cast<U>((v << 8u) | std::to_integer<unsigned char>(s[off + i]));
    return static_cast<T>(v);
}

class Source {
  public:
    virtual ~Source() = default;
    [[nodiscard]] virtual std::uint64_t size() const noexcept = 0;
    [[nodiscard]] virtual Status read(std::uint64_t off, std::span<std::byte> out) = 0;
};

class FileSource final : public Source {
  public:
    explicit FileSource(const std::filesystem::path& path) : file_(path, std::ios::binary) {
        if (!file_)
            return;
        file_.seekg(0, std::ios::end);
        const auto end = file_.tellg();
        if (end < 0)
            return;
        size_ = static_cast<std::uint64_t>(end);
        file_.seekg(0, std::ios::beg);
        valid_ = true;
    }

    [[nodiscard]] bool valid() const noexcept { return valid_; }
    [[nodiscard]] std::uint64_t size() const noexcept override { return size_; }

    [[nodiscard]] Status read(std::uint64_t off, std::span<std::byte> out) override {
        if (off > size_ || out.size() > size_ - off)
            return fail(ErrorCode::Bounds, "read exceeds source");
        if (off > static_cast<std::uint64_t>(std::numeric_limits<std::streamoff>::max()))
            return fail(ErrorCode::Bounds, "source offset exceeds stream range");
        file_.clear();
        file_.seekg(static_cast<std::streamoff>(off), std::ios::beg);
        if (!file_)
            return fail(ErrorCode::Io, "seek failed");
        file_.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(out.size()));
        if (file_.gcount() != static_cast<std::streamsize>(out.size()))
            return fail(ErrorCode::Io, "short read");
        return Status::ok();
    }

  private:
    std::ifstream file_;
    std::uint64_t size_ = 0;
    bool valid_ = false;
};

class SliceSource final : public Source {
  public:
    SliceSource(Source& parent, std::uint64_t base, std::uint64_t length)
        : parent_(parent), base_(base), length_(length) {}
    [[nodiscard]] std::uint64_t size() const noexcept override { return length_; }
    [[nodiscard]] Status read(std::uint64_t off, std::span<std::byte> out) override {
        if (off > length_ || out.size() > length_ - off)
            return fail(ErrorCode::Bounds, "partition read exceeds slice");
        std::uint64_t abs = 0;
        if (!checkedAdd(base_, off, abs))
            return fail(ErrorCode::Bounds, "partition offset overflow");
        return parent_.read(abs, out);
    }

  private:
    Source& parent_;
    std::uint64_t base_;
    std::uint64_t length_;
};

#include "applefs/detail/Udif.inc"

struct Partition {
    std::uint64_t off = 0, len = 0;
};

[[nodiscard]] bool probeFs(Source& s, FileSystemKind& kind) {
    kind = FileSystemKind::Unknown;
    if (s.size() >= 1536) {
        std::array<std::byte, 2> sig{};
        if (s.read(1024, sig)) {
            const auto v = loadBE<std::uint16_t>(sig, 0);
            if (v == 0x482bu) {
                kind = FileSystemKind::HFSPlus;
                return true;
            }
            if (v == 0x4858u) {
                kind = FileSystemKind::HFSX;
                return true;
            }
        }
    }
    if (s.size() >= 4096) {
        std::array<std::byte, 40> b{};
        if (s.read(0, b) && loadLE<std::uint32_t>(b, 32) == kNXSB) {
            kind = FileSystemKind::APFS;
            return true;
        }
    }
    return false;
}

[[nodiscard]] Status findPartition(Source& src, Partition& part, FileSystemKind& kind) {
    if (probeFs(src, kind)) {
        part = {0, src.size()};
        return Status::ok();
    }
    if (src.size() >= 1024) {
        std::array<std::byte, 92> gpt{};
        if (src.read(512, gpt) && std::memcmp(gpt.data(), "EFI PART", 8) == 0) {
            const auto entryLba = loadLE<std::uint64_t>(gpt, 72);
            const auto n = std::min<std::uint32_t>(loadLE<std::uint32_t>(gpt, 80), 4096u);
            const auto es = loadLE<std::uint32_t>(gpt, 84);
            if (es >= 128 && es <= 4096) {
                for (std::uint32_t i = 0; i < n; ++i) {
                    std::uint64_t tab = 0, mul = 0, off = 0;
                    if (!checkedMul(entryLba, kSector, tab) || !checkedMul(i, es, mul) ||
                        !checkedAdd(tab, mul, off) || off > src.size() || es > src.size() - off)
                        break;
                    std::vector<std::byte> e(es);
                    if (!src.read(off, e))
                        break;
                    bool empty = true;
                    for (std::size_t q = 0; q < 16; ++q)
                        empty &= e[q] == std::byte{0};
                    if (empty)
                        continue;
                    const auto first = loadLE<std::uint64_t>(e, 32);
                    const auto last = loadLE<std::uint64_t>(e, 40);
                    if (last < first)
                        continue;
                    std::uint64_t po = 0, blocks = 0, pl = 0;
                    if (!checkedMul(first, kSector, po) || !checkedAdd(last - first, 1, blocks) ||
                        !checkedMul(blocks, kSector, pl) || po > src.size() || pl > src.size() - po)
                        continue;
                    SliceSource slice(src, po, pl);
                    FileSystemKind k{};
                    if (probeFs(slice, k)) {
                        part = {po, pl};
                        kind = k;
                        return Status::ok();
                    }
                }
            }
        }
    }
    // Apple Partition Map fallback. The map itself uses 512-byte records with
    // big-endian start/count fields and is common in older HFS+ DMGs.
    if (src.size() >= 1024) {
        std::array<std::byte, 512> e{};
        if (src.read(512, e) && loadBE<std::uint16_t>(e, 0) == 0x504du) {
            const auto n = std::min<std::uint32_t>(loadBE<std::uint32_t>(e, 4), 4096u);
            for (std::uint32_t i = 1; i <= n; ++i) {
                const std::uint64_t off = static_cast<std::uint64_t>(i) * 512u;
                if (off > src.size() || 512 > src.size() - off)
                    break;
                if (!src.read(off, e))
                    break;
                const auto start = loadBE<std::uint32_t>(e, 8),
                           count = loadBE<std::uint32_t>(e, 12);
                std::uint64_t po = 0, pl = 0;
                if (!checkedMul(start, 512, po) || !checkedMul(count, 512, pl) || po > src.size() ||
                    pl > src.size() - po)
                    continue;
                SliceSource slice(src, po, pl);
                FileSystemKind k{};
                if (probeFs(slice, k)) {
                    part = {po, pl};
                    kind = k;
                    return Status::ok();
                }
            }
        }
    }
    return fail(ErrorCode::Unsupported, "no supported HFS+/HFSX/APFS partition found");
}

[[nodiscard]] bool safeComponent(std::string_view s) {
    if (s.empty() || s == "." || s == "..")
        return false;
    for (unsigned char c : s)
        if (c == 0 || c == '/' || c == '\\')
            return false;
    return true;
}

[[nodiscard]] Status ensureBudget(const UnpackOptions& opt, UnpackReport& rep, std::uint64_t add) {
    if (add > opt.maxFileBytes)
        return fail(ErrorCode::LimitExceeded, "file exceeds configured size cap");
    if (rep.bytesWritten > opt.maxOutputBytes || add > opt.maxOutputBytes - rep.bytesWritten)
        return fail(ErrorCode::LimitExceeded, "unpack output exceeds configured cap");
    return Status::ok();
}

class OutputRoot final {
  public:
    explicit OutputRoot(std::filesystem::path root) : root_(std::move(root)) {}
    ~OutputRoot() {
#if !defined(_WIN32)
        if (fd_ >= 0)
            ::close(fd_);
#endif
    }

    [[nodiscard]] Status prepare() {
        if (root_.empty())
            return fail(ErrorCode::UnsafePath, "output root is empty");
        std::error_code ec;
        std::filesystem::create_directories(root_, ec);
        if (ec)
            return fail(ErrorCode::Io, "cannot create output root");
#if !defined(_WIN32)
        int flags = O_RDONLY | O_DIRECTORY | O_CLOEXEC;
#ifdef O_NOFOLLOW
        flags |= O_NOFOLLOW;
#endif
        fd_ = ::open(root_.c_str(), flags);
        if (fd_ < 0)
            return fail(ErrorCode::UnsafePath, "output root must be a real directory");
        struct stat attributes{};
        if (::fstat(fd_, &attributes) != 0 || !S_ISDIR(attributes.st_mode))
            return fail(ErrorCode::UnsafePath, "output root is not a directory");
#else
        const auto state = std::filesystem::symlink_status(root_, ec);
        if (ec || std::filesystem::is_symlink(state) || !std::filesystem::is_directory(state))
            return fail(ErrorCode::UnsafePath, "output root must be a real directory");
#endif
        return Status::ok();
    }

    [[nodiscard]] Status ensureDirectory(const std::filesystem::path& path) const {
#if !defined(_WIN32)
        std::vector<std::string> components;
        auto st = relativeComponents(path, components);
        if (!st)
            return st;
        int current = duplicateRoot();
        if (current < 0)
            return fail(ErrorCode::Io, "cannot duplicate output root descriptor");
        for (const auto& component : components) {
            int next = -1;
            st = openDirectoryAt(current, component, true, next);
            ::close(current);
            if (!st)
                return st;
            if (next < 0)
                return fail(ErrorCode::Io, "output directory descriptor is invalid");
            current = next;
        }
        ::close(current);
        return Status::ok();
#else
        return validateAndCreate(path, true);
#endif
    }

#if !defined(_WIN32)
    [[nodiscard]] Status openFile(const std::filesystem::path& path, bool overwrite,
                                  int& out) const {
        out = -1;
        int parent = -1;
        std::string leaf;
        auto st = openParent(path, parent, leaf);
        if (!st)
            return st;
        if (parent < 0)
            return fail(ErrorCode::Io, "output parent descriptor is invalid");
        if (overwrite) {
            struct stat attributes{};
            if (::fstatat(parent, leaf.c_str(), &attributes, AT_SYMLINK_NOFOLLOW) == 0) {
                if (S_ISDIR(attributes.st_mode)) {
                    ::close(parent);
                    return fail(ErrorCode::UnsafePath, "output file collides with a directory");
                }
                if (::unlinkat(parent, leaf.c_str(), 0) != 0) {
                    ::close(parent);
                    return fail(ErrorCode::Io, "cannot replace existing output file");
                }
            } else if (errno != ENOENT) {
                ::close(parent);
                return fail(ErrorCode::Io, "cannot inspect existing output file");
            }
        }
        int flags = O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC;
#ifdef O_NOFOLLOW
        flags |= O_NOFOLLOW;
#endif
        const int file = ::openat(parent, leaf.c_str(), flags, 0600);
        ::close(parent);
        if (file < 0)
            return fail(ErrorCode::UnsafePath, "cannot securely create output file");
        struct stat attributes{};
        if (::fstat(file, &attributes) != 0 || !S_ISREG(attributes.st_mode)) {
            ::close(file);
            return fail(ErrorCode::UnsafePath, "output target is not a regular file");
        }
        (void)::fchmod(file, 0600);
        out = file;
        return Status::ok();
    }
#endif

    [[nodiscard]] bool isSafeSymlinkTarget(const std::filesystem::path& path,
                                           std::string_view target) const {
        return safeSymlinkTarget(path, target);
    }

    [[nodiscard]] Status createSymlink(const std::filesystem::path& path, std::string_view target,
                                       bool overwrite) const {
        if (!safeSymlinkTarget(path, target))
            return fail(ErrorCode::UnsafePath, "symlink target escapes output root");
#if !defined(_WIN32)
        int parent = -1;
        std::string leaf;
        auto st = openParent(path, parent, leaf);
        if (!st)
            return st;
        if (parent < 0)
            return fail(ErrorCode::Io, "symlink parent descriptor is invalid");
        if (overwrite) {
            struct stat attributes{};
            if (::fstatat(parent, leaf.c_str(), &attributes, AT_SYMLINK_NOFOLLOW) == 0) {
                if (S_ISDIR(attributes.st_mode)) {
                    ::close(parent);
                    return fail(ErrorCode::UnsafePath, "symlink collides with a directory");
                }
                if (::unlinkat(parent, leaf.c_str(), 0) != 0) {
                    ::close(parent);
                    return fail(ErrorCode::Io, "cannot replace existing symlink");
                }
            } else if (errno != ENOENT) {
                ::close(parent);
                return fail(ErrorCode::Io, "cannot inspect symlink destination");
            }
        }
        const std::string storage(target);
        const int result = ::symlinkat(storage.c_str(), parent, leaf.c_str());
        ::close(parent);
        return result == 0 ? Status::ok()
                           : fail(ErrorCode::UnsafePath, "cannot securely create symlink");
#else
        auto st = validateAndCreate(path.parent_path(), true);
        if (!st)
            return st;
        std::error_code ec;
        const auto existing = std::filesystem::symlink_status(path, ec);
        if (!ec && std::filesystem::exists(existing)) {
            if (!overwrite || std::filesystem::is_directory(existing))
                return fail(ErrorCode::UnsafePath, "symlink destination already exists");
            std::filesystem::remove(path, ec);
            if (ec)
                return fail(ErrorCode::Io, "cannot replace existing symlink");
        }
        std::filesystem::create_symlink(std::string(target), path, ec);
        return ec ? fail(ErrorCode::Io, "cannot create symlink") : Status::ok();
#endif
    }

#if defined(_WIN32)
    [[nodiscard]] Status prepareFilePath(const std::filesystem::path& path, bool overwrite) const {
        auto st = validateAndCreate(path.parent_path(), true);
        if (!st)
            return st;
        std::error_code ec;
        const auto state = std::filesystem::symlink_status(path, ec);
        if (!ec && std::filesystem::exists(state)) {
            if (std::filesystem::is_symlink(state) || std::filesystem::is_directory(state))
                return fail(ErrorCode::UnsafePath, "unsafe output file target");
            if (!overwrite)
                return fail(ErrorCode::Io, "output file already exists");
            std::filesystem::remove(path, ec);
            if (ec)
                return fail(ErrorCode::Io, "cannot replace output file");
        }
        return Status::ok();
    }
#endif

  private:
    [[nodiscard]] Status relativeComponents(const std::filesystem::path& path,
                                            std::vector<std::string>& components) const {
        components.clear();
        const auto normalizedRoot = root_.lexically_normal();
        const auto normalizedPath = path.lexically_normal();
        const auto relative = normalizedPath.lexically_relative(normalizedRoot);
        if (relative.empty() && normalizedPath != normalizedRoot)
            return fail(ErrorCode::UnsafePath, "output path is outside extraction root");
        if (relative.is_absolute())
            return fail(ErrorCode::UnsafePath, "output path is absolute");
        for (const auto& component : relative) {
            const std::string part = component.generic_string();
            if (part.empty() || part == ".")
                continue;
            if (!safeComponent(part))
                return fail(ErrorCode::UnsafePath, "unsafe output path component");
            components.push_back(part);
        }
        return Status::ok();
    }

    [[nodiscard]] bool safeSymlinkTarget(const std::filesystem::path& linkPath,
                                         std::string_view target) const {
        if (target.empty() || target.find('\0') != std::string_view::npos ||
            target.find('\\') != std::string_view::npos)
            return false;
        const std::filesystem::path targetPath{std::string(target)};
        if (targetPath.is_absolute() || targetPath.has_root_name() ||
            targetPath.has_root_directory())
            return false;
        std::vector<std::string> linkComponents;
        if (!relativeComponents(linkPath.parent_path(), linkComponents))
            return false;
        std::size_t depth = linkComponents.size();
        for (const auto& component : targetPath) {
            const std::string part = component.generic_string();
            if (part.empty() || part == ".")
                continue;
            if (part == "..") {
                if (depth == 0)
                    return false;
                --depth;
            } else {
                if (!safeComponent(part))
                    return false;
                ++depth;
            }
        }
        return true;
    }

#if !defined(_WIN32)
    [[nodiscard]] int duplicateRoot() const {
        if (fd_ < 0)
            return -1;
#ifdef F_DUPFD_CLOEXEC
        return ::fcntl(fd_, F_DUPFD_CLOEXEC, 0);
#else
        return ::dup(fd_);
#endif
    }

    [[nodiscard]] Status openDirectoryAt(int parent, const std::string& component, bool create,
                                         int& out) const {
        out = -1;
        int flags = O_RDONLY | O_DIRECTORY | O_CLOEXEC;
#ifdef O_NOFOLLOW
        flags |= O_NOFOLLOW;
#endif
        int next = ::openat(parent, component.c_str(), flags);
        if (next < 0 && create && errno == ENOENT) {
            if (::mkdirat(parent, component.c_str(), 0700) != 0 && errno != EEXIST)
                return fail(ErrorCode::Io, "cannot create output directory component");
            next = ::openat(parent, component.c_str(), flags);
        }
        if (next < 0)
            return fail(ErrorCode::UnsafePath, "output directory component is unsafe");
        struct stat attributes{};
        if (::fstat(next, &attributes) != 0 || !S_ISDIR(attributes.st_mode)) {
            ::close(next);
            return fail(ErrorCode::UnsafePath, "output component is not a directory");
        }
        out = next;
        return Status::ok();
    }

    [[nodiscard]] Status openParent(const std::filesystem::path& path, int& parent,
                                    std::string& leaf) const {
        parent = -1;
        std::vector<std::string> components;
        auto st = relativeComponents(path, components);
        if (!st)
            return st;
        if (components.empty())
            return fail(ErrorCode::UnsafePath, "output path has no leaf name");
        leaf = std::move(components.back());
        components.pop_back();
        int current = duplicateRoot();
        if (current < 0)
            return fail(ErrorCode::Io, "cannot duplicate output root descriptor");
        for (const auto& component : components) {
            int next = -1;
            st = openDirectoryAt(current, component, true, next);
            ::close(current);
            if (!st)
                return st;
            if (next < 0)
                return fail(ErrorCode::Io, "output directory descriptor is invalid");
            current = next;
        }
        parent = current;
        return Status::ok();
    }
#else
    [[nodiscard]] Status validateAndCreate(const std::filesystem::path& path, bool create) const {
        std::vector<std::string> components;
        auto st = relativeComponents(path, components);
        if (!st)
            return st;
        std::filesystem::path current = root_;
        for (const auto& component : components) {
            current /= component;
            std::error_code ec;
            auto state = std::filesystem::symlink_status(current, ec);
            if (ec || !std::filesystem::exists(state)) {
                if (!create)
                    return fail(ErrorCode::Io, "output directory does not exist");
                ec.clear();
                std::filesystem::create_directory(current, ec);
                if (ec)
                    return fail(ErrorCode::Io, "cannot create output directory component");
                state = std::filesystem::symlink_status(current, ec);
            }
            if (ec || std::filesystem::is_symlink(state) || !std::filesystem::is_directory(state))
                return fail(ErrorCode::UnsafePath, "output directory component is unsafe");
        }
        return Status::ok();
    }
#endif

    std::filesystem::path root_;
#if !defined(_WIN32)
    int fd_ = -1;
#endif
};

[[nodiscard]] Status writeFile(OutputRoot& output, const std::filesystem::path& path, Source& src,
                               const std::vector<std::pair<std::uint64_t, std::uint64_t>>& ranges,
                               std::uint64_t logicalSize, std::uint64_t totalBytes,
                               const UnpackOptions& opt, UnpackReport& rep) {
    auto st = ensureBudget(opt, rep, logicalSize);
    if (!st)
        return st;
#if !defined(_WIN32)
    int fd = -1;
    st = output.openFile(path, opt.overwrite, fd);
    if (!st)
        return st;
    struct FileCloser {
        int fd;
        ~FileCloser() {
            if (fd >= 0)
                ::close(fd);
        }
    } closer{fd};
    auto writeBytes = [&](std::span<const std::byte> bytes) -> Status {
        std::size_t written = 0;
        while (written < bytes.size()) {
            const auto result = ::write(fd, bytes.data() + written, bytes.size() - written);
            if (result < 0 && errno == EINTR)
                continue;
            if (result <= 0)
                return fail(ErrorCode::Io, "output write failed");
            written += static_cast<std::size_t>(result);
        }
        return Status::ok();
    };
#else
    st = output.prepareFilePath(path, opt.overwrite);
    if (!st)
        return st;
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    if (!file)
        return fail(ErrorCode::Io, "cannot create output file");
    auto writeBytes = [&](std::span<const std::byte> bytes) -> Status {
        file.write(reinterpret_cast<const char*>(bytes.data()),
                   static_cast<std::streamsize>(bytes.size()));
        return file ? Status::ok() : fail(ErrorCode::Io, "output write failed");
    };
#endif
    std::array<std::byte, 256 * 1024> buf{};
    std::uint64_t remaining = logicalSize;
    for (const auto& [off, len] : ranges) {
        std::uint64_t part = std::min(len, remaining), pos = off;
        while (part) {
            const auto n = static_cast<std::size_t>(std::min<std::uint64_t>(part, buf.size()));
            st = src.read(pos, std::span<std::byte>(buf.data(), n));
            if (!st)
                return st;
            st = writeBytes(std::span<const std::byte>(buf.data(), n));
            if (!st)
                return st;
            pos += n;
            part -= n;
            remaining -= n;
            if (opt.progress)
                opt.progress(rep.bytesWritten + logicalSize - remaining, totalBytes);
        }
        if (!remaining)
            break;
    }
    if (remaining != 0)
        return fail(ErrorCode::Unsupported,
                    "file uses overflow extents not represented by its primary fork");
    rep.bytesWritten += logicalSize;
    ++rep.files;
    if (opt.progress)
        opt.progress(rep.bytesWritten, totalBytes);
    return Status::ok();
}

#include "applefs/detail/Hfs.inc"

#include "applefs/detail/Apfs.inc"

[[nodiscard]] Status prepare(const std::filesystem::path& image, const UnpackOptions& opt,
                             std::unique_ptr<FileSource>& file, std::unique_ptr<Source>& udif,
                             Source*& logical, bool& isUdif, Partition& part,
                             FileSystemKind& kind) {
    file = std::make_unique<FileSource>(image);
    if (!file->valid())
        return fail(ErrorCode::Io, "cannot open disk image");
    logical = file.get();
    auto u = openUDIF(*file, opt.maxCachedRunBytes, udif);
    if (u) {
        logical = udif.get();
        isUdif = true;
    } else if (u.code != ErrorCode::InvalidFormat)
        return u;
    auto st = findPartition(*logical, part, kind);
    return st;
}

} // namespace

Status AppleDiskUnpacker::inspect(const std::filesystem::path& image, FileSystemKind& kind,
                                  bool& isUDIF) {
    UnpackOptions opt;
    std::unique_ptr<FileSource> f;
    std::unique_ptr<Source> u;
    Source* l = nullptr;
    Partition p;
    isUDIF = false;
    return prepare(image, opt, f, u, l, isUDIF, p, kind);
}

Status AppleDiskUnpacker::unpack(const std::filesystem::path& image,
                                 const std::filesystem::path& destination,
                                 const UnpackOptions& options, UnpackReport* report) {
    UnpackReport local;
    std::unique_ptr<FileSource> f;
    std::unique_ptr<Source> u;
    Source* l = nullptr;
    Partition p;
    FileSystemKind k{};
    bool is = false;
    auto st = prepare(image, options, f, u, l, is, p, k);
    if (!st)
        return st;
    local.sourceWasUDIF = is;
    local.fileSystem = k;
    SliceSource fs(*l, p.off, p.len);
    OutputRoot output(destination);
    st = output.prepare();
    if (!st) {
        if (report)
            *report = std::move(local);
        return st;
    }
    if (k == FileSystemKind::HFSPlus || k == FileSystemKind::HFSX)
        st = unpackHfs(fs, destination, output, options, local);
    else if (k == FileSystemKind::APFS)
        st = unpackApfs(fs, destination, output, options, local);
    else
        st = fail(ErrorCode::Unsupported, "unsupported filesystem");
    if (report)
        *report = std::move(local);
    return st;
}

} // namespace mosaic::vfs::applefs
