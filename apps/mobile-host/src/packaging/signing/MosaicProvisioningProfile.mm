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

static NSData* EmbeddedPlistData(NSData* data) {
    NSData* xmlStart = [@"<?xml" dataUsingEncoding:NSUTF8StringEncoding];
    NSData* plistStart = [@"<plist" dataUsingEncoding:NSUTF8StringEncoding];
    NSData* plistEnd = [@"</plist>" dataUsingEncoding:NSUTF8StringEncoding];
    NSRange full = NSMakeRange(0, data.length);
    NSRange start = [data rangeOfData:xmlStart options:0 range:full];
    if (start.location == NSNotFound) {
        start = [data rangeOfData:plistStart options:0 range:full];
    }
    if (start.location == NSNotFound) return nil;

    NSRange tail = NSMakeRange(start.location, data.length - start.location);
    NSRange end = [data rangeOfData:plistEnd options:0 range:tail];
    if (end.location == NSNotFound) return nil;
    NSUInteger finalByte = NSMaxRange(end);
    if (finalByte <= start.location || finalByte > data.length) return nil;
    return [data subdataWithRange:NSMakeRange(start.location, finalByte - start.location)];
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
    NSDictionary<NSString*, id>* plist = ParsePlist(data);
    if (plist == nil) {
        NSData* embedded = EmbeddedPlistData(data);
        plist = embedded != nil ? ParsePlist(embedded) : nil;
    }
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
