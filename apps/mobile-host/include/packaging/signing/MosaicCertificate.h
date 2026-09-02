#import <Foundation/Foundation.h>

#import "MosaicSigner.h"

NS_ASSUME_NONNULL_BEGIN

/// How the app obtains the signing identity for guest bundles.
typedef NS_ENUM(NSInteger, MOSAICCertificateSource) {
    MOSAICCertificateSourceNone = 0,
    MOSAICCertificateSourceEmbedded,  ///< .p12 iniettato a build time
    MOSAICCertificateSourceImported,  ///< importato dall'utente (Keychain)
};

/// Human-readable description of the certificate currently used to sign
/// guests, e.g. "Apple Development: Developer (TEAMID0000)". nil when none.
FOUNDATION_EXPORT NSString* _Nullable MOSAICCertificateDescription(void);

/// Source of the currently active certificate.
FOUNDATION_EXPORT MOSAICCertificateSource MOSAICCertificateSourceActive(void);

/// YES when a .p12 was embedded in the app bundle at build time.
FOUNDATION_EXPORT BOOL MOSAICHasEmbeddedCertificate(void);

/// Loads the identity used to sign guest bundles: the user-imported
/// certificate wins over the embedded one. Returns nil (with error) when no
/// certificate is available or the embedded one cannot be decrypted.
FOUNDATION_EXPORT MOSAICSigningIdentity* _Nullable MOSAICLoadIdentityForGuests(
    NSError** error);

/// Validates and stores a user-provided .p12 in the keychain.
FOUNDATION_EXPORT BOOL MOSAICImportCertificate(NSData* p12Data, NSString* password,
                                               NSError** error);

/// Removes the user-imported certificate, falling back to the embedded one.
FOUNDATION_EXPORT void MOSAICRemoveImportedCertificate(void);

NS_ASSUME_NONNULL_END
