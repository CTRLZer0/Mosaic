/*
 * Mosaic — DiskImages compatibility over the shared Apple disk-image backend.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * macOS exposes attached images as mounted filesystems. Inside the iOS sandbox
 * Mosaic materializes the same read-only image contents into the caller's
 * requested mount root using AppleDiskUnpacker (UDIF/HFS+/HFSX/APFS).
 */
#import <Foundation/Foundation.h>

#include <mosaic/vfs/applefs/AppleDiskUnpacker.h>

#include <cerrno>
#include <cstdint>
#include <filesystem>
#include <string>

using mosaic::vfs::applefs::AppleDiskUnpacker;
using mosaic::vfs::applefs::ErrorCode;
using mosaic::vfs::applefs::Status;
using mosaic::vfs::applefs::UnpackOptions;
using mosaic::vfs::applefs::UnpackReport;

namespace {
thread_local int32_t gLastDiskImageStatus = 0;
thread_local std::string gLastDiskImageError;

int32_t POSIXStatusForDiskImageError(ErrorCode code) {
    switch (code) {
        case ErrorCode::Ok: return 0;
        case ErrorCode::Io: return EIO;
        case ErrorCode::InvalidFormat: return EINVAL;
        case ErrorCode::Unsupported: return ENOTSUP;
        case ErrorCode::Corrupt: return EBADMSG;
        case ErrorCode::Bounds: return EOVERFLOW;
        case ErrorCode::LimitExceeded: return EFBIG;
        case ErrorCode::UnsafePath: return EPERM;
    }
    return EIO;
}

NSURL *URLFromDiskImagesValue(id value) {
    if ([value isKindOfClass:[NSURL class]]) return (NSURL *)value;
    if ([value isKindOfClass:[NSString class]]) {
        return [NSURL fileURLWithPath:(NSString *)value];
    }
    return nil;
}

void RecordDiskImageFailure(const Status& status) {
    gLastDiskImageStatus = POSIXStatusForDiskImageError(status.code);
    gLastDiskImageError = status.message.empty()
        ? "Apple disk image operation failed"
        : status.message;
}

void RecordDiskImageFailure(int32_t status, const char *message) {
    gLastDiskImageStatus = status;
    gLastDiskImageError = message != nullptr ? message : "Apple disk image operation failed";
}

bool MakeMaterializedMountReadOnly(const std::filesystem::path& root, std::string& error) {
    std::error_code ec;
    for (std::filesystem::recursive_directory_iterator it(root, ec), end; !ec && it != end; it.increment(ec)) {
        const auto status = it->symlink_status(ec);
        if (ec) break;
        if (std::filesystem::is_symlink(status)) continue;
        const auto original = status.permissions();
        const auto readOnly = original & ~(std::filesystem::perms::owner_write |
                                           std::filesystem::perms::group_write |
                                           std::filesystem::perms::others_write);
        std::filesystem::permissions(it->path(), readOnly, std::filesystem::perm_options::replace, ec);
        if (ec) break;
    }
    if (!ec) {
        const auto status = std::filesystem::status(root, ec);
        if (!ec) {
            const auto original = status.permissions();
            const auto readOnly = original & ~(std::filesystem::perms::owner_write |
                                               std::filesystem::perms::group_write |
                                               std::filesystem::perms::others_write);
            std::filesystem::permissions(root, readOnly, std::filesystem::perm_options::replace, ec);
        }
    }
    if (!ec) return true;
    error = ec.message();
    return false;
}
} // namespace

extern "C" CFStringRef DICopyStrError(int32_t status) {
    const std::string message = (status == gLastDiskImageStatus && !gLastDiskImageError.empty())
        ? gLastDiskImageError
        : std::string("DiskImages error ") + std::to_string(status);
    return CFStringCreateWithCString(kCFAllocatorDefault, message.c_str(), kCFStringEncodingUTF8);
}

extern "C" int32_t DIHLDiskImageAttach(CFDictionaryRef rawOptions,
                                        const void *callback,
                                        const void *context,
                                        CFDictionaryRef *rawResult) {
    (void)callback;
    (void)context;
    if (rawResult != nullptr) *rawResult = nullptr;
    gLastDiskImageStatus = 0;
    gLastDiskImageError.clear();

    NSDictionary *options = (NSDictionary *)rawOptions;
    if (![options isKindOfClass:[NSDictionary class]]) {
        RecordDiskImageFailure(EINVAL, "DiskImages options dictionary is missing");
        return gLastDiskImageStatus;
    }

    NSURL *imageURL = URLFromDiskImagesValue([options objectForKey:@"main-url"]);
    NSURL *mountURL = URLFromDiskImagesValue([options objectForKey:@"mount-point"]);
    if (imageURL == nil || !imageURL.isFileURL || mountURL == nil || !mountURL.isFileURL) {
        RecordDiskImageFailure(EINVAL, "DiskImages requires file URLs for main-url and mount-point");
        return gLastDiskImageStatus;
    }
    const std::filesystem::path imagePath(imageURL.fileSystemRepresentation);
    const std::filesystem::path mountPath(mountURL.fileSystemRepresentation);
    std::error_code filesystemError;
    std::filesystem::create_directories(mountPath, filesystemError);
    if (filesystemError) {
        RecordDiskImageFailure(EIO, "DiskImages could not create the requested mount point");
        return gLastDiskImageStatus;
    }
    if (!std::filesystem::is_empty(mountPath, filesystemError) || filesystemError) {
        RecordDiskImageFailure(ENOTEMPTY, "DiskImages mount point must be an empty directory");
        return gLastDiskImageStatus;
    }

    UnpackOptions unpackOptions;
    UnpackReport report;
    const Status status = AppleDiskUnpacker::unpack(imagePath, mountPath, unpackOptions, &report);
    if (!status) {
        RecordDiskImageFailure(status);
        return gLastDiskImageStatus;
    }

    const bool readOnly = [[options objectForKey:@"read-only"] boolValue];
    if (readOnly) {
        std::string permissionError;
        if (!MakeMaterializedMountReadOnly(mountPath, permissionError)) {
            RecordDiskImageFailure(EACCES, permissionError.c_str());
            return gLastDiskImageStatus;
        }
    }

    NSString *mountPoint = mountURL.path;
    NSDictionary *entity = [NSDictionary dictionaryWithObject:mountPoint forKey:@"mount-point"];
    NSArray *entities = [NSArray arrayWithObject:entity];
    NSDictionary *result = [NSDictionary dictionaryWithObject:entities forKey:@"system-entities"];
    if (rawResult != nullptr) *rawResult = (CFDictionaryRef)result;
    return 0;
}
