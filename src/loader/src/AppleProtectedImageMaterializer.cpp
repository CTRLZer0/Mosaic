#include <mosaic/loader/AppleProtectedImageMaterializer.h>
#include <mosaic/loader/ProtectedImageMaterializerRegistry.h>

#if defined(__APPLE__)

#include <cerrno>
#include <cstring>
#include <dlfcn.h>
#include <fcntl.h>
#include <limits>
#include <string>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

namespace mosaic::loader {
namespace {

class ScopedFileDescriptor {
  public:
    explicit ScopedFileDescriptor(int descriptor) : descriptor_(descriptor) {}
    ~ScopedFileDescriptor() {
        if (descriptor_ >= 0)
            ::close(descriptor_);
    }
    int get() const { return descriptor_; }

  private:
    int descriptor_ = -1;
};

class ScopedMapping {
  public:
    ScopedMapping(void* address, size_t size) : address_(address), size_(size) {}
    ~ScopedMapping() {
        if (address_ != MAP_FAILED)
            ::munmap(address_, size_);
    }

  private:
    void* address_ = MAP_FAILED;
    size_t size_ = 0;
};

core::Status invalid(std::string_view message) {
    return core::Status::error(core::StatusCode::InvalidArgument, message);
}

bool addOverflows(uint64_t lhs, uint64_t rhs) {
    return rhs > std::numeric_limits<uint64_t>::max() - lhs;
}

core::Status remapFailure(int error) {
    std::string message = "Apple rejected protected Mach-O materialization via mremap_encrypted";
    if (error == ENOMEM) {
        message += " (FairPlay key material unavailable or license/platform mismatch)";
    } else if (error == EPERM) {
        message += " (FairPlay policy denied the request)";
    } else if (error == EINVAL) {
        message += " (invalid mapped range or CPU metadata)";
    } else if (error != 0) {
        message += ": ";
        message += std::strerror(error);
    }
    return core::Status::error(core::StatusCode::Unsupported, message);
}

} // namespace

AppleProtectedImageMaterializer::AppleProtectedImageMaterializer()
    : remapFunction_(reinterpret_cast<RemapFunction>(::dlsym(RTLD_DEFAULT, "mremap_encrypted"))) {
}

AppleProtectedImageMaterializer::AppleProtectedImageMaterializer(RemapFunction remapFunction)
    : remapFunction_(remapFunction) {
}

core::Status AppleProtectedImageMaterializer::materializeEncryptedRange(
    std::string_view path, const ImageInfo& image, uint64_t fileOffset,
    std::span<const uint8_t> protectedBytes, std::span<uint8_t> destination) const {
    if (!image.encryption.has_value() || !image.encryption->encrypted())
        return invalid("protected materializer received an unencrypted image");
    if (protectedBytes.size() != destination.size())
        return invalid("protected source and destination ranges have different sizes");
    if (protectedBytes.empty())
        return core::Status::ok();
    if (image.architecture != Architecture::Arm64 && image.architecture != Architecture::Arm64e) {
        return core::Status::error(core::StatusCode::Unsupported,
                                   "Apple protected images currently require ARM64/ARM64e");
    }
    if (image.cpuType == 0)
        return invalid("protected Mach-O image has no CPU type metadata");
    if (remapFunction_ == nullptr) {
        return core::Status::error(core::StatusCode::Unsupported,
                                   "mremap_encrypted is unavailable on this Apple host");
    }

    const auto& encryption = *image.encryption;
    if (fileOffset < encryption.fileOffset || protectedBytes.size() > encryption.size ||
        fileOffset - encryption.fileOffset > encryption.size - protectedBytes.size()) {
        return invalid("requested protected range is outside LC_ENCRYPTION_INFO");
    }
    if (addOverflows(image.sliceOffset, encryption.fileOffset) ||
        addOverflows(image.sliceOffset + encryption.fileOffset, encryption.size) ||
        addOverflows(image.sliceOffset, fileOffset)) {
        return invalid("protected Mach-O file offsets overflow");
    }

    const long pageSizeRaw = ::sysconf(_SC_PAGESIZE);
    if (pageSizeRaw <= 0)
        return core::Status::error(core::StatusCode::InternalError,
                                   "unable to query host VM page size");
    const uint64_t pageSize = static_cast<uint64_t>(pageSizeRaw);
    const uint64_t cryptStart = image.sliceOffset + encryption.fileOffset;
    const uint64_t cryptEnd = cryptStart + encryption.size;
    const uint64_t alignedStart = cryptStart - (cryptStart % pageSize);
    if (addOverflows(cryptEnd, pageSize - 1))
        return invalid("protected Mach-O aligned range overflows");
    const uint64_t alignedEnd = ((cryptEnd + pageSize - 1) / pageSize) * pageSize;
    const uint64_t mappingSize64 = alignedEnd - alignedStart;
    if (mappingSize64 == 0 || mappingSize64 > std::numeric_limits<size_t>::max() ||
        alignedStart > static_cast<uint64_t>(std::numeric_limits<off_t>::max())) {
        return core::Status::error(core::StatusCode::ResourceExhausted,
                                   "protected image range exceeds host addressable size");
    }

    const std::string pathString(path);
    ScopedFileDescriptor file(::open(pathString.c_str(), O_RDONLY | O_CLOEXEC));
    if (file.get() < 0) {
        return core::Status::error(core::StatusCode::NotFound,
                                   "unable to open protected Mach-O image: " +
                                       std::string(std::strerror(errno)));
    }
    struct stat fileInfo{};
    if (::fstat(file.get(), &fileInfo) != 0 || fileInfo.st_size < 0 ||
        alignedEnd > static_cast<uint64_t>(fileInfo.st_size)) {
        return invalid("page-aligned protected range exceeds Mach-O file bounds");
    }

    const size_t mappingSize = static_cast<size_t>(mappingSize64);
    void* mapped = ::mmap(nullptr, mappingSize, PROT_READ, MAP_PRIVATE, file.get(),
                          static_cast<off_t>(alignedStart));
    if (mapped == MAP_FAILED) {
        return core::Status::error(core::StatusCode::ResourceExhausted,
                                   "unable to map protected Mach-O range: " +
                                       std::string(std::strerror(errno)));
    }
    ScopedMapping mapping(mapped, mappingSize);

    errno = 0;
    const int result =
        remapFunction_(mapped, mappingSize, encryption.cryptId, image.cpuType, image.cpuSubtype);
    if (result != 0)
        return remapFailure(errno);

    const uint64_t absoluteRequestedOffset = image.sliceOffset + fileOffset;
    if (absoluteRequestedOffset < alignedStart)
        return invalid("materialized range precedes mapping");
    const uint64_t relativeOffset = absoluteRequestedOffset - alignedStart;
    if (relativeOffset > mappingSize || protectedBytes.size() > mappingSize - relativeOffset)
        return invalid("materialized protected range exceeds its mapped encryption window");

    std::memcpy(destination.data(),
                static_cast<const uint8_t*>(mapped) + static_cast<size_t>(relativeOffset),
                destination.size());
    return core::Status::ok();
}

std::shared_ptr<const ProtectedImageMaterializer> makeHostProtectedImageMaterializer() {
    return makeProtectedImageMaterializerRegistry(
        {std::make_shared<AppleProtectedImageMaterializer>()});
}

} // namespace mosaic::loader

#else

namespace mosaic::loader {
std::shared_ptr<const ProtectedImageMaterializer> makeHostProtectedImageMaterializer() {
    return {};
}
} // namespace mosaic::loader

#endif
