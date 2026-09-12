#import <Foundation/Foundation.h>

NS_ASSUME_NONNULL_BEGIN

/// Preserve the guest executable anchor in dependency load commands and rpaths.
/// Both paths are relative to the same guest bundle root.
FOUNDATION_EXPORT NSData* _Nullable MOSAICPatchGuestDylibAtPath(NSData* machO,
    NSString* imageRelativePath, NSString* executableRelativePath, NSError** error);

/// Parsed view of a 64-bit Mach-O image, used by the signer and the launch
/// path. All offsets are file-relative.
@interface MOSAICMachOInfo : NSObject
@property(nonatomic, assign) BOOL is64Bit;
@property(nonatomic, assign) uint32_t cputype;
@property(nonatomic, assign) uint32_t cpusubtype;
@property(nonatomic, assign) uint32_t filetype;
@property(nonatomic, assign) uint64_t textVMSize;        ///< __TEXT segment vmsize (exec seg limit)
@property(nonatomic, assign) uint64_t textVMAddress;     ///< __TEXT segment vmaddr
@property(nonatomic, assign) uint64_t codeLimit;         ///< file offset where the signature blob goes
@property(nonatomic, assign) uint32_t loadCommandFreeSpace; ///< slack between load commands and __text
@property(nonatomic, assign) BOOL hasLoadDylinker;       ///< LC_LOAD_DYLINKER present
@property(nonatomic, assign) uint32_t loadDylinkerOffset;
@property(nonatomic, assign) BOOL hasDylibIdentifier;    ///< LC_ID_DYLIB present
@property(nonatomic, assign) uint32_t dylibIdentifierOffset;
@property(nonatomic, assign) BOOL hasCodeSignature;
@property(nonatomic, assign) uint32_t codeSignatureCommandOffset;
@property(nonatomic, assign) uint32_t codeSignatureDataOffset;
@property(nonatomic, assign) uint32_t codeSignatureDataSize;
@property(nonatomic, assign) uint32_t linkEditCommandOffset; ///< LC_SEGMENT_64 __LINKEDIT command
@property(nonatomic, assign) uint64_t linkEditFileOffset;
@property(nonatomic, assign) uint64_t linkEditVMSize;
@property(nonatomic, assign) uint64_t linkEditFileSize;
@property(nonatomic, assign) uint64_t entryPointOffset;  ///< LC_MAIN entryoff (0 if none)
@property(nonatomic, assign) uint32_t platform;          ///< LC_BUILD_VERSION platform (0 if none)
@property(nonatomic, assign) uint32_t buildVersionCommandOffset;
@property(nonatomic, assign) uint32_t versionMinCommandOffset; ///< LC_VERSION_MIN_* command
@end

/// Parses a thin 64-bit Mach-O. Returns nil (with error) if the data is not a
/// supported thin arm64 image.
FOUNDATION_EXPORT MOSAICMachOInfo* _Nullable MOSAICParseMachO(NSData* data, NSError** error);

/// Extracts the normalized guest Mach-O embedded in an AOT image
/// (Contents/Resources/Mosaic/main.aot). The returned bytes form a complete
/// thin Mach-O file (header, load commands and segments at file offsets that
/// match the normalized virtual layout).
FOUNDATION_EXPORT NSData* _Nullable MOSAICExtractMachOFromAOT(NSString* aotPath, NSError** error);

/// Converts an executable Mach-O into a loadable dylib, mirroring what
/// LiveContainer does before dlopen: MH_EXECUTE -> MH_DYLIB, clears MH_PIE,
/// shrinks __PAGEZERO, inserts LC_ID_DYLIB and rewrites the platform to iOS.
FOUNDATION_EXPORT NSData* _Nullable MOSAICPatchGuestMachO(NSData* machO,
                                                          NSString* dylibName,
                                                          NSError** error);

/// Converts a packaged command-line executable into a dylib that is loaded by
/// the Mosaic host process. Unlike guest app conversion, system dependencies
/// remain linked to the native iOS libraries instead of MSys.framework.
FOUNDATION_EXPORT NSData* _Nullable MOSAICPatchHostToolMachO(NSData* machO,
                                                             NSString* dylibName,
                                                             NSError** error);

/// Rewrites an existing guest dylib/framework for iOS without changing its
/// Mach-O type or install name. This is used for the dependency graph of
/// complex macOS bundles (Chromium, ANGLE, embedded frameworks).
FOUNDATION_EXPORT NSData* _Nullable MOSAICPatchGuestDylib(NSData* machO,
                                                          NSError** error);

/// Restores the original app-executable path semantics after an MH_EXECUTE has
/// been converted to a dylib. Only @executable_path strings in LC_RPATH and
/// LC_LOAD_* commands become @loader_path; the already-patched image otherwise
/// remains byte-for-byte unchanged.
FOUNDATION_EXPORT NSData* _Nullable MOSAICPatchConvertedGuestExecutablePaths(
    NSData* machO,
    NSError** error);

/// Preserves @executable_path semantics for a dylib/framework embedded in the
/// primary native iOS/iPadOS .app while it is loaded inside Mosaic's runner.
/// `bundleRelativePath` is the image path relative to the root Guest.app; the
/// function derives a loader-relative path back to that root and rewrites only
/// LC_RPATH / LC_LOAD_* strings that begin with @executable_path. The Mach-O
/// type, install name, platform and other dependencies are otherwise unchanged.
FOUNDATION_EXPORT NSData* _Nullable MOSAICPatchNativeEmbeddedMachO(
    NSData* machO,
    NSString* bundleRelativePath,
    NSError** error);

/// Adds or updates the LC_CODE_SIGNATURE load command (dataoff = an aligned
/// codeLimit, datasize = signatureSpace) and grows the __LINKEDIT segment so it
/// covers the signature area, returning the image padded through that offset.
/// Call this BEFORE computing the code hashes: the header (including the command's
/// dataoff/datasize) is part of the hashed code pages, so it must be final first
/// (same order as ZSign's ReallocCodeSignSpace -> Sign).
FOUNDATION_EXPORT NSData* _Nullable MOSAICPrepareCodeSignature(NSData* machO,
                                                               uint32_t signatureSpace,
                                                               NSError** error);

/// Copies `blob` at the prepared image's aligned code-signature offset of an image prepared with
/// MOSAICPrepareCodeSignature and returns the final signed image. `blob.length`
/// must not exceed the reserved signatureSpace.
FOUNDATION_EXPORT NSData* _Nullable MOSAICWriteCodeSignature(NSData* preparedImage,
                                                             NSData* blob,
                                                             NSError** error);

NS_ASSUME_NONNULL_END
