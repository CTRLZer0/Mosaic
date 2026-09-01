/*
 * Mosaic — Security compatibility surface
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: Typed macOS Security and Keychain fallbacks unavailable on iOS.
 * Changelog:
 * - 2026-08-27 — move Security fallbacks out of the framework umbrella.
 */

#import <Foundation/Foundation.h>

#include <stdint.h>
#include <stdio.h>

typedef struct MosaicAuthorizationOpaqueRef* MosaicAuthorizationRef;
typedef uint32_t AuthorizationFlags;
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
static const OSStatus kMosaicAuthorizationDenied = -60005;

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
