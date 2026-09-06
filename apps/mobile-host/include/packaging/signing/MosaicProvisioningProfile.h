#import <Foundation/Foundation.h>
#import <Security/Security.h>

NS_ASSUME_NONNULL_BEGIN

FOUNDATION_EXPORT NSErrorDomain const MOSAICProvisioningProfileErrorDomain;

typedef NS_ERROR_ENUM(MOSAICProvisioningProfileErrorDomain, MOSAICProvisioningProfileError) {
    MOSAICProvisioningProfileErrorInvalidContainer = 1,
    MOSAICProvisioningProfileErrorMissingTeamIdentifier,
    MOSAICProvisioningProfileErrorExpired,
    MOSAICProvisioningProfileErrorMissingDeveloperCertificates,
};

@interface MOSAICProvisioningProfile : NSObject
@property(nonatomic, copy, readonly) NSData* rawData;
@property(nonatomic, copy, readonly) NSString* name;
@property(nonatomic, copy, readonly) NSString* uuid;
@property(nonatomic, copy, readonly) NSString* teamID;
@property(nonatomic, strong, readonly) NSDate* expirationDate;
@property(nonatomic, copy, readonly) NSArray<NSData*>* developerCertificates;
@property(nonatomic, copy, readonly) NSDictionary<NSString*, id>* entitlements;
@end

/// Parses either a raw plist fixture or Apple's CMS-wrapped .mobileprovision
/// format. The CMS payload is treated as untrusted input and only the embedded
/// plist is exposed to the caller.
FOUNDATION_EXPORT MOSAICProvisioningProfile* _Nullable MOSAICParseProvisioningProfile(
    NSData* data, NSError** error);

/// YES when the exact certificate DER is listed in DeveloperCertificates.
FOUNDATION_EXPORT BOOL MOSAICProvisioningProfileContainsCertificate(
    MOSAICProvisioningProfile* profile, SecCertificateRef certificate);

NS_ASSUME_NONNULL_END
