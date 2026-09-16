#import <Foundation/Foundation.h>
#import "MosaicProvisioningProfile.h"

static void Require(BOOL condition, NSString* message) {
    if (condition) return;
    fprintf(stderr, "%s\n", message.UTF8String ?: "profile security contract failed");
    abort();
}

static NSData* DERLength(NSUInteger length) {
    uint8_t bytes[5] = {};
    if (length < 0x80) { bytes[0] = (uint8_t)length; return [NSData dataWithBytes:bytes length:1]; }
    NSUInteger count = 0, value = length;
    while (value != 0) { bytes[4 - count++] = (uint8_t)value; value >>= 8; }
    bytes[4 - count] = 0x80u | (uint8_t)count;
    return [NSData dataWithBytes:bytes + 4 - count length:count + 1];
}

static NSData* TLV(uint8_t tag, NSData* value) {
    NSMutableData* out = [NSMutableData dataWithBytes:&tag length:1];
    [out appendData:DERLength(value.length)];
    [out appendData:value];
    return out;
}
static NSData* OID(const uint8_t* bytes, NSUInteger length) {
    return TLV(0x06, [NSData dataWithBytes:bytes length:length]);
}

static NSData* FixturePlist(void) {
    NSDictionary* plist = @{
        @"Name": @"Synthetic Profile", @"UUID": @"synthetic",
        @"TeamIdentifier": @[ @"TEAM123456" ],
        @"ExpirationDate": [NSDate dateWithTimeIntervalSinceNow:3600.0],
        @"DeveloperCertificates": @[ [@"certificate" dataUsingEncoding:NSUTF8StringEncoding] ],
        @"Entitlements": @{ @"com.apple.developer.team-identifier": @"TEAM123456" }
    };
    return [NSPropertyListSerialization dataWithPropertyList:plist
        format:NSPropertyListXMLFormat_v1_0 options:0 error:nil];
}

static NSData* SyntheticCMS(NSData* plist) {
    static const uint8_t signedOID[] = {0x2a,0x86,0x48,0x86,0xf7,0x0d,0x01,0x07,0x02};
    static const uint8_t dataOID[] = {0x2a,0x86,0x48,0x86,0xf7,0x0d,0x01,0x07,0x01};
    static const uint8_t sha1OID[] = {0x2b,0x0e,0x03,0x02,0x1a};
    NSMutableData* digestAlg = [NSMutableData dataWithData:OID(sha1OID, sizeof(sha1OID))];
    [digestAlg appendData:TLV(0x05, NSData.data)];
    NSData* digestSet = TLV(0x31, TLV(0x30, digestAlg));
    NSMutableData* encapsulated = [NSMutableData dataWithData:OID(dataOID, sizeof(dataOID))];
    [encapsulated appendData:TLV(0xa0, TLV(0x04, plist))];

    NSMutableData* signedData = [NSMutableData dataWithData:TLV(0x02, [NSData dataWithBytes:"\x01" length:1])];
    [signedData appendData:digestSet];
    [signedData appendData:TLV(0x30, encapsulated)];
    [signedData appendData:TLV(0x31, TLV(0x30, NSData.data))];

    NSMutableData* outer = [NSMutableData dataWithData:OID(signedOID, sizeof(signedOID))];
    [outer appendData:TLV(0xa0, TLV(0x30, signedData))];
    return TLV(0x30, outer);
}

int main(void) {
    @autoreleasepool {
        NSData* plist = FixturePlist();
        NSError* error = nil;
        Require(MOSAICParseProvisioningProfile(plist, &error) == nil &&
                    error.code == MOSAICProvisioningProfileErrorInvalidContainer,
                @"raw plist must not be accepted as a provisioning profile");

        NSData* cms = SyntheticCMS(plist);
        error = nil;
        MOSAICProvisioningProfile* parsed = MOSAICParseProvisioningProfile(cms, &error);
        Require(parsed != nil && [parsed.teamID isEqualToString:@"TEAM123456"],
                error.localizedDescription ?: @"structurally valid CMS fixture must parse");

        NSMutableData* trailing = [cms mutableCopy];
        const uint8_t junk = 0;
        [trailing appendBytes:&junk length:1];
        Require(MOSAICParseProvisioningProfile(trailing, nil) == nil,
                @"CMS with trailing bytes must fail closed");

        NSMutableData* wrongOID = [cms mutableCopy];
        uint8_t* bytes = static_cast<uint8_t*>(wrongOID.mutableBytes);
        bytes[14] ^= 1u;
        Require(MOSAICParseProvisioningProfile(wrongOID, nil) == nil,
                @"non-signedData ContentInfo must fail closed");
        fprintf(stderr, "provisioning profile security contracts passed\n");
        return 0;
    }
}
