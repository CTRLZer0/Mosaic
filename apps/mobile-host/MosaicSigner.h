#import <Foundation/Foundation.h>
#import <Security/Security.h>

NS_ASSUME_NONNULL_BEGIN

/// A loaded signing identity (certificate + private key), ready to sign
/// guest Mach-O images on this device.
@interface MOSAICSigningIdentity : NSObject
@property(nonatomic, assign, readonly) SecIdentityRef identity;
@property(nonatomic, copy, readonly) NSString* commonName;
/// Team identifier (certificate OU). Readwrite so callers can fill it from
/// the provisioning profile when the certificate has no OU.
@property(nonatomic, copy) NSString* teamID;
@end

/// Loads an identity from a PKCS#12 (.p12) container. The certificate must be
/// an Apple Development certificate; the private key stays in memory only for
/// the lifetime of the returned identity.
FOUNDATION_EXPORT MOSAICSigningIdentity* _Nullable MOSAICLoadSigningIdentity(
    NSData* p12Data, NSString* password, NSError** error);

/// Builds the embedded code signature (superblob) for a Mach-O image whose
/// LC_CODE_SIGNATURE command is already final (see MOSAICPrepareCodeSignature):
/// a SHA-256 code directory, designated requirement, runner entitlements and
/// a CMS signature created with the given identity, following the same
/// structure `codesign`/ZSign produce. Returns the raw superblob bytes.
FOUNDATION_EXPORT NSData* _Nullable MOSAICBuildSignatureBlob(
    NSData* machO, MOSAICSigningIdentity* identity, NSString* bundleId,
    NSError** error);

/// Signs a patched (unsigned) guest Mach-O end-to-end: prepares the header with
/// a reserved signature space (so code hashes cover the final header, matching
/// ZSign's ordering), builds the signature blob and writes it into the image.
/// Returns the fully signed Mach-O ready for dlopen.
FOUNDATION_EXPORT NSData* _Nullable MOSAICSignGuestMachO(
    NSData* patchedMachO, MOSAICSigningIdentity* identity, NSString* bundleId,
    NSError** error);

/// Signs a native Mosaic runtime dylib for direct host-side dlopen. Native
/// providers intentionally omit AOT runner entitlements; iOS rejects those
/// application entitlements on a dynamically loaded provider.
FOUNDATION_EXPORT NSData* _Nullable MOSAICSignNativeMachO(
    NSData* machO, MOSAICSigningIdentity* identity, NSString* bundleId,
    NSError** error);

NS_ASSUME_NONNULL_END
