#import <Foundation/Foundation.h>

#include <stdio.h>
#include <string.h>

@interface NSString (MosaicGuestCategory)
- (BOOL)mosaic_hasGuestPrefix;
@end

@implementation NSString (MosaicGuestCategory)

- (BOOL)mosaic_hasGuestPrefix {
    return [self hasPrefix:@"Foundation guest"];
}

@end

int main(int argc, char** argv) {
    @autoreleasepool {
        NSString* message = [NSString stringWithUTF8String:"Foundation guest ran inside Mosaic"];
        if (![message mosaic_hasGuestPrefix]) {
            return 8;
        }
        NSBundle* bundle = [NSBundle mainBundle];
        NSString* resourcePath = [bundle pathForResource:@"GuestResource" ofType:@"txt"];
        NSString* resource = [NSString stringWithContentsOfFile:resourcePath
                                                       encoding:NSUTF8StringEncoding
                                                          error:nil];
        if (![bundle.bundleIdentifier isEqualToString:@"dev.mosaic.Foundation"] ||
            ![resource hasPrefix:@"resource from guest bundle"]) {
            return 9;
        }
        NSArray<NSString*>* processArguments = NSProcessInfo.processInfo.arguments;
        if (argc != 2 || strcmp(argv[1], "guest-argument") != 0 || processArguments.count != 2 ||
            ![processArguments.lastObject isEqualToString:@"guest-argument"]) {
            return 10;
        }
        puts(message.UTF8String);
        puts(resource.UTF8String);
        puts("Foundation process arguments match guest argv");
    }
    return 0;
}
