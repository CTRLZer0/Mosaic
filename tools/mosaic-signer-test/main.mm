// Host-side validation tool for the on-device signer. Signs a guest Mach-O
// with the same code path the app uses on iOS, so `codesign --verify` can be
// used to validate the produced signature without deploying to a device.
//
// Usage:
//   mosaic-signer-test <input-macho> <p12> <password> <bundle-id> <output>

#import <Foundation/Foundation.h>

#import "MosaicMachO.h"
#import "MosaicSigner.h"

int main(int argc, const char* argv[]) {
    @autoreleasepool {
        if (argc < 6) {
            fprintf(stderr,
                    "usage: mosaic-signer-test <input-macho> <p12> <password> "
                    "<bundle-id> <output>\n");
            return 2;
        }
        NSString* inputPath = [NSString stringWithUTF8String:argv[1]];
        NSString* p12Path = [NSString stringWithUTF8String:argv[2]];
        NSString* password = [NSString stringWithUTF8String:argv[3]];
        NSString* bundleId = [NSString stringWithUTF8String:argv[4]];
        NSString* outputPath = [NSString stringWithUTF8String:argv[5]];

        NSError* error = nil;

        NSData* machO = [NSData dataWithContentsOfFile:inputPath options:0 error:&error];
        if (machO == nil) {
            fprintf(stderr, "read input: %s\n", error.localizedDescription.UTF8String);
            return 1;
        }
        NSData* patched = MOSAICPatchGuestMachO(machO, @"guest.dylib", &error);
        if (patched == nil) {
            fprintf(stderr, "patch: %s\n", error.localizedDescription.UTF8String);
            return 1;
        }
        NSData* p12 = [NSData dataWithContentsOfFile:p12Path options:0 error:&error];
        if (p12 == nil) {
            fprintf(stderr, "read p12: %s\n", error.localizedDescription.UTF8String);
            return 1;
        }
        MOSAICSigningIdentity* identity = MOSAICLoadSigningIdentity(p12, password, &error);
        if (identity == nil) {
            fprintf(stderr, "identity: %s\n", error.localizedDescription.UTF8String);
            return 1;
        }
        fprintf(stdout, "identity: %s (%s)\n", identity.commonName.UTF8String,
                identity.teamID.UTF8String);

        NSData* signedImage = MOSAICSignGuestMachO(patched, identity, bundleId, &error);
        if (signedImage == nil) {
            fprintf(stderr, "sign: %s\n", error.localizedDescription.UTF8String);
            return 1;
        }
        if (![signedImage writeToFile:outputPath atomically:YES]) {
            fprintf(stderr, "write output failed\n");
            return 1;
        }
        fprintf(stdout, "signed %s -> %s (%zu bytes)\n", inputPath.UTF8String,
                outputPath.UTF8String, signedImage.length);
        return 0;
    }
}
