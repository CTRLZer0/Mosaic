#import "MosaicCertificate.h"

#import <Security/Security.h>
#import "MosaicLocalization.h"

static NSString* const kCertificateService = @"dev.mosaic.signing";
static NSString* const kP12Account = @"imported-p12";
static NSString* const kPasswordAccount = @"imported-p12-password";

static NSString* EmbeddedP12Path(void) {
    return [[NSBundle mainBundle] pathForResource:@"signing" ofType:@"p12"
                                      inDirectory:@"Mosaic"];
}

static NSString* EmbeddedPassword(void) {
    NSString* plistPath =
        [[NSBundle mainBundle] pathForResource:@"signing" ofType:@"plist"
                                   inDirectory:@"Mosaic"];
    if (plistPath == nil) {
        return nil;
    }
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
    if (status != errSecSuccess) {
        return nil;
    }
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
    OSStatus status = SecItemAdd((__bridge CFDictionaryRef)addQuery, NULL);
    return status == errSecSuccess;
}

static BOOL DeleteKeychainData(NSString* account) {
    NSDictionary* deleteQuery = @{
        (__bridge NSString*)kSecClass : (__bridge NSString*)kSecClassGenericPassword,
        (__bridge NSString*)kSecAttrService : kCertificateService,
        (__bridge NSString*)kSecAttrAccount : account,
    };
    return SecItemDelete((__bridge CFDictionaryRef)deleteQuery) == errSecSuccess;
}

static MOSAICSigningIdentity* LoadImportedIdentity(NSError** error) {
    NSData* p12 = KeychainDataForAccount(kP12Account);
    NSData* passwordData = KeychainDataForAccount(kPasswordAccount);
    NSString* password = passwordData != nil
        ? [[NSString alloc] initWithData:passwordData encoding:NSUTF8StringEncoding]
        : nil;
    if (p12 == nil || password == nil) {
        if (error != nullptr) {
            *error = [NSError errorWithDomain:@"dev.mosaic.certificate" code:1 userInfo:@{
                NSLocalizedDescriptionKey : MOSAICL(@"certificate.no_imported_certificate")
            }];
        }
        return nil;
    }
    return MOSAICLoadSigningIdentity(p12, password, error);
}

static MOSAICSigningIdentity* LoadEmbeddedIdentity(NSError** error) {
    NSString* p12Path = EmbeddedP12Path();
    NSString* password = EmbeddedPassword();
    if (p12Path == nil || password == nil) {
        if (error != nullptr) {
            *error = [NSError errorWithDomain:@"dev.mosaic.certificate" code:2 userInfo:@{
                NSLocalizedDescriptionKey :
                    MOSAICL(@"certificate.no_bundled_certificate_reinstall_the_app_with")
            }];
        }
        return nil;
    }
    NSData* p12 = [NSData dataWithContentsOfFile:p12Path];
    if (p12 == nil) {
        if (error != nullptr) {
            *error = [NSError errorWithDomain:@"dev.mosaic.certificate" code:3 userInfo:@{
                NSLocalizedDescriptionKey : MOSAICL(@"certificate.bundled_certificate_is_unreadable")
            }];
        }
        return nil;
    }
    return MOSAICLoadSigningIdentity(p12, password, error);
}

BOOL MOSAICHasEmbeddedCertificate(void) {
    return EmbeddedP12Path() != nil && EmbeddedPassword() != nil;
}

MOSAICCertificateSource MOSAICCertificateSourceActive(void) {
    if (KeychainDataForAccount(kP12Account) != nil) {
        return MOSAICCertificateSourceImported;
    }
    if (MOSAICHasEmbeddedCertificate()) {
        return MOSAICCertificateSourceEmbedded;
    }
    return MOSAICCertificateSourceNone;
}

NSString* MOSAICCertificateDescription(void) {
    NSError* error = nil;
    MOSAICSigningIdentity* identity = MOSAICLoadIdentityForGuests(&error);
    if (identity == nil) {
        return nil;
    }
    if (identity.teamID.length > 0) {
        return [NSString stringWithFormat:@"%@ (%@)", identity.commonName, identity.teamID];
    }
    return identity.commonName;
}

MOSAICSigningIdentity* MOSAICLoadIdentityForGuests(NSError** error) {
    NSError* importedError = nil;
    MOSAICSigningIdentity* imported = LoadImportedIdentity(&importedError);
    if (imported != nil) {
        return imported;
    }
    NSError* embeddedError = nil;
    MOSAICSigningIdentity* embedded = LoadEmbeddedIdentity(&embeddedError);
    if (embedded != nil) {
        return embedded;
    }
    if (error != nullptr) {
        *error = importedError ?: embeddedError;
    }
    return nil;
}

BOOL MOSAICImportCertificate(NSData* p12Data, NSString* password, NSError** error) {
    MOSAICSigningIdentity* identity = MOSAICLoadSigningIdentity(p12Data, password, error);
    if (identity == nil) {
        return NO;
    }
    if (!StoreKeychainData(p12Data, kP12Account) ||
        !StoreKeychainData([password dataUsingEncoding:NSUTF8StringEncoding],
                           kPasswordAccount)) {
        if (error != nullptr) {
            *error = [NSError errorWithDomain:@"dev.mosaic.certificate" code:4 userInfo:@{
                NSLocalizedDescriptionKey : MOSAICL(@"certificate.unable_to_save_the_certificate")
            }];
        }
        return NO;
    }
    return YES;
}

void MOSAICRemoveImportedCertificate(void) {
    DeleteKeychainData(kP12Account);
    DeleteKeychainData(kPasswordAccount);
}
