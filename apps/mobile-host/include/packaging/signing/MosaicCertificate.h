#import <Foundation/Foundation.h>

#import "MosaicSigner.h"

NS_ASSUME_NONNULL_BEGIN

/// How the app obtains the signing identity for guest bundles.
typedef NS_ENUM(NSInteger, MOSAICCertificateSource) {
    MOSAICCertificateSourceNone = 0,
    MOSAICCertificateSourceEmbedded,  ///< .p12 injected at build time
    MOSAICCertificateSourceImported,  ///< user-selected credentials in Keychain
};

/// Lightweight metadata used by Settings to present saved signing sets without
/// exposing PKCS#12 passwords or raw credential material.
@interface MOSAICSigningCredentialProfileInfo : NSObject
@property(nonatomic, copy, readonly) NSString* identifier;
@property(nonatomic, copy, readonly) NSString* certificateDescription;
@property(nonatomic, copy, readonly) NSString* provisioningProfileDescription;
@property(nonatomic, copy, readonly) NSString* teamID;
@property(nonatomic, assign, readonly, getter=isActive) BOOL active;
@end

/// Human-readable description of the certificate currently used to sign guests.
FOUNDATION_EXPORT NSString* _Nullable MOSAICCertificateDescription(void);

/// Source of the currently active certificate.
FOUNDATION_EXPORT MOSAICCertificateSource MOSAICCertificateSourceActive(void);

/// YES when a .p12 was embedded in the app bundle at build time.
FOUNDATION_EXPORT BOOL MOSAICHasEmbeddedCertificate(void);

/// Loads the identity used to sign guest bundles. The selected imported profile
/// wins over the embedded identity; the embedded identity is the fallback.
FOUNDATION_EXPORT MOSAICSigningIdentity* _Nullable MOSAICLoadIdentityForGuests(
    NSError** error);

/// Human-readable name of the provisioning profile paired with the currently
/// selected imported signing credentials, or nil for the embedded fallback.
FOUNDATION_EXPORT NSString* _Nullable MOSAICProvisioningProfileDescription(void);

/// All complete, valid imported credential sets. Passwords/raw data are never
/// exposed. The returned objects indicate which set is currently selected.
FOUNDATION_EXPORT NSArray<MOSAICSigningCredentialProfileInfo*>*
MOSAICImportedSigningCredentialProfiles(void);

/// YES when any user-imported signing material is present, including legacy or
/// incomplete material that may need cleanup.
FOUNDATION_EXPORT BOOL MOSAICHasImportedSigningMaterial(void);

/// Validates the PKCS#12 container and password without persisting them.
FOUNDATION_EXPORT BOOL MOSAICValidatePKCS12(NSData* p12Data, NSString* password,
                                            NSError** error);

/// Validates and adds a new .p12 + password + .mobileprovision credential set.
/// Existing sets are preserved. The newly-added set becomes active.
FOUNDATION_EXPORT BOOL MOSAICImportSigningCredentials(
    NSData* p12Data, NSString* password, NSData* provisioningProfileData,
    NSError** error);

/// Makes one saved signing credential set active.
FOUNDATION_EXPORT BOOL MOSAICSetActiveSigningCredentialProfile(
    NSString* identifier, NSError** error);

/// Removes one saved signing credential set. If it was active, another valid
/// imported set is selected automatically; otherwise Mosaic falls back to the
/// embedded build-time identity.
FOUNDATION_EXPORT BOOL MOSAICRemoveSigningCredentialProfile(
    NSString* identifier, NSError** error);

/// Removes every user-imported credential set, including legacy data.
FOUNDATION_EXPORT void MOSAICRemoveImportedSigningCredentials(void);

NS_ASSUME_NONNULL_END
