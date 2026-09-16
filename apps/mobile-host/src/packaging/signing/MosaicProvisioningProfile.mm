#import "MosaicProvisioningProfile.h"

NSErrorDomain const MOSAICProvisioningProfileErrorDomain =
    @"dev.mosaic.provisioning-profile";

static NSError* ProfileError(MOSAICProvisioningProfileError code, NSString* message) {
    return [NSError errorWithDomain:MOSAICProvisioningProfileErrorDomain
                               code:code
                           userInfo:@{NSLocalizedDescriptionKey : message}];
}

static NSDictionary<NSString*, id>* ParsePlist(NSData* data) {
    if (data.length == 0) return nil;
    id object = [NSPropertyListSerialization propertyListWithData:data
                                                          options:NSPropertyListImmutable
                                                           format:nil
                                                            error:nil];
    return [object isKindOfClass:NSDictionary.class] ? object : nil;
}

typedef struct {
    uint8_t tag;
    NSRange value;
    NSRange tlv;
} MOSAICProfileTLV;

static BOOL ReadProfileTLV(const uint8_t* bytes, NSUInteger limit, NSUInteger* offset,
                           MOSAICProfileTLV* tlv) {
    if (bytes == nullptr || offset == nullptr || tlv == nullptr || *offset >= limit) return NO;
    const NSUInteger start = *offset;
    const uint8_t tag = bytes[(*offset)++];
    if (*offset >= limit) return NO;
    const uint8_t lengthByte = bytes[(*offset)++];
    NSUInteger valueLength = 0;
    if ((lengthByte & 0x80u) == 0) {
        valueLength = lengthByte;
    } else {
        const NSUInteger count = lengthByte & 0x7fu;
        if (count == 0 || count > 4 || count > limit - *offset) return NO;
        for (NSUInteger index = 0; index < count; ++index)
            valueLength = (valueLength << 8u) | bytes[*offset + index];
        *offset += count;
    }
    if (valueLength > limit - *offset) return NO;
    tlv->tag = tag;
    tlv->value = NSMakeRange(*offset, valueLength);
    *offset += valueLength;
    tlv->tlv = NSMakeRange(start, *offset - start);
    return YES;
}

static BOOL ProfileOIDEquals(const uint8_t* bytes, MOSAICProfileTLV tlv,
                             const uint8_t* oid, NSUInteger oidLength) {
    return tlv.tag == 0x06 && tlv.value.length == oidLength &&
        memcmp(bytes + tlv.value.location, oid, oidLength) == 0;
}

static NSData* CMSProvisioningContent(NSData* data) {
    if (data.length == 0) return nil;
    static const uint8_t kSignedDataOID[] = {0x2a,0x86,0x48,0x86,0xf7,0x0d,0x01,0x07,0x02};
    static const uint8_t kDataOID[] = {0x2a,0x86,0x48,0x86,0xf7,0x0d,0x01,0x07,0x01};
    const uint8_t* bytes = static_cast<const uint8_t*>(data.bytes);
    const NSUInteger length = data.length;
    NSUInteger cursor = 0;
    MOSAICProfileTLV outer{};
    if (!ReadProfileTLV(bytes, length, &cursor, &outer) || outer.tag != 0x30 || cursor != length)
        return nil;

    const NSUInteger outerEnd = NSMaxRange(outer.value);
    cursor = outer.value.location;
    MOSAICProfileTLV contentType{}, explicitSigned{};
    if (!ReadProfileTLV(bytes, outerEnd, &cursor, &contentType) ||
        !ProfileOIDEquals(bytes, contentType, kSignedDataOID, sizeof(kSignedDataOID)) ||
        !ReadProfileTLV(bytes, outerEnd, &cursor, &explicitSigned) || explicitSigned.tag != 0xa0 ||
        cursor != outerEnd) return nil;

    NSUInteger signedCursor = explicitSigned.value.location;
    const NSUInteger explicitEnd = NSMaxRange(explicitSigned.value);
    MOSAICProfileTLV signedData{};
    if (!ReadProfileTLV(bytes, explicitEnd, &signedCursor, &signedData) || signedData.tag != 0x30 ||
        signedCursor != explicitEnd) return nil;

    signedCursor = signedData.value.location;
    const NSUInteger signedEnd = NSMaxRange(signedData.value);
    MOSAICProfileTLV version{}, digests{}, encapsulated{};
    if (!ReadProfileTLV(bytes, signedEnd, &signedCursor, &version) || version.tag != 0x02 ||
        !ReadProfileTLV(bytes, signedEnd, &signedCursor, &digests) || digests.tag != 0x31 ||
        !ReadProfileTLV(bytes, signedEnd, &signedCursor, &encapsulated) || encapsulated.tag != 0x30)
        return nil;

    NSUInteger contentCursor = encapsulated.value.location;
    const NSUInteger contentEnd = NSMaxRange(encapsulated.value);
    MOSAICProfileTLV eContentType{}, explicitContent{};
    if (!ReadProfileTLV(bytes, contentEnd, &contentCursor, &eContentType) ||
        !ProfileOIDEquals(bytes, eContentType, kDataOID, sizeof(kDataOID)) ||
        !ReadProfileTLV(bytes, contentEnd, &contentCursor, &explicitContent) ||
        explicitContent.tag != 0xa0 || contentCursor != contentEnd) return nil;

    NSUInteger octetCursor = explicitContent.value.location;
    const NSUInteger explicitContentEnd = NSMaxRange(explicitContent.value);
    MOSAICProfileTLV octets{};
    if (!ReadProfileTLV(bytes, explicitContentEnd, &octetCursor, &octets) || octets.tag != 0x04 ||
        octetCursor != explicitContentEnd || octets.value.length == 0) return nil;

    while (signedCursor < signedEnd && (bytes[signedCursor] == 0xa0 || bytes[signedCursor] == 0xa1)) {
        MOSAICProfileTLV optional{};
        if (!ReadProfileTLV(bytes, signedEnd, &signedCursor, &optional)) return nil;
    }
    MOSAICProfileTLV signerInfos{};
    if (!ReadProfileTLV(bytes, signedEnd, &signedCursor, &signerInfos) || signerInfos.tag != 0x31 ||
        signerInfos.value.length == 0 || signedCursor != signedEnd) return nil;

    return [data subdataWithRange:octets.value];
}

static NSString* TeamIdentifier(NSDictionary<NSString*, id>* plist,
                                NSDictionary<NSString*, id>* entitlements) {
    NSArray* teams = [plist[@"TeamIdentifier"] isKindOfClass:NSArray.class]
        ? plist[@"TeamIdentifier"] : nil;
    NSString* team = [teams.firstObject isKindOfClass:NSString.class]
        ? teams.firstObject : nil;
    if (team.length == 0) {
        id entitlementTeam = entitlements[@"com.apple.developer.team-identifier"];
        if ([entitlementTeam isKindOfClass:NSString.class]) team = entitlementTeam;
    }
    return team != nil ? team : @"";
}

@interface MOSAICProvisioningProfile ()
@property(nonatomic, copy, readwrite) NSData* rawData;
@property(nonatomic, copy, readwrite) NSString* name;
@property(nonatomic, copy, readwrite) NSString* uuid;
@property(nonatomic, copy, readwrite) NSString* teamID;
@property(nonatomic, strong, readwrite) NSDate* expirationDate;
@property(nonatomic, copy, readwrite) NSArray<NSData*>* developerCertificates;
@property(nonatomic, copy, readwrite) NSDictionary<NSString*, id>* entitlements;
@end

@implementation MOSAICProvisioningProfile
@end

MOSAICProvisioningProfile* MOSAICParseProvisioningProfile(NSData* data, NSError** error) {
    NSData* content = CMSProvisioningContent(data);
    NSDictionary<NSString*, id>* plist = content != nil ? ParsePlist(content) : nil;
    if (plist == nil) {
        if (error != nullptr) {
            *error = ProfileError(MOSAICProvisioningProfileErrorInvalidContainer,
                                  @"The selected file is not a valid provisioning profile.");
        }
        return nil;
    }

    NSDictionary<NSString*, id>* entitlements =
        [plist[@"Entitlements"] isKindOfClass:NSDictionary.class]
            ? plist[@"Entitlements"] : @{};
    NSString* teamID = TeamIdentifier(plist, entitlements);
    if (teamID.length == 0) {
        if (error != nullptr) {
            *error = ProfileError(MOSAICProvisioningProfileErrorMissingTeamIdentifier,
                                  @"The provisioning profile has no Team ID.");
        }
        return nil;
    }

    NSDate* expiration = [plist[@"ExpirationDate"] isKindOfClass:NSDate.class]
        ? plist[@"ExpirationDate"] : nil;
    if (expiration == nil || [expiration timeIntervalSinceNow] <= 0) {
        if (error != nullptr) {
            *error = ProfileError(MOSAICProvisioningProfileErrorExpired,
                                  @"The provisioning profile is expired or has no valid expiration date.");
        }
        return nil;
    }

    NSArray* rawCertificates = [plist[@"DeveloperCertificates"] isKindOfClass:NSArray.class]
        ? plist[@"DeveloperCertificates"] : nil;
    NSMutableArray<NSData*>* certificates = [NSMutableArray array];
    for (id candidate in rawCertificates) {
        if ([candidate isKindOfClass:NSData.class] && [candidate length] > 0) {
            [certificates addObject:candidate];
        }
    }
    if (certificates.count == 0) {
        if (error != nullptr) {
            *error = ProfileError(MOSAICProvisioningProfileErrorMissingDeveloperCertificates,
                                  @"The provisioning profile contains no developer certificates.");
        }
        return nil;
    }

    MOSAICProvisioningProfile* profile = [[MOSAICProvisioningProfile alloc] init];
    profile.rawData = [data copy];
    profile.name = [plist[@"Name"] isKindOfClass:NSString.class] ? plist[@"Name"] : @"";
    profile.uuid = [plist[@"UUID"] isKindOfClass:NSString.class] ? plist[@"UUID"] : @"";
    profile.teamID = teamID;
    profile.expirationDate = expiration;
    profile.developerCertificates = certificates;
    profile.entitlements = entitlements;
    return profile;
}

BOOL MOSAICProvisioningProfileContainsCertificate(MOSAICProvisioningProfile* profile,
                                                  SecCertificateRef certificate) {
    if (profile == nil || certificate == NULL) return NO;
    NSData* certificateData = CFBridgingRelease(SecCertificateCopyData(certificate));
    if (certificateData.length == 0) return NO;
    for (NSData* allowed in profile.developerCertificates) {
        if ([allowed isEqualToData:certificateData]) return YES;
    }
    return NO;
}
