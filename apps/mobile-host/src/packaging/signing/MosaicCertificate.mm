#import "MosaicCertificate.h"

#import <Security/Security.h>

#import "MosaicLocalization.h"
#import "MosaicProvisioningProfile.h"

static NSString* const kCertificateService = @"dev.mosaic.signing";

// Legacy single-profile accounts. Kept readable so upgrades do not discard an
// already imported signing set.
static NSString* const kLegacyIdentifier = @"legacy-v0";
static NSString* const kP12Account = @"imported-p12";
static NSString* const kPasswordAccount = @"imported-p12-password";
static NSString* const kProvisioningAccount = @"imported-mobileprovision";

// Multi-profile store metadata. Raw credentials remain split into independent
// Keychain items so adding/removing one set cannot overwrite another.
static NSString* const kProfilesIndexAccount = @"credential-profiles-v1";
static NSString* const kActiveProfileAccount = @"active-credential-profile-v1";

@interface MOSAICSigningCredentialProfileInfo ()
@property(nonatomic, copy, readwrite) NSString* identifier;
@property(nonatomic, copy, readwrite) NSString* certificateDescription;
@property(nonatomic, copy, readwrite) NSString* provisioningProfileDescription;
@property(nonatomic, copy, readwrite) NSString* teamID;
@property(nonatomic, assign, readwrite, getter=isActive) BOOL active;
@end

@implementation MOSAICSigningCredentialProfileInfo
@end

static NSError* CertificateError(NSInteger code, NSString* message) {
    return [NSError errorWithDomain:@"dev.mosaic.certificate" code:code userInfo:@{
        NSLocalizedDescriptionKey : message
    }];
}

static NSString* EmbeddedP12Path(void) {
    return [[NSBundle mainBundle] pathForResource:@"signing" ofType:@"p12"
                                      inDirectory:@"Mosaic"];
}

static NSString* EmbeddedPassword(void) {
    NSString* plistPath =
        [[NSBundle mainBundle] pathForResource:@"signing" ofType:@"plist"
                                   inDirectory:@"Mosaic"];
    if (plistPath == nil) return nil;
    NSDictionary* config = [NSDictionary dictionaryWithContentsOfFile:plistPath];
    NSString* password = config[@"password"];
    return password.length > 0 ? password : nil;
}

static NSData* KeychainDataForAccount(NSString* account) {
    NSDictionary* query = @{
        (__bridge NSString*)kSecClass : (__bridge NSString*)kSecClassGenericPassword,
        (__bridge NSString*)kSecAttrService : kCertificateService,
        (__bridge NSString*)kSecAttrAccount : account,
        (__bridge NSString*)kSecReturnData : @YES,
        (__bridge NSString*)kSecMatchLimit : (__bridge NSString*)kSecMatchLimitOne,
    };
    CFTypeRef result = NULL;
    OSStatus status = SecItemCopyMatching((__bridge CFDictionaryRef)query, &result);
    if (status != errSecSuccess) return nil;
    return CFBridgingRelease(result);
}

static BOOL StoreKeychainData(NSData* data, NSString* account) {
    NSDictionary* deleteQuery = @{
        (__bridge NSString*)kSecClass : (__bridge NSString*)kSecClassGenericPassword,
        (__bridge NSString*)kSecAttrService : kCertificateService,
        (__bridge NSString*)kSecAttrAccount : account,
    };
    SecItemDelete((__bridge CFDictionaryRef)deleteQuery);
    NSDictionary* addQuery = @{
        (__bridge NSString*)kSecClass : (__bridge NSString*)kSecClassGenericPassword,
        (__bridge NSString*)kSecAttrService : kCertificateService,
        (__bridge NSString*)kSecAttrAccount : account,
        (__bridge NSString*)kSecValueData : data,
        (__bridge NSString*)kSecAttrAccessible :
            (__bridge NSString*)kSecAttrAccessibleAfterFirstUnlock,
    };
    return SecItemAdd((__bridge CFDictionaryRef)addQuery, NULL) == errSecSuccess;
}

static void DeleteKeychainData(NSString* account) {
    NSDictionary* deleteQuery = @{
        (__bridge NSString*)kSecClass : (__bridge NSString*)kSecClassGenericPassword,
        (__bridge NSString*)kSecAttrService : kCertificateService,
        (__bridge NSString*)kSecAttrAccount : account,
    };
    SecItemDelete((__bridge CFDictionaryRef)deleteQuery);
}

static void RestoreKeychainData(NSData* data, NSString* account) {
    if (data != nil) {
        StoreKeychainData(data, account);
    } else {
        DeleteKeychainData(account);
    }
}

static NSString* StringFromKeychainAccount(NSString* account) {
    NSData* data = KeychainDataForAccount(account);
    return data.length > 0
        ? [[NSString alloc] initWithData:data encoding:NSUTF8StringEncoding]
        : nil;
}

static BOOL StoreString(NSString* value, NSString* account) {
    NSData* data = [value dataUsingEncoding:NSUTF8StringEncoding];
    return data != nil && StoreKeychainData(data, account);
}

static NSString* ProfileAccount(NSString* identifier, NSString* component) {
    return [NSString stringWithFormat:@"credential-profile.%@.%@", identifier, component];
}

static NSString* P12AccountForIdentifier(NSString* identifier) {
    return [identifier isEqualToString:kLegacyIdentifier]
        ? kP12Account : ProfileAccount(identifier, @"p12");
}

static NSString* PasswordAccountForIdentifier(NSString* identifier) {
    return [identifier isEqualToString:kLegacyIdentifier]
        ? kPasswordAccount : ProfileAccount(identifier, @"password");
}

static NSString* ProvisioningAccountForIdentifier(NSString* identifier) {
    return [identifier isEqualToString:kLegacyIdentifier]
        ? kProvisioningAccount : ProfileAccount(identifier, @"mobileprovision");
}

static BOOL HasLegacyMaterial(void) {
    return KeychainDataForAccount(kP12Account) != nil ||
           KeychainDataForAccount(kPasswordAccount) != nil ||
           KeychainDataForAccount(kProvisioningAccount) != nil;
}

static BOOL HasCompleteLegacyProfile(void) {
    return KeychainDataForAccount(kP12Account) != nil &&
           KeychainDataForAccount(kPasswordAccount) != nil &&
           KeychainDataForAccount(kProvisioningAccount) != nil;
}

static NSArray<NSString*>* StoredProfileIDs(void) {
    NSData* data = KeychainDataForAccount(kProfilesIndexAccount);
    id object = data.length > 0
        ? [NSPropertyListSerialization propertyListWithData:data
                                                    options:NSPropertyListImmutable
                                                     format:nil
                                                      error:nil]
        : nil;
    NSMutableArray<NSString*>* identifiers = [NSMutableArray array];
    if ([object isKindOfClass:NSArray.class]) {
        for (id candidate in (NSArray*)object) {
            if ([candidate isKindOfClass:NSString.class] && [candidate length] > 0 &&
                ![candidate isEqualToString:kLegacyIdentifier] &&
                ![identifiers containsObject:candidate]) {
                [identifiers addObject:candidate];
            }
        }
    }
    if (HasCompleteLegacyProfile()) {
        [identifiers insertObject:kLegacyIdentifier atIndex:0];
    }
    return identifiers;
}

static BOOL StoreProfileIDs(NSArray<NSString*>* identifiers) {
    NSMutableArray<NSString*>* persisted = [NSMutableArray array];
    for (NSString* identifier in identifiers) {
        if (![identifier isEqualToString:kLegacyIdentifier]) {
            [persisted addObject:identifier];
        }
    }
    NSError* error = nil;
    NSData* data = [NSPropertyListSerialization dataWithPropertyList:persisted
                                                              format:NSPropertyListBinaryFormat_v1_0
                                                             options:0
                                                               error:&error];
    return data != nil && StoreKeychainData(data, kProfilesIndexAccount);
}

static NSError* LocalizedProfileError(NSError* profileError) {
    switch ((MOSAICProvisioningProfileError)profileError.code) {
        case MOSAICProvisioningProfileErrorMissingTeamIdentifier:
            return CertificateError(11, MOSAICL(@"certificate.provisioning_profile_missing_team"));
        case MOSAICProvisioningProfileErrorExpired:
            return CertificateError(12, MOSAICL(@"certificate.provisioning_profile_expired"));
        case MOSAICProvisioningProfileErrorMissingDeveloperCertificates:
            return CertificateError(13, MOSAICL(@"certificate.provisioning_profile_no_certificates"));
        case MOSAICProvisioningProfileErrorInvalidContainer:
        default:
            return CertificateError(10, MOSAICL(@"certificate.invalid_provisioning_profile"));
    }
}

static MOSAICProvisioningProfile* ParseProfile(NSData* data, NSError** error) {
    NSError* parseError = nil;
    MOSAICProvisioningProfile* profile = MOSAICParseProvisioningProfile(data, &parseError);
    if (profile == nil && error != nullptr) *error = LocalizedProfileError(parseError);
    return profile;
}

static MOSAICProvisioningProfile* ProfileAtPath(NSString* path) {
    NSData* data = path.length > 0 ? [NSData dataWithContentsOfFile:path] : nil;
    return data.length > 0 ? MOSAICParseProvisioningProfile(data, nil) : nil;
}

static NSString* InstalledRunnerTeamID(void) {
    NSString* plugInsPath = NSBundle.mainBundle.builtInPlugInsPath;
    NSArray<NSString*>* entries = plugInsPath.length > 0
        ? [NSFileManager.defaultManager contentsOfDirectoryAtPath:plugInsPath error:nil]
        : @[];
    for (NSString* entry in [entries sortedArrayUsingSelector:@selector(compare:)]) {
        if (![entry.pathExtension.lowercaseString isEqualToString:@"appex"]) continue;
        NSString* profilePath = [[plugInsPath stringByAppendingPathComponent:entry]
            stringByAppendingPathComponent:@"embedded.mobileprovision"];
        MOSAICProvisioningProfile* profile = ProfileAtPath(profilePath);
        if (profile.teamID.length > 0) return profile.teamID;
    }

    NSString* hostProfilePath = [NSBundle.mainBundle pathForResource:@"embedded"
                                                              ofType:@"mobileprovision"];
    return ProfileAtPath(hostProfilePath).teamID;
}

static BOOL ValidateIdentityAndProfile(MOSAICSigningIdentity* identity,
                                       MOSAICProvisioningProfile* profile,
                                       NSError** error) {
    SecCertificateRef certificate = NULL;
    OSStatus status = SecIdentityCopyCertificate(identity.identity, &certificate);
    if (status != errSecSuccess || certificate == NULL) {
        if (error != nullptr) {
            *error = CertificateError(14, MOSAICL(@"certificate.unable_to_read_certificate"));
        }
        return NO;
    }
    BOOL containsCertificate = MOSAICProvisioningProfileContainsCertificate(profile, certificate);
    CFRelease(certificate);
    if (!containsCertificate) {
        if (error != nullptr) {
            *error = CertificateError(15, MOSAICL(@"certificate.certificate_not_in_profile"));
        }
        return NO;
    }

    if (identity.teamID.length > 0 && ![identity.teamID isEqualToString:profile.teamID]) {
        if (error != nullptr) {
            *error = CertificateError(16, MOSAICLF(@"certificate.certificate_team_mismatch_format",
                                                    identity.teamID, profile.teamID));
        }
        return NO;
    }

    NSString* entitlementTeam = [profile.entitlements[@"com.apple.developer.team-identifier"]
        isKindOfClass:NSString.class]
        ? profile.entitlements[@"com.apple.developer.team-identifier"] : nil;
    if (entitlementTeam.length > 0 && ![entitlementTeam isEqualToString:profile.teamID]) {
        if (error != nullptr) {
            *error = CertificateError(17, MOSAICL(@"certificate.provisioning_entitlements_team_mismatch"));
        }
        return NO;
    }

    NSString* installedTeam = InstalledRunnerTeamID();
    if (installedTeam.length > 0 && ![installedTeam isEqualToString:profile.teamID]) {
        if (error != nullptr) {
            *error = CertificateError(18, MOSAICLF(@"certificate.installed_team_mismatch_format",
                                                    profile.teamID, installedTeam));
        }
        return NO;
    }

    identity.teamID = profile.teamID;
    return YES;
}

static MOSAICSigningIdentity* LoadImportedIdentityForIdentifier(
    NSString* identifier, MOSAICProvisioningProfile** profileOut, NSError** error) {
    NSData* p12 = KeychainDataForAccount(P12AccountForIdentifier(identifier));
    NSData* passwordData = KeychainDataForAccount(PasswordAccountForIdentifier(identifier));
    NSData* provisioningData = KeychainDataForAccount(ProvisioningAccountForIdentifier(identifier));
    NSString* password = passwordData != nil
        ? [[NSString alloc] initWithData:passwordData encoding:NSUTF8StringEncoding]
        : nil;
    if (p12 == nil || password == nil || provisioningData == nil) {
        if (error != nullptr) {
            *error = CertificateError(1, MOSAICL(@"certificate.no_imported_signing_credentials"));
        }
        return nil;
    }

    NSError* innerError = nil;
    MOSAICSigningIdentity* identity = MOSAICLoadSigningIdentity(p12, password, &innerError);
    if (identity == nil) {
        if (error != nullptr) *error = innerError;
        return nil;
    }
    MOSAICProvisioningProfile* profile = ParseProfile(provisioningData, &innerError);
    if (profile == nil || !ValidateIdentityAndProfile(identity, profile, &innerError)) {
        if (error != nullptr) *error = innerError;
        return nil;
    }
    if (profileOut != nullptr) *profileOut = profile;
    return identity;
}

static NSString* SelectedImportedIdentifier(void) {
    NSArray<NSString*>* identifiers = StoredProfileIDs();
    NSString* selected = StringFromKeychainAccount(kActiveProfileAccount);
    if (selected.length > 0 && [identifiers containsObject:selected] &&
        LoadImportedIdentityForIdentifier(selected, nullptr, nil) != nil) {
        return selected;
    }
    for (NSString* identifier in identifiers) {
        if (LoadImportedIdentityForIdentifier(identifier, nullptr, nil) != nil) {
            return identifier;
        }
    }
    return nil;
}

static MOSAICSigningIdentity* LoadImportedIdentity(NSError** error) {
    NSString* identifier = SelectedImportedIdentifier();
    if (identifier.length == 0) {
        if (error != nullptr) {
            *error = CertificateError(1, MOSAICL(@"certificate.no_imported_signing_credentials"));
        }
        return nil;
    }
    return LoadImportedIdentityForIdentifier(identifier, nullptr, error);
}

static MOSAICSigningIdentity* LoadEmbeddedIdentity(NSError** error) {
    NSString* p12Path = EmbeddedP12Path();
    NSString* password = EmbeddedPassword();
    if (p12Path == nil || password == nil) {
        if (error != nullptr) {
            *error = CertificateError(2, MOSAICL(@"certificate.no_bundled_certificate_reinstall_the_app_with"));
        }
        return nil;
    }
    NSData* p12 = [NSData dataWithContentsOfFile:p12Path];
    if (p12 == nil) {
        if (error != nullptr) {
            *error = CertificateError(3, MOSAICL(@"certificate.bundled_certificate_is_unreadable"));
        }
        return nil;
    }
    return MOSAICLoadSigningIdentity(p12, password, error);
}

BOOL MOSAICHasEmbeddedCertificate(void) {
    return EmbeddedP12Path() != nil && EmbeddedPassword() != nil;
}

BOOL MOSAICHasImportedSigningMaterial(void) {
    return StoredProfileIDs().count > 0 || HasLegacyMaterial();
}

BOOL MOSAICValidatePKCS12(NSData* p12Data, NSString* password, NSError** error) {
    return MOSAICLoadSigningIdentity(p12Data, password, error) != nil;
}

NSArray<MOSAICSigningCredentialProfileInfo*>* MOSAICImportedSigningCredentialProfiles(void) {
    NSString* selected = SelectedImportedIdentifier();
    NSMutableArray<MOSAICSigningCredentialProfileInfo*>* result = [NSMutableArray array];
    for (NSString* identifier in StoredProfileIDs()) {
        MOSAICProvisioningProfile* profile = nil;
        MOSAICSigningIdentity* identity =
            LoadImportedIdentityForIdentifier(identifier, &profile, nil);
        if (identity == nil || profile == nil) continue;

        MOSAICSigningCredentialProfileInfo* info =
            [[MOSAICSigningCredentialProfileInfo alloc] init];
        info.identifier = identifier;
        info.certificateDescription = identity.teamID.length > 0
            ? [NSString stringWithFormat:@"%@ (%@)", identity.commonName, identity.teamID]
            : identity.commonName;
        if (profile.name.length > 0 && profile.uuid.length > 0) {
            info.provisioningProfileDescription =
                [NSString stringWithFormat:@"%@ · %@", profile.name, profile.uuid];
        } else {
            info.provisioningProfileDescription =
                profile.name.length > 0 ? profile.name : profile.uuid;
        }
        info.teamID = profile.teamID ?: @"";
        info.active = selected.length > 0 && [selected isEqualToString:identifier];
        [result addObject:info];
    }
    return result;
}

MOSAICCertificateSource MOSAICCertificateSourceActive(void) {
    if (LoadImportedIdentity(nil) != nil) return MOSAICCertificateSourceImported;
    if (MOSAICHasEmbeddedCertificate()) return MOSAICCertificateSourceEmbedded;
    return MOSAICCertificateSourceNone;
}

NSString* MOSAICCertificateDescription(void) {
    NSError* error = nil;
    MOSAICSigningIdentity* identity = MOSAICLoadIdentityForGuests(&error);
    if (identity == nil) return nil;
    if (identity.teamID.length > 0) {
        return [NSString stringWithFormat:@"%@ (%@)", identity.commonName, identity.teamID];
    }
    return identity.commonName;
}

NSString* MOSAICProvisioningProfileDescription(void) {
    NSString* identifier = SelectedImportedIdentifier();
    if (identifier.length == 0) return nil;
    NSData* data = KeychainDataForAccount(ProvisioningAccountForIdentifier(identifier));
    MOSAICProvisioningProfile* profile = data.length > 0
        ? MOSAICParseProvisioningProfile(data, nil) : nil;
    if (profile == nil) return nil;
    if (profile.name.length > 0 && profile.uuid.length > 0) {
        return [NSString stringWithFormat:@"%@ · %@", profile.name, profile.uuid];
    }
    return profile.name.length > 0 ? profile.name : profile.uuid;
}

MOSAICSigningIdentity* MOSAICLoadIdentityForGuests(NSError** error) {
    NSError* importedError = nil;
    MOSAICSigningIdentity* imported = LoadImportedIdentity(&importedError);
    if (imported != nil) return imported;

    NSError* embeddedError = nil;
    MOSAICSigningIdentity* embedded = LoadEmbeddedIdentity(&embeddedError);
    if (embedded != nil) return embedded;
    if (error != nullptr) *error = importedError ?: embeddedError;
    return nil;
}

BOOL MOSAICImportSigningCredentials(NSData* p12Data, NSString* password,
                                    NSData* provisioningProfileData,
                                    NSError** error) {
    NSError* innerError = nil;
    MOSAICSigningIdentity* identity = MOSAICLoadSigningIdentity(p12Data, password, &innerError);
    if (identity == nil) {
        if (error != nullptr) *error = innerError;
        return NO;
    }

    MOSAICProvisioningProfile* profile = ParseProfile(provisioningProfileData, &innerError);
    if (profile == nil || !ValidateIdentityAndProfile(identity, profile, &innerError)) {
        if (error != nullptr) *error = innerError;
        return NO;
    }

    NSString* identifier = NSUUID.UUID.UUIDString.lowercaseString;
    NSString* p12Account = P12AccountForIdentifier(identifier);
    NSString* passwordAccount = PasswordAccountForIdentifier(identifier);
    NSString* provisioningAccount = ProvisioningAccountForIdentifier(identifier);
    NSData* passwordData = [password dataUsingEncoding:NSUTF8StringEncoding] ?: NSData.data;

    NSArray<NSString*>* oldIDs = StoredProfileIDs();
    NSData* oldIndexData = KeychainDataForAccount(kProfilesIndexAccount);
    NSData* oldActiveData = KeychainDataForAccount(kActiveProfileAccount);
    NSMutableArray<NSString*>* newIDs = [oldIDs mutableCopy];
    [newIDs addObject:identifier];

    BOOL stored = StoreKeychainData(p12Data, p12Account) &&
                  StoreKeychainData(passwordData, passwordAccount) &&
                  StoreKeychainData(provisioningProfileData, provisioningAccount) &&
                  StoreProfileIDs(newIDs) &&
                  StoreString(identifier, kActiveProfileAccount);
    if (!stored) {
        DeleteKeychainData(p12Account);
        DeleteKeychainData(passwordAccount);
        DeleteKeychainData(provisioningAccount);
        RestoreKeychainData(oldIndexData, kProfilesIndexAccount);
        RestoreKeychainData(oldActiveData, kActiveProfileAccount);
        if (error != nullptr) {
            *error = CertificateError(4, MOSAICL(@"certificate.unable_to_save_signing_credentials"));
        }
        return NO;
    }
    return YES;
}

BOOL MOSAICSetActiveSigningCredentialProfile(NSString* identifier, NSError** error) {
    if (identifier.length == 0 || ![StoredProfileIDs() containsObject:identifier] ||
        LoadImportedIdentityForIdentifier(identifier, nullptr, error) == nil) {
        if (error != nullptr && *error == nil) {
            *error = CertificateError(1, MOSAICL(@"certificate.no_imported_signing_credentials"));
        }
        return NO;
    }
    if (!StoreString(identifier, kActiveProfileAccount)) {
        if (error != nullptr) {
            *error = CertificateError(4, MOSAICL(@"certificate.unable_to_save_signing_credentials"));
        }
        return NO;
    }
    return YES;
}

BOOL MOSAICRemoveSigningCredentialProfile(NSString* identifier, NSError** error) {
    NSArray<NSString*>* oldIDs = StoredProfileIDs();
    if (identifier.length == 0 || ![oldIDs containsObject:identifier]) {
        if (error != nullptr) {
            *error = CertificateError(1, MOSAICL(@"certificate.no_imported_signing_credentials"));
        }
        return NO;
    }

    NSData* oldP12 = KeychainDataForAccount(P12AccountForIdentifier(identifier));
    NSData* oldPassword = KeychainDataForAccount(PasswordAccountForIdentifier(identifier));
    NSData* oldProvisioning = KeychainDataForAccount(ProvisioningAccountForIdentifier(identifier));
    NSData* oldIndexData = KeychainDataForAccount(kProfilesIndexAccount);
    NSData* oldActiveData = KeychainDataForAccount(kActiveProfileAccount);

    NSMutableArray<NSString*>* newIDs = [oldIDs mutableCopy];
    [newIDs removeObject:identifier];
    DeleteKeychainData(P12AccountForIdentifier(identifier));
    DeleteKeychainData(PasswordAccountForIdentifier(identifier));
    DeleteKeychainData(ProvisioningAccountForIdentifier(identifier));

    if (!StoreProfileIDs(newIDs)) {
        RestoreKeychainData(oldP12, P12AccountForIdentifier(identifier));
        RestoreKeychainData(oldPassword, PasswordAccountForIdentifier(identifier));
        RestoreKeychainData(oldProvisioning, ProvisioningAccountForIdentifier(identifier));
        RestoreKeychainData(oldIndexData, kProfilesIndexAccount);
        if (error != nullptr) {
            *error = CertificateError(4, MOSAICL(@"certificate.unable_to_save_signing_credentials"));
        }
        return NO;
    }

    NSString* oldActive = oldActiveData.length > 0
        ? [[NSString alloc] initWithData:oldActiveData encoding:NSUTF8StringEncoding] : nil;
    if ([oldActive isEqualToString:identifier] || oldActive.length == 0) {
        NSString* replacement = nil;
        for (NSString* candidate in newIDs) {
            if (LoadImportedIdentityForIdentifier(candidate, nullptr, nil) != nil) {
                replacement = candidate;
                break;
            }
        }
        if (replacement.length > 0) {
            if (!StoreString(replacement, kActiveProfileAccount)) {
                RestoreKeychainData(oldP12, P12AccountForIdentifier(identifier));
                RestoreKeychainData(oldPassword, PasswordAccountForIdentifier(identifier));
                RestoreKeychainData(oldProvisioning, ProvisioningAccountForIdentifier(identifier));
                RestoreKeychainData(oldIndexData, kProfilesIndexAccount);
                RestoreKeychainData(oldActiveData, kActiveProfileAccount);
                if (error != nullptr) {
                    *error = CertificateError(4, MOSAICL(@"certificate.unable_to_save_signing_credentials"));
                }
                return NO;
            }
        } else {
            DeleteKeychainData(kActiveProfileAccount);
        }
    }
    return YES;
}

void MOSAICRemoveImportedSigningCredentials(void) {
    for (NSString* identifier in StoredProfileIDs()) {
        DeleteKeychainData(P12AccountForIdentifier(identifier));
        DeleteKeychainData(PasswordAccountForIdentifier(identifier));
        DeleteKeychainData(ProvisioningAccountForIdentifier(identifier));
    }
    DeleteKeychainData(kP12Account);
    DeleteKeychainData(kPasswordAccount);
    DeleteKeychainData(kProvisioningAccount);
    DeleteKeychainData(kProfilesIndexAccount);
    DeleteKeychainData(kActiveProfileAccount);
}
