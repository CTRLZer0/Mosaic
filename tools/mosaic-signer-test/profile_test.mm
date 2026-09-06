#import <Foundation/Foundation.h>

#import "MosaicProvisioningProfile.h"

static void Require(BOOL condition, NSString* message) {
    if (condition) return;
    fprintf(stderr, "provisioning profile test failed: %s\n", message.UTF8String);
    exit(1);
}

static NSData* ProfileData(NSDate* expiration, BOOL includeTeam) {
    NSMutableDictionary* profile = [@{
        @"Name" : @"Synthetic Mosaic Profile",
        @"UUID" : @"11111111-2222-3333-4444-555555555555",
        @"ExpirationDate" : expiration,
        @"DeveloperCertificates" : @[[@"certificate-der" dataUsingEncoding:NSUTF8StringEncoding]],
        @"Entitlements" : @{ @"com.apple.developer.team-identifier" : @"TEAM123456" },
    } mutableCopy];
    if (includeTeam) profile[@"TeamIdentifier"] = @[@"TEAM123456"];
    return [NSPropertyListSerialization dataWithPropertyList:profile
                                                     format:NSPropertyListXMLFormat_v1_0
                                                    options:0 error:nil];
}

int main(void) {
    @autoreleasepool {
        NSData* raw = ProfileData([NSDate dateWithTimeIntervalSinceNow:3600.0], YES);
        NSMutableData* wrapped = [NSMutableData dataWithBytes:"CMS-prefix" length:10];
        [wrapped appendData:raw];
        [wrapped appendBytes:"CMS-suffix" length:10];

        NSError* error = nil;
        MOSAICProvisioningProfile* profile = MOSAICParseProvisioningProfile(wrapped, &error);
        Require(profile != nil, error.localizedDescription != nil ? error.localizedDescription : @"wrapped profile rejected");
        Require([profile.teamID isEqualToString:@"TEAM123456"], @"Team ID mismatch");
        Require([profile.name isEqualToString:@"Synthetic Mosaic Profile"], @"name mismatch");
        Require(profile.developerCertificates.count == 1, @"developer certificate missing");

        profile = MOSAICParseProvisioningProfile(raw, &error);
        Require(profile != nil, @"raw plist fixture rejected");

        NSData* expired = ProfileData([NSDate dateWithTimeIntervalSinceNow:-60.0], YES);
        error = nil;
        Require(MOSAICParseProvisioningProfile(expired, &error) == nil,
                @"expired profile accepted");
        Require(error.code == MOSAICProvisioningProfileErrorExpired,
                @"expired profile returned the wrong error");

        NSMutableDictionary* missingTeam = [NSPropertyListSerialization
            propertyListWithData:ProfileData([NSDate dateWithTimeIntervalSinceNow:3600.0], NO)
                         options:NSPropertyListMutableContainers format:nil error:nil];
        missingTeam[@"Entitlements"] = @{};
        NSData* missingTeamData = [NSPropertyListSerialization dataWithPropertyList:missingTeam
            format:NSPropertyListXMLFormat_v1_0 options:0 error:nil];
        error = nil;
        Require(MOSAICParseProvisioningProfile(missingTeamData, &error) == nil,
                @"profile without Team ID accepted");
        Require(error.code == MOSAICProvisioningProfileErrorMissingTeamIdentifier,
                @"missing Team ID returned the wrong error");

        puts("provisioning profile parser: OK");
        return 0;
    }
}
