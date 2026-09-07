/*
 * Mosaic — Security compatibility surface
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: Typed macOS Security and Keychain fallbacks unavailable on iOS.
 * Changelog:
 * - 2026-09-04 — add Xcode 27 certificate/import/keychain desktop contracts to MU.
 * - 2026-08-27 — move Security fallbacks out of the framework umbrella.
 */

#import <Foundation/Foundation.h>

#include <stdint.h>
#include <stdio.h>

typedef struct MosaicAuthorizationOpaqueRef* MosaicAuthorizationRef;
typedef uint32_t AuthorizationFlags;
typedef struct { char bytes[32]; } MosaicAuthorizationExternalForm;
typedef struct {
    const char* name;
    uint32_t valueLength;
    void* value;
    uint32_t flags;
} AuthorizationItem;
typedef struct {
    uint32_t count;
    AuthorizationItem* items;
} AuthorizationItemSet;
typedef AuthorizationItemSet MosaicAuthorizationRights;
typedef AuthorizationItemSet MosaicAuthorizationEnvironment;

typedef void* MosaicSecACLRef;
typedef void* MosaicSecAccessRef;
typedef void* MosaicSecCertificateRef;
typedef void* MosaicSecCodeRef;
typedef void* MosaicSecIdentityRef;
typedef void* MosaicSecKeychainItemRef;
typedef void* MosaicSecKeychainRef;
typedef void* MosaicSecTrustedApplicationRef;
typedef uint32_t MosaicSecExternalFormat;
typedef uint32_t MosaicSecExternalItemType;
typedef uint32_t MosaicSecItemImportExportFlags;
typedef uint32_t MosaicSecProtocolType;
typedef uint32_t MosaicSecAuthenticationType;
typedef uint32_t SecCSFlags;
typedef uint32_t SecItemClass;
typedef uint32_t MosaicSecKeychainStatus;
typedef uint32_t SecKeychainEventMask;
typedef uint32_t SecKeychainPromptSelector;
typedef struct {
    uint32_t tag;
    uint32_t length;
    void* data;
} MosaicSecKeychainAttribute;
typedef struct {
    uint32_t count;
    MosaicSecKeychainAttribute* attr;
} MosaicSecKeychainAttributeList;
typedef int32_t SecTrustSettingsDomain;
typedef int32_t OSStatus;
typedef OSStatus (*SecKeychainCallback)(uint32_t event, void* info, void* context);

static const OSStatus kMosaicSecurityUnavailable = -4;
static const OSStatus kMosaicErrSecParam = -50;
static const OSStatus kMosaicErrSecDuplicateItem = -25299;
static const OSStatus kMosaicErrSecItemNotFound = -25300;

/* Native iOS Security primitives intentionally declared by ABI here.  The
 * desktop-only declarations are absent from the iOS SDK, while these symbols
 * are stable public Security.framework exports and are linked into MU. */
extern const CFStringRef kSecClass;
extern const CFStringRef kSecClassCertificate;
extern const CFStringRef kSecValueRef;
extern OSStatus SecItemAdd(CFDictionaryRef attributes, CFTypeRef* result);

/* macOS-only certificate value keys used by DVTFoundation.  These values are
 * taken from Apple Security.framework and keep SecCertificateCopyValues callers
 * on the same semantic keys while MU re-exports the native iOS Security API. */
__attribute__((used, visibility("default")))
const CFStringRef kSecOIDX509V1SubjectName = CFSTR("2.16.840.1.113741.2.1.1.1.8");
__attribute__((used, visibility("default")))
const CFStringRef kSecOIDX509V1ValidityNotAfter = CFSTR("2.16.840.1.113741.2.1.1.1.7");
__attribute__((used, visibility("default")))
const CFStringRef kSecOIDX509V1ValidityNotBefore = CFSTR("2.16.840.1.113741.2.1.1.1.6");
static const OSStatus kMosaicAuthorizationDenied = -60005;
static const OSStatus kMosaicAuthorizationInvalidSet = -60001;
static const OSStatus kMosaicAuthorizationInvalidRef = -60002;
static const OSStatus kMosaicAuthorizationInternalizeNotAllowed = -60010;

__attribute__((used, visibility("default")))
OSStatus AuthorizationCreate(const MosaicAuthorizationRights* rights,
                             const MosaicAuthorizationEnvironment* environment,
                             AuthorizationFlags flags,
                             MosaicAuthorizationRef* authorization) {
    (void)rights;
    (void)environment;
    (void)flags;
    if (authorization != NULL) {
        *authorization = NULL;
    }
    return kMosaicAuthorizationDenied;
}

__attribute__((used, visibility("default")))
OSStatus AuthorizationCopyRights(MosaicAuthorizationRef authorization,
                                  const MosaicAuthorizationRights* rights,
                                  const MosaicAuthorizationEnvironment* environment,
                                  AuthorizationFlags flags,
                                  MosaicAuthorizationRights** authorizedRights) {
    (void)authorization;
    (void)rights;
    (void)environment;
    (void)flags;
    if (authorizedRights != NULL) {
        *authorizedRights = NULL;
    }
    return kMosaicAuthorizationDenied;
}

__attribute__((used, visibility("default")))
OSStatus AuthorizationFree(MosaicAuthorizationRef authorization, AuthorizationFlags flags) {
    (void)flags;
    return authorization == NULL ? -60002 : 0;
}

__attribute__((used, visibility("default")))
OSStatus AuthorizationMakeExternalForm(MosaicAuthorizationRef authorization,
                                       MosaicAuthorizationExternalForm* externalForm) {
    if (externalForm != NULL) {
        __builtin_memset(externalForm->bytes, 0, sizeof(externalForm->bytes));
    }
    return authorization == NULL ? kMosaicAuthorizationInvalidRef
                                 : kMosaicAuthorizationDenied;
}

__attribute__((used, visibility("default")))
OSStatus AuthorizationCreateFromExternalForm(const MosaicAuthorizationExternalForm* externalForm,
                                              MosaicAuthorizationRef* authorization) {
    (void)externalForm;
    if (authorization != NULL) *authorization = NULL;
    if (externalForm == NULL || authorization == NULL) {
        return kMosaicAuthorizationInvalidRef;
    }
    return kMosaicAuthorizationInternalizeNotAllowed;
}

__attribute__((used, visibility("default")))
OSStatus AuthorizationFreeItemSet(AuthorizationItemSet* set) {
    /* Mosaic never allocates AuthorizationItemSet storage.  Treat a non-null
     * set as already released so callers can follow the macOS cleanup path
     * without freeing storage owned by an unrelated allocator. */
    return set == NULL ? kMosaicAuthorizationInvalidSet : 0;
}

__attribute__((used, visibility("default")))
OSStatus AuthorizationExecuteWithPrivileges(MosaicAuthorizationRef authorization,
                                            const char* pathToTool,
                                            AuthorizationFlags options,
                                            char* const* arguments,
                                            FILE** communicationsPipe) {
    (void)authorization;
    (void)pathToTool;
    (void)options;
    (void)arguments;
    if (communicationsPipe != NULL) {
        *communicationsPipe = NULL;
    }
    return kMosaicAuthorizationDenied;
}

__attribute__((used, visibility("default")))
OSStatus AuthorizationRightGet(const char* rightName, CFDictionaryRef* rightDefinition) {
    (void)rightName;
    if (rightDefinition != NULL) {
        *rightDefinition = NULL;
    }
    return kMosaicSecurityUnavailable;
}

__attribute__((used, visibility("default")))
OSStatus AuthorizationRightSet(MosaicAuthorizationRef authorization, const char* rightName,
                               CFTypeRef rightDefinition, CFStringRef descriptionKey,
                               CFBundleRef bundle, CFStringRef localeTableName) {
    (void)authorization;
    (void)rightName;
    (void)rightDefinition;
    (void)descriptionKey;
    (void)bundle;
    (void)localeTableName;
    return kMosaicSecurityUnavailable;
}

__attribute__((used, visibility("default")))
OSStatus SecACLCopyContents(MosaicSecACLRef acl, CFArrayRef* applicationList,
                            CFStringRef* description,
                            SecKeychainPromptSelector* promptSelector) {
    (void)acl;
    if (applicationList != NULL) *applicationList = NULL;
    if (description != NULL) *description = NULL;
    if (promptSelector != NULL) *promptSelector = 0;
    return kMosaicSecurityUnavailable;
}

__attribute__((used, visibility("default")))
OSStatus SecACLSetContents(MosaicSecACLRef acl, CFArrayRef applicationList,
                           CFStringRef description,
                           SecKeychainPromptSelector promptSelector) {
    (void)acl;
    (void)applicationList;
    (void)description;
    (void)promptSelector;
    return kMosaicSecurityUnavailable;
}

__attribute__((used, visibility("default")))
OSStatus SecAccessCopyACLList(MosaicSecAccessRef access, CFArrayRef* aclList) {
    (void)access;
    if (aclList != NULL) *aclList = NULL;
    return kMosaicSecurityUnavailable;
}

__attribute__((used, visibility("default")))
OSStatus SecAccessCreate(CFStringRef descriptor, CFArrayRef trustedList,
                         MosaicSecAccessRef* access) {
    (void)descriptor;
    (void)trustedList;
    if (access != NULL) *access = NULL;
    return kMosaicSecurityUnavailable;
}

__attribute__((used, visibility("default")))
OSStatus SecCodeCopyGuestWithAttributes(MosaicSecCodeRef host, CFDictionaryRef attributes,
                                         SecCSFlags flags, MosaicSecCodeRef* guest) {
    (void)host;
    (void)attributes;
    (void)flags;
    if (guest != NULL) *guest = NULL;
    return kMosaicSecurityUnavailable;
}

__attribute__((used, visibility("default")))
MosaicSecIdentityRef SecIdentityCopyPreferred(CFStringRef name, CFArrayRef keyUsage,
                                        CFArrayRef validIssuers) {
    (void)name;
    (void)keyUsage;
    (void)validIssuers;
    return NULL;
}

__attribute__((used, visibility("default")))
OSStatus SecKeychainAddCallback(SecKeychainCallback callback,
                                SecKeychainEventMask eventMask, void* context) {
    (void)callback;
    (void)eventMask;
    (void)context;
    return kMosaicSecurityUnavailable;
}

__attribute__((used, visibility("default")))
OSStatus SecKeychainCopyDefault(MosaicSecKeychainRef* keychain) {
    if (keychain != NULL) *keychain = NULL;
    return kMosaicSecurityUnavailable;
}

/* macOS SDK SecKeychain.h / SecKeychainItem.h declarations. iOS has no
 * desktop keychain domain or item model; report errSecUnimplemented, preserving
 * the same contract as CopyDefault/FindGenericPassword. Callers can select
 * their file-based credential backend instead. Never report a stored secret. */
__attribute__((used, visibility("default")))
OSStatus SecKeychainCopyDomainDefault(int domain, MosaicSecKeychainRef* keychain) {
    (void)domain;
    if (keychain != NULL) *keychain = NULL;
    return keychain == NULL ? kMosaicErrSecParam : kMosaicSecurityUnavailable;
}

__attribute__((used, visibility("default")))
OSStatus SecKeychainAddGenericPassword(MosaicSecKeychainRef keychain,
                                       uint32_t serviceNameLength, const char* serviceName,
                                       uint32_t accountNameLength, const char* accountName,
                                       uint32_t passwordLength, const void* passwordData,
                                       MosaicSecKeychainItemRef* itemRef) {
    (void)keychain;
    (void)serviceNameLength; (void)serviceName;
    (void)accountNameLength; (void)accountName;
    (void)passwordLength; (void)passwordData;
    if (itemRef != NULL) *itemRef = NULL;
    return kMosaicSecurityUnavailable;
}

__attribute__((used, visibility("default")))
OSStatus SecKeychainItemModifyAttributesAndData(MosaicSecKeychainItemRef item,
                                              const MosaicSecKeychainAttributeList* attributes,
                                              uint32_t length, const void* data) {
    (void)item; (void)attributes; (void)length; (void)data;
    return kMosaicSecurityUnavailable;
}

__attribute__((used, visibility("default")))
OSStatus SecKeychainFindGenericPassword(CFTypeRef keychainOrArray,
                                        uint32_t serviceNameLength,
                                        const char* serviceName,
                                        uint32_t accountNameLength,
                                        const char* accountName,
                                        uint32_t* passwordLength,
                                        void** passwordData,
                                        MosaicSecKeychainItemRef* itemRef) {
    (void)keychainOrArray;
    (void)serviceNameLength;
    (void)serviceName;
    (void)accountNameLength;
    (void)accountName;
    if (passwordLength != NULL) *passwordLength = 0;
    if (passwordData != NULL) *passwordData = NULL;
    if (itemRef != NULL) *itemRef = NULL;
    return kMosaicSecurityUnavailable;
}

__attribute__((used, visibility("default")))
OSStatus SecKeychainGetStatus(MosaicSecKeychainRef keychain, MosaicSecKeychainStatus* status) {
    (void)keychain;
    if (status != NULL) *status = 0;
    return kMosaicSecurityUnavailable;
}

__attribute__((used, visibility("default")))
OSStatus SecKeychainGetUserInteractionAllowed(uint8_t* state) {
    if (state != NULL) *state = 0;
    return kMosaicSecurityUnavailable;
}

__attribute__((used, visibility("default")))
OSStatus SecKeychainSetUserInteractionAllowed(uint8_t state) {
    (void)state;
    return kMosaicSecurityUnavailable;
}

__attribute__((used, visibility("default")))
OSStatus SecKeychainItemCopyKeychain(MosaicSecKeychainItemRef item,
                                     MosaicSecKeychainRef* keychain) {
    (void)item;
    if (keychain != NULL) *keychain = NULL;
    return kMosaicSecurityUnavailable;
}

__attribute__((used, visibility("default")))
OSStatus SecKeychainItemCreateFromContent(SecItemClass itemClass,
                                          MosaicSecKeychainAttributeList* attributes,
                                          uint32_t length, const void* data,
                                          MosaicSecKeychainRef keychain,
                                          MosaicSecAccessRef access,
                                          MosaicSecKeychainItemRef* item) {
    (void)itemClass;
    (void)attributes;
    (void)length;
    (void)data;
    (void)keychain;
    (void)access;
    if (item != NULL) *item = NULL;
    return kMosaicSecurityUnavailable;
}

__attribute__((used, visibility("default")))
OSStatus SecKeychainItemDelete(MosaicSecKeychainItemRef item) {
    (void)item;
    return kMosaicSecurityUnavailable;
}

__attribute__((used, visibility("default")))
OSStatus SecKeychainItemFreeContent(MosaicSecKeychainAttributeList* attributes, void* data) {
    (void)attributes;
    (void)data;
    return 0;
}

__attribute__((used, visibility("default")))
OSStatus SecTrustSettingsCopyCertificates(SecTrustSettingsDomain domain,
                                          CFArrayRef* certificates) {
    (void)domain;
    if (certificates != NULL) *certificates = NULL;
    return kMosaicSecurityUnavailable;
}

__attribute__((used, visibility("default")))
OSStatus SecTrustSettingsCopyTrustSettings(MosaicSecCertificateRef certificate,
                                           SecTrustSettingsDomain domain,
                                           CFArrayRef* settings) {
    (void)certificate;
    (void)domain;
    if (settings != NULL) *settings = NULL;
    return kMosaicSecurityUnavailable;
}

#pragma mark - Xcode desktop Security contracts

__attribute__((used, visibility("default")))
OSStatus SecCertificateAddToKeychain(MosaicSecCertificateRef certificate,
                                     MosaicSecKeychainRef keychain) {
    (void)keychain;
    if (certificate == NULL) return kMosaicErrSecParam;
    const void* keys[] = { kSecClass, kSecValueRef };
    const void* values[] = { kSecClassCertificate, certificate };
    CFDictionaryRef query = CFDictionaryCreate(kCFAllocatorDefault,
                                                keys, values, 2,
                                                &kCFTypeDictionaryKeyCallBacks,
                                                &kCFTypeDictionaryValueCallBacks);
    if (query == NULL) return kMosaicSecurityUnavailable;
    OSStatus status = SecItemAdd(query, NULL);
    CFRelease(query);
    return status == kMosaicErrSecDuplicateItem ? 0 : status;
}

__attribute__((used, visibility("default")))
CFDictionaryRef SecCertificateCopyValues(MosaicSecCertificateRef certificate,
                                         CFArrayRef keys,
                                         CFErrorRef* error) {
    (void)keys;
    if (error != NULL) *error = NULL;
    if (certificate == NULL) return NULL;
    return CFDictionaryCreate(kCFAllocatorDefault, NULL, NULL, 0,
                              &kCFTypeDictionaryKeyCallBacks,
                              &kCFTypeDictionaryValueCallBacks);
}

__attribute__((used, visibility("default")))
OSStatus SecIdentityCreateWithCertificate(CFTypeRef keychainOrArray,
                                          MosaicSecCertificateRef certificate,
                                          MosaicSecIdentityRef* identity) {
    (void)keychainOrArray;
    (void)certificate;
    if (identity != NULL) *identity = NULL;
    return certificate == NULL ? kMosaicErrSecParam : kMosaicErrSecItemNotFound;
}

__attribute__((used, visibility("default")))
OSStatus SecItemExport(CFTypeRef itemOrArray, MosaicSecExternalFormat outputFormat,
                       MosaicSecItemImportExportFlags flags, const void* keyParams,
                       CFDataRef* exportedData) {
    (void)itemOrArray; (void)outputFormat; (void)flags; (void)keyParams;
    if (exportedData != NULL) *exportedData = NULL;
    return kMosaicSecurityUnavailable;
}

__attribute__((used, visibility("default")))
OSStatus SecItemImport(CFDataRef importedData, CFStringRef fileNameOrExtension,
                       MosaicSecExternalFormat* inputFormat,
                       MosaicSecExternalItemType* itemType,
                       MosaicSecItemImportExportFlags flags, const void* keyParams,
                       MosaicSecKeychainRef importKeychain, CFArrayRef* outItems) {
    (void)importedData; (void)fileNameOrExtension; (void)inputFormat;
    (void)itemType; (void)flags; (void)keyParams; (void)importKeychain;
    if (outItems != NULL) *outItems = NULL;
    return importedData == NULL ? kMosaicErrSecParam : kMosaicSecurityUnavailable;
}

__attribute__((used, visibility("default")))
OSStatus SecKeychainAddInternetPassword(MosaicSecKeychainRef keychain,
                                        uint32_t serverNameLength, const char* serverName,
                                        uint32_t securityDomainLength, const char* securityDomain,
                                        uint32_t accountNameLength, const char* accountName,
                                        uint32_t pathLength, const char* path, uint16_t port,
                                        MosaicSecProtocolType protocol,
                                        MosaicSecAuthenticationType authenticationType,
                                        uint32_t passwordLength, const void* passwordData,
                                        MosaicSecKeychainItemRef* itemRef) {
    (void)keychain; (void)serverNameLength; (void)serverName;
    (void)securityDomainLength; (void)securityDomain; (void)accountNameLength;
    (void)accountName; (void)pathLength; (void)path; (void)port; (void)protocol;
    (void)authenticationType; (void)passwordLength; (void)passwordData;
    if (itemRef != NULL) *itemRef = NULL;
    return kMosaicSecurityUnavailable;
}

__attribute__((used, visibility("default")))
OSStatus SecKeychainCopySearchList(CFArrayRef* searchList) {
    if (searchList == NULL) return kMosaicErrSecParam;
    *searchList = CFArrayCreate(kCFAllocatorDefault, NULL, 0, &kCFTypeArrayCallBacks);
    return *searchList == NULL ? kMosaicSecurityUnavailable : 0;
}

__attribute__((used, visibility("default")))
OSStatus SecKeychainCreate(const char* pathName, uint32_t passwordLength,
                           const void* password, uint8_t promptUser,
                           MosaicSecAccessRef initialAccess,
                           MosaicSecKeychainRef* keychain) {
    (void)pathName; (void)passwordLength; (void)password;
    (void)promptUser; (void)initialAccess;
    if (keychain != NULL) *keychain = NULL;
    return keychain == NULL ? kMosaicErrSecParam : kMosaicSecurityUnavailable;
}

__attribute__((used, visibility("default")))
OSStatus SecKeychainDelete(CFTypeRef keychainOrArray) {
    /* iOS has no file-backed SecKeychain model corresponding to macOS. */
    return keychainOrArray == NULL ? -25295 : kMosaicSecurityUnavailable;
}

__attribute__((used, visibility("default")))
OSStatus SecKeychainFindInternetPassword(CFTypeRef keychainOrArray,
                                         uint32_t serverNameLength, const char* serverName,
                                         uint32_t securityDomainLength, const char* securityDomain,
                                         uint32_t accountNameLength, const char* accountName,
                                         uint32_t pathLength, const char* path, uint16_t port,
                                         MosaicSecProtocolType protocol,
                                         MosaicSecAuthenticationType authenticationType,
                                         uint32_t* passwordLength, void** passwordData,
                                         MosaicSecKeychainItemRef* itemRef) {
    (void)keychainOrArray; (void)serverNameLength; (void)serverName;
    (void)securityDomainLength; (void)securityDomain; (void)accountNameLength;
    (void)accountName; (void)pathLength; (void)path; (void)port; (void)protocol;
    (void)authenticationType;
    if (passwordLength != NULL) *passwordLength = 0;
    if (passwordData != NULL) *passwordData = NULL;
    if (itemRef != NULL) *itemRef = NULL;
    return kMosaicErrSecItemNotFound;
}

__attribute__((used, visibility("default")))
OSStatus SecKeychainGetPath(MosaicSecKeychainRef keychain, uint32_t* ioPathLength,
                            char* pathName) {
    (void)keychain;
    if (ioPathLength == NULL) return kMosaicErrSecParam;
    uint32_t capacity = *ioPathLength;
    *ioPathLength = 0;
    if (pathName != NULL && capacity > 0) pathName[0] = '\0';
    return kMosaicSecurityUnavailable;
}

__attribute__((used, visibility("default")))
OSStatus SecKeychainItemModifyContent(MosaicSecKeychainItemRef item,
                                      const MosaicSecKeychainAttributeList* attributes,
                                      uint32_t length, const void* data) {
    (void)item; (void)attributes; (void)length; (void)data;
    return kMosaicSecurityUnavailable;
}

__attribute__((used, visibility("default")))
OSStatus SecKeychainOpen(const char* pathName, MosaicSecKeychainRef* keychain) {
    (void)pathName;
    if (keychain != NULL) *keychain = NULL;
    return keychain == NULL ? kMosaicErrSecParam : kMosaicSecurityUnavailable;
}

__attribute__((used, visibility("default")))
OSStatus SecKeychainSetSearchList(CFArrayRef searchList) {
    return searchList == NULL ? kMosaicErrSecParam : 0;
}

__attribute__((used, visibility("default")))
OSStatus SecKeychainSetSettings(MosaicSecKeychainRef keychain, const void* settings) {
    (void)keychain;
    return settings == NULL ? kMosaicErrSecParam : kMosaicSecurityUnavailable;
}

__attribute__((used, visibility("default")))
OSStatus SecKeychainUnlock(MosaicSecKeychainRef keychain, uint32_t passwordLength,
                           const void* password, uint8_t usePassword) {
    (void)keychain; (void)passwordLength; (void)password; (void)usePassword;
    return kMosaicSecurityUnavailable;
}

__attribute__((used, visibility("default")))
OSStatus SecTrustSettingsSetTrustSettings(MosaicSecCertificateRef certificate,
                                          SecTrustSettingsDomain domain,
                                          CFTypeRef trustSettingsDictOrArray) {
    (void)domain;
    (void)trustSettingsDictOrArray;
    return certificate == NULL ? kMosaicErrSecParam : kMosaicSecurityUnavailable;
}

__attribute__((used, visibility("default")))
OSStatus SecTrustSettingsRemoveTrustSettings(MosaicSecCertificateRef certificate,
                                             SecTrustSettingsDomain domain) {
    (void)domain;
    return certificate == NULL ? kMosaicErrSecParam : kMosaicSecurityUnavailable;
}

__attribute__((used, visibility("default")))
OSStatus SecTrustedApplicationCreateFromPath(const char* path,
                                             MosaicSecTrustedApplicationRef* app) {
    (void)path;
    if (app != NULL) *app = NULL;
    return app == NULL ? kMosaicErrSecParam : kMosaicSecurityUnavailable;
}
